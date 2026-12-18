#pragma once
#include "gpi_spi.h"

typedef struct {
    PUCHAR Base;
    ULONG Size;
} GPI_SPI_WINDOW;

#define GPI_SPI_RX_RP  0x0090u
#define GPI_SPI_EV_RP  0x1010u
#define GPI_SPI_TX_DB  0x2000u
#define GPI_SPI_RX_DB  0x2008u
#define GPI_SPI_EV_DB  0x2100u
#define GPI_SPI_ERROR  0x3200u

static inline ULONG GpiSpiRead(const GPI_SPI_WINDOW *window, ULONG reg) {
    return READ_REGISTER_ULONG((PULONG)(window->Base + reg));
}

static inline void GpiSpiNotify(const GPI_SPI_WINDOW *window, ULONG reg, ULONG pointer) {
    WRITE_REGISTER_ULONG((PULONG)(window->Base + reg), pointer);
    KeMemoryBarrier();
}

static inline NTSTATUS GpiSpiTransfer(const GPI_SPI_WINDOW *window, GPI_SPI_RINGS *rings,
                                      const GPI_SPI_CONFIG *config, const VOID *tx, VOID *rx,
                                      ULONG length, ULONG timeoutMs) {
    if (!window || !window->Base || window->Size < GPI_SPI_ERROR + sizeof(ULONG) ||
        !rings || !config || !rings->TxData || !rings->RxData || !rings->EvVirt ||
        !rings->TxVirt || !rings->RxVirt || !timeoutMs || timeoutMs > 1000 ||
        !length || length > HSP_DATA_BYTES || rings->EvRp >= HSP_EV_ELEMS ||
        rings->EvWp >= HSP_EV_ELEMS) return STATUS_INVALID_PARAMETER;

    ULONG error = GpiSpiRead(window, GPI_SPI_ERROR);
    if (error == MAXULONG) return STATUS_IO_DEVICE_ERROR;
    ULONG txSlot, rxSlot;
    NTSTATUS status = GpiSpiPrepare(rings, config, tx, length, &txSlot, &rxSlot);
    if (!NT_SUCCESS(status)) return status;
    ULONG rxEnd = (ULONG)(rings->RxPhys.QuadPart + rings->RxWp * HSP_TRE_BYTES);
    ULONG txEnd = (ULONG)(rings->TxPhys.QuadPart + rings->TxWp * HSP_TRE_BYTES);
    GPI_SPI_COMPLETION done = {0};
    ULONGLONG start = KeQueryInterruptTime();
    KeMemoryBarrier();
    GpiSpiNotify(window, GPI_SPI_RX_DB, rxEnd);
    GpiSpiNotify(window, GPI_SPI_TX_DB, txEnd);
    do {
        ULONG delta = GpiSpiRead(window, GPI_SPI_EV_RP) - (ULONG)rings->EvPhys.QuadPart;
        if (delta >= HSP_EV_BYTES || delta % HSP_TRE_BYTES) return STATUS_DEVICE_DATA_ERROR;
        while (rings->EvRp != delta / HSP_TRE_BYTES) {
            KeMemoryBarrier();
            status = GpiSpiConsumeEvent(rings, &done, txSlot, rxSlot);
            KeMemoryBarrier();
            GpiSpiNotify(window, GPI_SPI_EV_DB,
                         (ULONG)(rings->EvPhys.QuadPart + rings->EvWp * HSP_TRE_BYTES));
            if (!NT_SUCCESS(status)) return status;
        }
        if (GpiSpiRead(window, GPI_SPI_ERROR) != error) return STATUS_IO_DEVICE_ERROR;
        if (done.TxDone && done.RxDone && GpiSpiRead(window, GPI_SPI_RX_RP) == rxEnd) {
            if (done.TxLength != length || done.RxLength != length) return STATUS_DEVICE_DATA_ERROR;
            KeMemoryBarrier();
            if (rx) RtlCopyMemory(rx, rings->RxData, length);
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(50);
    } while (KeQueryInterruptTime() - start < (ULONGLONG)timeoutMs * 10000);
    return STATUS_IO_TIMEOUT;
}
