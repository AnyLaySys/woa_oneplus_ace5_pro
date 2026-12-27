#include "mbim_bridge.h"
#include "proto.h"
#include "wire.h"
#include "../qcom-audio/voice.h"
#include "ims_dcm.h"
#include <stdio.h>
#include <wchar.h>
#pragma comment(lib, "user32.lib")

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int v, size_t n);
int memcmp(const void *a, const void *b, size_t n);
int strcmp(const char *a, const char *b);
size_t strlen(const char *s);

static int refresh_voice_calls_locked(QCOM_MBIM_BRIDGE *b);

static void mb_strcpy(char *dst, dm_u32 cap, const char *src) {
    dm_u32 i = 0;
    if (!dst || cap == 0u) return;
    if (src) {
        while (src[i] && i + 1u < cap) { dst[i] = src[i]; i++; }
    }
    dst[i] = '\0';
}

static void format_plmn(dm_u16 mcc, dm_u16 mnc, char *out, dm_u32 cap) {
    if (cap < 8u) return;
    out[0] = (char)('0' + (mcc / 100u) % 10u);
    out[1] = (char)('0' + (mcc / 10u) % 10u);
    out[2] = (char)('0' + (mcc % 10u));
    if (mnc >= 100u) {
        out[3] = (char)('0' + (mnc / 100u) % 10u);
        out[4] = (char)('0' + (mnc / 10u) % 10u);
        out[5] = (char)('0' + (mnc % 10u));
        out[6] = '\0';
    } else {
        out[3] = (char)('0' + (mnc / 10u) % 10u);
        out[4] = (char)('0' + (mnc % 10u));
        out[5] = '\0';
    }
}

void QcomMbimBridgeSetImsDcm(QCOM_MBIM_BRIDGE *b, QCOM_IMSDCM_SVC *ims_dcm) {
    if (!b) return;
    b->ImsDcm = b->Peer->ImsDcm = ims_dcm;
}

static void queue_push(QCOM_QMI_QUEUE *q, const dm_u8 *data, dm_u32 len) {
    EnterCriticalSection(&q->Lock);
    dm_u32 next = (q->Head + 1u) % ARRAYSIZE(q->Items);
    if (next != q->Tail) {
        QCOM_MBIM_QRTR_SLOT *item = &q->Items[q->Head];
        item->Len = len;
        memcpy(item->Data, data, len);
        q->Head = next;
        SetEvent(q->Event);
    }
    LeaveCriticalSection(&q->Lock);
}

static int queue_pop(QCOM_QMI_QUEUE *q, QCOM_MBIM_QRTR_SLOT *item) {
    EnterCriticalSection(&q->Lock);
    int available = q->Head != q->Tail;
    if (available) {
        *item = q->Items[q->Tail];
        q->Tail = (q->Tail + 1u) % ARRAYSIZE(q->Items);
    }
    LeaveCriticalSection(&q->Lock);
    return available;
}

void QcomMbimBridgeDeliverQrtr(QCOM_MBIM_BRIDGE *b, const dm_u8 *data, dm_u32 len) {
    if (!b || !b->Started || !data || len == 0u || len > 2048u) return;
    QCOM_QMI_MSG q;
    if (QcomQmiDecode(data, len, &q) && q.Flags == QCOM_QMI_INDICATION) {
        InterlockedExchange(&b->DynamicDirty, 1);
        SetEvent(b->Root->WorkEvent);
        return;
    }
    queue_push(&b->Qrtr, data, len);
}

void QcomMbimBridgeDeliverWms(QCOM_MBIM_BRIDGE *b, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len) {
    if (!b || !b->Started || !data || len == 0u || len > 2048u) return;
    QCOM_QMI_MSG q;
    if (!QcomQmiDecode(data, len, &q)) return;
    int indication = q.Flags == QCOM_QMI_INDICATION;
    if (q.Flags == QCOM_QMI_RESPONSE && q.MsgId == QCOM_WMS_SEND_ACK && (q.TxnId & 0x8000u)) return;
    if (indication && q.MsgId == QCOM_WMS_EVENT_REPORT_IND) {
        QCOM_WMS_EVENT_IND ev;
        if (!QcomWmsDecodeEventInd(data, len, &ev)) return;
        EnterCriticalSection(&b->Wms.Lock);
        dm_u32 next = (b->WmsIndHead + 1u) % ARRAYSIZE(b->WmsIndQ);
        if (next == b->WmsIndTail) {
            LeaveCriticalSection(&b->Wms.Lock);
            return;
        }
        b->WmsIndQ[b->WmsIndHead] = ev;
        b->WmsIndHead = next;
        LeaveCriticalSection(&b->Wms.Lock);
        SetEvent(b->Root->WorkEvent);
        if (ev.Kind == 2 && ev.AckRequired && ev.PduLen) {
            dm_u8 req[64], pkt[128];
            dm_u16 txn = (dm_u16)(0x8000u | (++b->NextAckTxn & 0x7fffu));
            dm_u32 n = QcomWmsBuildSendAck(req, sizeof(req), txn, ev.TransactionId,
                ev.Format == 0 ? 0 : QCOM_WMS_PROTO_WCDMA, 1, ev.SmsOnIms == 1);
            dm_u32 size = QcomQrtrPackV1(pkt, sizeof(pkt), QCOM_QRTR_TYPE_DATA,
                QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_WMS_CLI + b->PortOffset, src_node, src_port, req, n);
            DWORD ret = 0;
            if (n && size) DeviceIoControl(b->ModemDev, QCOM_MODEM_QRTR_TX_IOCTL, pkt, size, NULL, 0, &ret, NULL);
        }
        return;
    }
    if (indication && (q.MsgId == 0x0023u || q.MsgId == 0x0024u || q.MsgId == 0x0026u || q.MsgId == 0x0035u || q.MsgId == 0x0038u || q.MsgId == 0x0039u)) {
        if (q.MsgId == 0x0035u || q.MsgId == 0x0038u || q.MsgId == 0x0039u)
            InterlockedExchange(&b->ImsSubscriptionDirty, 1);
        InterlockedExchange(&b->ImsaDirty, 1);
        SetEvent(b->Root->WorkEvent);
        return;
    }
    if (!indication) queue_push(&b->Wms, data, len);
}

void QcomMbimBridgeDeliverVoice(QCOM_MBIM_BRIDGE *b, const dm_u8 *data, dm_u32 len) {
    if (!b || !b->Started || !data || len == 0u || len > 2048u) return;
    queue_push(&b->Voice, data, len);    QCOM_QMI_MSG q;
    if (QcomQmiDecode(data, len, &q) && q.Flags == QCOM_QMI_INDICATION) SetEvent(b->Root->WorkEvent);
}

static int find_qmi_server(QCOM_MBIM_BRIDGE *b, dm_u32 svc, dm_u32 *node_out, dm_u32 *port_out) {
    QCOM_MODEM_SNAPSHOT snap;
    HANDLE h = (b->ModemTxDev != INVALID_HANDLE_VALUE) ? b->ModemTxDev : b->ModemDev;
    DWORD ret = 0;
    int found = 0;
    EnterCriticalSection(&b->StateLock);
    memset(&snap, 0, sizeof(snap));
    if (DeviceIoControl(h, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL)) {
        dm_u32 cap = (dm_u32)(sizeof(snap.Servers) / sizeof(snap.Servers[0]));
        for (dm_u32 i = 0; i < snap.ServerCount && i < cap; i++) {
            if (snap.Servers[i].Service == svc && snap.Servers[i].Node != QCOM_QRTR_LOCAL_NODE) {
                *node_out = snap.Servers[i].Node;
                *port_out = snap.Servers[i].Port;
                found = 1;
                break;
            }
        }
    }
    LeaveCriticalSection(&b->StateLock);
    return found;
}

static void voice_stash_indication(QCOM_MBIM_BRIDGE *b, const QCOM_MBIM_QRTR_SLOT *item) {
    dm_u32 next = (b->VoiceIndHead + 1u) % QCOM_MBIM_VOICE_IND_SLOTS;
    if (next != b->VoiceIndTail) {
        b->VoiceIndQ[b->VoiceIndHead] = *item;
        b->VoiceIndHead = next;
        SetEvent(b->Root->WorkEvent);
    }
}

static int qmi_transact(QCOM_MBIM_BRIDGE *b, dm_u32 svc, dm_u16 msg_id,
                                const dm_u8 *req_qmi, dm_u32 req_len, dm_u16 txn_id,
                                dm_u8 *resp_out, dm_u32 resp_cap, dm_u32 *resp_len_out,
                                DWORD timeout_ms) {
    dm_u32 node = 0, port = 0;
    if (!req_len || !find_qmi_server(b, svc, &node, &port)) return 0;
    int voice = svc == QCOM_QMI_SVC_VOICE;
    int wms = svc == QCOM_QMI_SVC_WMS || svc == QCOM_QMI_SVC_IMSA;
    QCOM_QMI_QUEUE *queue = voice ? &b->Voice : wms ? &b->Wms : &b->Qrtr;
    dm_u32 client = voice ? QCOM_MODEM_PORT_VOICE_CLI : wms ? QCOM_MODEM_PORT_WMS_CLI : QCOM_MODEM_PORT_MBIM_CLI;

    dm_u8 qrtr[1024];
    dm_u32 qlen = QcomQrtrPackV1(qrtr, sizeof(qrtr), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, client + b->PortOffset,
                                 node, port, req_qmi, req_len);
    if (!qlen) return 0;

    HANDLE h = (b->ModemTxDev != INVALID_HANDLE_VALUE) ? b->ModemTxDev : b->ModemDev;
    DWORD tx_ret = 0;
    if (!DeviceIoControl(h, QCOM_MODEM_QRTR_TX_IOCTL, qrtr, qlen, NULL, 0, &tx_ret, NULL)) {
        return 0;
    }

    DWORD deadline = GetTickCount() + timeout_ms;
    while (WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0) {
        QCOM_MBIM_QRTR_SLOT item;
        if (queue_pop(queue, &item)) {
            QCOM_QMI_MSG q;
            if (!QcomQmiDecode(item.Data, item.Len, &q)) continue;
            if (voice && q.Flags == QCOM_QMI_INDICATION) voice_stash_indication(b, &item);
            if (q.Flags != QCOM_QMI_RESPONSE || q.TxnId != txn_id || q.MsgId != msg_id) continue;
            dm_u32 n = item.Len <= resp_cap ? item.Len : resp_cap;
            memcpy(resp_out, item.Data, n);
            if (resp_len_out) *resp_len_out = n;
            return 1;
        }
        LONG remaining = (LONG)(deadline - GetTickCount());
        if (remaining <= 0) break;
        HANDLE events[] = {b->StopEvent, queue->Event};
        if (WaitForMultipleObjects(2, events, FALSE, (DWORD)remaining) != WAIT_OBJECT_0 + 1) break;
    }
    return 0;
}

static int mbim_qmi_transact(QCOM_MBIM_BRIDGE *b, dm_u32 svc, dm_u16 msg_id,
                             const dm_u8 *req_qmi, dm_u32 req_len, dm_u16 txn_id,
                             dm_u8 *resp_out, dm_u32 resp_cap, dm_u32 *resp_len_out) {
    return qmi_transact(b, svc, msg_id, req_qmi, req_len, txn_id, resp_out, resp_cap, resp_len_out, 1200u);
}

static int qmi_response_ok(const dm_u8 *buf, dm_u32 len) {
    return QcomQmiResponseError(buf, len) == 0;
}

static int qmi_applied(const dm_u8 *buf, dm_u32 len) {
    dm_u16 error = QcomQmiResponseError(buf, len);
    return !error || error == 26u;
}

static int register_state_events(QCOM_MBIM_BRIDGE *b) {
    static const struct {
        dm_u32 Service;
        dm_u16 Message;
        dm_u8 Types[3], Count, Size;
    } events[] = {
        { QCOM_QMI_SVC_NAS, 0x0003u, { 0x13u, 0x18u, 0x19u }, 3u, 1u },
        { QCOM_QMI_SVC_DMS, 0x0001u, { 0x14u }, 1u, 1u },
        { QCOM_QMI_SVC_UIM, 0x002Eu, { 0x01u }, 1u, 4u }
    };
    dm_u8 req[96], resp[128], on[4] = { 1u, 0u, 0u, 0u };
    for (dm_u32 i = 0; i < ARRAYSIZE(events); i++) {
        if (b->PortOffset && i) continue;
        if (b->StateSubscriptions & (1u << i)) continue;
        dm_u32 rlen = 0u;
        dm_u16 txn = ++b->NextQmiTxn;
        dm_u32 n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, events[i].Message);
        for (dm_u32 j = 0; j < events[i].Count; j++)
            n = QcomQmiAddTlv(req, sizeof(req), n, events[i].Types[j], on, events[i].Size);
        QcomQmiFinish(req, n);
        if (mbim_qmi_transact(b, events[i].Service, events[i].Message, req, n, txn, resp, sizeof(resp), &rlen) &&
            qmi_applied(resp, rlen))
            b->StateSubscriptions |= (dm_u8)(1u << i);
    }
    if (b->PortOffset) return b->StateSubscriptions & 1u;
    return b->StateSubscriptions == (1u << ARRAYSIZE(events)) - 1u;
}

static int wwan_send_mbim(QCOM_MBIM_BRIDGE *b, const dm_u8 *data, dm_u32 len) {
    if (b->PortOffset || b->WwanDev == INVALID_HANDLE_VALUE || !data || len == 0u || len > QCOM_WWAN_MBIM_MAX_FRAG) return 0;
    QCOM_WWAN_MBIM_MSG msg;
    msg.Length = len;
    msg.Flags = 0u;
    memcpy(msg.Data, data, len);
    DWORD ret = 0;
    return DeviceIoControl(b->WwanDev, QCOM_WWAN_MBIM_TX_IOCTL,
                           &msg, (DWORD)(offsetof(QCOM_WWAN_MBIM_MSG, Data) + len),
                           NULL, 0, &ret, NULL) ? 1 : 0;
}

static int provision_sim(QCOM_MBIM_BRIDGE *b, const QCOM_UIM_CARD_STATUS *uim,
                         dm_u8 slot, dm_u8 session) {
    dm_u8 aid_len = uim->AidLen[slot];
    if (!aid_len) return 0;
    dm_u8 req[128], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u8 sess_tlv[2] = { session, 1u };
    dm_u8 app_tlv[34] = { (dm_u8)(slot + 1u), aid_len };
    memcpy(app_tlv + 2, uim->Aid[slot], aid_len);

    dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x0038u);
    pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x01u, sess_tlv, 2u);
    pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, app_tlv, (dm_u16)(2u + aid_len));
    QcomQmiFinish(req, pos);

    int ok = mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, 0x0038u, req, pos, txn, resp, sizeof(resp), &rlen) &&
             qmi_response_ok(resp, rlen);

    return ok;
}

static void refresh_modem_identity(QCOM_MBIM_BRIDGE *b) {
    dm_u8 req[128], resp[1024];
    dm_u32 rlen = 0, n;
    dm_u16 txn;
    if (!b->State.FirmwareInfo[0]) {
        txn = ++b->NextQmiTxn;
        n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_REV);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_GET_REV, req, n, txn, resp, sizeof(resp), &rlen)) {
            QCOM_DMS_INFO dms;
            if (qmi_response_ok(resp, rlen) && QcomDmsDecodeStringResp(resp, rlen, QCOM_DMS_GET_REV, &dms) && dms.Text[0]) {
                mb_strcpy(b->State.FirmwareInfo, sizeof(b->State.FirmwareInfo), dms.Text);
            }
        }
    }
    if (!b->State.HardwareInfo[0]) {
        txn = ++b->NextQmiTxn;
        n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_HW_REV);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_GET_HW_REV, req, n, txn, resp, sizeof(resp), &rlen)) {
            QCOM_DMS_INFO dms;
            if (qmi_response_ok(resp, rlen) && QcomDmsDecodeStringResp(resp, rlen, QCOM_DMS_GET_HW_REV, &dms)) {
                mb_strcpy(b->State.HardwareInfo, sizeof(b->State.HardwareInfo), dms.Text);
            }
        }
    }
    if (!b->State.DeviceId[0]) {
        txn = ++b->NextQmiTxn;
        n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_IDS);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_GET_IDS, req, n, txn, resp, sizeof(resp), &rlen)) {
            char imei[32];
            if (QcomDmsDecodeImei(resp, rlen, imei, sizeof(imei)) && imei[0]) {
                mb_strcpy(b->State.DeviceId, sizeof(b->State.DeviceId), imei);
            }
        }
    }
}

static void read_sim_identity(QCOM_MBIM_BRIDGE *b, dm_u8 slot, dm_u8 session) {
    dm_u8 req[128], resp[1024];
    dm_u32 rlen = 0, n;
    dm_u16 txn;
    if (!b->Sim[slot].Iccid[0]) {
        static const dm_u8 kPathMf[2] = { 0x00u, 0x3Fu };
        txn = ++b->NextQmiTxn;
        n = QcomUimBuildReadTransparent(req, sizeof(req), txn, session, 0x2FE2u, kPathMf, 2u);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, QCOM_UIM_READ_TRANSPARENT, req, n, txn, resp, sizeof(resp), &rlen)) {
            dm_u8 ef[32];
            dm_u32 eflen = 0;
            if (QcomUimDecodeReadTransparent(resp, rlen, ef, sizeof(ef), &eflen) && eflen >= 8u) {
                QcomUimDecodeIccidBcd(ef, eflen, b->Sim[slot].Iccid, sizeof(b->Sim[slot].Iccid));
            }
        }
    }
    if (!b->Sim[slot].Imsi[0]) {
        static const dm_u8 kPathAdf[4] = { 0x00u, 0x3Fu, 0xFFu, 0x7Fu };
        txn = ++b->NextQmiTxn;
        n = QcomUimBuildReadTransparent(req, sizeof(req), txn, session, 0x6F07u, kPathAdf, 4u);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, QCOM_UIM_READ_TRANSPARENT, req, n, txn, resp, sizeof(resp), &rlen)) {
            dm_u8 ef[32];
            dm_u32 eflen = 0;
            if (QcomUimDecodeReadTransparent(resp, rlen, ef, sizeof(ef), &eflen) && eflen >= 8u) {
                QcomUimDecodeImsiBcd(ef, eflen, b->Sim[slot].Imsi, sizeof(b->Sim[slot].Imsi));
            }
        }
    }
}

static DWORD sim_retry_wait(const QCOM_MBIM_BRIDGE *b) {
    ULONGLONG now = GetTickCount64();
    DWORD wait = INFINITE;
    for (unsigned i = 0; i < 2; ++i) {
        ULONGLONG due = b->Sim[i].RetryAt;
        if (!due) continue;
        if (due <= now) return 0;
        if (due - now < wait) wait = (DWORD)(due - now);
    }
    return wait;
}

static void schedule_sim_retry(QCOM_MBIM_BRIDGE *b, unsigned slot) {
    static const DWORD delay[] = { 1000, 2000, 4000, 8000 };
    unsigned attempt = b->Sim[slot].Attempts++;
    b->Sim[slot].RetryAt = attempt < ARRAYSIZE(delay) ? GetTickCount64() + delay[attempt] : 0;
}

static int cmcc_subscription(const char *imsi) {
    static const char prefixes[][6] = {"46000", "46002", "46004", "46007", "46008"};
    for (unsigned i = 0; i < ARRAYSIZE(prefixes); ++i)
        if (!memcmp(imsi, prefixes[i], 5)) return 1;
    return 0;
}

static int bind_nas_subscription(QCOM_MBIM_BRIDGE *b) {
    if (b->NasBound) return 1;
    dm_u8 req[32], resp[128];
    dm_u32 len = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x0045u);
    n = QcomQmiAddTlv(req, sizeof(req), n, 1, &b->ActiveSubscription, 1);
    QcomQmiFinish(req, n);
    if (!mbim_qmi_transact(b, QCOM_QMI_SVC_NAS, 0x0045u, req, n, txn, resp, sizeof(resp), &len) ||
        !qmi_applied(resp, len)) return 0;
    return 1;
}

static void refresh_home_provider(QCOM_MBIM_BRIDGE *b) {
    if (b->State.ReadyState != QCOM_MBIM_READY_INITIALIZED || b->State.HomeProviderName[0]) return;
    dm_u8 req[32], resp[512];
    dm_u32 rlen = 0, n;
    dm_u16 txn;
    if (bind_nas_subscription(b)) {
        txn = ++b->NextQmiTxn;
        n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_NAS_GET_HOME_NETWORK);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_NAS, QCOM_NAS_GET_HOME_NETWORK, req, n, txn, resp, sizeof(resp), &rlen)) {
            QCOM_NAS_HOME_NETWORK home;
            if (qmi_response_ok(resp, rlen) && QcomNasDecodeHomeNetwork(resp, rlen, &home) && home.HasPlmn && home.Mcc) {
                format_plmn(home.Mcc, home.Mnc, b->State.HomeProviderId, sizeof(b->State.HomeProviderId));
                if (home.MncThreeDigits && home.Mnc < 100u) {
                    b->State.HomeProviderId[3] = '0';
                    b->State.HomeProviderId[4] = (char)('0' + home.Mnc / 10u);
                    b->State.HomeProviderId[5] = (char)('0' + home.Mnc % 10u);
                    b->State.HomeProviderId[6] = '\0';
                }
                mb_strcpy(b->State.HomeProviderName, sizeof(b->State.HomeProviderName), home.OperatorName);
            }
        }
    }
}

static void query_ims_apn(QCOM_MBIM_BRIDGE *b) {
    dm_u8 req[64], resp[256];
    dm_u32 len = 0, sub = b->ActiveSubscription + 1u, ims = 1;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x27);
    n = QcomQmiAddTlv(req, sizeof(req), n, 1, &sub, 4);
    QcomQmiFinish(req, n);
    if (!mbim_qmi_transact(b, QCOM_QMI_SVC_DSD, 0x27, req, n, txn, resp, sizeof(resp), &len) ||
        !qmi_response_ok(resp, len)) return;
    txn = ++b->NextQmiTxn;
    n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x33);
    n = QcomQmiAddTlv(req, sizeof(req), n, 1, &ims, 4);
    QcomQmiFinish(req, n);
    QCOM_QMI_MSG msg;
    QCOM_QMI_TLV t;
    dm_u32 cur = 0;
    if (!mbim_qmi_transact(b, QCOM_QMI_SVC_DSD, 0x33, req, n, txn, resp, sizeof(resp), &len) ||
        !QcomQmiDecode(resp, len, &msg)) return;
    if (!qmi_response_ok(resp, len)) {
        if (QcomQmiResponseError(resp, len) != 74) return;
    } else {
        while (QcomQmiTlvNext(msg.Tlvs, msg.TlvLen, &cur, &t)) {
            if (t.Type == 0x10 && t.Len) {
                return;
            }
        }
    }
    if (!cmcc_subscription(b->State.SubscriberId)) return;
    const dm_u8 apn[] = {1,0,0,0,3,'i','m','s'};
    txn = ++b->NextQmiTxn;
    n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x32);
    n = QcomQmiAddTlv(req, sizeof(req), n, 1, apn, sizeof(apn));
    QcomQmiFinish(req, n);
    mbim_qmi_transact(b, QCOM_QMI_SVC_DSD, 0x32, req, n, txn, resp, sizeof(resp), &len);
}

static int bind_network(QCOM_MBIM_BRIDGE *b) {
    if (b->NasBound) return 1;
    if (!bind_nas_subscription(b)) return 0;
    query_ims_apn(b);
    b->StateSubscriptions &= ~1u;
    b->NasBound = register_state_events(b);
    return b->NasBound;
}

static int configure_standby(QCOM_MBIM_BRIDGE *b) {
    dm_u8 req[64], resp[256], mode = 0;
    dm_u64 mask = 0;
    dm_u32 len = 0, cursor = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, 0x005cu);
    QCOM_QMI_MSG msg;
    QCOM_QMI_TLV t;
    if (!mbim_qmi_transact(b, QCOM_QMI_SVC_NAS, 0x005cu, req, n, txn, resp, sizeof(resp), &len) ||
        !qmi_response_ok(resp, len) || !QcomQmiDecode(resp, len, &msg)) return 0;
    while (QcomQmiTlvNext(msg.Tlvs, msg.TlvLen, &cursor, &t)) {
        if (t.Type == 0x10 && t.Len == 1) mode = t.Val[0];
        if (t.Type == 0x15 && t.Len == sizeof(mask)) memcpy(&mask, t.Val, sizeof(mask));
    }
    if (mode != 1 && (!mask || (mask & 3) == 3)) return 1;
    txn = ++b->NextQmiTxn;
    n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x004bu);
    if (mode == 1) {
        mode = 2;
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x10, &mode, 1);
    }
    if (mask && (mask & 3) != 3) {
        mask |= 3;
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x14, &mask, sizeof(mask));
    }
    QcomQmiFinish(req, n);
    return mbim_qmi_transact(b, QCOM_QMI_SVC_NAS, 0x004bu, req, n, txn, resp, sizeof(resp), &len) &&
           qmi_applied(resp, len);
}

static void refresh_network(QCOM_MBIM_BRIDGE *b) {
    if (b->State.ReadyState != QCOM_MBIM_READY_INITIALIZED || !b->State.SwRadioState || !bind_network(b)) {
        b->State.RegisterState = QCOM_MBIM_REG_DEREGISTERED;
        b->State.ProviderId[0] = b->State.ProviderName[0] = 0;
        b->State.PacketState = QCOM_MBIM_PS_DETACHED;
        b->State.DataClass = b->State.RsrpDbm = 0;
        b->State.Rssi = 99;
        return;
    }
    dm_u8 req[128], resp[1024];
    dm_u32 rlen = 0, n;
    dm_u16 txn;
    txn = ++b->NextQmiTxn;
    n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_NAS_GET_SERVING_SYSTEM);
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_NAS, QCOM_NAS_GET_SERVING_SYSTEM, req, n, txn, resp, sizeof(resp), &rlen)) {
        QCOM_NAS_SERVING_SYSTEM ss;
        if (QcomNasDecodeServingSystem(resp, rlen, &ss) && qmi_response_ok(resp, rlen)) {
            if (ss.RegState == 1u) {
                b->State.RegisterState = QCOM_MBIM_REG_HOME;
            } else if (ss.RegState == 2u) {
                b->State.RegisterState = QCOM_MBIM_REG_SEARCHING;
            } else if (ss.RegState == 3u) {
                b->State.RegisterState = QCOM_MBIM_REG_DENIED;
            } else {
                b->State.RegisterState = QCOM_MBIM_REG_DEREGISTERED;
            }
            b->State.PacketState = (ss.PsAttach == 1u) ? QCOM_MBIM_PS_ATTACHED : QCOM_MBIM_PS_DETACHED;
            dm_u32 dc = QCOM_MBIM_DC_NONE;
            for (dm_u32 i = 0; i < ss.RadioIfCount && i < 8u; i++) {
                if (ss.RadioIf[i] == 12u) dc = QCOM_MBIM_DC_5G_SA;
                else if (ss.RadioIf[i] == 8u && dc != QCOM_MBIM_DC_5G_SA) dc = QCOM_MBIM_DC_LTE;
            }
            if (ss.RegState != 1) dc = QCOM_MBIM_DC_NONE;
            b->State.DataClass = dc;
            b->State.FrequencyRange = (dc == QCOM_MBIM_DC_5G_SA || dc == QCOM_MBIM_DC_5G_NSA) ? 1u : 0u;
            if (ss.RegState == 1 && ss.HasPlmn && ss.Mcc > 0u) {
                format_plmn(ss.Mcc, ss.Mnc, b->State.ProviderId, sizeof(b->State.ProviderId));
                mb_strcpy(b->State.ProviderName, sizeof(b->State.ProviderName), ss.OperatorName);
            } else {
                b->State.ProviderId[0] = b->State.ProviderName[0] = 0;
            }
        }
    }

    txn = ++b->NextQmiTxn;
    n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_NAS_GET_SIGNAL_INFO);
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_NAS, QCOM_NAS_GET_SIGNAL_INFO, req, n, txn, resp, sizeof(resp), &rlen)) {
        QCOM_NAS_SIGNAL_INFO sig;
        if (QcomNasDecodeSignalInfo(resp, rlen, &sig) && qmi_response_ok(resp, rlen)) {
            if (sig.HasNr5g && QcomMbimRsrpToRssi(sig.Nr5gRsrp) != 99u &&
                (!sig.HasLte || (b->State.DataClass & QCOM_MBIM_DC_5G))) {
                b->State.RsrpDbm = sig.Nr5gRsrp;
                b->State.SnrTenthDb = sig.Nr5gSnr;
                b->State.Rssi = QcomMbimRsrpToRssi(sig.Nr5gRsrp);
            } else if (sig.HasLte && QcomMbimRsrpToRssi(sig.LteRsrp) != 99u) {
                b->State.RsrpDbm = sig.LteRsrp;
                b->State.SnrTenthDb = sig.LteSnr;
                b->State.Rssi = QcomMbimRsrpToRssi(sig.LteRsrp);
            } else {
                b->State.RsrpDbm = b->State.SnrTenthDb = 0;
                b->State.Rssi = 99u;
            }
        }
    }

}

static void set_line(QCOM_MBIM_BRIDGE *line, dm_u8 slot, dm_u8 sub) {
    QCOM_MBIM_BRIDGE *root = line->Root;
    QCOM_MBIM_STATE *st = &line->State;
    int ready = sub < 2 && root->Sim[slot].Provisioned &&
                root->Sim[slot].Iccid[0] && root->Sim[slot].Imsi[0];
    dm_u32 state = ready ? QCOM_MBIM_READY_INITIALIZED :
        (root->State.SlotStates[slot] == QCOM_MBIM_SLOT_OFF_EMPTY ? QCOM_MBIM_READY_SIM_NOT_INS : QCOM_MBIM_READY_OFF);
    if (sub >= 2) sub = line->PortOffset ? 1 : 0;
    EnterCriticalSection(&line->VoiceOpLock);
    EnterCriticalSection(&line->WmsOpLock);
    EnterCriticalSection(&line->StateLock);
    if (st->ActiveSlot != slot || line->ActiveSubscription != sub ||
        (st->ReadyState == QCOM_MBIM_READY_INITIALIZED && !ready) ||
        (ready && strcmp(st->SimIccId, root->Sim[slot].Iccid))) {
        line->VoiceInitialized = line->WmsInitialized = line->ImsaBound = line->NasBound = 0;
        line->ImsSub = 255;
        line->LastImsReg = line->LastImsSms = line->LastImsVoip = 0;
        line->CurrentCalls.Count = 0;
        line->VoiceNeedsReconcile = line->VoiceFailedDial = 0;
        line->VoiceIndTail = line->VoiceIndHead;
        EnterCriticalSection(&line->Voice.Lock);
        line->Voice.Tail = line->Voice.Head;
        LeaveCriticalSection(&line->Voice.Lock);
        EnterCriticalSection(&line->Wms.Lock);
        line->WmsIndTail = line->WmsIndHead;
        line->Wms.Tail = line->Wms.Head;
        LeaveCriticalSection(&line->Wms.Lock);
        memset(st->Sms, 0, sizeof(st->Sms));
        st->SmsReady = 0;
        st->RegisterState = QCOM_MBIM_REG_DEREGISTERED;
        st->PacketState = QCOM_MBIM_PS_DETACHED;
        st->DataClass = st->RsrpDbm = 0;
        st->Rssi = 99;
        st->HomeProviderId[0] = st->HomeProviderName[0] = st->SmsScAddress[0] = 0;
        st->ProviderId[0] = st->ProviderName[0] = st->Apn[0] = 0;
        SetEvent(root->AudioEvent);
    }
    st->ActiveSlot = slot;
    line->ActiveSubscription = sub;
    st->ReadyState = state;
    mb_strcpy(st->SimIccId, sizeof(st->SimIccId), ready ? root->Sim[slot].Iccid : "");
    mb_strcpy(st->SubscriberId, sizeof(st->SubscriberId), ready ? root->Sim[slot].Imsi : "");
    if (ready && !st->Apn[0] && cmcc_subscription(st->SubscriberId))
        mb_strcpy(st->Apn, sizeof(st->Apn), "cmnet");
    LeaveCriticalSection(&line->StateLock);
    LeaveCriticalSection(&line->WmsOpLock);
    LeaveCriticalSection(&line->VoiceOpLock);
}

static const WCHAR slot_key[] = L"SOFTWARE\\WoA\\Telephony";

static int save_default_slot(DWORD slot) {
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, slot_key, L"DefaultSlot",
        REG_DWORD, &slot, sizeof(slot)) == ERROR_SUCCESS;
}

static QCOM_MBIM_BRIDGE *selected_line(QCOM_MBIM_BRIDGE *b) {
    return b->DefaultSlot < 0 || (dm_u32)b->DefaultSlot == b->State.ActiveSlot ? b : b->Peer;
}

static dm_u32 current_dds(QCOM_MBIM_BRIDGE *b) {
    dm_u8 req[32], resp[128];
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, 0x4fu);
    dm_u32 len = 0, cursor = 0, sub = 0;
    QCOM_QMI_MSG msg;
    QCOM_QMI_TLV t;
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_DSD, 0x4fu, req, n, txn, resp, sizeof(resp), &len) &&
        qmi_response_ok(resp, len) && QcomQmiDecode(resp, len, &msg)) {
        while (QcomQmiTlvNext(msg.Tlvs, msg.TlvLen, &cursor, &t))
            if (t.Type == 0x10 && t.Len == 4) memcpy(&sub, t.Val, 4);
    }
    b->DataSubscription = sub;
    return sub;
}

static int select_dds(QCOM_MBIM_BRIDGE *b, dm_u32 sub) {
    if (current_dds(b) == sub) return 1;
    dm_u8 req[32], resp[128];
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x4eu), len = 0;
    n = QcomQmiAddTlv(req, sizeof(req), n, 1, &sub, sizeof(sub));
    QcomQmiFinish(req, n);
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_DSD, 0x4eu, req, n, txn, resp, sizeof(resp), &len) &&
        !qmi_applied(resp, len)) return current_dds(b) == sub;
    for (unsigned i = 0; i < 6; ++i) {
        if (WaitForSingleObject(b->StopEvent, 100u << (i < 3 ? i : 3)) != WAIT_TIMEOUT) break;
        if (current_dds(b) == sub) return 1;
        if (!b->DataSubscription && i >= 2) break;
    }
    return 0;
}

static void notify_subscriber(QCOM_MBIM_BRIDGE *b, int identity) {
    dm_u8 ind[512];
    QCOM_MBIM_STATE *st = &selected_line(b)->State;
    dm_u32 n;
    if (identity) {
        b->NetworkSyncPending = st->ReadyState == QCOM_MBIM_READY_INITIALIZED;
        n = QcomMbimBuildIndSubscriberReady(st, ind, sizeof(ind));
        if (n) wwan_send_mbim(b, ind, n);
        n = QcomMbimBuildIndSmsConfig(st, ind, sizeof(ind));
        if (n) wwan_send_mbim(b, ind, n);
    }
    n = QcomMbimBuildIndRegisterState(st, ind, sizeof(ind));
    if (n) wwan_send_mbim(b, ind, n);
    n = QcomMbimBuildIndPacketService(st, ind, sizeof(ind));
    if (n) wwan_send_mbim(b, ind, n);
    n = QcomMbimBuildIndSignalState(st, ind, sizeof(ind));
    if (n) wwan_send_mbim(b, ind, n);
}

static void update_subscriptions(QCOM_MBIM_BRIDGE *b, const QCOM_UIM_CARD_STATUS *uim) {
    QCOM_MBIM_STATE *st = &b->State;
    dm_u8 active = st->ActiveSlot == 1u;
    if (uim->CardState[active] != 1u && uim->CardState[active ^ 1u] == 1u)
        active ^= 1u;

    if (st->SwRadioState && uim->CardState[0] == 1 && uim->CardState[1] == 1) {
        if (!b->StandbyConfigured && b->StandbyAttempts < 3) {
            b->StandbyAttempts++;
            b->StandbyConfigured = configure_standby(b);
        }
    } else {
        b->StandbyAttempts = b->StandbyConfigured = 0;
    }
    dm_u8 owner[2] = { 0xff, 0xff };
    dm_u8 sub[2] = { 0xff, 0xff };
    for (dm_u8 i = 0; i < 2; ++i) {
        dm_u8 slot = (dm_u8)(uim->GwIndex[i] >> 8);
        if (slot < 2 && uim->CardState[slot] == 1 &&
            (dm_u8)uim->GwIndex[i] < uim->AppCount[slot] && sub[slot] == 0xff) {
            owner[i] = slot;
            sub[slot] = i;
        }
    }
    for (dm_u8 i = 0; i < 2; ++i) {
        dm_u8 slot = active ^ i;
        if (st->SlotStates[slot] != QCOM_MBIM_SLOT_ACTIVE) {
            memset(&b->Sim[slot], 0, sizeof(b->Sim[slot]));
            continue;
        }
        if ((!b->Sim[slot].Provisioned && sub[slot] != 0xff) ||
            (b->Sim[slot].Provisioned && sub[slot] == 0xff && !b->Sim[slot].Attempts)) {
            b->Sim[slot].Attempts = 0;
            b->Sim[slot].RetryAt = 0;
        }
        if (b->Sim[slot].Attempts &&
            (!b->Sim[slot].RetryAt || GetTickCount64() < b->Sim[slot].RetryAt)) continue;
        if (sub[slot] == 0xff) {
            dm_u8 free_sub = owner[0] == 0xff ? 0 : 1;
            if (owner[free_sub] == 0xff && provision_sim(b, uim, slot, free_sub * 2u)) {
                owner[free_sub] = slot;
                sub[slot] = free_sub;
            }
        }
        b->Sim[slot].Provisioned = sub[slot] != 0xff;
        if (b->Sim[slot].Provisioned)
            read_sim_identity(b, slot, sub[slot] * 2u);
        if (b->Sim[slot].Provisioned && b->Sim[slot].Iccid[0] && b->Sim[slot].Imsi[0]) {
            b->Sim[slot].Attempts = 0;
            b->Sim[slot].RetryAt = 0;
        } else {
            schedule_sim_retry(b, slot);
        }
    }
    if (owner[0] < 2) active = owner[0];
    else if (owner[1] < 2) active = owner[1];
    set_line(b, active, sub[active]);
    set_line(b->Peer, active ^ 1u, sub[active ^ 1u]);
    b->Peer->State.SlotCount = st->SlotCount;
    if (b->DefaultSlot == -1 && st->ReadyState == QCOM_MBIM_READY_INITIALIZED && save_default_slot(active))
        InterlockedExchange(&b->DefaultSlot, active);
}

static void update_ims_registration(QCOM_MBIM_BRIDGE *b) {
    if (b->ImsDcm) {
        dm_u32 mask = 0;
        for (QCOM_MBIM_BRIDGE *line = b; line; line = line->Peer) {
            if (line->State.ReadyState == QCOM_MBIM_READY_INITIALIZED &&
                (line->State.RegisterState == QCOM_MBIM_REG_HOME || line->State.RegisterState == QCOM_MBIM_REG_ROAMING))
                mask |= 1u << line->ActiveSubscription;
        }
        QcomImsDcmSvcSetRegistered(b->ImsDcm, mask);
    }
}

static void refresh_dynamic_state(QCOM_MBIM_BRIDGE *b, int push_ind) {
    dm_u8 req[128], resp[1024], ind[512];
    dm_u32 rlen = 0;
    dm_u16 txn;

    QCOM_MBIM_STATE *view = &selected_line(b)->State;
    char old_provider[sizeof(view->ProviderName)], old_plmn[sizeof(view->ProviderId)];
    mb_strcpy(old_provider, sizeof(old_provider), view->ProviderName);
    mb_strcpy(old_plmn, sizeof(old_plmn), view->ProviderId);
    int had_home = view->HomeProviderName[0] != 0;
    dm_u32 old_slot = view->ActiveSlot;
    dm_u32 old_ready = view->ReadyState;
    int old_had_id = (view->SimIccId[0] != '\0' && view->SubscriberId[0] != '\0') ? 1 : 0;
    dm_u32 old_sw = b->State.SwRadioState;
    dm_u32 old_reg = view->RegisterState;
    dm_u32 old_dc = view->DataClass;
    dm_u32 old_ps = view->PacketState;
    dm_u32 old_rssi = view->Rssi;
    dm_u32 old_s0 = b->State.SlotStates[0];
    dm_u32 old_s1 = b->State.SlotStates[1];

    txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_OP_MODE);
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_GET_OP_MODE, req, n, txn, resp, sizeof(resp), &rlen)) {
        QCOM_DMS_INFO dms;
        if (QcomDmsDecodeOpModeResp(resp, rlen, &dms) && dms.HasOperatingMode && qmi_response_ok(resp, rlen)) {
            b->State.SwRadioState = (dms.OperatingMode == 0u) ? 1u : 0u;
        }
    }

    txn = ++b->NextQmiTxn;
    int card_status_ok = 0;
    n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_UIM_GET_CARD_STATUS);
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, QCOM_UIM_GET_CARD_STATUS, req, n, txn, resp, sizeof(resp), &rlen)) {
        QCOM_UIM_CARD_STATUS uim;
        if (QcomUimDecodeCardStatus(resp, rlen, &uim) && uim.SlotCount && qmi_response_ok(resp, rlen)) {
            b->State.SlotCount = (uim.SlotCount >= 1u && uim.SlotCount <= 2u) ? uim.SlotCount : 2u;
            for (dm_u32 i = 0; i < 2u; i++) {
                if (i < uim.SlotCount && uim.CardState[i] == 1u) {
                    b->State.SlotStates[i] = (uim.AppCount[i] > 0u) ? QCOM_MBIM_SLOT_ACTIVE : QCOM_MBIM_SLOT_NOT_READY;
                } else {
                    b->State.SlotStates[i] = QCOM_MBIM_SLOT_OFF_EMPTY;
                }
            }
            card_status_ok = 1;
            update_subscriptions(b, &uim);
        }
    }

    if (!card_status_ok) {
        for (unsigned i = 0; i < 2; ++i)
            if (b->Sim[i].RetryAt && b->Sim[i].RetryAt <= GetTickCount64())
                schedule_sim_retry(b, i);
    }
    if (!b->State.SwRadioState || b->State.ReadyState != QCOM_MBIM_READY_INITIALIZED || bind_network(b)) refresh_modem_identity(b);
    refresh_network(b);
    refresh_home_provider(b);
    QCOM_MBIM_BRIDGE *peer = b->Peer;
    peer->State.SwRadioState = b->State.SwRadioState;
    if (peer->State.ReadyState == QCOM_MBIM_READY_INITIALIZED)
        refresh_network(peer);
    refresh_home_provider(peer);
    update_ims_registration(b);
    view = &selected_line(b)->State;
    if (!b->State.SwRadioState || view->ReadyState != QCOM_MBIM_READY_INITIALIZED)
        b->DataSubscription = 0;
    else if (b->DataSubscription != selected_line(b)->ActiveSubscription + 1u && b->DefaultSlot >= 0 && !b->ActivePdh && (!push_ind || old_sw != b->State.SwRadioState || old_ready != view->ReadyState || old_slot != view->ActiveSlot))
        select_dds(b, 1u + selected_line(b)->ActiveSubscription);

    if (!push_ind) return;

    dm_u32 ilen;
    if (b->State.SwRadioState != old_sw) {
        ilen = QcomMbimBuildIndRadioState(&b->State, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
    if (b->State.SlotStates[0] != old_s0) {
        ilen = QcomMbimBuildIndSlotStatus(&b->State, 0u, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
    if (b->State.SlotStates[1] != old_s1) {
        ilen = QcomMbimBuildIndSlotStatus(&b->State, 1u, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
    int now_has_id = (view->SimIccId[0] != '\0' && view->SubscriberId[0] != '\0') ? 1 : 0;
    if (old_slot != view->ActiveSlot || view->ReadyState != old_ready || (now_has_id && !old_had_id) || (!had_home && view->HomeProviderName[0])) {
        notify_subscriber(b, 1);
        return;
    }
    if (view->RegisterState != old_reg || view->DataClass != old_dc ||
        strcmp(old_provider, view->ProviderName) || strcmp(old_plmn, view->ProviderId)) {
        ilen = QcomMbimBuildIndRegisterState(view, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
    if (view->PacketState != old_ps || view->DataClass != old_dc) {
        ilen = QcomMbimBuildIndPacketService(view, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
    if (view->Rssi != old_rssi) {
        ilen = QcomMbimBuildIndSignalState(view, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
}

static dm_u8 wms_tag_to_mbim_status(dm_u8 tag) {
    switch (tag) {
    case QCOM_WMS_TAG_MT_NOT_READ: return QCOM_MBIM_SMS_STATUS_NEW;
    case QCOM_WMS_TAG_MT_READ:     return QCOM_MBIM_SMS_STATUS_OLD;
    case QCOM_WMS_TAG_MO_SENT:     return QCOM_MBIM_SMS_STATUS_SENT;
    case QCOM_WMS_TAG_MO_NOT_SENT: return QCOM_MBIM_SMS_STATUS_DRAFT;
    default:                       return QCOM_MBIM_SMS_STATUS_OLD;
    }
}

static void wms_sync_storage(QCOM_MBIM_BRIDGE *b, dm_u8 storage_type) {
    dm_u8 req[128], resp[1024];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextWmsTxn;
    dm_u32 n = QcomWmsBuildListMessages(req, sizeof(req), txn, storage_type);
    if (!qmi_transact(b, QCOM_QMI_SVC_WMS, QCOM_WMS_LIST_MESSAGES, req, n, txn, resp, sizeof(resp), &rlen, 2500u)) {
        return;
    }
    QCOM_WMS_LIST_RESP lr;
    if (!QcomWmsDecodeListMessages(resp, rlen, &lr)) return;

    for (dm_u32 i = 0; i < lr.Count; i++) {
        txn = ++b->NextWmsTxn;
        n = QcomWmsBuildRawRead(req, sizeof(req), txn, storage_type, lr.Index[i]);
        if (!qmi_transact(b, QCOM_QMI_SVC_WMS, QCOM_WMS_RAW_READ, req, n, txn, resp, sizeof(resp), &rlen, 2500u)) {
            continue;
        }
        QCOM_WMS_READ_RESP rr;
        if (QcomWmsDecodeRawRead(resp, rlen, &rr)) {
            (void)QcomMbimSmsStoreAdd(&b->State, wms_tag_to_mbim_status(rr.Tag),
                                      storage_type, lr.Index[i], rr.Pdu, rr.PduLen);
        }
    }
}

static void build_phone_state_snapshot(QCOM_MBIM_BRIDGE *b, TELEPHONY_STATE_SNAPSHOT *out) {
    b = b->Root;
    memset(out, 0, sizeof(*out));
    EnterCriticalSection(&b->StateLock);
    out->ActiveSlot = b->DefaultSlot >= 0 ? (dm_u8)b->DefaultSlot : (dm_u8)b->State.ActiveSlot;
    out->DataSubscription = b->DataSubscription ? b->DataSubscription - 1u : 255u;
    out->DataConnected = b->State.ActivationState == QCOM_MBIM_ACT_ACTIVATED;
    mb_strcpy(out->AudioRoute, sizeof(out->AudioRoute), b->AudioRoute);
    out->AudioMute = b->AudioMute;
    out->AudioReady = b->AudioReady;
    LeaveCriticalSection(&b->StateLock);
    for (QCOM_MBIM_BRIDGE *line = b; line; line = line->Peer) {
        EnterCriticalSection(&line->StateLock);
        dm_u32 i = line->State.ActiveSlot;
        TELEPHONY_SIM_SNAPSHOT *s = &out->Sims[i];
        s->Slot = (dm_u8)i;
        s->Active = i == out->ActiveSlot;
        s->Present = b->State.SlotStates[i] != QCOM_MBIM_SLOT_OFF_EMPTY;
        s->Ready = line->State.ReadyState == QCOM_MBIM_READY_INITIALIZED;
        s->Registered = s->Ready && (line->State.RegisterState == QCOM_MBIM_REG_HOME ||
                                     line->State.RegisterState == QCOM_MBIM_REG_ROAMING);
        s->VoiceReady = line->VoiceInitialized;
        s->SmsReady = line->WmsInitialized;
        s->Subscription = s->Ready ? line->ActiveSubscription : 0xff;
        if (s->Active) {
            out->VoiceReady = line->VoiceInitialized;
            out->SmsReady = line->State.SmsReady;
        }
        if (s->Ready) {
            const char *rat = "NoService";
            if (!s->Registered) rat = "NoService";
            else if (line->State.DataClass & QCOM_MBIM_DC_5G) rat = "5G";
            else if (line->State.DataClass & QCOM_MBIM_DC_LTE) rat = "LTE";
            else if (line->State.RegisterState == QCOM_MBIM_REG_HOME || line->State.RegisterState == QCOM_MBIM_REG_ROAMING) rat = "Cellular";

            dm_u32 pct = 0u;
            if (s->Registered && line->State.Rssi <= 31u) pct = (line->State.Rssi * 100u) / 31u;

            mb_strcpy(s->Iccid, sizeof(s->Iccid), line->State.SimIccId);
            mb_strcpy(s->Plmn, sizeof(s->Plmn), line->State.ProviderId);
            mb_strcpy(s->Carrier, sizeof(s->Carrier), line->State.ProviderName);
            mb_strcpy(s->HomeCarrier, sizeof(s->HomeCarrier), line->State.HomeProviderName);
            mb_strcpy(s->HomePlmn, sizeof(s->HomePlmn), line->State.HomeProviderId);
            mb_strcpy(s->Rat, sizeof(s->Rat), rat);
            s->SignalPct = pct;
            s->RsrpDbm = line->State.RsrpDbm;
            s->ImsReg = (dm_u8)(line->LastImsReg >= 0 ? line->LastImsReg : 0);
            s->ImsSms = (dm_u8)line->LastImsSms;
            s->ImsVoip = (dm_u8)line->LastImsVoip;
            for (dm_u32 j = 0; j < line->CurrentCalls.Count && out->CallCount < ARRAYSIZE(out->Calls); j++) {
                out->CallSlot[out->CallCount] = (dm_u8)i;
                out->Calls[out->CallCount++] = line->CurrentCalls.Calls[j];
            }
        } else {
            mb_strcpy(s->Rat, sizeof(s->Rat), s->Present ? "Unknown" : "Absent");
        }
        LeaveCriticalSection(&line->StateLock);
    }
}

static void broadcast_phone_state(QCOM_MBIM_BRIDGE *b) {
    if (!b || !b->Root->PhoneIpc.Started) return;
    TELEPHONY_STATE_SNAPSHOT snap;
    char jbuf[8192];
    build_phone_state_snapshot(b, &snap);
    dm_u32 jlen = TelephonyFormatState(jbuf, sizeof(jbuf), 1, 0u, &snap);
    if (jlen > 0u) TelephonyIpcBroadcast(&b->Root->PhoneIpc, jbuf, jlen);
}

static void broadcast_phone_sms(QCOM_MBIM_BRIDGE *b, const QCOM_SMS_DECODED *dec, dm_u8 on_ims) {
    if (!b || !b->Root->PhoneIpc.Started || !dec) return;
    char jbuf[2048];
    dm_u8 slot = 0u;
    char iccid[32];
    EnterCriticalSection(&b->StateLock);
    slot = (dm_u8)(b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u);
    mb_strcpy(iccid, sizeof(iccid), b->State.SimIccId);
    TELEPHONY_IPC *ipc = &b->Root->PhoneIpc;
    dm_u32 receipt = (dm_u32)InterlockedIncrement(&ipc->NextReceipt);
    dm_u32 jlen = TelephonyFormatSmsEvent(jbuf, sizeof(jbuf), slot, iccid,
                                          dec->Sender, dec->Text, dec->Timestamp,
                                          on_ims ? 1 : 0, dec->ConcatRef, dec->ConcatSeq, dec->ConcatTotal, receipt);
    LeaveCriticalSection(&b->StateLock);
    if (jlen > 0u) TelephonyIpcSms(ipc, jbuf, jlen, receipt);
}

static int sync_voice_audio(QCOM_MBIM_BRIDGE *b) {
    ULONG request = 0;
    for (QCOM_MBIM_BRIDGE *line = b; line; line = line->Peer) {
        EnterCriticalSection(&line->StateLock);
        for (dm_u32 i = 0; WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0 && i < line->CurrentCalls.Count; i++) {
            dm_u8 state = line->CurrentCalls.Calls[i].State;
            if (state == QCOM_VOICE_STATE_CONVERSATION || (!request && state == QCOM_VOICE_STATE_ALERTING))
                request = SIA_VOICE_ACTIVE | (line->ActiveSubscription == 1 ? SIA_VOICE_SIM2 : 0);
        }
        LeaveCriticalSection(&line->StateLock);
    }
    EnterCriticalSection(&b->StateLock);
    if (request) {
        if (!strcmp(b->AudioRoute, "speaker")) request |= SIA_VOICE_SPEAKER;
        if (b->AudioMute) request |= SIA_VOICE_MUTE;
    }
    LeaveCriticalSection(&b->StateLock);
    if (request == b->AudioRequest) return b->AudioReady;
    HANDLE device = CreateFileW(L"\\\\.\\AlsCharge", GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    SIA_VOICE_STATE state = {0};
    DWORD returned = 0;
    int ok = device != INVALID_HANDLE_VALUE && DeviceIoControl(device, SIA_VOICE_IOCTL,
        &request, sizeof(request), &state, sizeof(state), &returned, NULL) &&
        returned == sizeof(state) && state.Status >= 0 && state.Applied == request;
    if (device != INVALID_HANDLE_VALUE) CloseHandle(device);
    EnterCriticalSection(&b->StateLock);
    b->AudioRequest = ok ? request : ~0u;
    b->AudioReady = ok ? 1u : 0u;
    LeaveCriticalSection(&b->StateLock);
    return ok;
}

static DWORD WINAPI voice_audio_thread(LPVOID context) {
    QCOM_MBIM_BRIDGE *b = context;
    HANDLE events[] = { b->StopEvent, b->AudioEvent };
    DWORD timeout = 0;
    while (WaitForMultipleObjects(2, events, FALSE, timeout) != WAIT_OBJECT_0) {
        timeout = sync_voice_audio(b) ? INFINITE : 1000u;
        broadcast_phone_state(b);
    }
    sync_voice_audio(b);
    return 0;
}

static void handle_voice_indication_packet(QCOM_MBIM_BRIDGE *b, const dm_u8 *data, dm_u32 len) {
    QCOM_VOICE_ALL_CALLS calls;
    if (!QcomVoiceDecodeAllCallStatus(data, len, &calls)) return;
    for (dm_u32 i = 0; b->VoiceFailedDial && i < calls.Count; i++) {
        if (calls.Calls[i].Direction == QCOM_VOICE_DIR_MO &&
            (calls.Calls[i].State == QCOM_VOICE_STATE_ORIGINATION ||
             calls.Calls[i].State == QCOM_VOICE_STATE_CC_IN_PROGRESS)) b->VoiceNeedsReconcile = 1;
    }

    dm_u8 slot = 0u;
    EnterCriticalSection(&b->StateLock);
    b->CurrentCalls = calls;
    slot = (dm_u8)(b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u);
    LeaveCriticalSection(&b->StateLock);

    SetEvent(b->Root->AudioEvent);

    if (b->Root->PhoneIpc.Started && !b->VoiceNeedsReconcile) {
        char jbuf[2048];
        dm_u32 jlen = TelephonyFormatCallEvent(jbuf, sizeof(jbuf), slot, calls.Calls, calls.Count);
        if (jlen > 0u) TelephonyIpcBroadcast(&b->Root->PhoneIpc, jbuf, jlen);
    }
}

static void drain_stashed_calls(QCOM_MBIM_BRIDGE *b) {
    while (b->VoiceIndTail != b->VoiceIndHead) {
        QCOM_MBIM_QRTR_SLOT *item = &b->VoiceIndQ[b->VoiceIndTail];
        handle_voice_indication_packet(b, item->Data, item->Len);
        b->VoiceIndTail = (b->VoiceIndTail + 1u) % ARRAYSIZE(b->VoiceIndQ);
    }
}

static void drain_voice_indications(QCOM_MBIM_BRIDGE *b) {
    EnterCriticalSection(&b->VoiceOpLock);
    drain_stashed_calls(b);
    QCOM_MBIM_QRTR_SLOT item;
    while (queue_pop(&b->Voice, &item)) handle_voice_indication_packet(b, item.Data, item.Len);
    if (b->VoiceNeedsReconcile) {
        b->VoiceNeedsReconcile = 0;
        if (refresh_voice_calls_locked(b)) broadcast_phone_state(b);
    }
    LeaveCriticalSection(&b->VoiceOpLock);
}

static int refresh_voice_calls_locked(QCOM_MBIM_BRIDGE *b) {
    dm_u8 req[32], resp[1024];
    dm_u32 rlen = 0u;
    dm_u16 txn = ++b->NextVoiceTxn;
    dm_u32 n = QcomVoiceBuildGetAllCallInfo(req, sizeof(req), txn);
    int tx = qmi_transact(b, QCOM_QMI_SVC_VOICE, QCOM_VOICE_GET_ALL_CALL_INFO, req, n, txn, resp, sizeof(resp), &rlen, 2500u);
    drain_stashed_calls(b);
    QCOM_VOICE_ALL_CALLS calls;
    if (!tx || !QcomVoiceDecodeAllCallStatus(resp, rlen, &calls) || calls.QmiResult != 0u) return 0;
    EnterCriticalSection(&b->StateLock);
    b->CurrentCalls = calls;
    b->VoiceNeedsReconcile = 0;
    if (calls.Count > 0u) b->VoiceFailedDial = 0;
    LeaveCriticalSection(&b->StateLock);
    SetEvent(b->Root->AudioEvent);
    return 1;
}

static void ensure_voice_initialized(QCOM_MBIM_BRIDGE *b) {
    if (b->VoiceInitialized) return;
    if (b->State.ReadyState != QCOM_MBIM_READY_INITIALIZED) return;

    EnterCriticalSection(&b->VoiceOpLock);
    if (b->VoiceInitialized) { LeaveCriticalSection(&b->VoiceOpLock); return; }

    dm_u8 req[128], resp[512];
    dm_u32 rlen = 0;
    dm_u16 txn;

    dm_u8 sub = b->ActiveSubscription;
    txn = ++b->NextVoiceTxn;
    dm_u32 n = QcomVoiceBuildBindSub(req, sizeof(req), txn, sub);
    int bind_ok = qmi_transact(b, QCOM_QMI_SVC_VOICE, QCOM_VOICE_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen, 1200u) &&
                  qmi_response_ok(resp, rlen);

    txn = ++b->NextVoiceTxn;
    if (!bind_ok) {
        LeaveCriticalSection(&b->VoiceOpLock);
        return;
    }
    n = QcomVoiceBuildIndRegister(req, sizeof(req), txn);
    int ind_ok = qmi_transact(b, QCOM_QMI_SVC_VOICE, QCOM_VOICE_IND_REGISTER, req, n, txn, resp, sizeof(resp), &rlen, 1500u) &&
                 qmi_response_ok(resp, rlen);

    txn = ++b->NextVoiceTxn;
    n = QcomVoiceBuildGetAllCallInfo(req, sizeof(req), txn);
    int info_ok = qmi_transact(b, QCOM_QMI_SVC_VOICE, QCOM_VOICE_GET_ALL_CALL_INFO, req, n, txn, resp, sizeof(resp), &rlen, 1500u);
    if (info_ok) {
        QCOM_VOICE_ALL_CALLS calls;
        if (QcomVoiceDecodeAllCallStatus(resp, rlen, &calls) && calls.QmiResult == 0u) {
            EnterCriticalSection(&b->StateLock);
            b->CurrentCalls = calls;

            LeaveCriticalSection(&b->StateLock);
        }
    }

    b->VoiceInitialized = bind_ok && ind_ok && info_ok && qmi_response_ok(resp, rlen);

    LeaveCriticalSection(&b->VoiceOpLock);
    if (b->VoiceInitialized) { SetEvent(b->Root->AudioEvent); broadcast_phone_state(b); }
}

static int read_smsc(QCOM_MBIM_BRIDGE *b) {
    if (b->State.SmsScAddress[0]) return 0;
    dm_u8 req[32], resp[256];
    dm_u32 len = 0;
    dm_u16 txn = ++b->NextWmsTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_WMS_GET_SMSC_ADDRESS);
    return qmi_transact(b, QCOM_QMI_SVC_WMS, QCOM_WMS_GET_SMSC_ADDRESS, req, n, txn, resp, sizeof(resp), &len, 2000u) &&
        QcomWmsDecodeSmsc(resp, len, b->State.SmsScAddress, sizeof(b->State.SmsScAddress));
}

static void ensure_wms_initialized(QCOM_MBIM_BRIDGE *b) {
    if (b->WmsInitialized) return;
    if (b->State.ReadyState != QCOM_MBIM_READY_INITIALIZED) return;

    EnterCriticalSection(&b->WmsOpLock);
    if (b->WmsInitialized) { LeaveCriticalSection(&b->WmsOpLock); return; }

    dm_u8 req[128], resp[512];
    dm_u32 rlen = 0;
    dm_u16 txn;

    txn = ++b->NextWmsTxn;
    dm_u8 sub = b->ActiveSubscription;
    dm_u32 n = QcomWmsBuildBindSub(req, sizeof(req), txn, sub);
    if (!qmi_transact(b, QCOM_QMI_SVC_WMS, QCOM_WMS_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen, 2000u) ||
        !qmi_response_ok(resp, rlen)) {
        LeaveCriticalSection(&b->WmsOpLock);
        return;
    }

    read_smsc(b);
    txn = ++b->NextWmsTxn;
    n = QcomWmsBuildSetEventReport(req, sizeof(req), txn, 1u);
    if (!qmi_transact(b, QCOM_QMI_SVC_WMS, QCOM_WMS_SET_EVENT_REPORT, req, n, txn, resp, sizeof(resp), &rlen, 2000u) ||
        !qmi_response_ok(resp, rlen)) {
        LeaveCriticalSection(&b->WmsOpLock);
        return;
    }

    wms_sync_storage(b, QCOM_WMS_STORAGE_NV);
    wms_sync_storage(b, QCOM_WMS_STORAGE_UIM);

    b->WmsInitialized = 1;
    b->State.SmsReady = 1u;
    LeaveCriticalSection(&b->WmsOpLock);

    dm_u8 cfg_ind[256];
    dm_u32 ilen = QcomMbimBuildIndSmsConfig(&b->State, cfg_ind, sizeof(cfg_ind));
    if (ilen && selected_line(b->Root) == b) wwan_send_mbim(b->Root, cfg_ind, ilen);

    broadcast_phone_state(b);
}

static void refresh_wms_smsc_if_empty(QCOM_MBIM_BRIDGE *b) {
    if (!b->WmsInitialized || b->State.SmsScAddress[0]) return;
    EnterCriticalSection(&b->WmsOpLock);
    int updated = read_smsc(b);
    LeaveCriticalSection(&b->WmsOpLock);
    if (updated) {
        dm_u8 cfg_ind[256];
        dm_u32 ilen = QcomMbimBuildIndSmsConfig(&b->State, cfg_ind, sizeof(cfg_ind));
        if (ilen && selected_line(b->Root) == b) wwan_send_mbim(b->Root, cfg_ind, ilen);

        broadcast_phone_state(b);
    }
}

static void read_ims_subscription(QCOM_MBIM_BRIDGE *b) {
    dm_u8 req[32], resp[256];
    dm_u32 len = 0, cursor = 0;
    dm_u16 txn = ++b->NextWmsTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, 0x34);
    QCOM_QMI_MSG msg;
    QCOM_QMI_TLV t;
    if (!qmi_transact(b, QCOM_QMI_SVC_IMSA, 0x34, req, n, txn, resp, sizeof(resp), &len, 1200u) ||
        !qmi_response_ok(resp, len) || !QcomQmiDecode(resp, len, &msg)) return;
    while (QcomQmiTlvNext(msg.Tlvs, msg.TlvLen, &cursor, &t))
        if (t.Type == 0x10 && t.Len == 4) b->ImsSub = t.Val[0];
}

static void refresh_imsa_status(QCOM_MBIM_BRIDGE *b) {
    if (b->State.RegisterState != QCOM_MBIM_REG_HOME &&
        b->State.RegisterState != QCOM_MBIM_REG_ROAMING) {
        if (b->LastImsReg != 0 || b->LastImsSms || b->LastImsVoip) {
            b->LastImsReg = 0;
            b->LastImsSms = b->LastImsVoip = 0u;
            broadcast_phone_state(b);
        }
        return;
    }
    refresh_wms_smsc_if_empty(b);
    EnterCriticalSection(&b->WmsOpLock);
    dm_u8 req[64], resp[512];
    dm_u32 rlen = 0;
    dm_u16 txn;
    if (!b->ImsaBound) {
        txn = ++b->NextWmsTxn;
        dm_u32 n = QcomImsaBuildBindSub(req, sizeof(req), txn, b->ActiveSubscription);
        if (!qmi_transact(b, QCOM_QMI_SVC_IMSA, QCOM_IMSA_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen, 1500u) ||
            !qmi_response_ok(resp, rlen)) {
            LeaveCriticalSection(&b->WmsOpLock);
            return;
        }
        dm_u8 on = 1u;
        txn = ++b->NextWmsTxn;
        n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x0022u);
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x10u, &on, 1u);
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x11u, &on, 1u);
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x13u, &on, 1u);
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x1au, &on, 1u);
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x1bu, &on, 1u);
        QcomQmiFinish(req, n);
        b->ImsaBound = qmi_transact(b, QCOM_QMI_SVC_IMSA, 0x0022u, req, n, txn, resp, sizeof(resp), &rlen, 1500u) &&
                       qmi_response_ok(resp, rlen);
    }
    if (InterlockedExchange(&b->ImsSubscriptionDirty, 0) || b->ImsSub != b->ActiveSubscription)
        read_ims_subscription(b);
    if (b->ImsSub < 2 && b->ImsSub != b->ActiveSubscription) {
        b->ImsaBound = 0;
        LeaveCriticalSection(&b->WmsOpLock);
        return;
    }
    txn = ++b->NextWmsTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_IMSA_GET_REG_STATUS);
    QCOM_IMSA_REG_STATUS reg;
    memset(&reg, 0, sizeof(reg));
    if (!qmi_transact(b, QCOM_QMI_SVC_IMSA, QCOM_IMSA_GET_REG_STATUS, req, n, txn, resp, sizeof(resp), &rlen, 1500u) ||
        !QcomImsaDecodeRegStatus(resp, rlen, &reg)) {
        LeaveCriticalSection(&b->WmsOpLock);
        return;
    }
    int rval = reg.HasRegStatus ? (int)reg.RegStatus : (reg.HasLegacyReg ? (reg.LegacyReg ? 2 : 0) : -1);
    txn = ++b->NextWmsTxn;
    n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_IMSA_GET_SERVICES_STATUS);
    QCOM_IMSA_SERVICES svc;
    memset(&svc, 0, sizeof(svc));
    if (qmi_transact(b, QCOM_QMI_SVC_IMSA, QCOM_IMSA_GET_SERVICES_STATUS, req, n, txn, resp, sizeof(resp), &rlen, 1500u)) {
        (void)QcomImsaDecodeServices(resp, rlen, &svc);
    }
    LeaveCriticalSection(&b->WmsOpLock);

    if (rval != b->LastImsReg || svc.SmsStatus != b->LastImsSms || svc.VoipStatus != b->LastImsVoip) {
        b->LastImsReg = rval;
        b->LastImsSms = svc.SmsStatus;
        b->LastImsVoip = svc.VoipStatus;

        broadcast_phone_state(b);
    }
}

static void handle_wms_indication(QCOM_MBIM_BRIDGE *b, QCOM_WMS_EVENT_IND ev) {
    QCOM_WMS_READ_RESP stored;
    const dm_u8 *pdu = ev.Pdu;
    dm_u16 length = ev.PduLen;
    if (ev.Kind == 1u) {
        dm_u8 req[128], resp[512];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextWmsTxn;
        dm_u32 n = QcomWmsBuildRawRead(req, sizeof(req), txn, ev.StorageType, ev.MemoryIndex);
        if (!qmi_transact(b, QCOM_QMI_SVC_WMS, QCOM_WMS_RAW_READ, req, n, txn, resp, sizeof(resp), &rlen, 2500u) ||
            !QcomWmsDecodeRawRead(resp, rlen, &stored)) return;
        pdu = stored.Pdu;
        length = stored.PduLen;
    } else {
        ev.StorageType = QCOM_WMS_STORAGE_NONE;
        ev.MemoryIndex = 0;
    }
    dm_u8 normalized[QCOM_MBIM_SMS_MAX_PDU];
    dm_u16 size;
    if (!QcomSmsNormalizeDeliverPdu(pdu, length, normalized, sizeof(normalized), &size)) return;
    dm_u32 idx = QcomMbimSmsStoreAdd(&b->State, QCOM_MBIM_SMS_STATUS_NEW,
        ev.StorageType, ev.MemoryIndex, normalized, size);
    QCOM_SMS_DECODED dec;
    if (QcomSmsDecodeDeliverPdu(normalized, size, &dec)) broadcast_phone_sms(b, &dec, ev.SmsOnIms);
    if (idx && selected_line(b->Root) == b) {
        dm_u8 ind[512];
        dm_u32 n = QcomMbimBuildIndSmsRead(&b->State, idx, ind, sizeof(ind));
        if (n) wwan_send_mbim(b->Root, ind, n);
    }
}

static void drain_wms_indications(QCOM_MBIM_BRIDGE *b) {
    EnterCriticalSection(&b->WmsOpLock);
    for (;;) {
        QCOM_WMS_EVENT_IND item;
        EnterCriticalSection(&b->Wms.Lock);
        if (b->WmsIndTail == b->WmsIndHead) {
            LeaveCriticalSection(&b->Wms.Lock);
            break;
        }
        item = b->WmsIndQ[b->WmsIndTail];
        b->WmsIndTail = (b->WmsIndTail + 1u) % ARRAYSIZE(b->WmsIndQ);
        LeaveCriticalSection(&b->Wms.Lock);
        handle_wms_indication(b, item);
    }
    LeaveCriticalSection(&b->WmsOpLock);
}

static int mbim_op_set_radio(void *ctx, dm_u32 radio_on, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    dm_u8 req[64], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u8 mode = radio_on ? 0u   : 1u  ;
    dm_u32 n = QcomDmsBuildSetOpMode(req, sizeof(req), txn, mode);
    int ok = mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_SET_OP_MODE, req, n, txn, resp, sizeof(resp), &rlen) &&
             qmi_response_ok(resp, rlen);
    if (ok) {
        st->SwRadioState = radio_on ? 1u : 0u;
        b->Peer->State.SwRadioState = st->SwRadioState;
        InterlockedExchange(&b->DynamicDirty, 1);
        SetEvent(b->WorkEvent);
    }

    return ok;
}

static int arrival_radio_state(void) {
    WCHAR driver[96], guid[48], key[192];
    DWORD size = sizeof(driver), value = 0;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum\\ACPI\\HMRW8750\\0",
                     L"Driver", RRF_RT_REG_SZ, NULL, driver, &size) != ERROR_SUCCESS) return -1;
    if (swprintf_s(key, ARRAYSIZE(key), L"SYSTEM\\CurrentControlSet\\Control\\Class\\%ls", driver) < 0) return -1;
    size = sizeof(guid);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"NetCfgInstanceId", RRF_RT_REG_SZ, NULL, guid, &size) != ERROR_SUCCESS) return -1;
    if (swprintf_s(key, ARRAYSIZE(key), L"SOFTWARE\\Microsoft\\WwanSvc\\Interfaces\\%ls", guid) < 0) return -1;
    size = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ArrivalRadioState", RRF_RT_REG_DWORD, NULL, &value, &size) != ERROR_SUCCESS ||
        value > 1u) return -1;
    if (!value) return 0;
    size = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\RadioManagement\\SystemRadioState",
                     NULL, RRF_RT_REG_DWORD, NULL, &value, &size) != ERROR_SUCCESS) return -1;
    return value == 0u;
}

static void restore_radio_request(QCOM_MBIM_BRIDGE *b) {
    int requested = arrival_radio_state();
    if (requested < 0) return;
    dm_u8 req[32], resp[128];
    dm_u32 len = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_OP_MODE);
    QCOM_DMS_INFO dms;
    if (!mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_GET_OP_MODE, req, n, txn, resp, sizeof(resp), &len) ||
        !qmi_response_ok(resp, len) || !QcomDmsDecodeOpModeResp(resp, len, &dms) || !dms.HasOperatingMode) return;
    if (WaitForSingleObject(b->StopEvent, 0) != WAIT_TIMEOUT || GetSystemMetrics(SM_SHUTTINGDOWN)) return;
    if ((requested && (dms.OperatingMode == 1 || dms.OperatingMode == 5 ||
                       dms.OperatingMode == 6 || dms.OperatingMode == 7)) ||
        (!requested && dms.OperatingMode == 0)) {
        if (mbim_op_set_radio(b, (dm_u32)requested, &b->State))
            b->RadioRecovered = requested;
    }
}

static void notify_data_change(QCOM_MBIM_BRIDGE *b) {
    dm_u8 ind[256];
    dm_u32 n = QcomMbimBuildIndData(&b->State, QCOM_MBIM_CID_CONNECT, ind, sizeof(ind));
    if (n) wwan_send_mbim(b, ind, n);
    n = QcomMbimBuildIndData(&b->State, QCOM_MBIM_CID_IP_CONFIGURATION, ind, sizeof(ind));
    if (n) wwan_send_mbim(b, ind, n);
    b->DataChanged = 0;
}

static void reset_data_link(QCOM_MBIM_BRIDGE *b) {
    QCOM_WWAN_LINK_CFG cfg = {0};
    cfg.Size = sizeof(cfg);
    DWORD ret = 0;
    DeviceIoControl(b->WwanDev, QCOM_WWAN_SET_LINK_IOCTL, &cfg, sizeof(cfg), NULL, 0, &ret, NULL);
    QCOM_MBIM_STATE *st = &b->State;
    if (st->ActivationState != QCOM_MBIM_ACT_DEACTIVATED) b->DataChanged = 1;
    st->ActivationState = QCOM_MBIM_ACT_DEACTIVATED;
    st->Ipv4HostOrder = st->Ipv4GwHostOrder = st->Ipv4PrefixLen = 0;
    st->Ipv4Dns1HostOrder = st->Ipv4Dns2HostOrder = 0;
    b->ActivePdh = 0;
}

static void reconcile_data_link(QCOM_MBIM_BRIDGE *b) {
    if (b->State.ActivationState != QCOM_MBIM_ACT_ACTIVATED) return;
    dm_u8 req[32], resp[128], status;
    dm_u32 len = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_WDS_GET_PKT_SRVC_STATUS);
    QCOM_MBIM_BRIDGE *line = selected_line(b);
    if (!b->State.SwRadioState || line->State.ReadyState != QCOM_MBIM_READY_INITIALIZED ||
        b->BoundSubscription != line->ActiveSubscription + 1u ||
        (mbim_qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_GET_PKT_SRVC_STATUS, req, n, txn, resp, sizeof(resp), &len) &&
         QcomWdsDecodePktSrvcStatus(resp, len, &status) && status == 1)) {
        reset_data_link(b);
        notify_data_change(b);
    }
}

static int mbim_op_connect(void *ctx, dm_u32 session_id, dm_u32 activate, const char *apn, dm_u32 ip_type, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    if (session_id != 0u) return 0;

    dm_u8 req[256], resp[1024];
    dm_u32 rlen = 0;
    dm_u16 txn;

    if (!activate) {
        if (b->ActivePdh) {
            txn = ++b->NextQmiTxn;
            dm_u32 n = QcomWdsBuildStopNet(req, sizeof(req), txn, b->ActivePdh);
            if (!qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_STOP_NET, req, n, txn, resp, sizeof(resp), &rlen, 5000u) ||
                !qmi_applied(resp, rlen)) return 0;
        }
        reset_data_link(b);
        return 1;
    }

    QCOM_MBIM_BRIDGE *line = selected_line(b);
    if (!st->SwRadioState || b->DefaultSlot < 0 || line->State.ActiveSlot != (dm_u32)b->DefaultSlot ||
        line->State.ReadyState != QCOM_MBIM_READY_INITIALIZED) return 0;
    dm_u32 sub = 1u + line->ActiveSubscription;
    if (!select_dds(b, sub)) return 0;
    if (apn && apn[0]) mb_strcpy(line->State.Apn, sizeof(line->State.Apn), apn);
    const char *use_apn = line->State.Apn;
    (void)ip_type;
    st->IpType = 1u;

    if (!b->WdaConfigured) {
        txn = ++b->NextQmiTxn;
        dm_u32 n = QcomDpmBuildOpenPort(req, sizeof(req), txn, QCOM_WDA_EP_TYPE_EMBEDDED, 1u, 2u, 24u);
        (void)mbim_qmi_transact(b, QCOM_QMI_SVC_DPM, QCOM_DPM_OPEN_PORT, req, n, txn, resp, sizeof(resp), &rlen);

        txn = ++b->NextQmiTxn;
        n = QcomWdaBuildSetDataFormat(req, sizeof(req), txn, QCOM_WDA_AGGR_QMAPV5, 7168u, 1u);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_WDA, QCOM_WDA_SET_DATA_FORMAT, req, n, txn, resp, sizeof(resp), &rlen)) {
            b->WdaConfigured = 1;
        }
    }

    txn = ++b->NextQmiTxn;
    dm_u32 n = QcomWdsBuildBindSubscription(req, sizeof(req), txn, sub);
    if (!mbim_qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen) ||
        !qmi_applied(resp, rlen)) return 0;
    txn = ++b->NextQmiTxn;
    n = QcomWdsBuildBindMux(req, sizeof(req), txn, 1u, 1u);
    (void)mbim_qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_BIND_MUX_DATA_PORT, req, n, txn, resp, sizeof(resp), &rlen);

    txn = ++b->NextQmiTxn;
    n = QcomWdsBuildSetIpFamily(req, sizeof(req), txn, 4u);
    (void)mbim_qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_SET_IP_FAMILY, req, n, txn, resp, sizeof(resp), &rlen);

    txn = ++b->NextQmiTxn;
    n = QcomWdsBuildStartNet(req, sizeof(req), txn, use_apn, 4u);
    QCOM_WDS_START_RESP sr;
    memset(&sr, 0, sizeof(sr));
    int start_ok = 0;
    if (qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_START_NET, req, n, txn, resp, sizeof(resp), &rlen, 5000u) &&
        QcomWdsDecodeStartNet(resp, rlen, &sr)) {
        if (sr.QmiResult == 0u || sr.QmiError == 0x001Au  ) {
            if (sr.PacketDataHandle) b->ActivePdh = sr.PacketDataHandle;
            start_ok = 1;
        }
    }

    if (!start_ok) return 0;
    b->BoundSubscription = sub;
    QCOM_WDS_SETTINGS ws;
    int got_ip = 0;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        if (attempt && WaitForSingleObject(b->StopEvent, 250u << (attempt - 1)) != WAIT_TIMEOUT) break;
        txn = ++b->NextQmiTxn;
        n = QcomWdsBuildGetSettings(req, sizeof(req), txn);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_GET_SETTINGS, req, n, txn, resp, sizeof(resp), &rlen) &&
            QcomWdsDecodeSettings(resp, rlen, &ws) && !ws.QmiResult && ws.HasIpv4 && ws.Ipv4Addr) {
            got_ip = 1;
            break;
        }
    }
    if (!got_ip) {
        mbim_op_connect(b, 0, 0, NULL, 0, st);
        return 0;
    }

    dm_u32 mask = 0, synth_gw = 0;
    dm_u8 pref = 30u;
    QcomWwanComputeSubnet(ws.Ipv4Addr, &mask, &synth_gw, &pref);
    st->ActivationState = QCOM_MBIM_ACT_ACTIVATED;
    st->Ipv4HostOrder = ws.Ipv4Addr;
    st->Ipv4PrefixLen = pref;
    st->Ipv4GwHostOrder = (ws.Gateway && ws.Gateway != ws.Ipv4Addr) ? ws.Gateway : synth_gw;
    st->Ipv4Dns1HostOrder = ws.Dns1 ? ws.Dns1 : 0xDF050505u;
    st->Ipv4Dns2HostOrder = ws.Dns2;
    st->Mtu = (ws.Mtu >= 576u && ws.Mtu <= 1500u) ? ws.Mtu : 1500u;

    QCOM_WWAN_LINK_CFG lcfg;
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.Size = sizeof(lcfg);
    lcfg.LinkUp = 1u;
    lcfg.Ipv4HostOrder = st->Ipv4HostOrder;
    lcfg.GwHostOrder = st->Ipv4GwHostOrder;
    lcfg.Mtu = st->Mtu;
    lcfg.MuxId = 1u;
    lcfg.AggrProto = QCOM_WDA_AGGR_QMAPV5;
    lcfg.SessionId = 0u;
    DWORD lret = 0;
    if (!DeviceIoControl(b->WwanDev, QCOM_WWAN_SET_LINK_IOCTL, &lcfg, sizeof(lcfg), NULL, 0, &lret, NULL)) {
        mbim_op_connect(b, 0, 0, NULL, 0, st);
        return 0;
    }
    b->DataChanged = 1;

    return 1;
}

static const char *change_default_slot(QCOM_MBIM_BRIDGE *b, dm_u32 slot) {
    QCOM_MBIM_BRIDGE *target = slot == b->State.ActiveSlot ? b : b->Peer;
    if (slot != target->State.ActiveSlot || target->State.ReadyState != QCOM_MBIM_READY_INITIALIZED)
        return "sim_not_ready";
    for (QCOM_MBIM_BRIDGE *line = b; line; line = line->Peer) {
        int busy = 0;
        EnterCriticalSection(&line->StateLock);
        for (dm_u32 i = 0; i < line->CurrentCalls.Count; ++i)
            if (line->CurrentCalls.Calls[i].State != QCOM_VOICE_STATE_END) busy = 1;
        LeaveCriticalSection(&line->StateLock);
        if (busy) return "call_busy";
    }
    QCOM_MBIM_BRIDGE *old = selected_line(b);
    if (old != target && (b->ActivePdh || b->State.ActivationState == QCOM_MBIM_ACT_ACTIVATED)) {
        if (!mbim_op_connect(b, 0, 0, NULL, 0, &b->State)) return "data_switch_failed";
        notify_data_change(b);
    }
    if ((b->State.SwRadioState && !select_dds(b, 1u + target->ActiveSubscription)) ||
        !save_default_slot(slot)) {
        if (old != target && b->State.SwRadioState && old->State.ReadyState == QCOM_MBIM_READY_INITIALIZED)
            select_dds(b, 1u + old->ActiveSubscription);
        return "data_switch_failed";
    }
    InterlockedExchange(&b->DefaultSlot, (LONG)slot);
    if (old != target) {
        QCOM_MBIM_STATE detached = {0};
        dm_u8 ind[128];
        detached.ReadyState = QCOM_MBIM_READY_SIM_NOT_INS;
        dm_u32 n = QcomMbimBuildIndSubscriberReady(&detached, ind, sizeof(ind));
        if (n) wwan_send_mbim(b, ind, n);
        refresh_home_provider(target);
        refresh_network(target);
        WaitForSingleObject(b->StopEvent, 250);
        notify_subscriber(b, 1);
    }
    broadcast_phone_state(b);
    return NULL;
}

static const char *request_default_slot(QCOM_MBIM_BRIDGE *b, LONG slot) {
    if (InterlockedCompareExchange(&b->SlotBusy, 1, 0)) return "slot_busy";
    ResetEvent(b->SlotDone);
    InterlockedExchange(&b->SlotRequest, slot);
    SetEvent(b->WorkEvent);
    HANDLE waits[] = {b->StopEvent, b->SlotDone};
    DWORD w = WaitForMultipleObjects(2, waits, FALSE, 8000);
    if (w == WAIT_TIMEOUT && InterlockedCompareExchange(&b->SlotRequest, -1, slot) != slot)
        w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    const char *error = w == WAIT_OBJECT_0 + 1 ? b->SlotError : "slot_busy";
    InterlockedExchange(&b->SlotBusy, 0);
    return error;
}

static QCOM_MBIM_BRIDGE *mbim_command_line(QCOM_MBIM_BRIDGE *b, const QCOM_WWAN_MBIM_MSG *msg) {
    if (msg->Length < 48u) return b;
    if (rd32_le(msg->Data) != QCOM_MBIM_COMMAND_MSG) return b;
    dm_u32 cid = rd32_le(msg->Data + 36);
    const dm_u8 *uuid = msg->Data + 20;
    if (cid == QCOM_MBIM_CID_HOME_PROVIDER && !memcmp(uuid, QCOM_MBIM_UUID_BASIC_CONNECT, 16)) {
        QCOM_MBIM_BRIDGE *line = selected_line(b);
        refresh_home_provider(line);
        return line;
    }
    if (!memcmp(uuid, QCOM_MBIM_UUID_SMS, 16)) return selected_line(b);
    if (!memcmp(uuid, QCOM_MBIM_UUID_MS_BC_EXT, 16) &&
        (cid == QCOM_MBIM_CID_MS_PROV_CONTEXT_V2 || cid == QCOM_MBIM_CID_MS_SLOT_MAPPINGS))
        return selected_line(b);
    if (!memcmp(uuid, QCOM_MBIM_UUID_BASIC_CONNECT, 16) &&
        (cid == QCOM_MBIM_CID_SUBSCRIBER_READY || cid == QCOM_MBIM_CID_PROV_CONTEXTS ||
         (cid >= QCOM_MBIM_CID_PIN && cid <= QCOM_MBIM_CID_SIGNAL_STATE))) return selected_line(b);
    return b;
}

static int mbim_op_switch_slot(void *ctx, dm_u32 slot_index, QCOM_MBIM_STATE *st) {
    (void)ctx;
    return slot_index == st->ActiveSlot;
}

static void mbim_op_refresh_stats(void *ctx, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    if (b->WwanDev == INVALID_HANDLE_VALUE) return;
    QCOM_WWAN_STATS ws;
    DWORD ret = 0;
    memset(&ws, 0, sizeof(ws));
    if (DeviceIoControl(b->WwanDev, QCOM_WWAN_GET_STATS_IOCTL, NULL, 0, &ws, sizeof(ws), &ret, NULL)) {
        st->OutPackets = ws.TxIpv4Sent;
        st->OutOctets = ws.TxIpv4Sent * 512ULL;
        st->InPackets = ws.RxIpv4Delivered;
        st->InOctets = ws.RxIpv4Delivered * 512ULL;
        st->OutDiscards = (dm_u32)ws.TxDropped;
        st->InDiscards = (dm_u32)ws.RxDropped;
    }
}

static int send_sms_locked(QCOM_MBIM_BRIDGE *b, const dm_u8 *pdu, dm_u16 pdu_len, dm_u32 *msg_ref_out, int more) {
    dm_u8 req[256], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextWmsTxn;
    dm_u32 n = QcomWmsBuildRawSend(req, sizeof(req), txn, pdu, pdu_len,
        b->LastImsReg == 2 && b->LastImsSms == 2, more);
    return qmi_transact(b, QCOM_QMI_SVC_WMS, QCOM_WMS_RAW_SEND, req, n, txn, resp, sizeof(resp), &rlen, 15000u) &&
        QcomWmsDecodeRawSend(resp, rlen, msg_ref_out);
}

static int mbim_op_sms_send(void *ctx, const dm_u8 *pdu, dm_u16 pdu_len, dm_u32 *msg_ref_out, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = ctx;
    (void)st;
    ensure_wms_initialized(b);
    EnterCriticalSection(&b->WmsOpLock);
    int ok = b->WmsInitialized && send_sms_locked(b, pdu, pdu_len, msg_ref_out, 0);
    LeaveCriticalSection(&b->WmsOpLock);
    return ok;
}

static int mbim_op_sms_delete(void *ctx, dm_u32 flag, dm_u32 index, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    EnterCriticalSection(&b->WmsOpLock);
    dm_u8 req[64], resp[128];
    dm_u32 rlen = 0;
    for (dm_u32 i = 0; i < QCOM_MBIM_SMS_MAX_SLOTS; i++) {
        if (!st->Sms[i].Used) continue;
        int match = 0;
        if (flag == QCOM_MBIM_SMS_FLAG_ALL) match = 1;
        else if (flag == QCOM_MBIM_SMS_FLAG_INDEX) match = (st->Sms[i].Index == index);
        else if (flag == QCOM_MBIM_SMS_FLAG_NEW) match = (st->Sms[i].Status == QCOM_MBIM_SMS_STATUS_NEW);
        else if (flag == QCOM_MBIM_SMS_FLAG_OLD) match = (st->Sms[i].Status == QCOM_MBIM_SMS_STATUS_OLD);
        else if (flag == QCOM_MBIM_SMS_FLAG_SENT) match = (st->Sms[i].Status == QCOM_MBIM_SMS_STATUS_SENT);
        else if (flag == QCOM_MBIM_SMS_FLAG_DRAFT) match = (st->Sms[i].Status == QCOM_MBIM_SMS_STATUS_DRAFT);
        if (match && st->Sms[i].ModemStorage != QCOM_WMS_STORAGE_NONE) {
            dm_u16 txn = ++b->NextWmsTxn;
            dm_u32 n = QcomWmsBuildDelete(req, sizeof(req), txn, st->Sms[i].ModemStorage,
                                          1, st->Sms[i].ModemIndex, 0, 0u);
            if (n) {
                (void)qmi_transact(b, QCOM_QMI_SVC_WMS, QCOM_WMS_DELETE, req, n, txn, resp, sizeof(resp), &rlen, 2000u);
            }
        }
    }
    QcomMbimSmsStoreDeleteLocal(st, flag, index);
    LeaveCriticalSection(&b->WmsOpLock);
    return 1;
}

static int mbim_op_sms_set_config(void *ctx, const char *sc_addr, QCOM_MBIM_STATE *st) {
    (void)ctx;
    (void)sc_addr;
    (void)st;
    return 1;
}

static int is_emergency_number(const char *s) {
    if (!s) return 0;
    static const char *const kEmerg[] = { "110", "112", "119", "120", "122", "911" };
    for (dm_u32 i = 0; i < 6u; i++) {
        const char *a = s, *b = kEmerg[i];
        while (*a && *b && *a == *b) { a++; b++; }
        if (*a == '\0' && *b == '\0') return 1;
    }
    return 0;
}

static int voice_dtmf_command(QCOM_MBIM_BRIDGE *b, dm_u16 opcode, dm_u8 cid, char digit) {
    dm_u8 req[32], resp[128];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextVoiceTxn;
    dm_u32 n = opcode == QCOM_VOICE_START_DTMF
        ? QcomVoiceBuildStartDtmf(req, sizeof(req), txn, cid, digit)
        : QcomVoiceBuildStopDtmf(req, sizeof(req), txn, cid);
    QCOM_VOICE_CALL_RESP vr;
    return n && qmi_transact(b, QCOM_QMI_SVC_VOICE, opcode, req, n, txn, resp, sizeof(resp), &rlen, 1200u) &&
        QcomVoiceDecodeCallResp(resp, rlen, opcode, &vr) && vr.QmiResult == 0u;
}

static int voice_send_dtmf_locked(QCOM_MBIM_BRIDGE *b, dm_u8 cid, dm_u8 mode, const char *digits) {
    if (mode == QCOM_VOICE_MODE_CDMA) {
        dm_u8 req[96], resp[128];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextVoiceTxn;
        dm_u32 n = QcomVoiceBuildBurstDtmf(req, sizeof(req), txn, cid, digits);
        QCOM_VOICE_CALL_RESP vr;
        return n && qmi_transact(b, QCOM_QMI_SVC_VOICE, QCOM_VOICE_BURST_DTMF, req, n, txn, resp, sizeof(resp), &rlen, 3000u) &&
            QcomVoiceDecodeCallResp(resp, rlen, QCOM_VOICE_BURST_DTMF, &vr) && vr.QmiResult == 0u;
    }
    for (dm_u32 i = 0; digits[i]; i++) {
        int started = voice_dtmf_command(b, QCOM_VOICE_START_DTMF, cid, digits[i]);
        int elapsed = started && WaitForSingleObject(b->StopEvent, 120u) == WAIT_TIMEOUT;

        int stopped = voice_dtmf_command(b, QCOM_VOICE_STOP_DTMF, cid, 0);
        if (!stopped) stopped = voice_dtmf_command(b, QCOM_VOICE_STOP_DTMF, cid, 0);
        if (!elapsed || !stopped) return 0;
        if (digits[i + 1] && WaitForSingleObject(b->StopEvent, 80u) != WAIT_TIMEOUT) return 0;
    }
    return 1;
}

static dm_u32 line_request(void *ctx, const TELEPHONY_REQ *req, char *resp_out, dm_u32 resp_cap) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    if (!b || !req) return 0u;

    if (req->Cmd == TELEPHONY_CMD_PING) {
        return TelephonyFormatResp(resp_out, resp_cap, req->Id, 1, NULL, 0u, 0u, 0u);
    }

    if (req->Cmd == TELEPHONY_CMD_GET_STATE) {
        TELEPHONY_STATE_SNAPSHOT snap;
        build_phone_state_snapshot(b, &snap);
        return TelephonyFormatState(resp_out, resp_cap, 0, req->Id, &snap);
    }

    if (req->Cmd == TELEPHONY_CMD_DIAL) {
        if (!req->Number[0]) return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "empty_number", 0u, 0u, 0u);
        if (!b->State.SwRadioState) return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "radio_off", 0u, 0u, 0u);
        dm_u8 qreq[128], qresp[256];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextVoiceTxn;
        dm_u8 ctype = is_emergency_number(req->Number) ? QCOM_VOICE_TYPE_EMERGENCY : 0xFFu;
        dm_u32 n = QcomVoiceBuildDialCall(qreq, sizeof(qreq), txn, req->Number, ctype);
        QCOM_VOICE_CALL_RESP vr;
        memset(&vr, 0, sizeof(vr));
        int ok = 0;
        if (n && qmi_transact(b, QCOM_QMI_SVC_VOICE, QCOM_VOICE_DIAL_CALL, qreq, n, txn, qresp, sizeof(qresp), &rlen, 5000u) &&
            QcomVoiceDecodeCallResp(qresp, rlen, QCOM_VOICE_DIAL_CALL, &vr) && vr.QmiResult == 0u) {
            ok = 1;
        }
        b->VoiceFailedDial = !ok;
        (void)refresh_voice_calls_locked(b);
        broadcast_phone_state(b);

        return TelephonyFormatResp(resp_out, resp_cap, req->Id, ok,
                                   ok ? NULL : (vr.QmiError == 13u ? "no_network" : "dial_failed"), vr.CallId, 0u, 0u);
    }

    if (req->Cmd == TELEPHONY_CMD_ANSWER) {
        dm_u8 cid = req->CallId;
        if (cid == 0u) {
            EnterCriticalSection(&b->StateLock);
            for (dm_u32 i = 0; i < b->CurrentCalls.Count; i++) {
                dm_u8 st = b->CurrentCalls.Calls[i].State;
                if (st == QCOM_VOICE_STATE_INCOMING || st == QCOM_VOICE_STATE_WAITING || st == QCOM_VOICE_STATE_SETUP) {
                    cid = b->CurrentCalls.Calls[i].CallId;
                    break;
                }
            }
            LeaveCriticalSection(&b->StateLock);
        }
        if (cid == 0u) return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "no_incoming_call", 0u, 0u, 0u);
        dm_u8 qreq[64], qresp[256];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextVoiceTxn;
        dm_u32 n = QcomVoiceBuildAnswerCall(qreq, sizeof(qreq), txn, cid);
        QCOM_VOICE_CALL_RESP vr;
        memset(&vr, 0, sizeof(vr));
        int ok = (n && qmi_transact(b, QCOM_QMI_SVC_VOICE, QCOM_VOICE_ANSWER_CALL, qreq, n, txn, qresp, sizeof(qresp), &rlen, 4000u) &&
                  QcomVoiceDecodeCallResp(qresp, rlen, QCOM_VOICE_ANSWER_CALL, &vr) && vr.QmiResult == 0u) ? 1 : 0;
        (void)refresh_voice_calls_locked(b);
        broadcast_phone_state(b);

        return TelephonyFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : "answer_failed", cid, 0u, 0u);
    }

    if (req->Cmd == TELEPHONY_CMD_HANGUP) {
        dm_u8 cid = req->CallId;
        if (cid == 0u) {
            EnterCriticalSection(&b->StateLock);
            for (dm_u32 i = 0; i < b->CurrentCalls.Count; i++) {
                if (b->CurrentCalls.Calls[i].State != QCOM_VOICE_STATE_END) {
                    cid = b->CurrentCalls.Calls[i].CallId;
                    break;
                }
            }
            LeaveCriticalSection(&b->StateLock);
        }
        if (cid == 0u) return TelephonyFormatResp(resp_out, resp_cap, req->Id, 1, NULL, 0u, 0u, 0u);
        dm_u8 qreq[64], qresp[256];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextVoiceTxn;
        dm_u32 n = QcomVoiceBuildEndCall(qreq, sizeof(qreq), txn, cid);
        QCOM_VOICE_CALL_RESP vr;
        memset(&vr, 0, sizeof(vr));
        int ok = (n && qmi_transact(b, QCOM_QMI_SVC_VOICE, QCOM_VOICE_END_CALL, qreq, n, txn, qresp, sizeof(qresp), &rlen, 4000u) &&
                  QcomVoiceDecodeCallResp(qresp, rlen, QCOM_VOICE_END_CALL, &vr) && vr.QmiResult == 0u) ? 1 : 0;
        int synced = refresh_voice_calls_locked(b);
        if (!ok && vr.QmiError == 41u && synced) {
            int active = 0;
            EnterCriticalSection(&b->StateLock);
            for (dm_u32 i = 0; i < b->CurrentCalls.Count; i++)
                if (b->CurrentCalls.Calls[i].CallId == cid && b->CurrentCalls.Calls[i].State != QCOM_VOICE_STATE_END) active = 1;
            LeaveCriticalSection(&b->StateLock);
            if (!active) ok = 1;
        }
        broadcast_phone_state(b);

        return TelephonyFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : "hangup_failed", cid, 0u, 0u);
    }

    if (req->Cmd == TELEPHONY_CMD_DTMF) {
        if (!req->Text[0] || strlen(req->Text) > 32u) return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "bad_dtmf", 0u, 0u, 0u);
        for (dm_u32 i = 0; req->Text[i]; i++) {
            char c = req->Text[i];
            if (!((c >= '0' && c <= '9') || c == '*' || c == '#' || (c >= 'A' && c <= 'D') || (c >= 'a' && c <= 'd')))
                return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "bad_dtmf", 0u, 0u, 0u);
        }
        dm_u8 cid = 0, mode = 0;
        EnterCriticalSection(&b->StateLock);
        if (req->Slot == b->State.ActiveSlot) {
            for (dm_u32 i = 0; i < b->CurrentCalls.Count; i++) {
                const QCOM_VOICE_CALL_INFO *call = &b->CurrentCalls.Calls[i];
                if ((!req->CallId || req->CallId == call->CallId) && call->State == QCOM_VOICE_STATE_CONVERSATION) {
                    cid = call->CallId; mode = call->Mode; break;
                }
            }
        }
        LeaveCriticalSection(&b->StateLock);
        int ok = cid && voice_send_dtmf_locked(b, cid, mode, req->Text);
        return TelephonyFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : cid ? "dtmf_failed" : "no_active_call", cid, 0u, 0u);
    }

    if (req->Cmd == TELEPHONY_CMD_SET_AUDIO) {
        if (req->Route[0] && strcmp(req->Route, "earpiece") && strcmp(req->Route, "speaker"))
            return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "invalid_audio_route", 0u, 0u, 0u);
        EnterCriticalSection(&b->VoiceOpLock);
        EnterCriticalSection(&b->StateLock);
        if (req->Route[0]) mb_strcpy(b->AudioRoute, sizeof(b->AudioRoute), req->Route);
        if (req->HasMute) b->AudioMute = req->Mute;
        LeaveCriticalSection(&b->StateLock);
        int ok = SetEvent(b->Root->AudioEvent) != 0;
        LeaveCriticalSection(&b->VoiceOpLock);
        broadcast_phone_state(b);
        return TelephonyFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : "audio_unavailable", 0u, 0u, 0u);
    }

    if (req->Cmd == TELEPHONY_CMD_SEND_SMS) {
        if (!req->Number[0] || !req->Text[0]) {
            return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "empty_sms", 0u, 0u, 0u);
        }
        dm_u8 (*pdus)[QCOM_SMS_MAX_PDU_BYTES] = (dm_u8 (*)[QCOM_SMS_MAX_PDU_BYTES])VirtualAlloc(
            NULL, TELEPHONY_SMS_PARTS * QCOM_SMS_MAX_PDU_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!pdus) return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "oom", 0u, 0u, 0u);
        dm_u16 lens[TELEPHONY_SMS_PARTS];
        dm_u32 parts = 0;
        dm_u8 ref = ++b->NextSmsConcatRef;
        if (ref == 0u) ref = ++b->NextSmsConcatRef;
        int enc_ok = QcomSmsEncodeSubmitMultipart(req->Number, req->Text, ref, pdus, lens, TELEPHONY_SMS_PARTS, &parts);
        int all_ok = enc_ok && parts > 0u;
        dm_u32 last_msg_id = 0u;
        for (dm_u32 i = 0; all_ok && i < parts; i++)
            all_ok = send_sms_locked(b, pdus[i], lens[i], &last_msg_id, i + 1u < parts);
        VirtualFree(pdus, 0, MEM_RELEASE);
        return TelephonyFormatResp(resp_out, resp_cap, req->Id, all_ok,
                                   all_ok ? NULL : (enc_ok ? "sms_send_failed" : "sms_encode_failed"),
                                   0u, last_msg_id, parts);
    }

    if (req->Cmd == TELEPHONY_CMD_SWITCH_SLOT) {
        const char *error = request_default_slot(b, req->Slot);
        return TelephonyFormatResp(resp_out, resp_cap, req->Id, !error, error, 0u, 0u, 0u);
    }

    return TelephonyFormatResp(resp_out, resp_cap, req->Id, 0, "unknown_cmd", 0u, 0u, 0u);
}

static dm_u32 phone_ipc_on_req(void *ctx, const TELEPHONY_REQ *req, char *out, dm_u32 cap) {
    QCOM_MBIM_BRIDGE *root = ctx;
    if (!root || !req) return 0;
    if (req->Cmd == TELEPHONY_CMD_REFRESH_CALLS) {
        int ok = 1;
        for (QCOM_MBIM_BRIDGE *line = root; line; line = line->Peer) {
            if (line->State.ReadyState != QCOM_MBIM_READY_INITIALIZED) continue;
            ensure_voice_initialized(line);
            EnterCriticalSection(&line->VoiceOpLock);
            if (!line->VoiceInitialized || !refresh_voice_calls_locked(line)) ok = 0;
            LeaveCriticalSection(&line->VoiceOpLock);
        }
        broadcast_phone_state(root);
        return TelephonyFormatResp(out, cap, req->Id, ok, ok ? NULL : "refresh_failed", 0, 0, 0);
    }
    int sms = req->Cmd == TELEPHONY_CMD_SEND_SMS;
    if (!sms && req->Cmd != TELEPHONY_CMD_DIAL && req->Cmd != TELEPHONY_CMD_ANSWER &&
        req->Cmd != TELEPHONY_CMD_HANGUP && req->Cmd != TELEPHONY_CMD_DTMF)
        return line_request(root, req, out, cap);
    QCOM_MBIM_BRIDGE *line = req->Slot == root->State.ActiveSlot ? root : root->Peer;
    CRITICAL_SECTION *lock = sms ? &line->WmsOpLock : &line->VoiceOpLock;
    EnterCriticalSection(lock);
    dm_u32 n;
    int emergency = req->Cmd == TELEPHONY_CMD_DIAL && is_emergency_number(req->Number);
    if (line->State.ActiveSlot != req->Slot || (!emergency && line->State.ReadyState != QCOM_MBIM_READY_INITIALIZED)) {
        n = TelephonyFormatResp(out, cap, req->Id, 0, "sim_not_ready", 0, 0, 0);
    } else {
        if (sms) ensure_wms_initialized(line);
        else ensure_voice_initialized(line);
        if (!emergency && !(sms ? line->WmsInitialized : line->VoiceInitialized))
            n = TelephonyFormatResp(out, cap, req->Id, 0, "subscription_not_bound", 0, 0, 0);
        else n = line_request(line, req, out, cap);
    }
    LeaveCriticalSection(lock);
    return n;
}

static int wait_service_state(SC_HANDLE service, DWORD target) {
    SERVICE_STATUS status;
    for (unsigned i = 0; i < 50; i++) {
        if (!QueryServiceStatus(service, &status)) return 0;
        if (status.dwCurrentState == target) return 1;
        Sleep(100);
    }
    return 0;
}

static DWORD WINAPI wwansvc_refresh_thread(LPVOID param) {
    QCOM_MBIM_BRIDGE *b = param;
    if (WaitForSingleObject(b->StopEvent, 1000) != WAIT_TIMEOUT || GetSystemMetrics(SM_SHUTTINGDOWN) ||
        b->State.ActivationState == QCOM_MBIM_ACT_ACTIVATED || !b->State.SwRadioState) return 0;
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    DWORD access = SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS;
    SC_HANDLE svc = OpenServiceW(scm, L"WwanSvc", access);
    SC_HANDLE lpa = OpenServiceW(scm, L"wlpasvc", access);
    SERVICE_STATUS ss;
    int stopped_lpa = 0;
    if (svc && QueryServiceStatus(svc, &ss) && ss.dwCurrentState == SERVICE_RUNNING) {
        int stopping = ControlService(svc, SERVICE_CONTROL_STOP, &ss);
        if (!stopping && GetLastError() == ERROR_DEPENDENT_SERVICES_RUNNING && lpa &&
            QueryServiceStatus(lpa, &ss) && ss.dwCurrentState == SERVICE_RUNNING &&
            ControlService(lpa, SERVICE_CONTROL_STOP, &ss)) {
            stopped_lpa = 1;
            if (wait_service_state(lpa, SERVICE_STOPPED)) stopping = ControlService(svc, SERVICE_CONTROL_STOP, &ss);
        }
        if (stopping && wait_service_state(svc, SERVICE_STOPPED)) {
            StartServiceW(svc, 0, NULL);
            wait_service_state(svc, SERVICE_RUNNING);
        }
        if (stopped_lpa) StartServiceW(lpa, 0, NULL);
    }
    if (lpa) CloseServiceHandle(lpa);
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return 0;
}

static void maybe_refresh_wwansvc_after_fallback(QCOM_MBIM_BRIDGE *b) {
    if (!b->RadioRecovered || b->WwanRefreshed || b->WwanDev == INVALID_HANDLE_VALUE ||
        b->State.ReadyState != QCOM_MBIM_READY_INITIALIZED ||
        (b->State.RegisterState != QCOM_MBIM_REG_HOME && b->State.RegisterState != QCOM_MBIM_REG_ROAMING)) return;
    QCOM_WWAN_STATS ws;
    DWORD ret = 0;
    memset(&ws, 0, sizeof(ws));
    if (DeviceIoControl(b->WwanDev, QCOM_WWAN_GET_STATS_IOCTL, NULL, 0, &ws, sizeof(ws), &ret, NULL) &&
        ws.MbimFallback && !ws.LinkUp) {
        b->RefreshThread = CreateThread(NULL, 0, wwansvc_refresh_thread, b, 0, NULL);
        if (b->RefreshThread) b->WwanRefreshed = 1;
    }
}

static DWORD WINAPI mbim_receive_thread(LPVOID param) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)param;
    HANDLE waits[2] = { b->StopEvent, b->MbimRxConsumed };
    HANDLE rx_dev = CreateFileW(QCOM_WWAN_USER_PATH_W, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (rx_dev == INVALID_HANDLE_VALUE) {
        b->MbimRxError = GetLastError();
        SetEvent(b->MbimRxReady);
        return 0;
    }
    while (WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0) {
        QCOM_WWAN_MBIM_WAIT_REQ req = { 500u, 0u };
        DWORD got = 0u;
        BOOL ok = DeviceIoControl(rx_dev, QCOM_WWAN_MBIM_RX_IOCTL,
            &req, sizeof(req), &b->MbimRx, sizeof(b->MbimRx), &got, NULL);
        if (!ok) {
            DWORD error = GetLastError();
            if (error == ERROR_SEM_TIMEOUT || error == WAIT_TIMEOUT || error == ERROR_IO_PENDING) continue;
            b->MbimRxError = error;
            SetEvent(b->MbimRxReady);
            break;
        }
        if (got < sizeof(b->MbimRx) || b->MbimRx.Length < 12u) continue;
        b->MbimRxError = 0u;
        SetEvent(b->MbimRxReady);
        if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1u) break;
    }
    CloseHandle(rx_dev);
    return 0;
}

static void initialize_lines(QCOM_MBIM_BRIDGE *root) {
    for (QCOM_MBIM_BRIDGE *line = root; line; line = line->Peer) {
        if (line->State.ReadyState != QCOM_MBIM_READY_INITIALIZED) continue;
        ensure_wms_initialized(line);
        ensure_voice_initialized(line);
        refresh_imsa_status(line);
    }
    broadcast_phone_state(root);
}

static DWORD WINAPI mbim_thread_fn(LPVOID param) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)param;
    static const QCOM_MBIM_OPS kOps = {
        mbim_op_set_radio,
        mbim_op_connect,
        mbim_op_switch_slot,
        mbim_op_refresh_stats,
        mbim_op_sms_send,
        mbim_op_sms_delete,
        mbim_op_sms_set_config
    };
    QCOM_WWAN_MBIM_MSG rx_msg;
    dm_u8 rsp_buf[QCOM_WWAN_MBIM_MAX_FRAG];

    while (WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0) {
        if (b->WwanDev == INVALID_HANDLE_VALUE) {
            b->WwanDev = CreateFileW(QCOM_WWAN_USER_PATH_W, GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (b->WwanDev == INVALID_HANDLE_VALUE) {
                Sleep(500);
                continue;
            }
            QCOM_WWAN_MBIM_ATTACH_REQ att = { 1u, 0u };
            DWORD aret = 0;
            (void)DeviceIoControl(b->WwanDev, QCOM_WWAN_MBIM_ATTACH_IOCTL,
                                       &att, sizeof(att), NULL, 0, &aret, NULL);

            while (!register_state_events(b) && WaitForSingleObject(b->StopEvent, 500u) == WAIT_TIMEOUT) { }
            if (WaitForSingleObject(b->StopEvent, 0) == WAIT_OBJECT_0) break;
            refresh_dynamic_state(b, 0);
            restore_radio_request(b);
            if (InterlockedExchange(&b->DynamicDirty, 0)) refresh_dynamic_state(b, 0);
            maybe_refresh_wwansvc_after_fallback(b);
            dm_u32 ilen;
            if ((ilen = QcomMbimBuildIndRadioState(&b->State, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            if ((ilen = QcomMbimBuildIndSlotStatus(&b->State, 0u, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            if ((ilen = QcomMbimBuildIndSlotStatus(&b->State, 1u, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            notify_subscriber(b, 1);
            broadcast_phone_state(b);
            b->MbimRxThread = CreateThread(NULL, 0, mbim_receive_thread, b, 0, NULL);
            if (!b->MbimRxThread) break;
            initialize_lines(b);
        }

        HANDLE work_waits[3] = { b->StopEvent, b->WorkEvent, b->MbimRxReady };
        while (WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0 && b->WwanDev != INVALID_HANDLE_VALUE) {
            DWORD wake = WaitForMultipleObjects(3, work_waits, FALSE, sim_retry_wait(b));
            if (!sim_retry_wait(b)) InterlockedExchange(&b->DynamicDirty, 1);
            if (wake == WAIT_OBJECT_0 || wake == WAIT_FAILED) break;
            LONG slot = InterlockedExchange(&b->SlotRequest, -1);
            if (slot >= 0) {
                b->SlotError = change_default_slot(b, (dm_u32)slot);
                SetEvent(b->SlotDone);
            }
            int received = wake == WAIT_OBJECT_0 + 2u;
            BOOL ok = received && b->MbimRxError == 0u;
            if (ok) rx_msg = b->MbimRx;
            if (ok && rx_msg.Length >= 12u) {
                QCOM_MBIM_BRIDGE *line = mbim_command_line(b, &rx_msg);
                dm_u32 rlen = QcomMbimHandleMessage(&line->State, &kOps, line,
                                                    rx_msg.Data, rx_msg.Length,
                                                    rsp_buf, sizeof(rsp_buf));
                b->Peer->State.HostMbimExtVer = b->State.HostMbimExtVer;
                if (rlen > 0u) {
                    if (wwan_send_mbim(b, rsp_buf, rlen) && rlen >= 48u &&
                        rd32_le(rsp_buf) == QCOM_MBIM_COMMAND_DONE &&
                        rd32_le(rsp_buf + 40) == QCOM_MBIM_STATUS_SUCCESS &&
                        !memcmp(rsp_buf + 20, QCOM_MBIM_UUID_BASIC_CONNECT, 16)) {
                        dm_u32 cid = rd32_le(rsp_buf + 36);
                        if (cid == QCOM_MBIM_CID_DEV_SVC_SUB_LIST && rlen >= 52u && rd32_le(rsp_buf + 48))
                            notify_subscriber(b, 1);
                        else if (cid == QCOM_MBIM_CID_HOME_PROVIDER && b->NetworkSyncPending && line->State.HomeProviderName[0]) {
                            b->NetworkSyncPending = 0;
                            notify_subscriber(b, 0);
                        }
                    }
                    if (b->DataChanged) notify_data_change(b);
                }

            } else if (received && !ok) {
                DWORD err = b->MbimRxError;
                if (err != ERROR_SEM_TIMEOUT && err != WAIT_TIMEOUT && err != ERROR_IO_PENDING) {
                    WaitForSingleObject(b->MbimRxThread, INFINITE);
                    CloseHandle(b->MbimRxThread);
                    b->MbimRxThread = NULL;
                    CloseHandle(b->WwanDev);
                    b->WwanDev = INVALID_HANDLE_VALUE;
                    break;
                }
            }

            if (received) SetEvent(b->MbimRxConsumed);
            for (QCOM_MBIM_BRIDGE *line = b; line; line = line->Peer) {
                if (line->WmsInitialized) drain_wms_indications(line);
                if (line->VoiceInitialized) drain_voice_indications(line);
                if (InterlockedExchange(&line->ImsaDirty, 0)) refresh_imsa_status(line);
            }
            if (InterlockedExchange(&b->DynamicDirty, 0)) {
                refresh_dynamic_state(b, 1);
                reconcile_data_link(b);
                initialize_lines(b);
                maybe_refresh_wwansvc_after_fallback(b);
            }
            if (InterlockedExchange(&b->Peer->DynamicDirty, 0) &&
                b->Peer->State.ReadyState == QCOM_MBIM_READY_INITIALIZED) {
                int had_home = b->Peer->State.HomeProviderName[0] != 0;
                refresh_network(b->Peer);
                refresh_home_provider(b->Peer);
                if (selected_line(b) == b->Peer) notify_subscriber(b, !had_home && b->Peer->State.HomeProviderName[0]);
                update_ims_registration(b);
                refresh_imsa_status(b->Peer);
                broadcast_phone_state(b);
            }
        }
    }

    if (b->MbimRxThread) {
        WaitForSingleObject(b->MbimRxThread, INFINITE);
        CloseHandle(b->MbimRxThread);
        b->MbimRxThread = NULL;
    }
    if (b->WwanDev != INVALID_HANDLE_VALUE) {
        QCOM_WWAN_MBIM_ATTACH_REQ det = { 0u, 0u };
        DWORD dret = 0;
        DeviceIoControl(b->WwanDev, QCOM_WWAN_MBIM_ATTACH_IOCTL, &det, sizeof(det), NULL, 0, &dret, NULL);
        CloseHandle(b->WwanDev);
        b->WwanDev = INVALID_HANDLE_VALUE;
    }
    if (b->OwnsModemTxDev && b->ModemTxDev != INVALID_HANDLE_VALUE) {
        CloseHandle(b->ModemTxDev);
        b->ModemTxDev = INVALID_HANDLE_VALUE;
        b->OwnsModemTxDev = 0;
    }
    return 0;
}

static int init_line(QCOM_MBIM_BRIDGE *b, QCOM_MBIM_BRIDGE *root, HANDLE modem_dev, HANDLE stop_event) {
    if (!b || modem_dev == INVALID_HANDLE_VALUE) return 0;
    memset(b, 0, sizeof(*b));
    b->Root = root;
    b->PortOffset = b == root ? 0 : QCOM_MODEM_SECONDARY_OFFSET;
    b->ModemDev = modem_dev;
    b->ModemTxDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    b->OwnsModemTxDev = (b->ModemTxDev != INVALID_HANDLE_VALUE) ? 1 : 0;
    b->WwanDev = INVALID_HANDLE_VALUE;
    b->StopEvent = stop_event;
    b->NextQmiTxn = 500u;
    b->NextSmsConcatRef = (dm_u8)GetTickCount();
    b->NextWmsTxn = 900u;
    b->NextVoiceTxn = 1300u;
    b->LastImsReg = -1;
    b->AudioRequest = ~0u;
    mb_strcpy(b->AudioRoute, sizeof(b->AudioRoute), "earpiece");
    QcomMbimStateInit(&b->State);
    if (b == root) {
        b->WorkEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        b->MbimRxReady = CreateEventW(NULL, FALSE, FALSE, NULL);
        b->MbimRxConsumed = CreateEventW(NULL, FALSE, FALSE, NULL);
        b->AudioEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!b->WorkEvent || !b->MbimRxReady || !b->MbimRxConsumed || !b->AudioEvent) return 0;
    }
    QCOM_QMI_QUEUE *queues[] = {&b->Qrtr, &b->Voice, &b->Wms};
    for (unsigned i = 0; i < ARRAYSIZE(queues); ++i) {
        InitializeCriticalSection(&queues[i]->Lock);
        queues[i]->Event = CreateEventW(NULL, FALSE, FALSE, NULL);
    }
    InitializeCriticalSection(&b->WmsOpLock);
    InitializeCriticalSection(&b->VoiceOpLock);
    InitializeCriticalSection(&b->StateLock);
    b->Started = 1;
    return b->Qrtr.Event && b->Wms.Event && b->Voice.Event;
}

int QcomMbimBridgeStart(QCOM_MBIM_BRIDGE *b, QCOM_MBIM_BRIDGE *peer, HANDLE modem_dev, HANDLE stop_event) {
    if (!init_line(b, b, modem_dev, stop_event)) return 0;
    DWORD slot = 0, size = sizeof(slot);
    LONG result = RegGetValueW(HKEY_LOCAL_MACHINE, slot_key, L"DefaultSlot", RRF_RT_REG_DWORD, NULL, &slot, &size);
    b->DefaultSlot = result == ERROR_SUCCESS && slot < 2 ? (LONG)slot :
        (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND ? -1 : -2);
    b->SlotRequest = -1;
    b->SlotDone = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!b->SlotDone) return 0;
    b->Peer = peer;
    if (!init_line(peer, b, modem_dev, stop_event)) return 0;
    peer->State.ActiveSlot = 1;
    peer->ActiveSubscription = 1;
    b->AudioThread = CreateThread(NULL, 0, voice_audio_thread, b, 0, NULL);
    if (!b->AudioThread) return 0;
    (void)TelephonyIpcStart(&b->Root->PhoneIpc, stop_event, phone_ipc_on_req, b);
    b->Thread = CreateThread(NULL, 0, mbim_thread_fn, b, 0, NULL);
    return b->Thread != NULL ? 1 : 0;
}

void QcomMbimBridgeStop(QCOM_MBIM_BRIDGE *b) {
    if (!b || !b->Started) return;
    b->Started = 0;
    if (b == b->Root) TelephonyIpcStop(&b->PhoneIpc);

    if (b->Thread) {
        WaitForSingleObject(b->Thread, INFINITE);
        CloseHandle(b->Thread);
        b->Thread = NULL;
    }
    QCOM_QMI_QUEUE *queues[] = {&b->Qrtr, &b->Voice, &b->Wms};
    for (unsigned i = 0; i < ARRAYSIZE(queues); ++i) {
        if (queues[i]->Event) CloseHandle(queues[i]->Event);
        DeleteCriticalSection(&queues[i]->Lock);
    }
    if (b->AudioThread) { WaitForSingleObject(b->AudioThread, INFINITE); CloseHandle(b->AudioThread); }
    if (b->RefreshThread) {
        WaitForSingleObject(b->RefreshThread, INFINITE);
        CloseHandle(b->RefreshThread);
    }
    if (b->Peer) QcomMbimBridgeStop(b->Peer);
    if (b->OwnsModemTxDev) CloseHandle(b->ModemTxDev);
    if (b->SlotDone) CloseHandle(b->SlotDone);
    if (b->AudioEvent) CloseHandle(b->AudioEvent);
    if (b == b->Root) {
        CloseHandle(b->WorkEvent);
        CloseHandle(b->MbimRxReady);
        CloseHandle(b->MbimRxConsumed);
    }
    DeleteCriticalSection(&b->WmsOpLock);
    DeleteCriticalSection(&b->VoiceOpLock);
    DeleteCriticalSection(&b->StateLock);
}
