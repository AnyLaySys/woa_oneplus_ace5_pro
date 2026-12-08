#pragma once
#include <ntifs.h>

NTSTATUS A830DpuInitialize(PVOID adapter);
BOOLEAN A830DpuCanRefresh(PVOID adapter);
NTSTATUS A830DpuSetRefresh(PVOID adapter,ULONG hz);
NTSTATUS A830DpuStop(PVOID adapter);
VOID A830DpuRestoreRegisters(PVOID adapter);
BOOLEAN A830DpuEnabled(PVOID adapter);
BOOLEAN A830DpuReferences(PVOID adapter,ULONGLONG physical);
NTSTATUS A830DpuQueue(PVOID adapter,ULONGLONG physical,ULONG pitch,ULONGLONG wddmAddress,ULONG format,BOOLEAN hdr,ULONGLONG presentId);
VOID A830DpuEnableVsync(PVOID adapter,BOOLEAN enabled);
VOID A830DpuWork(A830_ADAPTER *adapter);
