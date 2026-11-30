#include "modem.h"

#define MODEM_QRTR_RX_SLOTS         64u
#define MODEM_CLIENT_QRTR_RX_SLOTS  16u
#define MODEM_AT_RX_SLOTS           16u
#define MODEM_GLINK_INTENT_SLOTS    64u
#define MODEM_IPCRTR_INTENT_SIZE    QCOM_MODEM_MAX_QRTR_PKT
#define MODEM_DS_INTENT_SIZE        QCOM_MODEM_MAX_AT_BYTES

#define QRTR_PROTO_VER_1            1u
#define QRTR_PROTO_VER_2            3u
#define QRTR_TYPE_DATA              1u
#define QRTR_TYPE_HELLO             2u
#define QRTR_TYPE_BYE               3u
#define QRTR_TYPE_NEW_SERVER        4u
#define QRTR_TYPE_DEL_SERVER        5u
#define QRTR_TYPE_RESUME_TX         7u
#define QRTR_PORT_CTRL              0xFFFFFFFEu
#define QRTR_LOCAL_NODE             1u
#define QRTR_PORT_QMI_CLIENT        0x4020u

typedef struct {
    ULONG Length;
    UCHAR Data[QCOM_MODEM_MAX_QRTR_PKT];
} QRTR_RX_SLOT;

typedef struct {
    ULONG Length;
    UCHAR Data[QCOM_MODEM_MAX_AT_BYTES];
} AT_RX_SLOT;

typedef struct {
    ULONG Cid;
    const CHAR *Name;
    ULONG MaxIntentSize;
    BOOLEAN Opening;
    BOOLEAN Acked;
    BOOLEAN IntentsAdvertised;
    BOOLEAN Requested;
    ULONG Rcid;
    ULONG RemoteCount;
    ULONG RemoteIid[MODEM_GLINK_INTENT_SLOTS];
    ULONG RemoteSize[MODEM_GLINK_INTENT_SLOTS];
    BOOLEAN RemoteFree[MODEM_GLINK_INTENT_SLOTS];
    ULONG LocalIid;
     
    ULONG ReasmLiid;
    ULONG ReasmLen;
    ULONG ReasmExpected;
    PUCHAR ReasmBuf;
} GLINK_CHAN;

static struct {
    KSPIN_LOCK TxLock;
    KSPIN_LOCK RxLock;
    KSPIN_LOCK StateLock;
    BOOLEAN Initialized;
    volatile LONG Stopping;
    KEVENT WakeEvent;
    KEVENT QrtrRxEvent;
    KEVENT ClientQrtrRxEvent;
    KEVENT AtRxEvent;
    PKTHREAD Thread;

    PUCHAR Smem;
    PUCHAR Mutex;
    PUCHAR Ipcc;
    ULONG Partition;
    ULONG PartitionSize;
    ULONG Cacheline;
    ULONG GlobalPartition;
    ULONG GlobalPartitionSize;
    ULONG GlobalCacheline;
    PUCHAR Smp2pIn;
    ULONG Smp2pInSize;
    PUCHAR Smp2pOut;
    PUCHAR Desc;
    PUCHAR TxFifo;
    ULONG TxLength;
    PUCHAR RxFifo;
    ULONG RxLength;

    BOOLEAN VersionSent;
    BOOLEAN VersionReady;
    BOOLEAN QrtrHelloSent;
    NTSTATUS LinkStatus;

    ULONG Smp2pInValid;
    ULONG Smp2pInEntries;
    ULONG Smp2pSlaveBits;
    ULONG Smp2pIpaBits;
    ULONG Smp2pOutBits;
    CHAR CrashReason[QCOM_MODEM_CRASH_REASON_MAX];

    GLINK_CHAN Ipcrtr;
    GLINK_CHAN Ds;

    ULONG QrtrTxPackets;
    ULONG QrtrRxPackets;
    ULONG QrtrRxDropped;
    ULONG QrtrRxHead;
    ULONG QrtrRxTail;
    ULONG QrtrRxCount;
    QRTR_RX_SLOT *QrtrRxRing;

    ULONG ClientQrtrRxHead;
    ULONG ClientQrtrRxTail;
    ULONG ClientQrtrRxCount;
    QRTR_RX_SLOT *ClientQrtrRxRing;

    ULONG AtTxPackets;
    ULONG AtRxPackets;
    ULONG AtRxHead;
    ULONG AtRxTail;
    ULONG AtRxCount;
    AT_RX_SLOT *AtRxRing;

    ULONG ServerCount;
    QCOM_MODEM_QRTR_SERVER Servers[QCOM_MODEM_MAX_QRTR_SERVERS];
} gModem;

static __forceinline ULONG Rd32(PUCHAR base, ULONG offset) {
    return READ_REGISTER_ULONG((volatile ULONG *)(base + offset));
}
static __forceinline VOID Wr32(PUCHAR base, ULONG offset, ULONG value) {
    WRITE_REGISTER_ULONG((volatile ULONG *)(base + offset), value);
}
static __forceinline USHORT Rd16(PUCHAR base, ULONG offset) {
    return READ_REGISTER_USHORT((volatile USHORT *)(base + offset));
}
static __forceinline VOID Wr16(PUCHAR base, ULONG offset, USHORT value) {
    WRITE_REGISTER_USHORT((volatile USHORT *)(base + offset), value);
}

static VOID KickIpcc(ULONG signal) {
    KeMemoryBarrier();
    if (gModem.Ipcc) {
        Wr32(gModem.Ipcc, QCOM_IPCC_SEND_ID, (QCOM_IPCC_CLIENT_MPSS << 16) | signal);
    }
}

static BOOLEAN SmemLock(VOID) {
    if (!gModem.Mutex) return FALSE;
    for (ULONG retry = 0; retry < 100000u; retry++) {
        Wr32(gModem.Mutex, 0, 1u);
        KeMemoryBarrier();
        if (Rd32(gModem.Mutex, 0) == 1u) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static VOID SmemUnlock(VOID) {
    KeMemoryBarrier();
    if (gModem.Mutex) Wr32(gModem.Mutex, 0, 0u);
}

static PUCHAR SmemFindIn(ULONG part_off, ULONG part_size, ULONG cacheline, ULONG wanted, ULONG *size_out) {
    if (!gModem.Smem || !part_off || part_size < 32u) return NULL;
    ULONG free_off = Rd32(gModem.Smem, part_off + 12u);
    if (free_off < 32u || free_off > part_size) return NULL;
    ULONG cursor = 32u;
    while (cursor + 16u <= free_off && cursor + 16u <= part_size) {
        ULONG base = part_off + cursor;
        ULONG item_size = Rd32(gModem.Smem, base + 4u);
        USHORT pad_data = Rd16(gModem.Smem, base + 8u);
        USHORT pad_hdr = Rd16(gModem.Smem, base + 10u);
        if (Rd16(gModem.Smem, base) != QCOM_SMEM_CANARY) break;
        if (item_size < pad_data || cursor + 16u + pad_hdr + item_size > part_size) break;
        if (Rd16(gModem.Smem, base + 2u) == wanted) {
            if (size_out) *size_out = item_size - pad_data;
            return gModem.Smem + base + 16u + pad_hdr;
        }
        cursor += 16u + pad_hdr + item_size;
    }
     
    ULONG cached = Rd32(gModem.Smem, part_off + 16u);
    if (cached < free_off || cached > part_size || !cacheline) return NULL;
    ULONG hdr_sz = (16u + cacheline - 1u) & ~(cacheline - 1u);
    if (hdr_sz > part_size) return NULL;
    for (ULONG at = part_size - hdr_sz; at > cached; ) {
        ULONG base = part_off + at;
        ULONG item_size = Rd32(gModem.Smem, base + 4u);
        USHORT pad_data = Rd16(gModem.Smem, base + 8u);
        if (Rd16(gModem.Smem, base) != QCOM_SMEM_CANARY || pad_data > item_size || item_size > at - cached) break;
        if (Rd16(gModem.Smem, base + 2u) == wanted) {
            if (size_out) *size_out = item_size - pad_data;
            return gModem.Smem + base - item_size;
        }
        if (item_size > at || hdr_sz > at - item_size) break;
        at -= item_size + hdr_sz;
    }
    return NULL;
}

static PUCHAR SmemFind(ULONG wanted, ULONG *size_out) {
    return SmemFindIn(gModem.Partition, gModem.PartitionSize, gModem.Cacheline, wanted, size_out);
}

static PUCHAR SmemAlloc(ULONG item, ULONG size, ULONG *size_out) {
    PUCHAR found = NULL;
    ULONG aligned = (size + 7u) & ~7u;
    if (!SmemLock()) return NULL;
    found = SmemFind(item, size_out);
    if (!found) {
        ULONG free_off = Rd32(gModem.Smem, gModem.Partition + 12u);
        ULONG cached = Rd32(gModem.Smem, gModem.Partition + 16u);
        if (free_off >= 32u && cached <= gModem.PartitionSize && free_off <= cached &&
            cached - free_off >= 16u && aligned <= cached - free_off - 16u) {
            ULONG base = gModem.Partition + free_off;
            for (ULONG i = 0; i < aligned; i += 4u) Wr32(gModem.Smem, base + 16u + i, 0u);
            Wr16(gModem.Smem, base, QCOM_SMEM_CANARY);
            Wr16(gModem.Smem, base + 2u, (USHORT)item);
            Wr32(gModem.Smem, base + 4u, aligned);
            Wr16(gModem.Smem, base + 8u, (USHORT)(aligned - size));
            Wr16(gModem.Smem, base + 10u, 0u);
            Wr32(gModem.Smem, base + 12u, 0u);
            KeMemoryBarrier();
            Wr32(gModem.Smem, gModem.Partition + 12u, free_off + 16u + aligned);
            found = gModem.Smem + base + 16u;
            if (size_out) *size_out = size;
        }
    }
    SmemUnlock();
    return found;
}

static VOID FifoRead(ULONG offset, UCHAR *data, ULONG length) {
    for (ULONG idx = 0; idx < length; idx += 4u) {
        ULONG word = Rd32(gModem.RxFifo, ((offset + idx) % gModem.RxLength) & ~3u);
        RtlCopyMemory(data + idx, &word, min(4u, length - idx));
    }
}

static BOOLEAN GlinkSend(const UCHAR *data, ULONG length) {
    if (!gModem.Desc || !gModem.TxFifo || gModem.TxLength < 32u) return FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&gModem.TxLock, &irql);
    ULONG head = Rd32(gModem.Desc, 4u);
    ULONG tail = Rd32(gModem.Desc, 0u);
    if (head >= gModem.TxLength || tail >= gModem.TxLength) {
        KeReleaseSpinLock(&gModem.TxLock, irql);
        return FALSE;
    }
    ULONG avail = (tail <= head) ? (gModem.TxLength - head + tail) : (tail - head);
    ULONG padded = (length + 7u) & ~7u;
    if (avail < padded + 16u) {
        KeReleaseSpinLock(&gModem.TxLock, irql);
        return FALSE;
    }
    for (ULONG idx = 0; idx < padded; idx += 4u) {
        ULONG word = 0;
        if (idx < length) RtlCopyMemory(&word, data + idx, min(4u, length - idx));
        Wr32(gModem.TxFifo, (head + idx) % gModem.TxLength, word);
    }
    KeMemoryBarrier();
    Wr32(gModem.Desc, 4u, (head + padded) % gModem.TxLength);
    KickIpcc(QCOM_IPCC_SIGNAL_GLINK);
    KeReleaseSpinLock(&gModem.TxLock, irql);
    return TRUE;
}

static BOOLEAN GlinkCmd(USHORT cmd, USHORT param1, ULONG param2) {
    const ULONG msg[2] = { (ULONG)cmd | ((ULONG)param1 << 16), param2 };
    return GlinkSend((const UCHAR *)msg, sizeof(msg));
}

static VOID UpdateSmp2pAndCrashReason(VOID) {
    if (!gModem.Smem || !gModem.Partition) return;
    if (!gModem.Smp2pIn) {
        gModem.Smp2pIn = SmemFind(QCOM_MPSS_SMP2P_IN_ITEM, &gModem.Smp2pInSize);
    }
    if (gModem.Smp2pIn && gModem.Smp2pInSize >= 20u && Rd32(gModem.Smp2pIn, 0) == QCOM_SMP2P_MAGIC) {
         
        ULONG peer_ver = Rd32(gModem.Smp2pIn, 4u);
        if (gModem.Smp2pOut && (peer_ver & 0xFFu) >= 1u && (peer_ver & 0xFFu) <= 2u) {
            ULONG out_ver = Rd32(gModem.Smp2pOut, 4u);
            ULONG neg = (peer_ver & 0xFFu) | (peer_ver & out_ver & 0x100u);
            if (out_ver != neg) {
                Wr32(gModem.Smp2pOut, 4u, neg);
                KickIpcc(QCOM_IPCC_SIGNAL_SMP2P);
            }
            ULONG out_flags = Rd32(gModem.Smp2pOut, 16u);
            ULONG ack = (Rd32(gModem.Smp2pIn, 16u) & 1u) << 1;
            if ((out_flags & 2u) != ack && (peer_ver & 0x100u)) {
                Wr32(gModem.Smp2pOut, 16u, (out_flags & ~2u) | ack);
                KickIpcc(QCOM_IPCC_SIGNAL_SMP2P);
            }
        }

        USHORT valid_entries = Rd16(gModem.Smp2pIn, 14u);
        USHORT total_entries = Rd16(gModem.Smp2pIn, 12u);
        if (valid_entries > total_entries) valid_entries = total_entries;
        if (valid_entries > 16u) valid_entries = 16u;
        gModem.Smp2pInValid = 1u;
        gModem.Smp2pInEntries = valid_entries;

        for (USHORT i = 0; i < valid_entries; i++) {
            ULONG off = 20u + (ULONG)i * 20u;
            if (off + 20u > gModem.Smp2pInSize) break;
            CHAR name[17];
            for (ULONG c = 0; c < 16u; c += 4u) {
                ULONG w = Rd32(gModem.Smp2pIn, off + c);
                RtlCopyMemory(name + c, &w, 4u);
            }
            name[16] = 0;
            ULONG val = Rd32(gModem.Smp2pIn, off + 16u);
            if (strcmp(name, "slave-kernel") == 0) {
                gModem.Smp2pSlaveBits = val;
            } else if (strcmp(name, "ipa") == 0) {
                gModem.Smp2pIpaBits = val;
                 
                if ((val & 1u) != 0u && gModem.Smp2pOut && Rd16(gModem.Smp2pOut, 14u) >= 2u) {
                    if ((Rd32(gModem.Smp2pOut, 56u) & 3u) != 3u) {
                        Wr32(gModem.Smp2pOut, 56u, 3u);
                        gModem.Smp2pOutBits = 3u;
                        KickIpcc(QCOM_IPCC_SIGNAL_SMP2P);
                    }
                }
            }
        }
    }

    ULONG crash_sz = 0;
    PUCHAR crash = SmemFind(QCOM_MPSS_CRASH_SMEM_ITEM, &crash_sz);
    if (!crash && gModem.GlobalPartition) {
        crash = SmemFindIn(gModem.GlobalPartition, gModem.GlobalPartitionSize, gModem.GlobalCacheline,
                           QCOM_MPSS_CRASH_SMEM_ITEM, &crash_sz);
    }
    if (crash && crash_sz > 0) {
        ULONG copy_n = min(crash_sz, QCOM_MODEM_CRASH_REASON_MAX - 1u);
        KIRQL irql;
        KeAcquireSpinLock(&gModem.StateLock, &irql);
        for (ULONG i = 0; i < copy_n; i++) {
            UCHAR ch = READ_REGISTER_UCHAR(crash + i);
            gModem.CrashReason[i] = (ch >= 0x20u && ch < 0x7Fu) ? (CHAR)ch : (ch == 0 ? '\0' : ' ');
            if (ch == 0) break;
        }
        gModem.CrashReason[copy_n] = '\0';
        KeReleaseSpinLock(&gModem.StateLock, irql);
    }
}

static VOID QrtrRecordServer(ULONG service, ULONG instance, ULONG node, ULONG port, BOOLEAN add) {
    KIRQL irql;
    KeAcquireSpinLock(&gModem.StateLock, &irql);
    if (add) {
        for (ULONG i = 0; i < gModem.ServerCount; i++) {
            if (gModem.Servers[i].Service == service &&
                gModem.Servers[i].Instance == instance &&
                gModem.Servers[i].Node == node &&
                gModem.Servers[i].Port == port) {
                KeReleaseSpinLock(&gModem.StateLock, irql);
                return;
            }
        }
        if (gModem.ServerCount < QCOM_MODEM_MAX_QRTR_SERVERS) {
            QCOM_MODEM_QRTR_SERVER *s = &gModem.Servers[gModem.ServerCount++];
            s->Service = service;
            s->Instance = instance;
            s->Node = node;
            s->Port = port;
        }
    } else {
        for (ULONG i = 0; i < gModem.ServerCount; i++) {
            if (gModem.Servers[i].Service == service &&
                gModem.Servers[i].Node == node &&
                gModem.Servers[i].Port == port) {
                gModem.ServerCount--;
                gModem.Servers[i] = gModem.Servers[gModem.ServerCount];
                break;
            }
        }
    }
    KeReleaseSpinLock(&gModem.StateLock, irql);
}

static VOID QrtrClearNodeServers(ULONG node) {
    KIRQL irql;
    KeAcquireSpinLock(&gModem.StateLock, &irql);
    ULONG dst = 0;
    for (ULONG i = 0; i < gModem.ServerCount; i++) {
        if (gModem.Servers[i].Node != node) {
            gModem.Servers[dst++] = gModem.Servers[i];
        }
    }
    gModem.ServerCount = dst;
    KeReleaseSpinLock(&gModem.StateLock, irql);
}

static NTSTATUS GlinkChanSend(GLINK_CHAN *ch, const UCHAR *data, ULONG len) {
    if (!gModem.VersionReady || !ch->Acked || !ch->Rcid) return STATUS_DEVICE_NOT_READY;
    if (len == 0 || len > ch->MaxIntentSize) return STATUS_INVALID_PARAMETER;

    ULONG chosen = MODEM_GLINK_INTENT_SLOTS;
    ULONG best_sz = MAXULONG;
    KIRQL irql;
    KeAcquireSpinLock(&gModem.StateLock, &irql);
    for (ULONG i = 0; i < ch->RemoteCount; i++) {
        if (ch->RemoteFree[i] && ch->RemoteSize[i] >= len && ch->RemoteSize[i] < best_sz) {
            best_sz = ch->RemoteSize[i];
            chosen = i;
        }
    }
    if (chosen < MODEM_GLINK_INTENT_SLOTS) {
        ch->RemoteFree[chosen] = FALSE;
    }
    ULONG riid = (chosen < MODEM_GLINK_INTENT_SLOTS) ? ch->RemoteIid[chosen] : 0u;
    BOOLEAN need_req = (chosen == MODEM_GLINK_INTENT_SLOTS && !ch->Requested);
    if (need_req) ch->Requested = TRUE;
    KeReleaseSpinLock(&gModem.StateLock, irql);

    if (chosen == MODEM_GLINK_INTENT_SLOTS) {
        if (need_req) GlinkCmd(GLINK_CMD_RX_INTENT_REQ, (USHORT)ch->Cid, len);
        return STATUS_DEVICE_BUSY;
    }

    const ULONG max_chunk = 2048u;
    UCHAR frame_buf[16u + 2048u];
    ULONG sent = 0;
    while (sent < len) {
        ULONG chunk = min(len - sent, max_chunk);
        ULONG remain = len - sent - chunk;
        USHORT cmd = (sent == 0) ? GLINK_CMD_TX_DATA : GLINK_CMD_TX_DATA_CONT;
        ULONG hdr[4] = { (ULONG)cmd | (ch->Cid << 16), riid, chunk, remain };
        RtlCopyMemory(frame_buf, hdr, 16u);
        RtlCopyMemory(frame_buf + 16u, data + sent, chunk);
        BOOLEAN ok = FALSE;
        for (ULONG tries = 0; tries < 200u && !ok; tries++) {
            ok = GlinkSend(frame_buf, 16u + chunk);
            if (!ok) KeStallExecutionProcessor(50);
        }
        if (!ok) {
            KeAcquireSpinLock(&gModem.StateLock, &irql);
            if (chosen < ch->RemoteCount && ch->RemoteIid[chosen] == riid) {
                ch->RemoteFree[chosen] = TRUE;
            }
            KeReleaseSpinLock(&gModem.StateLock, irql);
            return STATUS_DEVICE_BUSY;
        }
        sent += chunk;
    }
    return STATUS_SUCCESS;
}

static VOID SendQrtrHello(ULONG dst_node) {
    UCHAR hello[52];
    RtlZeroMemory(hello, sizeof(hello));
    ULONG *h = (ULONG *)hello;
    h[0] = QRTR_PROTO_VER_1;
    h[1] = QRTR_TYPE_HELLO;
    h[2] = QRTR_LOCAL_NODE;
    h[3] = QRTR_PORT_CTRL;
    h[4] = 0u;
    h[5] = 20u;
    h[6] = dst_node;
    h[7] = QRTR_PORT_CTRL;
    h[8] = QRTR_TYPE_HELLO;
    if (NT_SUCCESS(GlinkChanSend(&gModem.Ipcrtr, hello, sizeof(hello)))) {
        KIRQL irql;
        KeAcquireSpinLock(&gModem.RxLock, &irql);
        gModem.QrtrTxPackets++;
        KeReleaseSpinLock(&gModem.RxLock, irql);
        gModem.QrtrHelloSent = TRUE;
    }
}

static VOID InspectAndEnqueueQrtr(const UCHAR *pkt, ULONG len) {
     
    ULONG type = 0, src_node = 0, src_port = 0, dst_port = 0, confirm_rx = 0, payload_len = 0;
    const UCHAR *body = NULL;
    if (len >= 32u && *(const ULONG UNALIGNED *)(pkt + 0) == QRTR_PROTO_VER_1) {
        type = *(const ULONG UNALIGNED *)(pkt + 4);
        src_node = *(const ULONG UNALIGNED *)(pkt + 8);
        src_port = *(const ULONG UNALIGNED *)(pkt + 12);
        confirm_rx = *(const ULONG UNALIGNED *)(pkt + 16);
        payload_len = *(const ULONG UNALIGNED *)(pkt + 20);
        dst_port = *(const ULONG UNALIGNED *)(pkt + 28);
        if (payload_len <= len - 32u) body = pkt + 32u;
    } else if (len >= 16u && pkt[0] == QRTR_PROTO_VER_2) {
        ULONG opt_len = pkt[3];
        if (16u + opt_len <= len) {
            type = pkt[1];
            confirm_rx = (pkt[2] & 1u) ? 1u : 0u;
            payload_len = *(const ULONG UNALIGNED *)(pkt + 4);
            src_node = *(const USHORT UNALIGNED *)(pkt + 8);
            src_port = *(const USHORT UNALIGNED *)(pkt + 10);
            dst_port = *(const USHORT UNALIGNED *)(pkt + 14);
            if (src_port == 0xFFFFu) src_port = QRTR_PORT_CTRL;
            if (dst_port == 0xFFFFu) dst_port = QRTR_PORT_CTRL;
            if (payload_len <= len - 16u - opt_len) body = pkt + 16u + opt_len;
        }
    }

    if (body) {
        if (type == QRTR_TYPE_NEW_SERVER && payload_len >= 20u) {
            const ULONG UNALIGNED *c = (const ULONG UNALIGNED *)body;
            QrtrRecordServer(c[1], c[2], c[3], c[4], TRUE);
        } else if (type == QRTR_TYPE_DEL_SERVER && payload_len >= 20u) {
            const ULONG UNALIGNED *c = (const ULONG UNALIGNED *)body;
            QrtrRecordServer(c[1], c[2], c[3], c[4], FALSE);
        } else if (type == QRTR_TYPE_BYE) {
            QrtrClearNodeServers(src_node);
        } else if (type == QRTR_TYPE_HELLO) {
            SendQrtrHello(src_node);
        }
        if (type == QRTR_TYPE_DATA && confirm_rx != 0) {
            UCHAR rtx[52];
            RtlZeroMemory(rtx, sizeof(rtx));
            ULONG *h = (ULONG *)rtx;
            h[0] = QRTR_PROTO_VER_1;
            h[1] = QRTR_TYPE_RESUME_TX;
            h[2] = QRTR_LOCAL_NODE;
            h[3] = dst_port;
            h[4] = 0u;
            h[5] = 20u;
            h[6] = src_node;
            h[7] = src_port;
            h[8] = QRTR_TYPE_RESUME_TX;
            h[9] = QRTR_LOCAL_NODE;
            h[10] = dst_port;
            (VOID)GlinkChanSend(&gModem.Ipcrtr, rtx, sizeof(rtx));
        }
    }

    KIRQL irql;
    KeAcquireSpinLock(&gModem.RxLock, &irql);
    gModem.QrtrRxPackets++;
    if (type == QRTR_TYPE_DATA && dst_port == QRTR_PORT_QMI_CLIENT) {
        if (gModem.ClientQrtrRxRing && gModem.ClientQrtrRxCount < MODEM_CLIENT_QRTR_RX_SLOTS) {
            QRTR_RX_SLOT *slot = &gModem.ClientQrtrRxRing[gModem.ClientQrtrRxTail];
            slot->Length = len;
            RtlCopyMemory(slot->Data, pkt, len);
            gModem.ClientQrtrRxTail = (gModem.ClientQrtrRxTail + 1u) % MODEM_CLIENT_QRTR_RX_SLOTS;
            gModem.ClientQrtrRxCount++;
            KeSetEvent(&gModem.ClientQrtrRxEvent, IO_NO_INCREMENT, FALSE);
        } else {
            gModem.QrtrRxDropped++;
        }
    } else if (gModem.QrtrRxRing && gModem.QrtrRxCount < MODEM_QRTR_RX_SLOTS) {
        QRTR_RX_SLOT *slot = &gModem.QrtrRxRing[gModem.QrtrRxTail];
        slot->Length = len;
        RtlCopyMemory(slot->Data, pkt, len);
        gModem.QrtrRxTail = (gModem.QrtrRxTail + 1u) % MODEM_QRTR_RX_SLOTS;
        gModem.QrtrRxCount++;
        KeSetEvent(&gModem.QrtrRxEvent, IO_NO_INCREMENT, FALSE);
    } else {
        gModem.QrtrRxDropped++;
    }
    KeReleaseSpinLock(&gModem.RxLock, irql);
}

static VOID EnqueueAtRx(const UCHAR *pkt, ULONG len) {
    KIRQL irql;
    KeAcquireSpinLock(&gModem.RxLock, &irql);
    gModem.AtRxPackets++;
    if (gModem.AtRxRing && gModem.AtRxCount < MODEM_AT_RX_SLOTS) {
        AT_RX_SLOT *slot = &gModem.AtRxRing[gModem.AtRxTail];
        ULONG copy_n = min(len, QCOM_MODEM_MAX_AT_BYTES);
        slot->Length = copy_n;
        RtlCopyMemory(slot->Data, pkt, copy_n);
        gModem.AtRxTail = (gModem.AtRxTail + 1u) % MODEM_AT_RX_SLOTS;
        gModem.AtRxCount++;
        KeSetEvent(&gModem.AtRxEvent, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&gModem.RxLock, irql);
}

static VOID ChanPollOpen(GLINK_CHAN *ch) {
    if (!gModem.VersionReady || ch->Opening || gModem.Stopping) return;
    ULONG nlen = (ULONG)strlen(ch->Name) + 1u;
    UCHAR pkt[40];
    RtlZeroMemory(pkt, sizeof(pkt));
    ULONG hdr[2] = { GLINK_CMD_OPEN | (ch->Cid << 16), nlen };
    RtlCopyMemory(pkt, hdr, 8u);
    RtlCopyMemory(pkt + 8u, ch->Name, nlen);
    ULONG total = 8u + ((nlen + 7u) & ~7u);
    if (GlinkSend(pkt, total)) {
        ch->Opening = TRUE;
    }
}

static VOID ChanMaybeAdvertiseIntents(GLINK_CHAN *ch) {
    if (!ch->Acked || !ch->Rcid || ch->IntentsAdvertised) return;
     
    if (ch->Cid == QCOM_MODEM_IPCRTR_CID) {
        static const ULONG kSizes[] = { 2048u, 2048u, 2048u, 2048u, 8192u, 8192u, 16384u, 16384u };
        for (ULONG k = 0; k < RTL_NUMBER_OF(kSizes); k++) {
            ch->LocalIid++;
            ULONG intent[4] = { GLINK_CMD_INTENT | (ch->Cid << 16), 1u, kSizes[k], ch->LocalIid };
            GlinkSend((const UCHAR *)intent, sizeof(intent));
        }
    } else {
        for (ULONG k = 0; k < 2u; k++) {
            ch->LocalIid++;
            ULONG intent[4] = { GLINK_CMD_INTENT | (ch->Cid << 16), 1u, ch->MaxIntentSize, ch->LocalIid };
            GlinkSend((const UCHAR *)intent, sizeof(intent));
        }
    }
    ch->IntentsAdvertised = TRUE;
}

static BOOLEAN ChanHandleGlink(GLINK_CHAN *ch, USHORT cmd, USHORT p1, ULONG p2, ULONG tail, const ULONG *frame) {
    if (cmd == GLINK_CMD_OPEN) {
        CHAR name[32];
        RtlZeroMemory(name, sizeof(name));
        FifoRead(tail + 8u, (UCHAR *)name, min(p2 & 0xFFFFu, 31u));
        if (strcmp(name, ch->Name) != 0) return FALSE;

        KIRQL irql;
        KeAcquireSpinLock(&gModem.StateLock, &irql);
        ch->Rcid = p1;
        ch->RemoteCount = 0;
        ch->LocalIid = 0;
        ch->IntentsAdvertised = FALSE;
        ch->ReasmLen = 0;
        ch->ReasmLiid = 0;
        KeReleaseSpinLock(&gModem.StateLock, irql);

        GlinkCmd(GLINK_CMD_OPEN_ACK, p1, 0u);
        ChanPollOpen(ch);
        ChanMaybeAdvertiseIntents(ch);
        return TRUE;
    }
    if (cmd == GLINK_CMD_OPEN_ACK && p1 == ch->Cid) {
        ch->Acked = TRUE;
        ChanMaybeAdvertiseIntents(ch);
        return TRUE;
    }
    if (cmd == GLINK_CMD_CLOSE_ACK && p1 == ch->Cid) {
        ch->Acked = FALSE;
        ch->Opening = FALSE;
        ch->IntentsAdvertised = FALSE;
        return TRUE;
    }
    if (!ch->Rcid || p1 != ch->Rcid) return FALSE;

    if (cmd == GLINK_CMD_INTENT) {
        KIRQL irql;
        KeAcquireSpinLock(&gModem.StateLock, &irql);
        ch->Requested = FALSE;
        for (ULONG i = 0; i < p2; i++) {
            ULONG pair[2];
            FifoRead(tail + 8u + i * 8u, (UCHAR *)pair, 8u);
            ULONG j;
            for (j = 0; j < ch->RemoteCount && ch->RemoteIid[j] != pair[1]; j++);
            if (j < MODEM_GLINK_INTENT_SLOTS) {
                ch->RemoteSize[j] = pair[0];
                ch->RemoteIid[j] = pair[1];
                ch->RemoteFree[j] = TRUE;
                ch->RemoteCount = max(ch->RemoteCount, j + 1u);
            }
        }
        KeReleaseSpinLock(&gModem.StateLock, irql);
        return TRUE;
    }
    if (cmd == GLINK_CMD_INTENT_REQ_ACK) {
        if (!p2) ch->Requested = FALSE;
        return TRUE;
    }
    if (cmd == GLINK_CMD_RX_DONE || cmd == GLINK_CMD_RX_DONE_REUSE) {
        KIRQL irql;
        KeAcquireSpinLock(&gModem.StateLock, &irql);
        for (ULONG i = 0; i < ch->RemoteCount; i++) {
            if (ch->RemoteIid[i] == p2) {
                if (cmd == GLINK_CMD_RX_DONE_REUSE) {
                    ch->RemoteFree[i] = TRUE;
                } else {
                    ch->RemoteCount--;
                    ch->RemoteIid[i] = ch->RemoteIid[ch->RemoteCount];
                    ch->RemoteSize[i] = ch->RemoteSize[ch->RemoteCount];
                    ch->RemoteFree[i] = ch->RemoteFree[ch->RemoteCount];
                }
                break;
            }
        }
        KeReleaseSpinLock(&gModem.StateLock, irql);
        return TRUE;
    }
    if (cmd == GLINK_CMD_RX_INTENT_REQ) {
        ULONG req_sz = min(max(p2, 2048u), ch->MaxIntentSize);
        BOOLEAN granted = (p2 <= ch->MaxIntentSize) && (ch->LocalIid < MAXULONG);
        if (granted) {
            ULONG intent[4] = { GLINK_CMD_INTENT | (ch->Cid << 16), 1u, req_sz, ch->LocalIid + 1u };
            granted = GlinkSend((const UCHAR *)intent, sizeof(intent));
            if (granted) ch->LocalIid++;
        }
        GlinkCmd(GLINK_CMD_INTENT_REQ_ACK, (USHORT)ch->Cid, granted ? 1u : 0u);
        return TRUE;
    }
    if (cmd == GLINK_CMD_TX_DATA || cmd == GLINK_CMD_TX_DATA_CONT) {
        ULONG chunk_len = frame[0];
        ULONG remain = frame[1];
        if (cmd == GLINK_CMD_TX_DATA) {
            ch->ReasmLiid = p2;
            ch->ReasmLen = 0;
            ch->ReasmExpected = chunk_len + remain;
        }
        if (ch->ReasmBuf && ch->ReasmLiid == p2 &&
            ch->ReasmLen + chunk_len <= ch->MaxIntentSize) {
            FifoRead(tail + 16u, ch->ReasmBuf + ch->ReasmLen, chunk_len);
            ch->ReasmLen += chunk_len;
            if (remain == 0) {
                if (ch->Cid == QCOM_MODEM_IPCRTR_CID) {
                    InspectAndEnqueueQrtr(ch->ReasmBuf, ch->ReasmLen);
                } else if (ch->Cid == QCOM_MODEM_DS_CID) {
                    EnqueueAtRx(ch->ReasmBuf, ch->ReasmLen);
                }
                ch->ReasmLen = 0;
                ch->ReasmLiid = 0;
            }
        } else if (remain == 0) {
            ch->ReasmLen = 0;
            ch->ReasmLiid = 0;
        }
        return TRUE;
    }
    if (cmd == GLINK_CMD_CLOSE) {
        GlinkCmd(GLINK_CMD_CLOSE_ACK, p1, 0u);
        KIRQL irql;
        KeAcquireSpinLock(&gModem.StateLock, &irql);
        ch->Rcid = 0;
        ch->Acked = FALSE;
        ch->Opening = FALSE;
        ch->RemoteCount = 0;
        ch->ReasmLen = 0;
        KeReleaseSpinLock(&gModem.StateLock, irql);
        return TRUE;
    }
    return FALSE;
}

static BOOLEAN EnsureSmemAndGlinkReady(VOID) {
    if (!gModem.Smem || !gModem.Mutex || !gModem.Ipcc) {
        gModem.LinkStatus = STATUS_INSUFFICIENT_RESOURCES;
        return FALSE;
    }
    if (!gModem.Partition) {
        ULONG toc = QCOM_SMEM_SIZE - 0x1000u;
        if (Rd32(gModem.Smem, toc) != QCOM_SMEM_TOC_MAGIC) {
            gModem.LinkStatus = STATUS_DEVICE_NOT_READY;
            return FALSE;
        }
        ULONG count = Rd32(gModem.Smem, toc + 8u);
        for (ULONG i = 0; i < count && i < 64u; i++) {
            ULONG entry = toc + 32u + i * 48u;
            USHORT h0 = Rd16(gModem.Smem, entry + 12u);
            USHORT h1 = Rd16(gModem.Smem, entry + 14u);
            if ((h0 == QCOM_MPSS_LOCAL_PID && h1 == QCOM_MPSS_REMOTE_PID) ||
                (h0 == QCOM_MPSS_REMOTE_PID && h1 == QCOM_MPSS_LOCAL_PID)) {
                gModem.Partition = Rd32(gModem.Smem, entry);
                gModem.PartitionSize = Rd32(gModem.Smem, entry + 4u);
                gModem.Cacheline = Rd32(gModem.Smem, entry + 16u);
            } else if (h0 == 0xFFFEu && h1 == 0xFFFEu) {
                ULONG goff = Rd32(gModem.Smem, entry);
                ULONG gsz = Rd32(gModem.Smem, entry + 4u);
                if (goff && gsz >= 32u && goff + gsz <= QCOM_SMEM_SIZE &&
                    Rd32(gModem.Smem, goff) == QCOM_SMEM_PART_MAGIC) {
                    gModem.GlobalPartition = goff;
                    gModem.GlobalPartitionSize = gsz;
                    gModem.GlobalCacheline = Rd32(gModem.Smem, entry + 16u);
                }
            }
        }
        if (!gModem.Partition || gModem.Partition + gModem.PartitionSize > QCOM_SMEM_SIZE ||
            Rd32(gModem.Smem, gModem.Partition) != QCOM_SMEM_PART_MAGIC) {
            gModem.Partition = 0;
            gModem.LinkStatus = STATUS_DEVICE_NOT_READY;
            return FALSE;
        }
    }

    UpdateSmp2pAndCrashReason();

    if (!QcomMpssIsBooted()) {
        gModem.LinkStatus = STATUS_DEVICE_NOT_READY;
        return FALSE;
    }

    if (!gModem.Smp2pOut) {
         
        ULONG old_in_sz = 0;
        PUCHAR old_in = SmemFind(QCOM_MPSS_SMP2P_IN_ITEM, &old_in_sz);
        if (old_in && old_in_sz >= 20u && !QcomMpssIsBooted() &&
            Rd32(old_in, 0) == QCOM_SMP2P_MAGIC && Rd16(old_in, 8u) == QCOM_MPSS_LOCAL_PID) {
            for (ULONG i = 0; i < min(old_in_sz, QCOM_SMP2P_ITEM_SIZE); i += 4u) Wr32(old_in, i, 0u);
            KeMemoryBarrier();
        }
        ULONG out_sz = 0;
        gModem.Smp2pOut = SmemAlloc(QCOM_MPSS_SMP2P_OUT_ITEM, QCOM_SMP2P_ITEM_SIZE, &out_sz);
        if (!gModem.Smp2pOut || out_sz < 40u) {
            gModem.Smp2pOut = NULL;
            gModem.LinkStatus = STATUS_DEVICE_NOT_READY;
            return FALSE;
        }
        if (Rd32(gModem.Smp2pOut, 0) != QCOM_SMP2P_MAGIC || !QcomMpssIsBooted()) {
            for (ULONG i = 0; i < QCOM_SMP2P_ITEM_SIZE; i += 4u) Wr32(gModem.Smp2pOut, i, 0u);
            Wr32(gModem.Smp2pOut, 0, QCOM_SMP2P_MAGIC);
            Wr16(gModem.Smp2pOut, 8u, (USHORT)QCOM_MPSS_LOCAL_PID);
            Wr16(gModem.Smp2pOut, 10u, (USHORT)QCOM_MPSS_REMOTE_PID);
            Wr16(gModem.Smp2pOut, 12u, 16u);
            Wr16(gModem.Smp2pOut, 14u, 2u);
            static const CHAR kMasterName[16] = "master-kernel";
            static const CHAR kIpaName[16] = "ipa";
            for (ULONG i = 0; i < 16u; i += 4u) {
                ULONG w = 0;
                RtlCopyMemory(&w, kMasterName + i, 4u);
                Wr32(gModem.Smp2pOut, 20u + i, w);
                RtlCopyMemory(&w, kIpaName + i, 4u);
                Wr32(gModem.Smp2pOut, 40u + i, w);
            }
            KeMemoryBarrier();
            UCHAR ver = (gModem.Smp2pIn != NULL && gModem.Smp2pInSize >= 20u && (Rd32(gModem.Smp2pIn, 4u) & 0xFFu) != 0)
                        ? (UCHAR)(Rd32(gModem.Smp2pIn, 4u) & 0xFFu) : 2u;
            Wr32(gModem.Smp2pOut, 4u, (1u << 8) | ver);
        }
        KickIpcc(QCOM_IPCC_SIGNAL_SMP2P);
    }

    if (!gModem.Desc || !gModem.TxFifo) {
        ULONG desc_len = 0;
        gModem.Desc = SmemAlloc(QCOM_GLINK_DESC_ITEM, 32u, &desc_len);
        gModem.TxFifo = SmemAlloc(QCOM_GLINK_TX_ITEM, 0x4000u, &gModem.TxLength);
        if (!gModem.Desc || desc_len < 16u || !gModem.TxFifo || gModem.TxLength < 32u) {
            gModem.Desc = NULL;
            gModem.TxFifo = NULL;
            gModem.LinkStatus = STATUS_DEVICE_NOT_READY;
            return FALSE;
        }
        if (!QcomMpssIsBooted()) {
            Wr32(gModem.Desc, 0u, 0u);
            Wr32(gModem.Desc, 4u, 0u);
            Wr32(gModem.Desc, 8u, 0u);
            Wr32(gModem.Desc, 12u, 0u);
            KeMemoryBarrier();
        }
    }
    if (!gModem.VersionSent) {
        gModem.VersionSent = GlinkCmd(GLINK_CMD_VERSION, 1u, GLINK_FEATURES);
    }
    if (!gModem.RxFifo) {
        gModem.RxFifo = SmemFind(QCOM_GLINK_RX_ITEM, &gModem.RxLength);
        if (!gModem.RxFifo || gModem.RxLength < 32u) {
            gModem.RxFifo = NULL;
            gModem.LinkStatus = STATUS_DEVICE_NOT_READY;
            return FALSE;
        }
    }
    gModem.LinkStatus = gModem.VersionReady ? STATUS_SUCCESS : STATUS_PENDING;
    return TRUE;
}

static VOID PollGlinkOnce(VOID) {
    if (!EnsureSmemAndGlinkReady()) return;
    if (!gModem.Stopping && gModem.VersionReady) {
        ChanPollOpen(&gModem.Ipcrtr);
        if (!gModem.QrtrHelloSent && gModem.Ipcrtr.Acked && gModem.Ipcrtr.Rcid && gModem.Ipcrtr.RemoteCount > 0) {
            SendQrtrHello(0xFFFFFFFFu);
        }
    }
    for (ULONG msgs = 0; msgs < 128u; msgs++) {
        ULONG head = Rd32(gModem.Desc, 12u);
        ULONG tail = Rd32(gModem.Desc, 8u);
        if (head >= gModem.RxLength || tail >= gModem.RxLength) return;
        ULONG avail = (head < tail) ? (gModem.RxLength - tail + head) : (head - tail);
        if (avail < 8u) return;

        UCHAR msg[8];
        FifoRead(tail, msg, 8u);
        USHORT cmd = *(const USHORT UNALIGNED *)(msg + 0);
        USHORT p1 = *(const USHORT UNALIGNED *)(msg + 2);
        ULONG p2 = *(const ULONG UNALIGNED *)(msg + 4);
        ULONG size = 8u;
        ULONG frame[2] = { 0, 0 };

        if (cmd == GLINK_CMD_OPEN) {
            size = 8u + (((p2 & 0xFFFFu) + 7u) & ~7u);
        } else if (cmd == GLINK_CMD_INTENT) {
            if (p2 > (gModem.RxLength - 8u) / 8u) return;
            size = 8u + p2 * 8u;
        } else if (cmd == GLINK_CMD_TX_DATA || cmd == GLINK_CMD_TX_DATA_CONT) {
            if (avail < 16u) return;
            FifoRead(tail + 8u, (UCHAR *)frame, sizeof(frame));
            if (frame[0] > gModem.RxLength - 16u) return;
            size = (16u + frame[0] + 7u) & ~7u;
        }
        if (avail < size) return;

        ULONG handled_cid = 0;
        if (cmd == GLINK_CMD_VERSION) {
            GlinkCmd(GLINK_CMD_VERSION_ACK, 1u, p2 & GLINK_FEATURES);
        } else if (cmd == GLINK_CMD_VERSION_ACK) {
            if (p1 == 1u && (p2 & GLINK_FEATURES) == GLINK_FEATURES) {
                gModem.VersionReady = TRUE;
                gModem.LinkStatus = STATUS_SUCCESS;
            }
        } else if (ChanHandleGlink(&gModem.Ipcrtr, cmd, p1, p2, tail, frame)) {
            handled_cid = QCOM_MODEM_IPCRTR_CID;
        } else if (ChanHandleGlink(&gModem.Ds, cmd, p1, p2, tail, frame)) {
            handled_cid = QCOM_MODEM_DS_CID;
        } else if (cmd == GLINK_CMD_OPEN) {
             
            GlinkCmd(GLINK_CMD_OPEN_ACK, p1, 0u);
        } else if (cmd == GLINK_CMD_CLOSE) {
            GlinkCmd(GLINK_CMD_CLOSE_ACK, p1, 0u);
        } else if (cmd == GLINK_CMD_READ_NOTIF) {
            KeMemoryBarrier();
            Wr32(gModem.Desc, 8u, (tail + size) % gModem.RxLength);
            KickIpcc(QCOM_IPCC_SIGNAL_GLINK);
            continue;
        }

        KeMemoryBarrier();
        Wr32(gModem.Desc, 8u, (tail + size) % gModem.RxLength);
        if (handled_cid && (cmd == GLINK_CMD_TX_DATA || cmd == GLINK_CMD_TX_DATA_CONT) && !frame[1]) {
            GlinkCmd(GLINK_CMD_RX_DONE_REUSE, (USHORT)handled_cid, p2);
        }
    }
}

static VOID TransportThread(PVOID ctx) {
    UNREFERENCED_PARAMETER(ctx);
    while (!InterlockedCompareExchange(&gModem.Stopping, 0, 0)) {
        PollGlinkOnce();
        LARGE_INTEGER timeout;
         
        timeout.QuadPart = gModem.VersionReady ? -20000LL : -500000LL;
        KeWaitForSingleObject(&gModem.WakeEvent, Executive, KernelMode, FALSE, &timeout);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS QcomModemTransportStart(VOID) {
    if (gModem.Initialized) return STATUS_SUCCESS;
    RtlZeroMemory(&gModem, sizeof(gModem));
    KeInitializeSpinLock(&gModem.TxLock);
    KeInitializeSpinLock(&gModem.RxLock);
    KeInitializeSpinLock(&gModem.StateLock);
    KeInitializeEvent(&gModem.WakeEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&gModem.QrtrRxEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&gModem.ClientQrtrRxEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&gModem.AtRxEvent, SynchronizationEvent, FALSE);

    gModem.Ipcrtr.Cid = QCOM_MODEM_IPCRTR_CID;
    gModem.Ipcrtr.Name = "IPCRTR";
    gModem.Ipcrtr.MaxIntentSize = MODEM_IPCRTR_INTENT_SIZE;
    gModem.Ds.Cid = QCOM_MODEM_DS_CID;
    gModem.Ds.Name = "DS";
    gModem.Ds.MaxIntentSize = MODEM_DS_INTENT_SIZE;

    gModem.Ipcrtr.ReasmBuf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, MODEM_IPCRTR_INTENT_SIZE, 'MdaD');
    gModem.Ds.ReasmBuf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, MODEM_DS_INTENT_SIZE, 'MdaD');
    gModem.QrtrRxRing = (QRTR_RX_SLOT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(QRTR_RX_SLOT) * MODEM_QRTR_RX_SLOTS, 'MdaD');
    gModem.ClientQrtrRxRing = (QRTR_RX_SLOT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(QRTR_RX_SLOT) * MODEM_CLIENT_QRTR_RX_SLOTS, 'MdaD');
    gModem.AtRxRing = (AT_RX_SLOT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(AT_RX_SLOT) * MODEM_AT_RX_SLOTS, 'MdaD');
    if (!gModem.Ipcrtr.ReasmBuf || !gModem.Ds.ReasmBuf || !gModem.QrtrRxRing || !gModem.ClientQrtrRxRing || !gModem.AtRxRing) {
        QcomModemTransportStop();
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    PHYSICAL_ADDRESS pa;
    pa.QuadPart = QCOM_SMEM_PHYS;
    gModem.Smem = (PUCHAR)MmMapIoSpaceEx(pa, QCOM_SMEM_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = QCOM_TCSR_MUTEX_PHYS;
    gModem.Mutex = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = QCOM_IPCC_PHYS;
    gModem.Ipcc = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!gModem.Smem || !gModem.Mutex || !gModem.Ipcc) {
        QcomModemTransportStop();
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    gModem.LinkStatus = STATUS_DEVICE_NOT_READY;
    HANDLE th = NULL;
    NTSTATUS st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, TransportThread, NULL);
    if (!NT_SUCCESS(st)) {
        QcomModemTransportStop();
        return st;
    }
    ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&gModem.Thread, NULL);
    ZwClose(th);

    gModem.Initialized = TRUE;
    return STATUS_SUCCESS;
}

VOID QcomModemTransportStop(VOID) {
    if (!gModem.Initialized && !gModem.Thread && !gModem.Smem && !gModem.Mutex && !gModem.Ipcc &&
        !gModem.QrtrRxRing && !gModem.ClientQrtrRxRing && !gModem.AtRxRing &&
        !gModem.Ipcrtr.ReasmBuf && !gModem.Ds.ReasmBuf) {
        return;
    }
    InterlockedExchange(&gModem.Stopping, 1);
    if (gModem.Initialized) {
        KeSetEvent(&gModem.WakeEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&gModem.QrtrRxEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&gModem.ClientQrtrRxEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&gModem.AtRxEvent, IO_NO_INCREMENT, FALSE);
    }
    if (gModem.Thread) {
        KeWaitForSingleObject(gModem.Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(gModem.Thread);
        gModem.Thread = NULL;
    }
    if (gModem.Ipcc) { MmUnmapIoSpace(gModem.Ipcc, PAGE_SIZE); gModem.Ipcc = NULL; }
    if (gModem.Mutex) { MmUnmapIoSpace(gModem.Mutex, PAGE_SIZE); gModem.Mutex = NULL; }
    if (gModem.Smem) { MmUnmapIoSpace(gModem.Smem, QCOM_SMEM_SIZE); gModem.Smem = NULL; }
    if (gModem.Ipcrtr.ReasmBuf) { ExFreePoolWithTag(gModem.Ipcrtr.ReasmBuf, 'MdaD'); gModem.Ipcrtr.ReasmBuf = NULL; }
    if (gModem.Ds.ReasmBuf) { ExFreePoolWithTag(gModem.Ds.ReasmBuf, 'MdaD'); gModem.Ds.ReasmBuf = NULL; }
    if (gModem.QrtrRxRing) { ExFreePoolWithTag(gModem.QrtrRxRing, 'MdaD'); gModem.QrtrRxRing = NULL; }
    if (gModem.ClientQrtrRxRing) { ExFreePoolWithTag(gModem.ClientQrtrRxRing, 'MdaD'); gModem.ClientQrtrRxRing = NULL; }
    if (gModem.AtRxRing) { ExFreePoolWithTag(gModem.AtRxRing, 'MdaD'); gModem.AtRxRing = NULL; }
    gModem.Initialized = FALSE;
}

VOID QcomModemTransportWake(VOID) {
    if (gModem.Initialized) KeSetEvent(&gModem.WakeEvent, IO_NO_INCREMENT, FALSE);
}

BOOLEAN QcomModemTransportIsAlive(VOID) {
    return gModem.VersionReady || ((gModem.Smp2pSlaveBits & 0x2u) != 0);
}

NTSTATUS QcomModemSmemAllocItem(ULONG item, ULONG size, ULONGLONG *phys_out) {
    if (phys_out) *phys_out = 0ULL;
    if (!gModem.Initialized || !gModem.Smem) return STATUS_DEVICE_NOT_READY;
    if (!gModem.Partition && !EnsureSmemAndGlinkReady()) return STATUS_DEVICE_NOT_READY;
    ULONG actual = 0;
    PUCHAR ptr = SmemAlloc(item, size, &actual);
    if (!ptr) return STATUS_INSUFFICIENT_RESOURCES;
    if (actual != size) return STATUS_DATA_ERROR;
    if (phys_out) *phys_out = QCOM_SMEM_PHYS + (ULONGLONG)(ptr - gModem.Smem);
    return STATUS_SUCCESS;
}

VOID QcomModemFillSnapshot(QCOM_MODEM_SNAPSHOT *snap) {
    RtlZeroMemory(snap, sizeof(*snap));
    snap->Size = sizeof(*snap);
    snap->Version = QCOM_MODEM_ABI_VERSION;
    if (!gModem.Initialized) {
        snap->LinkStatus = (dm_i32)STATUS_DEVICE_NOT_READY;
        return;
    }
    snap->MpssBooted = QcomMpssIsBooted() ? 1u : 0u;
    snap->MpssAlive = QcomModemTransportIsAlive() ? 1u : 0u;
    snap->DsmAssigned = QcomMpssIsDsmAssigned() ? 1u : 0u;

    QCOM_MODEM_RMTFS_INFO rinfo;
    QcomMpssGetRmtfsInfo(&rinfo);
    snap->RmtfsAssigned = rinfo.Assigned;
    snap->RmtfsPhys = rinfo.PhysAddr;
    snap->RmtfsSize = rinfo.BufferSize;
    snap->RmtfsVmCount = rinfo.VmCount;

    snap->SmemPartitionOff = gModem.Partition;
    snap->SmemPartitionSize = gModem.PartitionSize;
    snap->Smp2pInValid = gModem.Smp2pInValid;
    snap->Smp2pInEntries = gModem.Smp2pInEntries;
    snap->Smp2pSlaveBits = gModem.Smp2pSlaveBits;
    snap->Smp2pIpaBits = gModem.Smp2pIpaBits;
    snap->Smp2pOutBits = gModem.Smp2pOutBits;

    snap->GlinkVersionReady = gModem.VersionReady ? 1u : 0u;
    snap->LinkStatus = (dm_i32)gModem.LinkStatus;
    snap->IpcrtrOpen = (gModem.Ipcrtr.Acked && gModem.Ipcrtr.Rcid) ? 1u : 0u;
    snap->IpcrtrRcid = gModem.Ipcrtr.Rcid;
    snap->DsOpen = (gModem.Ds.Acked && gModem.Ds.Rcid) ? 1u : 0u;
    snap->DsRcid = gModem.Ds.Rcid;

    KIRQL irql;
    KeAcquireSpinLock(&gModem.RxLock, &irql);
    snap->QrtrTxPackets = gModem.QrtrTxPackets;
    snap->QrtrRxPackets = gModem.QrtrRxPackets;
    snap->QrtrRxDropped = gModem.QrtrRxDropped;
    snap->QrtrRxQueued = gModem.QrtrRxCount;
    snap->AtTxPackets = gModem.AtTxPackets;
    snap->AtRxPackets = gModem.AtRxPackets;
    snap->AtRxQueued = gModem.AtRxCount;
    KeReleaseSpinLock(&gModem.RxLock, irql);

    KeAcquireSpinLock(&gModem.StateLock, &irql);
    snap->ServerCount = min(gModem.ServerCount, QCOM_MODEM_MAX_QRTR_SERVERS);
    for (ULONG i = 0; i < snap->ServerCount; i++) {
        snap->Servers[i] = gModem.Servers[i];
    }
    RtlCopyMemory(snap->CrashReason, gModem.CrashReason, sizeof(snap->CrashReason));
    KeReleaseSpinLock(&gModem.StateLock, irql);
}

static VOID ReadSmemBytes(PUCHAR src, ULONG src_len, UCHAR *dst, ULONG cap) {
    if (!src || !src_len) return;
    ULONG n = min(src_len, cap);
    for (ULONG i = 0; i < n; i++) dst[i] = READ_REGISTER_UCHAR(src + i);
}

VOID QcomModemDumpSmem(QCOM_MODEM_SMEM_DUMP *dump) {
    RtlZeroMemory(dump, sizeof(*dump));
    dump->Size = sizeof(*dump);
    if (!gModem.Smem) return;
    if (!gModem.Partition) {
        ULONG toc = QCOM_SMEM_SIZE - 0x1000u;
        if (Rd32(gModem.Smem, toc) == QCOM_SMEM_TOC_MAGIC) {
            ULONG count = Rd32(gModem.Smem, toc + 8u);
            for (ULONG i = 0; i < count && i < 64u; i++) {
                ULONG entry = toc + 32u + i * 48u;
                USHORT h0 = Rd16(gModem.Smem, entry + 12u);
                USHORT h1 = Rd16(gModem.Smem, entry + 14u);
                if ((h0 == QCOM_MPSS_LOCAL_PID && h1 == QCOM_MPSS_REMOTE_PID) ||
                    (h0 == QCOM_MPSS_REMOTE_PID && h1 == QCOM_MPSS_LOCAL_PID)) {
                    gModem.Partition = Rd32(gModem.Smem, entry);
                    gModem.PartitionSize = Rd32(gModem.Smem, entry + 4u);
                    gModem.Cacheline = Rd32(gModem.Smem, entry + 16u);
                }
            }
        }
    }
    dump->PartitionOff = gModem.Partition;
    dump->PartitionSize = gModem.PartitionSize;
    if (!gModem.Partition) return;
    ULONG l = 0;
    PUCHAR p;
    p = SmemFind(QCOM_GLINK_DESC_ITEM, &l); dump->DescLen = l; ReadSmemBytes(p, l, dump->Desc, sizeof(dump->Desc));
    l = 0; p = SmemFind(QCOM_GLINK_TX_ITEM, &l); dump->TxLen = l; ReadSmemBytes(p, l, dump->TxHead, sizeof(dump->TxHead));
    l = 0; p = SmemFind(QCOM_GLINK_RX_ITEM, &l); dump->RxLen = l; ReadSmemBytes(p, l, dump->RxHead, sizeof(dump->RxHead));
    l = 0; p = SmemFind(QCOM_MPSS_SMP2P_IN_ITEM, &l); dump->Smp2pInLen = l; ReadSmemBytes(p, l, dump->Smp2pIn, sizeof(dump->Smp2pIn));
    l = 0; p = SmemFind(QCOM_MPSS_SMP2P_OUT_ITEM, &l); dump->Smp2pOutLen = l; ReadSmemBytes(p, l, dump->Smp2pOut, sizeof(dump->Smp2pOut));
}

NTSTATUS QcomModemQrtrSend(const UCHAR *data, ULONG len) {
    if (!gModem.Initialized) return STATUS_DEVICE_NOT_READY;
    NTSTATUS st = STATUS_DEVICE_BUSY;
    for (ULONG tries = 0; tries < 50u; tries++) {
        st = GlinkChanSend(&gModem.Ipcrtr, data, len);
        if (st != STATUS_DEVICE_BUSY) break;
        QcomModemTransportWake();
        LARGE_INTEGER delay;
        delay.QuadPart = -100000LL;  
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
    if (NT_SUCCESS(st)) {
        KIRQL irql;
        KeAcquireSpinLock(&gModem.RxLock, &irql);
        gModem.QrtrTxPackets++;
        KeReleaseSpinLock(&gModem.RxLock, irql);
        QcomModemTransportWake();
    }
    return st;
}

NTSTATUS QcomModemQrtrRecv(ULONG timeout_ms, ULONG filter_port, QCOM_MODEM_QRTR_RX_REP *rep) {
    RtlZeroMemory(rep, sizeof(*rep));
    if (!gModem.Initialized) return STATUS_DEVICE_NOT_READY;
    BOOLEAN client_q = (filter_port == QRTR_PORT_QMI_CLIENT);
    PKEVENT evt = client_q ? &gModem.ClientQrtrRxEvent : &gModem.QrtrRxEvent;
    for (ULONG pass = 0; pass < 2u; pass++) {
        KIRQL irql;
        KeAcquireSpinLock(&gModem.RxLock, &irql);
        QRTR_RX_SLOT *ring = client_q ? gModem.ClientQrtrRxRing : gModem.QrtrRxRing;
        ULONG *head = client_q ? &gModem.ClientQrtrRxHead : &gModem.QrtrRxHead;
        ULONG *count = client_q ? &gModem.ClientQrtrRxCount : &gModem.QrtrRxCount;
        ULONG cap = client_q ? MODEM_CLIENT_QRTR_RX_SLOTS : MODEM_QRTR_RX_SLOTS;
        if (ring && *count > 0) {
            QRTR_RX_SLOT *slot = &ring[*head];
            rep->Bytes = slot->Length;
            RtlCopyMemory(rep->Data, slot->Data, slot->Length);
            *head = (*head + 1u) % cap;
            (*count)--;
            rep->Remaining = *count;
            rep->RxPackets = gModem.QrtrRxPackets;
            rep->RxDropped = gModem.QrtrRxDropped;
            KeReleaseSpinLock(&gModem.RxLock, irql);
            return STATUS_SUCCESS;
        }
        rep->RxPackets = gModem.QrtrRxPackets;
        rep->RxDropped = gModem.QrtrRxDropped;
        KeReleaseSpinLock(&gModem.RxLock, irql);

        if (pass == 0 && timeout_ms > 0 && !gModem.Stopping) {
            LARGE_INTEGER wait;
            wait.QuadPart = -(LONGLONG)min(timeout_ms, 5000u) * 10000LL;
            NTSTATUS wst = KeWaitForSingleObject(evt, Executive, KernelMode, FALSE, &wait);
            if (wst == STATUS_TIMEOUT) return STATUS_TIMEOUT;
        } else {
            break;
        }
    }
    return STATUS_TIMEOUT;
}

NTSTATUS QcomModemAtSend(const UCHAR *data, ULONG len) {
    if (!gModem.Initialized) return STATUS_DEVICE_NOT_READY;
    NTSTATUS st = GlinkChanSend(&gModem.Ds, data, len);
    if (NT_SUCCESS(st)) {
        KIRQL irql;
        KeAcquireSpinLock(&gModem.RxLock, &irql);
        gModem.AtTxPackets++;
        KeReleaseSpinLock(&gModem.RxLock, irql);
        QcomModemTransportWake();
    }
    return st;
}

NTSTATUS QcomModemAtRecv(ULONG timeout_ms, QCOM_MODEM_AT_RX_REP *rep) {
    RtlZeroMemory(rep, sizeof(*rep));
    if (!gModem.Initialized) return STATUS_DEVICE_NOT_READY;
    for (ULONG pass = 0; pass < 2u; pass++) {
        KIRQL irql;
        KeAcquireSpinLock(&gModem.RxLock, &irql);
        if (gModem.AtRxRing && gModem.AtRxCount > 0) {
            AT_RX_SLOT *slot = &gModem.AtRxRing[gModem.AtRxHead];
            rep->Bytes = slot->Length;
            RtlCopyMemory(rep->Data, slot->Data, slot->Length);
            gModem.AtRxHead = (gModem.AtRxHead + 1u) % MODEM_AT_RX_SLOTS;
            gModem.AtRxCount--;
            rep->Remaining = gModem.AtRxCount;
            rep->RxPackets = gModem.AtRxPackets;
            KeReleaseSpinLock(&gModem.RxLock, irql);
            return STATUS_SUCCESS;
        }
        rep->RxPackets = gModem.AtRxPackets;
        KeReleaseSpinLock(&gModem.RxLock, irql);

        if (pass == 0 && timeout_ms > 0 && !gModem.Stopping) {
            LARGE_INTEGER wait;
            wait.QuadPart = -(LONGLONG)min(timeout_ms, 5000u) * 10000LL;
            NTSTATUS wst = KeWaitForSingleObject(&gModem.AtRxEvent, Executive, KernelMode, FALSE, &wait);
            if (wst == STATUS_TIMEOUT) return STATUS_TIMEOUT;
        } else {
            break;
        }
    }
    return STATUS_TIMEOUT;
}
