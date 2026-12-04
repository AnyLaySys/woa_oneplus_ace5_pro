#include "adapter.h"
#include "../uapi.h"
#include "../regs.h"
#include <wdmsec.h>
#include "../deferred-free.h"
#include "../iris.h"
typedef struct A830_CLIENT A830_CLIENT;
typedef struct { A830_CLIENT *Owner;ULONG Slot; } A830_DECODE_REFERENCE;
typedef struct {
    LIST_ENTRY Entry,ReleaseEntry;
    SINGLE_LIST_ENTRY HashEntry;
    ULONGLONG Address,Size;
    ULONG Handle;
    BOOLEAN Zero,Released;
    ULONGLONG Pages[];
} A830_SPARSE;
struct A830_CLIENT {
    LIST_ENTRY Entry,Sparse,ReleasedSparse,DeferredEntry;
    SINGLE_LIST_ENTRY SparseBuckets[64];
    SINGLE_LIST_ENTRY LeaseEntry;
    ULONG NextSparse;
    PULONG SparseRefs;
    GPU_BO Buffers[GPU_MAX_BUFFERS];
    RTL_BITMAP BufferSlots;
    ULONG BufferBits[GPU_MAX_BUFFERS/32],BufferHint;
    PVOID Maps[GPU_MAX_BUFFERS],StatusMap;
    PMDL StatusMdl;
    PEPROCESS Owner;
    ULONGLONG Lease;
    LONG PendingRefs;
    KSPIN_LOCK RefLock;
    BOOLEAN Draining,DisplayBlanked;
    KEVENT Drained;
    A830_ALLOCATION *Imports[GPU_MAX_BUFFERS];
    RTL_BITMAP ImportSlots;
    ULONG ImportBits[GPU_MAX_BUFFERS/32],ImportHint;
    BOOLEAN DeferredQueued;
    GPU_DEFERRED_FREE Deferred;
    IRIS *Decoder;
    ULONG DecodeReferences[GPU_MAX_BUFFERS];
    A830_DECODE_REFERENCE DecodeSources[20];
    A830_ALLOCATION *DecodeShared[4];
};
typedef struct {
    PDEVICE_OBJECT Device;
    A830_ADAPTER *Adapter;
    GPU *Hardware;
    IRIS *Video;
    A830_CLIENT *VideoClient;
    A830_ALLOCATION *VideoInput;
    GPU_VIDEO_CONFIG VideoConfig;
    LIST_ENTRY Clients;
    SINGLE_LIST_ENTRY LeaseBuckets[64];
    LIST_ENTRY Shared,DeferredClients,ReleasedShared;
    SINGLE_LIST_ENTRY SharedBuckets[128];
    ULONGLONG NextLease;
    KMUTEX Lock;
    KMUTEX VideoLock;
    RTL_BITMAP Addresses;
    PULONG AddressBits;
    ULONG AddressHint;
    NPAGED_LOOKASIDE_LIST PreparedPool;
    EX_RUNDOWN_REF ClockAccess;
    BOOLEAN ClockStopped;
    BOOLEAN DeviceDeleted;
    volatile LONG DeferredPending;
    KEVENT GovernorStop;
    HANDLE GovernorThread;
    PDRIVER_DISPATCH Previous[IRP_MJ_MAXIMUM_FUNCTION+1];
} A830_BRIDGE;
static BOOLEAN KernelRange(ULONGLONG address,SIZE_T bytes) {
    if(!bytes)return FALSE;
    if(address>=A830_SEGMENT_ADDRESS && address<A830_COMMAND_ADDRESS+A830_COMMAND_BYTES)return bytes<=A830_COMMAND_ADDRESS+A830_COMMAND_BYTES-address;
    return address>=A830_SHARED_ADDRESS && address<A830_SHARED_BASE && bytes<=A830_SHARED_BASE-address;
}
static A830_BRIDGE Bridge;
static VOID CollectClientDeferred(A830_BRIDGE *g,A830_CLIENT *c);
static VOID CollectSparse(A830_BRIDGE *g,A830_CLIENT *c);
static VOID CleanupSparse(A830_BRIDGE *g,A830_CLIENT *c);
static NTSTATUS ResetSparse(A830_BRIDGE *g,A830_CLIENT *c);
static VOID CollectSharedPending(VOID);
/* All queue and address-index changes are protected by Bridge.Lock. */
static VOID QueueClientDeferred(A830_BRIDGE *g,A830_CLIENT *c) {
    if(!c->DeferredQueued){InsertTailList(&g->DeferredClients,&c->DeferredEntry);c->DeferredQueued=TRUE;}
}
static VOID UnqueueClientDeferred(A830_CLIENT *c) {
    if(c->DeferredQueued){RemoveEntryList(&c->DeferredEntry);c->DeferredQueued=FALSE;}
}
static PSINGLE_LIST_ENTRY SharedBucket(ULONGLONG address) {
    ULONGLONG page=address>>PAGE_SHIFT;page^=page>>7;page^=page>>17;
    return &Bridge.SharedBuckets[page%RTL_NUMBER_OF(Bridge.SharedBuckets)];
}
static A830_ALLOCATION *FindShared(ULONGLONG address) {
    for(PSINGLE_LIST_ENTRY e=SharedBucket(address)->Next;e;e=e->Next) {
        A830_ALLOCATION *allocation=CONTAINING_RECORD(e,A830_ALLOCATION,AddressEntry);
        if(allocation->Buffer.Address==address)return allocation;
    }
    return NULL;
}
static VOID DisplayBlank(A830_BRIDGE *g,A830_CLIENT *c,BOOLEAN blank) {
    if(c->DisplayBlanked==blank)return;
    c->DisplayBlanked=blank;
    if(!g->Adapter)return;
    InterlockedExchangeAdd(&g->Adapter->DisplayOverrides,blank?1:-1);
    A830BrightnessUpdate(g->Adapter);
}
static VOID FreeAddress(A830_BRIDGE *g,ULONGLONG address,ULONGLONG size) {
    if(g->AddressBits && address>=GPU_CLIENT_VA_BASE && address<GPU_CLIENT_VA_END)
        RtlClearBits(&g->Addresses,(ULONG)((address-GPU_CLIENT_VA_BASE)>>PAGE_SHIFT),(ULONG)(size>>PAGE_SHIFT));
}
static BOOLEAN FenceComplete(GPU *hardware,ULONGLONG fence) {
    if(!hardware || !hardware->Online)return TRUE;
    KeMemoryBarrier();return hardware->Memory.Cpu && *(volatile ULONGLONG *)hardware->Memory.Cpu>=fence;
}
static VOID MarkDeferred(A830_BRIDGE *g,A830_CLIENT *c,ULONG slot,BOOLEAN imported) {
    ULONGLONG fence=g->Hardware?g->Hardware->Submitted:0;
    if(GpuDeferFree(&c->Deferred,slot,imported,fence)){InterlockedIncrement(&g->DeferredPending);QueueClientDeferred(g,c);}
    if(g->Adapter)A830WakeDisplay(g->Adapter);
}
NTSTATUS A830SharedCreate(A830_ALLOCATION *allocation) {
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=STATUS_DEVICE_NOT_READY;
    if(Bridge.Hardware && Bridge.Hardware->Online) {
        ULONG pitch=allocation->Resource.Pitch,height=allocation->Resource.Height;
        ULONG rows=(height+63)&~63u;
        if(!pitch || rows>GPU_BUFFER_LIMIT/pitch){status=STATUS_INVALID_PARAMETER;goto done;}
        ULONG size=max(allocation->Resource.Size,pitch*rows);
        A830_ADAPTER *a=Bridge.Adapter;
        BOOLEAN scanout=A830ScanoutFormat(allocation->Resource.Format) && allocation->Resource.Width==a->DisplayInfo.Width && height==a->DisplayInfo.Height;
        status=allocation->Resource.Format==A830_FORMAT_NV12?
            GpuAllocateContiguous(&allocation->Buffer,size,MmWriteCombined,0xdfffffff,0):
            scanout?A830ScanoutAllocate(a,&allocation->Buffer,size):STATUS_NOT_SUPPORTED;
        if(!NT_SUCCESS(status) && allocation->Resource.Format!=A830_FORMAT_NV12)status=GpuAllocate(&allocation->Buffer,size);
        if(!NT_SUCCESS(status))goto done;
        size=allocation->Buffer.Size;
        /* The address-ordered list exposes each free interval once. */
        ULONGLONG address=A830_SHARED_BASE;PLIST_ENTRY position=Bridge.Shared.Flink;
        for(;position!=&Bridge.Shared;position=position->Flink) {
            GPU_BO *bo=&CONTAINING_RECORD(position,A830_ALLOCATION,Entry)->Buffer;
            if(address+size<=bo->Address)break;
            address=bo->Address+bo->Size;
        }
        if(address+size>A830_SHARED_END){if(!A830ScanoutFree(Bridge.Adapter,&allocation->Buffer))GpuFree(&allocation->Buffer);status=STATUS_INSUFFICIENT_RESOURCES;goto done;}
        status=GpuMap(Bridge.Hardware,0,&allocation->Buffer,address);
        if(!NT_SUCCESS(status)){if(!A830ScanoutFree(Bridge.Adapter,&allocation->Buffer))GpuFree(&allocation->Buffer);goto done;}
        InsertTailList(position,&allocation->Entry);
        PushEntryList(SharedBucket(address),&allocation->AddressEntry);
        allocation->References=1;
    }
done:KeReleaseMutex(&Bridge.Lock,FALSE);return status;
}
NTSTATUS A830BridgeReserveDisplay(PVOID context,GPU_BO buffers[2]) {
    A830_ADAPTER *a=context;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=Bridge.Adapter==a && Bridge.Hardware && Bridge.Hardware->Online?STATUS_SUCCESS:STATUS_DEVICE_NOT_READY;
    if(NT_SUCCESS(status))status=A830ScanoutStart(a);
    if(NT_SUCCESS(status) && !A830ScanoutStagingReady(a))status=STATUS_INSUFFICIENT_RESOURCES;
    if(NT_SUCCESS(status) && a->Hardware.Submitted>(ULONGLONG)*(volatile ULONG *)a->Hardware.Memory.Cpu)status=STATUS_DEVICE_BUSY;
    for(ULONG i=0;NT_SUCCESS(status) && i<2;i++) {
        status=A830ScanoutStaging(a,i,buffers+i);
        if(NT_SUCCESS(status))status=GpuMap(&a->Hardware,0,buffers+i,A830_STAGING_ADDRESS+i*A830_STAGING_STEP);
        if(!NT_SUCCESS(status) && i && buffers[0].Address)GpuUnmap(&a->Hardware,0,buffers);
    }
    KeReleaseMutex(&Bridge.Lock,FALSE);return status;
}
static VOID SharedRelease(A830_ALLOCATION *allocation) {
    if(allocation->References && --allocation->References)return;
    if(!allocation->ReleasePending) {
        allocation->ReleaseFence=Bridge.Hardware?Bridge.Hardware->Submitted:0;
        allocation->ReleasePending=TRUE;InsertTailList(&Bridge.ReleasedShared,&allocation->ReleaseEntry);
        InterlockedIncrement(&Bridge.DeferredPending);
        if(Bridge.Adapter)A830WakeDisplay(Bridge.Adapter);
    }
}
static VOID SharedRetain(A830_ALLOCATION *allocation) {
    if(allocation->ReleasePending) {
        RemoveEntryList(&allocation->ReleaseEntry);allocation->ReleasePending=FALSE;
        InterlockedDecrement(&Bridge.DeferredPending);
    }
    allocation->References++;
}
static VOID CollectSharedPending(VOID) {
    PLIST_ENTRY entry=Bridge.ReleasedShared.Flink;
    while(entry!=&Bridge.ReleasedShared) {
        A830_ALLOCATION *allocations[64];GPU_BO *buffers[64];ULONG count=0;
        while(entry!=&Bridge.ReleasedShared && count<RTL_NUMBER_OF(buffers)) {
            A830_ALLOCATION *allocation=CONTAINING_RECORD(entry,A830_ALLOCATION,ReleaseEntry);entry=entry->Flink;
            if(allocation->References || !FenceComplete(Bridge.Hardware,allocation->ReleaseFence) ||
               InterlockedCompareExchange(&allocation->ScanoutReferences,0,0) ||
               (Bridge.Adapter && A830DpuReferences(Bridge.Adapter,allocation->Buffer.Physical)))continue;
            PSINGLE_LIST_ENTRY link=SharedBucket(allocation->Buffer.Address);
            while(link->Next && link->Next!=&allocation->AddressEntry)link=link->Next;
            if(link->Next)link->Next=allocation->AddressEntry.Next;
            RemoveEntryList(&allocation->Entry);RemoveEntryList(&allocation->ReleaseEntry);
            allocation->ReleasePending=FALSE;InterlockedDecrement(&Bridge.DeferredPending);
            allocations[count]=allocation;buffers[count]=&allocation->Buffer;count++;
        }
        if(!count)continue;
        /* Recycle physical pages only after one TLB sync for the whole group. */
        if(Bridge.Hardware && Bridge.Hardware->Online)GpuUnmapBatch(Bridge.Hardware,0,buffers,count);
        for(ULONG i=0;i<count;i++) {
            if(!A830ScanoutFree(Bridge.Adapter,buffers[i]))GpuFree(buffers[i]);
            ExFreePoolWithTag(allocations[i],GPU_TAG);
        }
    }
}
static NTSTATUS CloseVideo(VOID) {
    NTSTATUS status=IrisDelete(Bridge.Video);
    if(NT_SUCCESS(status)) {
        KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
        Bridge.Video=NULL;Bridge.VideoClient=NULL;
        if(Bridge.VideoInput){SharedRelease(Bridge.VideoInput);Bridge.VideoInput=NULL;CollectSharedPending();}
        KeReleaseMutex(&Bridge.Lock,FALSE);
    }
    return status;
}
static NTSTATUS CloseDecoder(A830_CLIENT *c) {
    NTSTATUS status=IrisDelete(c->Decoder);
    if(NT_SUCCESS(status)) {
        KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
        c->Decoder=NULL;
        for(ULONG i=0;i<RTL_NUMBER_OF(c->DecodeSources);i++)if(c->DecodeSources[i].Owner) {
            A830_DECODE_REFERENCE *r=c->DecodeSources+i;
            r->Owner->DecodeReferences[r->Slot]--;r->Owner=NULL;
        }
        for(ULONG i=0;i<RTL_NUMBER_OF(c->DecodeShared);i++)if(c->DecodeShared[i]){SharedRelease(c->DecodeShared[i]);c->DecodeShared[i]=NULL;}
        CollectSharedPending();
        KeReleaseMutex(&Bridge.Lock,FALSE);
    }
    return status;
}
static NTSTATUS CloseAllVideo(VOID) {
    NTSTATUS status=CloseVideo();if(!NT_SUCCESS(status))return status;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    for(PLIST_ENTRY entry=Bridge.Clients.Flink;entry!=&Bridge.Clients;entry=entry->Flink) {
        A830_CLIENT *c=CONTAINING_RECORD(entry,A830_CLIENT,Entry);
        if(!c->Decoder)continue;
        InterlockedIncrement(&c->PendingRefs);KeClearEvent(&c->Drained);
        KeReleaseMutex(&Bridge.Lock,FALSE);status=CloseDecoder(c);
        KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
        if(!InterlockedDecrement(&c->PendingRefs))KeSetEvent(&c->Drained,IO_NO_INCREMENT,FALSE);
        if(!NT_SUCCESS(status))break;
    }
    KeReleaseMutex(&Bridge.Lock,FALSE);return status;
}
NTSTATUS A830BridgeCloseVideo(VOID) {
    KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=CloseAllVideo();KeReleaseMutex(&Bridge.VideoLock,FALSE);return status;
}
static VOID ReleaseClientBuffers(A830_BRIDGE *g,A830_CLIENT *c,BOOLEAN deferredOnly) {
    BOOLEAN attached=FALSE;KAPC_STATE state;
    RTL_BITMAP selected;
    RtlInitializeBitMap(&selected,deferredOnly?c->Deferred.Buffers:c->BufferBits,GPU_MAX_BUFFERS);
    for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
        /* Bounded scratch space keeps the kernel stack small. One TLB sync per group. */
        GPU_BO *buffers[64];ULONGLONG addresses[64];ULONG slots[64],count=0;
        while(at<GPU_MAX_BUFFERS && count<RTL_NUMBER_OF(buffers)) {
            ULONG i=RtlFindSetBits(&selected,1,at);
            if(i==MAXULONG || i<at){at=GPU_MAX_BUFFERS;break;}at=i+1;
            if(deferredOnly?(!GpuIsDeferred(&c->Deferred,i,FALSE) || c->DecodeReferences[i] || (c->SparseRefs && c->SparseRefs[i])):
               (!c->Buffers[i].Mdl && !c->Maps[i] && !GpuIsDeferred(&c->Deferred,i,FALSE)))continue;
            slots[count]=i;buffers[count]=c->Buffers+i;addresses[count]=buffers[count]->Address;count++;
        }
        if(g->Hardware && g->Hardware->Online)GpuUnmapBatch(g->Hardware,0,buffers,count);
        for(ULONG n=0;n<count;n++) {
            ULONG i=slots[n];GPU_BO *bo=buffers[n];
            if(c->Maps[i]) {
                if(!attached && PsGetCurrentProcess()!=c->Owner){KeStackAttachProcess(c->Owner,&state);attached=TRUE;}
                MmUnmapLockedPages(c->Maps[i],bo->Mdl);c->Maps[i]=NULL;
            }
            FreeAddress(g,addresses[n],bo->Size);GpuFree(bo);RtlClearBit(&c->BufferSlots,i);
            if(GpuIsDeferred(&c->Deferred,i,FALSE)){GpuClearDeferred(&c->Deferred,i,FALSE);InterlockedDecrement(&g->DeferredPending);}
        }
    }
    if(attached)KeUnstackDetachProcess(&state);
}
static VOID CollectClientDeferred(A830_BRIDGE *g,A830_CLIENT *c) {
    if(!c->Deferred.Pending){UnqueueClientDeferred(c);return;}
    GPU *hardware=g->Hardware;ULONGLONG completed=0;KeMemoryBarrier();
    if(hardware && hardware->Memory.Cpu)completed=*(volatile ULONGLONG *)hardware->Memory.Cpu;
    if(!GpuDeferredReady(&c->Deferred,(ULONG)InterlockedCompareExchange(&c->PendingRefs,0,0),hardware && hardware->Online,hardware && hardware->Memory.Cpu,completed))return;
    CollectSparse(g,c);ReleaseClientBuffers(g,c,TRUE);
    RTL_BITMAP imports;RtlInitializeBitMap(&imports,c->Deferred.Imports,GPU_MAX_BUFFERS);
    for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
        ULONG i=RtlFindSetBits(&imports,1,at);if(i==MAXULONG || i<at)break;at=i+1;
        A830_ALLOCATION *allocation=c->Imports[i];c->Imports[i]=NULL;RtlClearBit(&c->ImportSlots,i);GpuClearDeferred(&c->Deferred,i,TRUE);InterlockedDecrement(&g->DeferredPending);
        if(allocation)SharedRelease(allocation);
    }
    if(!c->Deferred.Pending){c->Deferred.Fence=0;UnqueueClientDeferred(c);}
}
VOID A830BridgeCollectShared(VOID) {
    if(!InterlockedCompareExchange(&Bridge.DeferredPending,0,0))return;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    PLIST_ENTRY entry=Bridge.DeferredClients.Flink;
    while(entry!=&Bridge.DeferredClients) {
        A830_CLIENT *c=CONTAINING_RECORD(entry,A830_CLIENT,DeferredEntry);entry=entry->Flink;
        CollectClientDeferred(&Bridge,c);
    }
    CollectSharedPending();
    KeReleaseMutex(&Bridge.Lock,FALSE);
}
VOID A830SharedDestroy(A830_ALLOCATION *allocation) {
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    SharedRelease(allocation);
    CollectSharedPending();
    KeReleaseMutex(&Bridge.Lock,FALSE);
}
static VOID LoadPowerPolicy(GPU *gpu) {
    UNICODE_STRING path;RtlInitUnicodeString(&path,L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu\\Parameters");
    OBJECT_ATTRIBUTES attributes;InitializeObjectAttributes(&attributes,&path,OBJ_KERNEL_HANDLE|OBJ_CASE_INSENSITIVE,NULL,NULL);
    HANDLE key;if(!NT_SUCCESS(ZwOpenKey(&key,KEY_QUERY_VALUE,&attributes)))return;
    PCWSTR names[]={L"FixedGpuKhz",L"MaxGpuKhz"};PULONG values[]={&gpu->FixedKhz,&gpu->MaxKhz};
    for(ULONG i=0;i<RTL_NUMBER_OF(names);i++) {
        UNICODE_STRING name;RtlInitUnicodeString(&name,names[i]);ULONG length=0;
        UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION)+sizeof(ULONG)];
        PKEY_VALUE_PARTIAL_INFORMATION info=(PVOID)buffer;
        if(NT_SUCCESS(ZwQueryValueKey(key,&name,KeyValuePartialInformation,buffer,sizeof(buffer),&length)) &&
            info->Type==REG_DWORD && info->DataLength==sizeof(ULONG)) {
            ULONG khz=*(PULONG)info->Data;
            if(!khz || (gpu->PerfCount>1 && khz>=160000 && khz<=gpu->PerfKhz[gpu->PerfCount-1]))*values[i]=khz;
        }
    }
    if(gpu->MaxKhz && gpu->FixedKhz>gpu->MaxKhz)gpu->FixedKhz=gpu->MaxKhz;
    ZwClose(key);
}
static VOID Governor(PVOID context) {
    A830_BRIDGE *g=context;LARGE_INTEGER interval;interval.QuadPart=-DVFS_SAMPLE_100NS;
    while(KeWaitForSingleObject(&g->GovernorStop,Executive,KernelMode,FALSE,&interval)==STATUS_TIMEOUT) {
        if(ExAcquireRundownProtection(&g->ClockAccess)) {
            if(g->Hardware)GpuGovern(g->Hardware);
            ExReleaseRundownProtection(&g->ClockAccess);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}
static VOID PauseClock(A830_BRIDGE *g) {
    if(!g->ClockStopped){ExWaitForRundownProtectionRelease(&g->ClockAccess);g->ClockStopped=TRUE;}
}
static VOID ResumeClock(A830_BRIDGE *g) {
    if(g->ClockStopped){ExReInitializeRundownProtection(&g->ClockAccess);g->ClockStopped=FALSE;}
}
VOID A830BridgeStopHardware(A830_ADAPTER *a) {
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    if(Bridge.Adapter==a && Bridge.Hardware==&a->Hardware)PauseClock(&Bridge);
    GpuStop(&a->Hardware);
    KeReleaseMutex(&Bridge.Lock,FALSE);
}
static VOID Cleanup(A830_BRIDGE *g,A830_CLIENT *c) {
    DisplayBlank(g,c,FALSE);
    if(!c->Owner)return;
    if(!NT_SUCCESS(GpuWait(g->Hardware,g->Hardware->Submitted,10000000))) {
        BOOLEAN stopped=g->ClockStopped;
        PauseClock(g);GpuStop(g->Hardware);if(!stopped)ResumeClock(g);
    }
    if(c->StatusMap) {
        KAPC_STATE state;BOOLEAN attach=PsGetCurrentProcess()!=c->Owner;
        if(attach)KeStackAttachProcess(c->Owner,&state);
        MmUnmapLockedPages(c->StatusMap,c->StatusMdl);c->StatusMap=NULL;c->StatusMdl=NULL;
        if(attach)KeUnstackDetachProcess(&state);
    }
    CleanupSparse(g,c);
    ReleaseClientBuffers(g,c,FALSE);
    for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
        ULONG i=RtlFindSetBits(&c->ImportSlots,1,at);if(i==MAXULONG || i<at)break;at=i+1;
        if(c->Imports[i]){SharedRelease(c->Imports[i]);c->Imports[i]=NULL;}
        RtlClearBit(&c->ImportSlots,i);
        if(GpuIsDeferred(&c->Deferred,i,TRUE)){GpuClearDeferred(&c->Deferred,i,TRUE);InterlockedDecrement(&g->DeferredPending);}
    }
    CollectSharedPending();UnqueueClientDeferred(c);
    c->Deferred.Fence=0;
    ObDereferenceObject(c->Owner);c->Owner=NULL;
}
static ULONGLONG Address(A830_BRIDGE *g,ULONGLONG size,ULONGLONG requested) {
    const ULONG pages=(ULONG)(GPU_CLIENT_VA_SIZE>>PAGE_SHIFT);
    if(!g->AddressBits) {
        g->AddressBits=ExAllocatePool2(POOL_FLAG_NON_PAGED,pages/8,GPU_TAG);
        if(!g->AddressBits)return 0;
        RtlInitializeBitMap(&g->Addresses,g->AddressBits,pages);
    }
    if(!size || (size&(PAGE_SIZE-1)) || size>GPU_CLIENT_VA_SIZE)return 0;
    ULONG count=(ULONG)(size>>PAGE_SHIFT),index;
    if(requested) {
        if(requested<GPU_CLIENT_VA_BASE || requested>=GPU_CLIENT_VA_END || (requested&(PAGE_SIZE-1)) || size>GPU_CLIENT_VA_END-requested)return 0;
        index=(ULONG)((requested-GPU_CLIENT_VA_BASE)>>PAGE_SHIFT);
        if(!RtlAreBitsClear(&g->Addresses,index,count))return 0;
        RtlSetBits(&g->Addresses,index,count);
    } else index=RtlFindClearBitsAndSet(&g->Addresses,count,g->AddressHint);
    if(index==MAXULONG)return 0;
    g->AddressHint=index+count;
    if(g->AddressHint>=pages)g->AddressHint=0;
    return GPU_CLIENT_VA_BASE+((ULONGLONG)index<<PAGE_SHIFT);
}
#include "sparse.inc"
struct A830_PREPARED { A830_CLIENT *Client; ULONG Count; GPU_IB Commands[GPU_MAX_COMMANDS]; };
NTSTATUS A830Prepare(PEPROCESS process,ULONGLONG lease,const GPU_SUBMIT *entries,ULONG count,A830_PREPARED **out) {
    if(!count || count>GPU_MAX_COMMANDS || KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_PARAMETER;
    A830_PREPARED *p=ExAllocateFromNPagedLookasideList(&Bridge.PreparedPool);if(!p)return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=STATUS_INVALID_HANDLE;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    for(PSINGLE_LIST_ENTRY e=Bridge.LeaseBuckets[lease%RTL_NUMBER_OF(Bridge.LeaseBuckets)].Next;e;e=e->Next) {
        A830_CLIENT *c=CONTAINING_RECORD(e,A830_CLIENT,LeaseEntry);
        if(c->Owner!=process || c->Lease!=lease || c->Draining)continue;
        status=STATUS_SUCCESS;
        for(ULONG i=0;i<count;i++) {
            const GPU_SUBMIT *v=entries+i;
            if(!v->Handle || v->Handle>GPU_MAX_BUFFERS || v->Reserved || !v->Words || v->Words>0xfffff || (v->Offset&3) || GpuIsDeferred(&c->Deferred,v->Handle-1,FALSE)) {status=STATUS_INVALID_PARAMETER;break;}
            GPU_BO *b=c->Buffers+v->Handle-1;
            if(!b->Mdl || !b->Address || v->Offset>b->Size || v->Words>(b->Size-v->Offset)/4){status=STATUS_INVALID_PARAMETER;break;}
            p->Commands[i]=(GPU_IB){b->Address+v->Offset,v->Words};
        }
        if(NT_SUCCESS(status)){p->Client=c;p->Count=count;InterlockedIncrement(&c->PendingRefs);KeClearEvent(&c->Drained);}
        break;
    }
    KeReleaseMutex(&Bridge.Lock,FALSE);
    if(!NT_SUCCESS(status)){ExFreeToNPagedLookasideList(&Bridge.PreparedPool,p);return status;}
    *out=p;return STATUS_SUCCESS;
}
NTSTATUS A830Issue(A830_PREPARED *p,PULONGLONG fence) {
    /* PendingRefs pins every BO and VA from validation until retirement. */
    NTSTATUS status=GpuSubmitPreparedBatch(Bridge.Hardware,p->Commands,p->Count,0,p->Client->Lease);
    if(NT_SUCCESS(status))*fence=Bridge.Hardware->Submitted;
    return status;
}
VOID A830ReleasePrepared(A830_PREPARED *p) {
    if(!p)return;
    KIRQL old;KeAcquireSpinLock(&p->Client->RefLock,&old);
    if(!InterlockedDecrement(&p->Client->PendingRefs)) {
        KeSetEvent(&p->Client->Drained,IO_NO_INCREMENT,FALSE);
        if(Bridge.Adapter && InterlockedCompareExchange(&Bridge.DeferredPending,0,0))A830WakeDisplay(Bridge.Adapter);
    }
    KeReleaseSpinLock(&p->Client->RefLock,old);
    ExFreeToNPagedLookasideList(&Bridge.PreparedPool,p);
}
static VOID DrainClient(A830_CLIENT *c) {
    c->Draining=TRUE;
    KeReleaseMutex(&Bridge.Lock,FALSE);
    while(InterlockedCompareExchange(&c->PendingRefs,0,0)) {
        KeClearEvent(&c->Drained);
        if(InterlockedCompareExchange(&c->PendingRefs,0,0))KeWaitForSingleObject(&c->Drained,Executive,KernelMode,FALSE,NULL);
    }
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    KIRQL old;KeAcquireSpinLock(&c->RefLock,&old);KeReleaseSpinLock(&c->RefLock,old);
    c->Draining=FALSE;
}
static NTSTATUS StartHardware(A830_BRIDGE *g) {
    if(!g->Adapter || !g->Hardware)return STATUS_DEVICE_NOT_READY;
    if(g->Hardware->Online)return STATUS_SUCCESS;
    NTSTATUS status=g->Hardware->Registers?STATUS_SUCCESS:
        GpuBind(g->Hardware,g->Adapter->GpuRegisters,g->Adapter->GpuRegisterSize);
    if(NT_SUCCESS(status)) {
        status=GpuStart(g->Hardware);
        if(NT_SUCCESS(status))LoadPowerPolicy(g->Hardware);
    }
    return status;
}
NTSTATUS A830BridgeReset(VOID) {
    KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=CloseAllVideo();
    if(!NT_SUCCESS(status)){KeReleaseMutex(&Bridge.VideoLock,FALSE);return status;}
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    status=STATUS_DEVICE_NOT_READY;
    if(Bridge.Adapter && Bridge.Hardware) {
        PauseClock(&Bridge);
        GpuStop(Bridge.Hardware);status=StartHardware(&Bridge);
        for(PLIST_ENTRY entry=Bridge.Clients.Flink;NT_SUCCESS(status) && entry!=&Bridge.Clients;entry=entry->Flink) {
            A830_CLIENT *c=CONTAINING_RECORD(entry,A830_CLIENT,Entry);
            for(ULONG at=0;NT_SUCCESS(status) && at<GPU_MAX_BUFFERS;) {
                ULONG slot=RtlFindSetBits(&c->BufferSlots,1,at);if(slot==MAXULONG || slot<at)break;at=slot+1;
                GPU_BO *b=c->Buffers+slot;
                if(b->Mdl)status=GpuMapRange(Bridge.Hardware,0,b->Address,b->Size,b,0,FALSE,FALSE);
            }
            if(NT_SUCCESS(status))status=ResetSparse(&Bridge,c);
        }
        for(PLIST_ENTRY entry=Bridge.Shared.Flink;NT_SUCCESS(status) && entry!=&Bridge.Shared;entry=entry->Flink) {
            GPU_BO *bo=&CONTAINING_RECORD(entry,A830_ALLOCATION,Entry)->Buffer;
            status=GpuMapRange(Bridge.Hardware,0,bo->Address,bo->Size,bo,0,FALSE,FALSE);
        }
        if(NT_SUCCESS(status))status=GpuFlushMappings(Bridge.Hardware,0);
        if(!NT_SUCCESS(status))GpuStop(Bridge.Hardware);
        ResumeClock(&Bridge);
    }
    KeReleaseMutex(&Bridge.Lock,FALSE);KeReleaseMutex(&Bridge.VideoLock,FALSE);return status;
}
NTSTATUS A830BridgeMap(GPU_BO *bo,ULONGLONG address) {
    if(!bo || !KernelRange(address,bo->Size))
        return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=StartHardware(&Bridge);
    if(NT_SUCCESS(status))status=GpuWait(Bridge.Hardware,Bridge.Hardware->Submitted,10000000);
    if(NT_SUCCESS(status))status=GpuMap(Bridge.Hardware,0,bo,address);
    KeReleaseMutex(&Bridge.Lock,FALSE);return status;
}
NTSTATUS A830BridgeUnmap(GPU_BO *bo) {
    if(!bo || !KernelRange(bo->Address,bo->Size))return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=STATUS_DEVICE_NOT_READY;
    if(Bridge.Adapter && Bridge.Hardware && Bridge.Hardware->Online) {
        status=GpuWait(Bridge.Hardware,Bridge.Hardware->Submitted,10000000);
        if(NT_SUCCESS(status))GpuUnmap(Bridge.Hardware,0,bo);
        else {PauseClock(&Bridge);GpuStop(Bridge.Hardware);ResumeClock(&Bridge);}
    }
    KeReleaseMutex(&Bridge.Lock,FALSE);return status;
}
NTSTATUS A830BridgeExecute(const GPU_COMMAND *commands,ULONG count) {
    if(!commands || !count || count>GPU_MAX_COMMANDS)return STATUS_INVALID_PARAMETER;
    for(ULONG i=0;i<count;i++)if(!commands[i].Buffer ||
        !KernelRange(commands[i].Buffer->Address,commands[i].Buffer->Size))return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=Bridge.Adapter && Bridge.Hardware?GpuSubmitBatch(Bridge.Hardware,commands,count):STATUS_DEVICE_NOT_READY;
    if(NT_SUCCESS(status))status=GpuWait(Bridge.Hardware,Bridge.Hardware->Submitted,10000000);
    KeReleaseMutex(&Bridge.Lock,FALSE);return status;
}
NTSTATUS A830BridgeTimestamp(PULONGLONG counter) {
    if(!ExAcquireRundownProtection(&Bridge.ClockAccess))return STATUS_DEVICE_NOT_READY;
    GPU *hardware=Bridge.Hardware;
    NTSTATUS status=hardware?GpuTimestamp(hardware,counter):STATUS_DEVICE_NOT_READY;
    ExReleaseRundownProtection(&Bridge.ClockAccess);return status;
}
static NTSTATUS AllocateClientBuffer(A830_BRIDGE *g,A830_CLIENT *c,ULONG size,BOOLEAN cached,GPU_ALLOCATION *allocation) {
    ULONG i=RtlFindClearBitsAndSet(&c->BufferSlots,1,c->BufferHint);
    if(i==MAXULONG)return STATUS_INSUFFICIENT_RESOURCES;
    c->BufferHint=(i+1)%GPU_MAX_BUFFERS;
    GPU_BO *bo=c->Buffers+i;
    NTSTATUS status=cached?GpuAllocateCached(bo,size):GpuAllocate(bo,size);
    if(!NT_SUCCESS(status))goto failed;
    ULONGLONG address=Address(g,bo->Size,0);
    if(!address){status=STATUS_INSUFFICIENT_RESOURCES;goto failed;}
    status=GpuMap(g->Hardware,0,bo,address);
    if(!NT_SUCCESS(status)){GpuStop(g->Hardware);goto failedAddress;}
    KAPC_STATE state;BOOLEAN attach=PsGetCurrentProcess()!=c->Owner;
    if(attach)KeStackAttachProcess(c->Owner,&state);
    __try {c->Maps[i]=MmMapLockedPagesSpecifyCache(bo->Mdl,UserMode,bo->Cached?MmCached:MmWriteCombined,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute);}
    __except(EXCEPTION_EXECUTE_HANDLER){status=GetExceptionCode();}
    if(attach)KeUnstackDetachProcess(&state);
    if(!c->Maps[i]) {
        GpuUnmap(g->Hardware,0,bo);if(NT_SUCCESS(status))status=STATUS_INSUFFICIENT_RESOURCES;goto failedAddress;
    }
    *allocation=(GPU_ALLOCATION){i+1,bo->Size,bo->Address,(ULONGLONG)c->Maps[i]};return STATUS_SUCCESS;
failedAddress:
    FreeAddress(g,address,bo->Size);
failed:
    GpuFree(bo);RtlClearBit(&c->BufferSlots,i);return status;
}
static NTSTATUS Io(A830_BRIDGE *g,A830_CLIENT *c,PIRP request,ULONG code,ULONG inLength,ULONG outLength) {
    PVOID in=request->AssociatedIrp.SystemBuffer,out=in;ULONG_PTR bytes=0;NTSTATUS status=STATUS_INVALID_PARAMETER;
    if((inLength || outLength) && !in)return STATUS_INVALID_PARAMETER;
    if(code==GPU_IOCTL_DISPLAY_BLANK) {
        if(inLength!=sizeof(ULONG) || outLength || *(PULONG)in>1)return STATUS_INVALID_PARAMETER;
        DisplayBlank(g,c,(BOOLEAN)*(PULONG)in);return STATUS_SUCCESS;
    }
    if(code==GPU_IOCTL_SPARSE_CAPS || code==GPU_IOCTL_VA_RESERVE || code==GPU_IOCTL_VA_RELEASE || code==GPU_IOCTL_VA_BIND)
        return SparseIo(g,c,request,code,inLength,outLength);
    if(code==GPU_IOCTL_SHARED_RETAIN && inLength==sizeof(GPU_SHARED_IMPORT) && outLength>=sizeof(ULONG)) {
        GPU_SHARED_IMPORT import=*(GPU_SHARED_IMPORT *)in;
        if(!import.Size || import.Address<GPU_SHARED_VA_BASE || import.Address>=GPU_VA_END || import.Size>GPU_VA_END-import.Address)return STATUS_INVALID_PARAMETER;
        A830_ALLOCATION *allocation=FindShared(import.Address);
        if(allocation && import.Size<=allocation->Buffer.Size) {
            ULONG slot=RtlFindClearBitsAndSet(&c->ImportSlots,1,c->ImportHint);
            if(slot==MAXULONG)return STATUS_INSUFFICIENT_RESOURCES;
            c->ImportHint=(slot+1)%GPU_MAX_BUFFERS;SharedRetain(allocation);c->Imports[slot]=allocation;
            *(PULONG)out=0x80000000u|(slot+1);bytes=sizeof(ULONG);status=STATUS_SUCCESS;
        }
    } else if(code==GPU_IOCTL_SHARED_RELEASE && inLength==sizeof(ULONG) && !outLength) {
        ULONG slot=(*(PULONG)in&0x7fffffffu)-1;
        if(slot>=RTL_NUMBER_OF(c->Imports) || !c->Imports[slot] || GpuIsDeferred(&c->Deferred,slot,TRUE))return STATUS_INVALID_HANDLE;
        MarkDeferred(g,c,slot,TRUE);CollectClientDeferred(g,c);status=STATUS_SUCCESS;
    } else if(code==GPU_IOCTL_STATUS_MAP && !inLength && outLength>=sizeof(ULONGLONG)) {
        if(!g->Hardware->StatusBuffer.Mdl)return STATUS_DEVICE_NOT_READY;
        if(!c->StatusMap) {
            KAPC_STATE state;BOOLEAN attach=PsGetCurrentProcess()!=c->Owner;
            if(attach)KeStackAttachProcess(c->Owner,&state);
            __try {c->StatusMap=MmMapLockedPagesSpecifyCache(g->Hardware->StatusBuffer.Mdl,UserMode,MmCached,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute|MdlMappingNoWrite);}
            __except(EXCEPTION_EXECUTE_HANDLER){status=GetExceptionCode();}
            if(attach)KeUnstackDetachProcess(&state);
            if(!c->StatusMap)return NT_SUCCESS(status)?STATUS_INSUFFICIENT_RESOURCES:status;
            c->StatusMdl=g->Hardware->StatusBuffer.Mdl;
        }
        *(PULONGLONG)out=(ULONGLONG)c->StatusMap;bytes=sizeof(ULONGLONG);status=STATUS_SUCCESS;
    } else if(code==GPU_IOCTL_QUERY && outLength>=sizeof(GPU_INFO)) {
        const GPU_INFO info={GPU_UAPI_VERSION,0x44050001,g->Hardware->Fault};
        RtlCopyMemory(out,&info,sizeof(info));bytes=sizeof(info);status=STATUS_SUCCESS;
    } else if(code==GPU_IOCTL_CLIENT_LEASE && !inLength && outLength>=sizeof(ULONGLONG)) {
        *(PULONGLONG)out=c->Lease;bytes=sizeof(ULONGLONG);status=STATUS_SUCCESS;
    } else if(!g->Hardware->Online)status=STATUS_DEVICE_NOT_READY;
    else if((code==GPU_IOCTL_ALLOC || code==GPU_IOCTL_ALLOC_CACHED) && inLength==sizeof(ULONG) && outLength>=sizeof(GPU_ALLOCATION)) {
        ULONG size=*(PULONG)in;GPU_ALLOCATION allocation;
        status=AllocateClientBuffer(g,c,size,code==GPU_IOCTL_ALLOC_CACHED,&allocation);
        if(NT_SUCCESS(status)){RtlCopyMemory(out,&allocation,sizeof(allocation));bytes=sizeof(allocation);}
    } else if(code==GPU_IOCTL_FENCE_READ && inLength==sizeof(ULONGLONG) && outLength>=sizeof(ULONGLONG)) {
        ULONGLONG address=*(PULONGLONG)in;
        if(address&7)return STATUS_INVALID_PARAMETER;
        status=STATUS_INVALID_ADDRESS;
        for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
            ULONG i=RtlFindSetBits(&c->BufferSlots,1,at);if(i==MAXULONG || i<at)break;at=i+1;
            GPU_BO *bo=c->Buffers+i;
            if(!bo->Mdl || GpuIsDeferred(&c->Deferred,i,FALSE) || address<bo->Address ||
               address-bo->Address>bo->Size || sizeof(ULONGLONG)>bo->Size-(address-bo->Address))continue;
            if(bo->Cached)return STATUS_NOT_SUPPORTED;
            KeMemoryBarrier();*(PULONGLONG)out=*(volatile ULONGLONG *)(bo->Cpu+(SIZE_T)(address-bo->Address));
            bytes=sizeof(ULONGLONG);status=STATUS_SUCCESS;break;
        }
    } else if(code==GPU_IOCTL_FREE && inLength==sizeof(ULONG)) {
        ULONG id=*(PULONG)in;
        if(id && id<=RTL_NUMBER_OF(c->Buffers) && c->Buffers[id-1].Mdl && !GpuIsDeferred(&c->Deferred,id-1,FALSE)) {
            MarkDeferred(g,c,id-1,FALSE);CollectClientDeferred(g,c);status=STATUS_SUCCESS;
        }
    }
    request->IoStatus.Information=bytes;return status;
}
static NTSTATUS VideoIo(A830_CLIENT *c,PIRP request,ULONG code,ULONG inLength,ULONG outLength) {
    if(c->Draining)return STATUS_DEVICE_NOT_READY;
    InterlockedIncrement(&c->PendingRefs);KeClearEvent(&c->Drained);
    KeReleaseMutex(&Bridge.Lock,FALSE);
    KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=STATUS_INVALID_PARAMETER;
    PVOID data=request->AssociatedIrp.SystemBuffer;
    if(!Bridge.Adapter || !Bridge.Hardware || !Bridge.Hardware->Online || Bridge.Adapter->Stopping || c->Draining)status=STATUS_DEVICE_NOT_READY;
    else if(code==GPU_IOCTL_VIDEO_OPEN && data && inLength==sizeof(GPU_VIDEO_CONFIG) && !outLength) {
        if(Bridge.Video || c->Decoder)status=STATUS_DEVICE_BUSY;
        else {
            Bridge.VideoConfig=*(GPU_VIDEO_CONFIG *)data;Bridge.VideoClient=c;
            KeReleaseMutex(&Bridge.Lock,FALSE);
            status=IrisCreate(Bridge.Hardware,Bridge.Device->DriverObject,&Bridge.Video);
            if(NT_SUCCESS(status))status=IrisStart(Bridge.Video,&Bridge.VideoConfig);
            if(!NT_SUCCESS(status)) {
                NTSTATUS closed=CloseVideo();if(!NT_SUCCESS(closed))status=closed;
            }
            KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
        }
    } else if(code==GPU_IOCTL_DECODE_OPEN && data && inLength==sizeof(GPU_DECODE_CONFIG) && !outLength) {
        if(c->Decoder || Bridge.VideoClient==c)status=STATUS_DEVICE_BUSY;
        else {
            GPU_DECODE_CONFIG config=*(GPU_DECODE_CONFIG *)data;
            KeReleaseMutex(&Bridge.Lock,FALSE);
            status=IrisCreate(Bridge.Hardware,Bridge.Device->DriverObject,&c->Decoder);
            if(NT_SUCCESS(status))status=IrisDecodeStart(c->Decoder,&config);
            if(!NT_SUCCESS(status)){NTSTATUS closed=CloseDecoder(c);if(!NT_SUCCESS(closed))status=closed;}
            KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
        }
    } else if(c->Decoder && code==GPU_IOCTL_DECODE_SURFACE && data && inLength==sizeof(GPU_DECODE_SURFACE) && !outLength) {
        GPU_DECODE_SURFACE surface=*(GPU_DECODE_SURFACE *)data;
        status=STATUS_INVALID_ADDRESS;
        for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
            ULONG i=RtlFindSetBits(&c->ImportSlots,1,at);if(i==MAXULONG || i<at)break;at=i+1;
            A830_ALLOCATION *shared=c->Imports[i];
            if(!shared || GpuIsDeferred(&c->Deferred,i,TRUE) || shared->Buffer.Address!=surface.Address ||
               (shared->Resource.Format!=A830_FORMAT_NV12 && shared->Resource.Format!=A830_FORMAT_P010))continue;
            ULONG ref=0;
            while(ref<RTL_NUMBER_OF(c->DecodeShared) && c->DecodeShared[ref] && c->DecodeShared[ref]!=shared)ref++;
            if(ref==RTL_NUMBER_OF(c->DecodeShared)){status=STATUS_INSUFFICIENT_RESOURCES;goto surfaceDone;}
            if(!c->DecodeShared[ref]){c->DecodeShared[ref]=shared;SharedRetain(shared);}
            status=GpuWait(Bridge.Hardware,Bridge.Hardware->Submitted,10000000);
            if(!NT_SUCCESS(status))goto surfaceDone;
            KeReleaseMutex(&Bridge.Lock,FALSE);status=IrisDecodeSurface(c->Decoder,&shared->Buffer,&surface);
            KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);goto surfaceDone;
        }
        for(PLIST_ENTRY e=Bridge.Clients.Flink;e!=&Bridge.Clients;e=e->Flink) {
            A830_CLIENT *owner=CONTAINING_RECORD(e,A830_CLIENT,Entry);
            if(owner->Owner!=c->Owner || owner->Draining)continue;
            for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
                ULONG slot=RtlFindSetBits(&owner->BufferSlots,1,at);if(slot==MAXULONG || slot<at)break;at=slot+1;
                GPU_BO *bo=owner->Buffers+slot;
                if(!bo->Mdl || GpuIsDeferred(&owner->Deferred,slot,FALSE) || bo->Address!=surface.Address ||
                   surface.Offset>bo->Size || surface.ChromaOffset>bo->Size)continue;
                ULONG ref=0;
                while(ref<RTL_NUMBER_OF(c->DecodeSources) && c->DecodeSources[ref].Owner &&
                     !(c->DecodeSources[ref].Owner==owner && c->DecodeSources[ref].Slot==slot))ref++;
                if(ref==RTL_NUMBER_OF(c->DecodeSources)){status=STATUS_INSUFFICIENT_RESOURCES;goto surfaceDone;}
                if(!c->DecodeSources[ref].Owner){c->DecodeSources[ref].Owner=owner;c->DecodeSources[ref].Slot=slot;owner->DecodeReferences[slot]++;}
                KeReleaseMutex(&Bridge.Lock,FALSE);
                status=IrisDecodeSurface(c->Decoder,bo,&surface);
                KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
                goto surfaceDone;
            }
        }
surfaceDone:;
    } else if(c->Decoder) {
        KeReleaseMutex(&Bridge.Lock,FALSE);
        if(code==GPU_IOCTL_VIDEO_CLOSE && !inLength && !outLength)status=CloseDecoder(c);
        else if(code==GPU_IOCTL_DECODE_INPUT && data && inLength>sizeof(GPU_DECODE_INPUT) && !outLength) {
            GPU_DECODE_INPUT *input=data;
            if(!input->Reserved && input->Bytes==inLength-sizeof(*input))
                status=IrisDecodeInput(c->Decoder,(PUCHAR)(input+1),input->Bytes,input->Time);
        } else if(code==GPU_IOCTL_DECODE_OUTPUT && !inLength && request->MdlAddress && outLength>sizeof(GPU_DECODE_OUTPUT)) {
            GPU_DECODE_OUTPUT *output=MmGetSystemAddressForMdlSafe(request->MdlAddress,NormalPagePriority|MdlMappingNoExecute);
            if(output){ULONG bytes=0;status=IrisDecodeOutput(c->Decoder,output,outLength,&bytes);if(NT_SUCCESS(status))request->IoStatus.Information=bytes;}
            else status=STATUS_INSUFFICIENT_RESOURCES;
        } else if(code==GPU_IOCTL_DECODE_COMPLETE && !inLength && data && outLength==sizeof(GPU_DECODE_OUTPUT)) {
            status=IrisDecodeComplete(c->Decoder,data);if(NT_SUCCESS(status))request->IoStatus.Information=sizeof(GPU_DECODE_OUTPUT);
        } else if(code==GPU_IOCTL_DECODE_DEQUEUE && !inLength && data && outLength==sizeof(GPU_DECODE_COMPLETION)) {
            status=IrisDecodeDequeue(c->Decoder,data);if(NT_SUCCESS(status))request->IoStatus.Information=sizeof(GPU_DECODE_COMPLETION);
        } else if(code==GPU_IOCTL_DECODE_DRAIN && !inLength && !outLength)status=IrisDecodeDrain(c->Decoder);
        KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    } else if(Bridge.VideoClient!=c)status=STATUS_INVALID_HANDLE;
    else if(code==GPU_IOCTL_VIDEO_CLOSE && !inLength && !outLength) {
        KeReleaseMutex(&Bridge.Lock,FALSE);status=CloseVideo();
        KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    } else if(code==GPU_IOCTL_VIDEO_ENCODE && data && inLength==sizeof(GPU_VIDEO_INPUT) &&
              request->MdlAddress && outLength>sizeof(GPU_VIDEO_OUTPUT)) {
        GPU_VIDEO_INPUT input=*(GPU_VIDEO_INPUT *)data;
        if(input.Keyframe<=1 && (!input.Bitrate || input.Bitrate>=64000) && !Bridge.VideoInput) {
            status=STATUS_INVALID_HANDLE;
            for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
                ULONG i=RtlFindSetBits(&c->ImportSlots,1,at);if(i==MAXULONG || i<at)break;at=i+1;
                A830_ALLOCATION *allocation=c->Imports[i];
                if(!allocation || GpuIsDeferred(&c->Deferred,i,TRUE) || allocation->Buffer.Address!=input.Address ||
                   !allocation->Buffer.Contiguous || allocation->Resource.Format!=A830_FORMAT_NV12 ||
                   allocation->Resource.Width!=Bridge.VideoConfig.Width || allocation->Resource.Height!=Bridge.VideoConfig.Height ||
                   allocation->Resource.Pitch!=((Bridge.VideoConfig.Width+127)&~127u))continue;
                GPU_VIDEO_OUTPUT *out=MmGetSystemAddressForMdlSafe(request->MdlAddress,NormalPagePriority|MdlMappingNoExecute);
                if(!out){status=STATUS_INSUFFICIENT_RESOURCES;break;}
                SharedRetain(allocation);Bridge.VideoInput=allocation;
                KeReleaseMutex(&Bridge.Lock,FALSE);
                BOOLEAN keyframe=FALSE;ULONG bytes=0;
                status=IrisEncode(Bridge.Video,&allocation->Buffer,input.Time,input.Keyframe!=0,input.Bitrate,
                    (PUCHAR)(out+1),outLength-sizeof(*out),&bytes,&keyframe);
                KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
                if(NT_SUCCESS(status)) {
                    out->Bytes=bytes;out->Keyframe=keyframe;out->Time=input.Time;
                    request->IoStatus.Information=sizeof(*out)+bytes;
                    SharedRelease(Bridge.VideoInput);Bridge.VideoInput=NULL;
                }
                break;
            }
        }
    }
    KIRQL old;KeAcquireSpinLock(&c->RefLock,&old);
    if(!InterlockedDecrement(&c->PendingRefs)) {
        KeSetEvent(&c->Drained,IO_NO_INCREMENT,FALSE);
        if(Bridge.Adapter)A830WakeDisplay(Bridge.Adapter);
    }
    KeReleaseSpinLock(&c->RefLock,old);KeReleaseMutex(&Bridge.VideoLock,FALSE);return status;
}
static NTSTATUS Dispatch(PDEVICE_OBJECT device,PIRP request) {
    PIO_STACK_LOCATION stack=IoGetCurrentIrpStackLocation(request);
    if(device!=Bridge.Device)return Bridge.Previous[stack->MajorFunction](device,request);
    NTSTATUS status=STATUS_INVALID_DEVICE_REQUEST;request->IoStatus.Information=0;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)status=STATUS_INVALID_DEVICE_STATE;
    else {
        KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
        switch(stack->MajorFunction) {
        case IRP_MJ_CREATE:
            if(!Bridge.Adapter)status=STATUS_DEVICE_NOT_READY;
            else if(request->RequestorMode==KernelMode){stack->FileObject->FsContext=(PVOID)(ULONG_PTR)1;status=STATUS_SUCCESS;}
            else {
                A830_CLIENT *c=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*c),GPU_TAG);
                if(!c)status=STATUS_INSUFFICIENT_RESOURCES;
                else {
                    c->Owner=IoGetRequestorProcess(request);
                    if(!c->Owner){ExFreePoolWithTag(c,GPU_TAG);status=STATUS_INVALID_PARAMETER;}
                    else {
                        InitializeListHead(&c->Sparse);
                        InitializeListHead(&c->ReleasedSparse);
                        RtlInitializeBitMap(&c->BufferSlots,c->BufferBits,GPU_MAX_BUFFERS);
                        RtlInitializeBitMap(&c->ImportSlots,c->ImportBits,GPU_MAX_BUFFERS);
                        ObReferenceObject(c->Owner);c->Lease=++Bridge.NextLease;KeInitializeEvent(&c->Drained,NotificationEvent,TRUE);KeInitializeSpinLock(&c->RefLock);
                        InsertTailList(&Bridge.Clients,&c->Entry);
                        PushEntryList(&Bridge.LeaseBuckets[c->Lease%RTL_NUMBER_OF(Bridge.LeaseBuckets)],&c->LeaseEntry);stack->FileObject->FsContext=c;status=STATUS_SUCCESS;
                    }
                }
            }
            break;
        case IRP_MJ_CLEANUP: {
            A830_CLIENT *c=stack->FileObject->FsContext;
            if(c && c!=(PVOID)(ULONG_PTR)1) {
                DisplayBlank(&Bridge,c,FALSE);
                c->Draining=TRUE;KeReleaseMutex(&Bridge.Lock,FALSE);
                KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
                KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
                status=STATUS_SUCCESS;
                for(PLIST_ENTRY e=Bridge.Clients.Flink;e!=&Bridge.Clients;e=e->Flink) {
                    A830_CLIENT *dependent=CONTAINING_RECORD(e,A830_CLIENT,Entry);BOOLEAN uses=FALSE;
                    for(ULONG i=0;i<RTL_NUMBER_OF(dependent->DecodeSources);i++)if(dependent->DecodeSources[i].Owner==c)uses=TRUE;
                    if(!uses)continue;
                    KeReleaseMutex(&Bridge.Lock,FALSE);status=CloseDecoder(dependent);
                    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
                    if(!NT_SUCCESS(status))break;
                }
                KeReleaseMutex(&Bridge.VideoLock,FALSE);
                if(!NT_SUCCESS(status))break;
                if(Bridge.VideoClient==c || c->Decoder) {
                    c->Draining=TRUE;KeReleaseMutex(&Bridge.Lock,FALSE);
                    KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
                    status=Bridge.VideoClient==c?CloseVideo():STATUS_SUCCESS;
                    if(NT_SUCCESS(status) && c->Decoder)status=CloseDecoder(c);
                    KeReleaseMutex(&Bridge.VideoLock,FALSE);
                    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
                    if(!NT_SUCCESS(status))break;
                }
                c->Draining=TRUE;KeReleaseMutex(&Bridge.Lock,FALSE);
                A830CancelRenderedClient(Bridge.Adapter,c->Owner,c->Lease);
                KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
                DrainClient(c);if(Bridge.Hardware)Cleanup(&Bridge,c);
                PSINGLE_LIST_ENTRY link=&Bridge.LeaseBuckets[c->Lease%RTL_NUMBER_OF(Bridge.LeaseBuckets)];
                while(link->Next && link->Next!=&c->LeaseEntry)link=link->Next;
                if(link->Next)link->Next=c->LeaseEntry.Next;
                RemoveEntryList(&c->Entry);ExFreePoolWithTag(c,GPU_TAG);stack->FileObject->FsContext=NULL;
            }
            status=STATUS_SUCCESS;break;
        }
        case IRP_MJ_CLOSE:status=STATUS_SUCCESS;break;
        case IRP_MJ_DEVICE_CONTROL: {
            A830_CLIENT *c=stack->FileObject->FsContext;
            ULONG code=stack->Parameters.DeviceIoControl.IoControlCode;
            if(code==GPU_IOCTL_DISPLAY_ROTATION && Bridge.Adapter && c) {
                if(stack->Parameters.DeviceIoControl.InputBufferLength || stack->Parameters.DeviceIoControl.OutputBufferLength<sizeof(ULONG) ||
                    !request->AssociatedIrp.SystemBuffer)status=STATUS_INVALID_PARAMETER;
                else {
                    ULONG rotation=(ULONG)ReadAcquire(&Bridge.Adapter->DisplayRotation);
                    if(rotation<1 || rotation>4)status=STATUS_DEVICE_NOT_READY;
                    else {
                        *(PULONG)request->AssociatedIrp.SystemBuffer=rotation;
                        request->IoStatus.Information=sizeof(ULONG);status=STATUS_SUCCESS;
                    }
                }
            } else if(!Bridge.Adapter || !c || c==(PVOID)(ULONG_PTR)1 || !c->Owner || IoGetRequestorProcess(request)!=c->Owner)
                status=STATUS_DEVICE_NOT_READY;
            else {
                status=code==GPU_IOCTL_VIDEO_OPEN || code==GPU_IOCTL_VIDEO_CLOSE || code==GPU_IOCTL_VIDEO_ENCODE ||
                    code==GPU_IOCTL_DECODE_OPEN || code==GPU_IOCTL_DECODE_INPUT || code==GPU_IOCTL_DECODE_OUTPUT || code==GPU_IOCTL_DECODE_DRAIN || code==GPU_IOCTL_DECODE_SURFACE || code==GPU_IOCTL_DECODE_COMPLETE || code==GPU_IOCTL_DECODE_DEQUEUE?
                    VideoIo(c,request,code,stack->Parameters.DeviceIoControl.InputBufferLength,stack->Parameters.DeviceIoControl.OutputBufferLength):
                    Io(&Bridge,c,request,code,stack->Parameters.DeviceIoControl.InputBufferLength,stack->Parameters.DeviceIoControl.OutputBufferLength);
            }
            break;
        }
        }
        KeReleaseMutex(&Bridge.Lock,FALSE);
    }
    request->IoStatus.Status=status;IoCompleteRequest(request,IO_NO_INCREMENT);return status;
}
VOID A830BridgeAttach(A830_ADAPTER *adapter) {
    if(!Bridge.Device)return;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    Bridge.Adapter=adapter;Bridge.Hardware=&adapter->Hardware;
    if(adapter->Hardware.Online)LoadPowerPolicy(&adapter->Hardware);
    adapter->BridgeAttached=TRUE;
    ResumeClock(&Bridge);
    KeReleaseMutex(&Bridge.Lock,FALSE);
}
VOID A830BridgeDetach(A830_ADAPTER *adapter) {
    if(!Bridge.Device)return;
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
    if(Bridge.Adapter==adapter) {
        adapter->BridgeAttached=FALSE;
        PauseClock(&Bridge);
        for(PLIST_ENTRY entry=Bridge.Clients.Flink;entry!=&Bridge.Clients;entry=entry->Flink)
            Cleanup(&Bridge,CONTAINING_RECORD(entry,A830_CLIENT,Entry));
        Bridge.Adapter=NULL;Bridge.Hardware=NULL;
    }
    KeReleaseMutex(&Bridge.Lock,FALSE);
}
static NTSTATUS SetDeviceLabel(PDEVICE_OBJECT device) {
    struct { SYSTEM_MANDATORY_LABEL_ACE Ace; UCHAR Tail[SECURITY_MAX_SID_SIZE]; } entry={0};
    SID_IDENTIFIER_AUTHORITY authority=SECURITY_MANDATORY_LABEL_AUTHORITY;
    PSID sid=(PSID)&entry.Ace.SidStart;
    NTSTATUS status=RtlInitializeSid(sid,&authority,1);if(!NT_SUCCESS(status))return status;
    *RtlSubAuthoritySid(sid,0)=SECURITY_MANDATORY_LOW_RID;
    ULONG bytes=FIELD_OFFSET(SYSTEM_MANDATORY_LABEL_ACE,SidStart)+RtlLengthSid(sid);
    entry.Ace.Header.AceType=SYSTEM_MANDATORY_LABEL_ACE_TYPE;entry.Ace.Header.AceSize=(USHORT)bytes;
    entry.Ace.Mask=SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
    struct { ACL Header; UCHAR Entries[sizeof(entry)]; } sacl={0};
    status=RtlCreateAcl(&sacl.Header,sizeof(ACL)+bytes,ACL_REVISION);
    if(NT_SUCCESS(status))status=RtlAddAce(&sacl.Header,ACL_REVISION,MAXULONG,&entry.Ace,bytes);
    SECURITY_DESCRIPTOR descriptor;
    if(NT_SUCCESS(status))status=RtlCreateSecurityDescriptor(&descriptor,SECURITY_DESCRIPTOR_REVISION);
    if(NT_SUCCESS(status)){descriptor.Control|=SE_SACL_PRESENT;descriptor.Sacl=&sacl.Header;}
    HANDLE handle=NULL;
    if(NT_SUCCESS(status))status=ObOpenObjectByPointer(device,OBJ_KERNEL_HANDLE,NULL,WRITE_OWNER,NULL,KernelMode,&handle);
    if(NT_SUCCESS(status)){status=ZwSetSecurityObject(handle,LABEL_SECURITY_INFORMATION,&descriptor);ZwClose(handle);}
    return status;
}
NTSTATUS A830BridgeInitialize(PDRIVER_OBJECT object) {
    KeInitializeMutex(&Bridge.Lock,0);
    KeInitializeMutex(&Bridge.VideoLock,0);
    InitializeListHead(&Bridge.Clients);
    InitializeListHead(&Bridge.Shared);
    InitializeListHead(&Bridge.DeferredClients);
    InitializeListHead(&Bridge.ReleasedShared);
    ExInitializeRundownProtection(&Bridge.ClockAccess);
    KeInitializeEvent(&Bridge.GovernorStop,NotificationEvent,FALSE);
    UNICODE_STRING name,link,sddl;
    RtlInitUnicodeString(&name,L"\\Device\\QcomGpu");RtlInitUnicodeString(&link,L"\\DosDevices\\QcomGpu");
    RtlInitUnicodeString(&sddl,L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;S-1-5-90-0)(A;;GRGWGX;;;AU)(A;;GRGWGX;;;RC)(A;;GRGWGX;;;S-1-15-2-1)(A;;GRGWGX;;;S-1-15-2-2)");
    static const GUID security={0xe4ce73d1,0x7f02,0x4f0f,{0xa8,0x30,0x89,0xbb,0x4c,0x3d,0x21,0x54}};
    NTSTATUS status=IoCreateDeviceSecure(object,0,&name,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN|FILE_DEVICE_ALLOW_APPCONTAINER_TRAVERSAL,FALSE,&sddl,&security,&Bridge.Device);
    if(!NT_SUCCESS(status))return status;
    SetDeviceLabel(Bridge.Device);
    status=IoCreateSymbolicLink(&link,&name);if(!NT_SUCCESS(status)){IoDeleteDevice(Bridge.Device);Bridge.Device=NULL;return status;}
    for(ULONG i=0;i<RTL_NUMBER_OF(Bridge.Previous);i++){Bridge.Previous[i]=object->MajorFunction[i];object->MajorFunction[i]=Dispatch;}
    OBJECT_ATTRIBUTES attributes;InitializeObjectAttributes(&attributes,NULL,OBJ_KERNEL_HANDLE,NULL,NULL);
    status=PsCreateSystemThread(&Bridge.GovernorThread,SYNCHRONIZE,&attributes,NULL,NULL,Governor,&Bridge);
    if(!NT_SUCCESS(status)){IoDeleteSymbolicLink(&link);IoDeleteDevice(Bridge.Device);Bridge.Device=NULL;return status;}
    ExInitializeNPagedLookasideList(&Bridge.PreparedPool,NULL,NULL,POOL_NX_ALLOCATION,sizeof(A830_PREPARED),GPU_TAG,0);
    Bridge.Device->Flags&=~DO_DEVICE_INITIALIZING;return STATUS_SUCCESS;
}
VOID A830BridgeRemove(VOID) {
    if(Bridge.GovernorThread){KeSetEvent(&Bridge.GovernorStop,IO_NO_INCREMENT,FALSE);ZwWaitForSingleObject(Bridge.GovernorThread,FALSE,NULL);ZwClose(Bridge.GovernorThread);Bridge.GovernorThread=NULL;}
    if(!Bridge.Device || Bridge.DeviceDeleted)return;
    UNICODE_STRING link;RtlInitUnicodeString(&link,L"\\DosDevices\\QcomGpu");IoDeleteSymbolicLink(&link);
    Bridge.DeviceDeleted=TRUE;IoDeleteDevice(Bridge.Device);
}
VOID A830BridgeDestroy(VOID) {
    A830BridgeRemove();Bridge.Device=NULL;
    ExDeleteNPagedLookasideList(&Bridge.PreparedPool);
    if(Bridge.AddressBits){ExFreePoolWithTag(Bridge.AddressBits,GPU_TAG);Bridge.AddressBits=NULL;}
}
NTSTATUS A830Map(A830_ADAPTER *a,GPU_BO *buffer,ULONGLONG address) {
    return a->BridgeAttached?A830BridgeMap(buffer,address):GpuMap(&a->Hardware,0,buffer,address);
}
