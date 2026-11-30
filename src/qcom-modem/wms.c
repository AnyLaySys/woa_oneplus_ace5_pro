#include <string.h>
#include "wms.h"
#include "proto.h"

static dm_u16 rd16(const dm_u8 *p) {
    return (dm_u16)((dm_u16)p[0] | ((dm_u16)p[1] << 8));
}

static dm_u32 rd32(const dm_u8 *p) {
    return (dm_u32)p[0] | ((dm_u32)p[1] << 8) | ((dm_u32)p[2] << 16) | ((dm_u32)p[3] << 24);
}

static void wr16(dm_u8 *p, dm_u16 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
}

static void wr32(dm_u8 *p, dm_u32 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
    p[2] = (dm_u8)((v >> 16) & 0xFFu);
    p[3] = (dm_u8)((v >> 24) & 0xFFu);
}

dm_u32 QcomWmsBuildBindSub(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 sub_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WMS_BIND_SUBSCRIPTION);
    if (!pos) return 0u;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &sub_id, 1u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWmsBuildSetEventReport(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 enable_mt) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WMS_SET_EVENT_REPORT);
    if (!pos) return 0u;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, &enable_mt, 1u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWmsBuildSendAck(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 ind_txn_id, dm_u8 proto, dm_u8 success) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WMS_SEND_ACK);
    if (!pos) return 0u;
    dm_u8 ack[6];
    wr32(ack + 0u, ind_txn_id);
    ack[4] = proto;
    ack[5] = success ? 1u : 0u;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, ack, 6u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWmsBuildRawSend(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, const dm_u8 *pdu, dm_u16 pdu_len) {
    if (!pdu || pdu_len == 0u || pdu_len > QCOM_SMS_MAX_PDU_BYTES) return 0u;
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WMS_RAW_SEND);
    if (!pos) return 0u;
    dm_u8 val[3 + QCOM_SMS_MAX_PDU_BYTES];
    val[0] = QCOM_WMS_FORMAT_GW_PP;
    wr16(val + 1u, pdu_len);
    memcpy(val + 3u, pdu, pdu_len);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, val, (dm_u16)(3u + pdu_len));
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

int QcomWmsDecodeRawSend(const dm_u8 *buf, dm_u32 len, QCOM_WMS_SEND_RESP *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_WMS_RAW_SEND) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x01u && tlv.Len == 2u) {
            out->MessageId = rd16(tlv.Val);
        } else if (tlv.Type == 0x12u && tlv.Len >= 3u) {
            out->HasRpCause = 1u;
            out->RpCause = rd16(tlv.Val + 0u);
            out->HasTpCause = 1u;
            out->TpCause = tlv.Val[2];
        } else if (tlv.Type == 0x14u && tlv.Len >= 1u) {
            out->SmsOnIms = tlv.Val[0];
        }
    }
    return 1;
}

dm_u32 QcomWmsBuildListMessages(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 storage_type) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WMS_LIST_MESSAGES);
    if (!pos) return 0u;
    dm_u8 mode = QCOM_WMS_MODE_GW;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &storage_type, 1u);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x11u, &mode, 1u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

int QcomWmsDecodeListMessages(const dm_u8 *buf, dm_u32 len, QCOM_WMS_LIST_RESP *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_WMS_LIST_MESSAGES) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x01u && tlv.Len >= 4u) {
            dm_u32 cnt = rd32(tlv.Val);
            dm_u32 avail = (tlv.Len - 4u) / 5u;
            if (cnt > avail) cnt = avail;
            if (cnt > QCOM_WMS_LIST_MAX) cnt = QCOM_WMS_LIST_MAX;
            out->Count = cnt;
            for (dm_u32 i = 0; i < cnt; i++) {
                const dm_u8 *e = tlv.Val + 4u + i * 5u;
                out->Items[i].MemoryIndex = rd32(e);
                out->Items[i].Tag = e[4];
            }
        }
    }
    return 1;
}

dm_u32 QcomWmsBuildRawRead(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 storage_type, dm_u32 index) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WMS_RAW_READ);
    if (!pos) return 0u;
    dm_u8 id[5];
    id[0] = storage_type;
    wr32(id + 1u, index);
    dm_u8 mode = QCOM_WMS_MODE_GW;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, id, 5u);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, &mode, 1u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

int QcomWmsDecodeRawRead(const dm_u8 *buf, dm_u32 len, QCOM_WMS_READ_RESP *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_WMS_RAW_READ) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x01u && tlv.Len >= 4u) {
            out->Tag = tlv.Val[0];
            out->Format = tlv.Val[1];
            dm_u16 plen = rd16(tlv.Val + 2u);
            if ((dm_u32)4u + plen <= tlv.Len && plen <= QCOM_SMS_MAX_PDU_BYTES) {
                out->PduLen = plen;
                memcpy(out->Pdu, tlv.Val + 4u, plen);
            }
        }
    }
    return 1;
}

dm_u32 QcomWmsBuildDelete(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 storage_type,
                          int has_index, dm_u32 index, int has_tag, dm_u8 tag) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WMS_DELETE);
    if (!pos) return 0u;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &storage_type, 1u);
    if (has_index) {
        dm_u8 idx_le[4];
        wr32(idx_le, index);
        pos = QcomQmiAddTlv(buf, cap, pos, 0x10u, idx_le, 4u);
    }
    if (has_tag) {
        pos = QcomQmiAddTlv(buf, cap, pos, 0x11u, &tag, 1u);
    }
    dm_u8 mode = QCOM_WMS_MODE_GW;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x12u, &mode, 1u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

int QcomWmsDecodeSmsc(const dm_u8 *buf, dm_u32 len, QCOM_WMS_SMSC_RESP *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_WMS_GET_SMSC_ADDRESS) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x01u && tlv.Len >= 4u) {
            memcpy(out->Type, tlv.Val, 3u);
            out->Type[3] = '\0';
            dm_u8 dlen = tlv.Val[3];
            if ((dm_u32)4u + dlen <= tlv.Len) {
                dm_u32 copy = dlen < sizeof(out->Digits) - 1u ? dlen : (dm_u32)(sizeof(out->Digits) - 1u);
                memcpy(out->Digits, tlv.Val + 4u, copy);
                out->Digits[copy] = '\0';
            }
        }
    }
    return 1;
}

int QcomWmsDecodeEventInd(const dm_u8 *buf, dm_u32 len, QCOM_WMS_EVENT_IND *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_INDICATION || q.MsgId != QCOM_WMS_EVENT_REPORT_IND) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x10u && tlv.Len >= 5u) {
             
            out->Kind = 1u;
            out->StorageType = tlv.Val[0];
            out->MemoryIndex = rd32(tlv.Val + 1u);
        } else if (tlv.Type == 0x11u && tlv.Len >= 8u) {
             
            dm_u16 plen = rd16(tlv.Val + 6u);
            if ((dm_u32)8u + plen <= tlv.Len && plen <= QCOM_SMS_MAX_PDU_BYTES) {
                out->Kind = 2u;
                out->AckRequired = (tlv.Val[0] == 0u) ? 1u : 0u;  
                out->TransactionId = rd32(tlv.Val + 1u);
                out->Format = tlv.Val[5];
                out->PduLen = plen;
                memcpy(out->Pdu, tlv.Val + 8u, plen);
            }
        } else if (tlv.Type == 0x19u && tlv.Len >= 1u) {
            out->SmsOnIms = tlv.Val[0];
        }
    }
    return (out->Kind != 0u) ? 1 : 0;
}

int QcomWmsDecodeSimpleU8(const dm_u8 *buf, dm_u32 len, dm_u16 expected_msg_id,
                          dm_u8 tlv_type, dm_u8 *val_out) {
    QCOM_QMI_MSG q;
    if (!val_out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != expected_msg_id) {
        return 0;
    }
    dm_u16 res = 1u;
    int got = 0;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) res = rd16(tlv.Val);
        else if (tlv.Type == tlv_type && tlv.Len >= 1u) { *val_out = tlv.Val[0]; got = 1; }
    }
    return (res == 0u && got) ? 1 : 0;
}

static int utf8_next_cp(const char *s, dm_u32 *pos, dm_u32 *cp_out) {
    dm_u8 c = (dm_u8)s[*pos];
    if (c == 0u) return 0;
    if (c < 0x80u) {
        *cp_out = c;
        (*pos) += 1u;
        return 1;
    }
    if ((c & 0xE0u) == 0xC0u && (s[*pos + 1u] & 0xC0u) == 0x80u) {
        *cp_out = ((dm_u32)(c & 0x1Fu) << 6) | (dm_u32)((dm_u8)s[*pos + 1u] & 0x3Fu);
        (*pos) += 2u;
        return 1;
    }
    if ((c & 0xF0u) == 0xE0u && (s[*pos + 1u] & 0xC0u) == 0x80u && (s[*pos + 2u] & 0xC0u) == 0x80u) {
        *cp_out = ((dm_u32)(c & 0x0Fu) << 12) |
                  ((dm_u32)((dm_u8)s[*pos + 1u] & 0x3Fu) << 6) |
                  (dm_u32)((dm_u8)s[*pos + 2u] & 0x3Fu);
        (*pos) += 3u;
        return 1;
    }
    if ((c & 0xF8u) == 0xF0u && (s[*pos + 1u] & 0xC0u) == 0x80u &&
        (s[*pos + 2u] & 0xC0u) == 0x80u && (s[*pos + 3u] & 0xC0u) == 0x80u) {
        *cp_out = ((dm_u32)(c & 0x07u) << 18) |
                  ((dm_u32)((dm_u8)s[*pos + 1u] & 0x3Fu) << 12) |
                  ((dm_u32)((dm_u8)s[*pos + 2u] & 0x3Fu) << 6) |
                  (dm_u32)((dm_u8)s[*pos + 3u] & 0x3Fu);
        (*pos) += 4u;
        return 1;
    }
    *cp_out = '?';
    (*pos) += 1u;
    return 1;
}

static void utf8_append_cp(char *out, dm_u32 cap, dm_u32 *pos, dm_u32 cp) {
    if (cp < 0x80u) {
        if (*pos + 1u < cap) out[(*pos)++] = (char)cp;
    } else if (cp < 0x800u) {
        if (*pos + 2u < cap) {
            out[(*pos)++] = (char)(0xC0u | (cp >> 6));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp < 0x10000u) {
        if (*pos + 3u < cap) {
            out[(*pos)++] = (char)(0xE0u | (cp >> 12));
            out[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    if (*pos < cap) out[*pos] = '\0';
}

static int ascii_to_gsm7(dm_u32 cp, dm_u8 *out) {
    if (cp == '@') { *out = 0x00u; return 1; }
    if (cp == '$') { *out = 0x02u; return 1; }
    if (cp == '\n') { *out = 0x0Au; return 1; }
    if (cp == '\r') { *out = 0x0Du; return 1; }
    if (cp == '_') { *out = 0x11u; return 1; }
    if ((cp >= 0x20u && cp <= 0x23u) || (cp >= 0x25u && cp <= 0x3Fu) ||
        (cp >= 0x41u && cp <= 0x5Au) || (cp >= 0x61u && cp <= 0x7Au)) {
        *out = (dm_u8)cp;
        return 1;
    }
    return 0;
}

static dm_u32 gsm7_to_cp(dm_u8 g) {
    if (g == 0x00u) return '@';
    if (g == 0x02u) return '$';
    if (g == 0x0Au) return '\n';
    if (g == 0x0Du) return '\r';
    if (g == 0x11u) return '_';
    if (g >= 0x20u && g <= 0x7Eu) return g;
    return '?';
}

int QcomSmsEncodeSubmitPdu(const char *recipient, const char *utf8_text,
                           dm_u8 *pdu_out, dm_u32 cap, dm_u16 *len_out) {
    if (!recipient || !utf8_text || !pdu_out || !len_out || cap < 32u) return 0;

    dm_u8 toa = 0x81u;  
    const char *p = recipient;
    if (*p == '+') { toa = 0x91u; p++; }  

    char digits[24];
    dm_u32 dcnt = 0;
    while (*p && dcnt < 20u) {
        if (*p >= '0' && *p <= '9') digits[dcnt++] = *p;
        else if (*p != ' ' && *p != '-') return 0;
        p++;
    }
    if (dcnt == 0u) return 0;

    int use_ucs2 = 0;
    dm_u8 septets[160];
    dm_u32 scnt = 0;
    dm_u32 upos = 0, cp = 0;
    while (utf8_next_cp(utf8_text, &upos, &cp)) {
        dm_u8 g = 0;
        if (!use_ucs2 && scnt < 160u && ascii_to_gsm7(cp, &g)) {
            septets[scnt++] = g;
        } else {
            use_ucs2 = 1;
            break;
        }
    }

    dm_u32 pos = 0;
    pdu_out[pos++] = 0x00u;  
    pdu_out[pos++] = 0x11u;  
    pdu_out[pos++] = 0x00u;  
    pdu_out[pos++] = (dm_u8)dcnt;
    pdu_out[pos++] = toa;
    for (dm_u32 i = 0; i < dcnt; i += 2u) {
        dm_u8 lo = (dm_u8)(digits[i] - '0');
        dm_u8 hi = (i + 1u < dcnt) ? (dm_u8)(digits[i + 1u] - '0') : 0x0Fu;
        if (pos >= cap) return 0;
        pdu_out[pos++] = (dm_u8)(lo | (hi << 4));
    }

    if (pos + 4u >= cap) return 0;
    pdu_out[pos++] = 0x00u;  
    pdu_out[pos++] = use_ucs2 ? 0x08u : 0x00u;  
    pdu_out[pos++] = 0xAAu;  

    if (!use_ucs2) {
        pdu_out[pos++] = (dm_u8)scnt;  
        dm_u32 out_bytes = (scnt * 7u + 7u) / 8u;
        if (pos + out_bytes > cap) return 0;
        memset(pdu_out + pos, 0, out_bytes);
        for (dm_u32 i = 0; i < scnt; i++) {
            dm_u32 bit = i * 7u;
            dm_u32 byte_idx = bit / 8u;
            dm_u32 shift = bit % 8u;
            pdu_out[pos + byte_idx] |= (dm_u8)((septets[i] & 0x7Fu) << shift);
            if (shift > 1u && byte_idx + 1u < out_bytes) {
                pdu_out[pos + byte_idx + 1u] |= (dm_u8)((septets[i] & 0x7Fu) >> (8u - shift));
            }
        }
        pos += out_bytes;
    } else {
        dm_u32 udl_pos = pos++;
        dm_u32 ubytes = 0;
        upos = 0;
        while (utf8_next_cp(utf8_text, &upos, &cp)) {
            if (cp > 0xFFFFu) cp = '?';
            if (ubytes + 2u > 140u || pos + 2u > cap) break;
            pdu_out[pos++] = (dm_u8)((cp >> 8) & 0xFFu);
            pdu_out[pos++] = (dm_u8)(cp & 0xFFu);
            ubytes += 2u;
        }
        pdu_out[udl_pos] = (dm_u8)ubytes;
    }

    *len_out = (dm_u16)pos;
    return 1;
}

int QcomSmsEncodeSubmitMultipart(const char *recipient, const char *utf8_text, dm_u8 concat_ref,
                                 dm_u8 (*pdus_out)[QCOM_SMS_MAX_PDU_BYTES], dm_u16 *lens_out,
                                 dm_u32 max_parts, dm_u32 *part_count_out) {
    if (!recipient || !utf8_text || !pdus_out || !lens_out || !part_count_out || max_parts == 0u) return 0;
    *part_count_out = 0u;

    dm_u8 toa = 0x81u;
    const char *p = recipient;
    if (*p == '+') { toa = 0x91u; p++; }
    char digits[24];
    dm_u32 dcnt = 0;
    while (*p && dcnt < 20u) {
        if (*p >= '0' && *p <= '9') digits[dcnt++] = *p;
        else if (*p != ' ' && *p != '-') return 0;
        p++;
    }
    if (dcnt == 0u) return 0;

    int use_ucs2 = 0;
    dm_u32 total_cp = 0;
    dm_u32 upos = 0, cp = 0;
    while (utf8_next_cp(utf8_text, &upos, &cp)) {
        dm_u8 g = 0;
        if (!use_ucs2 && !ascii_to_gsm7(cp, &g)) use_ucs2 = 1;
        total_cp++;
    }

    if ((!use_ucs2 && total_cp <= 160u) || (use_ucs2 && total_cp <= 70u)) {
        if (!QcomSmsEncodeSubmitPdu(recipient, utf8_text, pdus_out[0], QCOM_SMS_MAX_PDU_BYTES, &lens_out[0])) {
            return 0;
        }
        *part_count_out = 1u;
        return 1;
    }

    dm_u32 per_part = use_ucs2 ? 67u : 153u;
    dm_u32 parts = (total_cp + per_part - 1u) / per_part;
    if (parts > max_parts) parts = max_parts;
    if (parts > 255u) parts = 255u;

    upos = 0;
    for (dm_u32 seq = 1u; seq <= parts; seq++) {
        dm_u8 *pdu = pdus_out[seq - 1u];
        dm_u32 pos = 0;
        pdu[pos++] = 0x00u;  
        pdu[pos++] = 0x51u;  
        pdu[pos++] = 0x00u;  
        pdu[pos++] = (dm_u8)dcnt;
        pdu[pos++] = toa;
        for (dm_u32 i = 0; i < dcnt; i += 2u) {
            dm_u8 lo = (dm_u8)(digits[i] - '0');
            dm_u8 hi = (i + 1u < dcnt) ? (dm_u8)(digits[i + 1u] - '0') : 0x0Fu;
            pdu[pos++] = (dm_u8)(lo | (hi << 4));
        }
        pdu[pos++] = 0x00u;  
        pdu[pos++] = use_ucs2 ? 0x08u : 0x00u;
        pdu[pos++] = 0xAAu;  

        dm_u32 udl_pos = pos++;
         
        pdu[pos++] = 0x05u;  
        pdu[pos++] = 0x00u;  
        pdu[pos++] = 0x03u;  
        pdu[pos++] = concat_ref;
        pdu[pos++] = (dm_u8)parts;
        pdu[pos++] = (dm_u8)seq;

        if (!use_ucs2) {
            dm_u8 septets[153];
            dm_u32 scnt = 0;
            while (scnt < 153u && utf8_next_cp(utf8_text, &upos, &cp)) {
                dm_u8 g = '?';
                (void)ascii_to_gsm7(cp, &g);
                septets[scnt++] = g;
            }
             
            dm_u32 total_septets = 7u + scnt;
            pdu[udl_pos] = (dm_u8)total_septets;
            dm_u32 text_bytes = ((scnt * 7u + 1u) + 7u) / 8u;
            if (pos + text_bytes > QCOM_SMS_MAX_PDU_BYTES) return 0;
            memset(pdu + pos, 0, text_bytes);
            for (dm_u32 i = 0; i < scnt; i++) {
                dm_u32 bit = 1u + i * 7u;  
                dm_u32 bidx = bit / 8u;
                dm_u32 sh = bit % 8u;
                pdu[pos + bidx] |= (dm_u8)((septets[i] & 0x7Fu) << sh);
                if (sh > 1u && bidx + 1u < text_bytes) {
                    pdu[pos + bidx + 1u] |= (dm_u8)((septets[i] & 0x7Fu) >> (8u - sh));
                }
            }
            pos += text_bytes;
        } else {
            dm_u32 ubytes = 6u;
            dm_u32 ucnt = 0;
            while (ucnt < 67u && utf8_next_cp(utf8_text, &upos, &cp)) {
                if (cp > 0xFFFFu) cp = '?';
                if (pos + 2u > QCOM_SMS_MAX_PDU_BYTES) break;
                pdu[pos++] = (dm_u8)((cp >> 8) & 0xFFu);
                pdu[pos++] = (dm_u8)(cp & 0xFFu);
                ubytes += 2u;
                ucnt++;
            }
            pdu[udl_pos] = (dm_u8)ubytes;
        }
        lens_out[seq - 1u] = (dm_u16)pos;
    }

    *part_count_out = parts;
    return 1;
}

static char bcd_nibble(dm_u8 n) {
    if (n <= 9u) return (char)('0' + n);
    if (n == 0xAu) return '*';
    if (n == 0xBu) return '#';
    return '\0';
}

static void unpack_gsm7(const dm_u8 *src, dm_u32 src_len, dm_u32 skip_bits, dm_u32 septets,
                        char *out, dm_u32 cap) {
    dm_u32 opos = 0;
    for (dm_u32 i = 0; i < septets; i++) {
        dm_u32 bit = skip_bits + i * 7u;
        dm_u32 bidx = bit / 8u;
        dm_u32 sh = bit % 8u;
        if (bidx >= src_len) break;
        dm_u8 val = (dm_u8)(src[bidx] >> sh);
        if (sh > 1u && bidx + 1u < src_len) {
            val |= (dm_u8)(src[bidx + 1u] << (8u - sh));
        }
        val &= 0x7Fu;
        utf8_append_cp(out, cap, &opos, gsm7_to_cp(val));
    }
    if (opos < cap) out[opos] = '\0';
}

static int tpdu_deliver_looks_valid(const dm_u8 *tpdu, dm_u32 len) {
    if (!tpdu || len < 12u) return 0;
     
    if ((tpdu[0] & 0x03u) != 0x00u) return 0;
    dm_u8 oa_digits = tpdu[1];
    dm_u8 oa_toa = tpdu[2];
    if (oa_digits > 24u) return 0;
    if ((oa_toa & 0x80u) != 0x80u) return 0;  
    dm_u32 oa_bytes = (oa_digits + 1u) / 2u;
    if (3u + oa_bytes + 10u > len) return 0;
     
    const dm_u8 *scts = tpdu + 3u + oa_bytes + 2u;
    for (dm_u32 i = 0; i < 6u; i++) {
        if ((scts[i] & 0x0Fu) > 9u || ((scts[i] >> 4) & 0x0Fu) > 9u) return 0;
    }
    dm_u8 mon = (dm_u8)((scts[1] & 0x0Fu) * 10u + ((scts[1] >> 4) & 0x0Fu));
    dm_u8 day = (dm_u8)((scts[2] & 0x0Fu) * 10u + ((scts[2] >> 4) & 0x0Fu));
    if (mon < 1u || mon > 12u || day < 1u || day > 31u) return 0;
    return 1;
}

int QcomSmsNormalizeDeliverPdu(const dm_u8 *raw, dm_u16 raw_len,
                               dm_u8 *out, dm_u32 out_cap, dm_u16 *out_len) {
    if (!raw || !out || !out_len || raw_len == 0u) return 0;

    dm_u8 sca_len = raw[0];
    if (sca_len == 0u && raw_len > 12u && tpdu_deliver_looks_valid(raw + 1u, (dm_u32)(raw_len - 1u))) {
        if (raw_len > out_cap) return 0;
        memcpy(out, raw, raw_len);
        *out_len = raw_len;
        return 1;
    }
    if (sca_len >= 1u && sca_len <= 12u && (dm_u32)1u + sca_len + 12u <= raw_len &&
        (raw[1] & 0x80u) == 0x80u &&
        tpdu_deliver_looks_valid(raw + 1u + sca_len, (dm_u32)(raw_len - 1u - sca_len))) {
        if (raw_len > out_cap) return 0;
        memcpy(out, raw, raw_len);
        *out_len = raw_len;
        return 1;
    }

    if (tpdu_deliver_looks_valid(raw, raw_len) && (dm_u32)raw_len + 1u <= out_cap) {
        out[0] = 0x00u;
        memcpy(out + 1u, raw, raw_len);
        *out_len = (dm_u16)(raw_len + 1u);
        return 1;
    }

    if (raw_len > out_cap) return 0;
    memcpy(out, raw, raw_len);
    *out_len = raw_len;
    return 1;
}

int QcomSmsDecodeDeliverPdu(const dm_u8 *pdu, dm_u32 pdu_len, QCOM_SMS_DECODED *out) {
    if (!pdu || !out || pdu_len < 12u) return 0;
    memset(out, 0, sizeof(*out));

    dm_u32 pos = 0;
    dm_u8 sca_len = pdu[pos++];
    if (pos + sca_len + 2u > pdu_len) return 0;
    pos += sca_len;

    dm_u8 first = pdu[pos++];
    dm_u8 mti = first & 0x03u;
    if (mti != 0x00u) return 0;  
    out->HasUdh = (first & 0x40u) ? 1u : 0u;

    dm_u8 oa_digits = pdu[pos++];
    if (pos >= pdu_len) return 0;
    dm_u8 oa_toa = pdu[pos++];
    dm_u32 oa_bytes = (oa_digits + 1u) / 2u;
    if (pos + oa_bytes + 10u > pdu_len) return 0;

    if ((oa_toa & 0x70u) == 0x50u) {
         
        dm_u32 septets = (oa_digits * 4u) / 7u;
        unpack_gsm7(pdu + pos, oa_bytes, 0u, septets, out->Sender, sizeof(out->Sender));
    } else {
        dm_u32 sp = 0;
        if ((oa_toa & 0x70u) == 0x10u && sp + 1u < sizeof(out->Sender)) {
            out->Sender[sp++] = '+';
        }
        for (dm_u32 i = 0; i < oa_bytes && sp + 1u < sizeof(out->Sender); i++) {
            char c0 = bcd_nibble(pdu[pos + i] & 0x0Fu);
            if (c0) out->Sender[sp++] = c0;
            if (sp + 1u < sizeof(out->Sender)) {
                char c1 = bcd_nibble((pdu[pos + i] >> 4) & 0x0Fu);
                if (c1) out->Sender[sp++] = c1;
            }
        }
        out->Sender[sp] = '\0';
    }
    pos += oa_bytes;

    pos++;  
    dm_u8 dcs = pdu[pos++];
    out->Dcs = dcs;

    static const char kSep[6] = { '-', '-', ' ', ':', ':', '\0' };
    dm_u32 tp = 0;
    for (dm_u32 i = 0; i < 6u; i++) {
        dm_u8 b = pdu[pos + i];
        out->Timestamp[tp++] = (char)('0' + (b & 0x0Fu));
        out->Timestamp[tp++] = (char)('0' + ((b >> 4) & 0x0Fu));
        if (kSep[i]) out->Timestamp[tp++] = kSep[i];
    }
    out->Timestamp[tp] = '\0';
    pos += 7u;

    if (pos >= pdu_len) return 1;
    dm_u8 udl = pdu[pos++];
    const dm_u8 *ud = pdu + pos;
    dm_u32 ud_avail = pdu_len - pos;

    dm_u8 alphabet = (dcs >> 2) & 0x03u;  
    if ((dcs & 0xF0u) == 0xF0u) alphabet = (dcs & 0x04u) ? 1u : 0u;

    dm_u32 udh_bytes = 0;
    if (out->HasUdh && ud_avail > 0u) {
        udh_bytes = (dm_u32)ud[0] + 1u;
        if (udh_bytes > ud_avail) udh_bytes = ud_avail;
         
        dm_u32 ie = 1u;
        while (ie + 2u <= udh_bytes) {
            dm_u8 iei = ud[ie];
            dm_u8 iel = ud[ie + 1u];
            if (ie + 2u + iel > udh_bytes) break;
            if (iei == 0x00u && iel == 0x03u) {
                out->ConcatRef = ud[ie + 2u];
                out->ConcatTotal = ud[ie + 3u];
                out->ConcatSeq = ud[ie + 4u];
            } else if (iei == 0x08u && iel == 0x04u) {
                out->ConcatRef = (dm_u16)(((dm_u16)ud[ie + 2u] << 8) | ud[ie + 3u]);
                out->ConcatTotal = ud[ie + 4u];
                out->ConcatSeq = ud[ie + 5u];
            }
            ie += 2u + iel;
        }
    }

    if (alphabet == 2u) {
         
        dm_u32 total = udl <= ud_avail ? udl : ud_avail;
        dm_u32 opos = 0;
        for (dm_u32 i = udh_bytes; i + 1u < total; i += 2u) {
            dm_u32 cp = ((dm_u32)ud[i] << 8) | ud[i + 1u];
            utf8_append_cp(out->Text, sizeof(out->Text), &opos, cp);
        }
    } else if (alphabet == 0u) {
         
        dm_u32 skip_septets = udh_bytes ? ((udh_bytes * 8u + 6u) / 7u) : 0u;
        dm_u32 rem_septets = (udl > skip_septets) ? (udl - skip_septets) : 0u;
        unpack_gsm7(ud, ud_avail, skip_septets * 7u, rem_septets, out->Text, sizeof(out->Text));
    } else {
         
        dm_u32 total = udl <= ud_avail ? udl : ud_avail;
        dm_u32 opos = 0;
        for (dm_u32 i = udh_bytes; i < total && opos + 1u < sizeof(out->Text); i++) {
            out->Text[opos++] = (ud[i] >= 0x20u && ud[i] < 0x7Fu) ? (char)ud[i] : '.';
        }
        out->Text[opos] = '\0';
    }
    return 1;
}
