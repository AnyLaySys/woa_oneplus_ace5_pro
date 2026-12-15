#include "cpupower.h"

typedef struct {
    PDEVICE_OBJECT Lower,Physical;
} SM_DEVICE;

NTSTATUS SmConnectInterrupt(PCM_PARTIAL_RESOURCE_DESCRIPTOR resource,PKSERVICE_ROUTINE routine,
                           PVOID context,PKINTERRUPT *interrupt) {
    IO_CONNECT_INTERRUPT_PARAMETERS parameters={0};
    parameters.Version=CONNECT_FULLY_SPECIFIED;
    parameters.FullySpecified.PhysicalDeviceObject=Sm.ResourcePdo;
    parameters.FullySpecified.InterruptObject=interrupt;
    parameters.FullySpecified.ServiceRoutine=routine;
    parameters.FullySpecified.ServiceContext=context;
    parameters.FullySpecified.Vector=resource->u.Interrupt.Vector;
    parameters.FullySpecified.Irql=(KIRQL)resource->u.Interrupt.Level;
    parameters.FullySpecified.SynchronizeIrql=parameters.FullySpecified.Irql;
    parameters.FullySpecified.InterruptMode=LevelSensitive;
    parameters.FullySpecified.ShareVector=(resource->ShareDisposition==CmResourceShareShared);
    parameters.FullySpecified.ProcessorEnableMask=resource->u.Interrupt.Affinity;
    return IoConnectInterruptEx(&parameters);
}

VOID SmDisconnectInterrupt(PKINTERRUPT interrupt) {
    IO_DISCONNECT_INTERRUPT_PARAMETERS parameters={0};
    parameters.Version=CONNECT_FULLY_SPECIFIED;
    parameters.ConnectionContext.InterruptObject=interrupt;
    IoDisconnectInterruptEx(&parameters);
}

static NTSTATUS Start(PDEVICE_OBJECT physical,PIO_STACK_LOCATION stack) {
    static const ULONG gsiv[]={58,803,804};
    PCM_RESOURCE_LIST raw=stack->Parameters.StartDevice.AllocatedResources;
    PCM_RESOURCE_LIST translated=stack->Parameters.StartDevice.AllocatedResourcesTranslated;
    if(!raw || !translated || !raw->Count)return STATUS_SUCCESS;
    if(raw->Count!=1 || translated->Count!=1)return STATUS_DEVICE_CONFIGURATION_ERROR;
    PCM_PARTIAL_RESOURCE_LIST a=&raw->List[0].PartialResourceList;
    PCM_PARTIAL_RESOURCE_LIST b=&translated->List[0].PartialResourceList;
    if(a->Count!=b->Count)return STATUS_DEVICE_CONFIGURATION_ERROR;

    PCM_PARTIAL_RESOURCE_DESCRIPTOR irq[RTL_NUMBER_OF(gsiv)]={0};
    PHYSICAL_ADDRESS rx={0};
    ULONG thermal=0;
    for(ULONG i=0;i<a->Count;i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=&a->PartialDescriptors[i],t=&b->PartialDescriptors[i];
        if(r->Type==CmResourceTypeInterrupt && t->Type==CmResourceTypeInterrupt) {
            if((t->Flags & (CM_RESOURCE_INTERRUPT_LATCHED|CM_RESOURCE_INTERRUPT_MESSAGE)) ||
                !t->u.Interrupt.Affinity)return STATUS_DEVICE_CONFIGURATION_ERROR;
            for(ULONG j=0;j<RTL_NUMBER_OF(gsiv);j++)
                if(r->u.Interrupt.Vector==gsiv[j])irq[j]=t;
        }
        if(r->Type==CmResourceTypeMemory && t->Type==CmResourceTypeMemory) {
            if(r->u.Memory.Start.QuadPart==0x16430000 && t->u.Memory.Length>=0x5000)
                rx=t->u.Memory.Start;
            if(t->u.Memory.Length>=PAGE_SIZE) {
                if(t->u.Memory.Start.QuadPart==0x0c228000)thermal|=1;
                if(t->u.Memory.Start.QuadPart==0x0c229000)thermal|=2;
            }
        }
    }
    if(!rx.QuadPart || thermal!=3 || !irq[0] || !irq[1] || !irq[2])
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    KeWaitForSingleObject(&Sm.Hardware,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=STATUS_DEVICE_BUSY;
    if(!Sm.ResourcePdo) {
        Sm.ResourcePdo=physical;
        status=SmScmiConnect(rx,irq[0]);
        if(NT_SUCCESS(status))status=SmThermalConnect(&irq[1]);
        if(NT_SUCCESS(status)) {
            InterlockedExchange(&Sm.ThermalPending,1);
            KeSetEvent(&Sm.Wake,0,FALSE);
        } else {
            SmScmiDisconnect();
            Sm.ResourcePdo=NULL;
        }
    }
    KeReleaseMutex(&Sm.Hardware,FALSE);
    return status;
}

static VOID Stop(SM_DEVICE *device) {
    KeWaitForSingleObject(&Sm.Hardware,Executive,KernelMode,FALSE,NULL);
    if(Sm.ResourcePdo==device->Physical) {
        SmThermalDisconnect();
        SmScmiDisconnect();
        Sm.ResourcePdo=NULL;
        InterlockedExchange(&Sm.ThermalPending,1);
        KeSetEvent(&Sm.Wake,0,FALSE);
    }
    KeReleaseMutex(&Sm.Hardware,FALSE);
}

static NTSTATUS Complete(PIRP irp,NTSTATUS status) {
    irp->IoStatus.Status=status;
    IoCompleteRequest(irp,IO_NO_INCREMENT);
    return status;
}

NTSTATUS SmForward(PDEVICE_OBJECT object,PIRP irp) {
    if(!object->DeviceExtension)return Complete(irp,STATUS_INVALID_DEVICE_REQUEST);
    SM_DEVICE *device=object->DeviceExtension;
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(device->Lower,irp);
}

NTSTATUS SmPnp(PDEVICE_OBJECT object,PIRP irp) {
    if(!object->DeviceExtension)return Complete(irp,STATUS_INVALID_DEVICE_REQUEST);
    SM_DEVICE *device=object->DeviceExtension;
    PIO_STACK_LOCATION stack=IoGetCurrentIrpStackLocation(irp);
    switch(stack->MinorFunction) {
    case IRP_MN_START_DEVICE: {
        NTSTATUS status=IoForwardIrpSynchronously(device->Lower,irp)?irp->IoStatus.Status:STATUS_UNSUCCESSFUL;
        if(NT_SUCCESS(status))status=Start(device->Physical,stack);
        return Complete(irp,status);
    }
    case IRP_MN_STOP_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
        Stop(device);
        break;
    case IRP_MN_REMOVE_DEVICE: {
        Stop(device);
        PDEVICE_OBJECT lower=device->Lower;
        NTSTATUS status=SmForward(object,irp);
        IoDetachDevice(lower);
        IoDeleteDevice(object);
        return status;
    }
    }
    return SmForward(object,irp);
}

NTSTATUS SmAddDevice(PDRIVER_OBJECT driver,PDEVICE_OBJECT physical) {
    PDEVICE_OBJECT object;
    NTSTATUS status=IoCreateDevice(driver,sizeof(SM_DEVICE),NULL,FILE_DEVICE_UNKNOWN,0,FALSE,&object);
    if(!NT_SUCCESS(status))return status;
    SM_DEVICE *device=object->DeviceExtension;
    device->Physical=physical;
    status=IoAttachDeviceToDeviceStackSafe(object,physical,&device->Lower);
    if(!NT_SUCCESS(status)){IoDeleteDevice(object);return status;}
    object->Flags|=device->Lower->Flags&DO_POWER_PAGABLE;
    object->Flags&=~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
