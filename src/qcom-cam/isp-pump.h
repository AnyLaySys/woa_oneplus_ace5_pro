#pragma once

typedef struct CAM_ISP_PUMP {
    CAM *Camera;
    PEX_TIMER Timer;
    KSPIN_LOCK Lock;
    KEVENT Ready;
    ULONG Active,Owned,Completed,Queued;
    CAM_ISP_NV12_OUTPUT Layout[3];
    ULONGLONG StartSof,StartEof,Sof,Eof,LastTick,MaxGap;
    NTSTATUS Status;
} CAM_ISP_PUMP;

static VOID CamIspPumpTick(PEX_TIMER timer,PVOID context) {
    UNREFERENCED_PARAMETER(timer);
    CAM_ISP_PUMP *p=context;CAM *c=p->Camera;
    KIRQL irql;KeAcquireSpinLock(&p->Lock,&irql);
    if(!NT_SUCCESS(p->Status))goto done;
    ULONGLONG now=KeQueryInterruptTime();
    if(p->LastTick&&now-p->LastTick>p->MaxGap)p->MaxGap=now-p->LastTick;
    p->LastTick=now;
    PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    ULONG bus=CamRead(s,0xa4),ipp=CamRead(s,0xd4),top=CamRead(t,0x88);
    if((ipp&CAM_ISP_IPP_FATAL)||(top&0xf000004)||(CamRead(s,0xb4)&0x25fff000u)||CamRead(t,0x868)||CamRead(t,0x870)) {
        p->Status=STATUS_DATA_ERROR;goto signal;
    }
    ULONGLONG current=CamRead64(s,0x6a8),eof=CamRead64(s,0x6b8);
    if(bus&CAM_ISP_FD_DONE) {
        ULONGLONG sof=CamIspFdFrameSof(current,CamRead64(s,0x6b0),eof,p->StartSof,p->StartEof);
        BOOLEAN address=CamRead(t,0x1490)==p->Layout[p->Active].ImageAddress[0]&&CamRead(t,0x1590)==p->Layout[p->Active].ImageAddress[1];
        if(!address&&p->Queued<3&&current>eof)
            address=CamRead(t,0x1490)==p->Layout[p->Queued].ImageAddress[0]&&CamRead(t,0x1590)==p->Layout[p->Queued].ImageAddress[1]&&
                CamRead(t,0x1494)==p->Layout[p->Active].ImageAddress[0]&&CamRead(t,0x1594)==p->Layout[p->Active].ImageAddress[1];
        if(!sof||eof<=p->StartEof||!address)goto done;
        ULONGLONG period=CamSensorFramePeriod(c);
        if(eof-p->StartEof>period*3/2){p->Status=STATUS_DATA_ERROR;goto signal;}
        CamWrite(s,0xac,CAM_ISP_FD_DONE);CamWrite(s,0x14,1);
        if(CamRead(s,0xa4)&CAM_ISP_FD_DONE){p->Status=STATUS_IO_DEVICE_ERROR;goto signal;}
        p->Completed=p->Active;p->Active=p->Queued;p->Queued=MAXULONG;
        p->Sof=p->StartSof=sof;p->Eof=p->StartEof=eof;
        if(p->Active==MAXULONG) {
            for(ULONG i=0;i<3;i++)if(i!=p->Owned&&i!=p->Completed){p->Active=i;break;}
            if(p->Active>=3){p->Status=STATUS_DEVICE_BUSY;goto signal;}
            CamWrite(t,0x1404,p->Layout[p->Active].ImageAddress[0]);CamWrite(t,0x1504,p->Layout[p->Active].ImageAddress[1]);
            CamCsidCommit(s,1);
        }
        KeSetEvent(&p->Ready,IO_NO_INCREMENT,FALSE);
    }
    if(p->Queued==MAXULONG&&current>p->StartEof&&
       CamRead(t,0x1490)==p->Layout[p->Active].ImageAddress[0]&&CamRead(t,0x1590)==p->Layout[p->Active].ImageAddress[1]) {
        ULONG next=MAXULONG;
        for(ULONG i=0;i<3;i++)if(i!=p->Active&&i!=p->Owned&&i!=p->Completed){next=i;break;}
        if(next==MAXULONG&&p->Completed<3&&p->Completed!=p->Owned){next=p->Completed;p->Completed=MAXULONG;}
        if(next<3) {
            CamWrite(t,0x1404,p->Layout[next].ImageAddress[0]);CamWrite(t,0x1504,p->Layout[next].ImageAddress[1]);
            CamCsidCommit(s,1);p->Queued=next;
        }
    }
    goto done;
signal:
    KeSetEvent(&p->Ready,IO_NO_INCREMENT,FALSE);
done:
    KeReleaseSpinLock(&p->Lock,irql);
}

NTSTATUS CamIspPumpStart(CAM *c) {
    if(c->IspPump||!c->IspAssist||!c->IspFd||!c->DmaActive||!c->RxActive)return STATUS_INVALID_DEVICE_STATE;
    CAM_ISP_PUMP *p=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*p),'uCcQ');
    if(!p)return STATUS_INSUFFICIENT_RESOURCES;
    p->Camera=c;p->Active=c->IspFd->BufferOffset/c->IspSlotBytes;
    p->Owned=c->IspAssistState.BufferOffset/c->IspSlotBytes;p->Completed=p->Queued=MAXULONG;
    p->StartSof=c->IspAssistState.Sof;p->StartEof=c->IspAssistState.Eof;p->Status=STATUS_SUCCESS;
    KeInitializeSpinLock(&p->Lock);KeInitializeEvent(&p->Ready,SynchronizationEvent,FALSE);
    for(ULONG i=0;i<3;i++)if(!CamIspNv12AssistOutput(p->Layout+i,c->IspWidth,c->IspHeight,c->FrameAddress.QuadPart+i*c->IspSlotBytes,c->IspSlotBytes-4096)) {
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
                result->BufferOffset=p->Owned*c->IspSlotBytes;result->Sof=p->Sof;result->Eof=p->Eof;result->QueueTime=0;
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
    if(!NT_SUCCESS(status)) {
        result->QueueTime=p->MaxGap;
        FdMinimalSnapshot(c);c->IspFd->Status=(ULONG)status;
        c->Diag.Step=194;c->Diag.Region=CamTfe;c->Diag.Offset=0x90;c->Diag.Observed=c->IspFd->PixelViolation;
    }
    return status;
}

VOID CamIspPumpRelease(CAM *c) {
    CAM_ISP_PUMP *p=c->IspPump;if(!p)return;
    KIRQL irql;KeAcquireSpinLock(&p->Lock,&irql);p->Owned=MAXULONG;KeReleaseSpinLock(&p->Lock,irql);
}

VOID CamIspPumpStop(CAM *c) {
    if(c->IspCopy){ExFreePoolWithTag(c->IspCopy,'cIcQ');c->IspCopy=NULL;}
    CAM_ISP_PUMP *p=c->IspPump;if(!p)return;
    ExDeleteTimer(p->Timer,TRUE,TRUE,NULL);
    QCAM_ISP_FD_STATE *s=c->IspFd;
    s->BufferOffset=p->Active*c->IspSlotBytes;s->Address=c->FrameAddress.QuadPart+s->BufferOffset;
    s->PhysicalAddress=MmGetPhysicalAddress((PUCHAR)c->Frame+s->BufferOffset).QuadPart;
    s->StartSof=p->StartSof;s->StartEof=p->StartEof;s->FrameSof=s->FrameEof=0;s->Stage&=~16u;s->CompletedFrames=0;
    c->IspPump=NULL;ExFreePoolWithTag(p,'uCcQ');
}
