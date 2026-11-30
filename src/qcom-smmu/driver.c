#include <ntddk.h>
#include <wdmsec.h>
#include "core.h"
#include "../platform/lock.h"

DRIVER_INITIALIZE DriverEntry;
static QS_CORE Core;
static PUCHAR Registers;
static PULONGLONG IdentityTables;
static FAST_MUTEX Lock;
static PDEVICE_OBJECT ControlDevice;
typedef struct { PDEVICE_OBJECT Lower;IO_REMOVE_LOCK Lock; } QS_DEVICE;
static const GUID DeviceClass={0x725bcc14,0x1a2e,0x45b8,{0xa5,0x69,0x49,0xf5,0x39,0x63,0xdc,0x1e}};

static uint32_t Read(void *cookie,uint32_t offset) {
    UNREFERENCED_PARAMETER(cookie);return READ_REGISTER_ULONG((PULONG)(Registers+offset));
}
static void Write(void *cookie,uint32_t offset,uint32_t value) {
    UNREFERENCED_PARAMETER(cookie);WRITE_REGISTER_ULONG((PULONG)(Registers+offset),value);KeMemoryBarrier();
}
static void Tick(void *cookie) { UNREFERENCED_PARAMETER(cookie);KeStallExecutionProcessor(1); }
static NTSTATUS Complete(PIRP irp,NTSTATUS status,ULONG_PTR bytes) {
    irp->IoStatus.Status=status;irp->IoStatus.Information=bytes;IoCompleteRequest(irp,IO_NO_INCREMENT);return status;
}
static NTSTATUS ForwardComplete(PDEVICE_OBJECT device,PIRP irp,PVOID context) {
    QS_DEVICE *d=context;PIO_STACK_LOCATION stack=IoGetCurrentIrpStackLocation(irp);
    if(NT_SUCCESS(irp->IoStatus.Status)&&stack->MajorFunction==IRP_MJ_POWER&&
       stack->MinorFunction==IRP_MN_SET_POWER&&stack->Parameters.Power.Type==DevicePowerState)
        PoSetPowerState(device,DevicePowerState,stack->Parameters.Power.State);
    if(irp->PendingReturned)IoMarkIrpPending(irp);
    IoReleaseRemoveLock(&d->Lock,irp);return STATUS_CONTINUE_COMPLETION;
}
static NTSTATUS PnpDispatch(PDEVICE_OBJECT device,PIRP irp) {
    QS_DEVICE *d=device->DeviceExtension;PIO_STACK_LOCATION stack=IoGetCurrentIrpStackLocation(irp);
    NTSTATUS status=IoAcquireRemoveLock(&d->Lock,irp);
    if(!NT_SUCCESS(status))return Complete(irp,status,0);
    if(stack->MajorFunction==IRP_MJ_PNP) {
        if(stack->MinorFunction==IRP_MN_QUERY_STOP_DEVICE||stack->MinorFunction==IRP_MN_QUERY_REMOVE_DEVICE) {
            IoReleaseRemoveLock(&d->Lock,irp);return Complete(irp,STATUS_DEVICE_BUSY,0);
        }
        if(stack->MinorFunction==IRP_MN_QUERY_PNP_DEVICE_STATE) {
            irp->IoStatus.Information|=PNP_DEVICE_NOT_DISABLEABLE;irp->IoStatus.Status=STATUS_SUCCESS;
        }
        if(stack->MinorFunction==IRP_MN_REMOVE_DEVICE) {
            PDEVICE_OBJECT lower=d->Lower;IoReleaseRemoveLockAndWait(&d->Lock,irp);
            IoSkipCurrentIrpStackLocation(irp);status=IoCallDriver(lower,irp);
            IoDetachDevice(lower);IoDeleteDevice(device);return status;
        }
    }
    IoCopyCurrentIrpStackLocationToNext(irp);IoSetCompletionRoutine(irp,ForwardComplete,d,TRUE,TRUE,TRUE);
    return stack->MajorFunction==IRP_MJ_POWER?PoCallDriver(d->Lower,irp):IoCallDriver(d->Lower,irp);
}
static NTSTATUS AddDevice(PDRIVER_OBJECT driver,PDEVICE_OBJECT physical) {
    PDEVICE_OBJECT device;
    NTSTATUS status=IoCreateDevice(driver,sizeof(QS_DEVICE),NULL,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,FALSE,&device);
    if(!NT_SUCCESS(status))return status;
    QS_DEVICE *d=device->DeviceExtension;IoInitializeRemoveLock(&d->Lock,'umSQ',0,0);
    d->Lower=IoAttachDeviceToDeviceStack(device,physical);
    if(!d->Lower) { IoDeleteDevice(device);return STATUS_NO_SUCH_DEVICE; }
    device->Flags|=d->Lower->Flags&DO_POWER_PAGABLE;
    device->Flags&=~DO_DEVICE_INITIALIZING;return STATUS_SUCCESS;
}
static NTSTATUS Dispatch(PDEVICE_OBJECT device,PIRP irp) {
    if(device!=ControlDevice)return PnpDispatch(device,irp);
    PIO_STACK_LOCATION stack=IoGetCurrentIrpStackLocation(irp);NTSTATUS status=STATUS_SUCCESS;ULONG_PTR bytes=0;
    if(stack->MajorFunction==IRP_MJ_DEVICE_CONTROL) {
        ULONG code=stack->Parameters.DeviceIoControl.IoControlCode;
        ULONG input=stack->Parameters.DeviceIoControl.InputBufferLength,output=stack->Parameters.DeviceIoControl.OutputBufferLength;
        if(KeGetCurrentIrql()!=PASSIVE_LEVEL)status=STATUS_INVALID_DEVICE_STATE;
        else if(irp->RequestorMode!=KernelMode)status=STATUS_ACCESS_DENIED;
        else if(code!=QCOM_SMMU_IOCTL)status=STATUS_INVALID_DEVICE_REQUEST;
        else if(input!=sizeof(QCOM_SMMU_REQUEST)||output<sizeof(QCOM_SMMU_REPLY))status=STATUS_INVALID_BUFFER_SIZE;
        else {
            KeEnterCriticalRegion();ExAcquireFastMutexUnsafe(&Lock);
            PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquire(&guard,TRUE);
            if(NT_SUCCESS(status)) {
                QCOM_SMMU_REQUEST request=*(QCOM_SMMU_REQUEST *)irp->AssociatedIrp.SystemBuffer;
                QCOM_SMMU_REPLY *reply=irp->AssociatedIrp.SystemBuffer;
                reply->result=(uint32_t)QsExecute(&Core,&request,reply);bytes=sizeof(*reply);
                NTSTATUS released=PlatformLockRelease(&guard);if(!NT_SUCCESS(released))status=released;
            }
            ExReleaseFastMutexUnsafe(&Lock);KeLeaveCriticalRegion();
        }
    } else if(stack->MajorFunction!=IRP_MJ_CREATE&&stack->MajorFunction!=IRP_MJ_CLOSE&&stack->MajorFunction!=IRP_MJ_CLEANUP)
        status=STATUS_INVALID_DEVICE_REQUEST;
    return Complete(irp,status,bytes);
}
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING registry) {
    UNREFERENCED_PARAMETER(registry);NTSTATUS status=STATUS_INSUFFICIENT_RESOURCES;
    PHYSICAL_ADDRESS address;address.QuadPart=0x15000000;
    Registers=MmMapIoSpaceEx(address,0x100000,PAGE_READWRITE|PAGE_NOCACHE);
    if(!Registers)return status;
    PHYSICAL_ADDRESS low={0},high,boundary={0};high.QuadPart=MAXULONG;
    IdentityTables=MmAllocateContiguousMemorySpecifyCache(5*PAGE_SIZE,low,high,boundary,MmNonCached);
    if(!IdentityTables)goto fail;
    RtlZeroMemory(IdentityTables,5*PAGE_SIZE);ULONGLONG physical=MmGetPhysicalAddress(IdentityTables).QuadPart;
    for(ULONG i=0;i<4;i++)IdentityTables[i]=(physical+(1ULL+i)*PAGE_SIZE)|3;
    for(ULONG i=1024;i<2048;i++)IdentityTables[512+i]=((ULONGLONG)i<<21)|0xe41;
    Core.read=Read;Core.write=Write;Core.tick=Tick;
    ExInitializeFastMutex(&Lock);
    PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquire(&guard,TRUE);
    if(!NT_SUCCESS(status))goto fail;
    KeMemoryBarrier();status=QsInitialize(&Core,physical)?STATUS_DEVICE_CONFIGURATION_ERROR:STATUS_SUCCESS;
    NTSTATUS released=PlatformLockRelease(&guard);if(NT_SUCCESS(status))status=released;
    if(!NT_SUCCESS(status))goto fail;
    UNICODE_STRING name,sddl;RtlInitUnicodeString(&name,L"\\Device\\QcomSmmu");
    RtlInitUnicodeString(&sddl,L"D:P(A;;GA;;;SY)");
    status=IoCreateDeviceSecure(driver,0,&name,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,FALSE,&sddl,&DeviceClass,&ControlDevice);
    if(!NT_SUCCESS(status))goto fail;
    for(ULONG i=0;i<=IRP_MJ_MAXIMUM_FUNCTION;i++)driver->MajorFunction[i]=Dispatch;
    driver->DriverExtension->AddDevice=AddDevice;
    ControlDevice->Flags&=~DO_DEVICE_INITIALIZING;return STATUS_SUCCESS;
fail:
    for(ULONG i=0;i<16;i++)if(Core.domains[i].owned)return status;
    if(IdentityTables)MmFreeContiguousMemorySpecifyCache(IdentityTables,5*PAGE_SIZE,MmNonCached);
    MmUnmapIoSpace(Registers,0x100000);return status;
}
