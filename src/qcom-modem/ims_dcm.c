#include <string.h>
#include "ims_dcm.h"
#include "proto.h"

static dm_u16 rd16(const dm_u8 *p) {
    return (dm_u16)((dm_u16)p[0] | ((dm_u16)p[1] << 8));
}

static dm_u32 rd32(const dm_u8 *p) {
    return (dm_u32)p[0] | ((dm_u32)p[1] << 8) | ((dm_u32)p[2] << 16) | ((dm_u32)p[3] << 24);
}

static void wr32(dm_u8 *p, dm_u32 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
    p[2] = (dm_u8)((v >> 16) & 0xFFu);
    p[3] = (dm_u8)((v >> 24) & 0xFFu);
}

static int ascii_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + ('a' - 'A'));
        if (ca != cb) return 0;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

int QcomImsFormatIpv6(const dm_u8 addr[16], char *out, dm_u32 cap) {
    if (!addr || !out || cap < 40u) return 0;

    int all_zero = 1;
    for (dm_u32 i = 0; i < 16u; i++) {
        if (addr[i] != 0u) { all_zero = 0; break; }
    }
    if (all_zero) return 0;
     
    if (addr[0] == 0xFEu && (addr[1] & 0xC0u) == 0x80u) return 0;

    dm_u16 w[8];
    for (dm_u32 i = 0; i < 8u; i++) {
        w[i] = (dm_u16)(((dm_u16)addr[i * 2u] << 8) | addr[i * 2u + 1u]);
    }

    int best_start = -1, best_len = 0;
    int cur_start = -1, cur_len = 0;
    for (int i = 0; i < 8; i++) {
        if (w[i] == 0u) {
            if (cur_start < 0) { cur_start = i; cur_len = 1; }
            else cur_len++;
            if (cur_len > best_len) { best_start = cur_start; best_len = cur_len; }
        } else {
            cur_start = -1;
            cur_len = 0;
        }
    }
    if (best_len < 2) { best_start = -1; best_len = 0; }

    static const char kHex[] = "0123456789abcdef";
    dm_u32 pos = 0;
    for (int i = 0; i < 8; i++) {
        if (best_start >= 0 && i == best_start) {
            if (pos + 2u >= cap) return 0;
            out[pos++] = ':';
            out[pos++] = ':';
            i += best_len - 1;
            continue;
        }
        if (i > 0 && !(best_start >= 0 && i == best_start + best_len)) {
            if (pos + 1u >= cap) return 0;
            out[pos++] = ':';
        }
        dm_u16 v = w[i];
        char tmp[4];
        int n = 0;
        if (v == 0u) tmp[n++] = '0';
        else {
            while (v > 0u) { tmp[n++] = kHex[v & 0xFu]; v >>= 4; }
        }
        while (n-- > 0) {
            if (pos + 1u >= cap) return 0;
            out[pos++] = tmp[n];
        }
    }
    out[pos] = '\0';
    return 1;
}

int QcomImsFormatIpv4(dm_u32 ipv4_host, char *out, dm_u32 cap) {
    if (!out || cap < 16u || ipv4_host == 0u) return 0;
     
    if ((ipv4_host & 0xFFFF0000u) == 0xA9FE0000u) return 0;

    dm_u32 pos = 0;
    for (int i = 3; i >= 0; i--) {
        dm_u32 oct = (ipv4_host >> (i * 8)) & 0xFFu;
        char tmp[4];
        int n = 0;
        if (oct == 0u) tmp[n++] = '0';
        else { while (oct > 0u) { tmp[n++] = (char)('0' + (oct % 10u)); oct /= 10u; } }
        while (n-- > 0) {
            if (pos + 1u >= cap) return 0;
            out[pos++] = tmp[n];
        }
        if (i > 0) {
            if (pos + 1u >= cap) return 0;
            out[pos++] = '.';
        }
    }
    out[pos] = '\0';
    return 1;
}

int QcomImsDcmParseActivate(const dm_u8 *qmi, dm_u32 len, dm_u16 *txn_out, QCOM_IMSDCM_ACTIVATE_REQ *out) {
    QCOM_QMI_MSG m;
    if (!qmi || !out || !QcomQmiDecode(qmi, len, &m)) return 0;
    if (m.Flags != QCOM_QMI_REQUEST || m.MsgId != QCOM_IMSDCM_PDP_ACTIVATE) return 0;

    memset(out, 0, sizeof(*out));
    int has_t1 = 0, has_seq = 0, has_sub = 0, has_slot = 0, has_inst = 0;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(m.Tlvs, m.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x01u && tlv.Len >= 17u) {
            dm_u8 apn_len = tlv.Val[0];
            if ((dm_u32)1u + apn_len + 16u != tlv.Len || apn_len == 0u || apn_len >= sizeof(out->Apn)) {
                return 0;
            }
            memcpy(out->Apn, tlv.Val + 1u, apn_len);
            out->Apn[apn_len] = '\0';
            const dm_u8 *p = tlv.Val + 1u + apn_len;
            out->ApnType = rd32(p + 0u);
            out->Rat = rd32(p + 4u);
            out->Family = rd32(p + 8u);
            out->Profile = rd16(p + 12u);
            out->Profile3gpp2 = rd16(p + 14u);
            has_t1 = 1;
        } else if (tlv.Type == 0x10u && tlv.Len == 4u) {
            out->Sequence = rd32(tlv.Val); has_seq = 1;
        } else if (tlv.Type == 0x11u && tlv.Len == 4u) {
            out->Subscription = rd32(tlv.Val); has_sub = 1;
        } else if (tlv.Type == 0x12u && tlv.Len == 4u) {
            out->Slot = rd32(tlv.Val); has_slot = 1;
        } else if (tlv.Type == 0x13u && tlv.Len == 4u) {
            out->Instance = rd32(tlv.Val); has_inst = 1;
        }
    }

    if (!has_t1 || !has_seq || !has_sub || !has_slot || !has_inst) return 0;
    if (!ascii_eq_ci(out->Apn, "ims")) return 0;
    if (out->ApnType != 0u || out->Rat != 2u || out->Family > 1u) return 0;
    if (out->Profile < 1u || out->Profile > 255u || out->Profile3gpp2 != 0xFFFFu) return 0;
    if (out->Slot < 1u || out->Slot > 2u || out->Subscription != out->Slot - 1u) return 0;

    if (txn_out) *txn_out = m.TxnId;
    return 1;
}

dm_u32 QcomImsDcmBuildSimpleResp(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u16 msg_id, dm_u16 qmi_error) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_RESPONSE, txn_id, msg_id);
    if (!pos) return 0u;
    pos = QcomQmiAddResult(buf, cap, pos, qmi_error ? 1u : 0u, qmi_error);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomImsDcmBuildActivateResp(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id,
                                   const QCOM_IMSDCM_ACTIVATE_REQ *req, dm_u8 pdp_id) {
    if (!req) return 0u;
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_RESPONSE, txn_id, QCOM_IMSDCM_PDP_ACTIVATE);
    if (!pos) return 0u;
    pos = QcomQmiAddResult(buf, cap, pos, 0u, 0u);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, &pdp_id, 1u);
    dm_u8 u[4];
    wr32(u, req->Sequence);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x11u, u, 4u);
    wr32(u, req->Instance);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x12u, u, 4u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomImsDcmBuildActivateInd(dm_u8 *buf, dm_u32 cap, dm_u16 ind_txn,
                                  const QCOM_IMSDCM_ACTIVATE_REQ *req, dm_u8 pdp_id,
                                  const char *ip_ascii, dm_u16 qmi_error) {
    if (!req) return 0u;
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_INDICATION, ind_txn, QCOM_IMSDCM_PDP_ACTIVATE);
    if (!pos) return 0u;
    pos = QcomQmiAddResult(buf, cap, pos, qmi_error ? 1u : 0u, qmi_error);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &pdp_id, 1u);
    dm_u8 u[4];
    wr32(u, req->Sequence);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, u, 4u);
    wr32(u, req->Instance);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x12u, u, 4u);
    if (qmi_error == 0u) {
        if (!ip_ascii || !ip_ascii[0]) return 0u;
        size_t alen = strlen(ip_ascii);
        if (alen == 0u || alen > 64u) return 0u;
        dm_u8 addr_tlv[5 + 64];
        wr32(addr_tlv + 0u, req->Family);
        addr_tlv[4] = (dm_u8)alen;
        memcpy(addr_tlv + 5u, ip_ascii, alen);
        pos = QcomQmiAddTlv(buf, cap, pos, 0x11u, addr_tlv, (dm_u16)(5u + alen));
    }
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomImsDcmBuildDeactivateResp(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u16 msg_id,
                                     dm_u8 pdp_id, const dm_u8 *opt_tlv10, dm_u16 opt_tlv10_len) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_RESPONSE, txn_id, msg_id);
    if (!pos) return 0u;
    pos = QcomQmiAddResult(buf, cap, pos, 0u, 0u);
    if (msg_id == QCOM_IMSDCM_PDP_DEACTIVATE) {
        pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, &pdp_id, 1u);
        if (opt_tlv10 && opt_tlv10_len > 0u) {
            pos = QcomQmiAddTlv(buf, cap, pos, 0x11u, opt_tlv10, opt_tlv10_len);
        }
    }
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomImsaBuildBindSub(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 sub_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_IMSA_BIND_SUBSCRIPTION);
    if (!pos) return 0u;
    dm_u8 v[4];
    wr32(v, sub_id);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, v, 4u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

int QcomImsaDecodeRegStatus(const dm_u8 *buf, dm_u32 len, QCOM_IMSA_REG_STATUS *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_IMSA_GET_REG_STATUS) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x10u && tlv.Len >= 1u) {
            out->HasLegacyReg = 1u;
            out->LegacyReg = tlv.Val[0];
        } else if (tlv.Type == 0x11u && tlv.Len >= 2u) {
            out->RegError = rd16(tlv.Val);
        } else if (tlv.Type == 0x12u && tlv.Len >= 1u) {
            out->HasRegStatus = 1u;
            out->RegStatus = tlv.Val[0];
        }
    }
    return 1;
}

int QcomImsaDecodeServices(const dm_u8 *buf, dm_u32 len, QCOM_IMSA_SERVICES *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_IMSA_GET_SERVICES_STATUS) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x10u && tlv.Len == 4u) {
            out->HasSms = 1u;
            out->SmsStatus = rd32(tlv.Val);
        } else if (tlv.Type == 0x11u && tlv.Len == 4u) {
            out->HasVoip = 1u;
            out->VoipStatus = rd32(tlv.Val);
        } else if (tlv.Type == 0x12u && tlv.Len == 4u) {
            out->HasVt = 1u;
            out->VtStatus = rd32(tlv.Val);
        }
    }
    return 1;
}
