#pragma once
#include "se2_interface.h"

typedef struct {
    WDFDEVICE Device;
    BOOLEAN QueuePowered;
    WDFDMAENABLER Dma;
    LARGE_INTEGER Connection;
    GPI_SPI_WINDOW Window;
    GPI_SPI_CONFIG Config;
    PVOID Hardware;
    NTSTATUS (*Start)(PVOID hardware, const GPI_SPI_RINGS *rings);
    NTSTATUS (*Stop)(PVOID hardware);
    volatile LONG State;
    WDFCOMMONBUFFER Buffer;
    JFP_SE2_INTERFACE Api;
} JFP_SE2_PROVIDER;

NTSTATUS JfpSe2Recover(JFP_SE2_PROVIDER *provider);
NTSTATUS JfpSe2BindLocal(JFP_SE2_PROVIDER *provider);
