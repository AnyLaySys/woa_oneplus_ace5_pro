#include "ims_dcm_svc.h"
#include <string.h>
#include "proto.h"

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int v, size_t n);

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
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_IMS_WDS + s->Session * QCOM_MODEM_SECONDARY_OFFSET,
                                 node, port, req_qmi, req_len);
    if (!qlen || !im_send_qrtr(s, qrtr, qlen)) return 0;

    DWORD deadline = GetTickCount() + timeout_ms;
    while (WaitForSingleObject(s->StopEvent, 0) != WAIT_OBJECT_0) {
        EnterCriticalSection(&s->WdsLock);
        if (s->WdsTail != s->WdsHead) {
            QCOM_IMSDCM_QRTR_ITEM item = s->WdsQ[s->WdsTail];
            s->WdsTail = (s->WdsTail + 1u) % QCOM_IMSDCM_Q_SLOTS;
            LeaveCriticalSection(&s->WdsLock);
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
        LeaveCriticalSection(&s->WdsLock);

        DWORD now = GetTickCount();
        if ((int)(deadline - now) <= 0) break;
        DWORD rem = deadline - now;
        if (rem > 100u) rem = 100u;
        WaitForSingleObject(s->WdsEvent, rem);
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
    if (!s->Bearer[s->Session].ImsPdh) return;
    dm_u8 req[64], resp[256];
    dm_u32 rlen = 0;
    dm_u16 txn = ++s->NextWdsTxn;
    dm_u32 n = QcomWdsBuildStopNet(req, sizeof(req), txn, s->Bearer[s->Session].ImsPdh);
    (void)im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_STOP_NET, req, n, txn, resp, sizeof(resp), &rlen, 3000u);
    memset(&s->Bearer[s->Session], 0, sizeof(s->Bearer[s->Session]));
}

static int im_wds_start_ims(QCOM_IMSDCM_SVC *s, const QCOM_IMSDCM_ACTIVATE_REQ *r, char *ip_out, dm_u32 ip_cap) {
    if (s->Bearer[s->Session].ImsPdh &&
        s->Bearer[s->Session].ActiveReq.Profile == r->Profile &&
        s->Bearer[s->Session].ActiveReq.Family == r->Family &&
        s->Bearer[s->Session].ActiveReq.Slot == r->Slot &&
        s->Bearer[s->Session].ActiveReq.Subscription == r->Subscription &&
        s->Bearer[s->Session].ActiveIp[0]) {
        dm_u32 i = 0;
        while (s->Bearer[s->Session].ActiveIp[i] && i + 1u < ip_cap) { ip_out[i] = s->Bearer[s->Session].ActiveIp[i]; i++; }
        ip_out[i] = '\0';
        return 1;
    }
    if (s->Bearer[s->Session].ImsPdh) im_wds_disconnect(s);

    im_ensure_wda_ready(s);

    dm_u8 req[256], resp[1024];
    dm_u32 rlen = 0;
    dm_u16 txn;
    dm_u8 ip_fam = r->Family ? 6u : 4u;

    txn = ++s->NextWdsTxn;
    dm_u32 n = QcomWdsBuildBindSubscription(req, sizeof(req), txn, r->Subscription + 1u);
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_BIND_SUBSCRIPTION, req, n, txn, resp, sizeof(resp), &rlen, 3000u) ||
        QcomQmiResponseError(resp, rlen)) return 0;

    txn = ++s->NextWdsTxn;
    n = QcomWdsBuildBindMux(req, sizeof(req), txn, 1u, (dm_u8)(QCOM_IMSDCM_MUX_ID + s->Session));
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_BIND_MUX_DATA_PORT, req, n, txn, resp, sizeof(resp), &rlen, 3000u) ||
        QcomQmiResponseError(resp, rlen)) return 0;

    txn = ++s->NextWdsTxn;
    n = QcomWdsBuildSetIpFamily(req, sizeof(req), txn, ip_fam);
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_SET_IP_FAMILY, req, n, txn, resp, sizeof(resp), &rlen, 3000u) ||
        QcomQmiResponseError(resp, rlen)) return 0;

    txn = ++s->NextWdsTxn;
    n = QcomWdsBuildStartNetIms(req, sizeof(req), txn, r->Apn, ip_fam, (dm_u8)r->Profile, 1u);
    QCOM_WDS_START_RESP sr;
    memset(&sr, 0, sizeof(sr));
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_START_NET, req, n, txn, resp, sizeof(resp), &rlen, 25000u) ||
        !QcomWdsDecodeStartNet(resp, rlen, &sr) || sr.QmiResult != 0u || sr.PacketDataHandle == 0u) {

        return 0;
    }
    s->Bearer[s->Session].ImsPdh = sr.PacketDataHandle;
    s->Bearer[s->Session].ActiveReq = *r;

    txn = ++s->NextWdsTxn;
    n = QcomWdsBuildGetSettingsMask(req, sizeof(req), txn, 0x00003D00u);
    QCOM_WDS_SETTINGS ws;
    memset(&ws, 0, sizeof(ws));
    if (!im_wds_transact(s, QCOM_QMI_SVC_WDS, QCOM_WDS_GET_SETTINGS, req, n, txn, resp, sizeof(resp), &rlen, 5000u) ||
        !QcomWdsDecodeSettings(resp, rlen, &ws) || ws.QmiResult != 0u) {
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

        im_wds_disconnect(s);
        return 0;
    }

    dm_u32 i = 0;
    while (ip_out[i] && i + 1u < sizeof(s->Bearer[s->Session].ActiveIp)) { s->Bearer[s->Session].ActiveIp[i] = ip_out[i]; i++; }
    s->Bearer[s->Session].ActiveIp[i] = '\0';

    return 1;
}

static int im_wds_is_connected(QCOM_IMSDCM_SVC *s) {
    if (!s->Bearer[s->Session].ImsPdh) return 1;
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
    for (unsigned i = 0; i < 2; ++i) {
        dm_u32 port = i ? QCOM_MODEM_PORT_IMSDCM_SECONDARY : QCOM_MODEM_PORT_IMSDCM;
        dm_u32 instance = QCOM_IMSDCM_INSTANCE + (i << 8);
        dm_u32 n = pub
            ? QcomQrtrPackNewServer(pkt, sizeof(pkt), QCOM_QMI_SVC_IMSDCM, instance,
                                    QCOM_QRTR_LOCAL_NODE, port, s->MpssNode)
            : QcomQrtrPackDelServer(pkt, sizeof(pkt), QCOM_QMI_SVC_IMSDCM, instance,
                                    QCOM_QRTR_LOCAL_NODE, port, s->MpssNode);
        if (n && im_send_qrtr(s, pkt, n)) {
            if (pub) s->Published |= 1 << i;
            else s->Published &= ~(1 << i);
        }
    }
}

static void im_send_dcm_reply(QCOM_IMSDCM_SVC *s, const QCOM_IMSDCM_QRTR_ITEM *item, const dm_u8 *qmi, dm_u32 qmi_len) {
    dm_u8 qrtr[512];
    dm_u32 qlen = QcomQrtrPackV1(qrtr, sizeof(qrtr), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, item->LocalPort,
                                 item->SrcNode, item->SrcPort, qmi, qmi_len);
    if (qlen) (void)im_send_qrtr(s, qrtr, qlen);
}

static void im_handle_dcm_msg(QCOM_IMSDCM_SVC *s, const QCOM_IMSDCM_QRTR_ITEM *item) {
    QCOM_QMI_MSG m;
    if (!QcomQmiDecode(item->Data, item->Len, &m) || m.Flags != QCOM_QMI_REQUEST) return;

    dm_u8 rsp[256];
    dm_u32 rlen = 0u;

    if (m.MsgId == QCOM_IMSDCM_REGISTER_APP_STATE || m.MsgId == QCOM_IMSDCM_DESTROY_INSTANCE) {
        dm_u32 cur = 0;
        QCOM_QMI_TLV tlv;
        dm_u32 instance = 0;
        int found = 0;
        while (QcomQmiTlvNext(m.Tlvs, m.TlvLen, &cur, &tlv)) {
            if (tlv.Type == (m.MsgId == QCOM_IMSDCM_REGISTER_APP_STATE ? 0x11 : 1) && tlv.Len == 4) {
                memcpy(&instance, tlv.Val, 4);
                found = 1;
            }
        }
        if (found && m.MsgId == QCOM_IMSDCM_DESTROY_INSTANCE) {
            for (dm_u8 i = 0; i < 2; ++i) {
                if (s->Bearer[i].ImsPdh && s->Bearer[i].ActiveReq.Instance == instance) {
                    s->Session = i;
                    im_wds_disconnect(s);
                }
            }
        }
        rlen = QcomQmiBegin(rsp, sizeof(rsp), QCOM_QMI_RESPONSE, m.TxnId, m.MsgId);
        rlen = QcomQmiAddResult(rsp, sizeof(rsp), rlen, 0, 0);
        if (found && m.MsgId == QCOM_IMSDCM_REGISTER_APP_STATE)
            rlen = QcomQmiAddTlv(rsp, sizeof(rsp), rlen, 0x10, &instance, 4);
        QcomQmiFinish(rsp, rlen);
        if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
        return;
    }
    if (m.MsgId == QCOM_IMSDCM_LINK_ADDR || m.MsgId == QCOM_IMSDCM_SERVICE_ENABLE) {
        rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0u);
        if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
        return;
    }

    if (m.MsgId == QCOM_IMSDCM_PDP_ACTIVATE) {
        QCOM_IMSDCM_ACTIVATE_REQ areq;
        dm_u16 txn = 0;
        if (!QcomImsDcmParseActivate(item->Data, item->Len, &txn, &areq)) {
            rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0x0030u);
            if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
            return;
        }
        s->Session = (dm_u8)areq.Subscription;
        dm_u8 pdp = s->Session + 1u;
        LONG mask = InterlockedCompareExchange(&s->Registered, 0, 0);
        if (!(mask & (1u << s->Session))) {
            rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0x0030u);
            if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
            return;
        }

        rlen = QcomImsDcmBuildActivateResp(rsp, sizeof(rsp), txn, &areq, pdp);
        if (rlen) im_send_dcm_reply(s, item, rsp, rlen);

        char ip_ascii[64];
        memset(ip_ascii, 0, sizeof(ip_ascii));
        int ok = im_wds_start_ims(s, &areq, ip_ascii, sizeof(ip_ascii));

        s->NextIndTxn = (dm_u16)((s->NextIndTxn % 65535u) + 1u);
        rlen = QcomImsDcmBuildActivateInd(rsp, sizeof(rsp), s->NextIndTxn, &areq, ok ? pdp : 0,
                                          ok ? ip_ascii : NULL, ok ? 0u : 0x000Eu);
        if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
        return;
    }

    if (m.MsgId == QCOM_IMSDCM_PDP_DEACTIVATE || m.MsgId == QCOM_IMSDCM_GET_IP) {
        dm_u8 pdp = 0;
        const dm_u8 *opt10 = NULL;
        dm_u16 opt10_len = 0u;
        dm_u32 cur = 0u;
        QCOM_QMI_TLV tlv;
        while (QcomQmiTlvNext(m.Tlvs, m.TlvLen, &cur, &tlv)) {
            if (tlv.Type == 1 && tlv.Len == 1) pdp = tlv.Val[0];
            if (tlv.Type == 0x10u) { opt10 = tlv.Val; opt10_len = tlv.Len; }
        }
        if (!pdp || pdp > 2 || (opt10 && (opt10_len != 4 ||
            memcmp(opt10, &s->Bearer[pdp-1].ActiveReq.Instance, 4))) ||
            (m.MsgId == QCOM_IMSDCM_GET_IP && !s->Bearer[pdp-1].ImsPdh)) {
            rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0x0030u);
            if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
            return;
        }
        s->Session = pdp - 1;
        if (m.MsgId == QCOM_IMSDCM_PDP_DEACTIVATE) im_wds_disconnect(s);
        rlen = QcomImsDcmBuildPdpResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, pdp, opt10, opt10_len);
        if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
        if (m.MsgId == QCOM_IMSDCM_GET_IP) {
            dm_u8 addr[45];
            const QCOM_IMSDCM_ACTIVATE_REQ *active = &s->Bearer[s->Session].ActiveReq;
            const char *ip = s->Bearer[s->Session].ActiveIp;
            size_t size = strlen(ip);
            if (!size || size > 40) return;
            memcpy(addr, &active->Family, 4);
            addr[4] = (dm_u8)size;
            memcpy(addr + 5, ip, size);
            s->NextIndTxn = (dm_u16)(s->NextIndTxn % 65535u + 1u);
            rlen = QcomQmiBegin(rsp, sizeof(rsp), QCOM_QMI_INDICATION, s->NextIndTxn, m.MsgId);
            rlen = QcomQmiAddTlv(rsp, sizeof(rsp), rlen, 1, &pdp, 1);
            rlen = QcomQmiAddTlv(rsp, sizeof(rsp), rlen, 0x10, addr, (dm_u16)(size + 5));
            rlen = QcomQmiAddTlv(rsp, sizeof(rsp), rlen, 0x11, &active->Instance, 4);
            QcomQmiFinish(rsp, rlen);
            if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
        }
        return;
    }

    rlen = QcomImsDcmBuildSimpleResp(rsp, sizeof(rsp), m.TxnId, m.MsgId, 0x005Eu);
    if (rlen) im_send_dcm_reply(s, item, rsp, rlen);
}

static DWORD WINAPI ims_dcm_thread(LPVOID param) {
    QCOM_IMSDCM_SVC *s = (QCOM_IMSDCM_SVC *)param;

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
        if ((now - last_check) >= 30000u) {
            last_check = now;
            int lost = 0;
            for (dm_u8 i = 0; i < 2; i++) {
                s->Session = i;
                if (s->Bearer[i].ImsPdh && !im_wds_is_connected(s)) {
                    memset(&s->Bearer[i], 0, sizeof(s->Bearer[i]));
                    lost = 1;
                }
            }
            if (lost && !s->Bearer[0].ImsPdh && !s->Bearer[1].ImsPdh) im_publish(s, 0);
        }
        WaitForSingleObject(s->DcmEvent, 250u);
    }

    if (s->Published) im_publish(s, 0);
    for (dm_u8 i = 0; i < 2; i++) {
        s->Session = i;
        im_wds_disconnect(s);
    }
    return 0;
}

int QcomImsDcmSvcStart(QCOM_IMSDCM_SVC *s, HANDLE stop_event) {
    if (!s) return 0;
    memset(s, 0, sizeof(*s));
    s->ModemTxDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (s->ModemTxDev == INVALID_HANDLE_VALUE) return 0;
    s->StopEvent = stop_event;
    s->NextWdsTxn = 100u;
    InitializeCriticalSection(&s->DcmLock);
    InitializeCriticalSection(&s->WdsLock);
    s->DcmEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->WdsEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->Started = 1;
    s->Thread = CreateThread(NULL, 0, ims_dcm_thread, s, 0, NULL);
    return s->Thread != NULL ? 1 : 0;
}

void QcomImsDcmSvcSetRegistered(QCOM_IMSDCM_SVC *s, dm_u32 registered_mask) {
    if (!s || !s->Started) return;
    if (InterlockedExchange(&s->Registered, (LONG)registered_mask) != (LONG)registered_mask)
        SetEvent(s->DcmEvent);
}

void QcomImsDcmSvcDeliverDcm(QCOM_IMSDCM_SVC *s, dm_u32 local_port, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len) {
    if (!s || !s->Started || !data || len == 0u || len > sizeof(s->DcmQ[0].Data)) return;
    EnterCriticalSection(&s->DcmLock);
    dm_u32 next = (s->DcmHead + 1u) % QCOM_IMSDCM_Q_SLOTS;
    if (next != s->DcmTail) {
        QCOM_IMSDCM_QRTR_ITEM *it = &s->DcmQ[s->DcmHead];
        it->LocalPort = local_port;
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
