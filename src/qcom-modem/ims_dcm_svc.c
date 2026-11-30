#include "ims_dcm_svc.h"
#include "proto.h"

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int v, size_t n);

typedef struct {
    char Buf[384];
    dm_u32 Len;
} IMLOG;

static void il_str(IMLOG *b, const char *s) {
    if (!s) return;
    while (*s && b->Len + 1u < sizeof(b->Buf)) b->Buf[b->Len++] = *s++;
    b->Buf[b->Len] = '\0';
}

static void il_u32(IMLOG *b, dm_u32 v) {
    char tmp[16];
    int n = 0;
    if (v == 0u) tmp[n++] = '0';
    else while (v > 0u) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n-- > 0 && b->Len + 1u < sizeof(b->Buf)) b->Buf[b->Len++] = tmp[n];
    b->Buf[b->Len] = '\0';
}

static void im_log(QCOM_IMSDCM_SVC *s, const char *msg) {
    if (s && s->LogFn && msg) s->LogFn(msg);
}

static int im_send_qrtr(QCOM_IMSDCM_SVC *s, const dm_u8 *pkt, dm_u32 len) {
    if (!s || s->ModemTxDev == INVALID_HANDLE_VALUE || !pkt || !len) return 0;
    DWORD ret = 0;
    return DeviceIoControl(s->ModemTxDev, QCOM_MODEM_QRTR_TX_IOCTL,
                           (LPVOID)pkt, len, NULL, 0, &ret, NULL) ? 1 : 0;
}

static int im_find_svc(QCOM_IMSDCM_SVC *s, dm_u32 svc, dm_u32 *node_out, dm_u32 *port_out) {
    static QCOM_MODEM_SNAPSHOT snap;
    if (!s || s->ModemTxDev == INVALID_HANDLE_VALUE) return 0;
    DWORD ret = 0;
    memset(&snap, 0, sizeof(snap));
    if (!DeviceIoControl(s->ModemTxDev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL)) {
        return 0;
    }
    dm_u32 cap = (dm_u32)(sizeof(snap.Servers) / sizeof(snap.Servers[0]));
    for (dm_u32 i = 0; i < snap.ServerCount && i < cap; i++) {
        if (snap.Servers[i].Service == svc && snap.Servers[i].Node != QCOM_QRTR_LOCAL_NODE) {
            *node_out = snap.Servers[i].Node;
            *port_out = snap.Servers[i].Port;
            return 1;
        }
    }
    return 0;
}

static int im_wds_transact(QCOM_IMSDCM_SVC *s, dm_u32 svc, dm_u16 msg_id,
                           const dm_u8 *req_qmi, dm_u32 req_len, dm_u16 txn_id,
                           dm_u8 *resp_out, dm_u32 resp_cap, dm_u32 *resp_len_out,
                           DWORD timeout_ms) {
    dm_u32 node = 0, port = 0;
    if (!im_find_svc(s, svc, &node, &port)) return 0;

    dm_u8 qrtr[1024];
    dm_u32 qlen = QcomQrtrPackV1(qrtr, sizeof(qrtr), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_IMS_WDS,
                                 node, port, req_qmi, req_len);
    if (!qlen || !im_send_qrtr(s, qrtr, qlen)) return 0;

    DWORD deadline = GetTickCount() + timeout_ms;
    while (WaitForSingleObject(s->StopEvent, 0) != WAIT_OBJECT_0) {
        QCOM_IMSDCM_QRTR_ITEM item;
        int got = 0;
        EnterCriticalSection(&s->WdsLock);
        if (s->WdsTail != s->WdsHead) {
            item = s->WdsQ[s->WdsTail];
            s->WdsTail = (s->WdsTail + 1u) % QCOM_IMSDCM_Q_SLOTS;
            got = 1;
        }
        LeaveCriticalSection(&s->WdsLock);

        if (got) {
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

        DWORD now = GetTickCount();
        if ((int)(deadline - now) <= 0) break;
        DWORD rem = deadline - now;
        if (rem > 100u) rem = 100u;
        WaitForSingleObject(s->WdsEvent, rem);
    }
    return 0;
}

static int qmi_resp_ok(const dm_u8 *resp, dm_u32 rlen, dm_u16 *err_out) {
    QCOM_QMI_MSG q;
    if (err_out) *err_out = 0xFFFFu;
    if (!QcomQmiDecode(resp, rlen, &q)) return 0;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            dm_u16 res = (dm_u16)((dm_u16)tlv.Val[0] | ((dm_u16)tlv.Val[1] << 8));
            dm_u16 err = (dm_u16)((dm_u16)tlv.Val[2] | ((dm_u16)tlv.Val[3] << 8));
            if (err_out) *err_out = err;
            return (res == 0u) ? 1 : 0;
        }
    }
    return 0;
}

static void im_ensure_wda_ready(QCOM_IMSDCM_SVC *s) {
    if (s->WdaDone) return;
    dm_u8 req[128], resp[512];
    dm_u32 rlen = 0;
    dm_u16 txn = ++s->NextWdsTxn;
    dm_u32 n = QcomDpmBuildOpenPort(req, sizeof(req), txn, QCOM_WDA_EP_TYPE_EMBEDDED, 1u, 2u, 24u);
    (void)im_wds_transact(s, QCOM_QMI_SVC_DPM, QCOM_DPM_OPEN_PORT, req, n, txn, resp, sizeof(resp), &rlen, 2000u);

    txn = ++s->NextWdsTxn;
    n = QcomWdaBuildSetDataFormat(req, sizeof(req), txn, QCOM_WDA_AGGR_QMAPV5, 7168u, 1u);
    if (im_wds_transact(s, QCOM_QMI_SVC_WDA, QCOM_WDA_SET_DATA_FORMAT, req, n, txn, resp, sizeof(resp), &rlen, 2000u)) {
        s->WdaDone = 1;
    }
}

static void im_wds_disconnect(QCOM_IMSDCM_SVC *s) {
    if (!s->ImsPdh) return;
    dm_u8 req[64], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++s->NextWdsTxn;
    dm_u32 n = QcomWdsBuildStopNet(req, sizeof(req), txn, s->ImsPdh);
    (void)im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_STOP_NET, req, n, txn, resp, sizeof(resp), &rlen, 3000u);
    s->ImsPdh = 0u;
    s->ActiveIp[0] = '\0';
    im_log(s, "IMS_DCM wds disconnected own handle");
}

static int im_wds_start_ims(QCOM_IMSDCM_SVC *s, const QCOM_IMSDCM_ACTIVATE_REQ *r, char *ip_out, dm_u32 ip_cap) {
    if (s->ImsPdh &&
        s->ActiveReq.Profile == r->Profile &&
        s->ActiveReq.Family == r->Family &&
        s->ActiveReq.Slot == r->Slot &&
        s->ActiveReq.Subscription == r->Subscription &&
        s->ActiveIp[0]) {
        dm_u32 i = 0;
        while (s->ActiveIp[i] && i + 1u < ip_cap) { ip_out[i] = s->ActiveIp[i]; i++; }
        ip_out[i] = '\0';
        return 1;
    }
    if (s->ImsPdh) im_wds_disconnect(s);

    im_ensure_wda_ready(s);

    dm_u8 req[256], resp[1024];
    dm_u32 rlen = 0;
    dm_u16 txn, qerr = 0;
    dm_u8 ip_fam = r->Family ? 6u : 4u;

    txn = ++s->NextWdsTxn;
    dm_u32 n = QcomWdsBuildBindSubscription(req, sizeof(req), txn, r->Subscription + 1u);
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen, 3000u) ||
        !qmi_resp_ok(resp, rlen, &qerr)) {
        IMLOG lb = { { 0 }, 0 };
        il_str(&lb, "IMS_DCM WDS_BIND_SUB failed err="); il_u32(&lb, qerr);
        im_log(s, lb.Buf);
        return 0;
    }

    txn = ++s->NextWdsTxn;
    n = QcomWdsBuildBindMux(req, sizeof(req), txn, 1u, QCOM_IMSDCM_MUX_ID);
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_BIND_MUX_DATA_PORT, req, n, txn, resp, sizeof(resp), &rlen, 3000u) ||
        !qmi_resp_ok(resp, rlen, &qerr)) {
        IMLOG lb = { { 0 }, 0 };
        il_str(&lb, "IMS_DCM WDS_BIND_MUX failed err="); il_u32(&lb, qerr);
        im_log(s, lb.Buf);
        return 0;
    }

    txn = ++s->NextWdsTxn;
    n = QcomWdsBuildSetIpFamily(req, sizeof(req), txn, ip_fam);
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_SET_IP_FAMILY, req, n, txn, resp, sizeof(resp), &rlen, 3000u) ||
        !qmi_resp_ok(resp, rlen, &qerr)) {
        IMLOG lb = { { 0 }, 0 };
        il_str(&lb, "IMS_DCM WDS_SET_IP_FAMILY failed err="); il_u32(&lb, qerr);
        im_log(s, lb.Buf);
        return 0;
    }

    txn = ++s->NextWdsTxn;
    n = QcomWdsBuildStartNetIms(req, sizeof(req), txn, r->Apn, ip_fam, (dm_u8)r->Profile, 1u);
    QCOM_WDS_START_RESP sr;
    memset(&sr, 0, sizeof(sr));
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_START_NET, req, n, txn, resp, sizeof(resp), &rlen, 25000u) ||
        !QcomWdsDecodeStartNet(resp, rlen, &sr) || sr.QmiResult != 0u || sr.PacketDataHandle == 0u) {
        IMLOG lb = { { 0 }, 0 };
        il_str(&lb, "IMS_DCM WDS_START_NET failed res="); il_u32(&lb, sr.QmiResult);
        il_str(&lb, " err="); il_u32(&lb, sr.QmiError);
        il_str(&lb, " cer="); il_u32(&lb, sr.CallEndReason);
        il_str(&lb, " vtype="); il_u32(&lb, sr.VerboseType);
        il_str(&lb, " vcode="); il_u32(&lb, sr.VerboseReason);
        im_log(s, lb.Buf);
        return 0;
    }
    s->ImsPdh = sr.PacketDataHandle;
    s->ActiveReq = *r;

    txn = ++s->NextWdsTxn;
    n = QcomWdsBuildGetSettingsMask(req, sizeof(req), txn, 0x00003100u);
    QCOM_WDS_SETTINGS ws;
    memset(&ws, 0, sizeof(ws));
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_GET_SETTINGS, req, n, txn, resp, sizeof(resp), &rlen, 5000u) ||
        !QcomWdsDecodeSettings(resp, rlen, &ws) || ws.QmiResult != 0u) {
        im_log(s, "IMS_DCM WDS_GET_SETTINGS failed");
        im_wds_disconnect(s);
        return 0;
    }

    int fmt_ok = 0;
    if (ip_fam == 6u) {
        if (ws.HasIpv6) fmt_ok = QcomImsFormatIpv6(ws.Ipv6Addr, ip_out, ip_cap);
    } else {
        if (ws.HasIpv4) fmt_ok = QcomImsFormatIpv4(ws.Ipv4Addr, ip_out, ip_cap);
    }
    if (!fmt_ok) {
        IMLOG lb = { { 0 }, 0 };
        il_str(&lb, "IMS_DCM invalid/missing IP fam="); il_u32(&lb, ip_fam);
        il_str(&lb, " hasV6="); il_u32(&lb, ws.HasIpv6);
        il_str(&lb, " hasV4="); il_u32(&lb, ws.HasIpv4);
        im_log(s, lb.Buf);
        im_wds_disconnect(s);
        return 0;
    }

    dm_u32 i = 0;
    while (ip_out[i] && i + 1u < sizeof(s->ActiveIp)) { s->ActiveIp[i] = ip_out[i]; i++; }
    s->ActiveIp[i] = '\0';

    IMLOG lb = { { 0 }, 0 };
    il_str(&lb, "IMS_PDN_READY fam="); il_u32(&lb, ip_fam);
    il_str(&lb, " profile="); il_u32(&lb, r->Profile);
    il_str(&lb, " pdh="); il_u32(&lb, s->ImsPdh);
    il_str(&lb, " pcscf="); il_u32(&lb, ws.HasPcscf);
    il_str(&lb, " ip="); il_str(&lb, s->ActiveIp);
    im_log(s, lb.Buf);
    return 1;
}

static int im_wds_is_connected(QCOM_IMSDCM_SVC *s) {
    if (!s->ImsPdh) return 1;
    dm_u8 req[32], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++s->NextWdsTxn;
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_WDS_GET_PKT_SRVC_STATUS);
    dm_u8 st = 0u;
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_GET_PKT_SRVC_STATUS, req, n, txn, resp, sizeof(resp), &rlen, 3000u)) {
        return 0;
    }
    return (QcomWdsDecodePktSrvcStatus(resp, rlen, &st) && st == 2u) ? 1 : 0;
}

static void im_publish(QCOM_IMSDCM_SVC *s, int pub) {
    dm_u8 pkt[64];
    dm_u32 n = pub
        ? QcomQrtrPackNewServer(pkt, sizeof(pkt), QCOM_QMI_SVC_IMSDCM, QCOM_IMSDCM_INSTANCE,
                                QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_IMSDCM, s->MpssNode)
        : QcomQrtrPackDelServer(pkt, sizeof(pkt), QCOM_QMI_SVC_IMSDCM, QCOM_IMSDCM_INSTANCE,
                                QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_IMSDCM, s->MpssNode);
    if (n && im_send_qrtr(s, pkt, n)) {
        s->Published = pub ? 1 : 0;
        im_log(s, pub ? "IMS_DCM published QRTR 0x302/0x101" : "IMS_DCM unpublished QRTR 0x302/0x101");
    }
}

static void im_send_dcm_reply(QCOM_IMSDCM_SVC *s, dm_u32 dst_node, dm_u32 dst_port, const dm_u8 *qmi, dm_u32 qmi_len) {
    dm_u8 qrtr[512];
    dm_u32 qlen = QcomQrtrPackV1(qrtr, sizeof(qrtr), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_IMSDCM,
                                 dst_node, dst_port, qmi, qmi_len);
    if (qlen) (void)im_send_qrtr(s, qrtr, qlen);
}

static void im_handle_dcm_msg(QCOM_IMSDCM_SVC *s, const QCOM_IMSDCM_QRTR_ITEM *item) {
    QCOM_QMI_MSG m;
    if (!QcomQmiDecode(item->Data, item->Len, &m) || m.Flags != QCOM_QMI_REQUEST) return;

    dm_u8 rsp[256];
    dm_u32 rlen = 0u;

    IMLOG lb = { { 0 }, 0 };
    il_str(&lb, "IMS_DCM_RX msg="); il_u32(&lb, m.MsgId);
    il_str(&lb, " txn="); il_u32(&lb, m.TxnId);
    il_str(&lb, " src="); il_u32(&lb, item->SrcNode);
    il_str(&lb, ":"); il_u32(&lb, item->SrcPort);
    im_log(s, lb.Buf);

    if (m.MsgId == QCOM_IMSDCM_RAT_PREF ||
        m.MsgId == QCOM_IMSDCM_LINK_LOCAL ||
        m.MsgId == QCOM_IMSDCM_MODEM_LINK_ADD ||
        m.MsgId == QCOM_IMSDCM_WIFI_DISCONNECT) {
         
        rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0u);
        if (rlen) im_send_dcm_reply(s, item->SrcNode, item->SrcPort, rsp, rlen);
        return;
    }

    if (m.MsgId == QCOM_IMSDCM_PDP_ACTIVATE) {
        QCOM_IMSDCM_ACTIVATE_REQ areq;
        dm_u16 txn = 0;
        if (!QcomImsDcmParseActivate(item->Data, item->Len, &txn, &areq)) {
            im_log(s, "IMS_DCM_RX 0x20 rejected: invalid/unsupported parameters");
            rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0x0030u);
            if (rlen) im_send_dcm_reply(s, item->SrcNode, item->SrcPort, rsp, rlen);
            return;
        }
        LONG pslot = InterlockedCompareExchange(&s->PrimarySlot, 0, 0);
        if (pslot > 0 && (dm_u32)pslot != areq.Slot) {
            IMLOG slb = { { 0 }, 0 };
            il_str(&slb, "IMS_DCM_RX 0x20 rejected: non-primary slot="); il_u32(&slb, areq.Slot);
            im_log(s, slb.Buf);
            rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0x0030u);
            if (rlen) im_send_dcm_reply(s, item->SrcNode, item->SrcPort, rsp, rlen);
            return;
        }

        rlen = QcomImsDcmBuildActivateResp(rsp, sizeof(rsp), txn, &areq, 1u);
        if (rlen) im_send_dcm_reply(s, item->SrcNode, item->SrcPort, rsp, rlen);

        char ip_ascii[64];
        memset(ip_ascii, 0, sizeof(ip_ascii));
        int ok = im_wds_start_ims(s, &areq, ip_ascii, sizeof(ip_ascii));

        s->NextIndTxn = (dm_u16)((s->NextIndTxn % 65535u) + 1u);
        rlen = QcomImsDcmBuildActivateInd(rsp, sizeof(rsp), s->NextIndTxn, &areq, 1u,
                                          ok ? ip_ascii : NULL, ok ? 0u : 0x000Eu);
        if (rlen) im_send_dcm_reply(s, item->SrcNode, item->SrcPort, rsp, rlen);
        return;
    }

    if (m.MsgId == QCOM_IMSDCM_PDP_DEACTIVATE) {
        const dm_u8 *opt10 = NULL;
        dm_u16 opt10_len = 0u;
        dm_u32 cur = 0u;
        QCOM_QMI_TLV tlv;
        while (QcomQmiTlvNext(m.Tlvs, m.TlvLen, &cur, &tlv)) {
            if (tlv.Type == 0x10u) { opt10 = tlv.Val; opt10_len = tlv.Len; }
        }
        im_wds_disconnect(s);
        rlen = QcomImsDcmBuildDeactivateResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 1u, opt10, opt10_len);
        if (rlen) im_send_dcm_reply(s, item->SrcNode, item->SrcPort, rsp, rlen);
        return;
    }

    rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0x005Eu);
    if (rlen) im_send_dcm_reply(s, item->SrcNode, item->SrcPort, rsp, rlen);
}

static DWORD WINAPI ims_dcm_thread(LPVOID param) {
    QCOM_IMSDCM_SVC *s = (QCOM_IMSDCM_SVC *)param;
    im_log(s, "IMS_DCM thread started (waiting for NAS registration)");

    DWORD last_check = GetTickCount();
    while (WaitForSingleObject(s->StopEvent, 0) != WAIT_OBJECT_0) {
        if (!s->Published) {
            if (InterlockedCompareExchange(&s->Registered, 0, 0) != 0) {
                dm_u32 wnode = 0, wport = 0;
                if (im_find_svc(s, QCOM_QMI_SVC_WDS, &wnode, &wport)) {
                    s->MpssNode = wnode;
                    im_ensure_wda_ready(s);
                    im_publish(s, 1);
                    last_check = GetTickCount();
                }
            }
            WaitForSingleObject(s->DcmEvent, 500u);
            continue;
        }

        QCOM_IMSDCM_QRTR_ITEM item;
        int got = 0;
        EnterCriticalSection(&s->DcmLock);
        if (s->DcmTail != s->DcmHead) {
            item = s->DcmQ[s->DcmTail];
            s->DcmTail = (s->DcmTail + 1u) % QCOM_IMSDCM_Q_SLOTS;
            got = 1;
        }
        LeaveCriticalSection(&s->DcmLock);

        if (got) {
            im_handle_dcm_msg(s, &item);
            continue;
        }

        DWORD now = GetTickCount();
        if (s->ImsPdh && (now - last_check) >= 30000u) {
            last_check = now;
            if (!im_wds_is_connected(s)) {
                im_log(s, "IMS_DCM owned IMS PDN lost; republishing 0x302/0x101");
                s->ImsPdh = 0u;
                s->ActiveIp[0] = '\0';
                im_publish(s, 0);
                Sleep(300);
                if (InterlockedCompareExchange(&s->Registered, 0, 0) != 0) {
                    im_publish(s, 1);
                }
            }
        }
        WaitForSingleObject(s->DcmEvent, 250u);
    }

    if (s->Published) im_publish(s, 0);
    im_wds_disconnect(s);
    im_log(s, "IMS_DCM thread exiting");
    return 0;
}

int QcomImsDcmSvcStart(QCOM_IMSDCM_SVC *s, HANDLE stop_event, QCOM_IMSDCM_LOG_FN log_fn) {
    if (!s) return 0;
    memset(s, 0, sizeof(*s));
    s->ModemTxDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (s->ModemTxDev == INVALID_HANDLE_VALUE) return 0;
    s->StopEvent = stop_event;
    s->LogFn = log_fn;
    s->NextWdsTxn = 100u;
    s->PrimarySlot = 1;
    InitializeCriticalSection(&s->DcmLock);
    InitializeCriticalSection(&s->WdsLock);
    s->DcmEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->WdsEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->Started = 1;
    s->Thread = CreateThread(NULL, 0, ims_dcm_thread, s, 0, NULL);
    return s->Thread != NULL ? 1 : 0;
}

void QcomImsDcmSvcSetRegistered(QCOM_IMSDCM_SVC *s, int registered, dm_u32 primary_slot_1based) {
    if (!s || !s->Started) return;
    if (primary_slot_1based >= 1u && primary_slot_1based <= 2u) {
        InterlockedExchange(&s->PrimarySlot, (LONG)primary_slot_1based);
    }
    LONG prev = InterlockedExchange(&s->Registered, registered ? 1 : 0);
    if (registered && !prev && s->DcmEvent) {
        SetEvent(s->DcmEvent);
    }
}

void QcomImsDcmSvcDeliverDcm(QCOM_IMSDCM_SVC *s, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len) {
    if (!s || !s->Started || !data || len == 0u || len > sizeof(s->DcmQ[0].Data)) return;
    EnterCriticalSection(&s->DcmLock);
    dm_u32 next = (s->DcmHead + 1u) % QCOM_IMSDCM_Q_SLOTS;
    if (next != s->DcmTail) {
        QCOM_IMSDCM_QRTR_ITEM *it = &s->DcmQ[s->DcmHead];
        it->SrcNode = src_node;
        it->SrcPort = src_port;
        it->Len = len;
        memcpy(it->Data, data, len);
        s->DcmHead = next;
        SetEvent(s->DcmEvent);
    }
    LeaveCriticalSection(&s->DcmLock);
}

void QcomImsDcmSvcDeliverWds(QCOM_IMSDCM_SVC *s, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len) {
    if (!s || !s->Started || !data || len == 0u || len > sizeof(s->WdsQ[0].Data)) return;
    EnterCriticalSection(&s->WdsLock);
    dm_u32 next = (s->WdsHead + 1u) % QCOM_IMSDCM_Q_SLOTS;
    if (next != s->WdsTail) {
        QCOM_IMSDCM_QRTR_ITEM *it = &s->WdsQ[s->WdsHead];
        it->SrcNode = src_node;
        it->SrcPort = src_port;
        it->Len = len;
        memcpy(it->Data, data, len);
        s->WdsHead = next;
        SetEvent(s->WdsEvent);
    }
    LeaveCriticalSection(&s->WdsLock);
}

void QcomImsDcmSvcStop(QCOM_IMSDCM_SVC *s) {
    if (!s || !s->Started) return;
    s->Started = 0;
    if (s->DcmEvent) SetEvent(s->DcmEvent);
    if (s->WdsEvent) SetEvent(s->WdsEvent);
    if (s->Thread) {
        WaitForSingleObject(s->Thread, 3500u);
        CloseHandle(s->Thread);
        s->Thread = NULL;
    }
    if (s->ModemTxDev != INVALID_HANDLE_VALUE) {
        CloseHandle(s->ModemTxDev);
        s->ModemTxDev = INVALID_HANDLE_VALUE;
    }
    if (s->DcmEvent) { CloseHandle(s->DcmEvent); s->DcmEvent = NULL; }
    if (s->WdsEvent) { CloseHandle(s->WdsEvent); s->WdsEvent = NULL; }
    DeleteCriticalSection(&s->DcmLock);
    DeleteCriticalSection(&s->WdsLock);
}
