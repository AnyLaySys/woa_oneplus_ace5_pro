#include "mbim_bridge.h"
#include "proto.h"
#include "wms.h"
#include "voice.h"
#include "../qcom-audio/voice.h"
#include "ims_dcm.h"
#include "phone_ipc.h"
#include <stdio.h>
#include "../qcom-wwan/wwan_abi.h"

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int v, size_t n);
int memcmp(const void *a, const void *b, size_t n);
int strcmp(const char *a, const char *b);
size_t strlen(const char *s);

static int qmi_response_ok(const dm_u8 *buf, dm_u32 len);
static dm_u32 qmi_response_error(const dm_u8 *buf, dm_u32 len);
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
    b->ImsDcm = ims_dcm;
}

void QcomMbimBridgeDeliverQrtr(QCOM_MBIM_BRIDGE *b, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len) {
    if (!b || !b->Started || !data || len == 0u || len > 2048u) return;
    QCOM_QMI_MSG q;
    if (QcomQmiDecode(data, len, &q) && q.Flags == QCOM_QMI_INDICATION) {
        InterlockedExchange(&b->DynamicDirty, 1);
        SetEvent(b->WorkEvent);
        return;
    }
    EnterCriticalSection(&b->QrtrLock);
    dm_u32 next = (b->QrtrHead + 1u) % QCOM_MBIM_QRTR_Q_SLOTS;
    if (next != b->QrtrTail) {
        QCOM_MBIM_QRTR_SLOT *slot = &b->QrtrQ[b->QrtrHead];
        slot->SrcNode = src_node;
        slot->SrcPort = src_port;
        slot->Len = len;
        memcpy(slot->Data, data, len);
        b->QrtrHead = next;
        SetEvent(b->QrtrRxEvent);
    }
    LeaveCriticalSection(&b->QrtrLock);
}

void QcomMbimBridgeDeliverWms(QCOM_MBIM_BRIDGE *b, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len) {
    if (!b || !b->Started || !data || len == 0u || len > 2048u) return;
    QCOM_QMI_MSG q;
    int indication = QcomQmiDecode(data, len, &q) && q.Flags == QCOM_QMI_INDICATION;
    if (indication && (q.MsgId == 0x0023u || q.MsgId == 0x0024u)) {
        InterlockedExchange(&b->ImsaDirty, 1);
        SetEvent(b->WorkEvent);
        return;
    }
    EnterCriticalSection(&b->WmsLock);
    dm_u32 next = (b->WmsHead + 1u) % QCOM_MBIM_QRTR_Q_SLOTS;
    if (next != b->WmsTail) {
        QCOM_MBIM_QRTR_SLOT *slot = &b->WmsQ[b->WmsHead];
        slot->SrcNode = src_node;
        slot->SrcPort = src_port;
        slot->Len = len;
        memcpy(slot->Data, data, len);
        b->WmsHead = next;
        SetEvent(b->WmsRxEvent);
    }
    LeaveCriticalSection(&b->WmsLock);
    if (indication) SetEvent(b->WorkEvent);
}

void QcomMbimBridgeDeliverVoice(QCOM_MBIM_BRIDGE *b, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len) {
    if (!b || !b->Started || !data || len == 0u || len > 2048u) return;
    EnterCriticalSection(&b->VoiceLock);
    dm_u32 next = (b->VoiceHead + 1u) % QCOM_MBIM_QRTR_Q_SLOTS;
    if (next != b->VoiceTail) {
        QCOM_MBIM_QRTR_SLOT *slot = &b->VoiceQ[b->VoiceHead];
        slot->SrcNode = src_node;
        slot->SrcPort = src_port;
        slot->Len = len;
        memcpy(slot->Data, data, len);
        b->VoiceHead = next;
        SetEvent(b->VoiceRxEvent);
    }
    LeaveCriticalSection(&b->VoiceLock);
    QCOM_QMI_MSG q;
    if (QcomQmiDecode(data, len, &q) && q.Flags == QCOM_QMI_INDICATION) SetEvent(b->WorkEvent);
}

static int find_qmi_server(QCOM_MBIM_BRIDGE *b, dm_u32 svc, dm_u32 *node_out, dm_u32 *port_out) {
    static QCOM_MODEM_SNAPSHOT snap;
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

static int mbim_qmi_transact_to(QCOM_MBIM_BRIDGE *b, dm_u32 svc, dm_u16 msg_id,
                                const dm_u8 *req_qmi, dm_u32 req_len, dm_u16 txn_id,
                                dm_u8 *resp_out, dm_u32 resp_cap, dm_u32 *resp_len_out,
                                DWORD timeout_ms) {
    dm_u32 node = 0, port = 0;
    if (!find_qmi_server(b, svc, &node, &port)) return 0;

    dm_u8 qrtr[1024];
    dm_u32 qlen = QcomQrtrPackV1(qrtr, sizeof(qrtr), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_MBIM_CLI,
                                 node, port, req_qmi, req_len);
    if (!qlen) return 0;

    HANDLE h = (b->ModemTxDev != INVALID_HANDLE_VALUE) ? b->ModemTxDev : b->ModemDev;
    DWORD tx_ret = 0;
    if (!DeviceIoControl(h, QCOM_MODEM_QRTR_TX_IOCTL, qrtr, qlen, NULL, 0, &tx_ret, NULL)) {
        return 0;
    }

    DWORD deadline = GetTickCount() + timeout_ms;
    while (WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0) {
        EnterCriticalSection(&b->QrtrLock);
        if (b->QrtrTail != b->QrtrHead) {
            QCOM_MBIM_QRTR_SLOT item = b->QrtrQ[b->QrtrTail];
            b->QrtrTail = (b->QrtrTail + 1u) % QCOM_MBIM_QRTR_Q_SLOTS;
            LeaveCriticalSection(&b->QrtrLock);
            QCOM_QMI_MSG q;
            if (QcomQmiDecode(item.Data, item.Len, &q) &&
                q.Flags == QCOM_QMI_RESPONSE && q.TxnId == txn_id && q.MsgId == msg_id) {
                dm_u32 n = item.Len <= resp_cap ? item.Len : resp_cap;
                memcpy(resp_out, item.Data, n);
                if (resp_len_out) *resp_len_out = n;
                return 1;
            }
            continue;
        }
        LeaveCriticalSection(&b->QrtrLock);

        DWORD now = GetTickCount();
        if ((int)(deadline - now) <= 0) break;
        DWORD rem = deadline - now;
        if (rem > 100u) rem = 100u;
        WaitForSingleObject(b->QrtrRxEvent, rem);
    }
    return 0;
}

static int mbim_qmi_transact(QCOM_MBIM_BRIDGE *b, dm_u32 svc, dm_u16 msg_id,
                             const dm_u8 *req_qmi, dm_u32 req_len, dm_u16 txn_id,
                             dm_u8 *resp_out, dm_u32 resp_cap, dm_u32 *resp_len_out) {
    return mbim_qmi_transact_to(b, svc, msg_id, req_qmi, req_len, txn_id, resp_out, resp_cap, resp_len_out, 1200u);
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
        if (b->StateSubscriptions & (1u << i)) continue;
        dm_u32 rlen = 0u;
        dm_u16 txn = ++b->NextQmiTxn;
        dm_u32 n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, events[i].Message);
        for (dm_u32 j = 0; j < events[i].Count; j++)
            n = QcomQmiAddTlv(req, sizeof(req), n, events[i].Types[j], on, events[i].Size);
        QcomQmiFinish(req, n);
        if (mbim_qmi_transact(b, events[i].Service, events[i].Message, req, n, txn, resp, sizeof(resp), &rlen) &&
            (qmi_response_ok(resp, rlen) || qmi_response_error(resp, rlen) == 26u))
            b->StateSubscriptions |= (dm_u8)(1u << i);
    }
    return b->StateSubscriptions == (1u << ARRAYSIZE(events)) - 1u;
}

static void wms_stash_indication(QCOM_MBIM_BRIDGE *b, const QCOM_MBIM_QRTR_SLOT *item) {
    dm_u32 next = (b->WmsIndHead + 1u) % QCOM_MBIM_WMS_IND_SLOTS;
    if (next != b->WmsIndTail) {
        b->WmsIndQ[b->WmsIndHead] = *item;
        b->WmsIndHead = next;
        SetEvent(b->WorkEvent);
    }
}

static int wms_qmi_transact_to(QCOM_MBIM_BRIDGE *b, dm_u32 svc, dm_u16 msg_id,
                               const dm_u8 *req_qmi, dm_u32 req_len, dm_u16 txn_id,
                               dm_u8 *resp_out, dm_u32 resp_cap, dm_u32 *resp_len_out,
                               DWORD timeout_ms) {
    dm_u32 node = 0, port = 0;
    if (!find_qmi_server(b, svc, &node, &port)) return 0;

    static dm_u8 qrtr[1024];
    dm_u32 qlen = QcomQrtrPackV1(qrtr, sizeof(qrtr), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_WMS_CLI,
                                 node, port, req_qmi, req_len);
    if (!qlen) return 0;

    HANDLE h = (b->ModemTxDev != INVALID_HANDLE_VALUE) ? b->ModemTxDev : b->ModemDev;
    DWORD tx_ret = 0;
    if (!DeviceIoControl(h, QCOM_MODEM_QRTR_TX_IOCTL, qrtr, qlen, NULL, 0, &tx_ret, NULL)) {
        return 0;
    }

    DWORD deadline = GetTickCount() + timeout_ms;
    while (WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0) {
        static QCOM_MBIM_QRTR_SLOT item;
        int got = 0;
        EnterCriticalSection(&b->WmsLock);
        if (b->WmsTail != b->WmsHead) {
            item = b->WmsQ[b->WmsTail];
            b->WmsTail = (b->WmsTail + 1u) % QCOM_MBIM_QRTR_Q_SLOTS;
            got = 1;
        }
        LeaveCriticalSection(&b->WmsLock);

        if (got) {
            QCOM_QMI_MSG q;
            if (QcomQmiDecode(item.Data, item.Len, &q)) {
                if (q.Flags == QCOM_QMI_RESPONSE && q.TxnId == txn_id && q.MsgId == msg_id) {
                    dm_u32 n = item.Len <= resp_cap ? item.Len : resp_cap;
                    memcpy(resp_out, item.Data, n);
                    if (resp_len_out) *resp_len_out = n;
                    return 1;
                }
                if (q.Flags == QCOM_QMI_INDICATION && q.MsgId == QCOM_WMS_EVENT_REPORT_IND) {
                    wms_stash_indication(b, &item);
                }
            }
            continue;
        }

        DWORD now = GetTickCount();
        if ((int)(deadline - now) <= 0) break;
        DWORD rem = deadline - now;
        if (rem > 100u) rem = 100u;
        WaitForSingleObject(b->WmsRxEvent, rem);
    }
    return 0;
}

static int wwan_send_mbim(QCOM_MBIM_BRIDGE *b, const dm_u8 *data, dm_u32 len) {
    if (b->WwanDev == INVALID_HANDLE_VALUE || !data || len == 0u || len > QCOM_WWAN_MBIM_MAX_FRAG) return 0;
    static QCOM_WWAN_MBIM_MSG msg;
    msg.Length = len;
    msg.Flags = 0u;
    memcpy(msg.Data, data, len);
    DWORD ret = 0;
    return DeviceIoControl(b->WwanDev, QCOM_WWAN_MBIM_TX_IOCTL,
                           &msg, (DWORD)(offsetof(QCOM_WWAN_MBIM_MSG, Data) + len),
                           NULL, 0, &ret, NULL) ? 1 : 0;
}

static int qmi_response_ok(const dm_u8 *buf, dm_u32 len) {
    QCOM_QMI_MSG q;
    if (!QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE) return 0;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            return tlv.Val[0] == 0u && tlv.Val[1] == 0u && tlv.Val[2] == 0u && tlv.Val[3] == 0u;
        }
    }
    return 0;
}

static dm_u32 qmi_response_error(const dm_u8 *buf, dm_u32 len) {
    QCOM_QMI_MSG q;
    if (!QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE) return 0xFFFFu;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 2u && tlv.Len == 4u) return (dm_u32)tlv.Val[2] | ((dm_u32)tlv.Val[3] << 8);
    }
    return 0xFFFFu;
}

static void ensure_sim_provisioned(QCOM_MBIM_BRIDGE *b, const dm_u8 *card_resp, dm_u32 card_rlen) {
    if (b->SimProvisioned) return;
    QCOM_QMI_MSG q;
    if (!QcomQmiDecode(card_resp, card_rlen, &q)) return;

    dm_u16 gw_pri = 0xFFFFu;
    dm_u8 aid[32];
    dm_u8 aid_len = 0;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x10u && tlv.Len >= 22u) {
            gw_pri = (dm_u16)((dm_u16)tlv.Val[0] | ((dm_u16)tlv.Val[1] << 8));
            const dm_u8 *p = tlv.Val + 9u;
            const dm_u8 *end = tlv.Val + tlv.Len;
            if (p + 6u <= end && p[5] >= 1u) {
                p += 6u;
                if (p + 7u <= end) {
                    dm_u8 al = p[6];
                    if (al > 0u && al <= sizeof(aid) && p + 7u + al <= end) {
                        aid_len = al;
                        memcpy(aid, p + 7u, al);
                    }
                }
            }
        }
    }

    if (gw_pri != 0xFFFFu) {
        b->SimProvisioned = 1;
        return;
    }
    if (aid_len == 0u) return;

    dm_u8 req[128], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u8 sess_tlv[2] = { 0u  , 1u   };
    dm_u8 app_tlv[2 + 32];
    app_tlv[0] = (dm_u8)((b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u) + 1u);
    app_tlv[1] = aid_len;
    memcpy(app_tlv + 2u, aid, aid_len);

    dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x0038u);
    pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x01u, sess_tlv, 2u);
    pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, app_tlv, (dm_u16)(2u + aid_len));
    QcomQmiFinish(req, pos);

    int ok = mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, 0x0038u, req, pos, txn, resp, sizeof(resp), &rlen) &&
             qmi_response_ok(resp, rlen);

    if (ok) b->SimProvisioned = 1;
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
    if (b->State.ReadyState == QCOM_MBIM_READY_INITIALIZED && !b->State.HomeProviderId[0]) {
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
    if (b->State.ReadyState == QCOM_MBIM_READY_INITIALIZED && !b->State.SimIccId[0]) {
        static const dm_u8 kPathMf[2] = { 0x00u, 0x3Fu };
        txn = ++b->NextQmiTxn;
        n = QcomUimBuildReadTransparent(req, sizeof(req), txn, 0u  , 0x2FE2u, kPathMf, 2u);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, QCOM_UIM_READ_TRANSPARENT, req, n, txn, resp, sizeof(resp), &rlen)) {
            dm_u8 ef[32];
            dm_u32 eflen = 0;
            if (QcomUimDecodeReadTransparent(resp, rlen, ef, sizeof(ef), &eflen) && eflen >= 8u) {
                QcomUimDecodeIccidBcd(ef, eflen, b->State.SimIccId, sizeof(b->State.SimIccId));
            }
        }
    }
    if (b->State.ReadyState == QCOM_MBIM_READY_INITIALIZED && !b->State.SubscriberId[0]) {
        static const dm_u8 kPathAdf[4] = { 0x00u, 0x3Fu, 0xFFu, 0x7Fu };
        txn = ++b->NextQmiTxn;
        n = QcomUimBuildReadTransparent(req, sizeof(req), txn, 0u  , 0x6F07u, kPathAdf, 4u);
        if (mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, QCOM_UIM_READ_TRANSPARENT, req, n, txn, resp, sizeof(resp), &rlen)) {
            dm_u8 ef[32];
            dm_u32 eflen = 0;
            if (QcomUimDecodeReadTransparent(resp, rlen, ef, sizeof(ef), &eflen) && eflen >= 8u) {
                QcomUimDecodeImsiBcd(ef, eflen, b->State.SubscriberId, sizeof(b->State.SubscriberId));
            }
        }
    }
}

static void refresh_dynamic_state(QCOM_MBIM_BRIDGE *b, int push_ind) {
    dm_u8 req[128], resp[1024], ind[512];
    dm_u32 rlen = 0;
    dm_u16 txn;

    char old_provider[sizeof(b->State.ProviderName)], old_plmn[sizeof(b->State.ProviderId)];
    mb_strcpy(old_provider, sizeof(old_provider), b->State.ProviderName);
    mb_strcpy(old_plmn, sizeof(old_plmn), b->State.ProviderId);
    dm_u32 old_ready = b->State.ReadyState;
    int old_had_id = (b->State.SimIccId[0] != '\0' && b->State.SubscriberId[0] != '\0') ? 1 : 0;
    dm_u32 old_sw = b->State.SwRadioState;
    dm_u32 old_reg = b->State.RegisterState;
    dm_u32 old_dc = b->State.DataClass;
    dm_u32 old_ps = b->State.PacketState;
    dm_u32 old_rssi = b->State.Rssi;
    dm_u32 old_s0 = b->State.SlotStates[0];
    dm_u32 old_s1 = b->State.SlotStates[1];

    txn = ++b->NextQmiTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_OP_MODE);
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_GET_OP_MODE, req, n, txn, resp, sizeof(resp), &rlen)) {
        QCOM_DMS_INFO dms;
        if (QcomDmsDecodeOpModeResp(resp, rlen, &dms) && dms.HasOperatingMode && qmi_response_ok(resp, rlen)) {
            if (dms.OperatingMode != 0u && !b->UserRadioOff) {
                dm_u16 otxn = ++b->NextQmiTxn;
                dm_u32 on_n = QcomDmsBuildSetOpMode(req, sizeof(req), otxn, 0u);
                if (mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_SET_OP_MODE, req, on_n, otxn, resp, sizeof(resp), &rlen) &&
                    qmi_response_ok(resp, rlen)) {
                    dms.OperatingMode = 0u;
                }
            }
            b->State.SwRadioState = (dms.OperatingMode == 0u) ? 1u : 0u;
        }
    }

    txn = ++b->NextQmiTxn;
    n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_UIM_GET_CARD_STATUS);
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, QCOM_UIM_GET_CARD_STATUS, req, n, txn, resp, sizeof(resp), &rlen)) {
        ensure_sim_provisioned(b, resp, rlen);
        QCOM_UIM_CARD_STATUS uim;
        if (QcomUimDecodeCardStatus(resp, rlen, &uim) && qmi_response_ok(resp, rlen)) {
            b->State.SlotCount = (uim.SlotCount >= 1u && uim.SlotCount <= 2u) ? uim.SlotCount : 2u;
            for (dm_u32 i = 0; i < 2u; i++) {
                if (i < uim.SlotCount && uim.CardState[i] == 1u) {
                    b->State.SlotStates[i] = (uim.AppCount[i] > 0u) ? QCOM_MBIM_SLOT_ACTIVE : QCOM_MBIM_SLOT_NOT_READY;
                } else {
                    b->State.SlotStates[i] = QCOM_MBIM_SLOT_OFF_EMPTY;
                }
            }
            dm_u32 act = b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u;
            if (b->State.SlotStates[act] == QCOM_MBIM_SLOT_ACTIVE) {
                b->State.ReadyState = QCOM_MBIM_READY_INITIALIZED;
            } else if (b->State.SlotStates[act] == QCOM_MBIM_SLOT_NOT_READY) {
                b->State.ReadyState = QCOM_MBIM_READY_OFF;
            } else {
                b->State.ReadyState = QCOM_MBIM_READY_SIM_NOT_INS;
            }
        }
    }

    refresh_modem_identity(b);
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
            b->State.DataClass = dc;
            b->State.FrequencyRange = (dc == QCOM_MBIM_DC_5G_SA || dc == QCOM_MBIM_DC_5G_NSA) ? 1u : 0u;
            if (ss.HasPlmn && ss.Mcc > 0u) {
                format_plmn(ss.Mcc, ss.Mnc, b->State.ProviderId, sizeof(b->State.ProviderId));

                const char *name = ss.OperatorName[0] ? ss.OperatorName : b->State.ProviderId;

                mb_strcpy(b->State.ProviderName, sizeof(b->State.ProviderName),
                          name);
            }
        }
    }

    txn = ++b->NextQmiTxn;
    n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_NAS_GET_SIGNAL_INFO);
    if (mbim_qmi_transact(b, QCOM_QMI_SVC_NAS, QCOM_NAS_GET_SIGNAL_INFO, req, n, txn, resp, sizeof(resp), &rlen)) {
        QCOM_NAS_SIGNAL_INFO sig;
        if (QcomNasDecodeSignalInfo(resp, rlen, &sig) && qmi_response_ok(resp, rlen)) {
            if (sig.HasNr5g) {
                b->State.RsrpDbm = sig.Nr5gRsrp;
                b->State.SnrTenthDb = sig.Nr5gSnr;
                b->State.Rssi = QcomMbimRsrpToRssi(sig.Nr5gRsrp);
            } else if (sig.HasLte) {
                b->State.RsrpDbm = sig.LteRsrp;
                b->State.SnrTenthDb = 0;
                b->State.Rssi = QcomMbimRsrpToRssi(sig.LteRsrp);
            }
        }
    }

    if (b->ImsDcm) {
        int is_reg = (b->State.RegisterState == QCOM_MBIM_REG_HOME ||
                      b->State.RegisterState == QCOM_MBIM_REG_ROAMING) ? 1 : 0;
        dm_u32 slot1 = (b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u) + 1u;
        QcomImsDcmSvcSetRegistered(b->ImsDcm, is_reg, slot1);
    }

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
    int now_has_id = (b->State.SimIccId[0] != '\0' && b->State.SubscriberId[0] != '\0') ? 1 : 0;
    if (b->State.ReadyState != old_ready || (now_has_id && !old_had_id)) {
        ilen = QcomMbimBuildIndSubscriberReady(&b->State, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
    if (b->State.RegisterState != old_reg || b->State.DataClass != old_dc ||
        strcmp(old_provider, b->State.ProviderName) || strcmp(old_plmn, b->State.ProviderId)) {
        ilen = QcomMbimBuildIndRegisterState(&b->State, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
    if (b->State.PacketState != old_ps || b->State.DataClass != old_dc) {
        ilen = QcomMbimBuildIndPacketService(&b->State, ind, sizeof(ind));
        if (ilen) wwan_send_mbim(b, ind, ilen);
    }
    if (b->State.Rssi != old_rssi) {
        ilen = QcomMbimBuildIndSignalState(&b->State, ind, sizeof(ind));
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
    static dm_u8 req[128], resp[1024];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextWmsTxn;
    dm_u32 n = QcomWmsBuildListMessages(req, sizeof(req), txn, storage_type);
    if (!wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_LIST_MESSAGES, req, n, txn, resp, sizeof(resp), &rlen, 2500u)) {
        return;
    }
    static QCOM_WMS_LIST_RESP lr;
    if (!QcomWmsDecodeListMessages(resp, rlen, &lr) || lr.QmiResult != 0u) return;

    for (dm_u32 i = 0; i < lr.Count && i < QCOM_WMS_LIST_MAX; i++) {
        txn = ++b->NextWmsTxn;
        n = QcomWmsBuildRawRead(req, sizeof(req), txn, storage_type, lr.Items[i].MemoryIndex);
        if (!wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_RAW_READ, req, n, txn, resp, sizeof(resp), &rlen, 2500u)) {
            continue;
        }
        static QCOM_WMS_READ_RESP rr;
        if (QcomWmsDecodeRawRead(resp, rlen, &rr) && rr.QmiResult == 0u && rr.PduLen > 0u) {
            (void)QcomMbimSmsStoreAdd(&b->State, wms_tag_to_mbim_status(rr.Tag),
                                      storage_type, lr.Items[i].MemoryIndex, rr.Pdu, rr.PduLen);
        }
    }
}

static void build_phone_state_snapshot(QCOM_MBIM_BRIDGE *b, QCOM_PHONE_STATE_SNAPSHOT *out) {
    memset(out, 0, sizeof(*out));
    EnterCriticalSection(&b->StateLock);
    out->ActiveSlot = (dm_u8)(b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u);
    out->VoiceReady = b->VoiceInitialized ? 1u : 0u;
    out->SmsReady = b->State.SmsReady ? 1u : 0u;
    mb_strcpy(out->AudioRoute, sizeof(out->AudioRoute), b->AudioRoute[0] ? b->AudioRoute : "earpiece");
    out->AudioMute = b->AudioMute;
    out->AudioReady = b->AudioReady;

    const char *rat = "NoService";
    if (b->State.DataClass & QCOM_MBIM_DC_5G) rat = "5G";
    else if (b->State.DataClass & QCOM_MBIM_DC_LTE) rat = "LTE";
    else if (b->State.RegisterState == QCOM_MBIM_REG_HOME || b->State.RegisterState == QCOM_MBIM_REG_ROAMING) rat = "Cellular";

    dm_u32 pct = 0u;
    if (b->State.Rssi <= 31u) pct = (b->State.Rssi * 100u) / 31u;

    for (dm_u32 i = 0; i < QCOM_PHONE_MAX_SIMS; i++) {
        QCOM_PHONE_SIM_SNAPSHOT *s = &out->Sims[i];
        s->Slot = (dm_u8)i;
        s->Active = (i == out->ActiveSlot) ? 1u : 0u;
        s->Present = (b->State.SlotStates[i] != QCOM_MBIM_SLOT_OFF_EMPTY) ? 1u : 0u;
        if (s->Active) {
            s->Ready = (b->State.ReadyState == QCOM_MBIM_READY_INITIALIZED) ? 1u : 0u;
            mb_strcpy(s->Iccid, sizeof(s->Iccid), b->State.SimIccId);
            mb_strcpy(s->Imsi, sizeof(s->Imsi), b->State.SubscriberId);
            mb_strcpy(s->Plmn, sizeof(s->Plmn), b->State.ProviderId);
            mb_strcpy(s->Carrier, sizeof(s->Carrier), b->State.ProviderName);
            mb_strcpy(s->Rat, sizeof(s->Rat), rat);
            s->SignalPct = pct;
            s->RsrpDbm = b->State.RsrpDbm;
            s->ImsReg = (dm_u8)(b->LastImsReg >= 0 ? b->LastImsReg : 0);
            s->ImsSms = (dm_u8)b->LastImsSms;
            s->ImsVoip = (dm_u8)b->LastImsVoip;
            mb_strcpy(s->Smsc, sizeof(s->Smsc), b->State.SmsScAddress);
        } else {
            mb_strcpy(s->Rat, sizeof(s->Rat), s->Present ? "Standby" : "Absent");
        }
    }

    out->CallCount = b->CurrentCalls.Count <= QCOM_VOICE_MAX_CALLS ? b->CurrentCalls.Count : QCOM_VOICE_MAX_CALLS;
    for (dm_u32 i = 0; i < out->CallCount; i++) {
        out->CallSlot[i] = out->ActiveSlot;
        out->Calls[i] = b->CurrentCalls.Calls[i];
    }
    LeaveCriticalSection(&b->StateLock);
}

static void broadcast_phone_state(QCOM_MBIM_BRIDGE *b) {
    if (!b || !b->PhoneIpc.Started) return;
    static QCOM_PHONE_STATE_SNAPSHOT snap;
    static char jbuf[4096];
    EnterCriticalSection(&b->StateLock);
    build_phone_state_snapshot(b, &snap);
    dm_u32 jlen = QcomPhoneFormatState(jbuf, sizeof(jbuf), 1, 0u, &snap);
    LeaveCriticalSection(&b->StateLock);
    if (jlen > 0u) QcomPhoneIpcBroadcast(&b->PhoneIpc, jbuf, jlen);
}

static void broadcast_phone_sms(QCOM_MBIM_BRIDGE *b, const QCOM_SMS_DECODED *dec, dm_u8 on_ims) {
    if (!b || !b->PhoneIpc.Started || !dec) return;
    static char jbuf[2048];
    dm_u8 slot = 0u;
    char iccid[32];
    EnterCriticalSection(&b->StateLock);
    slot = (dm_u8)(b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u);
    mb_strcpy(iccid, sizeof(iccid), b->State.SimIccId);
    dm_u32 jlen = QcomPhoneFormatSmsEvent(jbuf, sizeof(jbuf), slot, iccid,
                                          dec->Sender, dec->Text, dec->Timestamp,
                                          on_ims ? 1 : 0, dec->ConcatRef, dec->ConcatSeq, dec->ConcatTotal);
    LeaveCriticalSection(&b->StateLock);
    if (jlen > 0u) QcomPhoneIpcBroadcast(&b->PhoneIpc, jbuf, jlen);
}

static void voice_stash_indication(QCOM_MBIM_BRIDGE *b, const QCOM_MBIM_QRTR_SLOT *item) {
    dm_u32 next = (b->VoiceIndHead + 1u) % QCOM_MBIM_WMS_IND_SLOTS;
    if (next != b->VoiceIndTail) {
        b->VoiceIndQ[b->VoiceIndHead] = *item;
        b->VoiceIndHead = next;
        SetEvent(b->WorkEvent);
    }
}

static int voice_qmi_transact_to(QCOM_MBIM_BRIDGE *b, dm_u16 msg_id,
                                 const dm_u8 *req_qmi, dm_u32 req_len, dm_u16 txn_id,
                                 dm_u8 *resp_out, dm_u32 resp_cap, dm_u32 *resp_len_out,
                                 DWORD timeout_ms) {
    dm_u32 node = 0, port = 0;
    if (!find_qmi_server(b, QCOM_QMI_SVC_VOICE, &node, &port)) return 0;

    static dm_u8 qrtr[1024];
    dm_u32 qlen = QcomQrtrPackV1(qrtr, sizeof(qrtr), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_VOICE_CLI,
                                 node, port, req_qmi, req_len);
    if (!qlen) return 0;

    HANDLE h = (b->ModemTxDev != INVALID_HANDLE_VALUE) ? b->ModemTxDev : b->ModemDev;
    DWORD tx_ret = 0;
    if (!DeviceIoControl(h, QCOM_MODEM_QRTR_TX_IOCTL, qrtr, qlen, NULL, 0, &tx_ret, NULL)) {
        return 0;
    }

    DWORD deadline = GetTickCount() + timeout_ms;
    while (WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0) {
        static QCOM_MBIM_QRTR_SLOT item;
        int got = 0;
        EnterCriticalSection(&b->VoiceLock);
        if (b->VoiceTail != b->VoiceHead) {
            item = b->VoiceQ[b->VoiceTail];
            b->VoiceTail = (b->VoiceTail + 1u) % QCOM_MBIM_QRTR_Q_SLOTS;
            got = 1;
        }
        LeaveCriticalSection(&b->VoiceLock);

        if (got) {
            QCOM_QMI_MSG q;
            if (QcomQmiDecode(item.Data, item.Len, &q)) {
                if (q.Flags == QCOM_QMI_RESPONSE && q.TxnId == txn_id && q.MsgId == msg_id) {
                    dm_u32 n = item.Len <= resp_cap ? item.Len : resp_cap;
                    memcpy(resp_out, item.Data, n);
                    if (resp_len_out) *resp_len_out = n;
                    return 1;
                }
                if (q.Flags == QCOM_QMI_INDICATION) {
                    voice_stash_indication(b, &item);
                }
            }
            continue;
        }

        DWORD now = GetTickCount();
        if ((int)(deadline - now) <= 0) break;
        DWORD rem = deadline - now;
        if (rem > 50u) rem = 50u;
        WaitForSingleObject(b->VoiceRxEvent, rem);
    }
    return 0;
}

static int sync_voice_audio(QCOM_MBIM_BRIDGE *b) {
    ULONG request = 0;
    EnterCriticalSection(&b->StateLock);
    for (dm_u32 i = 0; WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0 && i < b->CurrentCalls.Count; i++) {
        dm_u8 state = b->CurrentCalls.Calls[i].State;
        if (state == QCOM_VOICE_STATE_CONVERSATION || state == QCOM_VOICE_STATE_ALERTING) request = SIA_VOICE_ACTIVE;
    }
    if (request) {
        if (b->State.ActiveSlot == 1) request |= SIA_VOICE_SIM2;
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
    b->AudioRequest = ok ? request : ~0u;
    EnterCriticalSection(&b->StateLock);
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
    static QCOM_VOICE_ALL_CALLS calls;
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

    SetEvent(b->AudioEvent);

    if (b->PhoneIpc.Started && !b->VoiceNeedsReconcile) {
        static char jbuf[2048];
        dm_u32 jlen = QcomPhoneFormatCallEvent(jbuf, sizeof(jbuf), slot, calls.Calls, calls.Count);
        if (jlen > 0u) QcomPhoneIpcBroadcast(&b->PhoneIpc, jbuf, jlen);
    }
}

static void drain_voice_indications(QCOM_MBIM_BRIDGE *b) {
    EnterCriticalSection(&b->VoiceOpLock);
    while (b->VoiceIndTail != b->VoiceIndHead) {
        static QCOM_MBIM_QRTR_SLOT stashed;
        stashed = b->VoiceIndQ[b->VoiceIndTail];
        b->VoiceIndTail = (b->VoiceIndTail + 1u) % QCOM_MBIM_WMS_IND_SLOTS;
        handle_voice_indication_packet(b, stashed.Data, stashed.Len);
    }
    for (;;) {
        static QCOM_MBIM_QRTR_SLOT item;
        int got = 0;
        EnterCriticalSection(&b->VoiceLock);
        if (b->VoiceTail != b->VoiceHead) {
            item = b->VoiceQ[b->VoiceTail];
            b->VoiceTail = (b->VoiceTail + 1u) % QCOM_MBIM_QRTR_Q_SLOTS;
            got = 1;
        }
        LeaveCriticalSection(&b->VoiceLock);
        if (!got) break;
        handle_voice_indication_packet(b, item.Data, item.Len);
    }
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
    int tx = voice_qmi_transact_to(b, QCOM_VOICE_GET_ALL_CALL_INFO, req, n, txn, resp, sizeof(resp), &rlen, 2500u);
    while (b->VoiceIndTail != b->VoiceIndHead) {
        QCOM_MBIM_QRTR_SLOT *item = &b->VoiceIndQ[b->VoiceIndTail];
        handle_voice_indication_packet(b, item->Data, item->Len);
        b->VoiceIndTail = (b->VoiceIndTail + 1u) % QCOM_MBIM_WMS_IND_SLOTS;
    }
    QCOM_VOICE_ALL_CALLS calls;
    if (!tx || !QcomVoiceDecodeAllCallStatus(resp, rlen, &calls) || calls.QmiResult != 0u) return 0;
    EnterCriticalSection(&b->StateLock);
    b->CurrentCalls = calls;
    b->VoiceNeedsReconcile = 0;
    if (calls.Count > 0u) b->VoiceFailedDial = 0;
    LeaveCriticalSection(&b->StateLock);
    SetEvent(b->AudioEvent);
    return 1;
}

static void ensure_voice_initialized(QCOM_MBIM_BRIDGE *b) {
    if (b->VoiceInitialized) return;
    if (b->State.ReadyState != QCOM_MBIM_READY_INITIALIZED) return;

    EnterCriticalSection(&b->VoiceOpLock);
    if (b->VoiceInitialized) { LeaveCriticalSection(&b->VoiceOpLock); return; }

    static dm_u8 req[128], resp[512];
    dm_u32 rlen = 0;
    dm_u16 txn;

    dm_u8 sub = (dm_u8)(b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u);
    txn = ++b->NextVoiceTxn;
    dm_u32 n = QcomVoiceBuildBindSub(req, sizeof(req), txn, sub);
    int bind_ok = voice_qmi_transact_to(b, QCOM_VOICE_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen, 1200u) &&
                  qmi_response_ok(resp, rlen);

    txn = ++b->NextVoiceTxn;
    n = QcomVoiceBuildIndRegister(req, sizeof(req), txn);
    int ind_ok = voice_qmi_transact_to(b, QCOM_VOICE_IND_REGISTER, req, n, txn, resp, sizeof(resp), &rlen, 1500u) &&
                 qmi_response_ok(resp, rlen);

    txn = ++b->NextVoiceTxn;
    n = QcomVoiceBuildGetAllCallInfo(req, sizeof(req), txn);
    int info_ok = voice_qmi_transact_to(b, QCOM_VOICE_GET_ALL_CALL_INFO, req, n, txn, resp, sizeof(resp), &rlen, 1500u);
    if (info_ok) {
        static QCOM_VOICE_ALL_CALLS calls;
        if (QcomVoiceDecodeAllCallStatus(resp, rlen, &calls) && calls.QmiResult == 0u) {
            EnterCriticalSection(&b->StateLock);
            b->CurrentCalls = calls;

            LeaveCriticalSection(&b->StateLock);
        }
    }

    b->VoiceInitialized = bind_ok && ind_ok && info_ok && qmi_response_ok(resp, rlen);

    LeaveCriticalSection(&b->VoiceOpLock);
    if (b->VoiceInitialized) { SetEvent(b->AudioEvent); broadcast_phone_state(b); }
}

static void ensure_wms_initialized(QCOM_MBIM_BRIDGE *b) {
    if (b->WmsInitialized) return;
    if (b->State.ReadyState != QCOM_MBIM_READY_INITIALIZED) return;

    EnterCriticalSection(&b->WmsOpLock);
    if (b->WmsInitialized) { LeaveCriticalSection(&b->WmsOpLock); return; }

    static dm_u8 req[128], resp[512];
    dm_u32 rlen = 0;
    dm_u16 txn;

    txn = ++b->NextWmsTxn;
    dm_u8 sub = (dm_u8)(b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u);
    dm_u32 n = QcomWmsBuildBindSub(req, sizeof(req), txn, sub);
    if (!wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen, 2000u)) {
        LeaveCriticalSection(&b->WmsOpLock);
        return;
    }

    txn = ++b->NextWmsTxn;
    n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_WMS_GET_SMSC_ADDRESS);
    if (wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_GET_SMSC_ADDRESS, req, n, txn, resp, sizeof(resp), &rlen, 2000u)) {
        QCOM_WMS_SMSC_RESP sc;
        if (QcomWmsDecodeSmsc(resp, rlen, &sc) && sc.QmiResult == 0u && sc.Digits[0]) {
            mb_strcpy(b->State.SmsScAddress, sizeof(b->State.SmsScAddress), sc.Digits);
        }
    }

    txn = ++b->NextWmsTxn;
    n = QcomWmsBuildSetEventReport(req, sizeof(req), txn, 1u);
    (void)wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_SET_EVENT_REPORT, req, n, txn, resp, sizeof(resp), &rlen, 2000u);

    wms_sync_storage(b, QCOM_WMS_STORAGE_NV);
    wms_sync_storage(b, QCOM_WMS_STORAGE_UIM);

    b->WmsInitialized = 1;
    b->State.SmsReady = 1u;
    LeaveCriticalSection(&b->WmsOpLock);

    static dm_u8 cfg_ind[256];
    dm_u32 ilen = QcomMbimBuildIndSmsConfig(&b->State, cfg_ind, sizeof(cfg_ind));
    if (ilen) wwan_send_mbim(b, cfg_ind, ilen);

    broadcast_phone_state(b);
}

static void refresh_wms_smsc_if_empty(QCOM_MBIM_BRIDGE *b) {
    if (!b->WmsInitialized || b->State.SmsScAddress[0]) return;
    EnterCriticalSection(&b->WmsOpLock);
    int updated = 0;
    if (!b->State.SmsScAddress[0]) {
        static dm_u8 req[64], resp[256];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextWmsTxn;
        dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_WMS_GET_SMSC_ADDRESS);
        if (wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_GET_SMSC_ADDRESS, req, n, txn, resp, sizeof(resp), &rlen, 1500u)) {
            QCOM_WMS_SMSC_RESP sc;
            if (QcomWmsDecodeSmsc(resp, rlen, &sc) && sc.QmiResult == 0u && sc.Digits[0]) {
                mb_strcpy(b->State.SmsScAddress, sizeof(b->State.SmsScAddress), sc.Digits);
                updated = 1;
            }
        }
    }
    LeaveCriticalSection(&b->WmsOpLock);
    if (updated) {
        static dm_u8 cfg_ind[256];
        dm_u32 ilen = QcomMbimBuildIndSmsConfig(&b->State, cfg_ind, sizeof(cfg_ind));
        if (ilen) wwan_send_mbim(b, cfg_ind, ilen);

        broadcast_phone_state(b);
    }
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
    static dm_u8 req[64], resp[512];
    dm_u32 rlen = 0;
    dm_u16 txn;
    if (!b->ImsaBound) {
        txn = ++b->NextWmsTxn;
        dm_u32 n = QcomImsaBuildBindSub(req, sizeof(req), txn, b->State.ActiveSlot < 2u ? b->State.ActiveSlot : 0u);
        if (!wms_qmi_transact_to(b, QCOM_QMI_SVC_IMSA, QCOM_IMSA_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen, 1500u) ||
            !qmi_response_ok(resp, rlen)) {
            LeaveCriticalSection(&b->WmsOpLock);
            return;
        }
        dm_u8 on = 1u;
        txn = ++b->NextWmsTxn;
        n = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x0022u);
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x10u, &on, 1u);
        n = QcomQmiAddTlv(req, sizeof(req), n, 0x11u, &on, 1u);
        QcomQmiFinish(req, n);
        b->ImsaBound = wms_qmi_transact_to(b, QCOM_QMI_SVC_IMSA, 0x0022u, req, n, txn, resp, sizeof(resp), &rlen, 1500u) &&
                       qmi_response_ok(resp, rlen);
    }
    txn = ++b->NextWmsTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_IMSA_GET_REG_STATUS);
    QCOM_IMSA_REG_STATUS reg;
    memset(&reg, 0, sizeof(reg));
    if (!wms_qmi_transact_to(b, QCOM_QMI_SVC_IMSA, QCOM_IMSA_GET_REG_STATUS, req, n, txn, resp, sizeof(resp), &rlen, 1500u) ||
        !QcomImsaDecodeRegStatus(resp, rlen, &reg)) {
        LeaveCriticalSection(&b->WmsOpLock);
        return;
    }
    int rval = reg.HasRegStatus ? (int)reg.RegStatus : (reg.HasLegacyReg ? (int)reg.LegacyReg : -1);

    txn = ++b->NextWmsTxn;
    n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_IMSA_GET_SERVICES_STATUS);
    QCOM_IMSA_SERVICES svc;
    memset(&svc, 0, sizeof(svc));
    if (wms_qmi_transact_to(b, QCOM_QMI_SVC_IMSA, QCOM_IMSA_GET_SERVICES_STATUS, req, n, txn, resp, sizeof(resp), &rlen, 1500u)) {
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

static void handle_wms_indication_packet(QCOM_MBIM_BRIDGE *b, const dm_u8 *data, dm_u32 len) {
    static QCOM_WMS_EVENT_IND ev;
    if (!QcomWmsDecodeEventInd(data, len, &ev)) return;

    static dm_u8 req[128], resp[512], mbim_ind[512];
    dm_u32 rlen = 0;

    if (ev.Kind == 2u && ev.PduLen > 0u) {
        if (ev.AckRequired) {
            dm_u16 txn = ++b->NextWmsTxn;
            dm_u32 n = QcomWmsBuildSendAck(req, sizeof(req), txn, ev.TransactionId, QCOM_WMS_PROTO_WCDMA, 1u);
            (void)wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_SEND_ACK, req, n, txn, resp, sizeof(resp), &rlen, 2000u);
        }
        static dm_u8 norm_pdu[QCOM_MBIM_SMS_MAX_PDU];
        dm_u16 norm_len = 0u;
        if (!QcomSmsNormalizeDeliverPdu(ev.Pdu, ev.PduLen, norm_pdu, sizeof(norm_pdu), &norm_len)) {
            norm_len = ev.PduLen <= sizeof(norm_pdu) ? ev.PduLen : (dm_u16)sizeof(norm_pdu);
            memcpy(norm_pdu, ev.Pdu, norm_len);
        }
        dm_u32 idx = QcomMbimSmsStoreAdd(&b->State, QCOM_MBIM_SMS_STATUS_NEW,
                                         QCOM_WMS_STORAGE_NONE, 0u, norm_pdu, norm_len);
        static QCOM_SMS_DECODED dec;
        if (QcomSmsDecodeDeliverPdu(norm_pdu, norm_len, &dec)) {
            broadcast_phone_sms(b, &dec, ev.SmsOnIms);
        }

        if (idx > 0u) {
            dm_u32 ilen = QcomMbimBuildIndSmsRead(&b->State, idx, mbim_ind, sizeof(mbim_ind));
            if (ilen) wwan_send_mbim(b, mbim_ind, ilen);
        }
    } else if (ev.Kind == 1u) {
        dm_u16 txn = ++b->NextWmsTxn;
        dm_u32 n = QcomWmsBuildRawRead(req, sizeof(req), txn, ev.StorageType, ev.MemoryIndex);
        if (wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_RAW_READ, req, n, txn, resp, sizeof(resp), &rlen, 2500u)) {
            static QCOM_WMS_READ_RESP rr;
            if (QcomWmsDecodeRawRead(resp, rlen, &rr) && rr.QmiResult == 0u && rr.PduLen > 0u) {
                static dm_u8 norm_pdu[QCOM_MBIM_SMS_MAX_PDU];
                dm_u16 norm_len = 0u;
                if (!QcomSmsNormalizeDeliverPdu(rr.Pdu, rr.PduLen, norm_pdu, sizeof(norm_pdu), &norm_len)) {
                    norm_len = rr.PduLen <= sizeof(norm_pdu) ? rr.PduLen : (dm_u16)sizeof(norm_pdu);
                    memcpy(norm_pdu, rr.Pdu, norm_len);
                }
                dm_u32 idx = QcomMbimSmsStoreAdd(&b->State, QCOM_MBIM_SMS_STATUS_NEW,
                                                 ev.StorageType, ev.MemoryIndex, norm_pdu, norm_len);
                static QCOM_SMS_DECODED dec;
                if (QcomSmsDecodeDeliverPdu(norm_pdu, norm_len, &dec)) {
                    broadcast_phone_sms(b, &dec, ev.SmsOnIms);
                }

                if (idx > 0u) {
                    dm_u32 ilen = QcomMbimBuildIndSmsRead(&b->State, idx, mbim_ind, sizeof(mbim_ind));
                    if (ilen) wwan_send_mbim(b, mbim_ind, ilen);
                }
            }
        }
    }
}

static void drain_wms_indications(QCOM_MBIM_BRIDGE *b) {
    EnterCriticalSection(&b->WmsOpLock);
    while (b->WmsIndTail != b->WmsIndHead) {
        static QCOM_MBIM_QRTR_SLOT stashed;
        stashed = b->WmsIndQ[b->WmsIndTail];
        b->WmsIndTail = (b->WmsIndTail + 1u) % QCOM_MBIM_WMS_IND_SLOTS;
        handle_wms_indication_packet(b, stashed.Data, stashed.Len);
    }
    for (;;) {
        static QCOM_MBIM_QRTR_SLOT item;
        int got = 0;
        EnterCriticalSection(&b->WmsLock);
        if (b->WmsTail != b->WmsHead) {
            item = b->WmsQ[b->WmsTail];
            b->WmsTail = (b->WmsTail + 1u) % QCOM_MBIM_QRTR_Q_SLOTS;
            got = 1;
        }
        LeaveCriticalSection(&b->WmsLock);
        if (!got) break;
        handle_wms_indication_packet(b, item.Data, item.Len);
    }
    LeaveCriticalSection(&b->WmsOpLock);
}

static int mbim_op_set_radio(void *ctx, dm_u32 radio_on, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    b->UserRadioOff = radio_on ? 0 : 1;
    dm_u8 req[64], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u8 mode = radio_on ? 0u   : 1u  ;
    dm_u32 n = QcomDmsBuildSetOpMode(req, sizeof(req), txn, mode);
    int ok = mbim_qmi_transact(b, QCOM_QMI_SVC_DMS, QCOM_DMS_SET_OP_MODE, req, n, txn, resp, sizeof(resp), &rlen) &&
             qmi_response_ok(resp, rlen);
    if (ok) st->SwRadioState = radio_on ? 1u : 0u;

    return ok;
}

static int mbim_op_connect(void *ctx, dm_u32 session_id, dm_u32 activate, const char *apn, dm_u32 ip_type, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    if (session_id != 0u) return 0;

    dm_u8 req[256], resp[1024];
    dm_u32 rlen = 0;
    dm_u16 txn;

    if (!activate) {
        QCOM_WWAN_LINK_CFG lcfg;
        memset(&lcfg, 0, sizeof(lcfg));
        lcfg.Size = sizeof(lcfg);
        lcfg.LinkUp = 0u;
        DWORD ret = 0;
        DeviceIoControl(b->WwanDev, QCOM_WWAN_SET_LINK_IOCTL, &lcfg, sizeof(lcfg), NULL, 0, &ret, NULL);
        if (b->ActivePdh) {
            txn = ++b->NextQmiTxn;
            dm_u32 n = QcomWdsBuildStopNet(req, sizeof(req), txn, b->ActivePdh);
            (void)mbim_qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_STOP_NET, req, n, txn, resp, sizeof(resp), &rlen);
            b->ActivePdh = 0u;
        }
        st->ActivationState = QCOM_MBIM_ACT_DEACTIVATED;
        st->Ipv4HostOrder = 0u;
        return 1;
    }

    const char *use_apn = apn ? apn : "";
    mb_strcpy(st->Apn, sizeof(st->Apn), use_apn);
    st->IpType = ip_type ? ip_type : 1u;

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
    dm_u32 n = QcomWdsBuildBindMux(req, sizeof(req), txn, 1u, 1u);
    (void)mbim_qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_BIND_MUX_DATA_PORT, req, n, txn, resp, sizeof(resp), &rlen);

    txn = ++b->NextQmiTxn;
    n = QcomWdsBuildSetIpFamily(req, sizeof(req), txn, 4u);
    (void)mbim_qmi_transact(b, QCOM_QMI_SVC_WDS, QCOM_WDS_SET_IP_FAMILY, req, n, txn, resp, sizeof(resp), &rlen);

    txn = ++b->NextQmiTxn;
    n = QcomWdsBuildStartNet(req, sizeof(req), txn, use_apn, 4u);
    QCOM_WDS_START_RESP sr;
    memset(&sr, 0, sizeof(sr));
    int start_ok = 0;
    if (mbim_qmi_transact_to(b, QCOM_QMI_SVC_WDS, QCOM_WDS_START_NET, req, n, txn, resp, sizeof(resp), &rlen, 5000u) &&
        QcomWdsDecodeStartNet(resp, rlen, &sr)) {
        if (sr.QmiResult == 0u || sr.QmiError == 0x001Au  ) {
            if (sr.PacketDataHandle) b->ActivePdh = sr.PacketDataHandle;
            start_ok = 1;
        }
    }

    QCOM_WDS_SETTINGS ws;
    memset(&ws, 0, sizeof(ws));
    txn = ++b->NextQmiTxn;
    n = QcomWdsBuildGetSettings(req, sizeof(req), txn);
    int gs_tx = mbim_qmi_transact_to(b, QCOM_QMI_SVC_WDS, QCOM_WDS_GET_SETTINGS, req, n, txn, resp, sizeof(resp), &rlen, 2500u);
    int gs_dec = gs_tx ? QcomWdsDecodeSettings(resp, rlen, &ws) : 0;
    int got_ip = (gs_dec && ws.HasIpv4 && ws.Ipv4Addr != 0u) ? 1 : 0;

    if (!got_ip) {

        st->ActivationState = QCOM_MBIM_ACT_DEACTIVATED;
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
    DeviceIoControl(b->WwanDev, QCOM_WWAN_SET_LINK_IOCTL, &lcfg, sizeof(lcfg), NULL, 0, &lret, NULL);

    return 1;
}

static int mbim_op_switch_slot(void *ctx, dm_u32 slot_index, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    dm_u8 req[64], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextQmiTxn;
    dm_u32 n = QcomUimBuildSwitchSlot(req, sizeof(req), txn, 1u  , slot_index + 1u);
    int ok = mbim_qmi_transact(b, QCOM_QMI_SVC_UIM, QCOM_UIM_SWITCH_SLOT, req, n, txn, resp, sizeof(resp), &rlen);
    if (ok) {
        st->ActiveSlot = slot_index;
        st->SimIccId[0] = '\0';
        st->SubscriberId[0] = '\0';
        st->HomeProviderId[0] = '\0';
        st->HomeProviderName[0] = '\0';
        st->ProviderId[0] = '\0';
        st->ProviderName[0] = '\0';
        st->Apn[0] = '\0';
    }

    return ok;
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

static int mbim_op_sms_send(void *ctx, const dm_u8 *pdu, dm_u16 pdu_len, dm_u32 *msg_ref_out, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    (void)st;
    ensure_wms_initialized(b);
    refresh_wms_smsc_if_empty(b);
    EnterCriticalSection(&b->WmsOpLock);
    static dm_u8 req[256], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++b->NextWmsTxn;
    dm_u32 n = QcomWmsBuildRawSend(req, sizeof(req), txn, pdu, pdu_len);
    if (!n) { LeaveCriticalSection(&b->WmsOpLock); return 0; }
    QCOM_WMS_SEND_RESP sr;
    memset(&sr, 0, sizeof(sr));
    int tx_ok = wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_RAW_SEND, req, n, txn, resp, sizeof(resp), &rlen, 15000u);
    int dec_ok = tx_ok ? QcomWmsDecodeRawSend(resp, rlen, &sr) : 0;
    int ok = (dec_ok && sr.QmiResult == 0u) ? 1 : 0;
    if (ok && msg_ref_out) *msg_ref_out = sr.MessageId;
    LeaveCriticalSection(&b->WmsOpLock);

    return ok;
}

static int mbim_op_sms_delete(void *ctx, dm_u32 flag, dm_u32 index, QCOM_MBIM_STATE *st) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    EnterCriticalSection(&b->WmsOpLock);
    static dm_u8 req[64], resp[128];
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
                (void)wms_qmi_transact_to(b, QCOM_QMI_SVC_WMS, QCOM_WMS_DELETE, req, n, txn, resp, sizeof(resp), &rlen, 2000u);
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
    return n && voice_qmi_transact_to(b, opcode, req, n, txn, resp, sizeof(resp), &rlen, 1200u) &&
        QcomVoiceDecodeCallResp(resp, rlen, opcode, &vr) && vr.QmiResult == 0u;
}

static int voice_send_dtmf_locked(QCOM_MBIM_BRIDGE *b, dm_u8 cid, dm_u8 mode, const char *digits) {
    if (mode == QCOM_VOICE_MODE_CDMA) {
        dm_u8 req[96], resp[128];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextVoiceTxn;
        dm_u32 n = QcomVoiceBuildBurstDtmf(req, sizeof(req), txn, cid, digits);
        QCOM_VOICE_CALL_RESP vr;
        return n && voice_qmi_transact_to(b, QCOM_VOICE_BURST_DTMF, req, n, txn, resp, sizeof(resp), &rlen, 3000u) &&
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

static dm_u32 phone_ipc_on_req(void *ctx, const QCOM_PHONE_REQ *req, char *resp_out, dm_u32 resp_cap) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)ctx;
    if (!b || !req) return 0u;

    if (req->Cmd == QCOM_PHONE_CMD_PING) {
        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 1, NULL, 0u, 0u, 0u);
    }

    if (req->Cmd == QCOM_PHONE_CMD_GET_STATE) {
        QCOM_PHONE_STATE_SNAPSHOT *snap = (QCOM_PHONE_STATE_SNAPSHOT *)VirtualAlloc(
            NULL, sizeof(*snap), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!snap) return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "oom", 0u, 0u, 0u);
        build_phone_state_snapshot(b, snap);
        dm_u32 n = QcomPhoneFormatState(resp_out, resp_cap, 0, req->Id, snap);
        VirtualFree(snap, 0, MEM_RELEASE);
        return n;
    }

    if (req->Cmd == QCOM_PHONE_CMD_DIAL) {
        if (!req->Number[0]) return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "empty_number", 0u, 0u, 0u);
        if (!b->State.SwRadioState) return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "radio_off", 0u, 0u, 0u);
        if (req->Slot != b->State.ActiveSlot) return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "inactive_slot", 0u, 0u, 0u);
        ensure_voice_initialized(b);
        EnterCriticalSection(&b->VoiceOpLock);
        static dm_u8 qreq[128], qresp[256];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextVoiceTxn;
        dm_u8 ctype = is_emergency_number(req->Number) ? QCOM_VOICE_TYPE_EMERGENCY : 0xFFu;
        dm_u32 n = QcomVoiceBuildDialCall(qreq, sizeof(qreq), txn, req->Number, ctype);
        QCOM_VOICE_CALL_RESP vr;
        memset(&vr, 0, sizeof(vr));
        int ok = 0;
        if (n && voice_qmi_transact_to(b, QCOM_VOICE_DIAL_CALL, qreq, n, txn, qresp, sizeof(qresp), &rlen, 5000u) &&
            QcomVoiceDecodeCallResp(qresp, rlen, QCOM_VOICE_DIAL_CALL, &vr) && vr.QmiResult == 0u) {
            ok = 1;
        }
        b->VoiceFailedDial = !ok;
        (void)refresh_voice_calls_locked(b);
        LeaveCriticalSection(&b->VoiceOpLock);
        broadcast_phone_state(b);

        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, ok,
                                   ok ? NULL : (vr.QmiError == 13u ? "no_network" : "dial_failed"), vr.CallId, 0u, 0u);
    }

    if (req->Cmd == QCOM_PHONE_CMD_ANSWER) {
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
        if (cid == 0u) return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "no_incoming_call", 0u, 0u, 0u);
        EnterCriticalSection(&b->VoiceOpLock);
        static dm_u8 qreq[64], qresp[256];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextVoiceTxn;
        dm_u32 n = QcomVoiceBuildAnswerCall(qreq, sizeof(qreq), txn, cid);
        QCOM_VOICE_CALL_RESP vr;
        memset(&vr, 0, sizeof(vr));
        int ok = (n && voice_qmi_transact_to(b, QCOM_VOICE_ANSWER_CALL, qreq, n, txn, qresp, sizeof(qresp), &rlen, 4000u) &&
                  QcomVoiceDecodeCallResp(qresp, rlen, QCOM_VOICE_ANSWER_CALL, &vr) && vr.QmiResult == 0u) ? 1 : 0;
        (void)refresh_voice_calls_locked(b);
        LeaveCriticalSection(&b->VoiceOpLock);
        broadcast_phone_state(b);

        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : "answer_failed", cid, 0u, 0u);
    }

    if (req->Cmd == QCOM_PHONE_CMD_HANGUP) {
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
        if (cid == 0u) return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 1, NULL, 0u, 0u, 0u);
        EnterCriticalSection(&b->VoiceOpLock);
        static dm_u8 qreq[64], qresp[256];
        dm_u32 rlen = 0;
        dm_u16 txn = ++b->NextVoiceTxn;
        dm_u32 n = QcomVoiceBuildEndCall(qreq, sizeof(qreq), txn, cid);
        QCOM_VOICE_CALL_RESP vr;
        memset(&vr, 0, sizeof(vr));
        int ok = (n && voice_qmi_transact_to(b, QCOM_VOICE_END_CALL, qreq, n, txn, qresp, sizeof(qresp), &rlen, 4000u) &&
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
        LeaveCriticalSection(&b->VoiceOpLock);
        broadcast_phone_state(b);

        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : "hangup_failed", cid, 0u, 0u);
    }

    if (req->Cmd == QCOM_PHONE_CMD_DTMF) {
        if (!req->Text[0] || strlen(req->Text) > 32u) return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "bad_dtmf", 0u, 0u, 0u);
        for (dm_u32 i = 0; req->Text[i]; i++) {
            char c = req->Text[i];
            if (!((c >= '0' && c <= '9') || c == '*' || c == '#' || (c >= 'A' && c <= 'D') || (c >= 'a' && c <= 'd')))
                return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "bad_dtmf", 0u, 0u, 0u);
        }
        EnterCriticalSection(&b->VoiceOpLock);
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
        LeaveCriticalSection(&b->VoiceOpLock);
        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : cid ? "dtmf_failed" : "no_active_call", cid, 0u, 0u);
    }

    if (req->Cmd == QCOM_PHONE_CMD_SET_AUDIO) {
        if (req->Route[0] && strcmp(req->Route, "earpiece") && strcmp(req->Route, "speaker"))
            return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "invalid_audio_route", 0u, 0u, 0u);
        EnterCriticalSection(&b->VoiceOpLock);
        EnterCriticalSection(&b->StateLock);
        if (req->Route[0]) mb_strcpy(b->AudioRoute, sizeof(b->AudioRoute), req->Route);
        if (req->HasMute) b->AudioMute = req->Mute;
        LeaveCriticalSection(&b->StateLock);
        int ok = SetEvent(b->AudioEvent) != 0;
        LeaveCriticalSection(&b->VoiceOpLock);
        broadcast_phone_state(b);
        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : "audio_unavailable", 0u, 0u, 0u);
    }

    if (req->Cmd == QCOM_PHONE_CMD_REFRESH_CALLS) {
        ensure_voice_initialized(b);
        EnterCriticalSection(&b->VoiceOpLock);
        int ok = refresh_voice_calls_locked(b);
        LeaveCriticalSection(&b->VoiceOpLock);
        if (ok) broadcast_phone_state(b);
        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : "refresh_failed", 0u, 0u, 0u);
    }

    if (req->Cmd == QCOM_PHONE_CMD_SEND_SMS) {
        if (!req->Number[0] || !req->Text[0]) {
            return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "empty_sms", 0u, 0u, 0u);
        }
        ensure_wms_initialized(b);
        dm_u8 (*pdus)[QCOM_SMS_MAX_PDU_BYTES] = (dm_u8 (*)[QCOM_SMS_MAX_PDU_BYTES])VirtualAlloc(
            NULL, 8u * QCOM_SMS_MAX_PDU_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!pdus) return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "oom", 0u, 0u, 0u);
        dm_u16 lens[8];
        dm_u32 parts = 0;
        dm_u8 ref = ++b->NextSmsConcatRef;
        if (ref == 0u) ref = ++b->NextSmsConcatRef;
        int enc_ok = QcomSmsEncodeSubmitMultipart(req->Number, req->Text, ref, pdus, lens, 8u, &parts);
        int all_ok = enc_ok && parts > 0u;
        dm_u32 last_msg_id = 0u;
        for (dm_u32 i = 0; all_ok && i < parts; i++) {
            dm_u32 mid = 0u;
            if (!mbim_op_sms_send(b, pdus[i], lens[i], &mid, &b->State)) {
                all_ok = 0;
                break;
            }
            last_msg_id = mid;
        }
        VirtualFree(pdus, 0, MEM_RELEASE);
        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, all_ok,
                                   all_ok ? NULL : (enc_ok ? "sms_send_failed" : "sms_encode_failed"),
                                   0u, last_msg_id, parts);
    }

    if (req->Cmd == QCOM_PHONE_CMD_SWITCH_SLOT) {
        int ok = mbim_op_switch_slot(b, req->Slot, &b->State);
        if (ok) broadcast_phone_state(b);
        return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, ok, ok ? NULL : "switch_slot_failed", 0u, 0u, 0u);
    }

    return QcomPhoneFormatResp(resp_out, resp_cap, req->Id, 0, "unknown_cmd", 0u, 0u, 0u);
}

static DWORD WINAPI wwansvc_refresh_thread(LPVOID param) {
    QCOM_MBIM_BRIDGE *b = (QCOM_MBIM_BRIDGE *)param;
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    SC_HANDLE svc = OpenServiceW(scm, L"WwanSvc", SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS);
    if (svc) {
        SERVICE_STATUS ss;
        memset(&ss, 0, sizeof(ss));
        if (ControlService(svc, SERVICE_CONTROL_STOP, &ss)) {
            for (int i = 0; i < 40; i++) {
                if (WaitForSingleObject(b->StopEvent, 100) == WAIT_OBJECT_0) {
                    CloseServiceHandle(svc);
                    CloseServiceHandle(scm);
                    return 0;
                }
                if (QueryServiceStatus(svc, &ss) && ss.dwCurrentState == SERVICE_STOPPED) break;
            }
            (void)StartServiceW(svc, 0, NULL);

        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return 0;
}

static void maybe_refresh_wwansvc_after_fallback(QCOM_MBIM_BRIDGE *b) {
    if (b->WwanRefreshed || b->WwanDev == INVALID_HANDLE_VALUE || !b->State.DeviceId[0]) return;
    QCOM_WWAN_STATS ws;
    DWORD ret = 0;
    memset(&ws, 0, sizeof(ws));
    if (DeviceIoControl(b->WwanDev, QCOM_WWAN_GET_STATS_IOCTL, NULL, 0, &ws, sizeof(ws), &ret, NULL) &&
        ws.MbimFallback > 0u) {
        b->WwanRefreshed = 1;
        HANDLE th = CreateThread(NULL, 0, wwansvc_refresh_thread, b, 0, NULL);
        if (th) CloseHandle(th);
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
    static QCOM_WWAN_MBIM_MSG rx_msg;
    static dm_u8 rsp_buf[QCOM_WWAN_MBIM_MAX_FRAG];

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
            maybe_refresh_wwansvc_after_fallback(b);
            dm_u32 ilen;
            if ((ilen = QcomMbimBuildIndRadioState(&b->State, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            if ((ilen = QcomMbimBuildIndSlotStatus(&b->State, 0u, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            if ((ilen = QcomMbimBuildIndSlotStatus(&b->State, 1u, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            if ((ilen = QcomMbimBuildIndSubscriberReady(&b->State, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            if ((ilen = QcomMbimBuildIndRegisterState(&b->State, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            if ((ilen = QcomMbimBuildIndPacketService(&b->State, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            if ((ilen = QcomMbimBuildIndSignalState(&b->State, rsp_buf, sizeof(rsp_buf))) > 0u) wwan_send_mbim(b, rsp_buf, ilen);
            broadcast_phone_state(b);
            b->MbimRxThread = CreateThread(NULL, 0, mbim_receive_thread, b, 0, NULL);
            if (!b->MbimRxThread) break;
            ensure_wms_initialized(b);
            ensure_voice_initialized(b);
            refresh_imsa_status(b);
        }

        HANDLE work_waits[3] = { b->StopEvent, b->WorkEvent, b->MbimRxReady };
        while (WaitForSingleObject(b->StopEvent, 0) != WAIT_OBJECT_0 && b->WwanDev != INVALID_HANDLE_VALUE) {
            DWORD wake = WaitForMultipleObjects(3, work_waits, FALSE, INFINITE);
            if (wake == WAIT_OBJECT_0 || wake == WAIT_FAILED) break;
            int received = wake == WAIT_OBJECT_0 + 2u;
            BOOL ok = received && b->MbimRxError == 0u;
            if (ok) rx_msg = b->MbimRx;
            if (ok && rx_msg.Length >= 12u) {
                dm_u32 rlen = QcomMbimHandleMessage(&b->State, &kOps, b,
                                                    rx_msg.Data, rx_msg.Length,
                                                    rsp_buf, sizeof(rsp_buf));
                if (rlen > 0u) {
                    wwan_send_mbim(b, rsp_buf, rlen);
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
            drain_wms_indications(b);
            drain_voice_indications(b);

            if (InterlockedExchange(&b->DynamicDirty, 0)) {
                refresh_dynamic_state(b, 1);
                broadcast_phone_state(b);
                ensure_wms_initialized(b);
                ensure_voice_initialized(b);
                refresh_imsa_status(b);
                maybe_refresh_wwansvc_after_fallback(b);
            }
            if (InterlockedExchange(&b->ImsaDirty, 0)) refresh_imsa_status(b);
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

int QcomMbimBridgeStart(QCOM_MBIM_BRIDGE *b, HANDLE modem_dev, HANDLE stop_event) {
    if (!b || modem_dev == INVALID_HANDLE_VALUE) return 0;
    memset(b, 0, sizeof(*b));
    b->ModemDev = modem_dev;
    b->ModemTxDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    b->OwnsModemTxDev = (b->ModemTxDev != INVALID_HANDLE_VALUE) ? 1 : 0;
    b->WwanDev = INVALID_HANDLE_VALUE;
    b->StopEvent = stop_event;
    b->NextQmiTxn = 500u;
    b->NextWmsTxn = 900u;
    b->NextVoiceTxn = 1300u;
    b->LastImsReg = -1;
    b->AudioRequest = ~0u;
    mb_strcpy(b->AudioRoute, sizeof(b->AudioRoute), "earpiece");
    QcomMbimStateInit(&b->State);
    b->WorkEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    b->MbimRxReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    b->MbimRxConsumed = CreateEventW(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&b->QrtrLock);
    b->QrtrRxEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&b->WmsLock);
    InitializeCriticalSection(&b->WmsOpLock);
    b->WmsRxEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&b->VoiceLock);
    InitializeCriticalSection(&b->VoiceOpLock);
    b->VoiceRxEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&b->StateLock);
    b->AudioEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    b->Started = 1;
    if (b->AudioEvent) b->AudioThread = CreateThread(NULL, 0, voice_audio_thread, b, 0, NULL);
    if (!b->AudioEvent || !b->AudioThread) return 0;
    (void)QcomPhoneIpcStart(&b->PhoneIpc, stop_event, phone_ipc_on_req, b);
    b->Thread = CreateThread(NULL, 0, mbim_thread_fn, b, 0, NULL);
    return b->Thread != NULL ? 1 : 0;
}

void QcomMbimBridgeStop(QCOM_MBIM_BRIDGE *b) {
    if (!b || !b->Started) return;
    b->Started = 0;
    QcomPhoneIpcStop(&b->PhoneIpc);

    if (b->QrtrRxEvent) SetEvent(b->QrtrRxEvent);
    if (b->WmsRxEvent) SetEvent(b->WmsRxEvent);
    if (b->VoiceRxEvent) SetEvent(b->VoiceRxEvent);
    if (b->Thread) {
        WaitForSingleObject(b->Thread, INFINITE);
        CloseHandle(b->Thread);
        b->Thread = NULL;
    }
    if (b->QrtrRxEvent) {
        CloseHandle(b->QrtrRxEvent);
        b->QrtrRxEvent = NULL;
    }
    if (b->WmsRxEvent) {
        CloseHandle(b->WmsRxEvent);
        b->WmsRxEvent = NULL;
    }
    if (b->VoiceRxEvent) {
        CloseHandle(b->VoiceRxEvent);
        b->VoiceRxEvent = NULL;
    }
    if (b->AudioThread) { WaitForSingleObject(b->AudioThread, INFINITE); CloseHandle(b->AudioThread); }
    if (b->AudioEvent) CloseHandle(b->AudioEvent);
    CloseHandle(b->WorkEvent);
    CloseHandle(b->MbimRxReady);
    CloseHandle(b->MbimRxConsumed);
    DeleteCriticalSection(&b->QrtrLock);
    DeleteCriticalSection(&b->WmsLock);
    DeleteCriticalSection(&b->WmsOpLock);
    DeleteCriticalSection(&b->VoiceLock);
    DeleteCriticalSection(&b->VoiceOpLock);
    DeleteCriticalSection(&b->StateLock);
}
