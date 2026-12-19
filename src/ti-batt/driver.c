#include <ntifs.h>
#include "battery.h"

DRIVER_INITIALIZE DriverEntry;
DRIVER_ADD_DEVICE BatAddDevice;

static NTSTATUS BatCreateClose (PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatDeviceControl (PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatPowerExchange (PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatPnp (PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatPower (PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatUnsupported (PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatComplete (PIRP Irp, NTSTATUS Status);
static DRIVER_UNLOAD BatUnload;
static DRIVER_DISPATCH BatSystemControl;
static WMI_QUERY_REGINFO_CALLBACK BatWmiInfo;
static WMI_QUERY_DATABLOCK_CALLBACK BatWmiData;
static UNICODE_STRING DriverPath;
static const ULONGLONG Hardware[]={BAT_TLMM_PHYS,BAT_SE_PHYS,BAT_CLOCK_PHYS};
static const ULONG HardwareSize[]={BAT_TLMM_SIZE,BAT_SE_SIZE,BAT_CLOCK_SIZE};

VOID
BatSnapshotGet (
    _In_ PBAT_DEVICE Dev,
    _Out_ BAT_SNAPSHOT *Snapshot
    )
{
    KIRQL OldIrql;

    KeAcquireSpinLock (&Dev->Lock, &OldIrql);
    *Snapshot = Dev->Now;
    ULONGLONG Now = KeQueryInterruptTime () / 10000;
    Snapshot->Online = BatSourceOnline(&Dev->Source,Now);
    if (Snapshot->SampleTimeMs > Now || Now - Snapshot->SampleTimeMs > QCB_POWER_MAX_AGE_MS) {
        Snapshot->Valid = FALSE;
    }
    KeReleaseSpinLock (&Dev->Lock, OldIrql);
}

VOID
BatPublishDisplay(PBAT_DEVICE Dev)
{
    ExAcquireFastMutex(&Dev->DisplayLock);
    BAT_SNAPSHOT Snapshot;
    BatSnapshotGet(Dev,&Snapshot);
    ULONG State=0;
    if (!Dev->Stopping && Snapshot.Valid) {
        State=QCB_DISPLAY_VALID|min(Snapshot.Soc,100u);
        if (Snapshot.Online && Snapshot.CurrentMa>0) State|=QCB_DISPLAY_CHARGING;
    }
    ULONGLONG sample=State?(Snapshot.SampleTimeMs<<16)|Snapshot.TempDeciK:0;
    if (Dev->DisplayChannel) ExNotifyCallback(Dev->DisplayChannel,(PVOID)(ULONG_PTR)State,(PVOID)sample);
    ExReleaseFastMutex(&Dev->DisplayLock);
}

NTSTATUS
DriverEntry (
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    ULONG Index;

    DriverPath.MaximumLength=RegistryPath->Length+sizeof(WCHAR);
    DriverPath.Buffer=ExAllocatePool2(POOL_FLAG_NON_PAGED,DriverPath.MaximumLength,'rtPB');
    if(!DriverPath.Buffer)return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyUnicodeString(&DriverPath,RegistryPath);

    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; Index++) {
        DriverObject->MajorFunction[Index] = BatUnsupported;
    }
    DriverObject->MajorFunction[IRP_MJ_CREATE] = BatCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = BatCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BatCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = BatDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = BatPowerExchange;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = BatSystemControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = BatPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = BatPower;
    DriverObject->DriverExtension->AddDevice = BatAddDevice;
    DriverObject->DriverUnload = BatUnload;
    return STATUS_SUCCESS;
}

static VOID
BatUnload (PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER (DriverObject);
    ExFreePoolWithTag(DriverPath.Buffer,'rtPB');
}

NTSTATUS
BatAddDevice (
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject
    )
{
    PDEVICE_OBJECT DeviceObject = NULL;
    PBAT_DEVICE Dev;
    NTSTATUS Status;

    Status = IoCreateDevice (DriverObject, sizeof (BAT_DEVICE), NULL, FILE_DEVICE_BATTERY,
                             FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS (Status)) {
        return Status;
    }

    Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    Dev->Self = DeviceObject;
    Dev->Pdo = PhysicalDeviceObject;
    KeInitializeSpinLock (&Dev->Lock);
    ExInitializeFastMutex(&Dev->DisplayLock);
    KeInitializeEvent (&Dev->StopEvent, NotificationEvent, FALSE);

    Dev->Lower = IoAttachDeviceToDeviceStack (DeviceObject, PhysicalDeviceObject);
    if (Dev->Lower == NULL) {
        IoDeleteDevice (DeviceObject);
        return STATUS_DEVICE_REMOVED;
    }

    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    Status=BatMiniportInit(Dev);
    if(!NT_SUCCESS(Status)){
        IoDetachDevice(Dev->Lower);IoDeleteDevice(DeviceObject);return Status;
    }
    if(!NT_SUCCESS(QcbDisplayChannel(&Dev->DisplayChannel)))Dev->DisplayChannel=NULL;
    Dev->Wmi.QueryWmiRegInfo=BatWmiInfo;
    Dev->Wmi.QueryWmiDataBlock=BatWmiData;
    Dev->WmiRegistered=NT_SUCCESS(IoWMIRegistrationControl(DeviceObject,WMIREG_ACTION_REGISTER));

    return STATUS_SUCCESS;
}

static NTSTATUS
BatHardwareInit (
    _In_ PBAT_DEVICE Dev
    )
{
    PUCHAR *regions[]={&Dev->Tlmm,&Dev->Se,&Dev->Clock};
    for(ULONG i=0;i<RTL_NUMBER_OF(Hardware);i++) {
        PHYSICAL_ADDRESS phys;phys.QuadPart=Hardware[i];
        *regions[i]=MmMapIoSpaceEx(phys,HardwareSize[i],(i==2?PAGE_READONLY:PAGE_READWRITE)|PAGE_NOCACHE);
        if(!*regions[i])return STATUS_INSUFFICIENT_RESOURCES;
    }
    return BatI2cInit(Dev);
}

static NTSTATUS
BatHardwareStart (
    _In_ PBAT_DEVICE Dev
    )
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Thread = NULL;
    NTSTATUS Status;

    KeClearEvent (&Dev->StopEvent);
    InterlockedExchange (&Dev->Stopping, 0);
    Status = BatHardwareInit (Dev);
    if (!NT_SUCCESS (Status)) {
        return Status;
    }

    (VOID)BatGaugeSample(Dev);
    if(!Dev->I2cReady)return STATUS_IO_DEVICE_ERROR;
    InitializeObjectAttributes (&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread (&Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, BatPollThread, Dev);
    if (!NT_SUCCESS (Status)) {
        return Status;
    }

    Dev->Thread = Thread;
    BatPublishDisplay(Dev);

    return STATUS_SUCCESS;
}

static VOID
BatHardwareStop (
    _In_ PBAT_DEVICE Dev
    )
{
    InterlockedExchange (&Dev->Stopping, 1);
    KeSetEvent (&Dev->StopEvent, IO_NO_INCREMENT, FALSE);
    if (Dev->Thread != NULL) {
        (VOID)ZwWaitForSingleObject (Dev->Thread, FALSE, NULL);
        ZwClose (Dev->Thread);
        Dev->Thread = NULL;
    }
    BatI2cStop(Dev);
    KIRQL Irql;
    KeAcquireSpinLock (&Dev->Lock, &Irql);
    Dev->Now.Valid = FALSE;
    Dev->Source.Valid = 0;
    KeReleaseSpinLock (&Dev->Lock, Irql);
    BatPublishDisplay(Dev);
    PUCHAR *regions[]={&Dev->Tlmm,&Dev->Se,&Dev->Clock};
    for(ULONG i=0;i<RTL_NUMBER_OF(Hardware);i++) {
        if(*regions[i]){MmUnmapIoSpace(*regions[i],HardwareSize[i]);*regions[i]=NULL;}
    }
}

static NTSTATUS
BatCreateClose (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    UNREFERENCED_PARAMETER (DeviceObject);

    return BatComplete (Irp, STATUS_SUCCESS);
}

static NTSTATUS
BatWmiInfo(PDEVICE_OBJECT object,PULONG flags,PUNICODE_STRING instance,PUNICODE_STRING *path,
    PUNICODE_STRING mof,PDEVICE_OBJECT *pdo)
{
    UNREFERENCED_PARAMETER(instance);UNREFERENCED_PARAMETER(mof);
    PBAT_DEVICE dev=object->DeviceExtension;
    *flags=WMIREG_FLAG_INSTANCE_PDO;*path=&DriverPath;*pdo=dev->Pdo;return STATUS_SUCCESS;
}
static NTSTATUS
BatWmiData(PDEVICE_OBJECT object,PIRP irp,ULONG guid,ULONG index,ULONG count,PULONG lengths,ULONG size,PUCHAR buffer)
{
    PBAT_DEVICE dev=object->DeviceExtension;
    if(index || count!=1)return WmiCompleteRequest(object,irp,STATUS_WMI_INSTANCE_NOT_FOUND,0,IO_NO_INCREMENT);
    NTSTATUS status=BatteryClassQueryWmiDataBlock(dev->ClassData,object,irp,guid,lengths,size,buffer);
    return status==STATUS_WMI_GUID_NOT_FOUND?WmiCompleteRequest(object,irp,status,0,IO_NO_INCREMENT):status;
}
static NTSTATUS
BatSystemControl(PDEVICE_OBJECT object,PIRP irp)
{
    PBAT_DEVICE dev=object->DeviceExtension;
    SYSCTL_IRP_DISPOSITION disposition=IrpForward;NTSTATUS status=STATUS_NOT_SUPPORTED;
    if(dev->ClassData)status=BatteryClassSystemControl(dev->ClassData,&dev->Wmi,object,irp,&disposition);
    if(disposition==IrpProcessed)return status;
    if(disposition==IrpNotCompleted){IoCompleteRequest(irp,IO_NO_INCREMENT);return status;}
    IoSkipCurrentIrpStackLocation(irp);return IoCallDriver(dev->Lower,irp);
}

static NTSTATUS
BatDeviceControl (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation (Irp);
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    NTSTATUS Status = STATUS_NOT_SUPPORTED;

    if ((Code >> 16) == FILE_DEVICE_BATTERY) {
        if (Dev->ClassData != NULL) {
            Status = BatteryClassIoctl (Dev->ClassData, Irp);
        }
        if (Status != STATUS_NOT_SUPPORTED) {
            return Status;
        }
        return BatComplete (Irp, STATUS_INVALID_DEVICE_REQUEST);
    }

    IoSkipCurrentIrpStackLocation (Irp);
    return IoCallDriver (Dev->Lower, Irp);
}

static NTSTATUS
BatPowerExchange (PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation (Irp);
    if(Stack->Parameters.DeviceIoControl.IoControlCode!=QCB_POWER_EXCHANGE ||
       Irp->RequestorMode!=KernelMode || Dev->Stopping ||
       Stack->Parameters.DeviceIoControl.InputBufferLength!=sizeof(QCB_SOURCE) ||
       Stack->Parameters.DeviceIoControl.OutputBufferLength<sizeof(QCB_POWER))
        return BatComplete(Irp,STATUS_INVALID_DEVICE_REQUEST);

    QCB_SOURCE Source=*(QCB_SOURCE *)Irp->AssociatedIrp.SystemBuffer;
    QCB_POWER *Power=Irp->AssociatedIrp.SystemBuffer;
    ULONGLONG Now=KeQueryInterruptTime()/10000;
    if(Source.Valid>1 || Source.Online>1 || Source.TimeMs>Now ||
       Now-Source.TimeMs>QCB_SOURCE_MAX_AGE_MS)Source.Valid=0;
    BOOLEAN Online=Source.Valid && Source.Online;
    KIRQL Irql;
    KeAcquireSpinLock(&Dev->Lock,&Irql);
    BOOLEAN Changed=Dev->Now.Online!=Online;
    Dev->Source=Source;
    Dev->Now.Online=Online;
    KeReleaseSpinLock(&Dev->Lock,Irql);

    BAT_SNAPSHOT S;
    BatSnapshotGet(Dev,&S);
    RtlZeroMemory(Power,sizeof(*Power));
    Power->SampleTimeMs=S.SampleTimeMs;
    Power->Valid=S.Valid;
    Power->Soc=S.Soc;
    Power->TemperatureDeciK=S.TempDeciK;
    Power->VoltageMv=S.VoltageMv;
    Power->CurrentMa=S.CurrentMa;
    Power->RemainingMah=S.RemainingMah;
    Power->FullMah=S.FullMah;
    Power->CellValid=S.CellValid;
    Power->Cell1Mv=S.Cell1Mv;
    Power->Cell2Mv=S.Cell2Mv;
    Power->BatteryStatus=S.BatteryStatus;
    Power->ChargingVoltageMv=S.ChargingVoltageMv;
    Power->ChargingCurrentMa=S.ChargingCurrentMa;
    if(Changed) {
        BatPublishDisplay(Dev);
        if(Dev->ClassData)BatteryClassStatusNotify(Dev->ClassData);
    }
    Irp->IoStatus.Status=STATUS_SUCCESS;
    Irp->IoStatus.Information=sizeof(*Power);
    IoCompleteRequest (Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS
BatUnsupported (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    UNREFERENCED_PARAMETER (DeviceObject);

    return BatComplete (Irp, STATUS_INVALID_DEVICE_REQUEST);
}

static NTSTATUS
BatComplete (PIRP Irp, NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest (Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS
BatPnp (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation (Irp);
    NTSTATUS Status;

    switch (Stack->MinorFunction) {
    case IRP_MN_START_DEVICE: {
        PCM_RESOURCE_LIST resources=Stack->Parameters.StartDevice.AllocatedResourcesTranslated;
        ULONG mask=0;if(!resources)return BatComplete(Irp,STATUS_DEVICE_CONFIGURATION_ERROR);
        for(ULONG i=0;i<resources->Count;i++) {
            PCM_PARTIAL_RESOURCE_LIST list=&resources->List[i].PartialResourceList;
            for(ULONG n=0;n<list->Count;n++) {
                PCM_PARTIAL_RESOURCE_DESCRIPTOR r=&list->PartialDescriptors[n];
                ULONG slot=0;
                if(r->Type==CmResourceTypeMemory) {
                    while(slot<RTL_NUMBER_OF(Hardware) &&
                        ((ULONGLONG)r->u.Memory.Start.QuadPart!=Hardware[slot] || r->u.Memory.Length!=HardwareSize[slot]))slot++;
                    if(slot==RTL_NUMBER_OF(Hardware))return BatComplete(Irp,STATUS_DEVICE_CONFIGURATION_ERROR);
                }else if(r->Type==CmResourceTypeInterrupt){slot=3;Dev->Irq=*r;}
                else return BatComplete(Irp,STATUS_DEVICE_CONFIGURATION_ERROR);
                if(mask&(1u<<slot))return BatComplete(Irp,STATUS_DEVICE_CONFIGURATION_ERROR);
                mask|=1u<<slot;
            }
        }
        if(mask!=15)return BatComplete(Irp,STATUS_DEVICE_CONFIGURATION_ERROR);
        if(!IoForwardIrpSynchronously(Dev->Lower,Irp))return BatComplete(Irp,STATUS_UNSUCCESSFUL);
        Status=Irp->IoStatus.Status;
        if(NT_SUCCESS(Status))Status=BatHardwareStart(Dev);
        if(!NT_SUCCESS(Status))BatHardwareStop(Dev);
        return BatComplete(Irp,Status);
    }

    case IRP_MN_STOP_DEVICE:
        BatHardwareStop (Dev);
        break;

    case IRP_MN_REMOVE_DEVICE:
        BatHardwareStop (Dev);
        BatMiniportStop (Dev);
        IoSkipCurrentIrpStackLocation (Irp);
        Status = IoCallDriver (Dev->Lower, Irp);
        IoDetachDevice (Dev->Lower);
        ExAcquireFastMutex(&Dev->DisplayLock);
        if(Dev->DisplayChannel) {
            ObDereferenceObject(Dev->DisplayChannel);
            Dev->DisplayChannel=NULL;
        }
        ExReleaseFastMutex(&Dev->DisplayLock);

        IoDeleteDevice (DeviceObject);
        return Status;

    case IRP_MN_SURPRISE_REMOVAL:
        BatHardwareStop (Dev);
        BatMiniportStop (Dev);
        break;

    default:
        break;
    }

    IoSkipCurrentIrpStackLocation (Irp);
    return IoCallDriver (Dev->Lower, Irp);
}

static NTSTATUS
BatPower (
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation (Irp);
    return PoCallDriver (Dev->Lower, Irp);
}
