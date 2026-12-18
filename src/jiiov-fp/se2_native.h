#pragma once
#include "se2_provider.h"
#include "../platform/gpi_channel.h"
#include "l14b.h"
#include "gpi_cycle.h"

typedef struct {
    JFP_SE2_PROVIDER Provider;
    GPI_CHANNEL Channel;
    PUCHAR Engine;
    ULONG WindowBase;
    BOOLEAN Prepared;
    BOOLEAN PulseAttempted;
    BOOLEAN ClockPending;
    JFP_CYCLE Cycle;
} JFP_NATIVE;

NTSTATUS JfpNativePrepare(JFP_NATIVE *n, WDFDEVICE device, WDFCMRESLIST resources);
NTSTATUS JfpNativeRelease(JFP_NATIVE *n);
NTSTATUS JfpCheckQupRoute(void);
NTSTATUS ReadBoardSettings(WDFDEVICE device, const char *method, ULONG *settings);
