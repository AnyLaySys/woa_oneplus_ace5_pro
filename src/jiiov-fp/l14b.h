#pragma once
typedef struct {
    ULONG Address;
    ULONG Saved[3];
    BOOLEAN Owned;
    BOOLEAN Faulted;
} JFP_L14B;

#ifdef JFP_RAIL_IMPLEMENTATION

static NTSTATUS RailReadWrite(PVOID ctx, ULONG address, BOOLEAN write, ULONG *v) {
    NTSTATUS status = HrTransferLocked(ctx,address,write,v);
    if (!write && status==STATUS_SUCCESS && address==0x41800 &&
        v[0]==0x80000c80u && v[1]==0x80000007u && (v[2]&~1u)==0x80000000u) {
        v[0]=3200;
        v[1]=7;
        v[2]&=1u;
    }
    return status;
}

static NTSTATUS JfpRailLocked(JFP_L14B *rail, PVOID transport, ULONG address, BOOLEAN on)
{
    ULONG current[3] = {0};
    ULONG active[3] = {3200, 7, 1};
    if (rail->Faulted) return STATUS_INVALID_DEVICE_STATE;
    if (!on && !rail->Owned) return STATUS_SUCCESS;
    if ((address & 15u) || address < 0x40000 || address >= 0x50000 ||
        (rail->Owned && address != rail->Address)) return STATUS_DEVICE_CONFIGURATION_ERROR;
    NTSTATUS status = RailReadWrite(transport, address, FALSE, current);
    if (!NT_SUCCESS(status)) return status;
    if (on) {
        if (rail->Owned || current[2] || current[0] > 3200 || current[1] > 7)
            return STATUS_DEVICE_BUSY;
        for (ULONG i=0; i<3; ++i) rail->Saved[i] = current[i];
        rail->Address = address;
    } else {
        for (ULONG i=0; i<3; ++i)
            if (current[i] != active[i]) return STATUS_DEVICE_BUSY;
    }
    ULONG *desired = on ? active : rail->Saved;
    status = RailReadWrite(transport, address, TRUE, desired);
    if (!NT_SUCCESS(status)) return status;

    rail->Owned = TRUE;
    status = RailReadWrite(transport, address, FALSE, current);
    if (!NT_SUCCESS(status)) {
        if (!on) rail->Faulted = TRUE;
        return status;
    }
    for (ULONG i=0; i<3; ++i) {
        if (current[i] != desired[i]) {
            rail->Faulted = TRUE;
            return STATUS_IO_DEVICE_ERROR;
        }
    }
    rail->Owned = on;
    return STATUS_SUCCESS;
}
#endif
typedef NTSTATUS (*JFP_PAD_TRANSFER)(PVOID, PULONG);
#include "power_pulse.h"
NTSTATUS JfpPowerPulse(JFP_PULSE *result, JFP_PAD_TRANSFER transfer, PVOID arg);
