#include "cpupower.h"
SM_CONTEXT Sm;

VOID SmSignalEvent(KDPC *dpc,PVOID context,PVOID arg1,PVOID arg2) {
    UNREFERENCED_PARAMETER(dpc);
    UNREFERENCED_PARAMETER(arg1);
    UNREFERENCED_PARAMETER(arg2);
    KeSetEvent((PKEVENT)context,0,FALSE);
}

VOID SmRequestLevel(ULONG domain,ULONG level) {
    if(InterlockedExchange(&Sm.Requested[domain],(LONG)level)==(LONG)level ||
       Sm.Stopping || Sm.Fault || Sm.RegisteredMask!=255)return;
    if(KeGetCurrentIrql()<=DISPATCH_LEVEL)KeSetEvent(&Sm.Wake,0,FALSE);
    else KeInsertQueueDpc(&Sm.WakeDpc,NULL,NULL);
}

static VOID Worker(PVOID context) {
    LARGE_INTEGER timeout;
    PLARGE_INTEGER wait=NULL;
    ULONGLONG thermalDue=0;
    UNREFERENCED_PARAMETER(context);
    KeSetPriorityThread(KeGetCurrentThread(),LOW_REALTIME_PRIORITY);
    for(;;) {
        KeWaitForSingleObject(&Sm.Wake,Executive,KernelMode,FALSE,wait);wait=NULL;
        if(Sm.Stopping)break;
        if(Sm.RegisteredMask!=255 || Sm.Fault)continue;
        KeWaitForSingleObject(&Sm.Hardware,Executive,KernelMode,FALSE,NULL);
        ULONGLONG now=KeQueryInterruptTime();
        if(InterlockedExchange(&Sm.ThermalPending,0) || (thermalDue && now>=thermalDue)) {
            BOOLEAN hot=SmThermalUpdate();
            thermalDue=hot?now+DVFS_SAMPLE_100NS:0;
        }
        for(ULONG d=0;d<SM_DOMAIN_COUNT;d++) {
            ULONG target=min((ULONG)InterlockedCompareExchange(&Sm.Requested[d],0,0),SmEffectiveCeiling(d));
            if((LONG)target==Sm.Applied[d])continue;
            if(!NT_SUCCESS(SmScmiSet(d,target))){InterlockedExchange(&Sm.Fault,1);break;}
        }
        /* Older firmware still needs periodic thermal protection. */
        if(!Sm.ThermalInterrupts && (!thermalDue || thermalDue>now+DVFS_SAMPLE_100NS))
            thermalDue=now+((Sm.Applied[0]>0 || Sm.Applied[1]>0)?DVFS_SAMPLE_100NS:900000);
        KeReleaseMutex(&Sm.Hardware,FALSE);
        if(Sm.Fault)break;
        if(thermalDue) {
            timeout.QuadPart=-(LONGLONG)(thermalDue>now?thermalDue-now:1);
            wait=&timeout;
        }
    }
    KeWaitForSingleObject(&Sm.Hardware,Executive,KernelMode,FALSE,NULL);
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++)if(Sm.Applied[d]!=0)SmScmiSet(d,0);
    KeReleaseMutex(&Sm.Hardware,FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}
static NTSTATUS Shutdown(PDEVICE_OBJECT device,PIRP irp) {
    UNREFERENCED_PARAMETER(device);InterlockedExchange(&Sm.Stopping,1);KeSetEvent(&Sm.Wake,0,FALSE);
    if(Sm.Thread)KeWaitForSingleObject(Sm.Thread,Executive,KernelMode,FALSE,NULL);
    irp->IoStatus.Status=STATUS_SUCCESS;irp->IoStatus.Information=0;
    IoCompleteRequest(irp,0);return STATUS_SUCCESS;
}
static VOID Unload(VOID) {
    InterlockedExchange(&Sm.Stopping,1);KeSetEvent(&Sm.Wake,0,FALSE);
    if(Sm.Thread){KeWaitForSingleObject(Sm.Thread,Executive,KernelMode,FALSE,NULL);ObDereferenceObject(Sm.Thread);}
    KeRemoveQueueDpc(&Sm.WakeDpc);
    if(Sm.ShutdownRegistered)IoUnregisterShutdownNotification(Sm.ShutdownDevice);
    if(Sm.ShutdownDevice)IoDeleteDevice(Sm.ShutdownDevice);
    SmScmiClose();
    SmThermalClose();
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING path) {
    UNREFERENCED_PARAMETER(path);ULONG midr=(ULONG)_ReadStatusReg(ARM64_SYSREG(3,0,0,0,0));
    if((midr!=0x513f0014 && midr!=0x514f0014) || KeQueryActiveProcessorCountEx(0)!=8)return STATUS_NOT_SUPPORTED;
    KeInitializeEvent(&Sm.Wake,SynchronizationEvent,FALSE);
    KeInitializeDpc(&Sm.WakeDpc,SmSignalEvent,&Sm.Wake);
    KeInitializeMutex(&Sm.Hardware,0);
    Sm.ThermalPending=1;
    for(ULONG c=0;c<8;c++)Sm.Core[c].Number=c;
    driver->DriverExtension->AddDevice=SmAddDevice;
    for(ULONG i=0;i<=IRP_MJ_MAXIMUM_FUNCTION;i++)driver->MajorFunction[i]=SmForward;
    driver->MajorFunction[IRP_MJ_PNP]=SmPnp;
    driver->MajorFunction[IRP_MJ_SHUTDOWN]=Shutdown;
    SmThermalInitialize();
    Sm.Retention=SmPsci(0x8400000Au,SM_CPU_SUSPEND)>=0;
    NTSTATUS status=SmScmiInitialize();if(!NT_SUCCESS(status))goto fail;
    SmThermalUpdate();
    PDEVICE_OBJECT device;HANDLE thread;
    status=IoCreateDevice(driver,0,NULL,FILE_DEVICE_UNKNOWN,0,FALSE,&device);
    if(!NT_SUCCESS(status))goto fail;
    Sm.ShutdownDevice=device;
    status=IoRegisterShutdownNotification(device);if(!NT_SUCCESS(status))goto fail;Sm.ShutdownRegistered=TRUE;
    status=PsCreateSystemThread(&thread,THREAD_ALL_ACCESS,NULL,NULL,NULL,Worker,NULL);if(!NT_SUCCESS(status))goto fail;
    status=ObReferenceObjectByHandle(thread,SYNCHRONIZE,*PsThreadType,KernelMode,(PVOID*)&Sm.Thread,NULL);
    if(!NT_SUCCESS(status)){InterlockedExchange(&Sm.Stopping,1);KeSetEvent(&Sm.Wake,0,FALSE);ZwWaitForSingleObject(thread,FALSE,NULL);ZwClose(thread);goto fail;}ZwClose(thread);
    PEP_INFORMATION info={0};PEP_KERNEL_INFORMATION kernel={0};
    info.Version=PEP_INFORMATION_VERSION;info.Size=sizeof(info);info.AcceptDeviceNotification=SmDeviceNotification;info.AcceptProcessorNotification=SmProcessorNotification;
    kernel.Version=PEP_KERNEL_INFORMATION_VERSION;kernel.Size=sizeof(kernel);
    status=PoFxRegisterPlugin(&info,&kernel);if(!NT_SUCCESS(status))goto fail;
    device->Flags&=~DO_DEVICE_INITIALIZING;return STATUS_SUCCESS;
fail:
    Unload();return status;
}
