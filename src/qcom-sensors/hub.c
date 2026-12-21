#include <ntddk.h>
#include <wdf.h>

static EVT_WDF_DRIVER_DEVICE_ADD Add;
static NTSTATUS Add(WDFDRIVER driver, PWDFDEVICE_INIT init) {
    UNREFERENCED_PARAMETER(driver);
    WDFDEVICE hub;
    NTSTATUS status = WdfDeviceCreate(&init, WDF_NO_OBJECT_ATTRIBUTES, &hub);
    if (!NT_SUCCESS(status)) return status;
    PNP_BUS_INFORMATION bus = { { 0x93d353e8, 0x2e02, 0x4d35, { 0x9a, 0x94, 0x5d, 0xb7, 0xbf, 0x43, 0xbd, 0x72 } }, Internal, 0 };
    WdfDeviceSetBusInformationForChildren(hub, &bus);
    static const PCWSTR ids[] = { L"QCOM\\AK09919", L"QCOM\\TCS3720", L"QCOM\\STK37600", L"QCOM\\PEDOMETER", L"QCOM\\ACTIVITY" };
    DECLARE_CONST_UNICODE_STRING(instance, L"0");
    for (ULONG i = 0; i < RTL_NUMBER_OF(ids); i++) {
        UNICODE_STRING id;
        RtlInitUnicodeString(&id, ids[i]);
        PWDFDEVICE_INIT child = WdfPdoInitAllocate(hub);
        if (!child) return STATUS_INSUFFICIENT_RESOURCES;
        status = WdfPdoInitAssignDeviceID(child, &id);
        if (NT_SUCCESS(status)) status = WdfPdoInitAddHardwareID(child, &id);
        if (NT_SUCCESS(status)) status = WdfPdoInitAssignInstanceID(child, &instance);
        WDFDEVICE device = NULL;
        if (NT_SUCCESS(status)) status = WdfDeviceCreate(&child, WDF_NO_OBJECT_ATTRIBUTES, &device);
        if (!NT_SUCCESS(status)) {
            if (child) WdfDeviceInitFree(child);
            return status;
        }
        status = WdfFdoAddStaticChild(hub, device);
        if (!NT_SUCCESS(status)) {
            WdfObjectDelete(device);
            return status;
        }
    }
    return STATUS_SUCCESS;
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path) {
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, Add);
    return WdfDriverCreate(driver, path, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
