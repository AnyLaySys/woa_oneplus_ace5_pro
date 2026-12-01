#pragma once

typedef struct CAM_ISP_PUMP {
    CAM *Camera;
    PEX_TIMER Timer;
    KSPIN_LOCK Lock;
    KEVENT Ready;
    ULONG Active,Owned,Completed;
    CAM_ISP_NV12_OUTPUT Layout[3];
    ULONGLONG StartSof,StartEof,Sof,Eof;
    NTSTATUS Status;
} CAM_ISP_PUMP;

static VOID CamIspPumpTick(PEX_TIMER timer,PVOID context) {
    UNREFERENCED_PARAMETER(timer);
    CAM_ISP_PUMP *p=context;CAM *c=p->Camera;
    KIRQL irql;KeAcquireSpinLock(&p->Lock,&irql);
    if(!NT_SUCCESS(p->Status))goto done;
    PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    ULONG bus=CamRead(s,0xa4),ipp=CamRead(s,0xd4),top=CamRead(t,0x88);
    if((ipp&CAM_ISP_IPP_FATAL)||(top&0xf000004)||(CamRead(s,0xb4)&0x25fff000u)||CamRead(t,0x868)||CamRead(t,0x870)) {
        p->Status=STATUS_DATA_ERROR;goto signal;
    }
    if(!(bus&CAM_ISP_FD_DONE))goto done;
    ULONGLONG eof=CamRead64(s,0x6b8),sof=CamIspFdFrameSof(CamRead64(s,0x6a8),CamRead64(s,0x6b0),eof,p->StartSof,p->StartEof);
    if(!CamIspFdFrameReady(bus,ipp,sof,eof,p->StartEof,CamRead(t,0x1490),CamRead(t,0x1590),p->Layout+p->Active))goto done;
    ULONG next=MAXULONG;
    for(ULONG i=0;i<3;i++)if(i!=p->Active&&i!=p->Owned&&i!=p->Completed){next=i;break;}
    if(next==MAXULONG)next=p->Completed;
    if(next>=3||next==p->Owned||next==p->Active){p->Status=STATUS_DEVICE_BUSY;goto signal;}
    CamWrite(s,0xac,CAM_ISP_FD_DONE);CamWrite(s,0x14,1);
    if(CamRead(s,0xa4)&CAM_ISP_FD_DONE){p->Status=STATUS_IO_DEVICE_ERROR;goto signal;}
    CamWrite(t,0x1404,p->Layout[next].ImageAddress[0]);CamWrite(t,0x1504,p->Layout[next].ImageAddress[1]);
    CamCsidCommit(s,1);
    p->Completed=p->Active;p->Active=next;p->Sof=p->StartSof=sof;p->Eof=p->StartEof=eof;
signal:
    KeSetEvent(&p->Ready,IO_NO_INCREMENT,FALSE);
done:
    KeReleaseSpinLock(&p->Lock,irql);
}

NTSTATUS CamIspPumpStart(CAM *c) {
    if(c->IspPump||!c->IspAssist||!c->IspFd||!c->DmaActive||!c->RxActive)return STATUS_INVALID_DEVICE_STATE;
    CAM_ISP_PUMP *p=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*p),'uCcQ');
    if(!p)return STATUS_INSUFFICIENT_RESOURCES;
    p->Camera=c;p->Active=c->IspFd->BufferOffset/QCAM_ISP_HYBRID_OFFSET;
    p->Owned=c->IspAssistState.BufferOffset/QCAM_ISP_HYBRID_OFFSET;p->Completed=MAXULONG;
    p->StartSof=c->IspAssistState.Sof;p->StartEof=c->IspAssistState.Eof;p->Status=STATUS_SUCCESS;
    KeInitializeSpinLock(&p->Lock);KeInitializeEvent(&p->Ready,SynchronizationEvent,FALSE);
    for(ULONG i=0;i<3;i++)if(!CamIspNv12Output(p->Layout+i,1280,720,c->FrameAddress.QuadPart+i*QCAM_ISP_HYBRID_OFFSET,QCAM_FRAME_BYTES)) {
        ExFreePoolWithTag(p,'uCcQ');return STATUS_INVALID_PARAMETER;
    }
    p->Timer=ExAllocateTimer(CamIspPumpTick,p,EX_TIMER_HIGH_RESOLUTION);
    if(!p->Timer){ExFreePoolWithTag(p,'uCcQ');return STATUS_INSUFFICIENT_RESOURCES;}
    c->IspPump=p;ExSetTimer(p->Timer,-1000,5000,NULL);return STATUS_SUCCESS;
}

NTSTATUS CamIspPumpAcquire(CAM *c,WDFREQUEST request,QCAM_ISP_ASSIST_STATE *result) {
    CAM_ISP_PUMP *p=c->IspPump;if(!p)return STATUS_INVALID_DEVICE_STATE;
    ULONGLONG deadline=KeQueryInterruptTime()+10000000;
    NTSTATUS status=STATUS_SUCCESS;
    for(;;) {
        if(!c->Online||WdfRequestIsCanceled(request))return STATUS_CANCELLED;
        KIRQL irql;KeAcquireSpinLock(&p->Lock,&irql);
        status=p->Status;
        if(NT_SUCCESS(status)&&p->Completed!=MAXULONG) {
            if(p->Owned!=MAXULONG)status=STATUS_DEVICE_BUSY;
            else {
                p->Owned=p->Completed;p->Completed=MAXULONG;
                result->BufferOffset=p->Owned*QCAM_ISP_HYBRID_OFFSET;result->Sof=p->Sof;result->Eof=p->Eof;result->QueueTime=0;
            }
            KeReleaseSpinLock(&p->Lock,irql);break;
        }
        KeReleaseSpinLock(&p->Lock,irql);
        if(!NT_SUCCESS(status))break;
        if(KeQueryInterruptTime()>=deadline){status=STATUS_IO_TIMEOUT;break;}
        LARGE_INTEGER interval;interval.QuadPart=-100000;
        KeWaitForSingleObject(&p->Ready,Executive,KernelMode,FALSE,&interval);
    }
    if(NT_SUCCESS(status))status=FdContextRead(c,5);
    if(NT_SUCCESS(status)&&!FdAssistRegisters(c))status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status))status=FdContextRead(c,6);
    return status;
}

VOID CamIspPumpRelease(CAM *c) {
    CAM_ISP_PUMP *p=c->IspPump;if(!p)return;
    KIRQL irql;KeAcquireSpinLock(&p->Lock,&irql);p->Owned=MAXULONG;KeReleaseSpinLock(&p->Lock,irql);
}

VOID CamIspPumpStop(CAM *c) {
    CAM_ISP_PUMP *p=c->IspPump;if(!p)return;
    ExDeleteTimer(p->Timer,TRUE,TRUE,NULL);
    QCAM_ISP_FD_STATE *s=c->IspFd;
    s->BufferOffset=p->Active*QCAM_ISP_HYBRID_OFFSET;s->Address=c->FrameAddress.QuadPart+s->BufferOffset;
    s->PhysicalAddress=MmGetPhysicalAddress((PUCHAR)c->Frame+s->BufferOffset).QuadPart;
    s->StartSof=p->StartSof;s->StartEof=p->StartEof;s->FrameSof=s->FrameEof=0;s->Stage&=~16u;s->CompletedFrames=0;
    c->IspPump=NULL;ExFreePoolWithTag(p,'uCcQ');
}
