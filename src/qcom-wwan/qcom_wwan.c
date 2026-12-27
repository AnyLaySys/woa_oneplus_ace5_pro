#include <ntifs.h>
#include <wdf.h>
#include <netadaptercx.h>
#include <net/ringcollection.h>
#include <net/virtualaddress.h>
#include <mbbcx.h>
#include "wwan_abi.h"

#define QCOM_QMAP_FLAG_PAD_MASK         0x3Fu
#define QCOM_QMAP_FLAG_NEXT_HDR         0x40u
#define QCOM_QMAP_FLAG_CMD              0x80u
#define QCOM_QMAPV5_HDR_TYPE_CSUM       0x04u

#define WWAN_TAG             'WdaD'
#define WWAN_TX_SLOTS        512u
#define WWAN_RX_SLOTS        2048u
#define WWAN_MAX_IP_FRAME    2048u
#define WWAN_MBIM_SLOTS      16u
#define WWAN_MAX_SESSIONS    4u
#define WWAN_LINK_SPEED_BPS  2500000000ULL  

#define MBIM_OPEN_MSG            0x00000001u
#define MBIM_CLOSE_MSG           0x00000002u
#define MBIM_COMMAND_MSG         0x00000003u
#define MBIM_OPEN_DONE           0x80000001u
#define MBIM_CLOSE_DONE          0x80000002u
#define MBIM_COMMAND_DONE        0x80000003u
#define MBIM_STATUS_SUCCESS      0u
#define MBIM_STATUS_NOT_INIT     14u

static const UCHAR kUuidBasicConnect[16] = {
    0xA2, 0x89, 0xCC, 0x33, 0xBC, 0xBB, 0x8B, 0x4F,
    0xB6, 0xB0, 0x13, 0x3E, 0xC2, 0xAA, 0xE6, 0xDF
};
static const UCHAR kUuidSms[16] = {
    0x53, 0x3F, 0xBE, 0xEB, 0x14, 0xFE, 0x44, 0x67,
    0x9F, 0x90, 0x33, 0xA2, 0x23, 0xE5, 0x6C, 0x3F
};
static const UCHAR kUuidMsBasicConnectExt[16] = {
    0x3D, 0x01, 0xDC, 0xC5, 0xFE, 0xF5, 0x4D, 0x05,
    0x0D, 0x3A, 0xBE, 0xF7, 0x05, 0x8E, 0x9A, 0xAF
};

DRIVER_INITIALIZE DriverEntry;

typedef struct {
    ULONG Length;
    UCHAR Bytes[WWAN_MAX_IP_FRAME];
} WWAN_FRAME;

typedef struct {
    ULONG Length;
    UCHAR Bytes[QCOM_WWAN_MBIM_MAX_FRAG];
} WWAN_MBIM_SLOT;

typedef struct _WWAN_STATE {
    WDFDEVICE Device;
    KSPIN_LOCK Lock;
    KMUTEX StateMutex;
    KEVENT TxEvent;
    KEVENT CmdEvent;

    NETADAPTER Adapters[WWAN_MAX_SESSIONS];
    ULONG AdapterCount;

    NETPACKETQUEUE TxQueue;
    NETPACKETQUEUE RxQueue;
    BOOLEAN TxRunning;
    BOOLEAN TxArmed;
    BOOLEAN RxRunning;
    BOOLEAN RxArmed;
    BOOLEAN LinkUp;
    volatile LONG Stopping;
    volatile LONG ModemConnected;
    volatile LONG LastModemStatus;
    volatile LONG ServiceAttached;

    ULONG Ipv4HostOrder;
    ULONG GwHostOrder;
    ULONG Mtu;
    ULONG MuxId;
    ULONG AggrProto;

    ULONG TxHead;
    ULONG TxTail;
    ULONG RxHead;
    ULONG RxTail;
    WWAN_FRAME *TxRing;
    WWAN_FRAME *RxRing;

    ULONG CmdHead;
    ULONG CmdTail;
    ULONG RspHead;
    ULONG RspTail;
    WWAN_MBIM_SLOT *CmdRing;
    WWAN_MBIM_SLOT *RspRing;

    PKTHREAD TxThread;
    PKTHREAD RxThread;

    volatile LONG64 TxEthFrames;
    volatile LONG64 TxIpv4Sent;
    volatile LONG64 TxArpReplies;
    volatile LONG64 TxDropped;
    volatile LONG64 RxQmapBatches;
    volatile LONG64 RxIpv4Delivered;
    volatile LONG64 RxDropped;

    volatile LONG MbimCmdRx;
    volatile LONG MbimRspTx;
    volatile LONG MbimFallback;
    volatile LONG MbimCmdDropped;
    volatile LONG MbimRspDropped;
} WWAN_STATE;

typedef struct {
    WWAN_STATE *S;
} WWAN_DEV_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(WWAN_DEV_CTX, WwanGetDevCtx);

typedef struct {
    WWAN_STATE *S;
    ULONG SessionId;
} WWAN_ADAPTER_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(WWAN_ADAPTER_CTX, WwanGetAdapterCtx);

typedef struct {
    WWAN_STATE *S;
    ULONG SessionId;
    BOOLEAN IsRx;
    const NET_RING_COLLECTION *Rings;
    NET_EXTENSION VaExt;
} WWAN_QUEUE_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(WWAN_QUEUE_CTX, WwanGetQueueCtx);

static ULONG Rd32Le(const UCHAR *p) {
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

static VOID Wr32Le(UCHAR *p, ULONG v) {
    p[0] = (UCHAR)(v & 0xFFu);
    p[1] = (UCHAR)((v >> 8) & 0xFFu);
    p[2] = (UCHAR)((v >> 16) & 0xFFu);
    p[3] = (UCHAR)((v >> 24) & 0xFFu);
}

static VOID Wr16Le(UCHAR *p, USHORT v) {
    p[0] = (UCHAR)(v & 0xFFu);
    p[1] = (UCHAR)((v >> 8) & 0xFFu);
}

static VOID WwanSleepMs(ULONG ms) {
    LARGE_INTEGER dt;
    dt.QuadPart = -10000LL * (LONGLONG)ms;
    KeDelayExecutionThread(KernelMode, FALSE, &dt);
}

static BOOLEAN WwanPushMbimRsp(WWAN_STATE *s, const UCHAR *data, ULONG len) {
    if (!s || !s->RspRing || !data || len == 0u || len > QCOM_WWAN_MBIM_MAX_FRAG) return FALSE;
    BOOLEAN pushed = FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    ULONG next = (s->RspHead + 1u) % WWAN_MBIM_SLOTS;
    if (next != s->RspTail) {
        RtlCopyMemory(s->RspRing[s->RspHead].Bytes, data, len);
        s->RspRing[s->RspHead].Length = len;
        s->RspHead = next;
        pushed = TRUE;
    }
    KeReleaseSpinLock(&s->Lock, irql);
    if (pushed) {
        InterlockedIncrement(&s->MbimRspTx);
        MbbDeviceResponseAvailable(s->Device);
    } else {
        InterlockedIncrement(&s->MbimRspDropped);
    }
    return pushed;
}

static BOOLEAN WwanPopMbimRsp(WWAN_STATE *s, UCHAR *out, ULONG cap, ULONG *out_len, BOOLEAN *more_avail) {
    *out_len = 0u;
    *more_avail = FALSE;
    if (!s || !s->RspRing) return FALSE;
    BOOLEAN popped = FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    if (s->RspTail != s->RspHead) {
        WWAN_MBIM_SLOT *slot = &s->RspRing[s->RspTail];
        ULONG n = slot->Length <= cap ? slot->Length : cap;
        RtlCopyMemory(out, slot->Bytes, n);
        *out_len = n;
        s->RspTail = (s->RspTail + 1u) % WWAN_MBIM_SLOTS;
        *more_avail = (s->RspTail != s->RspHead) ? TRUE : FALSE;
        popped = TRUE;
    }
    KeReleaseSpinLock(&s->Lock, irql);
    return popped;
}

static BOOLEAN WwanPushMbimCmd(WWAN_STATE *s, const UCHAR *data, ULONG len) {
    if (!s || !s->CmdRing || !data || len == 0u || len > QCOM_WWAN_MBIM_MAX_FRAG) return FALSE;
    BOOLEAN pushed = FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    ULONG next = (s->CmdHead + 1u) % WWAN_MBIM_SLOTS;
    if (next != s->CmdTail) {
        RtlCopyMemory(s->CmdRing[s->CmdHead].Bytes, data, len);
        s->CmdRing[s->CmdHead].Length = len;
        s->CmdHead = next;
        pushed = TRUE;
    }
    KeReleaseSpinLock(&s->Lock, irql);
    if (pushed) {
        InterlockedIncrement(&s->MbimCmdRx);
        KeSetEvent(&s->CmdEvent, IO_NO_INCREMENT, FALSE);
    } else {
        InterlockedIncrement(&s->MbimCmdDropped);
    }
    return pushed;
}

static BOOLEAN WwanPopMbimCmd(WWAN_STATE *s, UCHAR *out, ULONG cap, ULONG *out_len) {
    *out_len = 0u;
    if (!s || !s->CmdRing) return FALSE;
    BOOLEAN popped = FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    if (s->CmdTail != s->CmdHead) {
        WWAN_MBIM_SLOT *slot = &s->CmdRing[s->CmdTail];
        ULONG n = slot->Length <= cap ? slot->Length : cap;
        RtlCopyMemory(out, slot->Bytes, n);
        *out_len = n;
        s->CmdTail = (s->CmdTail + 1u) % WWAN_MBIM_SLOTS;
        popped = TRUE;
    }
    KeReleaseSpinLock(&s->Lock, irql);
    return popped;
}

static VOID WwanHandleFallbackMbim(WWAN_STATE *s, const UCHAR *req, ULONG len) {
    if (len < 12u) return;
    ULONG msg_type = Rd32Le(req + 0u);
    ULONG txn_id = Rd32Le(req + 8u);
    UCHAR rsp[512];
    RtlZeroMemory(rsp, sizeof(rsp));
    InterlockedIncrement(&s->MbimFallback);

    if (msg_type == MBIM_OPEN_MSG || msg_type == MBIM_CLOSE_MSG) {
        Wr32Le(rsp + 0u, msg_type == MBIM_OPEN_MSG ? MBIM_OPEN_DONE : MBIM_CLOSE_DONE);
        Wr32Le(rsp + 4u, 16u);
        Wr32Le(rsp + 8u, txn_id);
        Wr32Le(rsp + 12u, MBIM_STATUS_SUCCESS);
        WwanPushMbimRsp(s, rsp, 16u);
        return;
    }
    if (msg_type != MBIM_COMMAND_MSG || len < 48u) return;

    const UCHAR *uuid = req + 20u;
    ULONG cid = Rd32Le(req + 36u);
    ULONG status = MBIM_STATUS_NOT_INIT;
    ULONG info_len = 0u;
    UCHAR *info = rsp + 48u;

    if (RtlEqualMemory(uuid, kUuidBasicConnect, 16u)) {
        if (cid == 1u) {  
            Wr32Le(info + 0u, 1u);           
            Wr32Le(info + 4u, 1u);           
            Wr32Le(info + 8u, 1u);           
            Wr32Le(info + 12u, 2u);          
            Wr32Le(info + 16u, 0x00000060u); 
            Wr32Le(info + 20u, 0x00000003u); 
            Wr32Le(info + 24u, 0x00000001u); 
            Wr32Le(info + 28u, 4u);          
            status = MBIM_STATUS_SUCCESS;
            info_len = 64u;
        } else if (cid == 2u) {  
            Wr32Le(info + 0u, 0u);           
            status = MBIM_STATUS_SUCCESS;
            info_len = 28u;
        } else if (cid == 3u) {  
            Wr32Le(info + 0u, 1u);           
            Wr32Le(info + 4u, 0u);           
            status = MBIM_STATUS_SUCCESS;
            info_len = 8u;
        } else if (cid == 16u) {  
             
            Wr32Le(info + 0u, 3u);   
            Wr32Le(info + 4u, 0u);   
             
            ULONG off0 = 32u;
            ULONG sz0 = 24u + 16u * 4u;  
            ULONG off1 = off0 + sz0;
            ULONG sz1 = 24u + 5u * 4u;   
            ULONG off2 = off1 + sz1;
            ULONG sz2 = 24u + 6u * 4u;   
            Wr32Le(info + 8u, off0);  Wr32Le(info + 12u, sz0);
            Wr32Le(info + 16u, off1); Wr32Le(info + 20u, sz1);
            Wr32Le(info + 24u, off2); Wr32Le(info + 28u, sz2);

            static const ULONG kBcCids[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 19, 20 };
            RtlCopyMemory(info + off0, kUuidBasicConnect, 16u);
            Wr32Le(info + off0 + 20u, 16u);
            for (ULONG i = 0; i < 16u; i++) Wr32Le(info + off0 + 24u + i * 4u, kBcCids[i]);

            static const ULONG kSmsCids[5] = { 1, 2, 3, 4, 5 };
            RtlCopyMemory(info + off1, kUuidSms, 16u);
            Wr32Le(info + off1 + 20u, 5u);
            for (ULONG i = 0; i < 5u; i++) Wr32Le(info + off1 + 24u + i * 4u, kSmsCids[i]);

            static const ULONG kExtCids[6] = { 1, 5, 6, 7, 8, 15 };
            RtlCopyMemory(info + off2, kUuidMsBasicConnectExt, 16u);
            Wr32Le(info + off2 + 20u, 6u);
            for (ULONG i = 0; i < 6u; i++) Wr32Le(info + off2 + 24u + i * 4u, kExtCids[i]);

            status = MBIM_STATUS_SUCCESS;
            info_len = off2 + sz2;
        }
    } else if (RtlEqualMemory(uuid, kUuidMsBasicConnectExt, 16u)) {
        if (cid == 5u) {  
            Wr32Le(info + 0u, 1u);  
            Wr32Le(info + 4u, 2u);  
            Wr32Le(info + 8u, 1u);  
            Wr32Le(info + 12u, 0x87500001u);
            Wr32Le(info + 16u, 0u);
            status = MBIM_STATUS_SUCCESS;
            info_len = 20u;
        } else if (cid == 15u) {  
            Wr16Le(info + 0u, 0x0100u);
            Wr16Le(info + 2u, 0x0200u);
            status = MBIM_STATUS_SUCCESS;
            info_len = 4u;
        }
    }

    ULONG total = 48u + info_len;
    Wr32Le(rsp + 0u, MBIM_COMMAND_DONE);
    Wr32Le(rsp + 4u, total);
    Wr32Le(rsp + 8u, txn_id);
    Wr32Le(rsp + 12u, 1u);  
    Wr32Le(rsp + 16u, 0u);  
    RtlCopyMemory(rsp + 20u, uuid, 16u);
    Wr32Le(rsp + 36u, cid);
    Wr32Le(rsp + 40u, status);
    Wr32Le(rsp + 44u, info_len);
    WwanPushMbimRsp(s, rsp, total);
}

static VOID WwanSendMbimFragment(WDFDEVICE device, MBBREQUEST send_req) {
    WWAN_STATE *s = WwanGetDevCtx(device)->S;
    size_t len = 0;
    PVOID buf = MbbRequestGetBuffer(send_req, &len);
    if (!s || !buf || len == 0 || len > QCOM_WWAN_MBIM_MAX_FRAG) {
        MbbRequestComplete(send_req, STATUS_INVALID_PARAMETER);
        return;
    }

    if (InterlockedCompareExchange(&s->ServiceAttached, 0, 0) != 0) {
        (VOID)WwanPushMbimCmd(s, (const UCHAR *)buf, (ULONG)len);
    } else {
        WwanHandleFallbackMbim(s, (const UCHAR *)buf, (ULONG)len);
    }
    MbbRequestComplete(send_req, STATUS_SUCCESS);
}

static VOID WwanReceiveMbimFragment(WDFDEVICE device, MBBREQUEST recv_req) {
    WWAN_STATE *s = WwanGetDevCtx(device)->S;
    size_t cap = 0;
    PVOID buf = MbbRequestGetBuffer(recv_req, &cap);
    if (!s || !buf || cap == 0) {
        MbbRequestCompleteWithInformation(recv_req, STATUS_INVALID_PARAMETER, 0);
        return;
    }

    ULONG got = 0;
    BOOLEAN more = FALSE;
    (VOID)WwanPopMbimRsp(s, (UCHAR *)buf, (ULONG)cap, &got, &more);
    MbbRequestCompleteWithInformation(recv_req, STATUS_SUCCESS, got);
    if (more) {
        MbbDeviceResponseAvailable(device);
    }
}

static VOID WwanSendDssData(WDFDEVICE device, DSS_SESSION_ID session_id, WDFMEMORY data) {
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(session_id);
    MbbDeviceSendDeviceServiceSessionDataComplete(data, STATUS_NOT_SUPPORTED);
}

static VOID WwanNotifyTx(WWAN_STATE *s) {
    NETPACKETQUEUE notify = NULL;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    if (s->TxQueue && s->TxRunning && s->TxArmed && ((s->TxHead + 1u) % WWAN_TX_SLOTS) != s->TxTail) {
        s->TxArmed = FALSE;
        notify = s->TxQueue;
        WdfObjectReference(notify);
    }
    KeReleaseSpinLock(&s->Lock, irql);
    if (notify) {
        NetTxQueueNotifyMoreCompletedPacketsAvailable(notify);
        WdfObjectDereference(notify);
    }
}

static VOID WwanEnqueueRxBatch(WWAN_STATE *s, const UCHAR *qmap_buf, ULONG qmap_len) {
    if (!s || !s->RxRing || !qmap_buf || qmap_len == 0u) return;

    ULONG delivered = 0u;
    ULONG dropped = 0u;
    NETPACKETQUEUE notify = NULL;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    if (s->LinkUp) {
        dm_u32 cur = 0u;
        while (cur + 4u <= qmap_len) {
            UCHAR flags = qmap_buf[cur], pad = flags & QCOM_QMAP_FLAG_PAD_MASK;
            ULONG size = ((ULONG)qmap_buf[cur + 2] << 8) | qmap_buf[cur + 3];
            cur += 4;
            if (flags & QCOM_QMAP_FLAG_NEXT_HDR) {
                for (ULONG hop = 0; hop < 8 && cur + 4 <= qmap_len; ++hop) {
                    cur += 4;
                    if (!(qmap_buf[cur - 4] & 1)) break;
                }
            }
            if (size < pad || size > qmap_len - cur) break;
            const UCHAR *ip = qmap_buf + cur;
            cur += size;
            size -= pad;
            if ((flags & QCOM_QMAP_FLAG_CMD) || size < 20 || size > WWAN_MAX_IP_FRAME) continue;
            UCHAR ver = (UCHAR)(ip[0] >> 4);
            if (ver != 4u && ver != 6u) continue;
            ULONG next = (s->RxHead + 1u) % WWAN_RX_SLOTS;
            if (next != s->RxTail) {
                WWAN_FRAME *slot = &s->RxRing[s->RxHead];
                RtlCopyMemory(slot->Bytes, ip, size);
                slot->Length = size;
                s->RxHead = next;
                delivered++;
            } else {
                dropped++;
            }
        }
        if (delivered > 0u && s->RxQueue && s->RxRunning && s->RxArmed) {
            s->RxArmed = FALSE;
            notify = s->RxQueue;
            WdfObjectReference(notify);
        }
    }
    KeReleaseSpinLock(&s->Lock, irql);

    if (notify) {
        NetRxQueueNotifyMoreReceivedPacketsAvailable(notify);
        WdfObjectDereference(notify);
    }
    if (delivered > 0u) InterlockedExchangeAdd64(&s->RxIpv4Delivered, (LONG64)delivered);
    if (dropped > 0u) InterlockedExchangeAdd64(&s->RxDropped, (LONG64)dropped);
}

static BOOLEAN WwanOpenModemHandle(WWAN_STATE *s, HANDLE *out_handle) {
    if (*out_handle) return TRUE;
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"\\Device\\QcomModem");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    IO_STATUS_BLOCK iosb;
    RtlZeroMemory(&iosb, sizeof(iosb));
    NTSTATUS status = ZwCreateFile(out_handle, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL,
                        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                        FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(status)) *out_handle = NULL;
    InterlockedExchange(&s->LastModemStatus, status);
    InterlockedExchange(&s->ModemConnected, NT_SUCCESS(status));
    return NT_SUCCESS(status);
}

C_ASSERT(WWAN_MAX_IP_FRAME + 8 <= QCOM_MODEM_MAX_IPA_TX);

static ULONG WwanPackFrame(UCHAR *out, const WWAN_FRAME *frame, ULONG mux, ULONG aggr) {
    ULONG size = frame->Length, header = aggr == 5 ? 4 : 8;
    if (size < 20 || size > WWAN_MAX_IP_FRAME) return 0;
    out[0] = header == 4 ? 0 : QCOM_QMAP_FLAG_NEXT_HDR;
    out[1] = (UCHAR)(mux ? mux : 1);
    out[2] = (UCHAR)(size >> 8);
    out[3] = (UCHAR)size;
    if (header == 8) {
        out[4] = QCOM_QMAPV5_HDR_TYPE_CSUM;
        out[5] = out[6] = out[7] = 0;
    }
    RtlCopyMemory(out + header, frame->Bytes, size);
    return header + size;
}

static VOID WwanTxThreadFn(PVOID ctx) {
    WWAN_STATE *s = (WWAN_STATE *)ctx;
    UCHAR *qmap_buf = (UCHAR *)ExAllocatePool2(POOL_FLAG_NON_PAGED, QCOM_MODEM_MAX_IPA_TX, WWAN_TAG);
    HANDLE hmod = NULL;
    if (!qmap_buf) {
        PsTerminateSystemThread(STATUS_INSUFFICIENT_RESOURCES);
        return;
    }

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);

    while (!InterlockedCompareExchange(&s->Stopping, 0, 0)) {
        ULONG qlen = 0;
        KIRQL irql;
        KeAcquireSpinLock(&s->Lock, &irql);
        if (s->TxRing && s->TxTail != s->TxHead) {
            qlen = WwanPackFrame(qmap_buf, &s->TxRing[s->TxTail], s->MuxId, s->AggrProto);
            s->TxTail = (s->TxTail + 1u) % WWAN_TX_SLOTS;
        }
        KeReleaseSpinLock(&s->Lock, irql);

        if (!qlen) {
            LARGE_INTEGER to;
            to.QuadPart = -10000LL * 50LL;
            KeWaitForSingleObject(&s->TxEvent, Executive, KernelMode, FALSE, &to);
            continue;
        }

        WwanNotifyTx(s);
        InterlockedIncrement64(&s->TxEthFrames);

        if (WwanOpenModemHandle(s, &hmod)) {
            NTSTATUS st = STATUS_DEVICE_BUSY;
            for (ULONG attempt = 0; attempt < 20u; attempt++) {
                IO_STATUS_BLOCK iosb;
                RtlZeroMemory(&iosb, sizeof(iosb));
                st = ZwDeviceIoControlFile(hmod, NULL, NULL, NULL, &iosb,
                                           QCOM_MODEM_IPA_TX_IOCTL,
                                           qmap_buf, qlen, NULL, 0);
                if (st != STATUS_DEVICE_BUSY) break;
                if (InterlockedCompareExchange(&s->Stopping, 0, 0)) break;
                KeStallExecutionProcessor(50);
            }
            InterlockedExchange(&s->LastModemStatus, (LONG)st);
            if (NT_SUCCESS(st)) {
                InterlockedIncrement64(&s->TxIpv4Sent);
            } else {
                InterlockedIncrement64(&s->TxDropped);
                if (st == STATUS_DEVICE_NOT_READY || st == STATUS_INVALID_HANDLE) {
                    ZwClose(hmod);
                    hmod = NULL;
                    InterlockedExchange(&s->ModemConnected, 0);
                }
            }
        } else {
            InterlockedIncrement64(&s->TxDropped);
        }
    }

    if (hmod) ZwClose(hmod);
    ExFreePoolWithTag(qmap_buf, WWAN_TAG);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID WwanRxThreadFn(PVOID ctx) {
    WWAN_STATE *s = (WWAN_STATE *)ctx;
    QCOM_MODEM_IPA_RX_REP *rx_rep = (QCOM_MODEM_IPA_RX_REP *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rx_rep), WWAN_TAG);
    HANDLE hmod = NULL;

    if (!rx_rep) {
        PsTerminateSystemThread(STATUS_INSUFFICIENT_RESOURCES);
        return;
    }

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);

    while (!InterlockedCompareExchange(&s->Stopping, 0, 0)) {
        if (!WwanOpenModemHandle(s, &hmod)) {
            WwanSleepMs(200);
            continue;
        }
        QCOM_MODEM_RX_REQ req;
        req.TimeoutMs = 100u;
        req.Reserved = 0u;
        IO_STATUS_BLOCK iosb;
        RtlZeroMemory(&iosb, sizeof(iosb));
        NTSTATUS st = ZwDeviceIoControlFile(hmod, NULL, NULL, NULL, &iosb,
                                            QCOM_MODEM_IPA_RX_IOCTL,
                                            &req, sizeof(req), rx_rep, sizeof(*rx_rep));
        if (st == STATUS_TIMEOUT || st == STATUS_IO_TIMEOUT) continue;
        if (!NT_SUCCESS(st)) {
            InterlockedExchange(&s->LastModemStatus, (LONG)st);
            if (st != STATUS_DEVICE_NOT_READY) {
                ZwClose(hmod);
                hmod = NULL;
                InterlockedExchange(&s->ModemConnected, 0);
            }
            WwanSleepMs(100);
            continue;
        }

        if (rx_rep->Bytes == 0u || rx_rep->Bytes > QCOM_MODEM_MAX_IPA_RX) continue;
        InterlockedIncrement64(&s->RxQmapBatches);
        WwanEnqueueRxBatch(s, rx_rep->Data, rx_rep->Bytes);
    }

    if (hmod) ZwClose(hmod);
    ExFreePoolWithTag(rx_rep, WWAN_TAG);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID WwanStopWorkersLocked(WWAN_STATE *s) {
    InterlockedExchange(&s->Stopping, 1);
    KeSetEvent(&s->TxEvent, IO_NO_INCREMENT, FALSE);
    if (s->TxThread) {
        KeWaitForSingleObject(s->TxThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(s->TxThread);
        s->TxThread = NULL;
    }
    if (s->RxThread) {
        KeWaitForSingleObject(s->RxThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(s->RxThread);
        s->RxThread = NULL;
    }
    InterlockedExchange(&s->ModemConnected, 0);
}

static NTSTATUS WwanStartWorkersLocked(WWAN_STATE *s) {
    if (s->TxThread && s->RxThread) return STATUS_SUCCESS;
    InterlockedExchange(&s->Stopping, 0);

    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    HANDLE htx = NULL, hrx = NULL;
    NTSTATUS st = PsCreateSystemThread(&htx, THREAD_ALL_ACCESS, &oa, NULL, NULL, WwanTxThreadFn, s);
    if (!NT_SUCCESS(st)) return st;
    st = ObReferenceObjectByHandle(htx, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&s->TxThread, NULL);
    ZwClose(htx);
    if (!NT_SUCCESS(st)) {
        s->TxThread = NULL;
        WwanStopWorkersLocked(s);
        return st;
    }

    st = PsCreateSystemThread(&hrx, THREAD_ALL_ACCESS, &oa, NULL, NULL, WwanRxThreadFn, s);
    if (!NT_SUCCESS(st)) {
        WwanStopWorkersLocked(s);
        return st;
    }
    st = ObReferenceObjectByHandle(hrx, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&s->RxThread, NULL);
    ZwClose(hrx);
    if (!NT_SUCCESS(st)) {
        s->RxThread = NULL;
        WwanStopWorkersLocked(s);
        return st;
    }
    return STATUS_SUCCESS;
}

static VOID WwanReturnAllPackets(WWAN_QUEUE_CTX *q) {
    NET_RING *pr = NetRingCollectionGetPacketRing(q->Rings);
    NET_RING *fr = NetRingCollectionGetFragmentRing(q->Rings);
    while (pr->BeginIndex != pr->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
        pkt->Ignore = 1;
        pkt->FragmentCount = 0;
        pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
    }
    fr->BeginIndex = fr->EndIndex;
}

static VOID WwanQueueStart(NETPACKETQUEUE queue) {
    WWAN_QUEUE_CTX *q = WwanGetQueueCtx(queue);
    if (q->SessionId != 0u) return;
    KIRQL irql;
    KeAcquireSpinLock(&q->S->Lock, &irql);
    if (q->IsRx) q->S->RxRunning = TRUE;
    else q->S->TxRunning = TRUE;
    KeReleaseSpinLock(&q->S->Lock, irql);
}

static VOID WwanQueueStop(NETPACKETQUEUE queue) {
    WWAN_QUEUE_CTX *q = WwanGetQueueCtx(queue);
    if (q->SessionId != 0u) return;
    KIRQL irql;
    KeAcquireSpinLock(&q->S->Lock, &irql);
    if (q->IsRx) { q->S->RxRunning = FALSE; q->S->RxArmed = FALSE; }
    else { q->S->TxRunning = FALSE; q->S->TxArmed = FALSE; }
    KeReleaseSpinLock(&q->S->Lock, irql);
}

static VOID WwanQueueCleanup(WDFOBJECT obj) {
    WWAN_QUEUE_CTX *q = WwanGetQueueCtx((NETPACKETQUEUE)obj);
    if (!q || !q->S || q->SessionId != 0u) return;
    KIRQL irql;
    KeAcquireSpinLock(&q->S->Lock, &irql);
    if (q->IsRx) {
        if (q->S->RxQueue == (NETPACKETQUEUE)obj) q->S->RxQueue = NULL;
        q->S->RxRunning = FALSE;
        q->S->RxArmed = FALSE;
    } else {
        if (q->S->TxQueue == (NETPACKETQUEUE)obj) q->S->TxQueue = NULL;
        q->S->TxRunning = FALSE;
        q->S->TxArmed = FALSE;
    }
    KeReleaseSpinLock(&q->S->Lock, irql);
}

static VOID WwanQueueNotify(NETPACKETQUEUE queue, BOOLEAN enabled) {
    WWAN_QUEUE_CTX *q = WwanGetQueueCtx(queue);
    if (q->SessionId != 0u) return;
    WWAN_STATE *s = q->S;
    BOOLEAN ready = FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    if (q->IsRx) {
        s->RxArmed = enabled;
        if (enabled && s->RxRunning && s->RxHead != s->RxTail) {
            s->RxArmed = FALSE;
            ready = TRUE;
        }
    } else {
        s->TxArmed = enabled;
        if (enabled && s->TxRunning && ((s->TxHead + 1u) % WWAN_TX_SLOTS) != s->TxTail) {
            s->TxArmed = FALSE;
            ready = TRUE;
        }
    }
    KeReleaseSpinLock(&s->Lock, irql);
    if (ready) {
        if (q->IsRx) NetRxQueueNotifyMoreReceivedPacketsAvailable(queue);
        else NetTxQueueNotifyMoreCompletedPacketsAvailable(queue);
    }
}

static VOID WwanQueueCancel(NETPACKETQUEUE queue) {
    WWAN_QUEUE_CTX *q = WwanGetQueueCtx(queue);
    WwanQueueStop(queue);
    WwanReturnAllPackets(q);
    if (q->SessionId != 0u) return;
    KIRQL irql;
    KeAcquireSpinLock(&q->S->Lock, &irql);
    if (q->IsRx) q->S->RxHead = q->S->RxTail = 0u;
    else q->S->TxHead = q->S->TxTail = 0u;
    KeReleaseSpinLock(&q->S->Lock, irql);
}

static VOID WwanQueueAdvance(NETPACKETQUEUE queue) {
    WWAN_QUEUE_CTX *q = WwanGetQueueCtx(queue);
    WWAN_STATE *s = q->S;
    NET_RING *pr = NetRingCollectionGetPacketRing(q->Rings);
    NET_RING *fr = NetRingCollectionGetFragmentRing(q->Rings);

    if (q->SessionId != 0u) {
        if (!q->IsRx) WwanReturnAllPackets(q);
        return;
    }

    BOOLEAN kick_tx = FALSE;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    if (q->IsRx) {
        if (!s->RxRunning || !s->RxRing) {
            KeReleaseSpinLock(&s->Lock, irql);
            return;
        }
        while (pr->BeginIndex != pr->EndIndex && fr->BeginIndex != fr->EndIndex && s->RxHead != s->RxTail) {
            NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
            NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fr->BeginIndex);
            PVOID va = NetExtensionGetFragmentVirtualAddress(&q->VaExt, fr->BeginIndex)->VirtualAddress;
            WWAN_FRAME *slot = &s->RxRing[s->RxTail];

            RtlZeroMemory(pkt, sizeof(*pkt));
            pkt->FragmentIndex = fr->BeginIndex;
            pkt->FragmentCount = 1;
            pkt->Layout.Layer2Type = NetPacketLayer2TypeNull;
            pkt->Layout.Layer2HeaderLength = 0;
            if (slot->Length >= 20u && (slot->Bytes[0] >> 4) == 4u) {
                pkt->Layout.Layer3Type = NetPacketLayer3TypeIPv4UnspecifiedOptions;
            } else if (slot->Length >= 40u && (slot->Bytes[0] >> 4) == 6u) {
                pkt->Layout.Layer3Type = NetPacketLayer3TypeIPv6UnspecifiedExtensions;
            }
            if (!va || frag->Capacity < slot->Length) {
                pkt->Ignore = 1;
                frag->ValidLength = 0;
            } else {
                RtlCopyMemory(va, slot->Bytes, slot->Length);
                frag->Offset = 0;
                frag->ValidLength = slot->Length;
            }
            s->RxTail = (s->RxTail + 1u) % WWAN_RX_SLOTS;
            fr->BeginIndex = NetRingIncrementIndex(fr, fr->BeginIndex);
            pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
        }
    } else {
        if (!s->TxRunning || !s->TxRing) {
            KeReleaseSpinLock(&s->Lock, irql);
            return;
        }
        while (pr->BeginIndex != pr->EndIndex) {
            ULONG next = (s->TxHead + 1u) % WWAN_TX_SLOTS;
            if (next == s->TxTail) break;

            NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
            BOOLEAN bad = (pkt->Ignore || pkt->FragmentCount == 0 || pkt->FragmentCount > 16 || !s->LinkUp);
            ULONG size = 0u;
            ULONG idx = pkt->FragmentIndex;
            WWAN_FRAME *slot = &s->TxRing[s->TxHead];

            for (ULONG i = 0; !bad && i < pkt->FragmentCount; i++) {
                if (idx >= fr->NumberOfElements) { bad = TRUE; break; }
                NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, idx);
                PVOID va = NetExtensionGetFragmentVirtualAddress(&q->VaExt, idx)->VirtualAddress;
                ULONG len = (ULONG)frag->ValidLength;
                ULONG off = (ULONG)frag->Offset;
                if (!va || off > frag->Capacity || len > frag->Capacity - off || len > WWAN_MAX_IP_FRAME - size) {
                    bad = TRUE;
                    break;
                }
                if (len > 0u) {
                    RtlCopyMemory(slot->Bytes + size, (const UCHAR *)va + off, len);
                    size += len;
                }
                idx = NetRingIncrementIndex(fr, idx);
            }
            if (!bad && size >= 20u && ((slot->Bytes[0] >> 4) == 4u || (slot->Bytes[0] >> 4) == 6u)) {
                slot->Length = size;
                s->TxHead = next;
                kick_tx = TRUE;
            } else {
                pkt->Ignore = 1;
            }
            if (pkt->FragmentIndex < fr->NumberOfElements && pkt->FragmentCount <= fr->NumberOfElements) {
                fr->BeginIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, pkt->FragmentCount);
            }
            pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
        }
    }
    KeReleaseSpinLock(&s->Lock, irql);
    if (kick_tx) KeSetEvent(&s->TxEvent, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS WwanCreateQueueCommon(NETADAPTER adapter, PVOID init, BOOLEAN is_rx) {
    WWAN_ADAPTER_CTX *actx = WwanGetAdapterCtx(adapter);
    WWAN_STATE *s = actx->S;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, WWAN_QUEUE_CTX);
    attr.EvtCleanupCallback = WwanQueueCleanup;

    NET_PACKET_QUEUE_CONFIG cfg;
    NET_PACKET_QUEUE_CONFIG_INIT(&cfg, WwanQueueAdvance, WwanQueueNotify, WwanQueueCancel);
    cfg.EvtStart = WwanQueueStart;
    cfg.EvtStop = WwanQueueStop;

    NETPACKETQUEUE queue = NULL;
    NTSTATUS st = is_rx
        ? NetRxQueueCreate((NETRXQUEUE_INIT *)init, &attr, &cfg, &queue)
        : NetTxQueueCreate((NETTXQUEUE_INIT *)init, &attr, &cfg, &queue);
    if (!NT_SUCCESS(st)) return st;

    WWAN_QUEUE_CTX *q = WwanGetQueueCtx(queue);
    q->S = s;
    q->SessionId = actx->SessionId;
    q->IsRx = is_rx;
    q->Rings = is_rx ? NetRxQueueGetRingCollection(queue) : NetTxQueueGetRingCollection(queue);

    NET_EXTENSION_QUERY query;
    NET_EXTENSION_QUERY_INIT(&query,
                             NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
                             NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1,
                             NetExtensionTypeFragment);
    if (is_rx) NetRxQueueGetExtension(queue, &query, &q->VaExt);
    else NetTxQueueGetExtension(queue, &query, &q->VaExt);

    if (actx->SessionId == 0u) {
        KIRQL irql;
        KeAcquireSpinLock(&s->Lock, &irql);
        if (is_rx) s->RxQueue = queue;
        else s->TxQueue = queue;
        KeReleaseSpinLock(&s->Lock, irql);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS WwanCreateTxQueue(NETADAPTER adapter, NETTXQUEUE_INIT *init) {
    return WwanCreateQueueCommon(adapter, init, FALSE);
}

static NTSTATUS WwanCreateRxQueue(NETADAPTER adapter, NETRXQUEUE_INIT *init) {
    return WwanCreateQueueCommon(adapter, init, TRUE);
}

static VOID WwanAdapterCleanup(WDFOBJECT obj) {
    WWAN_ADAPTER_CTX *actx = WwanGetAdapterCtx((NETADAPTER)obj);
    if (!actx || !actx->S) return;
    WWAN_STATE *s = actx->S;
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    if (actx->SessionId < WWAN_MAX_SESSIONS && s->Adapters[actx->SessionId] == (NETADAPTER)obj) {
        s->Adapters[actx->SessionId] = NULL;
        if (s->AdapterCount > 0u) s->AdapterCount--;
    }
    KeReleaseSpinLock(&s->Lock, irql);
}

static NTSTATUS WwanCreateAdapter(WDFDEVICE device, NETADAPTER_INIT *adapter_init) {
    WWAN_STATE *s = WwanGetDevCtx(device)->S;
    if (!s || !adapter_init) return STATUS_INVALID_PARAMETER;

    NET_ADAPTER_DATAPATH_CALLBACKS dp;
    NET_ADAPTER_DATAPATH_CALLBACKS_INIT(&dp, WwanCreateTxQueue, WwanCreateRxQueue);
    NetAdapterInitSetDatapathCallbacks(adapter_init, &dp);

    WDF_OBJECT_ATTRIBUTES aattr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&aattr, WWAN_ADAPTER_CTX);
    aattr.EvtCleanupCallback = WwanAdapterCleanup;

    NETADAPTER adapter = NULL;
    NTSTATUS st = NetAdapterCreate(adapter_init, &aattr, &adapter);
    if (!NT_SUCCESS(st)) return st;

    st = MbbAdapterInitialize(adapter);
    if (!NT_SUCCESS(st)) return st;

    ULONG sid = MbbAdapterGetSessionId(adapter);
    WWAN_ADAPTER_CTX *actx = WwanGetAdapterCtx(adapter);
    actx->S = s;
    actx->SessionId = sid;

    NET_ADAPTER_LINK_LAYER_CAPABILITIES ll;
    NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(&ll, WWAN_LINK_SPEED_BPS, WWAN_LINK_SPEED_BPS);
    NetAdapterSetLinkLayerCapabilities(adapter, &ll);
    NetAdapterSetLinkLayerMtuSize(adapter, 1500u);

    NET_ADAPTER_TX_CAPABILITIES tx;
    NET_ADAPTER_TX_CAPABILITIES_INIT(&tx, 1u);
    tx.MaximumNumberOfFragments = 16u;

    NET_ADAPTER_RX_CAPABILITIES rx;
    NET_ADAPTER_RX_CAPABILITIES_INIT_SYSTEM_MANAGED(&rx, WWAN_MAX_IP_FRAME, 1u);
    NetAdapterSetDataPathCapabilities(adapter, &tx, &rx);

    NET_ADAPTER_LINK_STATE ls;
    NET_ADAPTER_LINK_STATE_INIT_DISCONNECTED(&ls);
    NetAdapterSetLinkState(adapter, &ls);

    st = NetAdapterStart(adapter);
    if (!NT_SUCCESS(st)) return st;

    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    if (sid < WWAN_MAX_SESSIONS) {
        if (!s->Adapters[sid]) s->AdapterCount++;
        s->Adapters[sid] = adapter;
    }
    KeReleaseSpinLock(&s->Lock, irql);
    return STATUS_SUCCESS;
}

static VOID WwanIoControl(WDFQUEUE queue, WDFREQUEST request, size_t out_len, size_t in_len, ULONG code) {
    WWAN_STATE *s = WwanGetDevCtx(WdfIoQueueGetDevice(queue))->S;
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    size_t info = 0;

    if (code == QCOM_WWAN_SET_LINK_IOCTL) {
        QCOM_WWAN_LINK_CFG *cfg = NULL;
        st = WdfRequestRetrieveInputBuffer(request, sizeof(*cfg), (PVOID *)&cfg, NULL);
        if (NT_SUCCESS(st)) {
            KeWaitForSingleObject(&s->StateMutex, Executive, KernelMode, FALSE, NULL);
            NETADAPTER ad = NULL;
            KIRQL irql;
            KeAcquireSpinLock(&s->Lock, &irql);
            ad = s->Adapters[0];
            if (ad) WdfObjectReference(ad);
            KeReleaseSpinLock(&s->Lock, irql);

            if (cfg->LinkUp) {
                KeAcquireSpinLock(&s->Lock, &irql);
                s->Ipv4HostOrder = cfg->Ipv4HostOrder;
                s->GwHostOrder = cfg->GwHostOrder;
                s->Mtu = (cfg->Mtu >= 576u && cfg->Mtu <= 1500u) ? cfg->Mtu : 1500u;
                s->MuxId = cfg->MuxId ? cfg->MuxId : 1u;
                s->AggrProto = cfg->AggrProto ? cfg->AggrProto : QCOM_WDA_AGGR_QMAPV5;
                s->LinkUp = TRUE;
                KeReleaseSpinLock(&s->Lock, irql);

                st = WwanStartWorkersLocked(s);
                if (NT_SUCCESS(st) && ad) {
                     
                    NET_ADAPTER_LINK_STATE ls;
                    NET_ADAPTER_LINK_STATE_INIT(&ls, WWAN_LINK_SPEED_BPS,
                                                MediaConnectStateConnected,
                                                MediaDuplexStateFull,
                                                NetAdapterPauseFunctionTypeUnsupported,
                                                NetAdapterAutoNegotiationFlagNone);
                    NetAdapterSetLinkState(ad, &ls);
                } else if (!NT_SUCCESS(st)) {
                    KeAcquireSpinLock(&s->Lock, &irql);
                    s->LinkUp = FALSE;
                    KeReleaseSpinLock(&s->Lock, irql);
                }
            } else {
                if (ad) {
                    NET_ADAPTER_LINK_STATE ls;
                    NET_ADAPTER_LINK_STATE_INIT_DISCONNECTED(&ls);
                    NetAdapterSetLinkState(ad, &ls);
                }
                KeAcquireSpinLock(&s->Lock, &irql);
                s->LinkUp = FALSE;
                s->TxHead = s->TxTail = 0u;
                s->RxHead = s->RxTail = 0u;
                KeReleaseSpinLock(&s->Lock, irql);
                WwanStopWorkersLocked(s);
                st = STATUS_SUCCESS;
            }
            if (ad) WdfObjectDereference(ad);
            KeReleaseMutex(&s->StateMutex, FALSE);
        }
    } else if (code == QCOM_WWAN_GET_STATS_IOCTL) {
        QCOM_WWAN_STATS *out = NULL;
        st = WdfRequestRetrieveOutputBuffer(request, sizeof(*out), (PVOID *)&out, NULL);
        if (NT_SUCCESS(st)) {
            RtlZeroMemory(out, sizeof(*out));
            out->Size = sizeof(*out);
            KIRQL irql;
            KeAcquireSpinLock(&s->Lock, &irql);
            out->LinkUp = s->LinkUp ? 1u : 0u;
            out->Ipv4HostOrder = s->Ipv4HostOrder;
            out->GwHostOrder = s->GwHostOrder;
            out->Mtu = s->Mtu;
            out->MuxId = s->MuxId;
            out->AggrProto = s->AggrProto;
            out->AdapterCount = s->AdapterCount;
            KeReleaseSpinLock(&s->Lock, irql);
            out->ModemConnected = (dm_u32)InterlockedCompareExchange(&s->ModemConnected, 0, 0);
            out->LastModemStatus = (dm_i32)InterlockedCompareExchange(&s->LastModemStatus, 0, 0);
            out->ServiceAttached = (dm_u32)InterlockedCompareExchange(&s->ServiceAttached, 0, 0);
            out->TxEthFrames = (dm_u64)InterlockedCompareExchange64(&s->TxEthFrames, 0, 0);
            out->TxIpv4Sent = (dm_u64)InterlockedCompareExchange64(&s->TxIpv4Sent, 0, 0);
            out->TxArpReplies = (dm_u64)InterlockedCompareExchange64(&s->TxArpReplies, 0, 0);
            out->TxDropped = (dm_u64)InterlockedCompareExchange64(&s->TxDropped, 0, 0);
            out->RxQmapBatches = (dm_u64)InterlockedCompareExchange64(&s->RxQmapBatches, 0, 0);
            out->RxIpv4Delivered = (dm_u64)InterlockedCompareExchange64(&s->RxIpv4Delivered, 0, 0);
            out->RxDropped = (dm_u64)InterlockedCompareExchange64(&s->RxDropped, 0, 0);
            out->MbimCmdRx = (dm_u32)InterlockedCompareExchange(&s->MbimCmdRx, 0, 0);
            out->MbimRspTx = (dm_u32)InterlockedCompareExchange(&s->MbimRspTx, 0, 0);
            out->MbimFallback = (dm_u32)InterlockedCompareExchange(&s->MbimFallback, 0, 0);
            out->MbimCmdDropped = (dm_u32)InterlockedCompareExchange(&s->MbimCmdDropped, 0, 0);
            out->MbimRspDropped = (dm_u32)InterlockedCompareExchange(&s->MbimRspDropped, 0, 0);
            info = sizeof(*out);
        }
    } else if (code == QCOM_WWAN_MBIM_ATTACH_IOCTL) {
        QCOM_WWAN_MBIM_ATTACH_REQ *req = NULL;
        st = WdfRequestRetrieveInputBuffer(request, sizeof(*req), (PVOID *)&req, NULL);
        if (NT_SUCCESS(st)) {
            InterlockedExchange(&s->ServiceAttached, req->Attach ? 1 : 0);
            if (!req->Attach) {
                KIRQL irql;
                KeAcquireSpinLock(&s->Lock, &irql);
                s->CmdHead = s->CmdTail = 0u;
                KeReleaseSpinLock(&s->Lock, irql);
                KeSetEvent(&s->CmdEvent, IO_NO_INCREMENT, FALSE);
            }
            st = STATUS_SUCCESS;
        }
    } else if (code == QCOM_WWAN_MBIM_RX_IOCTL) {
        QCOM_WWAN_MBIM_WAIT_REQ *req = NULL;
        QCOM_WWAN_MBIM_MSG *out = NULL;
        ULONG timeout_ms = 200u;
        if (in_len >= sizeof(*req) && NT_SUCCESS(WdfRequestRetrieveInputBuffer(request, sizeof(*req), (PVOID *)&req, NULL))) {
            timeout_ms = req->TimeoutMs;
            if (timeout_ms > 500u) timeout_ms = 500u;
        }
        st = WdfRequestRetrieveOutputBuffer(request, sizeof(*out), (PVOID *)&out, NULL);
        if (NT_SUCCESS(st)) {
            ULONG got = 0u;
            if (!WwanPopMbimCmd(s, out->Data, QCOM_WWAN_MBIM_MAX_FRAG, &got)) {
                LARGE_INTEGER to;
                to.QuadPart = -10000LL * (LONGLONG)timeout_ms;
                KeWaitForSingleObject(&s->CmdEvent, Executive, KernelMode, FALSE, &to);
                (VOID)WwanPopMbimCmd(s, out->Data, QCOM_WWAN_MBIM_MAX_FRAG, &got);
            }
            if (got > 0u) {
                out->Length = got;
                out->Flags = 0u;
                info = sizeof(*out);
                st = STATUS_SUCCESS;
            } else {
                st = STATUS_IO_TIMEOUT;
            }
        }
    } else if (code == QCOM_WWAN_MBIM_TX_IOCTL) {
        QCOM_WWAN_MBIM_MSG *in_msg = NULL;
        st = WdfRequestRetrieveInputBuffer(request, FIELD_OFFSET(QCOM_WWAN_MBIM_MSG, Data), (PVOID *)&in_msg, NULL);
        if (NT_SUCCESS(st)) {
            if (in_msg->Length == 0u || in_msg->Length > QCOM_WWAN_MBIM_MAX_FRAG ||
                in_len < FIELD_OFFSET(QCOM_WWAN_MBIM_MSG, Data) + in_msg->Length) {
                st = STATUS_INVALID_PARAMETER;
            } else {
                st = WwanPushMbimRsp(s, in_msg->Data, in_msg->Length)
                    ? STATUS_SUCCESS
                    : STATUS_INSUFFICIENT_RESOURCES;
            }
        }
    }

    UNREFERENCED_PARAMETER(out_len);
    WdfRequestCompleteWithInformation(request, st, info);
}

static NTSTATUS WwanPrepareHardware(WDFDEVICE device, WDFCMRESLIST raw, WDFCMRESLIST trans) {
    UNREFERENCED_PARAMETER(raw);
    UNREFERENCED_PARAMETER(trans);

    MBB_DEVICE_MBIM_PARAMETERS mbim;
    MBB_DEVICE_MBIM_PARAMETERS_INIT(&mbim,
                                    MbbMbimVersion1Dot0Errata,
                                    QCOM_WWAN_MBIM_MAX_FRAG,
                                    MbbMbimExtendedVersion2Dot0);
    MbbDeviceSetMbimParameters(device, &mbim);
    return STATUS_SUCCESS;
}

static NTSTATUS WwanReleaseHardware(WDFDEVICE device, WDFCMRESLIST trans) {
    UNREFERENCED_PARAMETER(trans);
    WWAN_STATE *s = WwanGetDevCtx(device)->S;
    if (!s) return STATUS_SUCCESS;
    InterlockedExchange(&s->ServiceAttached, 0);
    KeSetEvent(&s->CmdEvent, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(&s->StateMutex, Executive, KernelMode, FALSE, NULL);
    KIRQL irql;
    KeAcquireSpinLock(&s->Lock, &irql);
    s->LinkUp = FALSE;
    KeReleaseSpinLock(&s->Lock, irql);
    WwanStopWorkersLocked(s);
    KeReleaseMutex(&s->StateMutex, FALSE);
    return STATUS_SUCCESS;
}

static VOID WwanDeviceCleanup(WDFOBJECT obj) {
    WWAN_DEV_CTX *dctx = WwanGetDevCtx((WDFDEVICE)obj);
    WWAN_STATE *s = dctx->S;
    if (!s) return;
    InterlockedExchange(&s->ServiceAttached, 0);
    KeSetEvent(&s->CmdEvent, IO_NO_INCREMENT, FALSE);
    WwanStopWorkersLocked(s);
    if (s->TxRing) ExFreePoolWithTag(s->TxRing, WWAN_TAG);
    if (s->RxRing) ExFreePoolWithTag(s->RxRing, WWAN_TAG);
    if (s->CmdRing) ExFreePoolWithTag(s->CmdRing, WWAN_TAG);
    if (s->RspRing) ExFreePoolWithTag(s->RspRing, WWAN_TAG);
    ExFreePoolWithTag(s, WWAN_TAG);
    dctx->S = NULL;
}

static NTSTATUS WwanDeviceAdd(WDFDRIVER driver, PWDFDEVICE_INIT init) {
    UNREFERENCED_PARAMETER(driver);
    NTSTATUS st = NetDeviceInitConfig(init);
    if (!NT_SUCCESS(st)) return st;

    st = MbbDeviceInitConfig(init);
    if (!NT_SUCCESS(st)) return st;

    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = WwanPrepareHardware;
    pnp.EvtDeviceReleaseHardware = WwanReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);

    WDF_OBJECT_ATTRIBUTES dev_attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&dev_attr, WWAN_DEV_CTX);
    dev_attr.ExecutionLevel = WdfExecutionLevelPassive;
    dev_attr.EvtCleanupCallback = WwanDeviceCleanup;

    WDFDEVICE device = NULL;
    st = WdfDeviceCreate(&init, &dev_attr, &device);
    if (!NT_SUCCESS(st)) return st;

    WWAN_STATE *s = (WWAN_STATE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(WWAN_STATE), WWAN_TAG);
    if (!s) return STATUS_INSUFFICIENT_RESOURCES;
    s->TxRing = (WWAN_FRAME *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(WWAN_FRAME) * WWAN_TX_SLOTS, WWAN_TAG);
    s->RxRing = (WWAN_FRAME *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(WWAN_FRAME) * WWAN_RX_SLOTS, WWAN_TAG);
    s->CmdRing = (WWAN_MBIM_SLOT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(WWAN_MBIM_SLOT) * WWAN_MBIM_SLOTS, WWAN_TAG);
    s->RspRing = (WWAN_MBIM_SLOT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(WWAN_MBIM_SLOT) * WWAN_MBIM_SLOTS, WWAN_TAG);
    if (!s->TxRing || !s->RxRing || !s->CmdRing || !s->RspRing) {
        if (s->TxRing) ExFreePoolWithTag(s->TxRing, WWAN_TAG);
        if (s->RxRing) ExFreePoolWithTag(s->RxRing, WWAN_TAG);
        if (s->CmdRing) ExFreePoolWithTag(s->CmdRing, WWAN_TAG);
        if (s->RspRing) ExFreePoolWithTag(s->RspRing, WWAN_TAG);
        ExFreePoolWithTag(s, WWAN_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    s->Device = device;
    s->Mtu = 1500u;
    s->MuxId = 1u;
    s->AggrProto = QCOM_WDA_AGGR_QMAPV5;
    KeInitializeSpinLock(&s->Lock);
    KeInitializeMutex(&s->StateMutex, 0);
    KeInitializeEvent(&s->TxEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&s->CmdEvent, SynchronizationEvent, FALSE);
    WwanGetDevCtx(device)->S = s;

    MBB_DEVICE_CONFIG mbb_cfg;
    MBB_DEVICE_CONFIG_INIT(&mbb_cfg,
                           WwanSendMbimFragment,
                           WwanReceiveMbimFragment,
                           WwanSendDssData,
                           WwanCreateAdapter);
    st = MbbDeviceInitialize(device, &mbb_cfg);
    if (!NT_SUCCESS(st)) return st;

    DECLARE_CONST_UNICODE_STRING(sym_name, QCOM_WWAN_SYMLINK_NAME_W);
    st = WdfDeviceCreateSymbolicLink(device, &sym_name);
    if (!NT_SUCCESS(st)) return st;

    WDF_IO_QUEUE_CONFIG qcfg;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qcfg, WdfIoQueueDispatchParallel);
    qcfg.PowerManaged = WdfFalse;
    qcfg.EvtIoDeviceControl = WwanIoControl;
    st = WdfIoQueueCreate(device, &qcfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    return st;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path) {
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, WwanDeviceAdd);
    cfg.DriverPoolTag = WWAN_TAG;
    return WdfDriverCreate(driver, path, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}

