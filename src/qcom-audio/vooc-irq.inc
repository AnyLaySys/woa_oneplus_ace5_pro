VOID SiaVoocMask(PSIA_DEVICE D,BOOLEAN Enabled)
{
    if(!D->VoocInterrupt)return;
    ULONG Wake=SiaRead32(D->VoocGpio,8)&~0x81u;
    if(Enabled){SiaWrite32(D->VoocGpio,8,Wake|0x80);SiaWrite32(D->VoocPdc,0x2c0,10);}
    else{SiaWrite32(D->VoocPdc,0x2c0,2);SiaWrite32(D->VoocGpio,8,Wake);}
}
static VOID SiaVoocDpc(PKDPC Dpc,PVOID Context,PVOID Arg1,PVOID Arg2)
{
    UNREFERENCED_PARAMETER(Dpc);UNREFERENCED_PARAMETER(Arg1);UNREFERENCED_PARAMETER(Arg2);
    KeSetEvent(&((PSIA_DEVICE)Context)->WorkEvent,IO_NO_INCREMENT,FALSE);
}
static BOOLEAN SiaVoocIsr(PKINTERRUPT Interrupt,PVOID Context)
{
    UNREFERENCED_PARAMETER(Interrupt);PSIA_DEVICE D=Context;
    if(!(SiaRead32(D->VoocPdc,0x2c0)&8))return FALSE;
    SiaVoocMask(D,FALSE);InterlockedExchange(&D->VoocPending,1);
    KeInsertQueueDpc(&D->VoocDpc,NULL,NULL);return TRUE;
}
static NTSTATUS SiaVoocStart(PSIA_DEVICE D,PCM_PARTIAL_RESOURCE_DESCRIPTOR Irq)
{
    if(!Irq)return STATUS_SUCCESS;
    if(!(Irq->Flags&CM_RESOURCE_INTERRUPT_LATCHED))return STATUS_DEVICE_CONFIGURATION_ERROR;
    PHYSICAL_ADDRESS P;P.QuadPart=0x0f1a3000;
    D->VoocGpio=MmMapIoSpaceEx(P,0x1000,PAGE_READWRITE|PAGE_NOCACHE);
    P.QuadPart=0x0b220000;D->VoocPdc=MmMapIoSpaceEx(P,0x2000,PAGE_READWRITE|PAGE_NOCACHE);
    if(!D->VoocGpio || !D->VoocPdc)return STATUS_INSUFFICIENT_RESOURCES;
    if((SiaRead32(D->VoocPdc,0x1000)&0xffffff00)<0x30200)return STATUS_DEVICE_CONFIGURATION_ERROR;
    D->VoocPinSaved=SiaRead32(D->VoocGpio,0);D->VoocWakeSaved=SiaRead32(D->VoocGpio,8);
    D->VoocPdcSaved=SiaRead32(D->VoocPdc,0x2c0);
    KeInitializeDpc(&D->VoocDpc,SiaVoocDpc,D);
    NTSTATUS Status=IoConnectInterrupt(&D->VoocInterrupt,SiaVoocIsr,D,NULL,Irq->u.Interrupt.Vector,
        (KIRQL)Irq->u.Interrupt.Level,(KIRQL)Irq->u.Interrupt.Level,Latched,FALSE,Irq->u.Interrupt.Affinity,FALSE);
    if(NT_SUCCESS(Status)){
        SiaVoocMask(D,FALSE);SiaWrite32(D->VoocGpio,0,(D->VoocPinSaved&~0x3ffu)|3);
    }
    return Status;
}
static VOID SiaVoocStop(PSIA_DEVICE D)
{
    if(D->VoocInterrupt){
        SiaVoocMask(D,FALSE);IoDisconnectInterrupt(D->VoocInterrupt);D->VoocInterrupt=NULL;
        KeFlushQueuedDpcs();
        SiaWrite32(D->VoocGpio,0,D->VoocPinSaved);SiaWrite32(D->VoocGpio,8,D->VoocWakeSaved);
        SiaWrite32(D->VoocPdc,0x2c0,D->VoocPdcSaved);
    }
    if(D->VoocGpio)MmUnmapIoSpace(D->VoocGpio,0x1000);
    if(D->VoocPdc)MmUnmapIoSpace(D->VoocPdc,0x2000);
    D->VoocGpio=D->VoocPdc=NULL;
}
