#include "adapter.h"
#include "gpu-scanout.h"
#include "gpu-scanout-builder.h"

#define FRAME_ADDRESS 0x44000000ULL
#define FRAME_LIMIT (64u*1024*1024)
#define BLANK_ADDRESS 0x48000000ULL
#define COPY_ADDRESS 0x4c000000ULL
#define COPY_BYTES 0x20000u
typedef struct {
    A830_ALLOCATION *Allocation;
    ULONGLONG Source,Address,DirectPhysical;
    ULONGLONG PresentId;
    ULONG Size,Pitch,Format,Width,Height;
    BOOLEAN Valid,Hdr;
} SCANOUT_REQUEST;
typedef struct {
    GPU_BO Frame,Blank,Commands;
    ULONG ByteOffset;
    ULONGLONG Fence,BlankDeadline;
    BOOLEAN Pending;
    volatile LONG Barrier;
    SCANOUT_REQUEST Queued,Active;
} GPU_SCANOUT;
typedef struct { A830_ADAPTER *Adapter;SCANOUT_REQUEST Request;BOOLEAN Take,Release; } REQUEST_ACCESS;
static VOID DropRequest(SCANOUT_REQUEST *r) {
    if(r->Valid && r->Allocation)InterlockedDecrement(&r->Allocation->ScanoutReferences);
    RtlZeroMemory(r,sizeof(*r));
}
static BOOLEAN AccessRequest(PVOID context) {
    REQUEST_ACCESS *access=context;A830_ADAPTER *a=access->Adapter;GPU_SCANOUT *s=a->GpuScanout;
    if(access->Take) {
        access->Request=s->Queued;RtlZeroMemory(&s->Queued,sizeof(s->Queued));
    } else if(access->Release) {
        if(!s->Queued.Valid && !s->Pending && !s->Active.Valid && InterlockedExchange(&s->Barrier,0))
            InterlockedDecrement(&a->CpuBarriers);
    } else {
        DropRequest(&s->Queued);s->Queued=access->Request;
        InterlockedExchange(&a->DisplayBlanked,access->Request.Source==s->Blank.Address);
        if(!InterlockedExchange(&s->Barrier,1))InterlockedIncrement(&a->CpuBarriers);
    }
    return TRUE;
}
static NTSTATUS SynchronizeRequest(REQUEST_ACCESS *access) {
    if(KeGetCurrentIrql()>DISPATCH_LEVEL){AccessRequest(access);return STATUS_SUCCESS;}
    BOOLEAN result=FALSE;A830_ADAPTER *a=access->Adapter;
    return a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,AccessRequest,access,0,&result);
}
NTSTATUS QcomGpuScanoutQueue(PVOID context,PVOID allocation,ULONGLONG offset,ULONG pitch,ULONGLONG address,ULONGLONG presentId,ULONGLONG directPhysical) {
    A830_ADAPTER *a=context;A830_ALLOCATION *bo=allocation;
    if(!a->GpuScanout)return STATUS_DEVICE_NOT_READY;
    REQUEST_ACCESS access={0};access.Adapter=a;
    access.Request.Allocation=bo;access.Request.Pitch=pitch;access.Request.Address=address;access.Request.Valid=TRUE;
    access.Request.PresentId=presentId;access.Request.DirectPhysical=directPhysical;
    access.Request.Width=a->SourceWidth;access.Request.Height=a->SourceHeight;
    access.Request.Format=bo?bo->Resource.Format:a->SourceFormat;
    access.Request.Hdr=a->HdrEnabled!=0;
    if(bo && bo->Buffer.Mdl) {
        access.Request.Source=bo->Buffer.Address;access.Request.Size=bo->Buffer.Size;
        InterlockedIncrement(&bo->ScanoutReferences);
    } else {
        access.Request.Allocation=NULL;
        access.Request.Source=a->Memory.Segment.Address+offset;
        access.Request.Size=(ULONG)(A830_SEGMENT_BYTES-offset);
    }
    NTSTATUS status=SynchronizeRequest(&access);
    if(!NT_SUCCESS(status))DropRequest(&access.Request);
    else A830WakeDisplay(a);
    return status;
}
ULONGLONG QcomGpuScanoutBlankPhysical(PVOID context) {
    GPU_SCANOUT *scanout=((A830_ADAPTER *)context)->GpuScanout;
    return scanout && scanout->Blank.Contiguous?scanout->Blank.Physical:0;
}
NTSTATUS QcomGpuScanoutQueueBlank(PVOID context,ULONGLONG presentId) {
    A830_ADAPTER *a=context;GPU_SCANOUT *s=a->GpuScanout;
    if(!s || !s->Blank.Address)return STATUS_DEVICE_NOT_READY;
    REQUEST_ACCESS access={0};access.Adapter=a;
    access.Request.Source=s->Blank.Address;access.Request.Size=s->Blank.Size;
    access.Request.Width=a->DisplayInfo.Width;access.Request.Height=a->DisplayInfo.Height;
    access.Request.Pitch=a->DisplayInfo.Pitch;access.Request.Format=a->DisplayInfo.ColorFormat;
    access.Request.PresentId=presentId;access.Request.Valid=TRUE;
    if(A830DpuEnabled(a)) {
        access.Request.DirectPhysical=QcomGpuScanoutBlankPhysical(a);
        if(!A830ScanoutFits(access.Request.DirectPhysical,access.Request.Pitch,access.Request.Format,
                            a->DisplayInfo.Width,a->DisplayInfo.Height,s->Blank.Size))
            return STATUS_DEVICE_NOT_READY;
    }
    NTSTATUS status=SynchronizeRequest(&access);
    if(NT_SUCCESS(status))A830WakeDisplay(a);
    return status;
}
BOOLEAN QcomGpuScanoutBusy(PVOID context) {
    GPU_SCANOUT *s=((A830_ADAPTER *)context)->GpuScanout;
    return s && InterlockedCompareExchange(&s->Barrier,0,0)!=0;
}
BOOLEAN QcomGpuScanoutEnabled(PVOID context) {return ((A830_ADAPTER *)context)->GpuScanout!=NULL;}
static NTSTATUS RemapScanout(A830_ADAPTER *a) {
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return STATUS_DEVICE_NOT_READY;
    if(s->Pending && a->Hardware.Submitted)return STATUS_DEVICE_BUSY;
    if(!a->Hardware.Submitted){s->Pending=FALSE;s->Fence=0;}
    NTSTATUS status=GpuMap(&a->Hardware,0,&s->Frame,FRAME_ADDRESS);
    if(NT_SUCCESS(status))status=GpuMap(&a->Hardware,0,&s->Blank,BLANK_ADDRESS);
    if(NT_SUCCESS(status))status=GpuMap(&a->Hardware,0,&s->Commands,COPY_ADDRESS);
    return status;
}
NTSTATUS QcomGpuScanoutAfterReset(PVOID context) {
    A830_ADAPTER *a=context;GPU_SCANOUT *s=a->GpuScanout;if(!s)return STATUS_SUCCESS;
    REQUEST_ACCESS access={0};access.Adapter=a;access.Take=TRUE;
    NTSTATUS status=SynchronizeRequest(&access);if(!NT_SUCCESS(status))return status;
    DropRequest(&access.Request);DropRequest(&s->Active);s->Pending=FALSE;s->Fence=0;
    access.Take=FALSE;access.Release=TRUE;
    status=SynchronizeRequest(&access);if(!NT_SUCCESS(status))return status;
    s->Frame.Address=0;s->Blank.Address=0;s->Commands.Address=0;
    return RemapScanout(a);
}
NTSTATUS QcomGpuScanoutStart(PVOID context) {
    A830_ADAPTER *a=context;
    if(a->GpuScanout || !a->Hardware.Online)return STATUS_NOT_SUPPORTED;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    ULONGLONG physical=(ULONGLONG)a->DisplayInfo.PhysicAddress.QuadPart;
    ULONG offset=(ULONG)(physical&(PAGE_SIZE-1));
    if(!physical || !a->FramebufferSize ||
       a->FramebufferSize>FRAME_LIMIT-offset-PAGE_SIZE)return STATUS_INVALID_PARAMETER;
    ULONG bytes=(ULONG)((a->FramebufferSize+offset+PAGE_SIZE-1)&~(SIZE_T)(PAGE_SIZE-1));
    GPU_SCANOUT *s=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*s),GPU_TAG);
    if(!s)return STATUS_INSUFFICIENT_RESOURCES;
    s->ByteOffset=offset;s->Frame.Size=bytes;s->Frame.Physical=physical-offset;
    s->Frame.Mdl=IoAllocateMdl(NULL,bytes,FALSE,FALSE,NULL);
    if(!s->Frame.Mdl){ExFreePoolWithTag(s,GPU_TAG);return STATUS_INSUFFICIENT_RESOURCES;}
    s->Frame.Mdl->MdlFlags|=MDL_PAGES_LOCKED;
    PPFN_NUMBER pages=MmGetMdlPfnArray(s->Frame.Mdl);
    for(ULONG i=0;i<bytes/PAGE_SIZE;i++)pages[i]=(PFN_NUMBER)((physical-offset)/PAGE_SIZE+i);
    a->GpuScanout=s;
    NTSTATUS status=GpuAllocateContiguous(&s->Blank,(ULONG)a->FramebufferSize,MmWriteCombined,MAXULONG,0);
    if(!NT_SUCCESS(status))status=GpuAllocate(&s->Blank,(ULONG)a->FramebufferSize);
    if(NT_SUCCESS(status)) {
        RtlFillMemoryUlong(s->Blank.Cpu,s->Blank.Size,0xff000000u);KeMemoryBarrier();
        status=GpuAllocate(&s->Commands,COPY_BYTES);
    }
    if(NT_SUCCESS(status))status=RemapScanout(a);
    if(!NT_SUCCESS(status)){QcomGpuScanoutStop(a);return status;}
    return STATUS_SUCCESS;
}
static NTSTATUS Issue(A830_ADAPTER *a) {
    GPU_SCANOUT *s=a->GpuScanout;
    const SCANOUT_REQUEST *request=&s->Active;
    if(A830DpuEnabled(a)) {
        if(!request->DirectPhysical)return STATUS_NOT_SUPPORTED;
        return A830DpuQueue(a,request->DirectPhysical,request->Pitch,request->Address,
                            request->Format,request->Hdr,request->PresentId,request->Width,request->Height);
    }
    if(!a->Hardware.Online || !a->Hardware.Memory.Cpu)return STATUS_DEVICE_NOT_READY;
    if(a->Hardware.Fault)return (NTSTATUS)a->Hardware.Fault;
    if(a->Hardware.Submitted>GpuCompleted(&a->Hardware))return STATUS_DEVICE_BUSY;
    ULONG count=A830BuildGpuCopy((unsigned *)s->Commands.Cpu,s->Commands.Size/4,
        request->Source,request->Size,request->Pitch,s->Frame.Address+s->ByteOffset,
        a->FramebufferSize,a->DisplayInfo.Pitch,a->DisplayInfo.Width,a->DisplayInfo.Height);
    if(!count)return STATUS_INVALID_PARAMETER;
    KeMemoryBarrier();
    NTSTATUS status=GpuSubmit(&a->Hardware,&s->Commands,0,count);
    if(!NT_SUCCESS(status))return status;
    s->Fence=a->Hardware.Submitted;s->Pending=TRUE;
    return STATUS_SUCCESS;
}
static NTSTATUS RetireFirmwareCopy(A830_ADAPTER *a) {
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return STATUS_DEVICE_NOT_READY;
    if(!s->Pending)return STATUS_SUCCESS;
    if(!a->Hardware.Online || !a->Hardware.Memory.Cpu)return STATUS_DEVICE_NOT_READY;
    if(a->Hardware.Fault)return (NTSTATUS)a->Hardware.Fault;
    KeMemoryBarrier();
    if(GpuCompleted(&a->Hardware)<s->Fence)return STATUS_PENDING;
    InterlockedExchange64((volatile LONG64 *)&a->ScanoutAddress,(LONG64)s->Active.Address);
    InterlockedExchange64((volatile LONG64 *)&a->ScanoutPresentId,(LONG64)s->Active.PresentId);
    s->Pending=FALSE;
    return STATUS_SUCCESS;
}
ULONGLONG QcomGpuScanoutDeadline(PVOID context) {
    GPU_SCANOUT *s=((A830_ADAPTER *)context)->GpuScanout;
    return s && s->Active.Valid && !s->Pending?s->BlankDeadline:0;
}
BOOLEAN QcomGpuScanoutPump(PVOID context) {
    A830_ADAPTER *a=context;GPU_SCANOUT *s=a->GpuScanout;if(!s)return FALSE;
    A830BrightnessUpdate(a);
    if(!s->Pending && !s->Active.Valid && !InterlockedCompareExchange(&s->Barrier,0,0))return FALSE;
    if(s->Pending) {
        NTSTATUS retired=RetireFirmwareCopy(a);
        if(retired==STATUS_PENDING)return TRUE;
        if(!NT_SUCCESS(retired)){A830SetFailure(a,retired);return TRUE;}
        DropRequest(&s->Active);
    }
    if(!s->Active.Valid) {
        REQUEST_ACCESS access={0};access.Adapter=a;access.Take=TRUE;
        NTSTATUS status=SynchronizeRequest(&access);
        if(!NT_SUCCESS(status)){A830SetFailure(a,status);return TRUE;}
        s->Active=access.Request;
        s->BlankDeadline=s->Active.Source==s->Blank.Address?KeQueryInterruptTime()+3000000:0;
    }
    if(s->Active.Valid) {
        if(a->PanelOn && a->PanelBrightness && ReadAcquire(&a->DisplayBlanked) &&
           KeQueryInterruptTime()<s->BlankDeadline)return TRUE;
        s->BlankDeadline=0;
        NTSTATUS status=Issue(a);
        if(status==STATUS_DEVICE_BUSY)return TRUE;
        if(!NT_SUCCESS(status)){A830SetFailure(a,status);return TRUE;}
        if(s->Pending)return TRUE;
        DropRequest(&s->Active);
    }
    REQUEST_ACCESS access={0};access.Adapter=a;access.Release=TRUE;
    NTSTATUS status=SynchronizeRequest(&access);
    if(!NT_SUCCESS(status)){A830SetFailure(a,status);return TRUE;}
    return InterlockedCompareExchange(&s->Barrier,0,0)!=0;
}
NTSTATUS QcomGpuScanoutStop(PVOID context) {
    A830_ADAPTER *a=context;GPU_SCANOUT *s=a->GpuScanout;if(!s)return STATUS_SUCCESS;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    if(a->Hardware.Online) {
        NTSTATUS status=GpuWait(&a->Hardware,a->Hardware.Submitted,10000000);
        if(!NT_SUCCESS(status))return status;
        if(s->Commands.Address)GpuUnmap(&a->Hardware,0,&s->Commands);
        if(s->Frame.Address)GpuUnmap(&a->Hardware,0,&s->Frame);
        if(s->Blank.Address)GpuUnmap(&a->Hardware,0,&s->Blank);
    }
    REQUEST_ACCESS access={0};access.Adapter=a;access.Take=TRUE;
    NTSTATUS synchronized=SynchronizeRequest(&access);
    if(!NT_SUCCESS(synchronized))return synchronized;
    DropRequest(&access.Request);DropRequest(&s->Active);s->Pending=FALSE;
    access.Take=FALSE;access.Release=TRUE;
    synchronized=SynchronizeRequest(&access);if(!NT_SUCCESS(synchronized))return synchronized;
    GpuFree(&s->Commands);
    GpuFree(&s->Blank);
    if(s->Frame.Mdl)IoFreeMdl(s->Frame.Mdl);
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);a->GpuScanout=NULL;KeReleaseSpinLock(&a->QueueLock,old);
    ExFreePoolWithTag(s,GPU_TAG);return STATUS_SUCCESS;
}
