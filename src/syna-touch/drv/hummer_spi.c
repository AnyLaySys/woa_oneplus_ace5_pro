#include "hummer_spi.h"
#include "../../platform/gpi_transfer.h"
#include "../../platform/acpi.h"
#include "../../qcom-smmu/client.h"

#define HSP_SE_M_IRQ_EN         0x614u
#define HSP_SE_M_IRQ_CLEAR      0x618u
#define HSP_SE_S_IRQ_CLEAR      0x648u
#define HSP_SE_FORCE_DEFAULT    0x020u
#define HSP_SE_OUTPUT_CTRL      0x024u
#define HSP_SE_CGC_CTRL         0x028u
#define HSP_SE_M_CFG_0644       0x644u
#define HSP_SE_WRAP_0E30        0xE30u
#define HSP_SE_DMA_TX_IRQ_CLR   0xC44u
#define HSP_SE_DMA_RX_IRQ_CLR   0xD44u
#define HSP_SE_GENI_DMA_MODE_EN 0x258u
#define HSP_SE_GSI_EVENT_EN     0xE18u
#define HSP_SE_IRQ_EN           0xE1Cu
#define HSP_SE_M_CMD_DONE       (1u << 0)
#define HSP_SE_M_TX_FIFO_WM     (1u << 30)
#define HSP_SE_M_RX_FIFO_WM     (1u << 26)
#define HSP_SE_M_RX_FIFO_LAST   (1u << 27)

#define HSP_XFER_TIMEOUT_MS          150u

#define HSP_TLMM_STRIDE         0x1000u
#define HSP_OE_BIT              9u
#define HSP_GCC_GPLL0_ENABLE    0x52020u
#define HSP_VOTE_CORE_2X        (1u << 18)
#define HSP_VOTE_CORE           (1u << 19)
#define HSP_VOTE_M_AHB          (1u << 20)
#define HSP_VOTE_S_AHB          (1u << 21)
#define HSP_VOTE_S4             (1u << 26)
#define HSP_VOTE_ALL            (HSP_VOTE_CORE_2X | HSP_VOTE_CORE | HSP_VOTE_M_AHB | HSP_VOTE_S_AHB | HSP_VOTE_S4)

#define HSP_HALT_CORE_2X        0x2315Cu
#define HSP_HALT_S4             0x183CCu
#define HSP_CBCR_CLK_OFF        (1u << 31)

static __declspec(noinline) ULONG HspRd(PUCHAR base,ULONG offset) {
    return READ_REGISTER_ULONG((PULONG)(base+offset));
}
static __declspec(noinline) VOID HspWr(PUCHAR base,ULONG offset,ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(base+offset),value);
    KeMemoryBarrier();
}
static VOID HspSeGpiMode(PUCHAR se) {
    static const ULONG clear[]={HSP_SE_M_IRQ_CLEAR,HSP_SE_S_IRQ_CLEAR,HSP_SE_DMA_TX_IRQ_CLR,HSP_SE_DMA_RX_IRQ_CLR};
    HspWr(se,HSP_SE_GSI_EVENT_EN,0);
    for(ULONG i=0;i<RTL_NUMBER_OF(clear);i++)HspWr(se,clear[i],MAXULONG);
    HspWr(se,HSP_SE_CGC_CTRL,HspRd(se,HSP_SE_CGC_CTRL)|0x7Fu);
    HspWr(se,HSP_SE_WRAP_0E30,HspRd(se,HSP_SE_WRAP_0E30)|0xFu);
    HspWr(se,HSP_SE_OUTPUT_CTRL,0x7Fu);
    HspWr(se,HSP_SE_FORCE_DEFAULT,1);
    HspWr(se,HSP_SE_IRQ_EN,0);
    ULONG mask=HSP_SE_M_CMD_DONE|HSP_SE_M_TX_FIFO_WM|HSP_SE_M_RX_FIFO_WM|HSP_SE_M_RX_FIFO_LAST;
    HspWr(se,HSP_SE_M_IRQ_EN,HspRd(se,HSP_SE_M_IRQ_EN)&~mask);
    HspWr(se,HSP_SE_M_CFG_0644,HspRd(se,HSP_SE_M_CFG_0644)&~1u);
    HspWr(se,HSP_SE_GENI_DMA_MODE_EN,HspRd(se,HSP_SE_GENI_DMA_MODE_EN)|1u);
    HspWr(se,HSP_SE_GSI_EVENT_EN,HspRd(se,HSP_SE_GSI_EVENT_EN)|0xFu);
}

NTSTATUS HspClocksOn(_In_ PHSP_CTX Ctx) {
    static const ULONG branches[]={HSP_HALT_CORE_2X,HSP_HALT_S4};
    PUCHAR gcc=Ctx->Gcc;
    if(!gcc)return STATUS_INVALID_PARAMETER;
    HspWr(gcc,HSP_GCC_GPLL0_ENABLE,HspRd(gcc,HSP_GCC_GPLL0_ENABLE)|1u);
    NTSTATUS status=PlatformVote(WdfDeviceWdmGetPhysicalDevice(Ctx->Device),HSP_VOTE_ALL);
    if(!NT_SUCCESS(status))return status;
    for(ULONG i=0;i<RTL_NUMBER_OF(branches);i++){
        ULONG tries=200;
        while(HspRd(gcc,branches[i])&HSP_CBCR_CLK_OFF){
            KeStallExecutionProcessor(100);
            if(!--tries)return STATUS_IO_TIMEOUT;
        }
    }
    return STATUS_SUCCESS;
}

NTSTATUS
HspResetAndConfigurePins (_In_ PUCHAR Pins,_In_ PUCHAR Reset)
{
    ULONG Pin;
    ULONG Config;
    ULONG ResetLow;
    ULONG ResetHigh;
    LARGE_INTEGER Delay;

    if (Pins == NULL || Reset == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    for (Pin = 0; Pin < 4; Pin++) {
        HspWr(Pins, Pin * HSP_TLMM_STRIDE, 0x84u);
        Config = HspRd(Pins, Pin * HSP_TLMM_STRIDE);
        if ((Config & 0x3FFu) != 0x84u) {
            return STATUS_IO_DEVICE_ERROR;
        }
    }
    HspWr(Reset, HSP_TLMM_STRIDE, 0);
    HspWr(Reset, 4, 2);
    HspWr(Reset, 0, 1u << HSP_OE_BIT);
    Config = HspRd(Reset, 0);
    if ((Config & 0x3FFu) != 0x200u || (HspRd(Reset, HSP_TLMM_STRIDE) & 0x3FFu) != 0) {
        return STATUS_IO_DEVICE_ERROR;
    }
    HspWr(Reset, 4, 0);
    Delay.QuadPart = -100000;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    ResetLow = HspRd(Reset, 4);
    HspWr(Reset, 4, 2);
    ResetHigh = HspRd(Reset, 4);
    Delay.QuadPart = -2000000;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    return (ResetLow & 2u) == 0 && (ResetHigh & 2u) != 0 ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

NTSTATUS HspConfigureSmmu(PHSP_CTX Ctx) {
    if(!Ctx||Ctx->SmmuReady)return STATUS_INVALID_DEVICE_STATE;
    const QCOM_SMMU_STREAM streams[]={{0xb6,0},{0xa3,0}};
    QCOM_SMMU_REPLY reply;NTSTATUS status=QcomSmmuRoute('HCTT',2,streams,&reply);
    if(NT_SUCCESS(status))Ctx->SmmuReady=TRUE;
    return status;
}

NTSTATUS
HspInit (
    _Out_ PHSP_CTX Ctx,
    _In_ WDFDEVICE Device,
    _In_ PUCHAR Se,
    _In_ PUCHAR Gpi,
    _In_ PUCHAR Gcc
    )
{
    WDF_DMA_ENABLER_CONFIG DmaConfig;
    WDF_COMMON_BUFFER_CONFIG BufferConfig;
    NTSTATUS Status;
    ULONG Index;
    static const ULONG Sizes[5] = { HSP_EV_BYTES, HSP_TX_BYTES, HSP_RX_BYTES, HSP_DATA_BYTES, HSP_DATA_BYTES };
    if (Ctx == NULL || Device == NULL || Se == NULL || Gpi == NULL || Gcc == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(Ctx, sizeof(*Ctx));
    GPI_SPI_RINGS *r=&Ctx->Channel.Rings;
    C_ASSERT(RTL_NUMBER_OF(Ctx->Buffers)==RTL_NUMBER_OF(Sizes));
    Ctx->Se = Se; Ctx->Channel.Window.Base = Gpi; Ctx->Channel.Window.Size = 0x4000u; Ctx->Device = Device; Ctx->Gcc = Gcc;
    WDF_DMA_ENABLER_CONFIG_INIT(&DmaConfig, WdfDmaProfileScatterGather64Duplex, HSP_DATA_BYTES);
    DmaConfig.AddressWidthOverride = 32;
    Status = WdfDmaEnablerCreate(Device, &DmaConfig, WDF_NO_OBJECT_ATTRIBUTES, &Ctx->DmaEnabler);
    if (!NT_SUCCESS(Status)) return Status;
    for (Index = 0; Index < RTL_NUMBER_OF(Ctx->Buffers); Index++) {
        WDF_COMMON_BUFFER_CONFIG_INIT(&BufferConfig, Sizes[Index] - 1);
        Status = WdfCommonBufferCreateWithConfig(Ctx->DmaEnabler, Sizes[Index], &BufferConfig,
            WDF_NO_OBJECT_ATTRIBUTES, &Ctx->Buffers[Index]);
        if (!NT_SUCCESS(Status)) goto fail;
        PVOID memory=WdfCommonBufferGetAlignedVirtualAddress(Ctx->Buffers[Index]);
        PHYSICAL_ADDRESS address=WdfCommonBufferGetAlignedLogicalAddress(Ctx->Buffers[Index]);
        if(!memory || !address.QuadPart || address.HighPart || (address.LowPart & (Sizes[Index]-1))){
            Status=STATUS_DEVICE_CONFIGURATION_ERROR;
            goto fail;
        }
        RtlZeroMemory(memory,Sizes[Index]);
        switch(Index){
        case 0:r->EvVirt=memory;r->EvPhys=address;break;
        case 1:r->TxVirt=memory;r->TxPhys=address;break;
        case 2:r->RxVirt=memory;r->RxPhys=address;break;
        case 3:r->TxData=memory;r->TxDataAddress=address;break;
        case 4:r->RxData=memory;r->RxDataAddress=address;break;
        }
    }
    KeMemoryBarrier();
    return STATUS_SUCCESS;
fail:
    (VOID)HspDeinit(Ctx);
    return Status;
}

NTSTATUS
HspStartDma (_Inout_ PHSP_CTX Ctx)
{

    if (Ctx == NULL || Ctx->DmaEnabler == NULL || !Ctx->SmmuReady || Ctx->Channel.Ready || Ctx->Channel.MasksSaved) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    HspSeGpiMode(Ctx->Se);
    if (HspRd(Ctx->Se, HSP_SE_OUTPUT_CTRL) != 0x7Fu ||
        (HspRd(Ctx->Se, HSP_SE_CGC_CTRL) & 0x7Fu) != 0x7Fu ||
        (HspRd(Ctx->Se, HSP_SE_GENI_DMA_MODE_EN) & 1u) == 0 ||
        (HspRd(Ctx->Se, HSP_SE_GSI_EVENT_EN) & 0xFu) != 0xFu) return STATUS_IO_DEVICE_ERROR;
    NTSTATUS status = GpiChannelStart(&Ctx->Channel, 4, &Ctx->Channel.Rings);
    if (!NT_SUCCESS(status)) (VOID)GpiChannelStop(&Ctx->Channel);
    return status;
}

NTSTATUS
HspDeinit (_In_ PHSP_CTX Ctx)
{
    ULONG Index;
    NTSTATUS Status;

    if (Ctx == NULL) return STATUS_INVALID_PARAMETER;
    if (Ctx->Channel.MasksSaved || Ctx->Channel.EventOwned || Ctx->Channel.ChannelOwned[0] || Ctx->Channel.ChannelOwned[1]) {
        Status = GpiChannelStop(&Ctx->Channel);
        if (!NT_SUCCESS(Status)) return Status;
    }
    for (Index = 0; Index < RTL_NUMBER_OF(Ctx->Buffers); Index++) {
        if (Ctx->Buffers[Index] != NULL) {
            WdfObjectDelete(Ctx->Buffers[Index]);
            Ctx->Buffers[Index] = NULL;
        }
    }
    if (Ctx->DmaEnabler != NULL) {
        WdfObjectDelete(Ctx->DmaEnabler);
        Ctx->DmaEnabler = NULL;
    }
    Ctx->Channel.Ready = FALSE;
    return STATUS_SUCCESS;
}

NTSTATUS
HspXfer (
    _In_ PHSP_CTX Ctx,
    _In_ const VOID *Tx,
    _Out_ VOID *Rx,
    _In_ ULONG Len
    )
{

    static const GPI_SPI_CONFIG config = { 4u | (3u << 24), 0, 2, HSP_SPI_CMD_DUPLEX };
    if (!Ctx || !Len || Len > HSP_DATA_BYTES) return STATUS_INVALID_PARAMETER;
    if (!Ctx->Channel.Ready || Ctx->Channel.Faulted) return STATUS_INVALID_DEVICE_STATE;
    NTSTATUS status = GpiSpiTransfer(&Ctx->Channel.Window, &Ctx->Channel.Rings, &config, Tx, Rx, Len, HSP_XFER_TIMEOUT_MS);
    if (!NT_SUCCESS(status)) (VOID)GpiChannelStop(&Ctx->Channel);
    return status;
}
