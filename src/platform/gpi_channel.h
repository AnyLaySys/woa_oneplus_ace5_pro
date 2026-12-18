#pragma once
#include "gpi_transfer.h"

typedef struct {
    GPI_SPI_WINDOW Window;
    GPI_SPI_RINGS Rings;
    ULONG Engine;
    BOOLEAN Ready, EventOwned, ChannelOwned[2];
    BOOLEAN Faulted, CommandUncertain, MasksSaved;
    ULONG SavedMasks[6];
} GPI_CHANNEL;

#define HSP_POLL_TRIES 1000u
#define HSP_C_CONFIG            0x00u
#define HSP_C_R_LENGTH          0x04u
#define HSP_C_RING_BASE_LSB     0x08u
#define HSP_C_RING_BASE_MSB     0x0Cu
#define HSP_C_RING_RP_LSB       0x10u
#define HSP_C_RING_RP_MSB       0x14u
#define HSP_C_RING_INT_MOD      0x20u
#define HSP_C_RING_MSI_LSB      0x28u
#define HSP_C_RING_MSI_MSB      0x2Cu
#define HSP_C_RING_RP_UPD_LSB   0x30u
#define HSP_C_RING_RP_UPD_MSB   0x34u

#define HSP_C0_EL_SIZE(sz)      ((ULONG)(sz) << 24)
#define HSP_C0_CHSTATE(v)       (((v) >> 20) & 0xFu)
#define HSP_C0_CHSTATE_MASK     0x00F00000u
#define HSP_C0_DIR_OUT          0x8u
#define HSP_C0_PROTO_GPI        0x2u
#define HSP_C0_SE_PROTO_SPI     0x1u
#define HSP_EV_C0_INTTYPE_IRQ   (1u << 16)
#define HSP_EV_C0_CHTYPE_GPI_EV 0x2u

#define HSP_ST_ERROR            0xFu

#define HSP_CH_ALLOCATE         0u
#define HSP_CH_START            1u
#define HSP_CH_STOP             2u
#define HSP_CH_RESET            9u
#define HSP_CH_DE_ALLOC         10u
#define HSP_EV_CHID             2u

#define HSP_CH_CNTXT(k)      (0x0000u + 0x80u * (k))
#define HSP_CH_QOS(k)        (0x005Cu + 0x80u * (k))
#define HSP_CH_SCRATCH(k)    (0x0060u + 0x80u * (k))
#define HSP_CH_DB(k)         (0x2000u + 0x8u * (k))
#define HSP_CH_CMD           (0x3008u)
#define HSP_EE_STATUS        (0x3000u)
#define HSP_EV_CNTXT         (0x1000u)
#define HSP_EV_DB            (0x2100u)
#define HSP_EV_CMD           (0x3010u)
#define HSP_TYPE_IRQ_MSK     (0x3088u)
#define HSP_SRC_CH_IRQ       (0x3090u)
#define HSP_SRC_EV_CH_IRQ    (0x3094u)
#define HSP_SRC_CH_IRQ_CLR   (0x30A0u)
#define HSP_SRC_EV_CH_IRQ_CLR (0x30A4u)
#define HSP_GLOB_IRQ_EN      (0x3108u)
#define HSP_GPII_IRQ_EN      (0x3120u)
#define HSP_ERRL             (0x3200u)
#define HSP_SRC_CH_IRQ_MSK   (0x3098u)
#define HSP_SRC_EV_IRQ_MSK   (0x309Cu)
#define HSP_SRC_IEOB_MSK     (0x30B8u)

static inline VOID HspProgramRing(GPI_CHANNEL *ctx,ULONG channel) {
    BOOLEAN event=channel==HSP_EV_CHID;
    GPI_SPI_WINDOW *w=&ctx->Window;
    GPI_SPI_RINGS *rings=&ctx->Rings;
    ULONG base=event?HSP_EV_CNTXT:HSP_CH_CNTXT(channel);
    ULONG db=event?HSP_EV_DB:HSP_CH_DB(channel);
    ULONG bytes=event?HSP_EV_BYTES:channel?HSP_RX_BYTES:HSP_TX_BYTES;
    ULONGLONG address=(ULONGLONG)(event?rings->EvPhys:channel?rings->RxPhys:rings->TxPhys).QuadPart;
    ULONG config=event ? HSP_EV_C0_INTTYPE_IRQ|HSP_EV_C0_CHTYPE_GPI_EV :
        (GpiSpiRead(w,base+HSP_C_CONFIG)&HSP_C0_CHSTATE_MASK)|HSP_C0_PROTO_GPI|(channel?0:HSP_C0_DIR_OUT);
    GpiSpiNotify(w,base+HSP_C_CONFIG,config|HSP_C0_EL_SIZE(HSP_TRE_BYTES));
    GpiSpiNotify(w,base+HSP_C_R_LENGTH,bytes);
    GpiSpiNotify(w,base+HSP_C_RING_BASE_LSB,(ULONG)address);
    GpiSpiNotify(w,base+HSP_C_RING_BASE_MSB,(ULONG)(address>>32));
    GpiSpiNotify(w,db+(HSP_C_RING_RP_MSB-HSP_C_RING_RP_LSB),(ULONG)(address>>32));
    if(event){
        GpiSpiNotify(w,base+HSP_C_RING_INT_MOD,0);
        GpiSpiNotify(w,base+HSP_C_RING_MSI_LSB,0);
        GpiSpiNotify(w,base+HSP_C_RING_MSI_MSB,0);
        GpiSpiNotify(w,base+HSP_C_RING_RP_UPD_LSB,0);
        GpiSpiNotify(w,base+HSP_C_RING_RP_UPD_MSB,0);
    }else{
        ULONG scratch=HSP_CH_SCRATCH(channel);
        GpiSpiNotify(w,scratch,(channel?0:1u<<16)|(HSP_C0_SE_PROTO_SPI<<4)|ctx->Engine);
        for(ULONG i=4;i<=12;i+=4)GpiSpiNotify(w,scratch+i,0);
        GpiSpiNotify(w,HSP_CH_QOS(channel),1);
    }
}

static inline NTSTATUS HspCommand(GPI_CHANNEL *ctx,ULONG channel,ULONG opcode,ULONG want) {
    BOOLEAN event=channel==HSP_EV_CHID;
    ULONG bit=event?1u:1u<<channel;
    ULONG reg=opcode==HSP_CH_DE_ALLOC ? (event?HSP_SRC_EV_CH_IRQ:HSP_SRC_CH_IRQ) :
        (event?HSP_EV_CNTXT:HSP_CH_CNTXT(channel))+HSP_C_CONFIG;
    GpiSpiNotify(&ctx->Window,event?HSP_SRC_EV_CH_IRQ_CLR:HSP_SRC_CH_IRQ_CLR,bit);
    GpiSpiNotify(&ctx->Window,event?HSP_EV_CMD:HSP_CH_CMD,(opcode<<24)|channel);
    NTSTATUS status=STATUS_IO_TIMEOUT;
    for(ULONG i=0;i<HSP_POLL_TRIES;i++){
        ULONG value=GpiSpiRead(&ctx->Window,reg);
        if(opcode==HSP_CH_DE_ALLOC){
            if(value!=MAXULONG && (value&bit))return STATUS_SUCCESS;
        }else{
            ULONG state=HSP_C0_CHSTATE(value);
            if(value!=MAXULONG && state==want)return STATUS_SUCCESS;
            if(value==MAXULONG || state==HSP_ST_ERROR){status=STATUS_IO_DEVICE_ERROR;break;}
        }
        KeStallExecutionProcessor(100);
    }
    ctx->CommandUncertain=TRUE;
    return status;
}

static inline VOID
HspMasks(GPI_CHANNEL *Ctx, BOOLEAN Restore)
{
    static const ULONG Offsets[6] = { HSP_TYPE_IRQ_MSK, HSP_SRC_CH_IRQ_MSK,
        HSP_SRC_EV_IRQ_MSK, HSP_SRC_IEOB_MSK,
        HSP_GLOB_IRQ_EN, HSP_GPII_IRQ_EN };
    ULONG Index;
    static const ULONG Values[6] = { 0, 3, 1, 1, 0, 0 };

    const ULONG *target=Restore?Ctx->SavedMasks:Values;
    if (!Restore) {
        for (Index = 0; Index < 6; Index++) {
            Ctx->SavedMasks[Index] = GpiSpiRead(&Ctx->Window, Offsets[Index]);
            if (Ctx->SavedMasks[Index] == MAXULONG) {
                Ctx->Faulted = TRUE;
                return;
            }
        }
        Ctx->MasksSaved = TRUE;
    }

    for (Index = 0; Index < 6; Index++) {
        GpiSpiNotify(&Ctx->Window, Offsets[Index], target[Index]);
        if (GpiSpiRead(&Ctx->Window, Offsets[Index]) != target[Index]) {
            Ctx->Faulted = TRUE;
            return;
        }
    }
    if (Restore) Ctx->MasksSaved = FALSE;
}

static inline NTSTATUS
GpiChannelStop(GPI_CHANNEL *Ctx)
{
    Ctx->Ready=FALSE;
    if(Ctx->CommandUncertain)return STATUS_DEVICE_BUSY;
    for(ULONG i=0;i<=HSP_EV_CHID;i++){
        BOOLEAN *owned=i==HSP_EV_CHID?&Ctx->EventOwned:&Ctx->ChannelOwned[i];
        if(!*owned)continue;
        NTSTATUS status;
        if(i!=HSP_EV_CHID){
            ULONG state=HSP_C0_CHSTATE(GpiSpiRead(&Ctx->Window,HSP_CH_CNTXT(i)));
            if(state==2 || state==4){
                status=HspCommand(Ctx,i,HSP_CH_STOP,3);
                if(!NT_SUCCESS(status))return status;
            }
        }
        status=HspCommand(Ctx,i,HSP_CH_RESET,1);
        if(!NT_SUCCESS(status))return status;
        status=HspCommand(Ctx,i,HSP_CH_DE_ALLOC,0);
        if(!NT_SUCCESS(status))return status;
        *owned=FALSE;
    }
    if (Ctx->MasksSaved) {
        GpiSpiNotify(&Ctx->Window, HSP_SRC_CH_IRQ_CLR, 3);
        GpiSpiNotify(&Ctx->Window, HSP_SRC_EV_CH_IRQ_CLR, 1);
        HspMasks(Ctx, TRUE);
    }
    if (Ctx->MasksSaved) return STATUS_IO_DEVICE_ERROR;
    return STATUS_SUCCESS;
}

static inline NTSTATUS GpiChannelStart(GPI_CHANNEL *Ctx, ULONG Engine, const GPI_SPI_RINGS *Rings)
{
    ULONG Channel, Value, ErrorBefore;
    NTSTATUS Status;
    if (!Ctx || !Rings || !Ctx->Window.Base || Ctx->Window.Size < 0x4000 ||
        Ctx->Ready || Ctx->Faulted || Ctx->CommandUncertain || Ctx->MasksSaved ||
        Ctx->EventOwned || Ctx->ChannelOwned[0] || Ctx->ChannelOwned[1] ||
        Engine > 7) return STATUS_INVALID_DEVICE_STATE;
    Ctx->Engine = Engine;
    if (Rings != &Ctx->Rings) Ctx->Rings = *Rings;
    Value = GpiSpiRead(&Ctx->Window, HSP_EE_STATUS);
    if (Value == MAXULONG || (Value & 1) == 0 ||
        HSP_C0_CHSTATE(GpiSpiRead(&Ctx->Window, HSP_CH_CNTXT(0))) != 0 ||
        HSP_C0_CHSTATE(GpiSpiRead(&Ctx->Window, HSP_CH_CNTXT(1))) != 0 ||
        HSP_C0_CHSTATE(GpiSpiRead(&Ctx->Window, HSP_EV_CNTXT)) != 0) return STATUS_DEVICE_BUSY;
    HspMasks(Ctx, FALSE);
    if (Ctx->Faulted || !Ctx->MasksSaved) {
        if (Ctx->MasksSaved) {
            HspMasks(Ctx, TRUE);
        }
        return STATUS_IO_DEVICE_ERROR;
    }
    ErrorBefore = GpiSpiRead(&Ctx->Window, HSP_ERRL);
    Status = HspCommand(Ctx,HSP_EV_CHID,HSP_CH_ALLOCATE,1);
    if (!NT_SUCCESS(Status)) goto fail;
    Ctx->EventOwned = TRUE;
    HspProgramRing(Ctx,HSP_EV_CHID);
    Ctx->Rings.EvRp = 0;
    Ctx->Rings.EvWp = HSP_EV_ELEMS - 1;
    GpiSpiNotify(&Ctx->Window, HSP_EV_DB, (ULONG)(Ctx->Rings.EvPhys.QuadPart + Ctx->Rings.EvWp * HSP_TRE_BYTES));
    for (Channel = 0; Channel < 2; Channel++) {
        Status = HspCommand(Ctx,Channel, HSP_CH_ALLOCATE, 1);
        if (!NT_SUCCESS(Status)) goto fail;
        Ctx->ChannelOwned[Channel] = TRUE;
        HspProgramRing(Ctx,Channel);
    }
    for (Channel = 0; Channel < 2; Channel++) {
        Status = HspCommand(Ctx,Channel, HSP_CH_START, 2);
        if (!NT_SUCCESS(Status)) goto fail;
    }
    Value = GpiSpiRead(&Ctx->Window, HSP_ERRL);
    if (ErrorBefore == MAXULONG || Value != ErrorBefore) {
        Status = STATUS_IO_DEVICE_ERROR;
        goto fail;
    }
    Ctx->Rings.TxWp = 0; Ctx->Rings.RxWp = 0;
    Ctx->Ready = TRUE;
    return STATUS_SUCCESS;
fail:
    Ctx->Faulted = TRUE;
    return Status;
}
