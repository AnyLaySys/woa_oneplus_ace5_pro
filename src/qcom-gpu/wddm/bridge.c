#include "adapter.h"
#include "../uapi.h"
#include "../regs.h"
#include <wdmsec.h>
#include <ntstrsafe.h>
static REGHANDLE TraceHandle;
static const GUID TraceProvider={0x78adc911,0xce89,0x4732,{0xaf,0x85,0x6a,0x9c,0x4d,0x23,0x9a,0x11}};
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
typedef struct {
    IRIS *Decoder;
    ULONG Id;
    A830_DECODE_REFERENCE DecodeSources[20];
    A830_ALLOCATION *DecodeShared[20];
} A830_DECODE_SESSION;
struct A830_CLIENT {
    LIST_ENTRY Entry,Sparse,ReleasedSparse,DeferredEntry;
    SINGLE_LIST_ENTRY SparseBuckets[64];
    SINGLE_LIST_ENTRY LeaseEntry;
    ULONG NextSparse;
    PULONG SparseRefs;
    GPU_BO Buffers[GPU_MAX_BUFFERS];
    RTL_BITMAP BufferSlots;
    ULONG BufferBits[GPU_MAX_BUFFERS/32],BufferHint;
    PVOID Maps[GPU_MAX_BUFFERS],StatusMap,DirectWaiterMap;
    PMDL StatusMdl;
    GPU_BO DirectWaiter;
    GPU_DIRECT_WAIT DirectWait;
    PEPROCESS Owner;
    ULONGLONG Lease;
    volatile LONG64 LastFence;
    LONG PendingRefs;
    KSPIN_LOCK RefLock;
    EX_PUSH_LOCK BufferLock;
    KMUTEX ClientLock;
    BOOLEAN Draining,DisplayBlanked;
    KEVENT Drained;
    A830_ALLOCATION *Imports[GPU_MAX_BUFFERS];
    RTL_BITMAP ImportSlots;
    ULONG ImportBits[GPU_MAX_BUFFERS/32],ImportHint;
    BOOLEAN DeferredQueued;
    GPU_DEFERRED_FREE Deferred;
    ULONG DecodeReferences[GPU_MAX_BUFFERS],NextDecoder;
    A830_DECODE_SESSION Sessions[9];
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
    EX_PUSH_LOCK LeaseLock;
    KMUTEX VideoLock;
    FAST_MUTEX AddressLock;
    KSPIN_LOCK DeferredLock;
    RTL_BITMAP Addresses;
    PULONG AddressBits;
    ULONG AddressHint[2],LargeCursor;
    NPAGED_LOOKASIDE_LIST PreparedPool;
    EX_RUNDOWN_REF ClockAccess,FreeRundown;
    BOOLEAN ClockStopped,FreeStopped;
    BOOLEAN DeviceDeleted;
    volatile LONG DeferredPending;
    KEVENT GovernorStop,GovernorWake;
    HANDLE GovernorThread;
    PDRIVER_DISPATCH Previous[IRP_MJ_MAXIMUM_FUNCTION+1];
} A830_BRIDGE;
static BOOLEAN KernelRange(ULONGLONG address,SIZE_T bytes) {
    if(!bytes)return FALSE;
    if(address>=A830_SEGMENT_ADDRESS && address<A830_COMMAND_ADDRESS+A830_COMMAND_BYTES)return bytes<=A830_COMMAND_ADDRESS+A830_COMMAND_BYTES-address;
    return address>=A830_SHARED_ADDRESS && address<A830_SHARED_BASE && bytes<=A830_SHARED_BASE-address;
}
static A830_BRIDGE Bridge;
static __declspec(noinline) VOID LockBridge(VOID){
    KeWaitForSingleObject(&Bridge.Lock,Executive,KernelMode,FALSE,NULL);
}
static __declspec(noinline) VOID UnlockBridge(VOID){
    KeReleaseMutex(&Bridge.Lock,FALSE);
}
static VOID CollectClientDeferred(A830_BRIDGE *g,A830_CLIENT *c,BOOLEAN collectImports,ULONG selfRefs);
static VOID CollectSparse(A830_BRIDGE *g,A830_CLIENT *c);
static VOID CleanupSparse(A830_BRIDGE *g,A830_CLIENT *c);
static NTSTATUS ResetSparse(A830_BRIDGE *g,A830_CLIENT *c);
static VOID CollectSharedPending(VOID);

static BOOLEAN TryEnterClient(A830_CLIENT *c) {
    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&c->BufferLock);
    BOOLEAN ok=!c->Draining;
    if(ok)InterlockedIncrement(&c->PendingRefs);
    ExReleasePushLockShared(&c->BufferLock);
    KeLeaveCriticalRegion();
    return ok;
}
static VOID QueueClientDeferred(A830_BRIDGE *g,A830_CLIENT *c) {
    KIRQL old;KeAcquireSpinLock(&g->DeferredLock,&old);
    if(!c->DeferredQueued){InsertTailList(&g->DeferredClients,&c->DeferredEntry);c->DeferredQueued=TRUE;}
    KeReleaseSpinLock(&g->DeferredLock,old);
}
static VOID UnqueueClientDeferred(A830_BRIDGE *g,A830_CLIENT *c) {
    KIRQL old;KeAcquireSpinLock(&g->DeferredLock,&old);
    if(c->DeferredQueued){RemoveEntryList(&c->DeferredEntry);c->DeferredQueued=FALSE;}
    KeReleaseSpinLock(&g->DeferredLock,old);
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
    if(address>=GPU_CLIENT_VA_BASE && address<GPU_CLIENT_VA_END) {
        ExAcquireFastMutex(&g->AddressLock);
        if(g->AddressBits)RtlClearBits(&g->Addresses,(ULONG)((address-GPU_CLIENT_VA_BASE)>>PAGE_SHIFT),(ULONG)(size>>PAGE_SHIFT));
        ExReleaseFastMutex(&g->AddressLock);
    }
}
static BOOLEAN FenceComplete(GPU *hardware,ULONGLONG fence) {
    if(!hardware || !hardware->Online)return TRUE;
    return GpuCompleted(hardware)>=fence;
}
static VOID BlockClient(A830_CLIENT *c) {
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&c->BufferLock);
    WriteRelease8((volatile CHAR *)&c->Draining,TRUE);
    ExReleasePushLockExclusive(&c->BufferLock);
    KeLeaveCriticalRegion();
}
static VOID ReleaseClientRef(A830_CLIENT *c) {
    KIRQL old;KeAcquireSpinLock(&c->RefLock,&old);
    LONG refs=InterlockedDecrement(&c->PendingRefs);
    if(!refs && ReadAcquire8((volatile CHAR *)&c->Draining))KeSetEvent(&c->Drained,IO_NO_INCREMENT,FALSE);
    KeReleaseSpinLock(&c->RefLock,old);
    if(!refs && Bridge.Adapter && ReadAcquire(&Bridge.DeferredPending))A830WakeDisplay(Bridge.Adapter);
}
static VOID MarkDeferred(A830_BRIDGE *g,A830_CLIENT *c,ULONG slot,BOOLEAN imported) {
    ULONGLONG fence=g->Hardware?g->Hardware->Submitted:0;
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&c->BufferLock);
    BOOLEAN deferred=0!=GpuDeferFree(&c->Deferred,slot,imported,fence);
    ExReleasePushLockExclusive(&c->BufferLock);
    KeLeaveCriticalRegion();
    if(deferred){InterlockedIncrement(&g->DeferredPending);QueueClientDeferred(g,c);}
}
NTSTATUS A830SharedCreate(A830_ALLOCATION *allocation) {
    LockBridge();
    NTSTATUS status=STATUS_DEVICE_NOT_READY;
    if(Bridge.Hardware && Bridge.Hardware->Online) {
        ULONG pitch=allocation->Resource.Pitch,height=allocation->Resource.Height;
        ULONG rows=(height+63)&~63u;
        if(!pitch || rows>GPU_BUFFER_LIMIT/pitch){status=STATUS_INVALID_PARAMETER;goto done;}
        ULONG size=max(allocation->Resource.Size,pitch*rows);
        A830_ADAPTER *a=Bridge.Adapter;
        BOOLEAN scanout=A830ScanoutFormat(allocation->Resource.Format) && A830SourceSize(a,allocation->Resource.Width,height);
        status=allocation->Resource.Format==A830_FORMAT_NV12?
            GpuAllocateContiguous(&allocation->Buffer,size,MmWriteCombined,0xdfffffff,0):
            scanout?A830ScanoutAllocate(a,&allocation->Buffer,size):
            (allocation->Resource.Flags&A830_RESOURCE_OVERLAY) && A830ScanoutFormat(allocation->Resource.Format)?
                GpuAllocateContiguous(&allocation->Buffer,size,MmWriteCombined,MAXULONG,0):STATUS_NOT_SUPPORTED;
        if(!NT_SUCCESS(status) && allocation->Resource.Format!=A830_FORMAT_NV12)status=GpuAllocate(&allocation->Buffer,size);
        if(!NT_SUCCESS(status))goto done;
        allocation->Buffer.NoLlc=scanout || (allocation->Resource.Flags&A830_RESOURCE_OVERLAY)!=0 ||
            allocation->Resource.Format==A830_FORMAT_NV12 || allocation->Resource.Format==A830_FORMAT_P010;
        size=allocation->Buffer.Size;

        ULONGLONG address,mask=size>=0x200000 && allocation->Buffer.Contiguous?0x1fffffull:0;
        PLIST_ENTRY position;
        for(;;) {
            address=A830_SHARED_BASE;
            for(position=Bridge.Shared.Flink;position!=&Bridge.Shared;position=position->Flink) {
                GPU_BO *bo=&CONTAINING_RECORD(position,A830_ALLOCATION,Entry)->Buffer;
                address+=(allocation->Buffer.Physical-address)&mask;
                if(address+size<=bo->Address)break;
                address=bo->Address+bo->Size;
            }
            address+=(allocation->Buffer.Physical-address)&mask;
            if(address+size<=A830_SHARED_END || !mask)break;
            mask=0;
        }
        if(address+size>A830_SHARED_END){if(!A830ScanoutFree(Bridge.Adapter,&allocation->Buffer))GpuFree(&allocation->Buffer);status=STATUS_INSUFFICIENT_RESOURCES;goto done;}
        status=GpuMap(Bridge.Hardware,0,&allocation->Buffer,address);
        if(!NT_SUCCESS(status)){if(!A830ScanoutFree(Bridge.Adapter,&allocation->Buffer))GpuFree(&allocation->Buffer);goto done;}
        InsertTailList(position,&allocation->Entry);
        PushEntryList(SharedBucket(address),&allocation->AddressEntry);
        allocation->References=1;
    }
done:UnlockBridge();return status;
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
        LockBridge();
        Bridge.Video=NULL;Bridge.VideoClient=NULL;
        if(Bridge.VideoInput){SharedRelease(Bridge.VideoInput);Bridge.VideoInput=NULL;CollectSharedPending();}
        UnlockBridge();
    }
    return status;
}
static NTSTATUS CloseDecoder(A830_DECODE_SESSION *c) {
    NTSTATUS status=IrisDelete(c->Decoder);
    if(NT_SUCCESS(status)) {
        LockBridge();
        c->Decoder=NULL;
        for(ULONG i=0;i<RTL_NUMBER_OF(c->DecodeSources);i++)if(c->DecodeSources[i].Owner) {
            A830_DECODE_REFERENCE *r=c->DecodeSources+i;
            r->Owner->DecodeReferences[r->Slot]--;r->Owner=NULL;
        }
        for(ULONG i=0;i<RTL_NUMBER_OF(c->DecodeShared);i++)if(c->DecodeShared[i]){SharedRelease(c->DecodeShared[i]);c->DecodeShared[i]=NULL;}
        CollectSharedPending();
        UnlockBridge();
    }
    return status;
}
static BOOLEAN HasDecoder(A830_CLIENT *c) {
    for(ULONG i=0;i<RTL_NUMBER_OF(c->Sessions);i++)if(c->Sessions[i].Decoder)return TRUE;
    return FALSE;
}
static NTSTATUS CloseDecoders(A830_CLIENT *c,A830_CLIENT *owner) {
    for(ULONG i=0;i<RTL_NUMBER_OF(c->Sessions);i++) {
        A830_DECODE_SESSION *session=c->Sessions+i;
        if(!session->Decoder)continue;
        if(owner) {
            ULONG j=0;
            while(j<RTL_NUMBER_OF(session->DecodeSources) && session->DecodeSources[j].Owner!=owner)j++;
            if(j==RTL_NUMBER_OF(session->DecodeSources))continue;
        }
        NTSTATUS status=CloseDecoder(session);
        if(!NT_SUCCESS(status))return status;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS CloseAllVideo(VOID) {
    NTSTATUS status=CloseVideo();if(!NT_SUCCESS(status))return status;
    LockBridge();
    for(PLIST_ENTRY entry=Bridge.Clients.Flink;entry!=&Bridge.Clients;entry=entry->Flink) {
        A830_CLIENT *c=CONTAINING_RECORD(entry,A830_CLIENT,Entry);
        if(!HasDecoder(c))continue;
        InterlockedIncrement(&c->PendingRefs);
        UnlockBridge();status=CloseDecoders(c,NULL);
        LockBridge();
        ReleaseClientRef(c);
        if(!NT_SUCCESS(status))break;
    }
    UnlockBridge();return status;
}
NTSTATUS A830BridgeCloseVideo(VOID) {
    KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=CloseAllVideo();KeReleaseMutex(&Bridge.VideoLock,FALSE);return status;
}
typedef struct { GPU_BO Buffer; PVOID Map; } A830_DETACHED_BUFFER;
typedef struct {
    WORK_QUEUE_ITEM Work;
    A830_CLIENT *Client;
    PEPROCESS Owner;
    ULONG Count;
    A830_DETACHED_BUFFER Items[64];
} A830_DETACHED_CLIENT_BATCH;
static VOID FreeDetachedClientBatch(A830_DETACHED_CLIENT_BATCH *batch) {
    BOOLEAN attached=FALSE;KAPC_STATE state;
    for(ULONG i=0;i<batch->Count;i++) {
        if(batch->Items[i].Map) {
            if(!attached && PsGetCurrentProcess()!=batch->Owner){KeStackAttachProcess(batch->Owner,&state);attached=TRUE;}
            MmUnmapLockedPages(batch->Items[i].Map,batch->Items[i].Buffer.Mdl);
        }
        GpuFree(&batch->Items[i].Buffer);
    }
    if(attached)KeUnstackDetachProcess(&state);
    ObDereferenceObject(batch->Owner);
    if(batch->Client)ReleaseClientRef(batch->Client);
    ExFreePoolWithTag(batch,GPU_TAG);
}
static VOID FreeDetachedClientWorker(PVOID context) {
    FreeDetachedClientBatch(context);
    ExReleaseRundownProtection(&Bridge.FreeRundown);
}
static VOID ReleaseBufferSlot(A830_BRIDGE *g,A830_CLIENT *c,ULONG i,GPU_BO *bo) {
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&c->BufferLock);
    if(bo)RtlZeroMemory(bo,sizeof(*bo));
    RtlClearBit(&c->BufferSlots,i);
    if(GpuIsDeferred(&c->Deferred,i,FALSE)){GpuClearDeferred(&c->Deferred,i,FALSE);InterlockedDecrement(&g->DeferredPending);}
    ExReleasePushLockExclusive(&c->BufferLock);
    KeLeaveCriticalRegion();
}
static VOID ReleaseClientBuffers(A830_BRIDGE *g,A830_CLIENT *c,BOOLEAN deferredOnly) {
    RTL_BITMAP selected;
    RtlInitializeBitMap(&selected,deferredOnly?c->Deferred.Buffers:c->BufferBits,GPU_MAX_BUFFERS);
    for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
        GPU_BO *buffers[64];ULONGLONG addresses[64];ULONG slots[64],count=0;
        while(at<GPU_MAX_BUFFERS && count<RTL_NUMBER_OF(buffers)) {
            ULONG i=RtlFindSetBits(&selected,1,at);
            if(i==MAXULONG || i<at){at=GPU_MAX_BUFFERS;break;}at=i+1;
            if(deferredOnly?(!GpuIsDeferred(&c->Deferred,i,FALSE) || c->DecodeReferences[i] || (c->SparseRefs && c->SparseRefs[i])):
               (!c->Buffers[i].Mdl && !c->Maps[i] && !GpuIsDeferred(&c->Deferred,i,FALSE)))continue;
            slots[count]=i;buffers[count]=c->Buffers+i;addresses[count]=buffers[count]->Address;count++;
        }
        if(!count)break;
        if(g->Hardware && g->Hardware->Online)GpuUnmapBatch(g->Hardware,0,buffers,count);
        A830_DETACHED_CLIENT_BATCH *batch=deferredOnly?ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*batch),GPU_TAG):NULL;
        if(batch) {
            batch->Owner=c->Owner;ObReferenceObject(batch->Owner);batch->Count=0;batch->Client=NULL;
            for(ULONG n=0;n<count;n++) {
                ULONG i=slots[n];GPU_BO *bo=buffers[n];
                FreeAddress(g,addresses[n],bo->Size);
                if(bo->Mdl || c->Maps[i]) {
                    batch->Items[batch->Count].Buffer=*bo;
                    batch->Items[batch->Count].Map=c->Maps[i];
                    batch->Count++;
                }
                c->Maps[i]=NULL;
                ReleaseBufferSlot(g,c,i,bo);
            }
            if(!batch->Count) {
                ObDereferenceObject(batch->Owner);ExFreePoolWithTag(batch,GPU_TAG);
            } else if(ExAcquireRundownProtection(&g->FreeRundown)) {
                InterlockedIncrement(&c->PendingRefs);
                batch->Client=c;
                ExInitializeWorkItem(&batch->Work,FreeDetachedClientWorker,batch);
                ExQueueWorkItem(&batch->Work,DelayedWorkQueue);
            } else {
                FreeDetachedClientBatch(batch);
            }
            continue;
        }
        BOOLEAN attached=FALSE;KAPC_STATE state;
        for(ULONG n=0;n<count;n++) {
            ULONG i=slots[n];GPU_BO *bo=buffers[n];
            if(c->Maps[i]) {
                if(!attached && PsGetCurrentProcess()!=c->Owner){KeStackAttachProcess(c->Owner,&state);attached=TRUE;}
                MmUnmapLockedPages(c->Maps[i],bo->Mdl);c->Maps[i]=NULL;
            }
            FreeAddress(g,addresses[n],bo->Size);GpuFree(bo);
            ReleaseBufferSlot(g,c,i,NULL);
        }
        if(attached)KeUnstackDetachProcess(&state);
    }
}
static VOID CollectClientDeferred(A830_BRIDGE *g,A830_CLIENT *c,BOOLEAN collectImports,ULONG selfRefs) {
    if(ReadAcquire8((volatile CHAR *)&c->Draining))return;
    if(!c->Deferred.Pending){UnqueueClientDeferred(g,c);return;}
    GPU *hardware=g->Hardware;ULONGLONG completed=hardware?GpuCompleted(hardware):0;
    ULONG refs=(ULONG)InterlockedCompareExchange(&c->PendingRefs,0,0);
    if(refs>selfRefs)refs-=selfRefs;else refs=0;
    if(!GpuDeferredReady(&c->Deferred,refs,hardware && hardware->Online,hardware && hardware->Memory.Cpu,completed))return;
    CollectSparse(g,c);ReleaseClientBuffers(g,c,TRUE);
    if(collectImports) {
        RTL_BITMAP imports;RtlInitializeBitMap(&imports,c->Deferred.Imports,GPU_MAX_BUFFERS);
        for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
            ULONG i=RtlFindSetBits(&imports,1,at);if(i==MAXULONG || i<at)break;at=i+1;
            A830_ALLOCATION *allocation=c->Imports[i];c->Imports[i]=NULL;RtlClearBit(&c->ImportSlots,i);GpuClearDeferred(&c->Deferred,i,TRUE);InterlockedDecrement(&g->DeferredPending);
            if(allocation)SharedRelease(allocation);
        }
    }
    if(!c->Deferred.Pending){c->Deferred.Fence=0;UnqueueClientDeferred(g,c);}
}
VOID A830BridgeCollectShared(VOID) {
    if(!InterlockedCompareExchange(&Bridge.DeferredPending,0,0))return;
    LockBridge();
    A830_CLIENT *clients[32];ULONG count=0;
    KIRQL old;KeAcquireSpinLock(&Bridge.DeferredLock,&old);
    for(PLIST_ENTRY entry=Bridge.DeferredClients.Flink;entry!=&Bridge.DeferredClients && count<RTL_NUMBER_OF(clients);entry=entry->Flink)
        clients[count++]=CONTAINING_RECORD(entry,A830_CLIENT,DeferredEntry);
    KeReleaseSpinLock(&Bridge.DeferredLock,old);
    for(ULONG i=0;i<count;i++) {
        KeWaitForSingleObject(&clients[i]->ClientLock,Executive,KernelMode,FALSE,NULL);
        CollectClientDeferred(&Bridge,clients[i],TRUE,0);
        KeReleaseMutex(&clients[i]->ClientLock,FALSE);
    }
    CollectSharedPending();
    UnlockBridge();
}
VOID A830SharedDestroy(A830_ALLOCATION *allocation) {
    LockBridge();
    SharedRelease(allocation);
    CollectSharedPending();
    UnlockBridge();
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
    A830_BRIDGE *g=context;
    PVOID events[]={&g->GovernorStop,&g->GovernorWake};
    LARGE_INTEGER timeout;
    PLARGE_INTEGER wait=NULL;
    while(KeWaitForMultipleObjects(RTL_NUMBER_OF(events),events,WaitAny,Executive,KernelMode,FALSE,wait,NULL)!=STATUS_WAIT_0) {
        ULONGLONG due=0;
        if(ExAcquireRundownProtection(&g->ClockAccess)) {
            if(g->Hardware)due=GpuGovern(g->Hardware);
            ExReleaseRundownProtection(&g->ClockAccess);
        }
        wait=NULL;
        if(due) {
            ULONGLONG now=GpuNow();
            timeout.QuadPart=due>now?-(LONGLONG)(due-now):0;
            wait=&timeout;
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}
static VOID PauseClock(A830_BRIDGE *g) {
    if(!g->ClockStopped){ExWaitForRundownProtectionRelease(&g->ClockAccess);g->ClockStopped=TRUE;}
}
static VOID ResumeClock(A830_BRIDGE *g) {
    if(g->ClockStopped){ExReInitializeRundownProtection(&g->ClockAccess);g->ClockStopped=FALSE;}
    KeSetEvent(&g->GovernorWake,IO_NO_INCREMENT,FALSE);
}
VOID A830BridgeStopHardware(A830_ADAPTER *a) {
    LockBridge();
    if(Bridge.Adapter==a && Bridge.Hardware==&a->Hardware)PauseClock(&Bridge);
    GpuStop(&a->Hardware);
    UnlockBridge();
}
static NTSTATUS MapUser(PEPROCESS owner,PMDL mdl,MEMORY_CACHING_TYPE cache,ULONG flags,PVOID *map) {
    KAPC_STATE state;BOOLEAN attach=PsGetCurrentProcess()!=owner;
    if(attach)KeStackAttachProcess(owner,&state);
    NTSTATUS status=STATUS_SUCCESS;
    __try {
        *map=MmMapLockedPagesSpecifyCache(mdl,UserMode,cache,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute|flags);
        if(!*map)status=STATUS_INSUFFICIENT_RESOURCES;
    } __except(EXCEPTION_EXECUTE_HANDLER){status=GetExceptionCode();}
    if(attach)KeUnstackDetachProcess(&state);
    return status;
}
static VOID UnmapUser(PEPROCESS owner,PMDL mdl,PVOID map) {
    if(!map)return;
    KAPC_STATE state;BOOLEAN attach=PsGetCurrentProcess()!=owner;
    if(attach)KeStackAttachProcess(owner,&state);
    MmUnmapLockedPages(map,mdl);
    if(attach)KeUnstackDetachProcess(&state);
}
static VOID Cleanup(A830_BRIDGE *g,A830_CLIENT *c) {
    BlockClient(c);
    DisplayBlank(g,c,FALSE);
    if(!c->Owner)return;
    if(!NT_SUCCESS(GpuWait(g->Hardware,g->Hardware->Submitted,10000000))) {
        BOOLEAN stopped=g->ClockStopped;
        PauseClock(g);GpuStop(g->Hardware);if(!stopped)ResumeClock(g);
    }
    if(c->DirectWait.Event) {
        GpuUnregisterDirectWait(g->Hardware,&c->DirectWait);
        ObDereferenceObject(c->DirectWait.Event);c->DirectWait.Event=NULL;
    }
    UnmapUser(c->Owner,c->DirectWaiter.Mdl,c->DirectWaiterMap);c->DirectWaiterMap=NULL;
    GpuFree(&c->DirectWaiter);
    UnmapUser(c->Owner,c->StatusMdl,c->StatusMap);c->StatusMap=NULL;c->StatusMdl=NULL;
    CleanupSparse(g,c);
    ReleaseClientBuffers(g,c,FALSE);
    for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
        ULONG i=RtlFindSetBits(&c->ImportSlots,1,at);if(i==MAXULONG || i<at)break;at=i+1;
        if(c->Imports[i]){SharedRelease(c->Imports[i]);c->Imports[i]=NULL;}
        RtlClearBit(&c->ImportSlots,i);
        if(GpuIsDeferred(&c->Deferred,i,TRUE)){GpuClearDeferred(&c->Deferred,i,TRUE);InterlockedDecrement(&g->DeferredPending);}
    }
    CollectSharedPending();UnqueueClientDeferred(g,c);
    c->Deferred.Fence=0;
    ObDereferenceObject(c->Owner);c->Owner=NULL;
}
static ULONG FindLargeRange(A830_BRIDGE *g,ULONG pages,ULONG count) {
    ULONG end=g->LargeCursor;
    if(end<=pages && end>=count && RtlAreBitsClear(&g->Addresses,end-count,count))return end-count;
    end=pages;
    while(end>=count) {
        ULONG start=0;
        ULONG length=RtlFindLastBackwardRunClear(&g->Addresses,end-1,&start);
        if(!length || start>=end)break;
        if(length>=count && length<=end-start)return start+length-count;
        end=start;
    }
    return MAXULONG;
}
static ULONG FindAddressRange(A830_BRIDGE *g,ULONG begin,ULONG end,ULONG count,ULONG phase,ULONG band) {
    if(count>end-begin)return MAXULONG;
    RTL_BITMAP range;
    RtlInitializeBitMap(&range,g->AddressBits+begin/32,end-begin);
    ULONG hint=g->AddressHint[band],offset=MAXULONG;
    if(phase<512 && !(count&511u) && count+511<=end-begin) {
        ULONG base=RtlFindClearBits(&range,count+511,hint);
        if(base!=MAXULONG)offset=base+((phase-begin-base)&511u);
    }
    if(offset==MAXULONG)offset=RtlFindClearBits(&range,count,hint);
    if(offset==MAXULONG)return MAXULONG;
    g->AddressHint[band]=offset+count==end-begin?0:offset+count;
    return begin+offset;
}
static ULONGLONG Address(A830_BRIDGE *g,ULONGLONG size,ULONGLONG requested,ULONG phase) {
    const ULONG pages=(ULONG)(GPU_CLIENT_VA_SIZE>>PAGE_SHIFT);
    if(!size || (size&(PAGE_SIZE-1)) || size>GPU_CLIENT_VA_SIZE)return 0;
    ULONG count=(ULONG)(size>>PAGE_SHIFT),index=MAXULONG;
    ExAcquireFastMutex(&g->AddressLock);
    if(!g->AddressBits) {
        g->AddressBits=ExAllocatePool2(POOL_FLAG_NON_PAGED,pages/8,GPU_TAG);
        if(!g->AddressBits){ExReleaseFastMutex(&g->AddressLock);return 0;}
        RtlInitializeBitMap(&g->Addresses,g->AddressBits,pages);
    }
    if(requested) {
        if(requested<GPU_CLIENT_VA_BASE || requested>=GPU_CLIENT_VA_END || (requested&(PAGE_SIZE-1)) || size>GPU_CLIENT_VA_END-requested)index=MAXULONG;
        else {
            index=(ULONG)((requested-GPU_CLIENT_VA_BASE)>>PAGE_SHIFT);
            if(!RtlAreBitsClear(&g->Addresses,index,count))index=MAXULONG;
            else RtlSetBits(&g->Addresses,index,count);
        }
    } else {
        const ULONG normal=(ULONG)(GPU_CLIENT_NORMAL_SIZE>>PAGE_SHIFT);
        const ULONG limits[]={0,normal/2,normal};
        // Allocate decoder-sized arrays from the top band first. Do not
        // advance the ordinary image cursor into that band. Both can still
        // fall back to the whole bitmap under pressure.
        if(size>=0x20000000ULL && count<=pages-normal) {
            RTL_BITMAP large;
            RtlInitializeBitMap(&large,g->AddressBits+normal/32,pages-normal);
            ULONG offset=RtlFindClearBits(&large,count,0);
            if(offset!=MAXULONG)index=normal+offset;
        }
        if(index==MAXULONG && count>=2048 && count<=normal) {
            index=FindLargeRange(g,normal,count);
            if(index!=MAXULONG)g->LargeCursor=index;
        }
        ULONG preferred=count>=512?1:0;
        for(ULONG i=0;i<2 && index==MAXULONG;i++) {
            ULONG band=preferred^i;
            index=FindAddressRange(g,limits[band],limits[band+1],count,phase,band);
        }
        if(index==MAXULONG)index=RtlFindClearBits(&g->Addresses,count,0);
        if(index!=MAXULONG)RtlSetBits(&g->Addresses,index,count);
    }
    ExReleaseFastMutex(&g->AddressLock);
    if(index==MAXULONG)return 0;
    return GPU_CLIENT_VA_BASE+((ULONGLONG)index<<PAGE_SHIFT);
}
#include "sparse.inc"
#define A830_PREPARED_LOOKASIDE_COUNT 32
struct A830_PREPARED { A830_CLIENT *Client; ULONG Count; GPU_IB Commands[]; };
static SIZE_T PreparedBytes(ULONG count) {
    return FIELD_OFFSET(A830_PREPARED,Commands)+(SIZE_T)count*sizeof(GPU_IB);
}
static VOID FreePrepared(A830_PREPARED *p) {
    if(p->Count<=A830_PREPARED_LOOKASIDE_COUNT)ExFreeToNPagedLookasideList(&Bridge.PreparedPool,p);
    else ExFreePoolWithTag(p,GPU_TAG);
}
static NTSTATUS PrepareClientCommands(A830_CLIENT *c,const GPU_SUBMIT *entries,ULONG count,GPU_IB *commands) {
    for(ULONG i=0;i<count;i++) {
        const GPU_SUBMIT *v=entries+i;
        if(!v->Handle || v->Handle>GPU_MAX_BUFFERS || v->Reserved || !v->Words || v->Words>0xfffff ||
           (v->Offset&3) || GpuIsDeferred(&c->Deferred,v->Handle-1,FALSE))return STATUS_INVALID_PARAMETER;
        const GPU_BO *bo=c->Buffers+v->Handle-1;
        if(!bo->Mdl || !bo->Address || v->Offset>bo->Size || v->Words>(bo->Size-v->Offset)/4)return STATUS_INVALID_PARAMETER;
        commands[i]=(GPU_IB){bo->Address+v->Offset,v->Words};
    }
    InterlockedIncrement(&c->PendingRefs);
    return STATUS_SUCCESS;
}
NTSTATUS A830Prepare(PEPROCESS process,ULONGLONG lease,const GPU_SUBMIT *entries,ULONG count,A830_PREPARED **out) {
    if(!count || count>GPU_MAX_COMMANDS || KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_PARAMETER;
    A830_PREPARED *p=count<=A830_PREPARED_LOOKASIDE_COUNT?
        ExAllocateFromNPagedLookasideList(&Bridge.PreparedPool):
        ExAllocatePool2(POOL_FLAG_NON_PAGED|POOL_FLAG_UNINITIALIZED,PreparedBytes(count),GPU_TAG);
    if(!p)return STATUS_INSUFFICIENT_RESOURCES;
    p->Count=count;
    NTSTATUS status=STATUS_INVALID_HANDLE;
    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&Bridge.LeaseLock);
    for(PSINGLE_LIST_ENTRY e=Bridge.LeaseBuckets[lease%RTL_NUMBER_OF(Bridge.LeaseBuckets)].Next;e;e=e->Next) {
        A830_CLIENT *c=CONTAINING_RECORD(e,A830_CLIENT,LeaseEntry);
        if(c->Lease!=lease)continue;
        ExAcquirePushLockShared(&c->BufferLock);
        if(c->Owner==process && !c->Draining) {
            status=PrepareClientCommands(c,entries,count,p->Commands);
            if(NT_SUCCESS(status))p->Client=c;
        }
        ExReleasePushLockShared(&c->BufferLock);
        break;
    }
    ExReleasePushLockShared(&Bridge.LeaseLock);
    KeLeaveCriticalRegion();
    if(!NT_SUCCESS(status)){FreePrepared(p);return status;}
    *out=p;return STATUS_SUCCESS;
}
static VOID RecordFence(A830_CLIENT *c,ULONGLONG fence) {
    LONG64 next=(LONG64)fence,previous=ReadNoFence64(&c->LastFence);
    while(next>previous) {
        LONG64 seen=InterlockedCompareExchange64(&c->LastFence,next,previous);
        if(seen==previous)break;
        previous=seen;
    }
}
NTSTATUS A830Issue(A830_PREPARED *p,PULONGLONG fence) {
    ULONGLONG localFence=0;
    NTSTATUS status=GpuSubmitPreparedBatch(Bridge.Hardware,p->Commands,p->Count,0,p->Client->Lease,&localFence);
    if(NT_SUCCESS(status)) {
        RecordFence(p->Client,localFence);
        if(fence)*fence=localFence;
    }
    return status;
}
VOID A830ReleasePrepared(A830_PREPARED *p) {
    if(!p)return;
    ReleaseClientRef(p->Client);
    FreePrepared(p);
}
static VOID DrainClient(A830_CLIENT *c) {
    for(;;) {
        KIRQL old;KeAcquireSpinLock(&c->RefLock,&old);
        LONG refs=ReadAcquire(&c->PendingRefs);
        if(refs)KeClearEvent(&c->Drained);
        KeReleaseSpinLock(&c->RefLock,old);
        if(!refs)return;
        UnlockBridge();
        KeWaitForSingleObject(&c->Drained,Executive,KernelMode,FALSE,NULL);
        LockBridge();
    }
}
static NTSTATUS StartHardware(A830_BRIDGE *g) {
    if(!g->Adapter || !g->Hardware)return STATUS_DEVICE_NOT_READY;
    if(g->Hardware->Online)return STATUS_SUCCESS;
    NTSTATUS status=g->Hardware->Registers?STATUS_SUCCESS:
        GpuBind(g->Hardware,g->Adapter->GpuRegisters,g->Adapter->GpuRegisterSize);
    if(NT_SUCCESS(status)) {
        status=GpuStart(g->Hardware);
        if(NT_SUCCESS(status)) {
            LoadPowerPolicy(g->Hardware);
            GpuWakeGovernor(g->Hardware);
        }
    }
    return status;
}
NTSTATUS A830BridgeReset(VOID) {
    KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=CloseAllVideo();
    if(!NT_SUCCESS(status)){KeReleaseMutex(&Bridge.VideoLock,FALSE);return status;}
    LockBridge();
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
    UnlockBridge();KeReleaseMutex(&Bridge.VideoLock,FALSE);return status;
}
NTSTATUS A830BridgeMap(GPU_BO *bo,ULONGLONG address) {
    if(!bo || !KernelRange(address,bo->Size))
        return STATUS_INVALID_PARAMETER;
    LockBridge();
    NTSTATUS status=StartHardware(&Bridge);
    if(NT_SUCCESS(status))status=GpuMap(Bridge.Hardware,0,bo,address);
    UnlockBridge();return status;
}
NTSTATUS A830BridgeUnmap(GPU_BO *bo) {
    if(!bo || !KernelRange(bo->Address,bo->Size))return STATUS_INVALID_PARAMETER;
    LockBridge();
    NTSTATUS status=STATUS_DEVICE_NOT_READY;
    GPU *hardware=Bridge.Hardware;
    if(Bridge.Adapter && hardware && hardware->Online) {
        ULONGLONG waitFence=hardware->Submitted;
        if(waitFence && !FenceComplete(hardware,waitFence) && ExAcquireRundownProtection(&Bridge.ClockAccess)) {
            UnlockBridge();
            status=GpuWait(hardware,waitFence,10000000);
            ExReleaseRundownProtection(&Bridge.ClockAccess);
            LockBridge();
            if(!Bridge.Adapter || Bridge.Hardware!=hardware || !hardware->Online)status=STATUS_DEVICE_NOT_READY;
        } else status=STATUS_SUCCESS;
        if(NT_SUCCESS(status))GpuUnmap(hardware,0,bo);
        else if(Bridge.Adapter && Bridge.Hardware==hardware && hardware->Online) {
            PauseClock(&Bridge);GpuStop(hardware);ResumeClock(&Bridge);
        }
    }
    UnlockBridge();return status;
}
NTSTATUS A830BridgeExecute(const GPU_COMMAND *commands,ULONG count) {
    if(!commands || !count || count>GPU_MAX_COMMANDS)return STATUS_INVALID_PARAMETER;
    for(ULONG i=0;i<count;i++)if(!commands[i].Buffer ||
        !KernelRange(commands[i].Buffer->Address,commands[i].Buffer->Size))return STATUS_INVALID_PARAMETER;
    LockBridge();
    NTSTATUS status=Bridge.Adapter && Bridge.Hardware?GpuSubmitBatch(Bridge.Hardware,commands,count):STATUS_DEVICE_NOT_READY;
    if(NT_SUCCESS(status))status=GpuWait(Bridge.Hardware,Bridge.Hardware->Submitted,10000000);
    UnlockBridge();return status;
}
NTSTATUS A830BridgeTimestamp(PULONGLONG counter) {
    if(!ExAcquireRundownProtection(&Bridge.ClockAccess))return STATUS_DEVICE_NOT_READY;
    GPU *hardware=Bridge.Hardware;
    NTSTATUS status=hardware?GpuTimestamp(hardware,counter):STATUS_DEVICE_NOT_READY;
    ExReleaseRundownProtection(&Bridge.ClockAccess);return status;
}
static NTSTATUS AllocateClientBuffer(A830_BRIDGE *g,A830_CLIENT *c,ULONG size,BOOLEAN cached,BOOLEAN mapUser,PVOID user,GPU_ALLOCATION *allocation) {
    GPU_BO buffer={0};
    GPU *hardware=g->Hardware;
    PEPROCESS owner=c->Owner;
    PVOID map=NULL;
    ObReferenceObject(owner);
    KeReleaseMutex(&c->ClientLock,FALSE);
    PCWSTR stage=L"pages";
    NTSTATUS status=user?GpuPin(&buffer,user,size):GpuAllocateClient(&buffer,size,cached);
    if(NT_SUCCESS(status) && !user && mapUser){
        stage=L"userMap";status=MapUser(owner,buffer.Mdl,cached?MmCached:MmWriteCombined,0,&map);
    }
    KeWaitForSingleObject(&c->ClientLock,Executive,KernelMode,FALSE,NULL);
    if(NT_SUCCESS(status)) {
        stage=L"slots";
        if(ReadAcquire8((volatile CHAR *)&c->Draining) || hardware!=g->Hardware || !hardware->Online)status=STATUS_DEVICE_NOT_READY;
        else {
            ULONG slot=RtlFindClearBitsAndSet(&c->BufferSlots,1,c->BufferHint);
            if(slot==MAXULONG)status=STATUS_INSUFFICIENT_RESOURCES;
            else {
                ULONGLONG address=Address(g,buffer.Size,0,GpuHugePhase(&buffer));
                if(!address && c->Deferred.Pending) {
                    CollectClientDeferred(g,c,FALSE,1);
                    address=Address(g,buffer.Size,0,GpuHugePhase(&buffer));
                }
                stage=address?L"gpuMap":L"VA";
                status=address?GpuMap(hardware,0,&buffer,address):STATUS_INSUFFICIENT_RESOURCES;
                if(NT_SUCCESS(status)) {
                    KeEnterCriticalRegion();
                    ExAcquirePushLockExclusive(&c->BufferLock);
                    c->Buffers[slot]=buffer;
                    ExReleasePushLockExclusive(&c->BufferLock);
                    KeLeaveCriticalRegion();
                    c->BufferHint=(slot+1)%GPU_MAX_BUFFERS;
                    c->Maps[slot]=map;
                    *allocation=(GPU_ALLOCATION){slot+1,buffer.Size,address,(ULONGLONG)(user?user:map)};
                } else {
                    if(address)FreeAddress(g,address,buffer.Size);
                    RtlClearBit(&c->BufferSlots,slot);
                }
            }
        }
    }
    if(!NT_SUCCESS(status)) {
        if(TraceHandle && EtwProviderEnabled(TraceHandle,2,1)){
            WCHAR message[200];ULONG freePages=0,largest=0,start=0;
            ExAcquireFastMutex(&g->AddressLock);
            if(g->AddressBits){freePages=RtlNumberOfClearBits(&g->Addresses);largest=RtlFindLongestRunClear(&g->Addresses,&start);}
            ExReleaseFastMutex(&g->AddressLock);
            RtlStringCchPrintfW(message,RTL_NUMBER_OF(message),L"KMD %ws nt=%08lx bytes=%lu slots=%lu pending=%u freePages=%lu largest=%lu",stage,(ULONG)status,size,RtlNumberOfSetBits(&c->BufferSlots),c->Deferred.Pending,freePages,largest);
            EtwWriteString(TraceHandle,2,1,NULL,message);
        }
        KeReleaseMutex(&c->ClientLock,FALSE);
        UnmapUser(owner,buffer.Mdl,map);
        GpuFree(&buffer);
        KeWaitForSingleObject(&c->ClientLock,Executive,KernelMode,FALSE,NULL);
    }
    ObDereferenceObject(owner);
    return status;
}
static NTSTATUS DirectIo(A830_BRIDGE *g,A830_CLIENT *c,PIRP request,ULONG inLength,ULONG outLength) {
    if(!c || c==(PVOID)(ULONG_PTR)1 || !c->Owner || IoGetRequestorProcess(request)!=c->Owner)return STATUS_DEVICE_NOT_READY;
    if(!ExAcquireRundownProtection(&g->ClockAccess))return STATUS_DEVICE_NOT_READY;
    NTSTATUS status=STATUS_DEVICE_NOT_READY;
    A830_ADAPTER *a=g->Adapter;GPU *hardware=g->Hardware;
    if(!a || !hardware || !hardware->Online || a->Stopping || a->Failed || hardware->Fault)goto done;
    PVOID data=request->AssociatedIrp.SystemBuffer;
    if(!data || !inLength || inLength%sizeof(GPU_SUBMIT) || outLength<sizeof(ULONGLONG)){
        status=STATUS_INVALID_PARAMETER;goto done;
    }
    ULONG count=inLength/sizeof(GPU_SUBMIT);
    if(count>GPU_MAX_COMMANDS){status=STATUS_INVALID_PARAMETER;goto done;}
    const GPU_SUBMIT *entries=(const GPU_SUBMIT *)data;
    GPU_IB local[32],*ibs=local;
    if(count>RTL_NUMBER_OF(local)) {
        ibs=ExAllocatePool2(POOL_FLAG_NON_PAGED|POOL_FLAG_UNINITIALIZED,(SIZE_T)count*sizeof(*ibs),GPU_TAG);
        if(!ibs){status=STATUS_INSUFFICIENT_RESOURCES;goto done;}
    }
    status=STATUS_DEVICE_NOT_READY;
    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&c->BufferLock);
    if(!c->Draining)status=PrepareClientCommands(c,entries,count,ibs);
    ExReleasePushLockShared(&c->BufferLock);
    KeLeaveCriticalRegion();
    if(NT_SUCCESS(status)) {
        ULONGLONG hwFence=0;
        for(ULONG attempt=0;attempt<4;attempt++) {
            status=GpuSubmitPreparedBatch(hardware,ibs,count,0,c->Lease,&hwFence);
            if(status!=STATUS_DEVICE_BUSY)break;
            ULONGLONG target=hardware->Submitted>16?hardware->Submitted-16:1;
            if(!NT_SUCCESS(GpuWait(hardware,target,1000000)))break;
        }
        if(NT_SUCCESS(status)) {
            RecordFence(c,hwFence);
            *(PULONGLONG)data=hwFence;
            request->IoStatus.Information=sizeof(ULONGLONG);
        }
        ReleaseClientRef(c);
    }
    if(ibs!=local)ExFreePoolWithTag(ibs,GPU_TAG);
done:
    ExReleaseRundownProtection(&g->ClockAccess);
    return status;
}
static BOOLEAN IsClientFastCode(ULONG code) {
    return code==GPU_IOCTL_ALLOC || code==GPU_IOCTL_ALLOC_CACHED || code==GPU_IOCTL_ALLOC_DEVICE ||
           code==GPU_IOCTL_FREE || code==GPU_IOCTL_MAP || code==GPU_IOCTL_PIN || code==GPU_IOCTL_FENCE_READ ||
           code==GPU_IOCTL_SPARSE_CAPS || code==GPU_IOCTL_VA_RESERVE || code==GPU_IOCTL_VA_RELEASE || code==GPU_IOCTL_VA_BIND;
}
static NTSTATUS ClientFastIo(A830_BRIDGE *g,A830_CLIENT *c,PIRP request,ULONG code,ULONG inLength,ULONG outLength) {
    if(!c || c==(PVOID)(ULONG_PTR)1 || !c->Owner || IoGetRequestorProcess(request)!=c->Owner)return STATUS_DEVICE_NOT_READY;
    if(!ExAcquireRundownProtection(&g->ClockAccess))return STATUS_DEVICE_NOT_READY;
    if(!TryEnterClient(c)){ExReleaseRundownProtection(&g->ClockAccess);return STATUS_DEVICE_NOT_READY;}
    PVOID in=request->AssociatedIrp.SystemBuffer,out=in;ULONG_PTR bytes=0;NTSTATUS status=STATUS_INVALID_PARAMETER;
    if((inLength || outLength) && !in)goto exit;
    KeWaitForSingleObject(&c->ClientLock,Executive,KernelMode,FALSE,NULL);
    if(!g->Adapter || !g->Hardware)status=STATUS_DEVICE_NOT_READY;
    else if(code==GPU_IOCTL_SPARSE_CAPS || code==GPU_IOCTL_VA_RESERVE || code==GPU_IOCTL_VA_RELEASE || code==GPU_IOCTL_VA_BIND) {
        status=SparseIo(g,c,request,code,inLength,outLength);
        bytes=request->IoStatus.Information;
    } else if(!g->Hardware->Online)status=STATUS_DEVICE_NOT_READY;
    else if((code==GPU_IOCTL_ALLOC || code==GPU_IOCTL_ALLOC_CACHED || code==GPU_IOCTL_ALLOC_DEVICE) && inLength==sizeof(ULONG) && outLength>=sizeof(GPU_ALLOCATION)) {
        ULONG size=*(PULONG)in;GPU_ALLOCATION allocation;
        status=AllocateClientBuffer(g,c,size,code==GPU_IOCTL_ALLOC_CACHED,code!=GPU_IOCTL_ALLOC_DEVICE,NULL,&allocation);
        if(NT_SUCCESS(status)){*(GPU_ALLOCATION *)out=allocation;bytes=sizeof(allocation);}
    } else if(code==GPU_IOCTL_MAP && inLength==sizeof(ULONG) && outLength>=sizeof(ULONGLONG)) {
        ULONG id=*(PULONG)in;
        if(id && id<=RTL_NUMBER_OF(c->Buffers) && c->Buffers[id-1].Mdl && !GpuIsDeferred(&c->Deferred,id-1,FALSE)) {
            ULONG slot=id-1;
            if(c->Maps[slot]) {
                *(PULONGLONG)out=(ULONGLONG)c->Maps[slot];bytes=sizeof(ULONGLONG);status=STATUS_SUCCESS;
            } else {
                PMDL mdl=c->Buffers[slot].Mdl;BOOLEAN cached=c->Buffers[slot].Cached;PEPROCESS owner=c->Owner;
                PVOID map=NULL;
                ObReferenceObject(owner);
                KeReleaseMutex(&c->ClientLock,FALSE);
                status=MapUser(owner,mdl,cached?MmCached:MmWriteCombined,0,&map);
                KeWaitForSingleObject(&c->ClientLock,Executive,KernelMode,FALSE,NULL);
                PVOID extra=NULL;
                if(NT_SUCCESS(status)) {
                    if(ReadAcquire8((volatile CHAR *)&c->Draining) || c->Buffers[slot].Mdl!=mdl || GpuIsDeferred(&c->Deferred,slot,FALSE)) {
                        extra=map;status=STATUS_DEVICE_NOT_READY;
                    } else if(c->Maps[slot]) {
                        extra=map;*(PULONGLONG)out=(ULONGLONG)c->Maps[slot];bytes=sizeof(ULONGLONG);
                    } else {
                        c->Maps[slot]=map;*(PULONGLONG)out=(ULONGLONG)map;bytes=sizeof(ULONGLONG);
                    }
                }
                if(extra) {
                    KeReleaseMutex(&c->ClientLock,FALSE);
                    UnmapUser(owner,mdl,extra);
                    KeWaitForSingleObject(&c->ClientLock,Executive,KernelMode,FALSE,NULL);
                }
                ObDereferenceObject(owner);
            }
        }
    } else if(code==GPU_IOCTL_PIN) {
        if(!inLength && !outLength)status=STATUS_SUCCESS;
        else if(inLength==sizeof(GPU_PIN) && outLength>=sizeof(GPU_ALLOCATION) && PsGetCurrentProcess()==c->Owner) {
            const GPU_PIN pin=*(GPU_PIN *)in;
            if(pin.Address && pin.Size && !((pin.Address|pin.Size)&(PAGE_SIZE-1)) &&
               pin.Size<=GPU_MAX_SHARED_SIZE && pin.Address<=(ULONG_PTR)MmHighestUserAddress &&
               pin.Size-1<=(ULONG_PTR)MmHighestUserAddress-pin.Address) {
                GPU_ALLOCATION allocation;
                status=AllocateClientBuffer(g,c,(ULONG)pin.Size,TRUE,FALSE,(PVOID)(ULONG_PTR)pin.Address,&allocation);
                if(NT_SUCCESS(status)){*(GPU_ALLOCATION *)out=allocation;bytes=sizeof(allocation);}
            }
        }
    } else if(code==GPU_IOCTL_FENCE_READ && inLength==sizeof(ULONGLONG) && outLength>=sizeof(ULONGLONG)) {
        ULONGLONG address=*(PULONGLONG)in;
        if(!(address&7)) {
            status=STATUS_INVALID_ADDRESS;
            for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
                ULONG i=RtlFindSetBits(&c->BufferSlots,1,at);if(i==MAXULONG || i<at)break;at=i+1;
                GPU_BO *bo=c->Buffers+i;
                if(!bo->Mdl || GpuIsDeferred(&c->Deferred,i,FALSE) || address<bo->Address ||
                   address-bo->Address>bo->Size || sizeof(ULONGLONG)>bo->Size-(address-bo->Address))continue;
                if(bo->Cached){status=STATUS_NOT_SUPPORTED;break;}
                PUCHAR map=MmMapLockedPagesSpecifyCache(bo->Mdl,KernelMode,MmWriteCombined,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute);
                if(!map){status=STATUS_INSUFFICIENT_RESOURCES;break;}
                *(PULONGLONG)out=(ULONGLONG)ReadAcquire64((volatile LONG64 *)(map+(SIZE_T)(address-bo->Address)));
                MmUnmapLockedPages(map,bo->Mdl);
                bytes=sizeof(ULONGLONG);status=STATUS_SUCCESS;break;
            }
        }
    } else if(code==GPU_IOCTL_FREE && inLength==sizeof(ULONG)) {
        ULONG id=*(PULONG)in;
        if(id && id<=RTL_NUMBER_OF(c->Buffers) && c->Buffers[id-1].Mdl && !GpuIsDeferred(&c->Deferred,id-1,FALSE)) {
            MarkDeferred(g,c,id-1,FALSE);CollectClientDeferred(g,c,FALSE,1);
            if(c->Deferred.Pending && g->Adapter)A830WakeDisplay(g->Adapter);
            status=STATUS_SUCCESS;
        }
    }
    KeReleaseMutex(&c->ClientLock,FALSE);
    request->IoStatus.Information=bytes;
exit:
    ReleaseClientRef(c);
    ExReleaseRundownProtection(&g->ClockAccess);
    return status;
}
static NTSTATUS Io(A830_BRIDGE *g,A830_CLIENT *c,PIRP request,ULONG code,ULONG inLength,ULONG outLength) {
    PVOID in=request->AssociatedIrp.SystemBuffer,out=in;ULONG_PTR bytes=0;NTSTATUS status=STATUS_INVALID_PARAMETER;
    if((inLength || outLength) && !in)return STATUS_INVALID_PARAMETER;
    if(code==GPU_IOCTL_AOD_GET || code==GPU_IOCTL_AOD_SET) {
        BOOLEAN write=code==GPU_IOCTL_AOD_SET;
        ULONG size=write?inLength:outLength;
        if((write?outLength:inLength) || !GpuAodSettingsBytes(size))
            return STATUS_INVALID_PARAMETER;
        status=A830AodSettings(g->Adapter,in,size,write);
        if(NT_SUCCESS(status) && !write)request->IoStatus.Information=size;
        return status;
    }
    if(code==GPU_IOCTL_AOD_FONT) {
        status=A830AodFont(g->Adapter,in,inLength,outLength);
        if(NT_SUCCESS(status))request->IoStatus.Information=outLength;
        return status;
    }
    if(code==GPU_IOCTL_DISPLAY_BLANK) {
        if(inLength!=sizeof(ULONG) || outLength || *(PULONG)in>1)return STATUS_INVALID_PARAMETER;
        DisplayBlank(g,c,(BOOLEAN)*(PULONG)in);return STATUS_SUCCESS;
    }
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
        KeWaitForSingleObject(&c->ClientLock,Executive,KernelMode,FALSE,NULL);
        MarkDeferred(g,c,slot,TRUE);CollectClientDeferred(g,c,TRUE,0);
        KeReleaseMutex(&c->ClientLock,FALSE);
        if(c->Deferred.Pending && g->Adapter)A830WakeDisplay(g->Adapter);
        status=STATUS_SUCCESS;
    } else if(code==GPU_IOCTL_DIRECT_EVENT && inLength==sizeof(ULONGLONG) && outLength>=sizeof(ULONGLONG)) {
        if(!c->DirectWait.Event) {
            HANDLE handle=(HANDLE)(ULONG_PTR)*(PULONGLONG)in;
            PKEVENT event;
            status=ObReferenceObjectByHandle(handle,EVENT_MODIFY_STATE,*ExEventObjectType,request->RequestorMode,(PVOID *)&event,NULL);
            if(!NT_SUCCESS(status))return status;
            status=GpuAllocateCached(&c->DirectWaiter,PAGE_SIZE);
            if(NT_SUCCESS(status))status=MapUser(c->Owner,c->DirectWaiter.Mdl,MmCached,0,&c->DirectWaiterMap);
            if(NT_SUCCESS(status)) {
                c->DirectWait.Event=event;
                c->DirectWait.Flag=(volatile LONG *)c->DirectWaiter.Cpu;
                status=GpuRegisterDirectWait(g->Hardware,&c->DirectWait);
            }
            if(!NT_SUCCESS(status)) {
                UnmapUser(c->Owner,c->DirectWaiter.Mdl,c->DirectWaiterMap);c->DirectWaiterMap=NULL;
                GpuFree(&c->DirectWaiter);
                c->DirectWait.Event=NULL;c->DirectWait.Flag=NULL;
                ObDereferenceObject(event);
                return status;
            }
        }
        *(PULONGLONG)out=(ULONGLONG)c->DirectWaiterMap;bytes=sizeof(ULONGLONG);status=STATUS_SUCCESS;
    } else if(code==GPU_IOCTL_STATUS_MAP && !inLength && outLength>=sizeof(ULONGLONG)) {
        if(!g->Hardware->StatusBuffer.Mdl)return STATUS_DEVICE_NOT_READY;
        if(!c->StatusMap) {
            status=MapUser(c->Owner,g->Hardware->StatusBuffer.Mdl,MmCached,MdlMappingNoWrite,&c->StatusMap);
            if(!NT_SUCCESS(status))return status;
            c->StatusMdl=g->Hardware->StatusBuffer.Mdl;
        }
        *(PULONGLONG)out=(ULONGLONG)c->StatusMap;bytes=sizeof(ULONGLONG);status=STATUS_SUCCESS;
    } else if(code==GPU_IOCTL_SUSPEND_COUNT && outLength>=sizeof(ULONG)) {
        *(PULONG)out=ReadAcquire(&g->Hardware->SuspendCount);bytes=sizeof(ULONG);status=STATUS_SUCCESS;
    } else if(code==GPU_IOCTL_QUERY && outLength>=sizeof(GPU_INFO)) {
        const GPU_INFO info={GPU_UAPI_VERSION,0x44050001,g->Hardware->Fault,(Gr(g->Hardware,0x27c00)>>2)&1};
        RtlCopyMemory(out,&info,sizeof(info));bytes=sizeof(info);status=STATUS_SUCCESS;
    } else if(code==GPU_IOCTL_CLIENT_LEASE && !inLength && outLength>=sizeof(ULONGLONG)) {
        *(PULONGLONG)out=c->Lease;bytes=sizeof(ULONGLONG);status=STATUS_SUCCESS;
    }
    request->IoStatus.Information=bytes;return status;
}
static NTSTATUS VideoIo(A830_CLIENT *c,PIRP request,ULONG code,ULONG inLength,ULONG outLength) {
    if(c->Draining)return STATUS_DEVICE_NOT_READY;
    InterlockedIncrement(&c->PendingRefs);
    UnlockBridge();
    KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
    LockBridge();
    NTSTATUS status=STATUS_INVALID_PARAMETER;
    PVOID data=request->AssociatedIrp.SystemBuffer;
    ULONG id=0;
    if(code==GPU_IOCTL_DECODE_FRAME && data && inLength>=sizeof(GPU_DECODE_FRAME))id=((GPU_DECODE_FRAME *)data)->Input.Reserved;
    if(code==GPU_IOCTL_VIDEO_CLOSE && data && inLength==sizeof(ULONG))id=*(ULONG *)data;
    ULONG sessionSlot=id&15;
    A830_DECODE_SESSION *session=sessionSlot<RTL_NUMBER_OF(c->Sessions)?c->Sessions+sessionSlot:NULL;
    if(code==GPU_IOCTL_DECODE_OPEN && data && inLength==sizeof(GPU_DECODE_CONFIG) && outLength==sizeof(ULONG)) {
        session=NULL;
        for(ULONG i=1;i<RTL_NUMBER_OF(c->Sessions);i++)if(!c->Sessions[i].Decoder){session=c->Sessions+i;break;}
    }
    if(!Bridge.Adapter || !Bridge.Hardware || !Bridge.Hardware->Online || Bridge.Adapter->Stopping || c->Draining)status=STATUS_DEVICE_NOT_READY;
    else if(id && (!session || !session->Decoder || session->Id!=id))status=STATUS_INVALID_HANDLE;
    else if(code==GPU_IOCTL_VIDEO_OPEN && data && inLength==sizeof(GPU_VIDEO_CONFIG) && !outLength) {
        if(Bridge.Video || HasDecoder(c))status=STATUS_DEVICE_BUSY;
        else {
            Bridge.VideoConfig=*(GPU_VIDEO_CONFIG *)data;Bridge.VideoClient=c;
            UnlockBridge();
            status=IrisCreate(Bridge.Hardware,Bridge.Device->DriverObject,&Bridge.Video);
            if(NT_SUCCESS(status))status=IrisStart(Bridge.Video,&Bridge.VideoConfig);
            if(!NT_SUCCESS(status)) {
                NTSTATUS closed=CloseVideo();if(!NT_SUCCESS(closed))status=closed;
            }
            LockBridge();
        }
    } else if(code==GPU_IOCTL_DECODE_OPEN && data && inLength==sizeof(GPU_DECODE_CONFIG) && (!outLength || outLength==sizeof(ULONG))) {
        if(!session || session->Decoder || Bridge.VideoClient==c)status=STATUS_DEVICE_BUSY;
        else {
            GPU_DECODE_CONFIG config=*(GPU_DECODE_CONFIG *)data;
            UnlockBridge();
            status=IrisCreate(Bridge.Hardware,Bridge.Device->DriverObject,&session->Decoder);
            if(NT_SUCCESS(status))status=IrisDecodeStart(session->Decoder,&config);
            if(NT_SUCCESS(status) && outLength) {
                session->Id=(++c->NextDecoder<<4)|(ULONG)(session-c->Sessions);
                *(ULONG *)data=session->Id;
                request->IoStatus.Information=sizeof(ULONG);
            }
            if(!NT_SUCCESS(status) && session->Decoder){NTSTATUS closed=CloseDecoder(session);if(!NT_SUCCESS(closed))status=closed;}
            LockBridge();
        }
    } else if(session->Decoder && data &&
              ((code==GPU_IOCTL_DECODE_SURFACE && inLength==sizeof(GPU_DECODE_SURFACE) && !outLength) ||
               (code==GPU_IOCTL_DECODE_FRAME && inLength>sizeof(GPU_DECODE_FRAME) && outLength==sizeof(GPU_DECODE_OUTPUT) &&
                ((GPU_DECODE_FRAME *)data)->Input.Bytes==inLength-sizeof(GPU_DECODE_FRAME)))) {
        GPU_DECODE_SURFACE surface=*(GPU_DECODE_SURFACE *)data;GPU_BO *source=NULL;
        status=STATUS_INVALID_ADDRESS;
        for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
            ULONG i=RtlFindSetBits(&c->ImportSlots,1,at);if(i==MAXULONG || i<at)break;at=i+1;
            A830_ALLOCATION *shared=c->Imports[i];
            if(!shared || GpuIsDeferred(&c->Deferred,i,TRUE) || shared->Buffer.Address!=surface.Address ||
               (shared->Resource.Format!=A830_FORMAT_NV12 && shared->Resource.Format!=A830_FORMAT_P010))continue;
            ULONG ref=0;
            while(ref<RTL_NUMBER_OF(session->DecodeShared) && session->DecodeShared[ref] && session->DecodeShared[ref]!=shared)ref++;
            if(ref==RTL_NUMBER_OF(session->DecodeShared)){status=STATUS_INSUFFICIENT_RESOURCES;goto surfaceDone;}
            if(!session->DecodeShared[ref]){session->DecodeShared[ref]=shared;SharedRetain(shared);}
            status=GpuWait(Bridge.Hardware,Bridge.Hardware->Submitted,10000000);
            if(!NT_SUCCESS(status))goto surfaceDone;
            source=&shared->Buffer;goto surfaceDone;
        }
        for(PLIST_ENTRY e=Bridge.Clients.Flink;e!=&Bridge.Clients;e=e->Flink) {
            A830_CLIENT *owner=CONTAINING_RECORD(e,A830_CLIENT,Entry);
            if(owner->Owner!=c->Owner || ReadAcquire8((volatile CHAR *)&owner->Draining))continue;
            KeWaitForSingleObject(&owner->ClientLock,Executive,KernelMode,FALSE,NULL);
            for(ULONG at=0;at<GPU_MAX_BUFFERS;) {
                ULONG slot=RtlFindSetBits(&owner->BufferSlots,1,at);if(slot==MAXULONG || slot<at)break;at=slot+1;
                GPU_BO *bo=owner->Buffers+slot;
                if(!bo->Mdl || GpuIsDeferred(&owner->Deferred,slot,FALSE) || bo->Address!=surface.Address ||
                   surface.Offset>bo->Size || surface.ChromaOffset>bo->Size)continue;
                ULONG ref=0;
                while(ref<RTL_NUMBER_OF(session->DecodeSources) && session->DecodeSources[ref].Owner &&
                     !(session->DecodeSources[ref].Owner==owner && session->DecodeSources[ref].Slot==slot))ref++;
                if(ref==RTL_NUMBER_OF(session->DecodeSources)){status=STATUS_INSUFFICIENT_RESOURCES;KeReleaseMutex(&owner->ClientLock,FALSE);goto surfaceDone;}
                if(!session->DecodeSources[ref].Owner){session->DecodeSources[ref].Owner=owner;session->DecodeSources[ref].Slot=slot;owner->DecodeReferences[slot]++;}
                source=bo;KeReleaseMutex(&owner->ClientLock,FALSE);goto surfaceDone;
            }
            KeReleaseMutex(&owner->ClientLock,FALSE);
        }
surfaceDone:
        if(source) {
            UnlockBridge();
            status=IrisDecodeSurface(session->Decoder,source,&surface);
            if(code==GPU_IOCTL_DECODE_FRAME && NT_SUCCESS(status)) {
                GPU_DECODE_FRAME *frame=data;
                status=IrisDecodeInput(session->Decoder,(PUCHAR)(frame+1),frame->Input.Bytes,frame->Input.Time);
                if(NT_SUCCESS(status))status=IrisDecodeComplete(session->Decoder,data);
                if(NT_SUCCESS(status))request->IoStatus.Information=sizeof(GPU_DECODE_OUTPUT);
            }
            LockBridge();
        }
    } else if(session->Decoder) {
        UnlockBridge();
        if(code==GPU_IOCTL_VIDEO_CLOSE && (!inLength || id) && !outLength)status=CloseDecoder(session);
        else if(code==GPU_IOCTL_DECODE_INPUT && data && inLength>sizeof(GPU_DECODE_INPUT) && !outLength) {
            GPU_DECODE_INPUT *input=data;
            if(!input->Reserved && input->Bytes==inLength-sizeof(*input))
                status=IrisDecodeInput(session->Decoder,(PUCHAR)(input+1),input->Bytes,input->Time);
        } else if(code==GPU_IOCTL_DECODE_OUTPUT && !inLength && request->MdlAddress && outLength>sizeof(GPU_DECODE_OUTPUT)) {
            GPU_DECODE_OUTPUT *output=MmGetSystemAddressForMdlSafe(request->MdlAddress,NormalPagePriority|MdlMappingNoExecute);
            if(output){ULONG bytes=0;status=IrisDecodeOutput(session->Decoder,output,outLength,&bytes);if(NT_SUCCESS(status))request->IoStatus.Information=bytes;}
            else status=STATUS_INSUFFICIENT_RESOURCES;
        } else if(code==GPU_IOCTL_DECODE_DEQUEUE && !inLength && data && outLength==sizeof(GPU_DECODE_COMPLETION)) {
            status=IrisDecodeDequeue(session->Decoder,data);if(NT_SUCCESS(status))request->IoStatus.Information=sizeof(GPU_DECODE_COMPLETION);
        } else if(code==GPU_IOCTL_DECODE_DRAIN && !inLength && !outLength)status=IrisDecodeDrain(session->Decoder);
        LockBridge();
    } else if(Bridge.VideoClient!=c)status=STATUS_INVALID_HANDLE;
    else if(code==GPU_IOCTL_VIDEO_CLOSE && !inLength && !outLength) {
        UnlockBridge();status=CloseVideo();
        LockBridge();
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
                UnlockBridge();
                BOOLEAN keyframe=FALSE;ULONG bytes=0;
                status=IrisEncode(Bridge.Video,&allocation->Buffer,input.Time,input.Keyframe!=0,input.Bitrate,
                    (PUCHAR)(out+1),outLength-sizeof(*out),&bytes,&keyframe);
                LockBridge();
                if(NT_SUCCESS(status)) {
                    out->Bytes=bytes;out->Keyframe=keyframe;out->Time=input.Time;
                    request->IoStatus.Information=sizeof(*out)+bytes;
                    SharedRelease(Bridge.VideoInput);Bridge.VideoInput=NULL;
                }
                break;
            }
        }
    }
    ReleaseClientRef(c);KeReleaseMutex(&Bridge.VideoLock,FALSE);
    return status;
}
static NTSTATUS Dispatch(PDEVICE_OBJECT device,PIRP request) {
    PIO_STACK_LOCATION stack=IoGetCurrentIrpStackLocation(request);
    if(device!=Bridge.Device)return Bridge.Previous[stack->MajorFunction](device,request);
    NTSTATUS status=STATUS_INVALID_DEVICE_REQUEST;request->IoStatus.Information=0;
    ULONG code=0,input=0,output=0;
    if(stack->MajorFunction==IRP_MJ_DEVICE_CONTROL || stack->MajorFunction==IRP_MJ_INTERNAL_DEVICE_CONTROL){
        code=stack->Parameters.DeviceIoControl.IoControlCode;
        input=stack->Parameters.DeviceIoControl.InputBufferLength;
        output=stack->Parameters.DeviceIoControl.OutputBufferLength;
    }
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)status=STATUS_INVALID_DEVICE_STATE;
    else if(stack->MajorFunction==IRP_MJ_DEVICE_CONTROL && (code==GPU_IOCTL_DIRECT_SUBMIT || IsClientFastCode(code))){
        A830_CLIENT *client=stack->FileObject->FsContext;
        status=code==GPU_IOCTL_DIRECT_SUBMIT?DirectIo(&Bridge,client,request,input,output):
            ClientFastIo(&Bridge,client,request,code,input,output);
    } else {
        LockBridge();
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
                        ExInitializePushLock(&c->BufferLock);
                        KeInitializeMutex(&c->ClientLock,0);
                        InsertTailList(&Bridge.Clients,&c->Entry);
                        KeEnterCriticalRegion();
                        ExAcquirePushLockExclusive(&Bridge.LeaseLock);
                        PushEntryList(&Bridge.LeaseBuckets[c->Lease%RTL_NUMBER_OF(Bridge.LeaseBuckets)],&c->LeaseEntry);
                        ExReleasePushLockExclusive(&Bridge.LeaseLock);
                        KeLeaveCriticalRegion();
                        stack->FileObject->FsContext=c;status=STATUS_SUCCESS;
                    }
                }
            }
            break;
        case IRP_MJ_CLEANUP: {
            A830_CLIENT *c=stack->FileObject->FsContext;
            if(c && c!=(PVOID)(ULONG_PTR)1) {
                DisplayBlank(&Bridge,c,FALSE);
                BlockClient(c);UnlockBridge();
                KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
                LockBridge();
                status=STATUS_SUCCESS;
                for(PLIST_ENTRY e=Bridge.Clients.Flink;e!=&Bridge.Clients;e=e->Flink) {
                    A830_CLIENT *dependent=CONTAINING_RECORD(e,A830_CLIENT,Entry);
                    if(!HasDecoder(dependent))continue;
                    UnlockBridge();status=CloseDecoders(dependent,c);
                    LockBridge();
                    if(!NT_SUCCESS(status))break;
                }
                KeReleaseMutex(&Bridge.VideoLock,FALSE);
                if(!NT_SUCCESS(status))break;
                if(Bridge.VideoClient==c || HasDecoder(c)) {
                    UnlockBridge();
                    KeWaitForSingleObject(&Bridge.VideoLock,Executive,KernelMode,FALSE,NULL);
                    status=Bridge.VideoClient==c?CloseVideo():STATUS_SUCCESS;
                    if(NT_SUCCESS(status) && HasDecoder(c))status=CloseDecoders(c,NULL);
                    KeReleaseMutex(&Bridge.VideoLock,FALSE);
                    LockBridge();
                    if(!NT_SUCCESS(status))break;
                }
                UnlockBridge();
                A830CancelRenderedClient(Bridge.Adapter,c->Owner,c->Lease);
                LockBridge();
                DrainClient(c);if(Bridge.Hardware)Cleanup(&Bridge,c);
                KeEnterCriticalRegion();
                ExAcquirePushLockExclusive(&Bridge.LeaseLock);
                PSINGLE_LIST_ENTRY link=&Bridge.LeaseBuckets[c->Lease%RTL_NUMBER_OF(Bridge.LeaseBuckets)];
                while(link->Next && link->Next!=&c->LeaseEntry)link=link->Next;
                if(link->Next)link->Next=c->LeaseEntry.Next;
                ExReleasePushLockExclusive(&Bridge.LeaseLock);
                KeLeaveCriticalRegion();
                RemoveEntryList(&c->Entry);ExFreePoolWithTag(c,GPU_TAG);stack->FileObject->FsContext=NULL;
            }
            status=STATUS_SUCCESS;break;
        }
        case IRP_MJ_CLOSE:status=STATUS_SUCCESS;break;
        case IRP_MJ_INTERNAL_DEVICE_CONTROL: {
            A830_ADAPTER *a=Bridge.Adapter;
            PVOID data=request->AssociatedIrp.SystemBuffer;
            if(request->RequestorMode!=KernelMode || !a || output)break;
            if(!input && (code==GPU_IOCTL_AOD_BUTTON || code==GPU_IOCTL_AOD_WAKE))
                status=A830AodButton(a,code==GPU_IOCTL_AOD_WAKE);
            else if(data && code==JFP_GUIDE && input==sizeof(ULONG))
                status=A830Guide(a,*(PULONG)data);
            else if(data && code==JFP_BRIGHTNESS_PULSE && input==sizeof(JFP_LIGHT_EVENTS)){
                status=STATUS_DEVICE_BUSY;
                if(!a->BridgeAttached || !ExAcquireRundownProtection(&Bridge.FreeRundown))break;
                if(!InterlockedCompareExchange(&a->FingerPulseBusy,1,0)){
                    UnlockBridge();
                    status=A830FingerPulse(a,data);
                    InterlockedExchange(&a->FingerPulseBusy,0);
                    ExReleaseRundownProtection(&Bridge.FreeRundown);
                    LockBridge();
                }else ExReleaseRundownProtection(&Bridge.FreeRundown);
            }
            break;
        }
        case IRP_MJ_DEVICE_CONTROL: {
            A830_CLIENT *c=stack->FileObject->FsContext;
            if((code==GPU_IOCTL_DISPLAY_ROTATION || code==GPU_IOCTL_DISPLAY_STATE) && Bridge.Adapter && c) {
                if(input || output<sizeof(ULONG) || !request->AssociatedIrp.SystemBuffer)status=STATUS_INVALID_PARAMETER;
                else {
                    ULONG rotation=(ULONG)ReadAcquire(&Bridge.Adapter->DisplayRotation);
                    if(code==GPU_IOCTL_DISPLAY_ROTATION && (rotation<1 || rotation>4))status=STATUS_DEVICE_NOT_READY;
                    else {
                        if(code==GPU_IOCTL_DISPLAY_STATE && ReadAcquire8((volatile CHAR *)&Bridge.Adapter->AodActive))
                            rotation|=GPU_DISPLAY_AOD;
                        *(PULONG)request->AssociatedIrp.SystemBuffer=rotation;
                        request->IoStatus.Information=sizeof(ULONG);status=STATUS_SUCCESS;
                    }
                }
            } else if(!Bridge.Adapter || !c || c==(PVOID)(ULONG_PTR)1 || !c->Owner || c->Draining || IoGetRequestorProcess(request)!=c->Owner)
                status=STATUS_DEVICE_NOT_READY;
            else {
                status=code==GPU_IOCTL_VIDEO_OPEN || code==GPU_IOCTL_VIDEO_CLOSE || code==GPU_IOCTL_VIDEO_ENCODE ||
                    code==GPU_IOCTL_DECODE_FRAME || code==GPU_IOCTL_DECODE_OPEN || code==GPU_IOCTL_DECODE_INPUT || code==GPU_IOCTL_DECODE_OUTPUT || code==GPU_IOCTL_DECODE_DRAIN || code==GPU_IOCTL_DECODE_SURFACE || code==GPU_IOCTL_DECODE_DEQUEUE?
                    VideoIo(c,request,code,input,output):
                    Io(&Bridge,c,request,code,input,output);
            }
            break;
        }
        }
        UnlockBridge();
    }
    request->IoStatus.Status=status;IoCompleteRequest(request,IO_NO_INCREMENT);return status;
}
VOID A830BridgeAttach(A830_ADAPTER *adapter) {
    if(!Bridge.Device)return;
    LockBridge();
    Bridge.Adapter=adapter;Bridge.Hardware=&adapter->Hardware;
    adapter->Hardware.GovernorWake=&Bridge.GovernorWake;
    if(adapter->Hardware.Online)LoadPowerPolicy(&adapter->Hardware);
    adapter->BridgeAttached=TRUE;
    if(Bridge.FreeStopped){ExReInitializeRundownProtection(&Bridge.FreeRundown);Bridge.FreeStopped=FALSE;}
    ResumeClock(&Bridge);
    UnlockBridge();
}
VOID A830BridgeDetach(A830_ADAPTER *adapter) {
    if(!Bridge.Device)return;
    LockBridge();
    if(Bridge.Adapter==adapter) {
        adapter->BridgeAttached=FALSE;
        adapter->Hardware.GovernorWake=NULL;
        PauseClock(&Bridge);
        if(!Bridge.FreeStopped) {
            UnlockBridge();
            ExWaitForRundownProtectionRelease(&Bridge.FreeRundown);
            LockBridge();
            Bridge.FreeStopped=TRUE;
        }
        for(PLIST_ENTRY entry=Bridge.Clients.Flink;entry!=&Bridge.Clients;entry=entry->Flink)
            Cleanup(&Bridge,CONTAINING_RECORD(entry,A830_CLIENT,Entry));
        Bridge.Adapter=NULL;Bridge.Hardware=NULL;
    }
    UnlockBridge();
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
    ExInitializePushLock(&Bridge.LeaseLock);
    KeInitializeMutex(&Bridge.VideoLock,0);
    ExInitializeFastMutex(&Bridge.AddressLock);
    KeInitializeSpinLock(&Bridge.DeferredLock);
    InitializeListHead(&Bridge.Clients);
    InitializeListHead(&Bridge.Shared);
    InitializeListHead(&Bridge.DeferredClients);
    InitializeListHead(&Bridge.ReleasedShared);
    ExInitializeRundownProtection(&Bridge.ClockAccess);
    ExInitializeRundownProtection(&Bridge.FreeRundown);
    KeInitializeEvent(&Bridge.GovernorStop,NotificationEvent,FALSE);
    KeInitializeEvent(&Bridge.GovernorWake,SynchronizationEvent,FALSE);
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
    ExInitializeNPagedLookasideList(&Bridge.PreparedPool,NULL,NULL,POOL_NX_ALLOCATION,PreparedBytes(A830_PREPARED_LOOKASIDE_COUNT),GPU_TAG,0);
    EtwRegister(&TraceProvider,NULL,NULL,&TraceHandle);
    Bridge.Device->Flags&=~DO_DEVICE_INITIALIZING;return STATUS_SUCCESS;
}
VOID A830BridgeRemove(VOID) {
    if(Bridge.Device && !Bridge.FreeStopped){ExWaitForRundownProtectionRelease(&Bridge.FreeRundown);Bridge.FreeStopped=TRUE;}
    if(Bridge.GovernorThread){KeSetEvent(&Bridge.GovernorStop,IO_NO_INCREMENT,FALSE);ZwWaitForSingleObject(Bridge.GovernorThread,FALSE,NULL);ZwClose(Bridge.GovernorThread);Bridge.GovernorThread=NULL;}
    if(!Bridge.Device || Bridge.DeviceDeleted)return;
    UNICODE_STRING link;RtlInitUnicodeString(&link,L"\\DosDevices\\QcomGpu");IoDeleteSymbolicLink(&link);
    Bridge.DeviceDeleted=TRUE;IoDeleteDevice(Bridge.Device);
}
VOID A830BridgeDestroy(VOID) {
    A830BridgeRemove();Bridge.Device=NULL;
    if(TraceHandle){EtwUnregister(TraceHandle);TraceHandle=0;}
    ExDeleteNPagedLookasideList(&Bridge.PreparedPool);
    if(Bridge.AddressBits){ExFreePoolWithTag(Bridge.AddressBits,GPU_TAG);Bridge.AddressBits=NULL;}
}
NTSTATUS A830Map(A830_ADAPTER *a,GPU_BO *buffer,ULONGLONG address) {
    return a->BridgeAttached?A830BridgeMap(buffer,address):GpuMap(&a->Hardware,0,buffer,address);
}
