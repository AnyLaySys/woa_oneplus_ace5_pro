#include <ntddk.h>
#include <wdf.h>
#include <initguid.h>
typedef ULONG DWORD;
typedef UCHAR BYTE;
typedef LONG HRESULT;
typedef LONG BOOL;
typedef struct { LONG x, y; } POINT;
typedef struct { LONG left, top, right, bottom; } RECT;
#define SECURITY_MAX_SID_SIZE 68
#include <winbio_ioctl.h>
#include <winbio_err.h>

#define JV_RAW_IMPL
#include "capture_state.h"
#include "se2_native.h"

typedef struct {
    ULONG FingerGeneration;
    ULONG IdentifyExposure;
    WDFQUEUE Waiting;
    WDFTIMER ContactTimer;
    JFP_NATIVE Native;
} FP_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(FP_CONTEXT, FpContext)

static void DelaySixMs(void) {
    LARGE_INTEGER interval;
    interval.QuadPart = -60000;
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

#include "se2_session.h"
#include "pads.h"

static NTSTATUS Output(WDFREQUEST request, const VOID *data, SIZE_T size) {
    PVOID output = NULL;
    SIZE_T length = 0;
    NTSTATUS status = WdfRequestRetrieveOutputBuffer(request, sizeof(ULONG), &output, &length);
    if (!NT_SUCCESS(status)) return status;
    if (length < size) {
        *(PULONG)output = (ULONG)size;
        size=sizeof(ULONG);
    } else {
        RtlCopyMemory(output, data, size);
    }
    WdfRequestCompleteWithInformation(request, STATUS_SUCCESS, size);
    return STATUS_PENDING;
}

static BOOLEAN CaptureReleased(const JFP_PAD_RESULT *r){
    return !(r->Power.Final[0]!=3200 || r->Power.Final[1]!=7 ||
                r->Power.Final[2] || r->Power.Restored!=1 || r->Restored!=15 ||
                r->Cycle.Uncertain || r->Cycle.Masks || !r->Cycle.Released ||
                r->Cycle.After || r->Cycle.Stop || !(r->Cycle.Branch&0x80000000u) ||
                r->Cycle.Branch==MAXULONG || r->Loopback || r->Phase!=1 || r->Polarity!=4 ||
                r->Cs || r->Invert || r->IdentityStatus || r->Count!=6 ||
        r->Power.Reset || r->Power.ReleaseStatus);
}
#include "panel_capture.h"
#include "wbdi_capture.h"

static VOID Control(WDFQUEUE queue, WDFREQUEST request, SIZE_T output, SIZE_T input, ULONG code) {

    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    if (code != IOCTL_BIOMETRIC_CAPTURE_DATA && input) {
        WdfRequestComplete(request, STATUS_INVALID_PARAMETER);
        return;
    }
    JFP_NATIVE *n=&FpContext(WdfIoQueueGetDevice(queue))->Native;
    switch (code) {
    case IOCTL_BIOMETRIC_GET_ATTRIBUTES: {
        WINBIO_SENSOR_ATTRIBUTES attributes={
            .PayloadSize=sizeof(attributes),
            .WinBioVersion={WINBIO_WBDI_MAJOR_VERSION,WINBIO_WBDI_MINOR_VERSION},
            .SensorType=WINBIO_TYPE_FINGERPRINT,.SensorSubType=WINBIO_FP_SENSOR_SUBTYPE_TOUCH,
            .Capabilities=WINBIO_CAPABILITY_SENSOR,.ManufacturerName=L"Jiiov",.ModelName=L"JV0301"};
        status = Output(request, &attributes, sizeof(attributes));
        break;
    }
    case IOCTL_BIOMETRIC_GET_SENSOR_STATUS: {
        BOOLEAN ready=ReaderReady(n);
        WINBIO_DIAGNOSTICS state={.PayloadSize=sizeof(state),
            .WinBioHresult=ready?0:WINBIO_E_SENSOR_UNAVAILABLE,
            .SensorStatus=ready?WINBIO_SENSOR_READY:WINBIO_SENSOR_STATUS_UNKNOWN};
        status=Output(request,&state,sizeof(state));
        break;
    }
    case IOCTL_BIOMETRIC_RESET: {
        WINBIO_BLANK_PAYLOAD result={.PayloadSize=sizeof(result),.WinBioHresult=WINBIO_E_SENSOR_UNAVAILABLE};
        status = Output(request, &result, sizeof(result));
        break;
    }
    case IOCTL_BIOMETRIC_CALIBRATE: {
        WINBIO_CALIBRATION_INFO result={.PayloadSize=sizeof(result),.WinBioHresult=WINBIO_E_SENSOR_UNAVAILABLE};
        status = Output(request, &result, sizeof(result));
        break;
    }
    case IOCTL_BIOMETRIC_CAPTURE_DATA: {
        WINBIO_CAPTURE_PARAMETERS *parameters = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*parameters), (PVOID *)&parameters, NULL);
        if (!NT_SUCCESS(status)) break;
        if (input != sizeof(*parameters) || parameters->PayloadSize != sizeof(*parameters)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status=CaptureVendor(request,n,parameters,output);
        break;
    }
    default:
        break;
    }
    if (status != STATUS_PENDING) WdfRequestComplete(request, status);
}

static EVT_WDF_DEVICE_PREPARE_HARDWARE PrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE ReleaseHardware;

static NTSTATUS PrepareHardware(WDFDEVICE device, WDFCMRESLIST raw, WDFCMRESLIST resources) {
    UNREFERENCED_PARAMETER(raw);
    WCHAR enumerator[32] = {0};
    ULONG length = 0;
    NTSTATUS status = WdfDeviceQueryProperty(device, DevicePropertyEnumeratorName,
                                             sizeof(enumerator), enumerator, &length);
    if (!NT_SUCCESS(status)) return status;
    if (!length || length > sizeof(enumerator) || length % sizeof(WCHAR) ||
        enumerator[length / sizeof(WCHAR) - 1] != 0) return STATUS_DEVICE_CONFIGURATION_ERROR;
    UNICODE_STRING bus;
    RtlInitUnicodeString(&bus, enumerator);
    DECLARE_CONST_UNICODE_STRING(acpi, L"ACPI");
    if(!RtlEqualUnicodeString(&bus,&acpi,TRUE))return STATUS_DEVICE_CONFIGURATION_ERROR;
    JFP_NATIVE *n=&FpContext(device)->Native;
    status=JfpNativePrepare(n,device,resources);
    if(NT_SUCCESS(status))n->Provider.QueuePowered=TRUE;
    return status;
}

static NTSTATUS ReleaseHardware(WDFDEVICE device,WDFCMRESLIST resources){
    UNREFERENCED_PARAMETER(resources);
    JFP_NATIVE *n=&FpContext(device)->Native;
    return n->Prepared?JfpNativeRelease(n):STATUS_SUCCESS;
}

static EVT_WDF_DEVICE_D0_EXIT NativeD0Exit;
static NTSTATUS NativeD0Exit(WDFDEVICE device, WDF_POWER_DEVICE_STATE state) {
    UNREFERENCED_PARAMETER(state);
    JFP_NATIVE *n = &FpContext(device)->Native;
    return n->Prepared ? JfpSe2Recover(&n->Provider) : STATUS_SUCCESS;
}

static NTSTATUS Add(WDFDRIVER driver, PWDFDEVICE_INIT init) {
    UNREFERENCED_PARAMETER(driver);
    DECLARE_CONST_UNICODE_STRING(security, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    WdfDeviceInitSetDeviceType(init, FILE_DEVICE_BIOMETRIC);
    WdfDeviceInitSetIoType(init, WdfDeviceIoBuffered);
    WdfDeviceInitSetCharacteristics(init, FILE_AUTOGENERATED_DEVICE_NAME | FILE_DEVICE_SECURE_OPEN, TRUE);
    NTSTATUS status = WdfDeviceInitAssignSDDLString(init, &security);
    if (!NT_SUCCESS(status)) return status;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, FP_CONTEXT);
    WDF_PNPPOWER_EVENT_CALLBACKS callbacks;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&callbacks);
    callbacks.EvtDevicePrepareHardware = PrepareHardware;
    callbacks.EvtDeviceReleaseHardware = ReleaseHardware;
    callbacks.EvtDeviceD0Exit = NativeD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &callbacks);
    attributes.ExecutionLevel = WdfExecutionLevelPassive;
    WDFDEVICE device;
    status = WdfDeviceCreate(&init, &attributes, &device);
    if (!NT_SUCCESS(status)) return status;
    status = WdfDeviceCreateDeviceInterface(device, &GUID_DEVINTERFACE_BIOMETRIC_READER, NULL);
    if (!NT_SUCCESS(status)) return status;
    WDF_IO_QUEUE_CONFIG queue;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.EvtIoDeviceControl = Control;
    status=WdfIoQueueCreate(device,&queue,WDF_NO_OBJECT_ATTRIBUTES,NULL);
    if(!NT_SUCCESS(status))return status;
    FP_CONTEXT *ctx=FpContext(device);
    WDF_IO_QUEUE_CONFIG_INIT(&queue,WdfIoQueueDispatchManual);
    status=WdfIoQueueCreate(device,&queue,WDF_NO_OBJECT_ATTRIBUTES,&ctx->Waiting);
    if(!NT_SUCCESS(status))return status;
    WDF_TIMER_CONFIG timer;
    WDF_TIMER_CONFIG_INIT(&timer,JfpContactTimer);
    timer.AutomaticSerialization=FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject=device;
    attributes.ExecutionLevel=WdfExecutionLevelPassive;
    return WdfTimerCreate(&timer,&attributes,&ctx->ContactTimer);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry) {
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, Add);
    return WdfDriverCreate(driver, registry, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
