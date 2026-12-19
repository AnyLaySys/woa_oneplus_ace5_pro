static BOOLEAN SetFingerFill(A830_ADAPTER *a,BOOLEAN on,PKEVENT cancel){
    InterlockedExchange64(&a->FingerFillUntil,on?(LONG64)KeQueryInterruptTime()+7000000:0);
    KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    if(!on && ReadAcquire(&a->FingerFillLatched) && !a->Stopping)
        (void)A830QueuePlanes(a,NULL,NULL);
    ULONGLONG end=KeQueryInterruptTime()+1500000;
    LARGE_INTEGER delay={.QuadPart=-20000};
    do{
        if(ReadAcquire(&a->FingerFillLatched)==on)return TRUE;
        if(a->Stopping || (cancel && KeReadStateEvent(cancel)))break;
        KeDelayExecutionThread(KernelMode,FALSE,&delay);
    }while(KeQueryInterruptTime()<end);
    return FALSE;
}
NTSTATUS A830FingerPulse(A830_ADAPTER *a,const JFP_LIGHT_EVENTS *events) {
    if(!events || !events->Ready || !events->Done || KeGetCurrentIrql()!=PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status=STATUS_DEVICE_NOT_READY;
    if(ReadAcquire(&a->FingerFillLatched))return STATUS_DEVICE_BUSY;
    if(!SetFingerFill(a,TRUE,events->Done))goto clear;
    LockPanel(a);
    if(!A830FingerVisible(a) || a->BrightnessQueued || !a->PanelBrightness ||
       KeReadStateEvent(events->Done) || !HbmSafe(a,KeQueryInterruptTime()))goto done;
    USHORT saved=a->PanelBrightness;
    const USHORT peak=0x0EE0;
    status=saved==peak?STATUS_SUCCESS:Send(0x51,peak);
    if(status==STATUS_SUCCESS){
        a->PanelBrightness=peak;
        LARGE_INTEGER settle={.QuadPart=-250000};
        if(KeWaitForSingleObject(events->Done,Executive,KernelMode,FALSE,&settle)==STATUS_TIMEOUT &&
           ReadAcquire(&a->FingerFillLatched) &&
           (ULONGLONG)ReadAcquire64(&a->FingerFillUntil)>KeQueryInterruptTime()+4500000){
            KeSetEvent(events->Ready,IO_NO_INCREMENT,FALSE);
            LARGE_INTEGER deadline={.QuadPart=-4500000};
            if(KeWaitForSingleObject(events->Done,Executive,KernelMode,FALSE,&deadline)!=STATUS_SUCCESS)
                status=STATUS_IO_TIMEOUT;
        }else status=STATUS_CANCELLED;
    }
    if(status==STATUS_SUCCESS && !ReadAcquire(&a->FingerFillLatched))status=STATUS_DEVICE_NOT_READY;
    if(saved!=peak){
        NTSTATUS restored=STATUS_UNSUCCESSFUL;
        for(int i=0;i<3 && restored!=STATUS_SUCCESS;i++)restored=Send(0x51,saved);
        if(restored==STATUS_SUCCESS)a->PanelBrightness=saved;
        else {
            status=STATUS_IO_DEVICE_ERROR;
            a->PanelBrightness=peak;
            QueueFade(a);
        }
    }
done:
    UnlockPanel(a);
clear:
    return SetFingerFill(a,FALSE,NULL)?status:STATUS_DEVICE_NOT_READY;
}
