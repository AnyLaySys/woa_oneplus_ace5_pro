#include "adapter.h"
#include "vsync-notification.h"
#include "gpu-scanout.h"

typedef struct { LIST_ENTRY Entry; SINGLE_LIST_ENTRY HashEntry; A830_DMA Dma; } A830_RENDERED;
static PSINGLE_LIST_ENTRY RenderBucket(A830_ADAPTER *a,const A830_DMA *token) {
    return &a->RenderBuckets[(((ULONG_PTR)token->Context>>4)^token->Sequence)%RTL_NUMBER_OF(a->RenderBuckets)];
}
static VOID UnindexRendered(A830_ADAPTER *a,A830_RENDERED *record) {
    PSINGLE_LIST_ENTRY link=RenderBucket(a,&record->Dma);
    while(link->Next && link->Next!=&record->HashEntry)link=link->Next;
    if(link->Next)link->Next=record->HashEntry.Next;
}
static BOOLEAN HardwareJob(const A830_DMA *dma){return dma->Operation==5 || dma->Operation==7 || (dma->Operation==6 && dma->HardwarePresent);}
static BOOLEAN TakeRendered(A830_ADAPTER *a,const A830_DMA *token,A830_DMA *out) {
    BOOLEAN found=FALSE;KIRQL old;KeAcquireSpinLock(&a->ContextLock,&old);
    PSINGLE_LIST_ENTRY link=RenderBucket(a,token);
    while(link->Next) {
        A830_RENDERED *record=CONTAINING_RECORD(link->Next,A830_RENDERED,HashEntry);
        if(record->Dma.Context!=token->Context || record->Dma.Sequence!=token->Sequence){link=link->Next;continue;}
        A830_CONTEXT *c=record->Dma.Context;KeAcquireSpinLockAtDpcLevel(&c->TokenLock);
        link->Next=record->HashEntry.Next;RemoveEntryList(&record->Entry);*out=record->Dma;
        ExFreeToNPagedLookasideList(&c->RenderPool,record);found=TRUE;
        KeReleaseSpinLockFromDpcLevel(&c->TokenLock);break;
    }
    KeReleaseSpinLock(&a->ContextLock,old);return found;
}
VOID A830CancelRendered(A830_ADAPTER *a,const A830_DMA *token) {
    if(token->Operation!=5 || !token->Context)return;
    A830_JOB job={0};if(TakeRendered(a,token,&job.Present.Dma))A830FinishJob(&job,FALSE);
}
VOID A830CancelRenderedClient(A830_ADAPTER *a,PEPROCESS process,ULONGLONG lease) {
    if(!a || !process)return;
    LIST_ENTRY cancelled;InitializeListHead(&cancelled);
    KIRQL old;KeAcquireSpinLock(&a->ContextLock,&old);
    for(PLIST_ENTRY e=a->Contexts.Flink;e!=&a->Contexts;e=e->Flink) {
        A830_CONTEXT *c=CONTAINING_RECORD(e,A830_CONTEXT,Entry);if(c->Process!=process)continue;
        KeAcquireSpinLockAtDpcLevel(&c->TokenLock);
        if(c->ClientLease==lease) {
            c->Closing=TRUE;
            A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
            if(!InterlockedCompareExchange((volatile LONG *)&page->Status,STATUS_DEVICE_REMOVED,0))
                InterlockedIncrement((volatile LONG *)&page->Generation);
            KeSetEvent(c->Completion,IO_NO_INCREMENT,FALSE);
        }
        PLIST_ENTRY v=c->Rendered.Flink;
        while(v!=&c->Rendered) {
            A830_RENDERED *record=CONTAINING_RECORD(v,A830_RENDERED,Entry);v=v->Flink;
            if(record->Dma.Lease==lease){UnindexRendered(a,record);RemoveEntryList(&record->Entry);InsertTailList(&cancelled,&record->Entry);}
        }
        KeReleaseSpinLockFromDpcLevel(&c->TokenLock);
    }
    KeReleaseSpinLock(&a->ContextLock,old);
    while(!IsListEmpty(&cancelled)) {
        A830_RENDERED *record=CONTAINING_RECORD(RemoveHeadList(&cancelled),A830_RENDERED,Entry);
        A830_JOB job={0};job.Present.Dma=record->Dma;ExFreeToNPagedLookasideList(&job.Present.Dma.Context->RenderPool,record);A830FinishJob(&job,FALSE);
    }
}
NTSTATUS A830ContextStart(A830_CONTEXT *c,A830_CONTEXT_DATA *data) {
    NTSTATUS status=GpuAllocateCached(&c->CompletionBuffer,PAGE_SIZE);if(!NT_SUCCESS(status))return status;
    __try {c->CompletionMap=MmMapLockedPagesSpecifyCache(c->CompletionBuffer.Mdl,UserMode,MmCached,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute|MdlMappingNoWrite);}
    __except(EXCEPTION_EXECUTE_HANDLER){status=GetExceptionCode();}
    if(!c->CompletionMap){GpuFree(&c->CompletionBuffer);return NT_SUCCESS(status)?STATUS_INSUFFICIENT_RESOURCES:status;}
    ExInitializeNPagedLookasideList(&c->RenderPool,NULL,NULL,POOL_NX_ALLOCATION,sizeof(A830_RENDERED),GPU_TAG,0);
    A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;page->Generation=(ULONG)c->Adapter->Generation;
    data->CompletionPage=(ULONGLONG)c->CompletionMap;
    KIRQL old;KeAcquireSpinLock(&c->Adapter->ContextLock,&old);InsertTailList(&c->Adapter->Contexts,&c->Entry);KeReleaseSpinLock(&c->Adapter->ContextLock,old);
    return STATUS_SUCCESS;
}
NTSTATUS A830ContextWaiterPage(A830_CONTEXT *c,PULONGLONG map) {
    if(!c || !map || c->Closing)return STATUS_INVALID_DEVICE_STATE;
    A830_ADAPTER *a=c->Adapter;
    KeWaitForSingleObject(&a->PagingLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=STATUS_SUCCESS;
    if(!c->WaiterMap) {
        status=GpuAllocateCached(&c->WaiterBuffer,PAGE_SIZE);
        if(NT_SUCCESS(status)) {
            __try {c->WaiterMap=MmMapLockedPagesSpecifyCache(c->WaiterBuffer.Mdl,UserMode,MmCached,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute);}
            __except(EXCEPTION_EXECUTE_HANDLER){status=GetExceptionCode();}
            if(!c->WaiterMap){GpuFree(&c->WaiterBuffer);if(NT_SUCCESS(status))status=STATUS_INSUFFICIENT_RESOURCES;}
        }
    }
    if(NT_SUCCESS(status))*map=(ULONGLONG)c->WaiterMap;
    KeReleaseMutex(&a->PagingLock,FALSE);
    return status;
}
VOID A830ContextStop(A830_CONTEXT *c) {
    LIST_ENTRY cancelled;InitializeListHead(&cancelled);
    KIRQL old;KeAcquireSpinLock(&c->Adapter->ContextLock,&old);
    KeAcquireSpinLockAtDpcLevel(&c->TokenLock);c->Closing=TRUE;
    if(c->CompletionBuffer.Mdl)RemoveEntryList(&c->Entry);
    while(!IsListEmpty(&c->Rendered)) {
        PLIST_ENTRY entry=RemoveHeadList(&c->Rendered);UnindexRendered(c->Adapter,CONTAINING_RECORD(entry,A830_RENDERED,Entry));InsertTailList(&cancelled,entry);
    }
    KeReleaseSpinLockFromDpcLevel(&c->TokenLock);KeReleaseSpinLock(&c->Adapter->ContextLock,old);
    while(!IsListEmpty(&cancelled)) {
        A830_RENDERED *record=CONTAINING_RECORD(RemoveHeadList(&cancelled),A830_RENDERED,Entry);
        A830_JOB job={0};job.Present.Dma=record->Dma;ExFreeToNPagedLookasideList(&job.Present.Dma.Context->RenderPool,record);A830FinishJob(&job,FALSE);
    }
    ExWaitForRundownProtectionRelease(&c->Jobs);
    if(c->CompletionBuffer.Mdl)ExDeleteNPagedLookasideList(&c->RenderPool);
    if(c->CompletionMap || c->WaiterMap) {
        KAPC_STATE state;BOOLEAN attach=PsGetCurrentProcess()!=c->Process;
        if(attach)KeStackAttachProcess(c->Process,&state);
        if(c->CompletionMap)MmUnmapLockedPages(c->CompletionMap,c->CompletionBuffer.Mdl);
        if(c->WaiterMap)MmUnmapLockedPages(c->WaiterMap,c->WaiterBuffer.Mdl);
        if(attach)KeUnstackDetachProcess(&state);
    }
    GpuFree(&c->WaiterBuffer);
    GpuFree(&c->CompletionBuffer);
}
VOID A830FinishJob(A830_JOB *job,BOOLEAN signal) {
    A830ReleasePresent(&job->Present.Dma);
    A830_CONTEXT *c=job->Present.Dma.Context;
    if(c) {
        A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
        if(signal && !c->Adapter->Stopping && !c->Adapter->Failed) {
            if(!job->HardwareFence)InterlockedExchange64((volatile LONG64 *)&page->Completed,job->Present.Dma.Sequence);
        }
        else {InterlockedExchange((volatile LONG *)&page->Status,STATUS_DEVICE_REMOVED);InterlockedIncrement((volatile LONG *)&page->Generation);}
        KeMemoryBarrier();
    }
    A830ReleasePrepared(job->Present.Dma.Prepared);job->Present.Dma.Prepared=NULL;
    PKEVENT event=job->Present.Dma.Completion;job->Present.Dma.Completion=NULL;
    if(event) {
        if(!c || !signal || !c->WaiterBuffer.Cpu || ReadAcquire((volatile LONG *)c->WaiterBuffer.Cpu)>0)
            KeSetEvent(event,IO_NO_INCREMENT,FALSE);
        if(!c)ObDereferenceObject(event);
    }
    if(c){ExReleaseRundownProtection(&c->Jobs);job->Present.Dma.Context=NULL;}
}
static VOID CancelIncoming(A830_ADAPTER *a,const A830_DMA *dma) {
    if(dma->Operation==7){A830_JOB job={0};job.Present.Dma=*dma;A830FinishJob(&job,FALSE);}
    else A830CancelRendered(a,dma);
}
VOID A830RecycleJob(A830_ADAPTER *a,A830_JOB *job) {
    if(!HardwareJob(&job->Present.Dma))InterlockedDecrement(&a->CpuBarriers);
    if(job->Dynamic)ExFreePoolWithTag(job,GPU_TAG);
    else ExInterlockedInsertTailList(&a->Free,&job->Entry,&a->QueueLock);
}
NTSTATUS APIENTRY A830Render(HANDLE context,DXGKARG_RENDER *p) {
    A830_CONTEXT *ctx=context;
    const ULONG header=(ULONG)FIELD_OFFSET(A830_BATCH_COMMAND,Commands);
    if(p->CommandLength>=header &&
        p->CommandLength<=sizeof(A830_BATCH_COMMAND) && !p->MultipassOffset && !p->PatchLocationListInSize) {
        if(p->DmaSize<p->CommandLength || p->DmaBufferPrivateDataSize<sizeof(A830_DMA))return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
        __try {RtlCopyMemory(p->pDmaBuffer,p->pCommand,p->CommandLength);}
        __except(EXCEPTION_EXECUTE_HANDLER){return GetExceptionCode();}
        const A830_BATCH_COMMAND *batch=p->pDmaBuffer;
        if(batch->Version==A830_ABI_VERSION && batch->Operation==A830_OP_CLIENT) {
            if(!batch->Count || batch->Count>256 || batch->Reserved || !batch->Lease ||
                p->CommandLength!=header+batch->Count*sizeof(GPU_SUBMIT) || !ctx->Completion)return STATUS_INVALID_PARAMETER;
            A830_DMA *dma=p->pDmaBufferPrivateData;RtlZeroMemory(dma,sizeof(*dma));
            dma->Operation=5;dma->Process=ctx->Process;dma->Lease=batch->Lease;dma->Count=batch->Count;
            dma->Completion=ctx->Completion;
            if(!batch->Fence || !ctx->CompletionBuffer.Cpu)return STATUS_INVALID_PARAMETER;
            A830_COMPLETION *page=(PVOID)ctx->CompletionBuffer.Cpu;
            if(batch->Fence<=page->Submitted || page->Status || !ExAcquireRundownProtection(&ctx->Jobs))return STATUS_DEVICE_REMOVED;
            KIRQL gate;KeAcquireSpinLock(&ctx->TokenLock,&gate);
            BOOLEAN revoked=ctx->Closing || (ctx->ClientLease && ctx->ClientLease!=batch->Lease);
            if(!revoked)ctx->ClientLease=batch->Lease;
            KeReleaseSpinLock(&ctx->TokenLock,gate);
            if(revoked){ExReleaseRundownProtection(&ctx->Jobs);return STATUS_DEVICE_REMOVED;}
            NTSTATUS prepared=A830Prepare(ctx->Process,batch->Lease,batch->Commands,batch->Count,&dma->Prepared);
            if(!NT_SUCCESS(prepared)){ExReleaseRundownProtection(&ctx->Jobs);return prepared;}
            dma->Context=ctx;dma->Sequence=batch->Fence;
            A830_RENDERED *record=ExAllocateFromNPagedLookasideList(&ctx->RenderPool);
            if(!record){A830ReleasePrepared(dma->Prepared);dma->Prepared=NULL;ExReleaseRundownProtection(&ctx->Jobs);return STATUS_INSUFFICIENT_RESOURCES;}
            record->Dma=*dma;
            KIRQL old;KeAcquireSpinLock(&ctx->Adapter->ContextLock,&old);KeAcquireSpinLockAtDpcLevel(&ctx->TokenLock);
            if(ctx->Closing || batch->Fence<=page->Submitted || page->Status) {
                KeReleaseSpinLockFromDpcLevel(&ctx->TokenLock);KeReleaseSpinLock(&ctx->Adapter->ContextLock,old);A830_JOB cancelled={0};cancelled.Present.Dma=record->Dma;
                ExFreeToNPagedLookasideList(&ctx->RenderPool,record);dma->Context=NULL;dma->Prepared=NULL;dma->Completion=NULL;A830FinishJob(&cancelled,FALSE);return STATUS_DEVICE_REMOVED;
            }
            InsertTailList(&ctx->Rendered,&record->Entry);PushEntryList(RenderBucket(ctx->Adapter,&record->Dma),&record->HashEntry);
            InterlockedExchange64((volatile LONG64 *)&page->Submitted,batch->Fence);
            KeReleaseSpinLockFromDpcLevel(&ctx->TokenLock);KeReleaseSpinLock(&ctx->Adapter->ContextLock,old);
            dma->Prepared=NULL;dma->Completion=NULL;
            p->pDmaBuffer=(PUCHAR)p->pDmaBuffer+p->CommandLength;
            p->pDmaBufferPrivateData=(PUCHAR)p->pDmaBufferPrivateData+sizeof(*dma);
            return STATUS_SUCCESS;
        }
    }
    if(p->CommandLength!=sizeof(A830_COMMAND) || p->MultipassOffset || p->PatchLocationListInSize)return STATUS_INVALID_PARAMETER;
    if(p->DmaSize<sizeof(A830_COMMAND) || p->DmaBufferPrivateDataSize<sizeof(A830_DMA))return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    __try { RtlCopyMemory(p->pDmaBuffer,p->pCommand,sizeof(A830_COMMAND)); }
    __except(EXCEPTION_EXECUTE_HANDLER){return GetExceptionCode();}
    A830_COMMAND *c=p->pDmaBuffer;
    if(c->Version!=A830_ABI_VERSION || c->Operation!=A830_OP_FILL || c->Allocation>=p->AllocationListSize ||
        !c->Bytes || c->Bytes>4096 || ((c->Offset|c->Bytes)&3))return STATUS_INVALID_PARAMETER;
    if(!p->PatchLocationListOutSize || !p->pPatchLocationListOut)return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    D3DDDI_PATCHLOCATIONLIST *patch=p->pPatchLocationListOut;
    RtlZeroMemory(patch,sizeof(*patch));patch->AllocationIndex=c->Allocation;
    patch->PatchOffset=FIELD_OFFSET(A830_COMMAND,Offset);patch->AllocationOffset=c->Offset;
    p->pPatchLocationListOut++;
    DXGKARG_PATCH initial={0};initial.pDmaBuffer=p->pDmaBuffer;initial.DmaBufferSize=p->DmaSize;
    initial.pDmaBufferPrivateData=p->pDmaBufferPrivateData;initial.DmaBufferPrivateDataSize=p->DmaBufferPrivateDataSize;
    initial.pAllocationList=p->pAllocationList;initial.AllocationListSize=p->AllocationListSize;
    initial.DmaBufferSubmissionEndOffset=sizeof(A830_COMMAND);
    NTSTATUS status=A830Patch(ctx->Adapter,&initial);if(!NT_SUCCESS(status))return status;
    p->pDmaBuffer=(PUCHAR)p->pDmaBuffer+sizeof(A830_COMMAND);
    p->pDmaBufferPrivateData=(PUCHAR)p->pDmaBufferPrivateData+sizeof(A830_DMA);
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY A830Patch(HANDLE adapter,const DXGKARG_PATCH *p) {
    if(p->Flags.Paging || (p->Flags.Present && !p->DmaBufferSubmissionStartOffset && !p->DmaBufferSubmissionEndOffset &&
       !p->DmaBufferPrivateDataSubmissionStartOffset && !p->DmaBufferPrivateDataSubmissionEndOffset))return STATUS_SUCCESS;
    if(p->pDmaBufferPrivateData && p->DmaBufferPrivateDataSize>=sizeof(A830_DMA) &&
        ((A830_DMA *)p->pDmaBufferPrivateData)->Operation==6)
        return A830PatchPresent(adapter,p);
    if(p->pDmaBufferPrivateData && p->DmaBufferPrivateDataSize>=sizeof(A830_DMA) &&
        ((A830_DMA *)p->pDmaBufferPrivateData)->Operation==5) {
        const A830_DMA *dma=p->pDmaBufferPrivateData;
        if(p->DmaBufferSubmissionStartOffset>p->DmaBufferSubmissionEndOffset ||
            p->DmaBufferSubmissionEndOffset>p->DmaBufferSize ||
            p->DmaBufferPrivateDataSubmissionStartOffset>p->DmaBufferPrivateDataSubmissionEndOffset ||
            p->DmaBufferPrivateDataSubmissionEndOffset>p->DmaBufferPrivateDataSize ||
            !dma->Process || !dma->Lease || !dma->Count || dma->Count>256)
            return STATUS_INVALID_PARAMETER;
        return STATUS_SUCCESS;
    }
    if(p->DmaBufferSubmissionStartOffset || p->DmaBufferSubmissionEndOffset!=sizeof(A830_COMMAND) ||
        p->DmaBufferSize<sizeof(A830_COMMAND) || p->DmaBufferPrivateDataSize<sizeof(A830_DMA))return STATUS_INVALID_PARAMETER;
    const A830_COMMAND *c=p->pDmaBuffer;
    if(c->Version!=A830_ABI_VERSION || c->Operation!=A830_OP_FILL || c->Allocation>=p->AllocationListSize ||
        !c->Bytes || c->Bytes>4096 || ((c->Offset|c->Bytes)&3))return STATUS_INVALID_PARAMETER;
    const DXGK_ALLOCATIONLIST *entry=p->pAllocationList+c->Allocation;
    A830_ALLOCATION *allocation=entry->hDeviceSpecificAllocation;
    if(!allocation || !entry->WriteOperation || entry->SegmentId!=1 || c->Offset>allocation->Resource.Size || c->Bytes>allocation->Resource.Size-c->Offset)return STATUS_INVALID_PARAMETER;
    ULONGLONG offset=entry->PhysicalAddress.QuadPart;
    if(offset>=A830_SEGMENT_ADDRESS)offset-=A830_SEGMENT_ADDRESS;
    if(offset>A830_SEGMENT_BYTES || c->Offset>A830_SEGMENT_BYTES-offset || c->Bytes>A830_SEGMENT_BYTES-offset-c->Offset)return STATUS_INVALID_PARAMETER;
    A830_DMA *dma=p->pDmaBufferPrivateData;RtlZeroMemory(dma,sizeof(*dma));
    dma->Operation=1;dma->Offset=(ULONG)offset+c->Offset;dma->Bytes=c->Bytes;dma->Value=c->Value;
    return STATUS_SUCCESS;
}
BOOLEAN A830InterruptComplete(PVOID context) {
    A830_ADAPTER *a=context;
    if(!a->Hardware.Online || !a->Hardware.Memory.Cpu || a->Stopping || a->Failed)return FALSE;
    ULONGLONG completed=GpuCompleted(&a->Hardware);
    KeMemoryBarrier();
    BOOLEAN signaled=FALSE;
    while(a->IrqRead!=a->IrqWrite) {
        KeMemoryBarrier();ULONG slot=a->IrqRead%RTL_NUMBER_OF(a->IrqRecords);
        if(a->IrqRecords[slot].HardwareFence>completed)break;
        DXGKARGCB_NOTIFY_INTERRUPT_DATA notification={0};notification.InterruptType=DXGK_INTERRUPT_DMA_COMPLETED;
        notification.Flags.EvaluateLegacyMonitoredFences=1;
        notification.DmaCompleted.SubmissionFenceId=a->IrqRecords[slot].Fence;
        notification.DmaCompleted.NodeOrdinal=a->IrqRecords[slot].Node;
        A830_CONTEXT *c=a->IrqRecords[slot].Context;
        if(c) {
            A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
            InterlockedExchange64((volatile LONG64 *)&page->Completed,a->IrqRecords[slot].Sequence);
            if(c->WaiterBuffer.Cpu && ReadAcquire((volatile LONG *)c->WaiterBuffer.Cpu)<=0)
                a->IrqRecords[slot].Completion=NULL;
        }
        A830PublishFence(&a->Completed[a->IrqRecords[slot].Node],a->IrqRecords[slot].Fence);
        a->Dxgk.DxgkCbNotifyInterrupt(a->Dxgk.DeviceHandle,&notification);

        InterlockedIncrement((volatile LONG *)&a->IrqRead);
        signaled=TRUE;
    }
    if(signaled) {
        InterlockedExchange(&a->SchedulerDpcPending,1);
        a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
    }
    return signaled;
}
static NTSTATUS IssueJob(A830_ADAPTER *a,A830_JOB *job,PBOOLEAN wake) {
    if(a->IrqWrite-a->IrqNotified>=RTL_NUMBER_OF(a->IrqRecords))return STATUS_DEVICE_BUSY;
    NTSTATUS status;
    if(job->Present.Dma.Operation==6 && job->Present.Dma.HardwarePresent) {
        if(a->PresentInflight>=16)return STATUS_DEVICE_BUSY;
        ULONG cmdSlot=a->CommandSlot&15u;
        ULONG presentWords=A830BuildPresentBlit(a,&job->Present.Dma,cmdSlot);
        if(!presentWords)return STATUS_INVALID_PARAMETER;
        GPU_IB ib={a->Memory.Commands.Address+(ULONGLONG)cmdSlot*4096u,presentWords};
        KeMemoryBarrier();
        status=GpuSubmitRootBatch(&a->Hardware,&ib,1,0,0,&job->HardwareFence);
        if(NT_SUCCESS(status)){a->CommandSlot++;a->PresentInflight++;}
    } else if(job->Present.Dma.Operation==7) {
        GPU_IB ib={job->Present.Dma.CommandAddress,job->Present.Dma.Bytes/4};
        status=GpuSubmitRootBatch(&a->Hardware,&ib,1,job->Present.Dma.Root,(ULONGLONG)job->Present.Dma.Context,&job->HardwareFence);
    } else status=job->Present.Dma.Prepared?A830Issue(job->Present.Dma.Prepared,&job->HardwareFence):STATUS_INVALID_PARAMETER;
    if(!NT_SUCCESS(status))return status;
    ULONG slot=a->IrqWrite%RTL_NUMBER_OF(a->IrqRecords);
    a->IrqRecords[slot].HardwareFence=job->HardwareFence;a->IrqRecords[slot].Fence=job->Fence;a->IrqRecords[slot].Node=job->Node;
    a->IrqRecords[slot].Context=job->Present.Dma.Context;a->IrqRecords[slot].Sequence=job->Present.Dma.Sequence;
    a->IrqRecords[slot].Completion=job->Present.Dma.Completion;job->Present.Dma.Completion=NULL;
    KeMemoryBarrier();InterlockedIncrement((volatile LONG *)&a->IrqWrite);
    if(a->Hardware.Memory.Cpu && GpuCompleted(&a->Hardware)>=job->HardwareFence) {
        BOOLEAN result=FALSE;
        NTSTATUS notified=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830InterruptComplete,a,0,&result);
        if(!NT_SUCCESS(notified)) {
            A830SetFailure(a,notified);
            if(wake)*wake=TRUE;
        }
    }
    return STATUS_SUCCESS;
}
VOID A830DrainCompletionNotifications(A830_ADAPTER *a,BOOLEAN stopped) {
    KIRQL old;KeAcquireSpinLock(&a->CompletionNotifyLock,&old);
    ULONG end=stopped?a->IrqWrite:a->IrqRead;KeMemoryBarrier();
    if(stopped)InterlockedExchange((volatile LONG *)&a->IrqRead,(LONG)end);
    PKEVENT previous=NULL;
    while(a->IrqNotified!=end) {
        ULONG slot=a->IrqNotified%RTL_NUMBER_OF(a->IrqRecords);
        PKEVENT event=a->IrqRecords[slot].Completion;
        A830_CONTEXT *c=a->IrqRecords[slot].Context;
        a->IrqRecords[slot].Completion=NULL;
        a->IrqRecords[slot].Context=NULL;
        if(event){if(event!=previous)KeSetEvent(event,IO_NO_INCREMENT,FALSE);previous=event;if(!c)ObDereferenceObject(event);}
        KeMemoryBarrier();InterlockedIncrement((volatile LONG *)&a->IrqNotified);
    }
    KeReleaseSpinLock(&a->CompletionNotifyLock,old);
}
NTSTATUS APIENTRY A830Submit(HANDLE adapter,const DXGKARG_SUBMITCOMMAND *p) {
    A830_ADAPTER *a=adapter;
    ULONG node=p->hContext?((A830_CONTEXT *)p->hContext)->Node:p->NodeOrdinal;
    A830_DMA empty={0};
    DXGKARG_SUBMITCOMMAND flip;
    if(p->Flags.Flip && !p->DmaBufferPrivateDataSubmissionStartOffset && !p->DmaBufferPrivateDataSubmissionEndOffset) {
        flip=*p;
        flip.pDmaBufferPrivateData=&empty;flip.DmaBufferPrivateDataSize=sizeof(empty);
        flip.DmaBufferPrivateDataSubmissionEndOffset=sizeof(empty);
        p=&flip;
    }
    ULONG size=p->DmaBufferPrivateDataSubmissionEndOffset;
    const A830_DMA *dma=p->pDmaBufferPrivateData;
    BOOLEAN valid=!p->EngineOrdinal && node<A830_NODE_COUNT && dma && !p->DmaBufferPrivateDataSubmissionStartOffset &&
        size>=sizeof(*dma) && size<=p->DmaBufferPrivateDataSize &&
        (dma->Operation==6?A830ValidPresentDma(dma,size):size==sizeof(*dma));
    KIRQL publish;KeAcquireSpinLock(&a->QueueLock,&publish);
    if(node<A830_NODE_COUNT)A830PublishFence(&a->LastSubmitted[node],p->SubmissionFenceId);
    PLIST_ENTRY entry=valid && !IsListEmpty(&a->Free)?RemoveHeadList(&a->Free):NULL;
    KeReleaseSpinLock(&a->QueueLock,publish);
    if(!valid){A830SetFailure(a,STATUS_INVALID_PARAMETER);KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;}
    A830_JOB *job=entry?CONTAINING_RECORD(entry,A830_JOB,Entry):ExAllocatePool2(POOL_FLAG_NON_PAGED|POOL_FLAG_UNINITIALIZED,sizeof(A830_JOB),GPU_TAG);
    if(!job){
        A830SetFailure(a,STATUS_INSUFFICIENT_RESOURCES);
        CancelIncoming(a,dma);
        InterlockedExchange64(&a->FaultFence,((LONG64)node<<32)|p->SubmissionFenceId);KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;
    }
    job->Dynamic=!entry;job->HardwareFence=0;job->Fence=p->SubmissionFenceId;job->Node=node;
    if(dma->Operation==5) {
        if(!TakeRendered(a,dma,&job->Present.Dma)) {
            job->Present.Dma.Context=NULL;job->Present.Dma.Prepared=NULL;job->Present.Dma.Completion=NULL;job->Present.Dma.Operation=0;
            A830SetFailure(a,STATUS_DEVICE_REMOVED);InterlockedExchange64(&a->FaultFence,((LONG64)node<<32)|p->SubmissionFenceId);
            if(job->Dynamic)ExFreePoolWithTag(job,GPU_TAG);else ExInterlockedInsertTailList(&a->Free,&job->Entry,&a->QueueLock);
            KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;
        }
    } else if(dma->Operation==6)RtlCopyMemory(&job->Present,dma,size);
    else job->Present.Dma=*dma;
    if(job->Present.Dma.Completion && !job->Present.Dma.Context)ObReferenceObject(job->Present.Dma.Completion);
    NTSTATUS pinned=A830PinPresent(&job->Present.Dma);
    if(!NT_SUCCESS(pinned)) {
        A830FinishJob(job,FALSE);
        if(job->Dynamic)ExFreePoolWithTag(job,GPU_TAG);else ExInterlockedInsertTailList(&a->Free,&job->Entry,&a->QueueLock);
        A830SetFailure(a,pinned);InterlockedExchange64(&a->FaultFence,((LONG64)node<<32)|p->SubmissionFenceId);KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;
    }
    if(job->Present.Dma.Operation==6 && A830CanHardwarePresent(&job->Present.Dma))
        job->Present.Dma.HardwarePresent=TRUE;
    if(!HardwareJob(&job->Present.Dma))InterlockedIncrement(&a->CpuBarriers);
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    NTSTATUS issued=STATUS_DEVICE_BUSY;BOOLEAN wake=FALSE;
    if(!a->Stopping && !a->Failed && HardwareJob(&job->Present.Dma) && !a->CpuBarriers && !a->WorkerBusy && IsListEmpty(&a->Pending))
        issued=IssueJob(a,job,&wake);
    if(NT_SUCCESS(issued))InsertTailList(&a->Inflight,&job->Entry);
    else {InsertTailList(&a->Pending,&job->Entry);wake=TRUE;}
    KeReleaseSpinLock(&a->QueueLock,old);
    if(wake)KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY A830SubmitVirtual(HANDLE adapter,const DXGKARG_SUBMITCOMMANDVIRTUAL *p) {
    A830_ADAPTER *a=adapter;A830_CONTEXT *c=p->hContext;NTSTATUS status=STATUS_INVALID_PARAMETER;
    ULONG node=c?c->Node:p->NodeOrdinal;
    if(p->Flags.Present || p->Flags.Flip) {
        const A830_DMA *dma=p->pDmaBufferPrivateData;
        if((p->Flags.Flip && !p->DmaBufferPrivateDataSize) ||
           (dma && A830ValidPresentDma(dma,p->DmaBufferPrivateDataSize) && dma->Operation==6)) {
            DXGKARG_SUBMITCOMMAND submit={0};
            submit.pDmaBufferPrivateData=p->pDmaBufferPrivateData;submit.DmaBufferPrivateDataSize=p->DmaBufferPrivateDataSize;
            submit.DmaBufferPrivateDataSubmissionEndOffset=p->DmaBufferPrivateDataSize;
            submit.SubmissionFenceId=p->SubmissionFenceId;submit.Flags=p->Flags;
            submit.NodeOrdinal=node;submit.EngineOrdinal=p->EngineOrdinal;
            return A830Submit(a,&submit);
        }
    }
    if(p->Flags.Paging) {
        if(!c || c->Adapter!=a || node>=A830_NODE_COUNT || p->DmaBufferPrivateDataSize!=sizeof(A830_DMA))goto fail;
        const A830_DMA *dma=p->pDmaBufferPrivateData;
        if(!dma || (dma->Operation!=0 && dma->Operation!=2 && dma->Operation!=3 && dma->Operation!=8 &&
            (dma->Operation<9 || dma->Operation>11)))goto fail;
        A830_DMA paging=*dma;paging.Root=(ULONGLONG)InterlockedCompareExchange64((volatile LONG64 *)&c->PagingRoot,0,0);
        DXGKARG_SUBMITCOMMAND submit={0};submit.pDmaBufferPrivateData=&paging;submit.DmaBufferPrivateDataSize=sizeof(paging);
        submit.DmaBufferPrivateDataSubmissionEndOffset=sizeof(A830_DMA);submit.SubmissionFenceId=p->SubmissionFenceId;submit.Flags=p->Flags;submit.NodeOrdinal=node;
        return A830Submit(a,&submit);
    }
    if(!c || c->Adapter!=a){status=STATUS_INVALID_HANDLE;goto fail;}
    if(!c->Virtual || !c->AddressSpace || !c->CompletionBuffer.Cpu || node!=1){status=STATUS_INVALID_DEVICE_STATE;goto fail;}
    if(!p->DmaBufferSize ||
       ((p->DmaBufferSize|p->DmaBufferVirtualAddress)&3) || p->DmaBufferSize/4>0xfffff ||
       p->DmaBufferVirtualAddress<GPU_CLIENT_VA_BASE || p->DmaBufferVirtualAddress>=0x8000000000ULL ||
       p->DmaBufferSize>0x8000000000ULL-p->DmaBufferVirtualAddress){status=STATUS_INVALID_USER_BUFFER;goto fail;}
    A830_PROCESS *process=c->AddressSpace;
    KeWaitForSingleObject(&process->Lock,Executive,KernelMode,FALSE,NULL);
    ULONGLONG root=process->Root;status=A830SyncKernelMappings(a,process,root,FALSE);
    KeReleaseMutex(&process->Lock,FALSE);if(!NT_SUCCESS(status))goto fail;
    A830_DMA dma={0};dma.Operation=7;dma.Context=c;dma.CommandAddress=p->DmaBufferVirtualAddress;
    dma.Root=root;dma.Bytes=p->DmaBufferSize;dma.Completion=c->Completion;
    KIRQL old;KeAcquireSpinLock(&c->TokenLock,&old);A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
    if(c->Closing || page->Status || page->Submitted>=MAXLONG || !ExAcquireRundownProtection(&c->Jobs)) {
        KeReleaseSpinLock(&c->TokenLock,old);status=STATUS_DEVICE_REMOVED;goto fail;
    }
    dma.Sequence=page->Submitted+1;InterlockedExchange64((volatile LONG64 *)&page->Submitted,dma.Sequence);
    KeReleaseSpinLock(&c->TokenLock,old);
    DXGKARG_SUBMITCOMMAND submit={0};submit.pDmaBufferPrivateData=&dma;submit.DmaBufferPrivateDataSize=sizeof(dma);
    submit.DmaBufferPrivateDataSubmissionEndOffset=sizeof(dma);submit.SubmissionFenceId=p->SubmissionFenceId;submit.NodeOrdinal=node;
    return A830Submit(a,&submit);
fail:
    if(node<A830_NODE_COUNT) {
        A830PublishFence(&a->LastSubmitted[node],p->SubmissionFenceId);
        InterlockedExchange64(&a->FaultFence,((LONG64)node<<32)|p->SubmissionFenceId);
    }
    A830SetFailure(a,status);KeSetEvent(&a->Wake,0,FALSE);return STATUS_SUCCESS;
}
typedef struct { A830_ADAPTER *Adapter; PULONG Boundaries; } A830_FENCE_SNAPSHOT;
static BOOLEAN FreezeAtInterrupt(PVOID context) {
    A830_FENCE_SNAPSHOT *snapshot=context;A830_ADAPTER *a=snapshot->Adapter;
    InterlockedExchange(&a->Stopping,1);
    for(ULONG node=0;node<A830_NODE_COUNT;node++) {
        snapshot->Boundaries[node]=A830FenceLatest(a->LastSubmitted[node],a->Completed[node]);
        a->LastSubmitted[node]=snapshot->Boundaries[node];
    }
    return TRUE;
}
VOID A830FreezeFences(A830_ADAPTER *a,ULONG boundaries[A830_NODE_COUNT]) {
    A830_FENCE_SNAPSHOT snapshot={a,boundaries};KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    BOOLEAN result=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,FreezeAtInterrupt,&snapshot,0,&result);
    if(!NT_SUCCESS(status))FreezeAtInterrupt(&snapshot);
    KeReleaseSpinLock(&a->QueueLock,old);
}
static BOOLEAN Notify(PVOID context) {
    A830_ADAPTER *a=context;
    a->Dxgk.DxgkCbNotifyInterrupt(a->Dxgk.DeviceHandle,&a->Notify);
    InterlockedExchange(&a->SchedulerDpcPending,1);
    return a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
}
static VOID Signal(A830_ADAPTER *a) {
    BOOLEAN result=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,Notify,a,0,&result);
    if(!NT_SUCCESS(status))A830SetFailure(a,status);
}
static BOOLEAN TakePreemption(A830_ADAPTER *a,PULONG node,PULONG fence) {
    if(!a->PreemptPending)return FALSE;
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    BOOLEAN ready=a->PreemptPending && IsListEmpty(&a->Pending) && IsListEmpty(&a->Inflight);
    if(ready) {
        for(*node=0;*node<A830_NODE_COUNT;(*node)++)if(a->PreemptPending&(1L<<*node))break;
        *fence=a->Preemption[*node];InterlockedAnd(&a->PreemptPending,~(1L<<*node));
    }
    KeReleaseSpinLock(&a->QueueLock,old);return ready;
}
static VOID RetireJobs(A830_ADAPTER *a,ULONGLONG completed,BOOLEAN force) {
    LIST_ENTRY retired,freeJobs;InitializeListHead(&retired);InitializeListHead(&freeJobs);
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    while(!IsListEmpty(&a->Inflight)) {
        A830_JOB *job=CONTAINING_RECORD(a->Inflight.Flink,A830_JOB,Entry);
        if(!force && (a->Stopping || a->Failed || job->HardwareFence>completed ||
            A830FenceAfter(job->Fence,ReadAcquire((volatile LONG *)&a->Completed[job->Node]))))break;
        if(job->Present.Dma.Operation==6 && job->Present.Dma.HardwarePresent && a->PresentInflight)a->PresentInflight--;
        InsertTailList(&retired,RemoveHeadList(&a->Inflight));
    }
    KeReleaseSpinLock(&a->QueueLock,old);
    while(!IsListEmpty(&retired)) {
        A830_JOB *job=CONTAINING_RECORD(RemoveHeadList(&retired),A830_JOB,Entry);
        A830FinishJob(job,TRUE);
        if(!HardwareJob(&job->Present.Dma))InterlockedDecrement(&a->CpuBarriers);
        if(job->Dynamic)ExFreePoolWithTag(job,GPU_TAG);else InsertTailList(&freeJobs,&job->Entry);
    }
    if(!IsListEmpty(&freeJobs)) {
        KeAcquireSpinLock(&a->QueueLock,&old);
        while(!IsListEmpty(&freeJobs))InsertTailList(&a->Free,RemoveHeadList(&freeJobs));
        KeReleaseSpinLock(&a->QueueLock,old);
    }
}
VOID A830SchedulerDpc(A830_ADAPTER *a) {
    if(a->Stopping)return;
    if(a->Failed){KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);return;}
    KIRQL old;
    KeAcquireSpinLock(&a->Hardware.RingLock,&old);
    ULONG completed=a->Hardware.Online?GpuCompleted(&a->Hardware):0;
    KeReleaseSpinLock(&a->Hardware.RingLock,old);
    if(completed)RetireJobs(a,completed,FALSE);
    KeAcquireSpinLock(&a->QueueLock,&old);
    BOOLEAN wake=!IsListEmpty(&a->Pending) || a->PreemptPending || QcomGpuScanoutBusy(a);
    KeReleaseSpinLock(&a->QueueLock,old);
    if(wake)KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
}
VOID A830Retire(A830_ADAPTER *a) {
    if(a->Failed && !a->Stopping)return;
    ULONGLONG completed=a->Hardware.Memory.Cpu?GpuCompleted(&a->Hardware):0;
    KeMemoryBarrier();
    if(!a->Stopping) {
        ULONG read=a->IrqRead,write=a->IrqWrite;
        if(read!=write) {
            KeMemoryBarrier();
            if(a->IrqRecords[read%RTL_NUMBER_OF(a->IrqRecords)].HardwareFence<=completed) {
                BOOLEAN result=FALSE;
                NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830InterruptComplete,a,0,&result);
                if(!NT_SUCCESS(status)){A830SetFailure(a,status);return;}
                completed=a->Hardware.Memory.Cpu?GpuCompleted(&a->Hardware):0;
            }
        }
    }
    A830DrainCompletionNotifications(a,FALSE);
    RetireJobs(a,completed,a->Stopping!=0);
}
BOOLEAN A830NotifyVsync(PVOID context) {
    A830_ADAPTER *a=context;DXGKARGCB_NOTIFY_INTERRUPT_DATA notification;
    DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO legacy;DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO2 modern[2];
    A830BuildVsyncNotification((DXGK_INTERRUPT_TYPE)ReadAcquire(&a->VsyncNotificationType),
        a->ScanoutAddress,a->ScanoutPresentId,&notification,&legacy,modern);
    if(notification.InterruptType==DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2 && a->DisplayTopology.OverlayCapacity==2){
        modern[1]=(DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO2){0};modern[1].LayerIndex=1;modern[a->LatchedBaseLayer].PresentId=a->ScanoutPresentId;
        modern[1u-a->LatchedBaseLayer].PresentId=a->OverlayPresentId;
        notification.CrtcVsyncWithMultiPlaneOverlay2.MultiPlaneOverlayVsyncInfoCount=2;
    }
    a->Dxgk.DxgkCbNotifyInterrupt(a->Dxgk.DeviceHandle,&notification);
    InterlockedExchange(&a->SchedulerDpcPending,1);
    return a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
}
static NTSTATUS Execute(A830_ADAPTER *a,A830_DMA *dma) {
    if(dma->Operation==6) {
        NTSTATUS status=A830MapPresent(a,dma);if(!NT_SUCCESS(status))return status;
        status=A830CopyPresent(dma);
        A830ReleasePaging(dma);
        return status;
    }
    if(dma->Operation>=9 && dma->Operation<=11) {
        NTSTATUS status=A830ResolvePaging(a,dma);if(!NT_SUCCESS(status))return status;
    }
    if(dma->Operation==0)return STATUS_SUCCESS;
    if(dma->Operation==8) {
        if(!dma->Destination || ((ULONG_PTR)dma->Destination&7))return STATUS_INVALID_PARAMETER;
        InterlockedExchange64((volatile LONG64 *)dma->Destination,(LONG64)dma->FenceValue);return STATUS_SUCCESS;
    }
    if(dma->Operation==2 || dma->Operation==3) {
        if(dma->Operation==2)RtlFillMemoryUlong(dma->Destination,dma->Bytes,dma->Value);
        else RtlMoveMemory(dma->Destination,dma->Source,dma->Bytes);
        KeMemoryBarrier();return STATUS_SUCCESS;
    }
    if(dma->Operation!=1 || !dma->Bytes || dma->Bytes>4096 || ((dma->Offset|dma->Bytes)&3) ||
        dma->Offset>A830_SEGMENT_BYTES || dma->Bytes>A830_SEGMENT_BYTES-dma->Offset)return STATUS_INVALID_PARAMETER;
    PULONG commands=(PULONG)a->Memory.Commands.Cpu;
    ULONG count=dma->Bytes/4+2,parity=count;parity^=parity>>8;parity^=parity>>4;parity^=parity>>2;parity^=parity>>1;
    commands[0]=0x703D0000|count|((~parity&1)<<15);
    ULONGLONG address=A830_SEGMENT_ADDRESS+dma->Offset;commands[1]=(ULONG)address;commands[2]=(ULONG)(address>>32);
    for(ULONG i=0;i<dma->Bytes/4;i++)commands[i+3]=dma->Value;
    if(a->BridgeAttached) {
        GPU_COMMAND command={&a->Memory.Commands,0,count+1};
        NTSTATUS status=A830BridgeExecute(&command,1);
        return status;
    }
    NTSTATUS status=GpuSubmit(&a->Hardware,&a->Memory.Commands,0,count+1);
    if(NT_SUCCESS(status))status=GpuWait(&a->Hardware,a->Hardware.Submitted,10000000);
    return status;
}
A830_JOB *A830TakePending(A830_ADAPTER *a) {
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    PLIST_ENTRY entry=(!a->Stopping && !a->Failed && !IsListEmpty(&a->Pending))?RemoveHeadList(&a->Pending):NULL;
    KeReleaseSpinLock(&a->QueueLock,old);
    return entry?CONTAINING_RECORD(entry,A830_JOB,Entry):NULL;
}
VOID A830Worker(PVOID context) {
    A830_ADAPTER *a=context;
    ULONGLONG nextVsync=KeQueryInterruptTime(),idleDue=0;
    if(!A830DpuEnabled(a)) {
        ULONG rate=A830RefreshRate(a);nextVsync+=(10000000ULL+rate/2)/rate;
    }
    for(;;) {
        LARGE_INTEGER timeout={0},*wait=NULL;
        BOOLEAN dpu=A830DpuEnabled(a);
        if(!dpu && a->VsyncEnabled) {
            ULONGLONG now=KeQueryInterruptTime();
            timeout.QuadPart=nextVsync>now?-(LONGLONG)(nextVsync-now):0;wait=&timeout;
        }
        ULONGLONG deadline=QcomGpuScanoutDeadline(a);
        if(idleDue && (!deadline || idleDue<deadline))deadline=idleDue;
        if(deadline) {
            ULONGLONG now=KeQueryInterruptTime();LONGLONG due=deadline>now?-(LONGLONG)(deadline-now):0;
            if(!wait || due>timeout.QuadPart){timeout.QuadPart=due;wait=&timeout;}
        }
        KeWaitForSingleObject(&a->Wake,Executive,KernelMode,FALSE,wait);
        A830Retire(a);
        idleDue=A830DpuWork(a);
        A830BridgeCollectShared();
        if(a->Stopping)break;
        LONG64 fault=InterlockedExchange64(&a->FaultFence,0);
        if(fault) {
            RtlZeroMemory(&a->Notify,sizeof(a->Notify));a->Notify.InterruptType=DXGK_INTERRUPT_DMA_PAGE_FAULTED;
            a->Notify.DmaPageFaulted.FaultedFenceId=(ULONG)fault;
            a->Notify.DmaPageFaulted.NodeOrdinal=(ULONG)((ULONGLONG)fault>>32);
            a->Notify.DmaPageFaulted.PageFaultFlags=DXGK_PAGE_FAULT_ENGINE_RESET_REQUIRED;
            a->Notify.DmaPageFaulted.FaultErrorCode.IsDeviceSpecificCode=1;
            a->Notify.DmaPageFaulted.FaultErrorCode.DeviceSpecificCode=(ULONG)a->Failed&0x7fffffffu;Signal(a);
        }
        ULONGLONG now=KeQueryInterruptTime();BOOLEAN tick=!dpu && a->VsyncEnabled && now>=nextVsync;
        if(tick){ULONG rate=A830RefreshRate(a);nextVsync=now+(10000000ULL+rate/2)/rate;}
        if(QcomGpuScanoutEnabled(a))QcomGpuScanoutPump(a);
        if(tick && a->ScanoutPitch) {
            BOOLEAN result=FALSE;
            NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830NotifyVsync,a,0,&result);
            if(!NT_SUCCESS(status))A830SetFailure(a,status);
        }
        BOOLEAN work=!a->Failed && !a->Stopping && (!IsListEmpty(&a->Pending) || a->PreemptPending || QcomGpuScanoutEnabled(a));
        if(work) {
        InterlockedExchange(&a->WorkerBusy,1);
        for(;;) {
            if(a->Failed || a->Stopping)break;
            if(QcomGpuScanoutEnabled(a) && QcomGpuScanoutPump(a))break;
            if(a->PreemptPending && !IsListEmpty(&a->Inflight))break;
            ULONG node,preemption;
            while(TakePreemption(a,&node,&preemption)) {
                RtlZeroMemory(&a->Notify,sizeof(a->Notify));a->Notify.InterruptType=DXGK_INTERRUPT_DMA_PREEMPTED;
                a->Notify.DmaPreempted.PreemptionFenceId=preemption;a->Notify.DmaPreempted.LastCompletedFenceId=a->Completed[node];
                a->Notify.DmaPreempted.NodeOrdinal=node;
                Signal(a);
            }
            A830_JOB *job=A830TakePending(a);if(!job)break;
            PLIST_ENTRY entry=&job->Entry;
            if(a->Failed || a->Stopping){ExInterlockedInsertHeadList(&a->Pending,entry,&a->QueueLock);break;}
            if(!IsListEmpty(&a->Inflight) && !HardwareJob(&job->Present.Dma)) {
                ExInterlockedInsertHeadList(&a->Pending,entry,&a->QueueLock);break;
            }
            NTSTATUS status;
            if(HardwareJob(&job->Present.Dma)) {
                KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
                status=IssueJob(a,job,NULL);
                if(NT_SUCCESS(status))InsertTailList(&a->Inflight,entry);
                else if(status==STATUS_DEVICE_BUSY)InsertHeadList(&a->Pending,entry);
                KeReleaseSpinLock(&a->QueueLock,old);
                if(status==STATUS_DEVICE_BUSY)break;
                if(NT_SUCCESS(status))continue;
            } else status=Execute(a,&job->Present.Dma);
            if(!NT_SUCCESS(status)) {

                A830SetFailure(a,status);RtlZeroMemory(&a->Notify,sizeof(a->Notify));
                a->Notify.InterruptType=DXGK_INTERRUPT_DMA_PAGE_FAULTED;
                a->Notify.DmaPageFaulted.FaultedFenceId=job->Fence;
                a->Notify.DmaPageFaulted.NodeOrdinal=job->Node;
                a->Notify.DmaPageFaulted.FaultedPrimitiveAPISequenceNumber=MAXULONGLONG;
                a->Notify.DmaPageFaulted.FaultedPipelineStage=DXGK_RENDER_PIPELINE_STAGE_UNKNOWN;
                a->Notify.DmaPageFaulted.FaultedBindTableEntry=MAXULONG;
                a->Notify.DmaPageFaulted.PageFaultFlags=DXGK_PAGE_FAULT_ENGINE_RESET_REQUIRED;
                a->Notify.DmaPageFaulted.FaultErrorCode.IsDeviceSpecificCode=1;
                a->Notify.DmaPageFaulted.FaultErrorCode.DeviceSpecificCode=(ULONG)status&0x7fffffffu;
                Signal(a);
                A830FinishJob(job,TRUE);
                A830RecycleJob(a,CONTAINING_RECORD(entry,A830_JOB,Entry));break;
            }

            A830PublishFence(&a->Completed[job->Node],job->Fence);RtlZeroMemory(&a->Notify,sizeof(a->Notify));
            a->Notify.InterruptType=DXGK_INTERRUPT_DMA_COMPLETED;a->Notify.DmaCompleted.SubmissionFenceId=job->Fence;
            a->Notify.DmaCompleted.NodeOrdinal=job->Node;
            Signal(a);
            A830FinishJob(job,TRUE);
            A830RecycleJob(a,CONTAINING_RECORD(entry,A830_JOB,Entry));
            if(a->Stopping || a->Failed)break;
            if(!dpu && a->VsyncEnabled && KeQueryInterruptTime()>=nextVsync)break;
        }
        InterlockedExchange(&a->WorkerBusy,0);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}
