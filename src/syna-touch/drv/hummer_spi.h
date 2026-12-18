#ifndef HUMMER_SPI_H
#define HUMMER_SPI_H

#include <ntddk.h>
#include <wdf.h>

#include "../../platform/gpi_channel.h"

typedef struct _HSP_CTX
{
    WDFDEVICE Device;
    PUCHAR Se;
    GPI_CHANNEL Channel;
    PUCHAR Gcc;


    WDFDMAENABLER DmaEnabler;
    WDFCOMMONBUFFER Buffers[5];
    BOOLEAN SmmuReady;
} HSP_CTX, *PHSP_CTX;

NTSTATUS
HspInit (
    _Out_ PHSP_CTX Ctx,
    _In_  WDFDEVICE Device,
    _In_  PUCHAR   Se,
    _In_  PUCHAR   Gpi,
    _In_  PUCHAR   Gcc
    );

NTSTATUS
HspDeinit (
    _In_ PHSP_CTX Ctx
    );

NTSTATUS
HspStartDma (
    _Inout_ PHSP_CTX Ctx
    );

NTSTATUS
HspResetAndConfigurePins (_In_ PUCHAR Pins,_In_ PUCHAR Reset);

NTSTATUS
HspConfigureSmmu (_Inout_ PHSP_CTX Ctx);

NTSTATUS
HspXfer (
    _In_  PHSP_CTX   Ctx,
    _In_  const VOID *Tx,
    _Out_ VOID       *Rx,
    _In_  ULONG      Len
    );

NTSTATUS
HspClocksOn (
    _In_ PHSP_CTX Ctx
    );

#endif
