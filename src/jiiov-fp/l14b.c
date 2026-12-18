#define JFP_RAIL_IMPLEMENTATION
#include "../platform/rpmh_ldo.inc"
static void PulseDelay(ULONG ms) {
    LARGE_INTEGER t;
    t.QuadPart = -10000LL * ms;
    KeDelayExecutionThread(KernelMode,FALSE,&t);
}
#define JFP_PULSE_IMPLEMENTATION
#include "l14b.h"

static NTSTATUS RailTransaction(JFP_PULSE *pulse, PULONG gpio, JFP_PAD_TRANSFER transfer, PVOID arg)
{
    JFP_L14B rail={0};
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = 0x16520000;
    PUCHAR rsc = MmMapIoSpaceEx(pa, 0x10000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!rsc) return STATUS_INSUFFICIENT_RESOURCES;
    pa.QuadPart = 0x81c60000;
    PUCHAR db = MmMapIoSpaceEx(pa, HR_DB_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
    if (db) {
        PLATFORM_LOCK_GUARD guard = {0};
        status = PlatformLockAcquire(&guard, FALSE);
        if (status == STATUS_SUCCESS) {
            HRPMH ctx = {0};
            __try {
                status = HrpmhInit(&ctx, rsc, db);
                ULONG address = 0;
                if (NT_SUCCESS(status)) status = HrFind(&ctx, "ldob14", &address);
                if (NT_SUCCESS(status) && (address != 0x41800 || ctx.SBase != 8 || ctx.HBase != 144))
                    status = STATUS_DEVICE_CONFIGURATION_ERROR;
                if (NT_SUCCESS(status)) status=PulseLocked(&rail,&ctx,address,gpio,pulse,transfer,arg);
            } __finally {
                NTSTATUS released = PlatformLockRelease(&guard);
                if (NT_SUCCESS(status)) status = released;
            }
        }
        MmUnmapIoSpace(db, HR_DB_SIZE);
    }
    MmUnmapIoSpace(rsc, 0x10000);
    return status;
}

NTSTATUS JfpPowerPulse(JFP_PULSE *result, JFP_PAD_TRANSFER transfer, PVOID arg)
{
    if(!result || !transfer)return STATUS_INVALID_PARAMETER;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = 0xf14e000;
    PULONG gpio = MmMapIoSpaceEx(pa,8,PAGE_READWRITE|PAGE_NOCACHE);
    if (!gpio) return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = RailTransaction(result,gpio,transfer,arg);
    MmUnmapIoSpace(gpio,8);
    return status;
}
