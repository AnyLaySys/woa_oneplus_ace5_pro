#include "cpupower.h"
SM_CONTEXT Sm;

VOID SmRequestLevel(ULONG domain,ULONG level) {
    if(InterlockedExchange(&Sm.Requested[domain],(LONG)level)!=(LONG)level &&
       !Sm.Stopping && !Sm.Fault && Sm.RegisteredMask==255 && KeGetCurrentIrql()<=DISPATCH_LEVEL)
        KeSetEvent(&Sm.Wake,0,FALSE);
}

static VOID Worker(PVOID context) {
    LARGE_INTEGER timeout;PLARGE_INTEGER wait=NULL;ULONGLONG lastThermal=0;
    UNREFERENCED_PARAMETER(context);
    for(;;) {
        KeWaitForSingleObject(&Sm.Wake,Executive,KernelMode,FALSE,wait);wait=NULL;
        if(Sm.Stopping)break;
        if(Sm.RegisteredMask!=255 || Sm.Fault)continue;
        ULONGLONG now=KeQueryInterruptTime();
        if(now-lastThermal>=DVFS_SAMPLE_100NS){SmThermalUpdate();lastThermal=now;}
        for(ULONG d=0;d<2;d++) {
            ULONG target=min((ULONG)InterlockedCompareExchange(&Sm.Requested[d],0,0),SmEffectiveCeiling(d));
            if((LONG)target==Sm.Applied[d])continue;
            if(!NT_SUCCESS(SmScmiSet(d,target)))InterlockedExchange(&Sm.Fault,1);
        }
        if(Sm.Fault)break;
        timeout.QuadPart=(Sm.Applied[0]>0 || Sm.Applied[1]>0 || Sm.ThermalLimit[0]<SM_LEVEL_COUNT-1 || Sm.ThermalLimit[1]<SM_LEVEL_COUNT-1)?-(LONGLONG)DVFS_SAMPLE_100NS:-900000;
        wait=&timeout;
    }
    for(ULONG d=0;d<2;d++)if(Sm.Applied[d]!=0)SmScmiSet(d,0);
    PsTerminateSystemThread(STATUS_SUCCESS);
}
static NTSTATUS Shutdown(PDEVICE_OBJECT device,PIRP irp) {
    UNREFERENCED_PARAMETER(device);InterlockedExchange(&Sm.Stopping,1);KeSetEvent(&Sm.Wake,0,FALSE);
    if(Sm.Thread)KeWaitForSingleObject(Sm.Thread,Executive,KernelMode,FALSE,NULL);
    irp->IoStatus.Status=STATUS_SUCCESS;irp->IoStatus.Information=0;
    IoCompleteRequest(irp,0);return STATUS_SUCCESS;
}
static VOID Unload(PDRIVER_OBJECT driver) {
    InterlockedExchange(&Sm.Stopping,1);KeSetEvent(&Sm.Wake,0,FALSE);
    if(Sm.Thread){KeWaitForSingleObject(Sm.Thread,Executive,KernelMode,FALSE,NULL);ObDereferenceObject(Sm.Thread);}
    if(Sm.ShutdownRegistered)IoUnregisterShutdownNotification(driver->DeviceObject);
    if(driver->DeviceObject)IoDeleteDevice(driver->DeviceObject);
    SmScmiClose();
    SmThermalClose();
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING path) {
    UNREFERENCED_PARAMETER(path);ULONG midr=(ULONG)_ReadStatusReg(ARM64_SYSREG(3,0,0,0,0));
    if((midr!=0x513f0014 && midr!=0x514f0014) || KeQueryActiveProcessorCountEx(0)!=8)return STATUS_NOT_SUPPORTED;
    KeInitializeEvent(&Sm.Wake,SynchronizationEvent,FALSE);
    for(ULONG c=0;c<8;c++)Sm.Core[c].Number=c;
    driver->MajorFunction[IRP_MJ_SHUTDOWN]=Shutdown;
    SmThermalInitialize();
    Sm.Retention=SmPsci(0x8400000Au,SM_CPU_SUSPEND)>=0;
    NTSTATUS status=SmScmiInitialize();if(!NT_SUCCESS(status))goto fail;
    SmThermalUpdate();
    PDEVICE_OBJECT device;HANDLE thread;
    status=IoCreateDevice(driver,0,NULL,FILE_DEVICE_UNKNOWN,0,FALSE,&device);
    if(!NT_SUCCESS(status))goto fail;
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
    Unload(driver);return status;
}
