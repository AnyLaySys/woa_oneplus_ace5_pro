#pragma once
#include <ntifs.h>
NTSTATUS QcomGpuScanoutStart(PVOID adapter);
NTSTATUS QcomGpuScanoutRetire(PVOID adapter);
NTSTATUS QcomGpuScanoutStop(PVOID adapter);
NTSTATUS QcomGpuScanoutRemap(PVOID adapter);
/* Only after a full GPU reset has stopped all old-generation DMA. */
NTSTATUS QcomGpuScanoutAfterReset(PVOID adapter);
BOOLEAN QcomGpuScanoutEnabled(PVOID adapter);
NTSTATUS QcomGpuScanoutQueue(PVOID adapter,PVOID allocation,ULONGLONG offset,ULONG pitch,ULONGLONG address,ULONGLONG presentId);
NTSTATUS QcomGpuScanoutQueueBlank(PVOID adapter,ULONGLONG presentId);
/* Pump runs only in the scheduler worker; TRUE holds the display barrier. */
BOOLEAN QcomGpuScanoutPump(PVOID adapter);
ULONGLONG QcomGpuScanoutDeadline(PVOID adapter);

BOOLEAN QcomGpuScanoutStagingReady(PVOID adapter);
BOOLEAN QcomGpuScanoutBusy(PVOID adapter);
NTSTATUS QcomGpuScanoutReserveStaging(PVOID adapter);
