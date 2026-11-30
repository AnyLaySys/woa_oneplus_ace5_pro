#include <windows.h>
#include <winioctl.h>
#include <string.h>
#include "abi.h"
#include "proto.h"
#include "qtee_svc.h"
#include "../qcom-wwan/wwan_abi.h"

static HANDLE gOut = NULL;

static void puts_raw(const char *s) {
    DWORD wr = 0;
    WriteFile(gOut, s, (DWORD)strlen(s), &wr, NULL);
}

static void put_u64(dm_u64 v) {
    char tmp[32];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    else while (v > 0) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    char rev[32];
    for (int i = 0; i < n; i++) rev[i] = tmp[n - 1 - i];
    rev[n] = '\0';
    puts_raw(rev);
}

static void put_i32(dm_i32 v) {
    if (v < 0) {
        puts_raw("-");
        put_u64((dm_u64)(-(dm_i64)v));
    } else {
        put_u64((dm_u64)v);
    }
}

static void put_hex64(dm_u64 v) {
    static const char hex[] = "0123456789abcdef";
    char buf[20];
    buf[0] = '"'; buf[1] = '0'; buf[2] = 'x';
    int pos = 3;
    int started = 0;
    for (int shift = 60; shift >= 0; shift -= 4) {
        dm_u8 d = (dm_u8)((v >> shift) & 0xFu);
        if (d || started || shift == 0) {
            buf[pos++] = hex[d];
            started = 1;
        }
    }
    buf[pos++] = '"';
    buf[pos] = '\0';
    puts_raw(buf);
}

static void put_json_str(const char *s) {
    puts_raw("\"");
    for (size_t i = 0; s[i]; i++) {
        char c = s[i];
        if (c == '"' || c == '\\') puts_raw("\\");
        char ch[2] = { (c >= 0x20 && c < 0x7F) ? c : ' ', '\0' };
        puts_raw(ch);
    }
    puts_raw("\"");
}

static void print_snapshot(const QCOM_MODEM_SNAPSHOT *s) {
    puts_raw("{\n");
    puts_raw("  \"version\": "); put_u64(s->Version); puts_raw(",\n");
    puts_raw("  \"mpssBooted\": "); put_u64(s->MpssBooted); puts_raw(",\n");
    puts_raw("  \"mpssAlive\": "); put_u64(s->MpssAlive); puts_raw(",\n");
    puts_raw("  \"dsmAssigned\": "); put_u64(s->DsmAssigned); puts_raw(",\n");
    puts_raw("  \"rmtfsAssigned\": "); put_u64(s->RmtfsAssigned); puts_raw(",\n");
    puts_raw("  \"rmtfsPhys\": "); put_hex64(s->RmtfsPhys); puts_raw(",\n");
    puts_raw("  \"rmtfsSize\": "); put_u64(s->RmtfsSize); puts_raw(",\n");
    puts_raw("  \"rmtfsVmCount\": "); put_u64(s->RmtfsVmCount); puts_raw(",\n");
    puts_raw("  \"smemPartitionOff\": "); put_hex64(s->SmemPartitionOff); puts_raw(",\n");
    puts_raw("  \"smemPartitionSize\": "); put_u64(s->SmemPartitionSize); puts_raw(",\n");
    puts_raw("  \"smp2pInValid\": "); put_u64(s->Smp2pInValid); puts_raw(",\n");
    puts_raw("  \"smp2pInEntries\": "); put_u64(s->Smp2pInEntries); puts_raw(",\n");
    puts_raw("  \"smp2pSlaveBits\": "); put_hex64(s->Smp2pSlaveBits); puts_raw(",\n");
    puts_raw("  \"smp2pIpaBits\": "); put_hex64(s->Smp2pIpaBits); puts_raw(",\n");
    puts_raw("  \"glinkVersionReady\": "); put_u64(s->GlinkVersionReady); puts_raw(",\n");
    puts_raw("  \"linkStatus\": "); put_hex64((dm_u32)s->LinkStatus); puts_raw(",\n");
    puts_raw("  \"ipcrtrOpen\": "); put_u64(s->IpcrtrOpen); puts_raw(",\n");
    puts_raw("  \"ipcrtrRcid\": "); put_u64(s->IpcrtrRcid); puts_raw(",\n");
    puts_raw("  \"dsOpen\": "); put_u64(s->DsOpen); puts_raw(",\n");
    puts_raw("  \"dsRcid\": "); put_u64(s->DsRcid); puts_raw(",\n");
    puts_raw("  \"qrtrTxPackets\": "); put_u64(s->QrtrTxPackets); puts_raw(",\n");
    puts_raw("  \"qrtrRxPackets\": "); put_u64(s->QrtrRxPackets); puts_raw(",\n");
    puts_raw("  \"qrtrRxQueued\": "); put_u64(s->QrtrRxQueued); puts_raw(",\n");
    puts_raw("  \"qrtrRxDropped\": "); put_u64(s->QrtrRxDropped); puts_raw(",\n");
    puts_raw("  \"crashReason\": "); put_json_str(s->CrashReason); puts_raw(",\n");
    puts_raw("  \"serverCount\": "); put_u64(s->ServerCount); puts_raw(",\n");
    puts_raw("  \"servers\": [\n");
    for (dm_u32 i = 0; i < s->ServerCount; i++) {
        puts_raw("    {\"service\": "); put_u64(s->Servers[i].Service);
        puts_raw(", \"instance\": "); put_u64(s->Servers[i].Instance);
        puts_raw(", \"node\": "); put_u64(s->Servers[i].Node);
        puts_raw(", \"port\": "); put_u64(s->Servers[i].Port);
        puts_raw(i + 1u < s->ServerCount ? "},\n" : "}\n");
    }
    puts_raw("  ]\n}\n");
}

static void print_boot_reply(const QCOM_MODEM_BOOT_REPLY *b) {
    puts_raw("{\n");
    puts_raw("  \"step\": "); put_u64(b->Step); puts_raw(",\n");
    puts_raw("  \"ntStatus\": "); put_hex64((dm_u32)b->NtStatus); puts_raw(",\n");
    puts_raw("  \"scmRet\": "); put_i32(b->ScmRet); puts_raw(",\n");
    puts_raw("  \"scmRes0\": "); put_hex64(b->ScmRes0); puts_raw(",\n");
    puts_raw("  \"waitqSleeps\": "); put_u64(b->WaitqSleeps); puts_raw(",\n");
    puts_raw("  \"interruptedRetries\": "); put_u64(b->InterruptedRetries); puts_raw(",\n");
    puts_raw("  \"dtbCrc32\": "); put_hex64(b->DtbCrc32); puts_raw(",\n");
    puts_raw("  \"modemCrc32\": "); put_hex64(b->ModemCrc32); puts_raw(",\n");
    puts_raw("  \"dsmAssigned\": "); put_u64(b->DsmAssigned); puts_raw(",\n");
    puts_raw("  \"rmtfsAssigned\": "); put_u64(b->RmtfsAssigned); puts_raw(",\n");
    puts_raw("  \"rmtfsPhys\": "); put_hex64(b->RmtfsPhys); puts_raw(",\n");
    puts_raw("  \"smp2pSlaveBits\": "); put_hex64(b->Smp2pSlaveBits); puts_raw(",\n");
    puts_raw("  \"glinkVersionReady\": "); put_u64(b->GlinkVersionReady); puts_raw("\n}\n");
}

static int find_server(const QCOM_MODEM_SNAPSHOT *s, dm_u32 svc, dm_u32 *node, dm_u32 *port) {
    for (dm_u32 i = 0; i < s->ServerCount; i++) {
        if (s->Servers[i].Service == svc) {
            *node = s->Servers[i].Node;
            *port = s->Servers[i].Port;
            return 1;
        }
    }
    return 0;
}

static int qmi_transact(HANDLE dev, dm_u32 dst_node, dm_u32 dst_port, dm_u16 txn_id, dm_u16 msg_id,
                        const dm_u8 *qmi_req, dm_u32 qmi_len, dm_u8 *resp_out, dm_u32 resp_cap, dm_u32 *resp_len) {
    static dm_u8 tx_pkt[512];
    static QCOM_MODEM_QRTR_RX_REP rx_rep;
    dm_u32 qlen = QcomQrtrPackV1(tx_pkt, sizeof(tx_pkt), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_QMI_CLIENT,
                                 dst_node, dst_port, qmi_req, qmi_len);
    DWORD ret = 0;
    if (!qlen || !DeviceIoControl(dev, QCOM_MODEM_QRTR_TX_IOCTL, tx_pkt, qlen, NULL, 0, &ret, NULL)) {
        return 0;
    }
    int max_tries = (msg_id == QCOM_WDS_START_NET) ? 60 : 10;
    for (int tries = 0; tries < max_tries; tries++) {
        QCOM_MODEM_RX_REQ req = { 250u, QCOM_MODEM_PORT_QMI_CLIENT };
        if (!DeviceIoControl(dev, QCOM_MODEM_QRTR_RX_IOCTL, &req, sizeof(req), &rx_rep, sizeof(rx_rep), &ret, NULL)) {
            continue;
        }
        QCOM_QRTR_PACKET pkt;
        if (!QcomQrtrUnpack(rx_rep.Data, rx_rep.Bytes, &pkt)) continue;
        if (pkt.Type != QCOM_QRTR_TYPE_DATA || pkt.DstPort != QCOM_MODEM_PORT_QMI_CLIENT) continue;
        QCOM_QMI_MSG q;
        if (!QcomQmiDecode(pkt.Payload, pkt.Size, &q)) continue;
        if (q.Flags == QCOM_QMI_RESPONSE && q.TxnId == txn_id && q.MsgId == msg_id) {
            dm_u32 n = pkt.Size < resp_cap ? pkt.Size : resp_cap;
            memcpy(resp_out, pkt.Payload, n);
            *resp_len = n;
            return 1;
        }
    }
    return 0;
}

static void run_set_op_mode(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, dm_u8 target_mode) {
    dm_u8 req[32], resp[256];
    dm_u32 rlen = 0, node = 0, port = 0;
    puts_raw("{\n");
    if (!find_server(snap, QCOM_QMI_SVC_DMS, &node, &port)) {
        puts_raw("  \"dmsFound\": false\n}\n");
        return;
    }
    dm_u32 n = QcomDmsBuildSetOpMode(req, sizeof(req), 100u, target_mode);
    dm_u16 qres = 0xFFFFu, qerr = 0xFFFFu;
    int ok = qmi_transact(dev, node, port, 100u, QCOM_DMS_SET_OP_MODE, req, n, resp, sizeof(resp), &rlen);
    if (ok) {
        QCOM_QMI_MSG q;
        if (QcomQmiDecode(resp, rlen, &q)) {
            dm_u32 cur = 0;
            QCOM_QMI_TLV tlv;
            while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
                if (tlv.Type == 0x02u && tlv.Len == 4u) {
                    qres = (dm_u16)((dm_u16)tlv.Val[0] | ((dm_u16)tlv.Val[1] << 8));
                    qerr = (dm_u16)((dm_u16)tlv.Val[2] | ((dm_u16)tlv.Val[3] << 8));
                }
            }
        }
    }
    puts_raw("  \"dmsFound\": true, \"targetMode\": "); put_u64(target_mode);
    puts_raw(", \"replied\": "); puts_raw(ok ? "true" : "false");
    puts_raw(", \"qmiResult\": "); put_u64(qres);
    puts_raw(", \"qmiError\": "); put_u64(qerr);
    puts_raw("\n}\n");
}

static void run_qmi_probe(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap) {
    dm_u8 req[32], resp[2048];
    dm_u32 rlen = 0, node = 0, port = 0;
    dm_u16 txn = 1u;

    puts_raw("{\n");
    if (find_server(snap, QCOM_QMI_SVC_DMS, &node, &port)) {
        QCOM_DMS_INFO mdl = { 0 }, rev = { 0 }, opm = { 0 };
        dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_MODEL);
        if (qmi_transact(dev, node, port, txn++, QCOM_DMS_GET_MODEL, req, n, resp, sizeof(resp), &rlen)) {
            QcomDmsDecodeStringResp(resp, rlen, QCOM_DMS_GET_MODEL, &mdl);
        }
        n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_REV);
        if (qmi_transact(dev, node, port, txn++, QCOM_DMS_GET_REV, req, n, resp, sizeof(resp), &rlen)) {
            QcomDmsDecodeStringResp(resp, rlen, QCOM_DMS_GET_REV, &rev);
        }
        n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_DMS_GET_OP_MODE);
        if (qmi_transact(dev, node, port, txn++, QCOM_DMS_GET_OP_MODE, req, n, resp, sizeof(resp), &rlen)) {
            QcomDmsDecodeOpModeResp(resp, rlen, &opm);
        }
        puts_raw("  \"dmsFound\": true, \"dmsModel\": "); put_json_str(mdl.Text);
        puts_raw(", \"dmsRev\": "); put_json_str(rev.Text);
        puts_raw(", \"operatingMode\": "); put_u64(opm.OperatingMode); puts_raw(",\n");
    } else {
        puts_raw("  \"dmsFound\": false,\n");
    }

    if (find_server(snap, QCOM_QMI_SVC_UIM, &node, &port)) {
        QCOM_UIM_CARD_STATUS uim = { 0 };
        dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_UIM_GET_CARD_STATUS);
        if (qmi_transact(dev, node, port, txn++, QCOM_UIM_GET_CARD_STATUS, req, n, resp, sizeof(resp), &rlen)) {
            QcomUimDecodeCardStatus(resp, rlen, &uim);
        }
        puts_raw("  \"uimFound\": true, \"simSlots\": "); put_u64(uim.SlotCount);
        puts_raw(", \"slot0State\": "); put_u64(uim.CardState[0]);
        puts_raw(", \"slot0Apps\": "); put_u64(uim.AppCount[0]);
        puts_raw(", \"slot0AppType\": "); put_u64(uim.PrimaryAppType[0]);
        puts_raw(", \"slot1State\": "); put_u64(uim.CardState[1]); puts_raw(",\n");
    } else {
        puts_raw("  \"uimFound\": false,\n");
    }

    if (find_server(snap, QCOM_QMI_SVC_NAS, &node, &port)) {
        QCOM_NAS_SERVING_SYSTEM ss = { 0 };
        QCOM_NAS_SIGNAL_INFO sig = { 0 };
        dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_NAS_GET_SERVING_SYSTEM);
        if (qmi_transact(dev, node, port, txn++, QCOM_NAS_GET_SERVING_SYSTEM, req, n, resp, sizeof(resp), &rlen)) {
            QcomNasDecodeServingSystem(resp, rlen, &ss);
        }
        n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_NAS_GET_SIGNAL_INFO);
        if (qmi_transact(dev, node, port, txn++, QCOM_NAS_GET_SIGNAL_INFO, req, n, resp, sizeof(resp), &rlen)) {
            QcomNasDecodeSignalInfo(resp, rlen, &sig);
        }
        puts_raw("  \"nasFound\": true, \"regState\": "); put_u64(ss.RegState);
        puts_raw(", \"csAttach\": "); put_u64(ss.CsAttach);
        puts_raw(", \"psAttach\": "); put_u64(ss.PsAttach);
        puts_raw(", \"radioIf\": [");
        for (dm_u8 i = 0; i < ss.RadioIfCount; i++) {
            if (i > 0) puts_raw(", ");
            put_u64(ss.RadioIf[i]);
        }
        puts_raw("], \"mcc\": "); put_u64(ss.Mcc);
        puts_raw(", \"mnc\": "); put_u64(ss.Mnc);
        puts_raw(", \"operator\": "); put_json_str(ss.OperatorName);
        puts_raw(", \"hasLte\": "); put_u64(sig.HasLte);
        puts_raw(", \"lteRsrp\": "); put_i32(sig.LteRsrp);
        puts_raw(", \"lteRsrq\": "); put_i32(sig.LteRsrq);
        puts_raw(", \"hasNr5g\": "); put_u64(sig.HasNr5g);
        puts_raw(", \"nr5gRsrp\": "); put_i32(sig.Nr5gRsrp);
        puts_raw(", \"nr5gSnr\": "); put_i32(sig.Nr5gSnr); puts_raw("\n");
    } else {
        puts_raw("  \"nasFound\": false\n");
    }
    puts_raw("}\n");
}

static void put_hex_bytes(const dm_u8 *buf, dm_u32 len) {
    static const char hex[] = "0123456789abcdef";
    puts_raw("\"");
    for (dm_u32 i = 0; i < len; i++) {
        char s[3] = { hex[buf[i] >> 4], hex[buf[i] & 0xFu], '\0' };
        puts_raw(s);
    }
    puts_raw("\"");
}

static void dump_qmi_raw_query(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, const char *label,
                               dm_u32 svc, dm_u16 msg_id, dm_u16 txn) {
    dm_u8 req[32], resp[2048];
    dm_u32 rlen = 0, node = 0, port = 0;
    puts_raw("  "); put_json_str(label); puts_raw(": ");
    if (!find_server(snap, svc, &node, &port)) {
        puts_raw("{\"found\": false}");
        return;
    }
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, msg_id);
    if (!qmi_transact(dev, node, port, txn, msg_id, req, n, resp, sizeof(resp), &rlen)) {
        puts_raw("{\"found\": true, \"replied\": false}");
        return;
    }
    puts_raw("{\"found\": true, \"len\": "); put_u64(rlen);
    puts_raw(", \"hex\": "); put_hex_bytes(resp, rlen < 512u ? rlen : 512u);
    puts_raw("}");
}

static void run_diag_reg(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap) {
    puts_raw("{\n");
    dump_qmi_raw_query(dev, snap, "dmsSerial", QCOM_QMI_SVC_DMS, 0x0025u, 201u); puts_raw(",\n");
    dump_qmi_raw_query(dev, snap, "uimCardStatus", QCOM_QMI_SVC_UIM, QCOM_UIM_GET_CARD_STATUS, 202u); puts_raw(",\n");
    dump_qmi_raw_query(dev, snap, "nasHomeNetwork", QCOM_QMI_SVC_NAS, 0x0043u, 203u); puts_raw(",\n");
    dump_qmi_raw_query(dev, snap, "nasServingSystem", QCOM_QMI_SVC_NAS, QCOM_NAS_GET_SERVING_SYSTEM, 204u); puts_raw(",\n");
    dump_qmi_raw_query(dev, snap, "nasSystemInfo", QCOM_QMI_SVC_NAS, 0x004Du, 205u); puts_raw(",\n");
    dump_qmi_raw_query(dev, snap, "nasSysSelPref", QCOM_QMI_SVC_NAS, 0x0034u, 206u); puts_raw("\n");
    puts_raw("}\n");
}

static void run_provision_sim(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap) {
    dm_u8 req[128], resp[2048];
    dm_u32 rlen = 0, node = 0, port = 0;
    puts_raw("{\n");
    if (!find_server(snap, QCOM_QMI_SVC_UIM, &node, &port)) {
        puts_raw("  \"uimFound\": false\n}\n");
        return;
    }
    dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), 220u, QCOM_UIM_GET_CARD_STATUS);
    if (!qmi_transact(dev, node, port, 220u, QCOM_UIM_GET_CARD_STATUS, req, n, resp, sizeof(resp), &rlen)) {
        puts_raw("  \"cardStatusReplied\": false\n}\n");
        return;
    }
     
    dm_u8 aid[32];
    dm_u8 aid_len = 0;
    dm_u8 app_type = 0, app_state = 0;
    dm_u16 gw_pri = 0xFFFFu;
    QCOM_QMI_MSG q;
    if (QcomQmiDecode(resp, rlen, &q)) {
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
                        app_type = p[0];
                        app_state = p[1];
                        dm_u8 al = p[6];
                        if (al <= sizeof(aid) && p + 7u + al <= end) {
                            aid_len = al;
                            memcpy(aid, p + 7u, al);
                        }
                    }
                }
            }
        }
    }
    puts_raw("  \"gwPriBefore\": "); put_u64(gw_pri);
    puts_raw(", \"appType\": "); put_u64(app_type);
    puts_raw(", \"appState\": "); put_u64(app_state);
    puts_raw(", \"aidLen\": "); put_u64(aid_len);
    puts_raw(", \"aidHex\": "); put_hex_bytes(aid, aid_len);

    if (aid_len > 0) {
        dm_u8 sess_tlv[2] = { 0u  , 1u   };
        dm_u8 app_tlv[2 + 32];
        app_tlv[0] = 1u;  
        app_tlv[1] = aid_len;
        memcpy(app_tlv + 2u, aid, aid_len);
        dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, 221u, 0x0038u);
        pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x01u, sess_tlv, 2u);
        pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, app_tlv, (dm_u16)(2u + aid_len));
        QcomQmiFinish(req, pos);
        int ok = qmi_transact(dev, node, port, 221u, 0x0038u, req, pos, resp, sizeof(resp), &rlen);
        puts_raw(", \"provReplied\": "); puts_raw(ok ? "true" : "false");
        if (ok) {
            puts_raw(", \"provHex\": "); put_hex_bytes(resp, rlen < 128u ? rlen : 128u);
        }
    }
    puts_raw("\n}\n");
}

static void print_smem_dump(const QCOM_MODEM_SMEM_DUMP *d) {
    puts_raw("{\n");
    puts_raw("  \"partitionOff\": "); put_hex64(d->PartitionOff); puts_raw(",\n");
    puts_raw("  \"partitionSize\": "); put_u64(d->PartitionSize); puts_raw(",\n");
    puts_raw("  \"descLen\": "); put_u64(d->DescLen); puts_raw(",\n");
    puts_raw("  \"descHex\": "); put_hex_bytes(d->Desc, d->DescLen < 32u ? d->DescLen : 32u); puts_raw(",\n");
    puts_raw("  \"txLen\": "); put_u64(d->TxLen); puts_raw(",\n");
    puts_raw("  \"txHeadHex\": "); put_hex_bytes(d->TxHead, d->TxLen < 2048u ? d->TxLen : 2048u); puts_raw(",\n");
    puts_raw("  \"rxLen\": "); put_u64(d->RxLen); puts_raw(",\n");
    puts_raw("  \"rxHeadHex\": "); put_hex_bytes(d->RxHead, d->RxLen < 2048u ? d->RxLen : 2048u); puts_raw(",\n");
    puts_raw("  \"smp2pInLen\": "); put_u64(d->Smp2pInLen); puts_raw(",\n");
    puts_raw("  \"smp2pInHex\": "); put_hex_bytes(d->Smp2pIn, d->Smp2pInLen < 128u ? d->Smp2pInLen : 128u); puts_raw(",\n");
    puts_raw("  \"smp2pOutLen\": "); put_u64(d->Smp2pOutLen); puts_raw(",\n");
    puts_raw("  \"smp2pOutHex\": "); put_hex_bytes(d->Smp2pOut, d->Smp2pOutLen < 128u ? d->Smp2pOutLen : 128u); puts_raw("\n}\n");
}

static void put_ipv4(dm_u32 ip) {
    puts_raw("\"");
    put_u64((ip >> 24) & 0xFFu); puts_raw(".");
    put_u64((ip >> 16) & 0xFFu); puts_raw(".");
    put_u64((ip >> 8) & 0xFFu); puts_raw(".");
    put_u64(ip & 0xFFu);
    puts_raw("\"");
}

static int parse_ipv4(const char *s, dm_u32 *out) {
    dm_u32 parts[4] = { 0, 0, 0, 0 };
    int idx = 0;
    int digits = 0;
    for (size_t i = 0; s[i]; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            parts[idx] = parts[idx] * 10u + (dm_u32)(c - '0');
            if (parts[idx] > 255u) return 0;
            digits = 1;
        } else if (c == '.' && digits && idx < 3) {
            idx++;
            digits = 0;
        } else {
            return 0;
        }
    }
    if (idx != 3 || !digits) return 0;
    *out = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return 1;
}

static void print_ipa_status_fields(const QCOM_MODEM_IPA_STATUS *s) {
    puts_raw("  \"started\": "); put_u64(s->Started); puts_raw(",\n");
    puts_raw("  \"dataEnabled\": "); put_u64(s->DataEnabled); puts_raw(",\n");
    puts_raw("  \"step\": "); put_u64(s->Step); puts_raw(",\n");
    puts_raw("  \"ntStatus\": "); put_hex64((dm_u32)s->NtStatus); puts_raw(",\n");
    puts_raw("  \"scmRet\": "); put_i32(s->ScmRet); puts_raw(",\n");
    puts_raw("  \"smmuReady\": "); put_u64(s->SmmuReady); puts_raw(",\n");
    puts_raw("  \"smmuReason\": "); put_u64(s->SmmuReason); puts_raw(",\n");
    puts_raw("  \"smmuS2cr\": "); put_hex64(s->SmmuS2cr); puts_raw(",\n");
    puts_raw("  \"ipaIrqStts\": "); put_hex64(s->IpaIrqStts); puts_raw(",\n");
    puts_raw("  \"ucResp\": "); put_hex64(s->UcRespWord);
    puts_raw(", \"ucEvent\": "); put_hex64(s->UcEventWord);
    puts_raw(", \"ucState\": "); put_hex64(s->UcStateWord);
    puts_raw(", \"ucVer\": "); put_hex64(s->UcVerWord); puts_raw(",\n");
    puts_raw("  \"ip0Vote\": "); put_u64(s->Ip0Vote); puts_raw(",\n");
    puts_raw("  \"gsiStatus\": "); put_hex64(s->GsiStatus); puts_raw(",\n");
    puts_raw("  \"hwFlavor0\": "); put_hex64(s->HwFlavor0); puts_raw(",\n");
    puts_raw("  \"hwParam2\": "); put_hex64(s->HwParam2); puts_raw(",\n");
    puts_raw("  \"hwParam4\": "); put_hex64(s->HwParam4); puts_raw(",\n");
    puts_raw("  \"memOffset\": "); put_hex64(s->MemOffset); puts_raw(",\n");
    puts_raw("  \"memSize\": "); put_hex64(s->MemSize); puts_raw(",\n");
    puts_raw("  \"smem497Phys\": "); put_hex64(s->Smem497Phys); puts_raw(",\n");
    puts_raw("  \"chCmdTx\": "); put_u64(s->ChStateCmdTx);
    puts_raw(", \"chLanRx\": "); put_u64(s->ChStateLanRx);
    puts_raw(", \"chModemTx\": "); put_u64(s->ChStateModemTx);
    puts_raw(", \"chModemRx\": "); put_u64(s->ChStateModemRx); puts_raw(",\n");
    puts_raw("  \"gsiErrorLog\": "); put_hex64(s->GsiErrorLog); puts_raw(",\n");
    puts_raw("  \"txPackets\": "); put_u64(s->TxPackets);
    puts_raw(", \"txCompleted\": "); put_u64(s->TxCompleted);
    puts_raw(", \"rxPackets\": "); put_u64(s->RxPackets);
    puts_raw(", \"rxDropped\": "); put_u64(s->RxDropped);
    puts_raw(", \"rxQueued\": "); put_u64(s->RxQueued);
    puts_raw(", \"lanRxPackets\": "); put_u64(s->LanRxPackets);
}

static int find_remote_server(const QCOM_MODEM_SNAPSHOT *s, dm_u32 svc, dm_u32 *node, dm_u32 *port) {
    for (dm_u32 i = 0; i < s->ServerCount; i++) {
        if (s->Servers[i].Service == svc && s->Servers[i].Node != QCOM_QRTR_LOCAL_NODE) {
            *node = s->Servers[i].Node;
            *port = s->Servers[i].Port;
            return 1;
        }
    }
    return 0;
}

static void run_ipa_start(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap) {
    QCOM_MODEM_IPA_STATUS st;
    DWORD ret = 0;
    memset(&st, 0, sizeof(st));
    DeviceIoControl(dev, QCOM_MODEM_IPA_START_IOCTL, NULL, 0, &st, sizeof(st), &ret, NULL);

    int ipa_found = 0, init_replied = 0;
    dm_u16 qres = 0xFFFFu, qerr = 0xFFFFu;
    dm_u32 node = 0, port = 0;
    dm_u8 req[256], resp[256];
    dm_u32 rlen = 0;

    if (st.Started && !st.DataEnabled && find_remote_server(snap, QCOM_QMI_SVC_IPA, &node, &port)) {
        ipa_found = 1;
        dm_u32 n = QcomIpaBuildInitDriverReq(req, sizeof(req), 300u, st.MemOffset, 0u);
        if (n && qmi_transact(dev, node, port, 300u, QCOM_IPA_QMI_INIT_DRIVER, req, n, resp, sizeof(resp), &rlen)) {
            init_replied = 1;
            QCOM_QMI_MSG q;
            if (QcomQmiDecode(resp, rlen, &q)) {
                dm_u32 cur = 0;
                QCOM_QMI_TLV tlv;
                while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
                    if (tlv.Type == 0x02u && tlv.Len == 4u) {
                        qres = (dm_u16)((dm_u16)tlv.Val[0] | ((dm_u16)tlv.Val[1] << 8));
                        qerr = (dm_u16)((dm_u16)tlv.Val[2] | ((dm_u16)tlv.Val[3] << 8));
                    }
                }
            }
             
            for (int w = 0; w < 40; w++) {
                Sleep(100);
                DeviceIoControl(dev, QCOM_MODEM_IPA_STATUS_IOCTL, NULL, 0, &st, sizeof(st), &ret, NULL);
                if (st.DataEnabled) break;
            }
        }
    }

    puts_raw("{\n");
    print_ipa_status_fields(&st);
    puts_raw(",\n  \"ipaQmiServerFound\": "); puts_raw(ipa_found ? "true" : "false");
    puts_raw(", \"initDriverReplied\": "); puts_raw(init_replied ? "true" : "false");
    puts_raw(", \"initDriverResult\": "); put_u64(qres);
    puts_raw(", \"initDriverError\": "); put_u64(qerr);
    puts_raw("\n}\n");
}

static int wds_query_settings(HANDLE dev, dm_u32 wds_node, dm_u32 wds_port, dm_u16 txn, QCOM_WDS_SETTINGS *out) {
    dm_u8 req[64], resp[1024];
    dm_u32 rlen = 0;
    dm_u32 n = QcomWdsBuildGetSettings(req, sizeof(req), txn);
    if (!n || !qmi_transact(dev, wds_node, wds_port, txn, QCOM_WDS_GET_SETTINGS, req, n, resp, sizeof(resp), &rlen)) {
        return 0;
    }
    return QcomWdsDecodeSettings(resp, rlen, out);
}

static void decode_qmi_result(const dm_u8 *buf, dm_u32 len, dm_u16 *res_out, dm_u16 *err_out) {
    *res_out = 0xFFFFu;
    *err_out = 0xFFFFu;
    QCOM_QMI_MSG q;
    if (!QcomQmiDecode(buf, len, &q)) return;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            *res_out = (dm_u16)((dm_u16)tlv.Val[0] | ((dm_u16)tlv.Val[1] << 8));
            *err_out = (dm_u16)((dm_u16)tlv.Val[2] | ((dm_u16)tlv.Val[3] << 8));
            return;
        }
    }
}

static int run_wds_connect_full(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, const char *apn,
                                QCOM_WDS_SETTINGS *set_out, dm_u32 *aggr_out, int quiet) {
    dm_u8 req[256], resp[1024];
    dm_u32 rlen = 0, dpm_node = 0, dpm_port = 0, wda_node = 0, wda_port = 0, wds_node = 0, wds_port = 0;
    dm_u16 txn = 400u;

    if (set_out) memset(set_out, 0, sizeof(*set_out));
    if (aggr_out) *aggr_out = QCOM_WDA_AGGR_QMAPV5;

    int dpm_found = find_server(snap, QCOM_QMI_SVC_DPM, &dpm_node, &dpm_port);
    int dpm_ok = 0;
    dm_u16 dpm_res = 0xFFFFu, dpm_err = 0xFFFFu;
    dm_u32 used_ep = QCOM_WDA_EP_TYPE_EMBEDDED;
    dm_u32 used_iface = 1u;
    dm_u32 dpm_rx = 2u, dpm_tx = 24u;
    if (dpm_found) {
         
        static const dm_u32 kDpmCands[2][4] = {
            { QCOM_WDA_EP_TYPE_EMBEDDED, 1u,  2u, 24u },
            { QCOM_WDA_EP_TYPE_EMBEDDED, 0u,  2u, 24u }
        };
        for (int d = 0; d < 2; d++) {
            dm_u32 n = QcomDpmBuildOpenPort(req, sizeof(req), txn,
                                            kDpmCands[d][0], kDpmCands[d][1],
                                            kDpmCands[d][2], kDpmCands[d][3]);
            if (n && qmi_transact(dev, dpm_node, dpm_port, txn++, QCOM_DPM_OPEN_PORT, req, n, resp, sizeof(resp), &rlen)) {
                decode_qmi_result(resp, rlen, &dpm_res, &dpm_err);
                dpm_ok = 1;
                used_ep = kDpmCands[d][0];
                used_iface = kDpmCands[d][1];
                dpm_rx = kDpmCands[d][2];
                dpm_tx = kDpmCands[d][3];
                if (dpm_res == 0u || dpm_err == 26u  ) break;
            }
        }
    }

    QCOM_WDA_FORMAT_RESP wda_rsp = { 0 };
    int wda_ok = 0;
    dm_u32 used_aggr = QCOM_WDA_AGGR_QMAPV5;
    dm_u8 wda_get_hex[128], wda_set_hex[128], wds_set_hex[192], wds_stat_hex[64];
    dm_u32 wda_get_len = 0, wda_set_len = 0, wds_set_len = 0, wds_stat_len = 0;
    if (find_server(snap, QCOM_QMI_SVC_WDA, &wda_node, &wda_port)) {
         
        {
            dm_u32 ep_pair[2] = { used_ep, used_iface };
            dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDA_GET_DATA_FORMAT);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, (const dm_u8 *)ep_pair, 8u);
            QcomQmiFinish(req, pos);
            if (qmi_transact(dev, wda_node, wda_port, txn++, QCOM_WDA_GET_DATA_FORMAT, req, pos, resp, sizeof(resp), &rlen)) {
                wda_get_len = rlen < sizeof(wda_get_hex) ? rlen : (dm_u32)sizeof(wda_get_hex);
                memcpy(wda_get_hex, resp, wda_get_len);
            }
        }

        static const dm_u32 kTries[3][2] = {
            { QCOM_WDA_AGGR_QMAPV5, 7168u  },
            { QCOM_WDA_AGGR_QMAPV5, 32768u },
            { QCOM_WDA_AGGR_QMAP,   7168u  }
        };
        for (int a = 0; a < 3; a++) {
            dm_u32 lp = QCOM_WDA_LINK_RAW_IP, ag = kTries[a][0], dmd = 32u, dms = kTries[a][1];
            dm_u32 ep_pair[2] = { used_ep, used_iface };
            dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDA_SET_DATA_FORMAT);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x11u, (const dm_u8 *)&lp, 4u);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x12u, (const dm_u8 *)&ag, 4u);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x13u, (const dm_u8 *)&ag, 4u);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x15u, (const dm_u8 *)&dmd, 4u);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x16u, (const dm_u8 *)&dms, 4u);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x17u, (const dm_u8 *)ep_pair, 8u);
            QcomQmiFinish(req, pos);
            QCOM_WDA_FORMAT_RESP cand = { 0 };
            if (qmi_transact(dev, wda_node, wda_port, txn++, QCOM_WDA_SET_DATA_FORMAT, req, pos, resp, sizeof(resp), &rlen) &&
                QcomWdaDecodeSetDataFormat(resp, rlen, &cand)) {
                wda_ok = 1;
                wda_rsp = cand;
                wda_set_len = rlen < sizeof(wda_set_hex) ? rlen : (dm_u32)sizeof(wda_set_hex);
                memcpy(wda_set_hex, resp, wda_set_len);
                used_aggr = ag;
                if (cand.QmiResult == 0u && cand.UlAggrProto != 0u && cand.DlAggrProto != 0u) {
                    used_aggr = cand.UlAggrProto;
                    break;
                }
            }
        }
    }

    int wds_found = find_server(snap, QCOM_QMI_SVC_WDS, &wds_node, &wds_port);
    int bind_ok = 0, fam_ok = 0, start_ok = 0, set_ok = 0;
    dm_u16 sub_res = 0xFFFFu, sub_err = 0xFFFFu;
    dm_u16 bind_res = 0xFFFFu, bind_err = 0xFFFFu, fam_res = 0xFFFFu, fam_err = 0xFFFFu;
    QCOM_WDS_START_RESP start_rsp = { 0 };
    QCOM_WDS_SETTINGS set = { 0 };

    if (wds_found) {
         
        {
            dm_u32 sub = 0u;  
            dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDS_BIND_SUBSCRIPTION);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x01u, (const dm_u8 *)&sub, 4u);
            QcomQmiFinish(req, pos);
            if (qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_BIND_SUBSCRIPTION, req, pos, resp, sizeof(resp), &rlen)) {
                decode_qmi_result(resp, rlen, &sub_res, &sub_err);
            }
        }

        for (dm_u32 ct = 0u; ct <= 2u; ct++) {
            dm_u32 ep_pair[2] = { used_ep, used_iface };
            dm_u8 mux = 1u;
            dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDS_BIND_MUX_DATA_PORT);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, (const dm_u8 *)ep_pair, 8u);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x11u, &mux, 1u);
            if (ct > 0u) pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x13u, (const dm_u8 *)&ct, 4u);
            QcomQmiFinish(req, pos);
            if (qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_BIND_MUX_DATA_PORT, req, pos, resp, sizeof(resp), &rlen)) {
                bind_ok = 1;
                decode_qmi_result(resp, rlen, &bind_res, &bind_err);
                if (bind_res == 0u) break;
            }
        }

        dm_u8 prof_idx = 1u;
        {
            if (!quiet) puts_raw("/* profiles:");
            for (dm_u8 p = 1u; p <= 4u; p++) {
                dm_u8 pt[2] = { 0u  , p };
                dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, 0x002Bu);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x01u, pt, 2u);
                QcomQmiFinish(req, pos);
                if (qmi_transact(dev, wds_node, wds_port, txn++, 0x002Bu, req, pos, resp, sizeof(resp), &rlen)) {
                    QCOM_QMI_MSG q;
                    if (QcomQmiDecode(resp, rlen, &q)) {
                        dm_u32 cur = 0;
                        QCOM_QMI_TLV tlv;
                        char pname[64] = "";
                        while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
                            if (tlv.Type == 0x14u && tlv.Len > 0) {
                                dm_u32 n = tlv.Len < 63u ? tlv.Len : 63u;
                                memcpy(pname, tlv.Val, n);
                                pname[n] = '\0';
                            }
                        }
                        if (pname[0]) {
                            if (!quiet) { puts_raw(" "); put_u64(p); puts_raw("="); puts_raw(pname); }
                            if (apn && strcmp(pname, apn) == 0) prof_idx = p;
                        }
                    }
                }
            }
            if (!quiet) puts_raw(" */\n");
        }

        dm_u32 n = QcomWdsBuildSetIpFamily(req, sizeof(req), txn, 4u);
        fam_ok = n && qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_SET_IP_FAMILY, req, n, resp, sizeof(resp), &rlen);
        if (fam_ok) decode_qmi_result(resp, rlen, &fam_res, &fam_err);

        {
            dm_u8 fam = 4u;
            dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDS_START_NET);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x31u, &prof_idx, 1u);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x19u, &fam, 1u);
            QcomQmiFinish(req, pos);
            if (qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_START_NET, req, pos, resp, sizeof(resp), &rlen)) {
                start_ok = QcomWdsDecodeStartNet(resp, rlen, &start_rsp);
            }
        }

        {
            dm_u32 sn = QcomQmiBuildEmptyReq(req, sizeof(req), txn, 0x0022u);
            if (sn && qmi_transact(dev, wds_node, wds_port, txn++, 0x0022u, req, sn, resp, sizeof(resp), &rlen)) {
                wds_stat_len = rlen < sizeof(wds_stat_hex) ? rlen : (dm_u32)sizeof(wds_stat_hex);
                memcpy(wds_stat_hex, resp, wds_stat_len);
            }
            dm_u32 qn = QcomWdsBuildGetSettings(req, sizeof(req), txn);
            if (qn && qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_GET_SETTINGS, req, qn, resp, sizeof(resp), &rlen)) {
                wds_set_len = rlen < sizeof(wds_set_hex) ? rlen : (dm_u32)sizeof(wds_set_hex);
                memcpy(wds_set_hex, resp, wds_set_len);
                set_ok = QcomWdsDecodeSettings(resp, rlen, &set);
            }
        }
    }

    if (set_out) *set_out = set;
    if (aggr_out) *aggr_out = used_aggr;

    if (quiet) {
        return (set_ok && set.HasIpv4) ? 1 : 0;
    }

    puts_raw("{\n");
    puts_raw("  \"apn\": "); put_json_str(apn);
    puts_raw(", \"dpmFound\": "); puts_raw(dpm_found ? "true" : "false");
    puts_raw(", \"dpmReplied\": "); puts_raw(dpm_ok ? "true" : "false");
    puts_raw(", \"dpmResult\": "); put_u64(dpm_res);
    puts_raw(", \"dpmError\": "); put_u64(dpm_err);
    puts_raw(", \"usedEp\": "); put_u64(used_ep);
    puts_raw(", \"usedIfaceId\": "); put_u64(used_iface);
    puts_raw(", \"dpmRx\": "); put_u64(dpm_rx);
    puts_raw(", \"dpmTx\": "); put_u64(dpm_tx); puts_raw(",\n");
    puts_raw("  \"wdaGetHex\": "); put_hex_bytes(wda_get_hex, wda_get_len);
    puts_raw(", \"wdaSetHex\": "); put_hex_bytes(wda_set_hex, wda_set_len); puts_raw(",\n");
    puts_raw("  \"wdaReplied\": "); puts_raw(wda_ok ? "true" : "false");
    puts_raw(", \"wdaResult\": "); put_u64(wda_rsp.QmiResult);
    puts_raw(", \"wdaError\": "); put_u64(wda_rsp.QmiError);
    puts_raw(", \"usedAggrProto\": "); put_u64(used_aggr);
    puts_raw(", \"wdaLink\": "); put_u64(wda_rsp.LinkProtocol);
    puts_raw(", \"wdaUlAggr\": "); put_u64(wda_rsp.UlAggrProto);
    puts_raw(", \"wdaDlAggr\": "); put_u64(wda_rsp.DlAggrProto);
    puts_raw(", \"wdaDlMaxSize\": "); put_u64(wda_rsp.DlMaxSize); puts_raw(",\n");
    puts_raw("  \"wdsFound\": "); puts_raw(wds_found ? "true" : "false");
    puts_raw(", \"bindSubResult\": "); put_u64(sub_res);
    puts_raw(", \"bindSubError\": "); put_u64(sub_err);
    puts_raw(", \"bindMuxReplied\": "); puts_raw(bind_ok ? "true" : "false");
    puts_raw(", \"bindMuxResult\": "); put_u64(bind_res);
    puts_raw(", \"bindMuxError\": "); put_u64(bind_err);
    puts_raw(", \"setIpFamilyReplied\": "); puts_raw(fam_ok ? "true" : "false");
    puts_raw(", \"setIpFamilyResult\": "); put_u64(fam_res);
    puts_raw(", \"setIpFamilyError\": "); put_u64(fam_err); puts_raw(",\n");
    puts_raw("  \"startReplied\": "); puts_raw(start_ok ? "true" : "false");
    puts_raw(", \"startResult\": "); put_u64(start_rsp.QmiResult);
    puts_raw(", \"startError\": "); put_u64(start_rsp.QmiError);
    puts_raw(", \"packetDataHandle\": "); put_hex64(start_rsp.PacketDataHandle);
    puts_raw(", \"callEndReason\": "); put_u64(start_rsp.CallEndReason);
    puts_raw(", \"verboseType\": "); put_u64(start_rsp.VerboseType);
    puts_raw(", \"verboseReason\": "); put_u64(start_rsp.VerboseReason); puts_raw(",\n");
    puts_raw("  \"settingsReplied\": "); puts_raw(set_ok ? "true" : "false");
    puts_raw(", \"wdsStatHex\": "); put_hex_bytes(wds_stat_hex, wds_stat_len);
    puts_raw(", \"wdsSetHex\": "); put_hex_bytes(wds_set_hex, wds_set_len);
    puts_raw(", \"hasIpv4\": "); put_u64(set.HasIpv4);
    puts_raw(", \"ipv4\": "); put_ipv4(set.Ipv4Addr);
    puts_raw(", \"subnetMask\": "); put_ipv4(set.SubnetMask);
    puts_raw(", \"gateway\": "); put_ipv4(set.Gateway);
    puts_raw(", \"dns1\": "); put_ipv4(set.Dns1);
    puts_raw(", \"dns2\": "); put_ipv4(set.Dns2);
    puts_raw(", \"mtu\": "); put_u64(set.Mtu);
    puts_raw("\n}\n");
    return (set_ok && set.HasIpv4) ? 1 : 0;
}

static int run_wds_connect_ex(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, const char *apn,
                              dm_u32 *ipv4_out, dm_u32 *aggr_out) {
    QCOM_WDS_SETTINGS set = { 0 };
    int ok = run_wds_connect_full(dev, snap, apn, &set, aggr_out, 0);
    if (ipv4_out && set.HasIpv4) *ipv4_out = set.Ipv4Addr;
    return ok;
}

static void run_wds_connect(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, const char *apn) {
    (void)run_wds_connect_ex(dev, snap, apn, NULL, NULL);
}

static void run_net_status(void) {
    HANDLE wwan = CreateFileW(QCOM_WWAN_USER_PATH_W, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (wwan == INVALID_HANDLE_VALUE) {
        puts_raw("{\"wwanOpen\": false, \"win32Error\": "); put_u64(GetLastError()); puts_raw("}\n");
        return;
    }
    QCOM_WWAN_STATS st;
    memset(&st, 0, sizeof(st));
    DWORD got = 0;
    BOOL ok = DeviceIoControl(wwan, QCOM_WWAN_GET_STATS_IOCTL, NULL, 0, &st, sizeof(st), &got, NULL);
    CloseHandle(wwan);
    puts_raw("{\n  \"wwanOpen\": true, \"ioctlOk\": "); puts_raw(ok ? "true" : "false");
    puts_raw(", \"linkUp\": "); put_u64(st.LinkUp);
    puts_raw(", \"modemConnected\": "); put_u64(st.ModemConnected);
    puts_raw(", \"ipv4\": "); put_ipv4(st.Ipv4HostOrder);
    puts_raw(", \"synthGateway\": "); put_ipv4(st.GwHostOrder);
    puts_raw(", \"mtu\": "); put_u64(st.Mtu);
    puts_raw(", \"muxId\": "); put_u64(st.MuxId);
    puts_raw(", \"aggrProto\": "); put_u64(st.AggrProto);
    puts_raw(",\n  \"txEthFrames\": "); put_u64(st.TxEthFrames);
    puts_raw(", \"txIpv4Sent\": "); put_u64(st.TxIpv4Sent);
    puts_raw(", \"txArpReplies\": "); put_u64(st.TxArpReplies);
    puts_raw(", \"txDropped\": "); put_u64(st.TxDropped);
    puts_raw(", \"rxQmapBatches\": "); put_u64(st.RxQmapBatches);
    puts_raw(", \"rxIpv4Delivered\": "); put_u64(st.RxIpv4Delivered);
    puts_raw(", \"rxDropped\": "); put_u64(st.RxDropped);
    puts_raw(", \"lastModemStatus\": "); put_hex64((dm_u32)st.LastModemStatus);
    puts_raw(",\n  \"serviceAttached\": "); put_u64(st.ServiceAttached);
    puts_raw(", \"adapterCount\": "); put_u64(st.AdapterCount);
    puts_raw(", \"mbimCmdRx\": "); put_u64(st.MbimCmdRx);
    puts_raw(", \"mbimRspTx\": "); put_u64(st.MbimRspTx);
    puts_raw(", \"mbimFallback\": "); put_u64(st.MbimFallback);
    puts_raw("\n}\n");
}

static void run_net_down(void) {
    HANDLE wwan = CreateFileW(QCOM_WWAN_USER_PATH_W, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (wwan == INVALID_HANDLE_VALUE) {
        puts_raw("{\"wwanOpen\": false, \"win32Error\": "); put_u64(GetLastError()); puts_raw("}\n");
        return;
    }
    QCOM_WWAN_LINK_CFG cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.Size = sizeof(cfg);
    cfg.LinkUp = 0u;
    DWORD got = 0;
    BOOL ok = DeviceIoControl(wwan, QCOM_WWAN_SET_LINK_IOCTL, &cfg, sizeof(cfg), NULL, 0, &got, NULL);
    CloseHandle(wwan);
    puts_raw("{\"wwanOpen\": true, \"linkDownOk\": "); puts_raw(ok ? "true" : "false"); puts_raw("}\n");
}

static void run_net_up(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, const char *apn) {
    dm_u8 req[256], resp[1024];
    dm_u32 rlen = 0, node = 0, port = 0;

    if (find_server(snap, QCOM_QMI_SVC_DMS, &node, &port)) {
        dm_u32 n = QcomDmsBuildSetOpMode(req, sizeof(req), 801u, 0u);
        (void)qmi_transact(dev, node, port, 801u, QCOM_DMS_SET_OP_MODE, req, n, resp, sizeof(resp), &rlen);
    }

    if (find_server(snap, QCOM_QMI_SVC_UIM, &node, &port)) {
        dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), 802u, QCOM_UIM_GET_CARD_STATUS);
        if (qmi_transact(dev, node, port, 802u, QCOM_UIM_GET_CARD_STATUS, req, n, resp, sizeof(resp), &rlen)) {
            QCOM_QMI_MSG q;
            if (QcomQmiDecode(resp, rlen, &q)) {
                dm_u32 cur = 0; QCOM_QMI_TLV tlv;
                while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
                    if (tlv.Type == 0x10u && tlv.Len >= 22u) {
                        dm_u16 gw_pri = (dm_u16)(tlv.Val[0] | ((dm_u16)tlv.Val[1] << 8));
                        const dm_u8 *p = tlv.Val + 9u;
                        const dm_u8 *end = tlv.Val + tlv.Len;
                        if (gw_pri == 0xFFFFu && p + 6u <= end && p[5] >= 1u) {
                            p += 6u;
                            if (p + 7u <= end) {
                                dm_u8 alen = p[6];
                                if (alen > 0u && alen <= 32u && p + 7u + alen <= end) {
                                    dm_u8 p_sess[2] = { 0u, 1u };
                                    dm_u8 p_app[36];
                                    p_app[0] = 1u; p_app[1] = alen;
                                    memcpy(p_app + 2u, p + 7u, alen);
                                    dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, 803u, 0x0038u);
                                    pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x01u, p_sess, 2u);
                                    pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, p_app, (dm_u16)(2u + alen));
                                    QcomQmiFinish(req, pos);
                                    (void)qmi_transact(dev, node, port, 803u, 0x0038u, req, pos, resp, sizeof(resp), &rlen);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    QCOM_NAS_SERVING_SYSTEM ss = { 0 };
    if (find_server(snap, QCOM_QMI_SVC_NAS, &node, &port)) {
        for (int w = 0; w < 30; w++) {
            dm_u16 txn = (dm_u16)(810u + w);
            dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_NAS_GET_SERVING_SYSTEM);
            if (qmi_transact(dev, node, port, txn, QCOM_NAS_GET_SERVING_SYSTEM, req, n, resp, sizeof(resp), &rlen)) {
                QcomNasDecodeServingSystem(resp, rlen, &ss);
                if (ss.RegState == 1u && ss.PsAttach == 1u) break;
            }
            Sleep(500);
        }
    }

    QCOM_WDS_SETTINGS set = { 0 };
    dm_u32 aggr = QCOM_WDA_AGGR_QMAPV5;
    int dial_ok = run_wds_connect_full(dev, snap, apn, &set, &aggr, 1);

    dm_u32 mask = 0u, synth_gw = 0u;
    dm_u8 prefix = 0u;
    int wwan_open = 0, wwan_ok = 0;
    DWORD wwan_err = 0u;
    if (dial_ok && set.HasIpv4) {
        QcomWwanComputeSubnet(set.Ipv4Addr, &mask, &synth_gw, &prefix);
        HANDLE wwan = CreateFileW(QCOM_WWAN_USER_PATH_W, GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (wwan != INVALID_HANDLE_VALUE) {
            wwan_open = 1;
            QCOM_WWAN_LINK_CFG cfg;
            memset(&cfg, 0, sizeof(cfg));
            cfg.Size = sizeof(cfg);
            cfg.LinkUp = 1u;
            cfg.Ipv4HostOrder = set.Ipv4Addr;
            cfg.GwHostOrder = synth_gw;
            cfg.Mtu = (set.Mtu >= 576u && set.Mtu <= 1500u) ? set.Mtu : 1500u;
            cfg.MuxId = 1u;
            cfg.AggrProto = aggr;
            DWORD got = 0;
            wwan_ok = DeviceIoControl(wwan, QCOM_WWAN_SET_LINK_IOCTL, &cfg, sizeof(cfg), NULL, 0, &got, NULL) ? 1 : 0;
            if (!wwan_ok) wwan_err = GetLastError();
            CloseHandle(wwan);
        } else {
            wwan_err = GetLastError();
        }
    }

    puts_raw("{\n");
    puts_raw("  \"apn\": "); put_json_str(apn);
    puts_raw(", \"regState\": "); put_u64(ss.RegState);
    puts_raw(", \"psAttach\": "); put_u64(ss.PsAttach);
    puts_raw(", \"mcc\": "); put_u64(ss.Mcc);
    puts_raw(", \"mnc\": "); put_u64(ss.Mnc);
    puts_raw(", \"dialOk\": "); puts_raw(dial_ok ? "true" : "false");
    puts_raw(", \"aggrProto\": "); put_u64(aggr);
    puts_raw(",\n  \"ipv4\": "); put_ipv4(set.Ipv4Addr);
    puts_raw(", \"subnetMask\": "); put_ipv4(mask);
    puts_raw(", \"prefix\": "); put_u64(prefix);
    puts_raw(", \"synthGateway\": "); put_ipv4(synth_gw);
    puts_raw(", \"dns1\": "); put_ipv4(set.Dns1);
    puts_raw(", \"dns2\": "); put_ipv4(set.Dns2);
    puts_raw(", \"mtu\": "); put_u64(set.Mtu ? set.Mtu : 1500u);
    puts_raw(",\n  \"wwanOpen\": "); puts_raw(wwan_open ? "true" : "false");
    puts_raw(", \"wwanLinkUp\": "); puts_raw(wwan_ok ? "true" : "false");
    puts_raw(", \"wwanError\": "); put_u64(wwan_err);
    puts_raw("\n}\n");
}

static void run_ipa_ping_ex(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, const char *dst_str,
                            dm_u32 known_src_ip, dm_u32 aggr_proto) {
    dm_u32 dst_ip = (223u << 24) | (5u << 16) | (5u << 8) | 5u;
    (void)parse_ipv4(dst_str, &dst_ip);

    dm_u32 wds_node = 0, wds_port = 0;
    QCOM_WDS_SETTINGS set = { 0 };
    int has_src = 0;
    if (known_src_ip != 0u) {
        set.Ipv4Addr = known_src_ip;
        set.HasIpv4 = 1u;
        has_src = 1;
    } else if (find_server(snap, QCOM_QMI_SVC_WDS, &wds_node, &wds_port)) {
         
        dm_u8 req[64], resp[256];
        dm_u32 rlen = 0;
        dm_u32 sub = 0u;
        dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, 497u, QCOM_WDS_BIND_SUBSCRIPTION);
        pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x01u, (const dm_u8 *)&sub, 4u);
        QcomQmiFinish(req, pos);
        (void)qmi_transact(dev, wds_node, wds_port, 497u, QCOM_WDS_BIND_SUBSCRIPTION, req, pos, resp, sizeof(resp), &rlen);

        dm_u32 n = QcomWdsBuildBindMux(req, sizeof(req), 498u, 1u, 1u);
        (void)qmi_transact(dev, wds_node, wds_port, 498u, QCOM_WDS_BIND_MUX_DATA_PORT, req, n, resp, sizeof(resp), &rlen);

        n = QcomWdsBuildSetIpFamily(req, sizeof(req), 499u, 4u);
        (void)qmi_transact(dev, wds_node, wds_port, 499u, QCOM_WDS_SET_IP_FAMILY, req, n, resp, sizeof(resp), &rlen);

        has_src = wds_query_settings(dev, wds_node, wds_port, 500u, &set) && set.HasIpv4;
    }

    puts_raw("{\n");
    puts_raw("  \"srcIp\": "); put_ipv4(set.Ipv4Addr);
    puts_raw(", \"dstIp\": "); put_ipv4(dst_ip);
    puts_raw(", \"aggrProto\": "); put_u64(aggr_proto);
    puts_raw(", \"hasSrcIp\": "); puts_raw(has_src ? "true" : "false"); puts_raw(",\n");

    if (!has_src) {
        puts_raw("  \"error\": \"no active WDS IPv4 address (run --wds-connect first)\"\n}\n");
        return;
    }

    static QCOM_MODEM_IPA_RX_REP rx_rep;
    dm_u8 ip_buf[128], qmap_buf[160], first_rx[64];
    dm_u32 first_rx_len = 0;
    dm_u32 sent = 0, replies = 0, raw_rx_frames = 0, qmap_subframes = 0;
    dm_u8 last_ttl = 0;
    dm_u32 last_reply_src = 0;
    dm_u16 last_seq = 0;

    for (dm_u16 seq = 1u; seq <= 4u; seq++) {
        dm_u32 ip_len = QcomBuildIpv4IcmpEcho(ip_buf, sizeof(ip_buf), set.Ipv4Addr, dst_ip, 0xDA15u, seq, 32u);
        dm_u32 qlen = (aggr_proto == QCOM_WDA_AGGR_QMAP)
            ? QcomQmapV1Pack(qmap_buf, sizeof(qmap_buf), 1u, ip_buf, ip_len)
            : QcomQmapV5Pack(qmap_buf, sizeof(qmap_buf), 1u, ip_buf, ip_len);
        DWORD wr = 0;
        if (qlen && DeviceIoControl(dev, QCOM_MODEM_IPA_TX_IOCTL, qmap_buf, qlen, NULL, 0, &wr, NULL)) {
            sent++;
        }
         
        for (int tries = 0; tries < 6; tries++) {
            QCOM_MODEM_RX_REQ rreq = { 250u, 0u };
            DWORD got = 0;
            if (!DeviceIoControl(dev, QCOM_MODEM_IPA_RX_IOCTL, &rreq, sizeof(rreq), &rx_rep, sizeof(rx_rep), &got, NULL)) {
                continue;
            }
            raw_rx_frames++;
            if (first_rx_len == 0u && rx_rep.Bytes > 0u) {
                first_rx_len = rx_rep.Bytes < sizeof(first_rx) ? rx_rep.Bytes : (dm_u32)sizeof(first_rx);
                memcpy(first_rx, rx_rep.Data, first_rx_len);
            }
            dm_u32 cur = 0;
            QCOM_QMAP_FRAME f;
            int matched = 0;
            while (QcomQmapNextFrame(rx_rep.Data, rx_rep.Bytes, &cur, &f)) {
                qmap_subframes++;
                if (f.IsCmd || f.PayloadLen < 28u) continue;
                dm_u32 rsrc = 0, rdst = 0;
                dm_u8 ttl = 0;
                dm_u16 rid = 0, rseq = 0;
                if (QcomParseIpv4IcmpReply(rx_rep.Data + f.PayloadOff, f.PayloadLen, &rsrc, &rdst, &ttl, &rid, &rseq) &&
                    rid == 0xDA15u) {
                    replies++;
                    last_ttl = ttl;
                    last_reply_src = rsrc;
                    last_seq = rseq;
                    matched = 1;
                }
            }
            if (matched) break;
        }
    }

    QCOM_MODEM_IPA_STATUS st;
    DWORD sret = 0;
    memset(&st, 0, sizeof(st));
    DeviceIoControl(dev, QCOM_MODEM_IPA_STATUS_IOCTL, NULL, 0, &st, sizeof(st), &sret, NULL);

    puts_raw("  \"sent\": "); put_u64(sent);
    puts_raw(", \"replies\": "); put_u64(replies);
    puts_raw(", \"lastReplyFrom\": "); put_ipv4(last_reply_src);
    puts_raw(", \"lastSeq\": "); put_u64(last_seq);
    puts_raw(", \"lastTtl\": "); put_u64(last_ttl);
    puts_raw(", \"rawRxFrames\": "); put_u64(raw_rx_frames);
    puts_raw(", \"qmapSubframes\": "); put_u64(qmap_subframes);
    puts_raw(", \"firstRxHex\": "); put_hex_bytes(first_rx, first_rx_len); puts_raw(",\n");
    print_ipa_status_fields(&st);
    puts_raw("\n}\n");
}

static void run_ipa_ping(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, const char *dst_str) {
    run_ipa_ping_ex(dev, snap, dst_str, 0u, QCOM_WDA_AGGR_QMAPV5);
}

static void run_fast_test(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap, const char *apn) {
    puts_raw("=== FAST_TEST ONLINE ===\n");
    run_set_op_mode(dev, snap, 0u);
    puts_raw("=== FAST_TEST PROV ===\n");
    run_provision_sim(dev, snap);

    dm_u32 nas_node = 0, nas_port = 0;
    QCOM_NAS_SERVING_SYSTEM ss = { 0 };
    if (find_server(snap, QCOM_QMI_SVC_NAS, &nas_node, &nas_port)) {
        dm_u8 req[32], resp[1024];
        dm_u32 rlen = 0;
        for (int w = 0; w < 24; w++) {
            Sleep(500);
            dm_u16 txn = (dm_u16)(600u + w);
            dm_u32 n = QcomQmiBuildEmptyReq(req, sizeof(req), txn, QCOM_NAS_GET_SERVING_SYSTEM);
            if (qmi_transact(dev, nas_node, nas_port, txn, QCOM_NAS_GET_SERVING_SYSTEM, req, n, resp, sizeof(resp), &rlen)) {
                QcomNasDecodeServingSystem(resp, rlen, &ss);
                if (ss.RegState == 1u && ss.PsAttach == 1u) break;
            }
        }
    }
    puts_raw("=== FAST_TEST NAS ===\n");
    puts_raw("{\"regState\": "); put_u64(ss.RegState);
    puts_raw(", \"psAttach\": "); put_u64(ss.PsAttach);
    puts_raw(", \"mcc\": "); put_u64(ss.Mcc);
    puts_raw(", \"mnc\": "); put_u64(ss.Mnc); puts_raw("}\n");

    puts_raw("=== FAST_TEST WDS ===\n");
    dm_u32 ipv4 = 0, aggr = QCOM_WDA_AGGR_QMAPV5;
    if (run_wds_connect_ex(dev, snap, apn, &ipv4, &aggr)) {
        puts_raw("=== FAST_TEST PING ===\n");
        run_ipa_ping_ex(dev, snap, "223.5.5.5", ipv4, aggr);
    }
}

static void run_wda_scan(HANDLE dev, const QCOM_MODEM_SNAPSHOT *snap) {
    dm_u8 req[256], resp[1024];
    dm_u32 rlen = 0, wda_node = 0, wda_port = 0, wds_node = 0, wds_port = 0;
    dm_u16 txn = 700u;

    puts_raw("{\n  \"wdaGetSamples\": [\n");
    int first_s = 1;
    dm_u32 hit_ep = 0, hit_iface = 0;
    int have_hit = 0;
    if (find_server(snap, QCOM_QMI_SVC_WDA, &wda_node, &wda_port)) {
        static const dm_u32 kEps[6] = { 5u, 4u, 3u, 2u, 1u, 0u };
        for (int e = 0; e < 6; e++) {
            for (dm_u32 iface = 0u; iface < 32u; iface++) {
                dm_u32 ep_pair[2] = { kEps[e], iface };
                dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDA_GET_DATA_FORMAT);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, (const dm_u8 *)ep_pair, 8u);
                QcomQmiFinish(req, pos);
                if (qmi_transact(dev, wda_node, wda_port, txn++, QCOM_WDA_GET_DATA_FORMAT, req, pos, resp, sizeof(resp), &rlen)) {
                    dm_u16 qres = 0xFFFFu, qerr = 0xFFFFu;
                    decode_qmi_result(resp, rlen, &qres, &qerr);
                    if (qres == 0u || iface == 0u || iface == 1u || iface == 8u || (qerr != 48u && qerr != 3u)) {
                        if (!first_s) puts_raw(",\n");
                        first_s = 0;
                        puts_raw("    {\"ep\": "); put_u64(kEps[e]);
                        puts_raw(", \"iface\": "); put_u64(iface);
                        puts_raw(", \"res\": "); put_u64(qres);
                        puts_raw(", \"err\": "); put_u64(qerr);
                        if (qres == 0u) {
                            puts_raw(", \"hex\": "); put_hex_bytes(resp, rlen < 160u ? rlen : 160u);
                        }
                        puts_raw("}");
                        if (qres == 0u && !have_hit) {
                            have_hit = 1;
                            hit_ep = kEps[e];
                            hit_iface = iface;
                        }
                    }
                }
            }
        }
    }
    puts_raw("\n  ],\n  \"bindMuxHits\": [\n");
    int first_b = 1;
    dm_u32 mux_ep = hit_ep, mux_iface = hit_iface, mux_ct = 0;
    int have_mux = 0;
    if (find_server(snap, QCOM_QMI_SVC_WDS, &wds_node, &wds_port)) {
         
        {
            dm_u32 sub = 0u;  
            dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDS_BIND_SUBSCRIPTION);
            pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x01u, (const dm_u8 *)&sub, 4u);
            QcomQmiFinish(req, pos);
            (void)qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_BIND_SUBSCRIPTION, req, pos, resp, sizeof(resp), &rlen);
        }
        static const dm_u32 kEpsB[3] = { 5u, 4u, 3u };
        for (int e = 0; e < 3 && !have_mux; e++) {
            for (dm_u32 iface = 0u; iface < 16u && !have_mux; iface++) {
                for (dm_u32 ct = 0u; ct <= 2u; ct++) {
                    dm_u32 ep_pair[2] = { kEpsB[e], iface };
                    dm_u8 mux = 1u;
                    dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDS_BIND_MUX_DATA_PORT);
                    pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, (const dm_u8 *)ep_pair, 8u);
                    pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x11u, &mux, 1u);
                    if (ct > 0u) pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x13u, (const dm_u8 *)&ct, 4u);
                    QcomQmiFinish(req, pos);
                    if (qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_BIND_MUX_DATA_PORT, req, pos, resp, sizeof(resp), &rlen)) {
                        dm_u16 qres = 0xFFFFu, qerr = 0xFFFFu;
                        decode_qmi_result(resp, rlen, &qres, &qerr);
                        if (qres == 0u || (iface <= 1u && ct <= 1u)) {
                            if (!first_b) puts_raw(",\n");
                            first_b = 0;
                            puts_raw("    {\"ep\": "); put_u64(kEpsB[e]);
                            puts_raw(", \"iface\": "); put_u64(iface);
                            puts_raw(", \"ct\": "); put_u64(ct);
                            puts_raw(", \"res\": "); put_u64(qres);
                            puts_raw(", \"err\": "); put_u64(qerr); puts_raw("}");
                        }
                        if (qres == 0u) {
                            have_mux = 1;
                            mux_ep = kEpsB[e];
                            mux_iface = iface;
                            mux_ct = ct;
                            break;
                        }
                    }
                }
            }
        }
    }
    puts_raw("\n  ]");

    if (have_hit || have_mux) {
        dm_u32 ep = have_mux ? mux_ep : hit_ep;
        dm_u32 iface = have_mux ? mux_iface : hit_iface;
        puts_raw(",\n  \"autoDialEp\": "); put_u64(ep);
        puts_raw(", \"autoDialIface\": "); put_u64(iface);
        puts_raw(", \"autoDialCt\": "); put_u64(mux_ct);
        dm_u32 aggr = QCOM_WDA_AGGR_QMAPV5;
        if (wda_port) {
            dm_u32 ep_pair[2] = { ep, iface };
            dm_u8 qos = 0u;
            dm_u32 lp = QCOM_WDA_LINK_RAW_IP, dmd = 16u, dms = 7168u;
            static const dm_u32 kAg[2] = { QCOM_WDA_AGGR_QMAPV5, QCOM_WDA_AGGR_QMAP };
            for (int a = 0; a < 2; a++) {
                dm_u32 ag = kAg[a];
                dm_u32 pos = QcomQmiBegin(req, sizeof(req), QCOM_QMI_REQUEST, txn, QCOM_WDA_SET_DATA_FORMAT);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x10u, &qos, 1u);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x11u, (const dm_u8 *)&lp, 4u);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x12u, (const dm_u8 *)&ag, 4u);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x13u, (const dm_u8 *)&ag, 4u);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x15u, (const dm_u8 *)&dmd, 4u);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x16u, (const dm_u8 *)&dms, 4u);
                pos = QcomQmiAddTlv(req, sizeof(req), pos, 0x17u, (const dm_u8 *)ep_pair, 8u);
                QcomQmiFinish(req, pos);
                if (qmi_transact(dev, wda_node, wda_port, txn++, QCOM_WDA_SET_DATA_FORMAT, req, pos, resp, sizeof(resp), &rlen)) {
                    QCOM_WDA_FORMAT_RESP wr = { 0 };
                    if (QcomWdaDecodeSetDataFormat(resp, rlen, &wr) && wr.QmiResult == 0u) {
                        aggr = wr.UlAggrProto ? wr.UlAggrProto : ag;
                        puts_raw(", \"autoWdaOk\": true, \"autoWdaAggr\": "); put_u64(aggr);
                        break;
                    }
                }
            }
        }
        if (wds_port) {
            dm_u32 n = QcomWdsBuildSetIpFamily(req, sizeof(req), txn, 4u);
            (void)qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_SET_IP_FAMILY, req, n, resp, sizeof(resp), &rlen);
            n = QcomWdsBuildStartNet(req, sizeof(req), txn, "ctnet", 0u);
            QCOM_WDS_START_RESP sr = { 0 };
            if (n && qmi_transact(dev, wds_node, wds_port, txn++, QCOM_WDS_START_NET, req, n, resp, sizeof(resp), &rlen) &&
                QcomWdsDecodeStartNet(resp, rlen, &sr)) {
                puts_raw(", \"autoStartRes\": "); put_u64(sr.QmiResult);
                puts_raw(", \"autoStartErr\": "); put_u64(sr.QmiError);
                puts_raw(", \"autoPdh\": "); put_hex64(sr.PacketDataHandle);
                if (sr.QmiResult == 0u) {
                    QCOM_WDS_SETTINGS ws = { 0 };
                    if (wds_query_settings(dev, wds_node, wds_port, txn++, &ws) && ws.HasIpv4) {
                        puts_raw(", \"autoIpv4\": "); put_ipv4(ws.Ipv4Addr);
                        puts_raw(", \"autoGw\": "); put_ipv4(ws.Gateway);
                        puts_raw(", \"autoDns1\": "); put_ipv4(ws.Dns1);
                        puts_raw(", \"autoMtu\": "); put_u64(ws.Mtu);
                        puts_raw("\n}\n=== AUTO PING 223.5.5.5 ===\n");
                        run_ipa_ping_ex(dev, snap, "223.5.5.5", ws.Ipv4Addr, aggr);
                        return;
                    }
                }
            }
        }
    }
    puts_raw("\n}\n");
}

static void col_qtee_log(const char *s) {
    puts_raw("  "); puts_raw(s); puts_raw("\n");
}

static void run_pfm_test(void) {
    HANDLE stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    static QCOM_QTEE_SVC qsvc;
    puts_raw("=== PFM WARMUP TEST ===\n");
    int ok = QcomQteeSvcStart(&qsvc, L"C:\\ProgramData\\Qcom\\Modem\\ro\\pfm\\licenses", stop, col_qtee_log);
    puts_raw("{\n  \"ok\": "); puts_raw(ok ? "true" : "false");
    puts_raw(",\n  \"clientEnvId\": "); put_u64(qsvc.ClientEnvId);
    puts_raw(",\n  \"pfmFiles\": "); put_u64(qsvc.MemFs.FileCount);
    puts_raw(",\n  \"rpmbSectors\": "); put_u64(qsvc.RpmbInfo.NumSectors);
    puts_raw(",\n  \"rpmbRelWr\": "); put_u64(qsvc.RpmbInfo.RelWrCount);
    puts_raw(",\n  \"regRpmb\": "); put_u64(qsvc.RegRpmbRes);
    puts_raw(",\n  \"regFs\": "); put_u64(qsvc.RegFsRes);
    puts_raw(",\n  \"regGpfs\": "); put_u64(qsvc.RegGpfsRes);
    puts_raw(",\n  \"op5Res\": "); put_i32(qsvc.WarmupOp5Res);
    puts_raw(",\n  \"op5Bytes\": "); put_u64(qsvc.WarmupOp5Bytes);
    puts_raw(",\n  \"op6Res\": "); put_i32(qsvc.WarmupOp6Res);
    puts_raw(",\n  \"op6Bytes\": "); put_u64(qsvc.WarmupOp6Bytes);
    puts_raw(",\n  \"op2Res\": "); put_i32(qsvc.WarmupOp2Res);
    puts_raw(",\n  \"op2Bytes\": "); put_u64(qsvc.WarmupOp2Bytes);
    puts_raw(",\n  \"cbTotal\": "); put_u64(qsvc.CbTotal);
    puts_raw(",\n  \"rpmbInitCalls\": "); put_u64(qsvc.RpmbStats.InitCalls);
    puts_raw(",\n  \"rpmbReadCalls\": "); put_u64(qsvc.RpmbStats.ReadCalls);
    puts_raw(",\n  \"rpmbReadFrames\": "); put_u64(qsvc.RpmbStats.ReadFrames);
    puts_raw(",\n  \"rpmbRejectedWrites\": "); put_u64(qsvc.RpmbStats.RejectedWrites);
    puts_raw(",\n  \"fsCalls\": "); put_u64(qsvc.MemFs.FsCalls);
    puts_raw(",\n  \"gpfsCalls\": "); put_u64(qsvc.MemFs.GpfsCalls);
    puts_raw(",\n  \"fsReadBytes\": "); put_u64(qsvc.MemFs.ReadBytes);
    puts_raw(",\n  \"fsRejectedWrites\": "); put_u64(qsvc.MemFs.RejectedWrites);
    puts_raw("\n}\n");
    SetEvent(stop);
    QcomQteeSvcStop(&qsvc);
    CloseHandle(stop);
}

int wmain(void) {
    gOut = GetStdHandle(STD_OUTPUT_HANDLE);
    LPWSTR cmd = GetCommandLineW();
    int mode = 0;  
    char at_cmd[128] = "ATI\r";
    char arg_str[128] = "";

    if (cmd) {
        for (size_t i = 0; cmd[i]; i++) {
            if (cmd[i] == L'-' && cmd[i + 1] == L'-') {
                if (cmd[i + 2] == L'i' && cmd[i + 3] == L'p' && cmd[i + 4] == L'a' && cmd[i + 5] == L'-') {
                    if (cmd[i + 6] == L's' && cmd[i + 7] == L't' && cmd[i + 8] == L'a' && cmd[i + 9] == L'r') mode = 11;
                    else if (cmd[i + 6] == L'p') {
                        mode = 13;
                        size_t j = i + 10;
                        while (cmd[j] == L' ') j++;
                        size_t k = 0;
                        while (cmd[j] && cmd[j] != L' ' && k + 1 < sizeof(arg_str)) arg_str[k++] = (char)(cmd[j++] & 0x7Fu);
                        arg_str[k] = '\0';
                    } else mode = 10;
                } else if (cmd[i + 2] == L'w' && cmd[i + 3] == L'd' && cmd[i + 4] == L'a') {
                    mode = 15;
                } else if (cmd[i + 2] == L'w' && cmd[i + 3] == L'd' && cmd[i + 4] == L's') {
                    mode = 12;
                    size_t j = i + 2;
                    while (cmd[j] && cmd[j] != L' ') j++;
                    while (cmd[j] == L' ') j++;
                    size_t k = 0;
                    while (cmd[j] && cmd[j] != L' ' && k + 1 < sizeof(arg_str)) arg_str[k++] = (char)(cmd[j++] & 0x7Fu);
                    arg_str[k] = '\0';
                } else if (cmd[i + 2] == L'f' && cmd[i + 3] == L'a' && cmd[i + 4] == L's' && cmd[i + 5] == L't') {
                    mode = 14;
                    size_t j = i + 2;
                    while (cmd[j] && cmd[j] != L' ') j++;
                    while (cmd[j] == L' ') j++;
                    size_t k = 0;
                    while (cmd[j] && cmd[j] != L' ' && k + 1 < sizeof(arg_str)) arg_str[k++] = (char)(cmd[j++] & 0x7Fu);
                    arg_str[k] = '\0';
                } else if (cmd[i + 2] == L'n' && cmd[i + 3] == L'e' && cmd[i + 4] == L't' && cmd[i + 5] == L'-') {
                    if (cmd[i + 6] == L'u') {
                        mode = 16;
                        size_t j = i + 2;
                        while (cmd[j] && cmd[j] != L' ') j++;
                        while (cmd[j] == L' ') j++;
                        size_t k = 0;
                        while (cmd[j] && cmd[j] != L' ' && k + 1 < sizeof(arg_str)) arg_str[k++] = (char)(cmd[j++] & 0x7Fu);
                        arg_str[k] = '\0';
                    } else if (cmd[i + 6] == L'd') mode = 17;
                    else mode = 18;
                } else if (cmd[i + 2] == L'q' && cmd[i + 3] == L't') mode = 19;
                else if (cmd[i + 2] == L'p' && cmd[i + 3] == L'f' && cmd[i + 4] == L'm') mode = 20;
                else if (cmd[i + 2] == L'b') mode = 1;
                else if (cmd[i + 2] == L's' && cmd[i + 3] == L'h') mode = 2;
                else if (cmd[i + 2] == L'p' && cmd[i + 3] == L'r' && cmd[i + 4] == L'o' && cmd[i + 5] == L'v') mode = 9;
                else if (cmd[i + 2] == L'p') mode = 3;
                else if (cmd[i + 2] == L'd' && cmd[i + 3] == L'i') mode = 8;
                else if (cmd[i + 2] == L'd') mode = 5;
                else if (cmd[i + 2] == L'o') mode = 6;
                else if (cmd[i + 2] == L'l') mode = 7;
                else if (cmd[i + 2] == L'a' && cmd[i + 3] == L't') {
                    mode = 4;
                    size_t j = i + 4;
                    while (cmd[j] == L' ') j++;
                    size_t k = 0;
                    while (cmd[j] && cmd[j] != L' ' && k + 2 < sizeof(at_cmd)) {
                        at_cmd[k++] = (char)(cmd[j++] & 0x7Fu);
                    }
                    if (k > 0) { at_cmd[k++] = '\r'; at_cmd[k] = '\0'; }
                }
            }
        }
    }

    if (mode == 17) {
        run_net_down();
        ExitProcess(0);
    }
    if (mode == 18) {
        run_net_status();
        ExitProcess(0);
    }
    if (mode == 20) {
        run_pfm_test();
        ExitProcess(0);
    }

    HANDLE dev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (dev == INVALID_HANDLE_VALUE) {
        puts_raw("{\"error\": \"failed to open \\\\\\\\.\\\\QcomModem\", \"win32Error\": ");
        put_u64(GetLastError());
        puts_raw("}\n");
        ExitProcess(2);
    }

    DWORD ret = 0;
    if (mode == 1) {
        QCOM_MODEM_BOOT_REPLY rep;
        memset(&rep, 0, sizeof(rep));
        DeviceIoControl(dev, QCOM_MODEM_BOOT_MPSS_IOCTL, NULL, 0, &rep, sizeof(rep), &ret, NULL);
        print_boot_reply(&rep);
    } else if (mode == 2) {
        QCOM_MODEM_BOOT_REPLY rep;
        memset(&rep, 0, sizeof(rep));
        DeviceIoControl(dev, QCOM_MODEM_SHUTDOWN_MPSS_IOCTL, NULL, 0, &rep, sizeof(rep), &ret, NULL);
        print_boot_reply(&rep);
    } else if (mode == 3) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        run_qmi_probe(dev, &snap);
    } else if (mode == 4) {
        static QCOM_MODEM_AT_RX_REP rep;
        QCOM_MODEM_RX_REQ rx_req = { 1000u, 0u };
        DeviceIoControl(dev, QCOM_MODEM_AT_TX_IOCTL, at_cmd, (DWORD)strlen(at_cmd), NULL, 0, &ret, NULL);
        memset(&rep, 0, sizeof(rep));
        DeviceIoControl(dev, QCOM_MODEM_AT_RX_IOCTL, &rx_req, sizeof(rx_req), &rep, sizeof(rep), &ret, NULL);
        if (rep.Bytes < sizeof(rep.Data)) rep.Data[rep.Bytes] = '\0';
        else rep.Data[sizeof(rep.Data) - 1] = '\0';
        puts_raw("{\"atBytes\": "); put_u64(rep.Bytes);
        puts_raw(", \"atResponse\": "); put_json_str((const char *)rep.Data); puts_raw("}\n");
    } else if (mode == 5) {
        static QCOM_MODEM_SMEM_DUMP dump;
        memset(&dump, 0, sizeof(dump));
        DeviceIoControl(dev, QCOM_MODEM_DUMP_SMEM_IOCTL, NULL, 0, &dump, sizeof(dump), &ret, NULL);
        print_smem_dump(&dump);
    } else if (mode == 6 || mode == 7) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        run_set_op_mode(dev, &snap, mode == 6 ? 0u : 1u);
    } else if (mode == 8 || mode == 9) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        if (mode == 8) run_diag_reg(dev, &snap);
        else run_provision_sim(dev, &snap);
    } else if (mode == 10) {
        QCOM_MODEM_IPA_STATUS st;
        memset(&st, 0, sizeof(st));
        DeviceIoControl(dev, QCOM_MODEM_IPA_STATUS_IOCTL, NULL, 0, &st, sizeof(st), &ret, NULL);
        puts_raw("{\n"); print_ipa_status_fields(&st); puts_raw("\n}\n");
    } else if (mode == 11) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        run_ipa_start(dev, &snap);
    } else if (mode == 12) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        run_wds_connect(dev, &snap, arg_str[0] ? arg_str : "ctnet");
    } else if (mode == 13) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        run_ipa_ping(dev, &snap, arg_str[0] ? arg_str : "223.5.5.5");
    } else if (mode == 14) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        run_fast_test(dev, &snap, arg_str[0] ? arg_str : "ctnet");
    } else if (mode == 15) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        run_wda_scan(dev, &snap);
    } else if (mode == 16) {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        run_net_up(dev, &snap, arg_str[0] ? arg_str : "ctnet");
    } else if (mode == 19) {
        QCOM_MODEM_QTEE_INFO qi;
        memset(&qi, 0, sizeof(qi));
        BOOL ok = DeviceIoControl(dev, QCOM_MODEM_QTEE_INIT_IOCTL, NULL, 0, &qi, sizeof(qi), &ret, NULL);
        puts_raw("{\n  \"ok\": "); puts_raw(ok ? "true" : "false");
        puts_raw(",\n  \"ready\": "); put_u64(qi.Ready);
        puts_raw(",\n  \"shmBridgeEnabled\": "); put_u64(qi.ShmBridgeEnabled);
        puts_raw(",\n  \"shmBridgeEnableRet\": "); put_i32(qi.ShmBridgeEnableRet);
        puts_raw(",\n  \"shmBridgeCreateRet\": "); put_i32(qi.ShmBridgeCreateRet);
        puts_raw(",\n  \"clientEnvId\": "); put_u64(qi.ClientEnvId);
        puts_raw(",\n  \"qteeVersion\": "); put_hex64(qi.QteeVersion);
        puts_raw(",\n  \"qteeMajor\": "); put_u64((qi.QteeVersion >> 22) & 0xFFu);
        puts_raw(",\n  \"qteeMinor\": "); put_u64((qi.QteeVersion >> 12) & 0xFFu);
        puts_raw(",\n  \"qteePatch\": "); put_u64(qi.QteeVersion & 0xFFFu);
        puts_raw(",\n  \"lastStep\": "); put_u64(qi.LastStep);
        puts_raw(",\n  \"lastNtStatus\": "); put_hex64((dm_u32)qi.LastNtStatus);
        puts_raw(",\n  \"lastScmRet\": "); put_i32(qi.LastScmRet);
        puts_raw(",\n  \"lastQteeResult\": "); put_i32(qi.LastQteeResult);
        puts_raw(",\n  \"dereg8192Diag\": "); put_hex64(qi.Reserved);
        puts_raw("\n}\n");
    } else {
        static QCOM_MODEM_SNAPSHOT snap;
        memset(&snap, 0, sizeof(snap));
        DeviceIoControl(dev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &ret, NULL);
        print_snapshot(&snap);
    }

    CloseHandle(dev);
    ExitProcess(0);
}
