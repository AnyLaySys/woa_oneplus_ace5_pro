#include "modem.h"
#include "../qcom-smmu/client.h"
#include "dma-map.h"

#define IPA_REG_COMP_CFG                    0x00000048u
#define IPA_REG_ROUTE                       0x00000054u
#define IPA_REG_SHARED_MEM_SIZE             0x0000005Cu
#define IPA_REG_QSB_MAX_WRITES              0x00000070u
#define IPA_REG_QSB_MAX_READS               0x00000074u
#define IPA_REG_LOCAL_PKT_PROC_CNTXT        0x00000478u
#define IPA_REG_IDLE_INDICATION_CFG         0x000004A8u
#define IPA_REG_QTIME_TIMESTAMP_CFG         0x000004ACu
#define IPA_REG_TIMERS_XO_CLK_DIV_CFG       0x000004B0u
#define IPA_REG_TIMERS_PULSE_GRAN_CFG       0x000004B4u
#define IPA_REG_SRC_RSRC_GRP_01(n)          (0x00000500u + (n) * 0x20u)
#define IPA_REG_SRC_RSRC_GRP_23(n)          (0x00000504u + (n) * 0x20u)
#define IPA_REG_SRC_RSRC_GRP_45(n)          (0x00000508u + (n) * 0x20u)
#define IPA_REG_DST_RSRC_GRP_01(n)          (0x00000600u + (n) * 0x20u)
#define IPA_REG_DST_RSRC_GRP_23(n)          (0x00000604u + (n) * 0x20u)
#define IPA_REG_DST_RSRC_GRP_45(n)          (0x00000608u + (n) * 0x20u)
#define IPA_REG_DST_RSRC_GRP_67(n)          (0x0000060Cu + (n) * 0x20u)
#define IPA_REG_ENDP_INIT_CFG(ep)           (0x00001008u + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_NAT(ep)           (0x0000100Cu + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_HDR(ep)           (0x00001010u + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_HDR_EXT(ep)       (0x00001014u + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_HDR_META_MASK(ep) (0x00001018u + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_MODE(ep)          (0x00001020u + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_AGGR(ep)          (0x00001024u + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_HOLB_EN(ep)       (0x0000102Cu + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_DEAGGR(ep)        (0x00001034u + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_RSRC_GRP(ep)      (0x00001038u + (ep) * 0x80u)
#define IPA_REG_ENDP_INIT_SEQ(ep)           (0x0000103Cu + (ep) * 0x80u)
#define IPA_REG_ENDP_STATUS(ep)             (0x00001040u + (ep) * 0x80u)
#define IPA_REG_ENDP_FILTER_CACHE_CFG(ep)   (0x0000105Cu + (ep) * 0x80u)
#define IPA_REG_ENDP_ROUTER_CACHE_CFG(id)   (0x00001060u + (id) * 0x80u)
#define IPA_REG_IRQ_STTS                    0x0000C008u
#define IPA_REG_IRQ_EN                      0x0000C00Cu
#define IPA_REG_IRQ_CLR                     0x0000C010u
#define IPA_REG_FATAL_ADDR                  0x0000C020u
#define IPA_REG_FATAL_ADDR_MSB              0x0000C024u
#define IPA_REG_FATAL_STTS                  0x0000C144u

#define GSI_REG_INTER_EE_CH_IRQ_MSK         0x0000C01Cu
#define GSI_REG_INTER_EE_EV_IRQ_MSK         0x0000C028u
#define GSI_REG_CH_CNTXT_0(ch)              (0x00014000u + (ch) * 0x80u)
#define GSI_REG_CH_CNTXT_1(ch)              (0x00014004u + (ch) * 0x80u)
#define GSI_REG_CH_CNTXT_2(ch)              (0x00014008u + (ch) * 0x80u)
#define GSI_REG_CH_CNTXT_3(ch)              (0x0001400Cu + (ch) * 0x80u)
#define GSI_REG_CH_QOS(ch)                  (0x00014048u + (ch) * 0x80u)
#define GSI_REG_CH_SCRATCH_0(ch)            (0x0001404Cu + (ch) * 0x80u)
#define GSI_REG_CH_SCRATCH_1(ch)            (0x00014050u + (ch) * 0x80u)
#define GSI_REG_CH_SCRATCH_2(ch)            (0x00014054u + (ch) * 0x80u)
#define GSI_REG_CH_SCRATCH_3(ch)            (0x00014058u + (ch) * 0x80u)
#define GSI_REG_EV_CNTXT_0(ev)              (0x0001C000u + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_1(ev)              (0x0001C004u + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_2(ev)              (0x0001C008u + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_3(ev)              (0x0001C00Cu + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_4(ev)              (0x0001C010u + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_8(ev)              (0x0001C020u + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_9(ev)              (0x0001C024u + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_10(ev)             (0x0001C028u + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_11(ev)             (0x0001C02Cu + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_12(ev)             (0x0001C030u + (ev) * 0x80u)
#define GSI_REG_EV_CNTXT_13(ev)             (0x0001C034u + (ev) * 0x80u)
#define GSI_REG_CH_DOORBELL_0(ch)           (0x00024000u + (ch) * 0x08u)
#define GSI_REG_EV_DOORBELL_0(ev)           (0x00024800u + (ev) * 0x08u)
#define GSI_REG_STATUS                      0x00025000u
#define GSI_REG_CH_CMD                      0x00025008u
#define GSI_REG_EV_CMD                      0x00025010u
#define GSI_REG_TYPE_IRQ_MSK                0x00025088u
#define GSI_REG_SRC_CH_IRQ_MSK              0x00025094u
#define GSI_REG_SRC_CH_IRQ_CLR              0x00025098u
#define GSI_REG_SRC_EV_IRQ_MSK              0x000250A0u
#define GSI_REG_SRC_EV_IRQ_CLR              0x000250A4u
#define GSI_REG_SRC_IEOB_IRQ_MSK            0x000250ACu
#define GSI_REG_GLOB_IRQ_EN                 0x00025204u
#define GSI_REG_GSI_IRQ_EN                  0x00025210u
#define GSI_REG_INTSET                      0x00025220u
#define GSI_REG_ERROR_LOG                   0x00025240u
#define GSI_REG_ERROR_LOG_CLR               0x00025244u

#define IPA_CH_AP_CMD_TX                    12u
#define IPA_EP_AP_CMD_TX                    14u
#define IPA_EV_AP_CMD_TX                    0u

#define IPA_CH_AP_LAN_RX                    14u
#define IPA_EP_AP_LAN_RX                    17u
#define IPA_EV_AP_LAN_RX                    1u

#define IPA_CH_AP_MODEM_TX                  11u
#define IPA_EP_AP_MODEM_TX                  2u
#define IPA_EV_AP_MODEM_TX                  2u

#define IPA_CH_AP_MODEM_RX                  1u
#define IPA_EP_AP_MODEM_RX                  24u
#define IPA_EV_AP_MODEM_RX                  3u

#define IPA_EP_MODEM_AP_TX                  12u
#define IPA_EP_MODEM_AP_RX                  22u
#define IPA_EP_MODEM_DL_NLO_TX              15u

#define IPA_FILTERED_BITMAP                 ((1ULL << IPA_EP_AP_MODEM_TX) | (1ULL << IPA_EP_MODEM_AP_TX) | (1ULL << IPA_EP_MODEM_DL_NLO_TX))

#define IPA_RING_COUNT                      256u
#define IPA_RING_ELEM_SIZE                  16u
#define IPA_RING_BYTES                      (IPA_RING_COUNT * IPA_RING_ELEM_SIZE)
#define IPA_LAN_RX_BUFS                     16u
#define IPA_MODEM_RX_BUFS                   128u
#define IPA_MODEM_TX_BUFS                   128u
#define IPA_RX_BUF_SIZE                     QCOM_MODEM_MAX_IPA_RX
#define IPA_TX_BUF_SIZE                     QCOM_MODEM_MAX_IPA_TX
#define IPA_RX_QUEUE_SLOTS                  256u

#define GSI_CH_TYPE_GPI                     2u
#define GSI_OP_ALLOC                        0x0u
#define GSI_OP_START                        0x1u
#define GSI_OP_STOP                         0x2u
#define GSI_OP_RESET                        0x9u
#define GSI_OP_DEALLOC                      0xAu
#define GSI_STATE_NOT_ALLOC                 0x0u
#define GSI_STATE_ALLOC                     0x1u
#define GSI_STATE_STARTED                   0x2u
#define GSI_STATE_STOPPED                   0x3u

#define GSI_RE_XFER                         0x2u
#define GSI_RE_IMMD_CMD                     0x3u
#define TRE_FLAG_CHAIN                      (1u << 0)
#define TRE_FLAG_IEOT                       (1u << 9)
#define TRE_FLAG_TYPE(t)                    (((ULONG)(t) & 0xFFu) << 16)

#define IPA_CMD_V4_FILTER_INIT              0x03u
#define IPA_CMD_V6_FILTER_INIT              0x04u
#define IPA_CMD_V4_ROUTING_INIT             0x07u
#define IPA_CMD_V6_ROUTING_INIT             0x08u
#define IPA_CMD_HDR_INIT_LOCAL              0x09u
#define IPA_CMD_DMA_SHARED_MEM              0x13u

#define IPA_MEM_CANARY_VAL                  0xDEADBEEFu

#pragma pack(push, 1)
typedef struct {
    ULONGLONG Addr;
    USHORT LenOpcode;
    USHORT Reserved;
    ULONG Flags;
} GSI_TRE;

typedef struct {
    ULONGLONG XferPtr;
    USHORT Len;
    UCHAR Reserved1;
    UCHAR Code;
    USHORT Reserved2;
    UCHAR Type;
    UCHAR ChId;
} GSI_EVENT;

typedef struct {
    ULONGLONG HashRulesAddr;
    ULONGLONG Flags;
    ULONGLONG NhashRulesAddr;
} IPA_CMD_FLTRT_INIT;

typedef struct {
    ULONGLONG HdrTableAddr;
    ULONG Flags;
    ULONG Reserved;
} IPA_CMD_HDR_INIT;

typedef struct {
    USHORT ClearAfterRead;
    USHORT Size;
    USHORT LocalAddr;
    USHORT Flags;
    ULONGLONG SystemAddr;
} IPA_CMD_DMA_MEM;
#pragma pack(pop)

C_ASSERT(sizeof(GSI_TRE) == 16);
C_ASSERT(sizeof(GSI_EVENT) == 16);
C_ASSERT(sizeof(IPA_CMD_FLTRT_INIT) == 24);
C_ASSERT(sizeof(IPA_CMD_HDR_INIT) == 16);
C_ASSERT(sizeof(IPA_CMD_DMA_MEM) == 16);

typedef struct {
    ULONG ChId;
    ULONG EvId;
    ULONG EpId;
    ULONG TlvCount;
    BOOLEAN TowardIpa;
    BOOLEAN IsCommand;
    BOOLEAN ChannelOwned;
    BOOLEAN EventOwned;
    GSI_TRE *TreVirt;
    ULONGLONG TrePhys;
    ULONG TreIdx;
    GSI_EVENT *EvVirt;
    ULONGLONG EvPhys;
    ULONG EvIdx;
} IPA_GSI_CHAN;

typedef struct {
    ULONG Length;
    UCHAR Data[QCOM_MODEM_MAX_IPA_RX];
} IPA_RX_QSLOT;

static struct {
    WDFDEVICE Device;
    BOOLEAN LockInit;
    KSPIN_LOCK TxLock;
    KSPIN_LOCK RxLock;
    KEVENT RxEvent;
    KEVENT WakeEvent;
    volatile LONG Busy;
    volatile LONG Stopping;
    PKTHREAD PollThread;

    BOOLEAN Started;
    BOOLEAN DataEnabled;
    NTSTATUS LastStatus;
    ULONG SmmuReady;
    ULONG SmmuReason;
    ULONG SmmuS2cr;
    ULONG SmmuDomain;
    IPA_DMA_MAP DmaMap;
    BOOLEAN Quarantined;
    ULONG Ip0Vote;
    ULONG MemOffset;
    ULONG MemSize;
    ULONGLONG Smem497Phys;

    PUCHAR Reg;
    PUCHAR Sram;
    PUCHAR Gsi;

    PUCHAR ZeroVirt;
    ULONGLONG ZeroPhys;
    PUCHAR TableVirt;
    ULONGLONG TablePhys;
    PUCHAR CmdPayloadVirt;
    ULONGLONG CmdPayloadPhys;

    IPA_GSI_CHAN ChCmdTx;
    IPA_GSI_CHAN ChLanRx;
    IPA_GSI_CHAN ChModemTx;
    IPA_GSI_CHAN ChModemRx;

    PUCHAR LanRxPoolVirt;
    ULONGLONG LanRxPoolPhys;
    ULONG LanRxBufForTre[IPA_RING_COUNT];

    PUCHAR ModemRxPoolVirt;
    ULONGLONG ModemRxPoolPhys;
    ULONG ModemRxBufForTre[IPA_RING_COUNT];

    PUCHAR ModemTxPoolVirt;
    ULONGLONG ModemTxPoolPhys;
    ULONG ModemTxNextBuf;
    ULONG ModemTxInFlight;

    IPA_RX_QSLOT *RxQueue;
    ULONG RxHead;
    ULONG RxTail;
    ULONG RxCount;

    ULONG TxPackets;
    ULONG TxCompleted;
    ULONG RxPackets;
    ULONG RxDropped;
    ULONG LanRxPackets;
} gIpa;

static __forceinline ULONG IpaRd32(PUCHAR base, ULONG off) {
    return READ_REGISTER_ULONG((volatile ULONG *)(base + off));
}
static __forceinline VOID IpaWr32(PUCHAR base, ULONG off, ULONG val) {
    WRITE_REGISTER_ULONG((volatile ULONG *)(base + off), val);
    KeMemoryBarrier();
}

static VOID IpaSleepMs(ULONG ms) {
    LARGE_INTEGER delay;
    delay.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
}

static PUCHAR IpaAllocDma(ULONG bytes, ULONGLONG *phys_out) {
    PHYSICAL_ADDRESS low = { .QuadPart = 0x80000000ULL };
    PHYSICAL_ADDRESS high = { .QuadPart = 0xFFFFFFFFULL };
    PHYSICAL_ADDRESS boundary = { .QuadPart = 0 };
    PUCHAR p = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(bytes, low, high, boundary, MmNonCached);
    if (!p) return NULL;
    RtlZeroMemory(p, bytes);
    KeMemoryBarrier();
    *phys_out = (ULONGLONG)MmGetPhysicalAddress(p).QuadPart;
    if (gIpa.SmmuDomain || !IpaDmaMapRange(&gIpa.DmaMap, *phys_out, bytes)) {
        MmFreeContiguousMemorySpecifyCache(p, bytes, MmNonCached);
        *phys_out = 0;
        return NULL;
    }
    return p;
}

static VOID IpaFreeDma(PUCHAR *virt, ULONG bytes) {
    if (*virt) {
        MmFreeContiguousMemorySpecifyCache(*virt, bytes, MmNonCached);
        *virt = NULL;
    }
}

static VOID IpaEnsureLocks(VOID) {
    if (!gIpa.LockInit) {
        KeInitializeSpinLock(&gIpa.TxLock);
        KeInitializeSpinLock(&gIpa.RxLock);
        KeInitializeEvent(&gIpa.RxEvent, SynchronizationEvent, FALSE);
        KeInitializeEvent(&gIpa.WakeEvent, SynchronizationEvent, FALSE);
        gIpa.LockInit = TRUE;
    }
}

static NTSTATUS EnsureIpaSmmuMapped(VOID) {
    if(gIpa.SmmuReady)return STATUS_SUCCESS;
    const QCOM_SMMU_STREAM streams[]={{QCOM_IPA_SMMU_SID_0,0},{QCOM_IPA_SMMU_SID_1,0}};
    QCOM_SMMU_REPLY reply;
    KeMemoryBarrier();
    NTSTATUS status=QcomSmmuCreate(' API',gIpa.DmaMap.physical,2,streams,&reply);

    gIpa.SmmuDomain=reply.domain;
    gIpa.SmmuReason=NT_SUCCESS(status)?0:11;
    if(NT_SUCCESS(status)){gIpa.SmmuS2cr=reply.control;gIpa.SmmuReady=1;}
    return status;
}

static NTSTATUS IpaAllocateBuffers(VOID) {
    PHYSICAL_ADDRESS low = { .QuadPart = 0x80000000ULL };
    PHYSICAL_ADDRESS high = { .QuadPart = 0xFFFFFFFFULL }, boundary = { 0 };
    ULONG table_bytes = IPA_DMA_TABLE_PAGES * PAGE_SIZE;
    gIpa.DmaMap.tables = MmAllocateContiguousMemorySpecifyCache(table_bytes, low, high, boundary, MmNonCached);
    if (!gIpa.DmaMap.tables) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(gIpa.DmaMap.tables, table_bytes);
    gIpa.DmaMap.physical = (ULONGLONG)MmGetPhysicalAddress(gIpa.DmaMap.tables).QuadPart;
    gIpa.DmaMap.count = 0;
    gIpa.ZeroVirt = IpaAllocDma(PAGE_SIZE, &gIpa.ZeroPhys);
    gIpa.TableVirt = IpaAllocDma(PAGE_SIZE, &gIpa.TablePhys);
    gIpa.CmdPayloadVirt = IpaAllocDma(PAGE_SIZE, &gIpa.CmdPayloadPhys);
    gIpa.LanRxPoolVirt = IpaAllocDma(IPA_LAN_RX_BUFS * IPA_RX_BUF_SIZE, &gIpa.LanRxPoolPhys);
    gIpa.ModemRxPoolVirt = IpaAllocDma(IPA_MODEM_RX_BUFS * IPA_RX_BUF_SIZE, &gIpa.ModemRxPoolPhys);
    gIpa.ModemTxPoolVirt = IpaAllocDma(IPA_MODEM_TX_BUFS * IPA_TX_BUF_SIZE, &gIpa.ModemTxPoolPhys);
    IPA_GSI_CHAN *channels[] = { &gIpa.ChCmdTx, &gIpa.ChLanRx, &gIpa.ChModemTx, &gIpa.ChModemRx };
    for (ULONG i = 0; i < RTL_NUMBER_OF(channels); i++) {
        channels[i]->TreVirt = (GSI_TRE *)IpaAllocDma(IPA_RING_BYTES, &channels[i]->TrePhys);
        channels[i]->EvVirt = (GSI_EVENT *)IpaAllocDma(IPA_RING_BYTES, &channels[i]->EvPhys);
        if (!channels[i]->TreVirt || !channels[i]->EvVirt) return STATUS_INSUFFICIENT_RESOURCES;
    }
    gIpa.RxQueue = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(IPA_RX_QSLOT) * IPA_RX_QUEUE_SLOTS, 'IpaD');
    if (!gIpa.ZeroVirt || !gIpa.TableVirt || !gIpa.CmdPayloadVirt || !gIpa.LanRxPoolVirt ||
        !gIpa.ModemRxPoolVirt || !gIpa.ModemTxPoolVirt || !gIpa.RxQueue) return STATUS_INSUFFICIENT_RESOURCES;
    return STATUS_SUCCESS;
}

static ULONG GsiEvState(ULONG ev) {
    return (IpaRd32(gIpa.Gsi, GSI_REG_EV_CNTXT_0(ev)) >> 20) & 0xFu;
}

static ULONG GsiChState(ULONG ch) {
    return (IpaRd32(gIpa.Gsi, GSI_REG_CH_CNTXT_0(ch)) >> 20) & 0xFu;
}

static VOID GsiEvDoorbell(IPA_GSI_CHAN *c, ULONG next_idx) {
    c->EvIdx = next_idx;
    ULONG prev = (next_idx - 1u) % IPA_RING_COUNT;
    ULONG val = (ULONG)c->EvPhys + prev * IPA_RING_ELEM_SIZE;
    IpaWr32(gIpa.Gsi, GSI_REG_EV_DOORBELL_0(c->EvId), val);
}

static VOID GsiChDoorbell(IPA_GSI_CHAN *c) {
    ULONG val = (ULONG)c->TrePhys + (c->TreIdx % IPA_RING_COUNT) * IPA_RING_ELEM_SIZE;
    KeMemoryBarrier();
    IpaWr32(gIpa.Gsi, GSI_REG_CH_DOORBELL_0(c->ChId), val);
}

static NTSTATUS GsiEvCmdWait(ULONG ev, ULONG op, ULONG want_state) {
    IpaWr32(gIpa.Gsi, GSI_REG_SRC_EV_IRQ_CLR, 0xFFFFFFFFu);
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CMD, (ev & 0xFFu) | ((op & 0xFFu) << 24));
    for (ULONG i = 0; i < 200u; i++) {
        if (GsiEvState(ev) == want_state) return STATUS_SUCCESS;
        KeStallExecutionProcessor(250);
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS GsiChCmdWait(ULONG ch, ULONG op, ULONG want_state) {
    IpaWr32(gIpa.Gsi, GSI_REG_SRC_CH_IRQ_CLR, 0xFFFFFFFFu);
    IpaWr32(gIpa.Gsi, GSI_REG_CH_CMD, (ch & 0xFFu) | ((op & 0xFFu) << 24));
    for (ULONG i = 0; i < 200u; i++) {
        if (GsiChState(ch) == want_state) return STATUS_SUCCESS;
        KeStallExecutionProcessor(250);
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS GsiSetupChannel(IPA_GSI_CHAN *c, ULONG ch_id, ULONG ev_id, ULONG ep_id,
                                ULONG tlv_count, BOOLEAN toward_ipa, BOOLEAN is_cmd) {
    c->ChId = ch_id;
    c->EvId = ev_id;
    c->EpId = ep_id;
    c->TlvCount = tlv_count;
    c->TowardIpa = toward_ipa;
    c->IsCommand = is_cmd;

    if (!c->TreVirt || !c->EvVirt) return STATUS_INSUFFICIENT_RESOURCES;

    ULONG ev_st = GsiEvState(ev_id);
    if (ev_st == GSI_STATE_NOT_ALLOC) {
        c->EventOwned = TRUE;
        NTSTATUS st = GsiEvCmdWait(ev_id, GSI_OP_ALLOC, GSI_STATE_ALLOC);
        if (!NT_SUCCESS(st)) return st;
    } else return STATUS_DEVICE_BUSY;

    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_0(ev_id),
            GSI_CH_TYPE_GPI | (1u << 7) | (IPA_RING_ELEM_SIZE << 24));
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_1(ev_id), IPA_RING_BYTES);
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_2(ev_id), (ULONG)c->EvPhys);
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_3(ev_id), (ULONG)(c->EvPhys >> 32));

    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_8(ev_id), 32u | (1u << 16));
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_9(ev_id), 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_10(ev_id), 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_11(ev_id), 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_12(ev_id), 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_EV_CNTXT_13(ev_id), 0u);
    GsiEvDoorbell(c, 0u);

    ULONG ch_st = GsiChState(ch_id);
    if (ch_st == GSI_STATE_NOT_ALLOC) {
        c->ChannelOwned = TRUE;
        NTSTATUS st = GsiChCmdWait(ch_id, GSI_OP_ALLOC, GSI_STATE_ALLOC);
        if (!NT_SUCCESS(st)) return st;
    } else return STATUS_DEVICE_BUSY;

    ULONG c0 = GSI_CH_TYPE_GPI | (toward_ipa ? (1u << 7) : 0u) | (IPA_RING_ELEM_SIZE << 24);
    IpaWr32(gIpa.Gsi, GSI_REG_CH_CNTXT_0(ch_id), c0);

    IpaWr32(gIpa.Gsi, GSI_REG_CH_CNTXT_1(ch_id), IPA_RING_BYTES | ((ev_id & 0xFFu) << 24));
    IpaWr32(gIpa.Gsi, GSI_REG_CH_CNTXT_2(ch_id), (ULONG)c->TrePhys);
    IpaWr32(gIpa.Gsi, GSI_REG_CH_CNTXT_3(ch_id), (ULONG)(c->TrePhys >> 32));

    ULONG qos = (1u << 24);
    if (is_cmd) qos |= 0xFu;
    else qos |= (1u << 10);
    IpaWr32(gIpa.Gsi, GSI_REG_CH_QOS(ch_id), qos);

    IpaWr32(gIpa.Gsi, GSI_REG_CH_SCRATCH_0(ch_id), 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_CH_SCRATCH_1(ch_id), 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_CH_SCRATCH_2(ch_id), ((tlv_count * IPA_RING_ELEM_SIZE) & 0xFFFFu) << 16);
    ULONG s3 = IpaRd32(gIpa.Gsi, GSI_REG_CH_SCRATCH_3(ch_id));
    IpaWr32(gIpa.Gsi, GSI_REG_CH_SCRATCH_3(ch_id), ((2u * IPA_RING_ELEM_SIZE) << 16) | (s3 & 0xFFFFu));
    return STATUS_SUCCESS;
}

static NTSTATUS GsiCmdCommitAndWait(IPA_GSI_CHAN *c, ULONG count) {
    ULONG start_ev = c->EvIdx % IPA_RING_COUNT;
    GsiChDoorbell(c);
    for (ULONG i = 0; i < 400u; i++) {
        ULONG rp = IpaRd32(gIpa.Gsi, GSI_REG_EV_CNTXT_4(c->EvId));
        ULONG hw_idx = (rp - (ULONG)c->EvPhys) / IPA_RING_ELEM_SIZE;
        if (hw_idx < IPA_RING_COUNT && hw_idx != start_ev) {
            GsiEvDoorbell(c, hw_idx);
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(250);
    }
    UNREFERENCED_PARAMETER(count);
    return STATUS_IO_TIMEOUT;
}

static VOID GsiPushCmdTre(IPA_GSI_CHAN *c, ULONGLONG payload_phys, USHORT opcode, BOOLEAN last) {
    GSI_TRE *t = &c->TreVirt[c->TreIdx % IPA_RING_COUNT];
    t->Addr = payload_phys;
    t->LenOpcode = opcode;
    t->Reserved = 0u;
    t->Flags = TRE_FLAG_TYPE(GSI_RE_IMMD_CMD) | (last ? TRE_FLAG_IEOT : TRE_FLAG_CHAIN);
    c->TreIdx++;
}

typedef struct {
    ULONG Offset;
    ULONG Size;
    ULONG CanaryCount;
} IPA_MEM_REGION;

static const IPA_MEM_REGION kSm8750Mem[] = {
    { 0x0000u, 0x1000u, 0u },
    { 0x1000u, 0x0080u, 0u },
    { 0x1080u, 0x0200u, 0u },
    { 0x1288u, 0x0078u, 2u },
    { 0x1308u, 0x0078u, 2u },
    { 0x1388u, 0x0078u, 2u },
    { 0x1408u, 0x0078u, 2u },
    { 0x1488u, 0x0098u, 2u },
    { 0x1528u, 0x0098u, 2u },
    { 0x15C8u, 0x0098u, 2u },
    { 0x1668u, 0x0098u, 2u },
    { 0x1708u, 0x0240u, 2u },
    { 0x1948u, 0x01E0u, 0u },
    { 0x1B40u, 0x0B20u, 2u },
    { 0x2660u, 0x0200u, 0u },
    { 0x2868u, 0x0060u, 2u },
    { 0x28C8u, 0x0048u, 0u },
    { 0x2910u, 0x03C0u, 0u },
    { 0x2CD0u, 0x0C40u, 0u },
    { 0x3910u, 0x0020u, 0u },
    { 0x3938u, 0x0D48u, 2u },
    { 0x4680u, 0x0900u, 0u },
    { 0x4F88u, 0x0050u, 2u },
};

static ULONG PackRsrcLimits(ULONG xmin, ULONG xmax, ULONG ymin, ULONG ymax) {
    return (xmin & 0x3Fu) | ((xmax & 0x3Fu) << 8) | ((ymin & 0x3Fu) << 16) | ((ymax & 0x3Fu) << 24);
}

static VOID IpaConfigureResources(VOID) {

    static const ULONG kSrc[5][3] = {
              { (3u | (9u << 8) | (4u << 16) | (10u << 24)), 0u, (1u | (63u << 8) | (0u << 16) | (63u << 24)) },
                { (9u | (9u << 8) | (12u << 16) | (12u << 24)), 0u, (10u | (10u << 8)) },
                 { (9u | (9u << 8) | (24u << 16) | (24u << 24)), 0u, (20u | (20u << 8)) },
                 { (0u | (63u << 8) | (0u << 16) | (63u << 24)), 0u, (1u | (63u << 8) | (0u << 16) | (63u << 24)) },
               { (22u | (22u << 8) | (16u << 16) | (16u << 24)), 0u, (16u | (16u << 8)) },
    };
    for (ULONG i = 0; i < 5u; i++) {
        IpaWr32(gIpa.Reg, IPA_REG_SRC_RSRC_GRP_01(i), kSrc[i][0]);
        IpaWr32(gIpa.Reg, IPA_REG_SRC_RSRC_GRP_23(i), kSrc[i][1]);
        IpaWr32(gIpa.Reg, IPA_REG_SRC_RSRC_GRP_45(i), kSrc[i][2]);
    }

    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_01(0), PackRsrcLimits(6u, 6u, 5u, 5u));
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_23(0), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_45(0), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_67(0), PackRsrcLimits(39u, 39u, 0u, 0u));

    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_01(1), PackRsrcLimits(0u, 3u, 0u, 3u));
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_23(1), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_45(1), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_67(1), 0u);

    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_01(2), PackRsrcLimits(0u, 63u, 0u, 63u));
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_23(2), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_45(2), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_DST_RSRC_GRP_67(2), 0u);
}

static VOID IpaConfigureHardware(VOID) {

    ULONG comp = IpaRd32(gIpa.Reg, IPA_REG_COMP_CFG);
    comp |= (1u << 7) | (1u << 8);
    IpaWr32(gIpa.Reg, IPA_REG_COMP_CFG, comp);

    IpaWr32(gIpa.Reg, IPA_REG_QSB_MAX_WRITES, 0u);
    IpaWr32(gIpa.Reg, IPA_REG_QSB_MAX_READS, 12u | (8u << 4));

    IpaWr32(gIpa.Reg, IPA_REG_TIMERS_XO_CLK_DIV_CFG, 0u);
    IpaWr32(gIpa.Reg, IPA_REG_QTIME_TIMESTAMP_CFG, (14u << 8) | (24u << 16));
    IpaWr32(gIpa.Reg, IPA_REG_TIMERS_PULSE_GRAN_CFG, 3u | (4u << 3) | (5u << 6) | (5u << 9));
    IpaWr32(gIpa.Reg, IPA_REG_TIMERS_XO_CLK_DIV_CFG, 191u);
    IpaWr32(gIpa.Reg, IPA_REG_TIMERS_XO_CLK_DIV_CFG, 191u | (1u << 31));

    IpaWr32(gIpa.Reg, IPA_REG_IDLE_INDICATION_CFG, 256u);

    ULONG smem_reg = IpaRd32(gIpa.Reg, IPA_REG_SHARED_MEM_SIZE);
    gIpa.MemOffset = 8u * ((smem_reg >> 16) & 0xFFFFu);
    gIpa.MemSize   = 8u * (smem_reg & 0xFFFFu);

    for (ULONG i = 0; i < RTL_NUMBER_OF(kSm8750Mem); i++) {
        for (ULONG c = 1; c <= kSm8750Mem[i].CanaryCount; c++) {
            ULONG off = gIpa.MemOffset + kSm8750Mem[i].Offset - c * 4u;
            if (off + 4u <= QCOM_IPA_MEM_SIZE) {
                IpaWr32(gIpa.Sram, off, IPA_MEM_CANARY_VAL);
            }
        }
    }

    IpaConfigureResources();

    IpaWr32(gIpa.Reg, IPA_REG_ENDP_FILTER_CACHE_CFG(IPA_EP_AP_MODEM_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_FILTER_CACHE_CFG(IPA_EP_MODEM_AP_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_FILTER_CACHE_CFG(IPA_EP_MODEM_DL_NLO_TX), 0u);
    for (ULONG r = 0; r < 19u; r++) {
        IpaWr32(gIpa.Reg, IPA_REG_ENDP_ROUTER_CACHE_CFG(r), 0u);
    }
}

static VOID IpaProgramEndpoints(VOID) {

    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_CFG(IPA_EP_AP_CMD_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_NAT(IPA_EP_AP_CMD_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR(IPA_EP_AP_CMD_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR_EXT(IPA_EP_AP_CMD_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_MODE(IPA_EP_AP_CMD_TX), 3u | (IPA_EP_AP_LAN_RX << 4));
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_AGGR(IPA_EP_AP_CMD_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_DEAGGR(IPA_EP_AP_CMD_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_RSRC_GRP(IPA_EP_AP_CMD_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_SEQ(IPA_EP_AP_CMD_TX), 0x00u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_STATUS(IPA_EP_AP_CMD_TX), 0u);

    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_CFG(IPA_EP_AP_LAN_RX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR(IPA_EP_AP_LAN_RX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR_EXT(IPA_EP_AP_LAN_RX), 2u << 10);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR_META_MASK(IPA_EP_AP_LAN_RX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_AGGR(IPA_EP_AP_LAN_RX),
            1u | (4u << 2) | (6u << 5) | (5u << 12));
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HOLB_EN(IPA_EP_AP_LAN_RX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_RSRC_GRP(IPA_EP_AP_LAN_RX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_STATUS(IPA_EP_AP_LAN_RX), 1u);

    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_CFG(IPA_EP_AP_MODEM_TX), (1u << 1) | (1u << 3));
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_NAT(IPA_EP_AP_MODEM_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR(IPA_EP_AP_MODEM_TX), 8u | (1u << 6));
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR_EXT(IPA_EP_AP_MODEM_TX), 1u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_MODE(IPA_EP_AP_MODEM_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_AGGR(IPA_EP_AP_MODEM_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_DEAGGR(IPA_EP_AP_MODEM_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_RSRC_GRP(IPA_EP_AP_MODEM_TX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_SEQ(IPA_EP_AP_MODEM_TX), 0x04u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_STATUS(IPA_EP_AP_MODEM_TX), 1u | (IPA_EP_MODEM_AP_RX << 1));

    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_CFG(IPA_EP_AP_MODEM_RX), (1u << 1));
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR(IPA_EP_AP_MODEM_RX),
            8u | (1u << 6) | (1u << 7) | (1u << 19) | (2u << 20));
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR_EXT(IPA_EP_AP_MODEM_RX),
            1u | (1u << 1) | (1u << 3));
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HDR_META_MASK(IPA_EP_AP_MODEM_RX), 0xFF000000u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_AGGR(IPA_EP_AP_MODEM_RX),
            1u | (4u << 2) | (7u << 5) | (2u << 12) | (1u << 23));
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_HOLB_EN(IPA_EP_AP_MODEM_RX), 0u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_INIT_RSRC_GRP(IPA_EP_AP_MODEM_RX), 1u);
    IpaWr32(gIpa.Reg, IPA_REG_ENDP_STATUS(IPA_EP_AP_MODEM_RX), 0u);
}

static NTSTATUS IpaMemAndTablesSetup(VOID) {

    PUCHAR pbase = gIpa.CmdPayloadVirt;
    ULONGLONG pphys = gIpa.CmdPayloadPhys;
    RtlZeroMemory(pbase, PAGE_SIZE);

    IPA_CMD_HDR_INIT *hdr = (IPA_CMD_HDR_INIT *)(pbase + 0u);
    hdr->HdrTableAddr = gIpa.ZeroPhys;
    ULONG hdr_off = gIpa.MemOffset + 0x1708u;
    ULONG hdr_sz = 0x240u + 0x1E0u;
    hdr->Flags = (hdr_sz & 0xFFFu) | ((hdr_off & 0xFFFFu) << 12);

    static const struct { ULONG Off; USHORT Sz; } kZeroRegs[3] = {
        { 0x1B40u, 0x0B20u },
        { 0x2660u, 0x0200u },
        { 0x3938u, 0x0D48u },
    };
    GsiPushCmdTre(&gIpa.ChCmdTx, pphys + 0u, IPA_CMD_HDR_INIT_LOCAL, FALSE);
    for (ULONG i = 0; i < 3u; i++) {
        ULONG slot_off = (i + 1u) * 64u;
        IPA_CMD_DMA_MEM *dma = (IPA_CMD_DMA_MEM *)(pbase + slot_off);
        dma->ClearAfterRead = 0u;
        dma->Size = kZeroRegs[i].Sz;
        dma->LocalAddr = (USHORT)(gIpa.MemOffset + kZeroRegs[i].Off);
        dma->Flags = 0u;
        dma->SystemAddr = gIpa.ZeroPhys;
        GsiPushCmdTre(&gIpa.ChCmdTx, pphys + slot_off, IPA_CMD_DMA_SHARED_MEM, i == 2u);
    }
    NTSTATUS st = GsiCmdCommitAndWait(&gIpa.ChCmdTx, 4u);
    if (!NT_SUCCESS(st)) return st;

    IpaWr32(gIpa.Reg, IPA_REG_LOCAL_PKT_PROC_CNTXT, (gIpa.MemOffset + 0x1B40u) & 0x3FFFFu);

    ULONGLONG *tbl = (ULONGLONG *)gIpa.TableVirt;
    tbl[0] = 0ULL;
    tbl[1] = IPA_FILTERED_BITMAP;
    for (ULONG i = 0; i < 24u; i++) tbl[2u + i] = gIpa.TablePhys;
    KeMemoryBarrier();

    RtlZeroMemory(pbase, PAGE_SIZE);
    ULONG slot = 0u;

    static const struct { USHORT Op; ULONG NhOff; ULONG HOff; USHORT Sz; ULONGLONG TblOff; } kTbls[4] = {
        { IPA_CMD_V4_ROUTING_INIT, 0x1528u, 0x1488u, 0x0098u, 16ULL },
        { IPA_CMD_V6_ROUTING_INIT, 0x1668u, 0x15C8u, 0x0098u, 16ULL },
        { IPA_CMD_V4_FILTER_INIT,  0x1308u, 0x1288u, 0x0020u,  8ULL },
        { IPA_CMD_V6_FILTER_INIT,  0x1408u, 0x1388u, 0x0020u,  8ULL },
    };
    for (ULONG i = 0; i < 4u; i++) {
        ULONG soff = slot * 64u;
        IPA_CMD_FLTRT_INIT *fi = (IPA_CMD_FLTRT_INIT *)(pbase + soff);
        ULONGLONG nho = (ULONGLONG)(gIpa.MemOffset + kTbls[i].NhOff);
        ULONGLONG ho  = (ULONGLONG)(gIpa.MemOffset + kTbls[i].HOff);
        ULONGLONG sz  = (ULONGLONG)kTbls[i].Sz;
        fi->HashRulesAddr = gIpa.TablePhys + kTbls[i].TblOff;
        fi->NhashRulesAddr = gIpa.TablePhys + kTbls[i].TblOff;
        fi->Flags = (sz & 0xFFFULL) | ((ho & 0xFFFFULL) << 12) |
                    ((sz & 0xFFFULL) << 28) | ((nho & 0xFFFFULL) << 40);
        GsiPushCmdTre(&gIpa.ChCmdTx, pphys + soff, kTbls[i].Op, FALSE);
        slot++;

        if (i >= 2u) {

            ULONG z1 = slot * 64u;
            IPA_CMD_DMA_MEM *d1 = (IPA_CMD_DMA_MEM *)(pbase + z1);
            d1->Size = 0x58u;
            d1->LocalAddr = (USHORT)(gIpa.MemOffset + kTbls[i].NhOff + 0x20u);
            d1->SystemAddr = gIpa.ZeroPhys;
            GsiPushCmdTre(&gIpa.ChCmdTx, pphys + z1, IPA_CMD_DMA_SHARED_MEM, FALSE);
            slot++;

            ULONG z2 = slot * 64u;
            IPA_CMD_DMA_MEM *d2 = (IPA_CMD_DMA_MEM *)(pbase + z2);
            d2->Size = 0x58u;
            d2->LocalAddr = (USHORT)(gIpa.MemOffset + kTbls[i].HOff + 0x20u);
            d2->SystemAddr = gIpa.ZeroPhys;
            GsiPushCmdTre(&gIpa.ChCmdTx, pphys + z2, IPA_CMD_DMA_SHARED_MEM, i == 3u);
            slot++;
        }
    }
    return GsiCmdCommitAndWait(&gIpa.ChCmdTx, slot);
}

static VOID IpaSubmitRxBuf(IPA_GSI_CHAN *c, ULONGLONG pool_phys, ULONG *tre_map, ULONG buf_idx) {
    ULONG tre_slot = c->TreIdx % IPA_RING_COUNT;
    GSI_TRE *t = &c->TreVirt[tre_slot];
    t->Addr = pool_phys + (ULONGLONG)buf_idx * IPA_RX_BUF_SIZE;
    t->LenOpcode = (USHORT)IPA_RX_BUF_SIZE;
    t->Reserved = 0u;
    t->Flags = TRE_FLAG_TYPE(GSI_RE_XFER) | TRE_FLAG_IEOT;
    tre_map[tre_slot] = buf_idx;
    c->TreIdx++;
}

static ULONG IpaPollChannelRx(IPA_GSI_CHAN *c, PUCHAR pool_virt, ULONGLONG pool_phys,
                              ULONG *tre_map, BOOLEAN is_modem_rx) {
    ULONG rp = IpaRd32(gIpa.Gsi, GSI_REG_EV_CNTXT_4(c->EvId));
    ULONG hw_idx = (rp - (ULONG)c->EvPhys) / IPA_RING_ELEM_SIZE;
    if (hw_idx >= IPA_RING_COUNT || hw_idx == (c->EvIdx % IPA_RING_COUNT)) return 0u;

    ULONG idx = c->EvIdx % IPA_RING_COUNT;
    ULONG reposted = 0u;
    BOOLEAN wake_rx = FALSE;
    while (idx != hw_idx) {
        KeMemoryBarrier();
        GSI_EVENT ev = c->EvVirt[idx];
        ULONG tre_slot = ((ULONG)ev.XferPtr - (ULONG)c->TrePhys) / IPA_RING_ELEM_SIZE;
        if (tre_slot < IPA_RING_COUNT) {
            ULONG buf_idx = tre_map[tre_slot];
            ULONG len = ev.Len;
            if (is_modem_rx) {
                if (len > 0u && len <= QCOM_MODEM_MAX_IPA_RX && gIpa.RxQueue) {
                    KIRQL irql;
                    KeAcquireSpinLock(&gIpa.RxLock, &irql);
                    gIpa.RxPackets++;
                    if (gIpa.RxCount < IPA_RX_QUEUE_SLOTS) {
                        IPA_RX_QSLOT *s = &gIpa.RxQueue[gIpa.RxHead];
                        s->Length = len;
                        RtlCopyMemory(s->Data, pool_virt + (SIZE_T)buf_idx * IPA_RX_BUF_SIZE, len);
                        gIpa.RxHead = (gIpa.RxHead + 1u) % IPA_RX_QUEUE_SLOTS;
                        gIpa.RxCount++;
                        wake_rx = TRUE;
                    } else {
                        gIpa.RxDropped++;
                    }
                    KeReleaseSpinLock(&gIpa.RxLock, irql);
                }
            } else {
                gIpa.LanRxPackets++;
            }
            IpaSubmitRxBuf(c, pool_phys, tre_map, buf_idx);
            reposted++;
        }
        idx = (idx + 1u) % IPA_RING_COUNT;
    }
    GsiEvDoorbell(c, hw_idx);
    if (reposted > 0u) GsiChDoorbell(c);
    if (wake_rx) KeSetEvent(&gIpa.RxEvent, IO_NO_INCREMENT, FALSE);
    return reposted;
}

static ULONG IpaPollModemTxCompletions(VOID) {
    IPA_GSI_CHAN *c = &gIpa.ChModemTx;
    ULONG done = 0u;
    KIRQL irql;
    KeAcquireSpinLock(&gIpa.TxLock, &irql);
    ULONG rp = IpaRd32(gIpa.Gsi, GSI_REG_EV_CNTXT_4(c->EvId));
    ULONG hw_idx = (rp - (ULONG)c->EvPhys) / IPA_RING_ELEM_SIZE;
    ULONG idx = c->EvIdx % IPA_RING_COUNT;
    if (hw_idx < IPA_RING_COUNT && hw_idx != idx) {
        while (idx != hw_idx) {
            gIpa.TxCompleted++;
            if (gIpa.ModemTxInFlight > 0u) gIpa.ModemTxInFlight--;
            done++;
            idx = (idx + 1u) % IPA_RING_COUNT;
        }
        GsiEvDoorbell(c, hw_idx);
    }
    KeReleaseSpinLock(&gIpa.TxLock, irql);
    return done;
}

static VOID IpaPollThreadFn(PVOID ctx) {
    UNREFERENCED_PARAMETER(ctx);
    KeSetPriorityThread(KeGetCurrentThread(), 8);

    ULONGLONG last_active = 0ULL;
    ULONG burst_spins = 0u;
    ULONG stall_spins = 0u;
    while (!InterlockedCompareExchange(&gIpa.Stopping, 0, 0)) {
        ULONG work = 0u;
        if (gIpa.Started && gIpa.Gsi) {
            if (gIpa.Reg) {
                ULONG fatal = IpaRd32(gIpa.Reg, IPA_REG_FATAL_STTS);
                if (fatal & 0x7Fu) {
                    ULONGLONG address = IpaRd32(gIpa.Reg, IPA_REG_FATAL_ADDR) |
                        ((ULONGLONG)IpaRd32(gIpa.Reg, IPA_REG_FATAL_ADDR_MSB) << 32);
                    gIpa.LastStatus = STATUS_DEVICE_HARDWARE_ERROR;
                    gIpa.Quarantined = TRUE;
                    gIpa.DataEnabled = FALSE;
                    gIpa.Started = FALSE;

                    break;
                }
                ULONG irq_stts = IpaRd32(gIpa.Reg, IPA_REG_IRQ_STTS);
                if (irq_stts) {
                    IpaWr32(gIpa.Reg, IPA_REG_IRQ_CLR, irq_stts);
                }
            }
            (VOID)IpaPollChannelRx(&gIpa.ChLanRx, gIpa.LanRxPoolVirt, gIpa.LanRxPoolPhys, gIpa.LanRxBufForTre, FALSE);
            if (gIpa.DataEnabled) {
                work += IpaPollModemTxCompletions();
                work += IpaPollChannelRx(&gIpa.ChModemRx, gIpa.ModemRxPoolVirt, gIpa.ModemRxPoolPhys, gIpa.ModemRxBufForTre, TRUE);
            }
        }

        if (work > 0u) {
            last_active = KeQueryInterruptTime();
            stall_spins = 0u;
            burst_spins++;
            if ((burst_spins & 31u) == 0u) {
                IpaSleepMs(1);
            }
            continue;
        }

        burst_spins = 0u;
        if (gIpa.DataEnabled && last_active != 0ULL) {
            ULONGLONG now = KeQueryInterruptTime();

            if (now >= last_active && (now - last_active) < 40000ULL) {
                KeStallExecutionProcessor(50);
                stall_spins++;
                if ((stall_spins & 7u) == 0u) {
                    LARGE_INTEGER zero = { .QuadPart = 0 };
                    KeDelayExecutionThread(KernelMode, FALSE, &zero);
                }
                continue;
            }
        }
        stall_spins = 0u;

        LARGE_INTEGER timeout;
        timeout.QuadPart = gIpa.DataEnabled ? -10000LL : -200000LL;
        KeWaitForSingleObject(&gIpa.WakeEvent, Executive, KernelMode, FALSE, &timeout);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

VOID QcomIpaSetDevice(WDFDEVICE device) {
    gIpa.Device = device;
}

VOID QcomIpaGetStatus(QCOM_MODEM_IPA_STATUS *out) {
    out->Started = gIpa.Started ? 1u : 0u;
    out->DataEnabled = gIpa.DataEnabled ? 1u : 0u;
    out->NtStatus = (dm_i32)gIpa.LastStatus;
    out->MemOffset = gIpa.MemOffset;
}

NTSTATUS QcomIpaStart(QCOM_MODEM_IPA_STATUS *status_out) {
    IpaEnsureLocks();
    if (gIpa.Quarantined) {
        gIpa.LastStatus = STATUS_DEVICE_HARDWARE_ERROR;
        QcomIpaGetStatus(status_out);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        gIpa.LastStatus = STATUS_INVALID_LEVEL;
        QcomIpaGetStatus(status_out);
        return STATUS_INVALID_LEVEL;
    }
    if (gIpa.Started) {
        QcomIpaGetStatus(status_out);
        return STATUS_SUCCESS;
    }
    if (InterlockedCompareExchange(&gIpa.Busy, 1, 0) != 0) {
        QcomIpaGetStatus(status_out);
        return STATUS_DEVICE_BUSY;
    }

    NTSTATUS st = STATUS_SUCCESS;
    st = QcomModemValidateMemory();
    if (!NT_SUCCESS(st)) goto fail;
    st = QcomModemTransportStart();
    if (!NT_SUCCESS(st)) goto fail;
    st = IpaAllocateBuffers();
    if (!NT_SUCCESS(st)) goto fail;
    st = QcomModemSmemAllocItem(QCOM_IPA_SMEM_ITEM, QCOM_IPA_SMEM_SIZE, &gIpa.Smem497Phys);
    if (!NT_SUCCESS(st)) goto fail;
    ULONGLONG smem_page = gIpa.Smem497Phys & ~0xFFFULL;
    ULONG smem_bytes = (ULONG)((gIpa.Smem497Phys - smem_page + QCOM_IPA_SMEM_SIZE + 0xFFFu) & ~0xFFFu);
    if (!IpaDmaMapRange(&gIpa.DmaMap, smem_page, smem_bytes) ||
        !IpaDmaMapRange(&gIpa.DmaMap, QCOM_IPA_GSI_MEM_PHYS, QCOM_IPA_GSI_MEM_SIZE) ||
        !IpaDmaMapRange(&gIpa.DmaMap, QCOM_IPA_MODEM_IMEM_PHYS, QCOM_IPA_MODEM_IMEM_SIZE)) {
        st = STATUS_INSUFFICIENT_RESOURCES;
        goto fail;
    }
    st = EnsureIpaSmmuMapped();
    if (!NT_SUCCESS(st)) goto fail;
    st = QcomPasVoteIpaPower(TRUE, &gIpa.Ip0Vote);
    if (!NT_SUCCESS(st)) goto fail;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)QCOM_IPA_REG_PHYS;
    gIpa.Reg = (PUCHAR)MmMapIoSpaceEx(pa, QCOM_IPA_REG_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)QCOM_IPA_MEM_PHYS;
    gIpa.Sram = (PUCHAR)MmMapIoSpaceEx(pa, QCOM_IPA_MEM_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);
    pa.QuadPart = (LONGLONG)QCOM_IPA_GSI_PHYS;
    gIpa.Gsi = (PUCHAR)MmMapIoSpaceEx(pa, QCOM_IPA_GSI_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!gIpa.Reg || !gIpa.Sram || !gIpa.Gsi) {
        st = STATUS_INSUFFICIENT_RESOURCES;
        goto fail;
    }
    IpaConfigureHardware();
    IpaWr32(gIpa.Reg, IPA_REG_IRQ_EN, 0u);
    IpaWr32(gIpa.Reg, IPA_REG_IRQ_CLR, 0xFFFFFFFFu);
    QCOM_MODEM_BOOT_REPLY pas_rep;
    st = QcomPasBootIpaFws(&pas_rep);
    if (!NT_SUCCESS(st)) goto fail;
    BOOLEAN gsi_en = FALSE;
    for (ULONG w = 0; w < 250u; w++) {
        if ((IpaRd32(gIpa.Gsi, GSI_REG_STATUS) & 1u) != 0u) {
            gsi_en = TRUE;
            break;
        }
        IpaSleepMs(2);
    }
    if (!gsi_en) {
        st = STATUS_IO_TIMEOUT;
        goto fail;
    }
    IpaWr32(gIpa.Gsi, GSI_REG_INTSET, 1u);
    IpaWr32(gIpa.Gsi, GSI_REG_TYPE_IRQ_MSK, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_SRC_CH_IRQ_MSK, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_SRC_EV_IRQ_MSK, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_SRC_IEOB_IRQ_MSK, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_INTER_EE_CH_IRQ_MSK, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_INTER_EE_EV_IRQ_MSK, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_GLOB_IRQ_EN, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_GSI_IRQ_EN, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_ERROR_LOG, 0u);
    IpaWr32(gIpa.Gsi, GSI_REG_ERROR_LOG_CLR, 0xFFFFFFFFu);
    st = GsiSetupChannel(&gIpa.ChCmdTx, IPA_CH_AP_CMD_TX, IPA_EV_AP_CMD_TX, IPA_EP_AP_CMD_TX, 20u, TRUE, TRUE);
    if (!NT_SUCCESS(st)) goto fail;
    st = GsiSetupChannel(&gIpa.ChLanRx, IPA_CH_AP_LAN_RX, IPA_EV_AP_LAN_RX, IPA_EP_AP_LAN_RX, 9u, FALSE, FALSE);
    if (!NT_SUCCESS(st)) goto fail;
    st = GsiSetupChannel(&gIpa.ChModemTx, IPA_CH_AP_MODEM_TX, IPA_EV_AP_MODEM_TX, IPA_EP_AP_MODEM_TX, 25u, TRUE, FALSE);
    if (!NT_SUCCESS(st)) goto fail;
    st = GsiSetupChannel(&gIpa.ChModemRx, IPA_CH_AP_MODEM_RX, IPA_EV_AP_MODEM_RX, IPA_EP_AP_MODEM_RX, 9u, FALSE, FALSE);
    if (!NT_SUCCESS(st)) goto fail;
    IpaProgramEndpoints();
    st = GsiChCmdWait(IPA_CH_AP_CMD_TX, GSI_OP_START, GSI_STATE_STARTED);
    if (!NT_SUCCESS(st)) goto fail;
    st = IpaMemAndTablesSetup();
    if (!NT_SUCCESS(st)) goto fail;
    st = GsiChCmdWait(IPA_CH_AP_LAN_RX, GSI_OP_START, GSI_STATE_STARTED);
    if (!NT_SUCCESS(st)) goto fail;
    for (ULONG i = 0; i < IPA_LAN_RX_BUFS; i++) {
        IpaSubmitRxBuf(&gIpa.ChLanRx, gIpa.LanRxPoolPhys, gIpa.LanRxBufForTre, i);
    }
    GsiChDoorbell(&gIpa.ChLanRx);

    IpaWr32(gIpa.Reg, IPA_REG_ROUTE,
            IPA_EP_AP_LAN_RX | (IPA_EP_AP_LAN_RX << 8) | (1u << 26) | (1u << 27));
    InterlockedExchange(&gIpa.Stopping, 0);
    HANDLE th = NULL;
    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, IpaPollThreadFn, NULL);
    if (!NT_SUCCESS(st)) goto fail;
    ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&gIpa.PollThread, NULL);
    ZwClose(th);

    gIpa.Started = TRUE;
    gIpa.LastStatus = STATUS_SUCCESS;
    InterlockedExchange(&gIpa.Busy, 0);
    QcomIpaGetStatus(status_out);
    return STATUS_SUCCESS;

fail:

    gIpa.Quarantined = TRUE;
    gIpa.LastStatus = st;
    (VOID)QcomIpaStop();
    InterlockedExchange(&gIpa.Busy, 0);
    QcomIpaGetStatus(status_out);
    return st;
}

NTSTATUS QcomIpaEnableData(QCOM_MODEM_IPA_STATUS *status_out) {
    IpaEnsureLocks();
    if (!gIpa.Started) {
        gIpa.LastStatus = STATUS_DEVICE_NOT_READY;
        QcomIpaGetStatus(status_out);
        return STATUS_DEVICE_NOT_READY;
    }
    if (gIpa.DataEnabled) {
        QcomIpaGetStatus(status_out);
        return STATUS_SUCCESS;
    }
    NTSTATUS st = GsiChCmdWait(IPA_CH_AP_MODEM_TX, GSI_OP_START, GSI_STATE_STARTED);
    if (!NT_SUCCESS(st)) {
        gIpa.LastStatus = st;
        QcomIpaGetStatus(status_out);
        return st;
    }
    st = GsiChCmdWait(IPA_CH_AP_MODEM_RX, GSI_OP_START, GSI_STATE_STARTED);
    if (!NT_SUCCESS(st)) {
        gIpa.LastStatus = st;
        QcomIpaGetStatus(status_out);
        return st;
    }

    for (ULONG i = 0; i < IPA_MODEM_RX_BUFS; i++) {
        IpaSubmitRxBuf(&gIpa.ChModemRx, gIpa.ModemRxPoolPhys, gIpa.ModemRxBufForTre, i);
    }
    GsiChDoorbell(&gIpa.ChModemRx);

    gIpa.DataEnabled = TRUE;
    gIpa.LastStatus = STATUS_SUCCESS;
    KeSetEvent(&gIpa.WakeEvent, IO_NO_INCREMENT, FALSE);
    QcomIpaGetStatus(status_out);
    return STATUS_SUCCESS;
}

NTSTATUS QcomIpaTx(const UCHAR *data, ULONG len) {
    if (!gIpa.Started || !gIpa.DataEnabled || !gIpa.ModemTxPoolVirt) return STATUS_DEVICE_NOT_READY;
    if (!data || len == 0u || len > IPA_TX_BUF_SIZE) return STATUS_INVALID_PARAMETER;

    IpaPollModemTxCompletions();

    KIRQL irql;
    KeAcquireSpinLock(&gIpa.TxLock, &irql);
    if (gIpa.ModemTxInFlight >= IPA_MODEM_TX_BUFS) {
        KeReleaseSpinLock(&gIpa.TxLock, irql);
        return STATUS_DEVICE_BUSY;
    }
    ULONG buf_idx = gIpa.ModemTxNextBuf % IPA_MODEM_TX_BUFS;
    gIpa.ModemTxNextBuf++;
    gIpa.ModemTxInFlight++;

    PUCHAR dst = gIpa.ModemTxPoolVirt + (SIZE_T)buf_idx * IPA_TX_BUF_SIZE;
    RtlCopyMemory(dst, data, len);
    KeMemoryBarrier();

    IPA_GSI_CHAN *c = &gIpa.ChModemTx;
    GSI_TRE *t = &c->TreVirt[c->TreIdx % IPA_RING_COUNT];
    t->Addr = gIpa.ModemTxPoolPhys + (ULONGLONG)buf_idx * IPA_TX_BUF_SIZE;
    t->LenOpcode = (USHORT)len;
    t->Reserved = 0u;
    t->Flags = TRE_FLAG_TYPE(GSI_RE_XFER) | TRE_FLAG_IEOT;
    c->TreIdx++;
    gIpa.TxPackets++;
    GsiChDoorbell(c);
    KeReleaseSpinLock(&gIpa.TxLock, irql);

    KeSetEvent(&gIpa.WakeEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS QcomIpaRx(ULONG timeout_ms, QCOM_MODEM_IPA_RX_REP *rep) {
    if (!gIpa.Started || !gIpa.DataEnabled || !gIpa.RxQueue) return STATUS_DEVICE_NOT_READY;
    if (timeout_ms > 5000u) timeout_ms = 5000u;

    for (ULONG pass = 0; pass < 2u; pass++) {
        KIRQL irql;
        KeAcquireSpinLock(&gIpa.RxLock, &irql);
        if (gIpa.RxCount > 0u) {
            IPA_RX_QSLOT *s = &gIpa.RxQueue[gIpa.RxTail];
            rep->Bytes = s->Length;
            RtlCopyMemory(rep->Data, s->Data, s->Length);
            gIpa.RxTail = (gIpa.RxTail + 1u) % IPA_RX_QUEUE_SLOTS;
            gIpa.RxCount--;
            rep->Remaining = gIpa.RxCount;
            rep->RxPackets = gIpa.RxPackets;
            rep->RxDropped = gIpa.RxDropped;
            KeReleaseSpinLock(&gIpa.RxLock, irql);
            return STATUS_SUCCESS;
        }
        KeReleaseSpinLock(&gIpa.RxLock, irql);
        if (pass == 0u && timeout_ms > 0u) {
            KeSetEvent(&gIpa.WakeEvent, IO_NO_INCREMENT, FALSE);
            LARGE_INTEGER to;
            to.QuadPart = -(LONGLONG)timeout_ms * 10000LL;
            NTSTATUS wst = KeWaitForSingleObject(&gIpa.RxEvent, Executive, KernelMode, FALSE, &to);
            if (wst == STATUS_TIMEOUT) return STATUS_IO_TIMEOUT;
        }
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS IpaQuiesceChannel(IPA_GSI_CHAN *channel) {
    if (channel->ChannelOwned) {
        ULONG state = GsiChState(channel->ChId);
        if (!IpaDmaStateQuiescent(state)) {
            if (state != GSI_STATE_STARTED && state != 4u) return STATUS_DEVICE_HARDWARE_ERROR;
            NTSTATUS status = STATUS_IO_TIMEOUT;
            for (ULONG i = 0; i < 10u; i++) {
                status = GsiChCmdWait(channel->ChId, GSI_OP_STOP, GSI_STATE_STOPPED);
                if (NT_SUCCESS(status)) break;
                state = GsiChState(channel->ChId);
                if (state != GSI_STATE_STARTED && state != 4u) break;
            }
            if (!NT_SUCCESS(status)) return status;
        }
        state = GsiChState(channel->ChId);
        if (!IpaDmaStateQuiescent(state)) return STATUS_DEVICE_HARDWARE_ERROR;
        if (state != GSI_STATE_NOT_ALLOC) {
            IpaSleepMs(2);
            NTSTATUS status = GsiChCmdWait(channel->ChId, GSI_OP_RESET, GSI_STATE_ALLOC);
            if (!NT_SUCCESS(status)) return status;
            status = GsiChCmdWait(channel->ChId, GSI_OP_DEALLOC, GSI_STATE_NOT_ALLOC);
            if (!NT_SUCCESS(status)) return status;
        }
        channel->ChannelOwned = FALSE;
    }
    if (channel->EventOwned) {
        ULONG state = GsiEvState(channel->EvId);
        if (state != GSI_STATE_NOT_ALLOC) {
            if (state != GSI_STATE_ALLOC) return STATUS_DEVICE_HARDWARE_ERROR;
            NTSTATUS status = GsiEvCmdWait(channel->EvId, GSI_OP_RESET, GSI_STATE_ALLOC);
            if (!NT_SUCCESS(status)) return status;
            status = GsiEvCmdWait(channel->EvId, GSI_OP_DEALLOC, GSI_STATE_NOT_ALLOC);
            if (!NT_SUCCESS(status)) return status;
        }
        channel->EventOwned = FALSE;
    }
    return STATUS_SUCCESS;
}

NTSTATUS QcomIpaStop(VOID) {
    if (!gIpa.DmaMap.tables && !gIpa.Started && !gIpa.PollThread &&
        !gIpa.Reg && !gIpa.Sram && !gIpa.Gsi && !gIpa.RxQueue) return STATUS_SUCCESS;
    InterlockedExchange(&gIpa.Stopping, 1);
    if (gIpa.LockInit) {
        KeSetEvent(&gIpa.WakeEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&gIpa.RxEvent, IO_NO_INCREMENT, FALSE);
    }
    if (gIpa.PollThread) {
        KeWaitForSingleObject(gIpa.PollThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(gIpa.PollThread);
        gIpa.PollThread = NULL;
    }
    gIpa.DataEnabled = FALSE;
    gIpa.Started = FALSE;

    if (gIpa.Gsi) {
        IPA_GSI_CHAN *channels[] = { &gIpa.ChModemRx, &gIpa.ChModemTx, &gIpa.ChLanRx, &gIpa.ChCmdTx };
        for (ULONG i = 0; i < RTL_NUMBER_OF(channels); i++) {
            NTSTATUS status = IpaQuiesceChannel(channels[i]);
            if (!NT_SUCCESS(status)) {

                gIpa.Quarantined = TRUE;
                gIpa.LastStatus = status;
                return status;
            }
        }
    }
    if (gIpa.SmmuDomain) {
        NTSTATUS status = QcomSmmuDomain(' API', gIpa.SmmuDomain, QCOM_SMMU_RELEASE, 0);
        if (!NT_SUCCESS(status)) {
            gIpa.Quarantined = TRUE;
            gIpa.LastStatus = status;
            return status;
        }
        gIpa.SmmuDomain = 0;
    }
    gIpa.SmmuReady = 0;
    if (gIpa.Gsi) {
        MmUnmapIoSpace(gIpa.Gsi, QCOM_IPA_GSI_SIZE);
        gIpa.Gsi = NULL;
    }
    if (gIpa.Sram) { MmUnmapIoSpace(gIpa.Sram, QCOM_IPA_MEM_SIZE); gIpa.Sram = NULL; }
    if (gIpa.Reg)  { MmUnmapIoSpace(gIpa.Reg, QCOM_IPA_REG_SIZE); gIpa.Reg = NULL; }

    IpaFreeDma((PUCHAR *)&gIpa.ChCmdTx.TreVirt, IPA_RING_BYTES);
    IpaFreeDma((PUCHAR *)&gIpa.ChCmdTx.EvVirt, IPA_RING_BYTES);
    IpaFreeDma((PUCHAR *)&gIpa.ChLanRx.TreVirt, IPA_RING_BYTES);
    IpaFreeDma((PUCHAR *)&gIpa.ChLanRx.EvVirt, IPA_RING_BYTES);
    IpaFreeDma((PUCHAR *)&gIpa.ChModemTx.TreVirt, IPA_RING_BYTES);
    IpaFreeDma((PUCHAR *)&gIpa.ChModemTx.EvVirt, IPA_RING_BYTES);
    IpaFreeDma((PUCHAR *)&gIpa.ChModemRx.TreVirt, IPA_RING_BYTES);
    IpaFreeDma((PUCHAR *)&gIpa.ChModemRx.EvVirt, IPA_RING_BYTES);
    IpaFreeDma(&gIpa.ZeroVirt, PAGE_SIZE);
    IpaFreeDma(&gIpa.TableVirt, PAGE_SIZE);
    IpaFreeDma(&gIpa.CmdPayloadVirt, PAGE_SIZE);
    IpaFreeDma(&gIpa.LanRxPoolVirt, IPA_LAN_RX_BUFS * IPA_RX_BUF_SIZE);
    IpaFreeDma(&gIpa.ModemRxPoolVirt, IPA_MODEM_RX_BUFS * IPA_RX_BUF_SIZE);
    IpaFreeDma(&gIpa.ModemTxPoolVirt, IPA_MODEM_TX_BUFS * IPA_TX_BUF_SIZE);
    if (gIpa.RxQueue) { ExFreePoolWithTag(gIpa.RxQueue, 'IpaD'); gIpa.RxQueue = NULL; }
    if (gIpa.DmaMap.tables) {
        MmFreeContiguousMemorySpecifyCache(gIpa.DmaMap.tables, IPA_DMA_TABLE_PAGES * PAGE_SIZE, MmNonCached);
        RtlZeroMemory(&gIpa.DmaMap, sizeof(gIpa.DmaMap));
    }

    gIpa.Quarantined = TRUE;
    return STATUS_SUCCESS;
}
