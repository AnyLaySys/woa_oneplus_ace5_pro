#pragma once

#define HSP_TRE_BYTES   16u
#define HSP_CH_ELEMS    64u
#define HSP_EV_ELEMS    128u

#define HSP_EV_BYTES    (HSP_EV_ELEMS * HSP_TRE_BYTES)
#define HSP_TX_BYTES    (HSP_CH_ELEMS * HSP_TRE_BYTES)
#define HSP_RX_BYTES    (HSP_CH_ELEMS * HSP_TRE_BYTES)
#ifdef JFP_SE2_FRAME_DMA
#define HSP_DATA_BYTES 45056u
#else
#define HSP_DATA_BYTES  256u
#endif

#define HSP_TRE_TYPE_DMA        0x10u
#define HSP_TRE_TYPE_GO         0x20u
#define HSP_TRE_TYPE_CONFIG0    0x22u
#define HSP_TRE_CHAIN           0x1u
#define HSP_TRE_IEOT            (1u << 9)
#define HSP_TRE_LINK            (1u << 11)
#define HSP_TRE_TYPE_SHIFT      16u

#define HSP_SPI_CMD_DUPLEX      3u

#define HSP_EV_XFER_COMPLETE    0x22u
#define HSP_TCE_SUCCESS         1u
#define HSP_TCE_EOT             2u
#define HSP_TCE_EOB             4u

typedef struct {
    ULONG  TxWp;
    ULONG  RxWp;
    ULONG  EvRp;
    ULONG  EvWp;

    PHYSICAL_ADDRESS EvPhys;
    PVOID  EvVirt;
    PHYSICAL_ADDRESS TxPhys;
    PVOID  TxVirt;
    PHYSICAL_ADDRESS RxPhys;
    PVOID  RxVirt;
    PVOID TxData;
    PVOID RxData;
    PHYSICAL_ADDRESS TxDataAddress;
    PHYSICAL_ADDRESS RxDataAddress;
} GPI_SPI_RINGS;

typedef struct {
    ULONG Word0, Word1, Word2, Go;
} GPI_SPI_CONFIG;

typedef struct {
    ULONG TxLength, RxLength;
    BOOLEAN TxDone, RxDone;
} GPI_SPI_COMPLETION;

static inline VOID
GpiSpiWriteTre (
    _In_ PUCHAR Tre,
    _In_ ULONG  Type,
    _In_ ULONG  Flags,
    _In_ ULONG  Length,
    _In_ ULONG  Address,
    _In_ ULONG  Aux
    )
{
    PULONG Words = (PULONG)Tre;

    Words[0] = Address;
    Words[1] = Aux;
    Words[2] = Length;
    Words[3] = (Type << HSP_TRE_TYPE_SHIFT) | Flags;
}

static inline NTSTATUS
GpiSpiPrepare(GPI_SPI_RINGS *Ctx, const GPI_SPI_CONFIG *Config,
              const VOID *Tx, ULONG Len, ULONG *TxSlot, ULONG *RxSlot)
{
    ULONG Tx0, Tx1, Tx2, Rx0;
    if (!Len || Len > HSP_DATA_BYTES || Ctx->TxWp >= HSP_CH_ELEMS ||
        Ctx->RxWp >= HSP_CH_ELEMS) return STATUS_INVALID_PARAMETER;
    if (Tx) RtlCopyMemory(Ctx->TxData, Tx, Len);
    else RtlFillMemory(Ctx->TxData, Len, 0xff);
    RtlZeroMemory(Ctx->RxData, Len);
    Tx0 = Ctx->TxWp; Tx1 = (Tx0 + 1) % HSP_CH_ELEMS; Tx2 = (Tx0 + 2) % HSP_CH_ELEMS;
    Rx0 = Ctx->RxWp;
    GpiSpiWriteTre((PUCHAR)Ctx->TxVirt + Tx0 * HSP_TRE_BYTES, HSP_TRE_TYPE_CONFIG0, HSP_TRE_CHAIN,
        Config->Word2, Config->Word0, Config->Word1);
    GpiSpiWriteTre((PUCHAR)Ctx->TxVirt + Tx1 * HSP_TRE_BYTES, HSP_TRE_TYPE_GO, HSP_TRE_CHAIN | HSP_TRE_LINK,
        0, Config->Go, 0);
    GpiSpiWriteTre((PUCHAR)Ctx->TxVirt + Tx2 * HSP_TRE_BYTES, HSP_TRE_TYPE_DMA, HSP_TRE_IEOT,
        Len, (ULONG)Ctx->TxDataAddress.QuadPart, (ULONG)((ULONGLONG)Ctx->TxDataAddress.QuadPart >> 32));
    GpiSpiWriteTre((PUCHAR)Ctx->RxVirt + Rx0 * HSP_TRE_BYTES, HSP_TRE_TYPE_DMA, 0,
        Len, (ULONG)Ctx->RxDataAddress.QuadPart, (ULONG)((ULONGLONG)Ctx->RxDataAddress.QuadPart >> 32));
    Ctx->TxWp = (Tx0 + 3) % HSP_CH_ELEMS;
    Ctx->RxWp = (Rx0 + 1) % HSP_CH_ELEMS;
    *TxSlot = Tx2;
    *RxSlot = Rx0;
    return STATUS_SUCCESS;
}

static inline NTSTATUS
GpiSpiConsumeEvent(GPI_SPI_RINGS *Ctx, GPI_SPI_COMPLETION *Done,
                   ULONG ExpectedTx, ULONG ExpectedRx)
{
    if (Ctx->EvRp >= HSP_EV_ELEMS || Ctx->EvWp >= HSP_EV_ELEMS)
        return STATUS_DEVICE_DATA_ERROR;
    const volatile ULONG *tre = (PULONG)((PUCHAR)Ctx->EvVirt + Ctx->EvRp * HSP_TRE_BYTES);
    ULONGLONG pointer = ((ULONGLONG)tre[1] << 32) | tre[0];
    ULONG result = tre[2], info = tre[3];
    ULONG type = (info >> 16) & 0xffu, channel = info >> 24, code = result >> 24;
    Ctx->EvRp = (Ctx->EvRp + 1) % HSP_EV_ELEMS;
    Ctx->EvWp = (Ctx->EvWp + 1) % HSP_EV_ELEMS;
    if (type != HSP_EV_XFER_COMPLETE || channel > 1) return STATUS_DEVICE_PROTOCOL_ERROR;
    if (code != HSP_TCE_SUCCESS && code != HSP_TCE_EOT && code != HSP_TCE_EOB)
        return STATUS_IO_DEVICE_ERROR;
    if (channel == 0 && pointer == (ULONGLONG)Ctx->TxPhys.QuadPart + ExpectedTx * HSP_TRE_BYTES) {
        Done->TxLength = result & 0xffffffu;
        Done->TxDone = TRUE;
    } else if (channel == 1 && pointer == (ULONGLONG)Ctx->RxPhys.QuadPart + ExpectedRx * HSP_TRE_BYTES) {
        Done->RxLength = result & 0xffffffu;
        Done->RxDone = TRUE;
    } else return STATUS_DEVICE_PROTOCOL_ERROR;
    return STATUS_SUCCESS;
}
