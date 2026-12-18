#ifdef _WIN32
#include <ntddk.h>
#include <wdf.h>
#endif
#include "se2_provider.h"

enum { Se2Idle, Se2Allocating, Se2Reserved, Se2Starting, Se2Started,
       Se2Stopping, Se2Quarantined };

static VOID Reference(PVOID context) {
    JFP_SE2_PROVIDER *p = context;
    WdfObjectReference(p->Device);
}

static VOID Dereference(PVOID context) {
    JFP_SE2_PROVIDER *p = context;
    WdfObjectDereference(p->Device);
}

static NTSTATUS Acquire(PVOID context, LARGE_INTEGER connection, ULONG bytes,
                        PVOID *lease, JFP_SE2_RESOURCES *resources) {
    JFP_SE2_PROVIDER *p = context;
    if (!lease || !resources || !p || bytes != JFP_SE2_ARENA_SIZE)
        return STATUS_INVALID_PARAMETER;
    *lease = NULL;
    RtlZeroMemory(resources, sizeof(*resources));
    if (p->Connection.QuadPart != connection.QuadPart) return STATUS_DEVICE_NOT_CONNECTED;
    if (InterlockedCompareExchange(&p->State, Se2Allocating, Se2Idle) != Se2Idle)
        return STATUS_DEVICE_BUSY;
    NTSTATUS status = STATUS_SUCCESS;
    if (!p->QueuePowered) status = WdfDeviceStopIdle(p->Device, TRUE);
    if (!NT_SUCCESS(status)) goto idle;
    WDF_COMMON_BUFFER_CONFIG config;
    WDF_COMMON_BUFFER_CONFIG_INIT(&config, HSP_EV_BYTES - 1);
    status = WdfCommonBufferCreateWithConfig(p->Dma, bytes, &config,
                                            WDF_NO_OBJECT_ATTRIBUTES, &p->Buffer);
    if (!NT_SUCCESS(status)) {
        p->Buffer = NULL;
        if (!p->QueuePowered) WdfDeviceResumeIdle(p->Device);
        goto idle;
    }
    resources->Wrapper = 1;
    resources->Engine = 2;
    resources->BitsPerWord = 8;
    resources->Cpu = WdfCommonBufferGetAlignedVirtualAddress(p->Buffer);
    resources->Dma = WdfCommonBufferGetAlignedLogicalAddress(p->Buffer);
    resources->Length = bytes;
    resources->Window = p->Window;
    resources->Config = p->Config;
    *lease = p;
    InterlockedExchange(&p->State, Se2Reserved);
    return STATUS_SUCCESS;
idle:
    InterlockedExchange(&p->State, Se2Idle);
    return status;
}

static NTSTATUS Start(PVOID lease, const GPI_SPI_RINGS *rings) {
    JFP_SE2_PROVIDER *p = lease;
    if (!p || !rings) return STATUS_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&p->State, Se2Starting, Se2Reserved) != Se2Reserved)
        return STATUS_INVALID_DEVICE_STATE;
    NTSTATUS status = p->Start(p->Hardware, rings);

    InterlockedExchange(&p->State, Se2Started);
    return status;
}

static NTSTATUS Finish(JFP_SE2_PROVIDER *p, BOOLEAN mustStop) {
    if (mustStop) {
        NTSTATUS status = p->Stop(p->Hardware);
        if (!NT_SUCCESS(status)) {

            InterlockedExchange(&p->State, Se2Quarantined);
            return status;
        }
    }
    PVOID memory = WdfCommonBufferGetAlignedVirtualAddress(p->Buffer);
    if (memory) RtlSecureZeroMemory(memory, JFP_SE2_ARENA_SIZE);
    WdfObjectDelete(p->Buffer);
    p->Buffer = NULL;
    if (!p->QueuePowered) WdfDeviceResumeIdle(p->Device);
    InterlockedExchange(&p->State, Se2Idle);
    return STATUS_SUCCESS;
}

static NTSTATUS Release(PVOID lease) {
    JFP_SE2_PROVIDER *p = lease;
    if (!p) return STATUS_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&p->State, Se2Stopping, Se2Started) == Se2Started)
        return Finish(p, TRUE);
    if (InterlockedCompareExchange(&p->State, Se2Stopping, Se2Reserved) == Se2Reserved)
        return Finish(p, FALSE);
    return STATUS_INVALID_DEVICE_STATE;
}

NTSTATUS JfpSe2Recover(JFP_SE2_PROVIDER *p) {
    LONG old = InterlockedCompareExchange(&p->State, Se2Stopping, Se2Quarantined);
    if (old == Se2Idle) return STATUS_SUCCESS;
    if (old != Se2Quarantined) return STATUS_DEVICE_BUSY;
    return Finish(p, TRUE);
}

NTSTATUS JfpSe2BindLocal(JFP_SE2_PROVIDER *p) {
    if (!p || !p->Device || !p->Dma || !p->Start || !p->Stop ||
        !p->Window.Base || p->Window.Size < GPI_SPI_ERROR + sizeof(ULONG) ||
        p->State != Se2Idle || p->Buffer) return STATUS_INVALID_PARAMETER;
    p->Api.Header.Size = sizeof(p->Api);
    p->Api.Header.Version = JFP_SE2_VERSION;
    p->Api.Header.Context = p;
    p->Api.Header.InterfaceReference = Reference;
    p->Api.Header.InterfaceDereference = Dereference;
    p->Api.Acquire = Acquire;
    p->Api.Start = Start;
    p->Api.Release = Release;
    return STATUS_SUCCESS;
}
