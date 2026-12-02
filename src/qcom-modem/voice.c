#include "voice.h"
#include "proto.h"

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int v, size_t n);
size_t strlen(const char *s);

static dm_u16 rd16(const dm_u8 *p) {
    return (dm_u16)((dm_u16)p[0] | ((dm_u16)p[1] << 8));
}

const char *QcomVoiceStateName(dm_u8 state) {
    switch (state) {
    case QCOM_VOICE_STATE_ORIGINATION:    return "dialing";
    case QCOM_VOICE_STATE_INCOMING:       return "incoming";
    case QCOM_VOICE_STATE_CONVERSATION:   return "active";
    case QCOM_VOICE_STATE_CC_IN_PROGRESS: return "dialing";
    case QCOM_VOICE_STATE_ALERTING:       return "alerting";
    case QCOM_VOICE_STATE_HOLD:           return "held";
    case QCOM_VOICE_STATE_WAITING:        return "waiting";
    case QCOM_VOICE_STATE_DISCONNECTING:  return "disconnecting";
    case QCOM_VOICE_STATE_END:            return "ended";
    case QCOM_VOICE_STATE_SETUP:          return "setup";
    case QCOM_VOICE_STATE_PRE_ALERTING:   return "pre_alerting";
    default:                              return "unknown";
    }
}

const char *QcomVoiceDirectionName(dm_u8 dir) {
    switch (dir) {
    case QCOM_VOICE_DIR_MO: return "outgoing";
    case QCOM_VOICE_DIR_MT: return "incoming";
    default:                return "unknown";
    }
}

const char *QcomVoiceModeName(dm_u8 mode) {
    switch (mode) {
    case QCOM_VOICE_MODE_CDMA: return "CDMA";
    case QCOM_VOICE_MODE_GSM:  return "GSM";
    case QCOM_VOICE_MODE_UMTS: return "UMTS";
    case QCOM_VOICE_MODE_LTE:  return "VoLTE";
    case QCOM_VOICE_MODE_NR5G: return "VoNR";
    default:                   return "Voice";
    }
}

dm_u32 QcomVoiceBuildBindSub(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 sub_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_VOICE_BIND_SUBSCRIPTION);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &sub_id, 1u);
    if (!pos) return 0;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomVoiceBuildIndRegister(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_VOICE_IND_REGISTER);
    if (!pos) return 0;
    dm_u8 on = 1u;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, &on, 1u);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x12u, &on, 1u);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x13u, &on, 1u);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x14u, &on, 1u);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x15u, &on, 1u);
    if (!pos) return 0;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomVoiceBuildDialCall(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, const char *number, dm_u8 call_type) {
    if (!number) return 0;
    char clean[32];
    dm_u32 nlen = 0;
    for (dm_u32 i = 0; number[i] && nlen + 1u < sizeof(clean); i++) {
        char c = number[i];
        if ((c >= '0' && c <= '9') || c == '+' || c == '*' || c == '#') {
            clean[nlen++] = c;
        } else if (c == ' ' || c == '-' || c == '(' || c == ')') {
            continue;
        } else {
            return 0;
        }
    }
    if (nlen == 0u) return 0;

    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_VOICE_DIAL_CALL);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, clean, (dm_u16)nlen);
    if (!pos) return 0;
    if (call_type != 0xFFu) {
        pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, &call_type, 1u);
        if (!pos) return 0;
    }
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomVoiceBuildEndCall(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 call_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_VOICE_END_CALL);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &call_id, 1u);
    if (!pos) return 0;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomVoiceBuildAnswerCall(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 call_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_VOICE_ANSWER_CALL);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &call_id, 1u);
    if (!pos) return 0;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomVoiceBuildBurstDtmf(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 call_id, const char *digits) {
    if (!digits) return 0;
    dm_u8 body[34];
    dm_u32 dlen = 0;
    for (dm_u32 i = 0; digits[i] && dlen < 32u; i++) {
        char c = digits[i];
        if ((c >= '0' && c <= '9') || c == '*' || c == '#' || (c >= 'A' && c <= 'D') || (c >= 'a' && c <= 'd')) {
            if (c >= 'a' && c <= 'd') c = (char)(c - 'a' + 'A');
            body[2u + dlen] = (dm_u8)c;
            dlen++;
        }
    }
    if (dlen == 0u) return 0;
    body[0] = call_id;
    body[1] = (dm_u8)dlen;

    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_VOICE_BURST_DTMF);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, body, (dm_u16)(2u + dlen));
    if (!pos) return 0;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomVoiceBuildGetAllCallInfo(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id) {
    return QcomQmiBuildEmptyReq(buf, cap, txn_id, QCOM_VOICE_GET_ALL_CALL_INFO);
}

dm_u32 QcomVoiceBuildStartDtmf(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 call_id, char digit) {
    if (digit >= 'a' && digit <= 'd') digit = (char)(digit - 'a' + 'A');
    if (!call_id || !((digit >= '0' && digit <= '9') || digit == '*' || digit == '#' || (digit >= 'A' && digit <= 'D'))) return 0;
    dm_u8 data[] = { call_id, (dm_u8)digit };
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_VOICE_START_DTMF);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, data, sizeof(data));
    if (pos) QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomVoiceBuildStopDtmf(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 call_id) {
    if (!call_id) return 0;
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_VOICE_STOP_DTMF);
    if (!pos) return 0;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &call_id, 1u);
    if (pos) QcomQmiFinish(buf, pos);
    return pos;
}

int QcomVoiceDecodeCallResp(const dm_u8 *buf, dm_u32 len, dm_u16 expected_msg_id, QCOM_VOICE_CALL_RESP *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != expected_msg_id) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->QmiResult = 1u;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x10u && tlv.Len >= 1u) {
            out->HasCallId = 1u;
            out->CallId = tlv.Val[0];
        }
    }
    return 1;
}

static QCOM_VOICE_CALL_INFO *find_call_slot(QCOM_VOICE_ALL_CALLS *all, dm_u8 call_id) {
    for (dm_u32 i = 0; i < all->Count; i++) {
        if (all->Calls[i].CallId == call_id) return &all->Calls[i];
    }
    return NULL;
}

int QcomVoiceDecodeAllCallStatus(const dm_u8 *buf, dm_u32 len, QCOM_VOICE_ALL_CALLS *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q)) return 0;

    int is_ind = (q.Flags == QCOM_QMI_INDICATION && q.MsgId == QCOM_VOICE_ALL_CALL_STATUS_IND);
    int is_rsp = (q.Flags == QCOM_QMI_RESPONSE && q.MsgId == QCOM_VOICE_GET_ALL_CALL_INFO);
    if (!is_ind && !is_rsp) return 0;

    memset(out, 0, sizeof(*out));
    out->QmiResult = is_ind ? 0u : 1u;

    dm_u8 info_tlv = is_ind ? 0x01u : 0x10u;
    dm_u8 num_tlv = is_ind ? 0x10u : 0x11u;
    dm_u8 alert_tlv = is_ind ? 0x12u : 0x13u;

    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (is_rsp && tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == info_tlv && tlv.Len >= 1u) {
            dm_u8 cnt = tlv.Val[0];
            dm_u32 off = 1u;
            for (dm_u8 i = 0; i < cnt && off + 7u <= tlv.Len; i++, off += 7u) {
                if (out->Count >= QCOM_VOICE_MAX_CALLS) break;
                QCOM_VOICE_CALL_INFO *c = &out->Calls[out->Count++];
                c->CallId = tlv.Val[off + 0u];
                c->State = tlv.Val[off + 1u];
                c->Type = tlv.Val[off + 2u];
                c->Direction = tlv.Val[off + 3u];
                c->Mode = tlv.Val[off + 4u];
                c->Multiparty = tlv.Val[off + 5u];
                c->Als = tlv.Val[off + 6u];
            }
        }
    }

    cur = 0;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == num_tlv && tlv.Len >= 1u) {
            dm_u8 cnt = tlv.Val[0];
            dm_u32 off = 1u;
            for (dm_u8 i = 0; i < cnt && off + 3u <= tlv.Len; i++) {
                dm_u8 cid = tlv.Val[off + 0u];
                dm_u8 pres = tlv.Val[off + 1u];
                dm_u8 nlen = tlv.Val[off + 2u];
                off += 3u;
                if (off + nlen > tlv.Len) break;
                QCOM_VOICE_CALL_INFO *c = find_call_slot(out, cid);
                if (c) {
                    c->Presentation = pres;
                    dm_u32 cp = nlen < (sizeof(c->Number) - 1u) ? nlen : (sizeof(c->Number) - 1u);
                    if (cp > 0u) memcpy(c->Number, tlv.Val + off, cp);
                    c->Number[cp] = '\0';
                }
                off += nlen;
            }
        } else if (tlv.Type == alert_tlv && tlv.Len >= 1u) {
            dm_u8 cnt = tlv.Val[0];
            dm_u32 off = 1u;
            for (dm_u8 i = 0; i < cnt && off + 2u <= tlv.Len; i++, off += 2u) {
                QCOM_VOICE_CALL_INFO *c = find_call_slot(out, tlv.Val[off]);
                if (c) c->AlertingType = tlv.Val[off + 1u];
            }
        } else if (is_ind && tlv.Type == 0x16u && tlv.Len >= 1u) {
            dm_u8 cnt = tlv.Val[0];
            dm_u32 off = 1u;
            for (dm_u8 i = 0; i < cnt && off + 3u <= tlv.Len; i++, off += 3u) {
                QCOM_VOICE_CALL_INFO *c = find_call_slot(out, tlv.Val[off]);
                if (c) c->EndReason = rd16(tlv.Val + off + 1u);
            }
        }
    }
    return 1;
}
