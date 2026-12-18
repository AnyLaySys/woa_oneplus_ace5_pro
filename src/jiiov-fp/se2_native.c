#include <ntddk.h>
#include <wdf.h>
#include <acpiioct.h>
#include "../qcom-smmu/client.h"
#include "se2_native.h"

NTSTATUS ReadBoardSettings(WDFDEVICE device, const char *method, ULONG *settings) {
    ACPI_EVAL_INPUT_BUFFER in = {0};
    union { ACPI_EVAL_OUTPUT_BUFFER out; UCHAR bytes[sizeof(ACPI_EVAL_OUTPUT_BUFFER)+8]; } response = {0};
    WDF_MEMORY_DESCRIPTOR input, output;
    WDF_REQUEST_SEND_OPTIONS options;
    ULONG_PTR returned = 0;
    in.Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE;
    RtlCopyMemory(in.MethodName, method, 4);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&input, &in, sizeof(in));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&output, &response, sizeof(response));
    WDF_REQUEST_SEND_OPTIONS_INIT(&options, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&options, WDF_REL_TIMEOUT_IN_MS(500));
    NTSTATUS status = WdfIoTargetSendIoctlSynchronously(WdfDeviceGetIoTarget(device),
        NULL, IOCTL_ACPI_EVAL_METHOD, &input, &output, &options, &returned);
    if (!NT_SUCCESS(status)) return status;
    ACPI_EVAL_OUTPUT_BUFFER *out = &response.out;
    if (returned < sizeof(*out) || out->Signature != ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE ||
        out->Count != 1 || out->Argument[0].Type != ACPI_METHOD_ARGUMENT_INTEGER)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONG length = out->Argument[0].DataLength;
    if ((length != 4 && length != 8) ||
        returned < FIELD_OFFSET(ACPI_EVAL_OUTPUT_BUFFER, Argument[0].Data) + length)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONGLONG value = 0;
    RtlCopyMemory(&value, out->Argument[0].Data, length);
    if (value > MAXULONG) return STATUS_DEVICE_CONFIGURATION_ERROR;
    *settings = (ULONG)value;
    return STATUS_SUCCESS;
}


NTSTATUS JfpCheckQupRoute(void) {

    QCOM_SMMU_REQUEST request = {0};
    QCOM_SMMU_REPLY reply;
    request.operation = QCOM_SMMU_CHECK_QUP1;
    request.tag = '2PFJ';
    NTSTATUS route = QcomSmmuCall(&request, &reply);
    if (NT_SUCCESS(route) && reply.count != 2) return STATUS_DEVICE_PROTOCOL_ERROR;
    return route;
}

#include "se2_runtime.inc"
