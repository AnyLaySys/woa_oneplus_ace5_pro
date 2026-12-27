#include <stddef.h>
#include "phone_ipc_proto.h"

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int v, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);

typedef struct {
    char *Buf;
    dm_u32 Cap;
    dm_u32 Len;
} JBUF;

static void jb_ch(JBUF *j, char c) {
    if (j->Len + 1u < j->Cap) {
        j->Buf[j->Len++] = c;
        j->Buf[j->Len] = '\0';
    }
}

static void jb_raw(JBUF *j, const char *s) {
    if (!s) return;
    while (*s && j->Len + 1u < j->Cap) j->Buf[j->Len++] = *s++;
    if (j->Cap > 0u) j->Buf[j->Len] = '\0';
}

static void jb_u32(JBUF *j, dm_u32 v) {
    char tmp[16];
    int n = 0;
    if (v == 0u) tmp[n++] = '0';
    else while (v > 0u) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n-- > 0) jb_ch(j, tmp[n]);
}

static void jb_i32(JBUF *j, dm_i32 v) {
    if (v < 0) {
        jb_ch(j, '-');
        dm_u32 mag = (dm_u32)(-(v + 1)) + 1u;
        jb_u32(j, mag);
    } else {
        jb_u32(j, (dm_u32)v);
    }
}

static void jb_bool(JBUF *j, int v) {
    jb_raw(j, v ? "true" : "false");
}

static void jb_str(JBUF *j, const char *s) {
    static const char kHex[] = "0123456789abcdef";
    jb_ch(j, '"');
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            unsigned char c = *p;
            if (c == '"') jb_raw(j, "\\\"");
            else if (c == '\\') jb_raw(j, "\\\\");
            else if (c == '\n') jb_raw(j, "\\n");
            else if (c == '\r') jb_raw(j, "\\r");
            else if (c == '\t') jb_raw(j, "\\t");
            else if (c < 0x20u) {
                jb_raw(j, "\\u00");
                jb_ch(j, kHex[(c >> 4) & 0xFu]);
                jb_ch(j, kHex[c & 0xFu]);
            } else {
                jb_ch(j, (char)c);
            }
        }
    }
    jb_ch(j, '"');
}

static void skip_ws(const char *s, dm_u32 len, dm_u32 *pos) {
    while (*pos < len) {
        char c = s[*pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') (*pos)++;
        else break;
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void append_utf8_cp(char *out, dm_u32 cap, dm_u32 *opos, dm_u32 cp) {
    if (cp < 0x80u) {
        if (*opos + 1u < cap) out[(*opos)++] = (char)cp;
    } else if (cp < 0x800u) {
        if (*opos + 2u < cap) {
            out[(*opos)++] = (char)(0xC0u | (cp >> 6));
            out[(*opos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp < 0x10000u) {
        if (*opos + 3u < cap) {
            out[(*opos)++] = (char)(0xE0u | (cp >> 12));
            out[(*opos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*opos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0x10FFFFu) {
        if (*opos + 4u < cap) {
            out[(*opos)++] = (char)(0xF0u | (cp >> 18));
            out[(*opos)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[(*opos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*opos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    if (cap > 0u) out[*opos] = '\0';
}

static int parse_json_string(const char *s, dm_u32 len, dm_u32 *pos, char *out, dm_u32 out_cap) {
    skip_ws(s, len, pos);
    if (*pos >= len || s[*pos] != '"') return 0;
    (*pos)++;
    dm_u32 opos = 0;
    if (out && out_cap > 0u) out[0] = '\0';

    while (*pos < len) {
        char c = s[(*pos)++];
        if (c == '"') return 1;
        if (out && opos + 1u >= out_cap) return 0;
        if (c == '\\') {
            if (*pos >= len) return 0;
            char e = s[(*pos)++];
            if (e == '"' || e == '\\' || e == '/') {
                if (out && opos + 1u < out_cap) { out[opos++] = e; out[opos] = '\0'; }
            } else if (e == 'n') {
                if (out && opos + 1u < out_cap) { out[opos++] = '\n'; out[opos] = '\0'; }
            } else if (e == 'r') {
                if (out && opos + 1u < out_cap) { out[opos++] = '\r'; out[opos] = '\0'; }
            } else if (e == 't') {
                if (out && opos + 1u < out_cap) { out[opos++] = '\t'; out[opos] = '\0'; }
            } else if (e == 'u' && *pos + 4u <= len) {
                int h0 = hex_val(s[*pos]), h1 = hex_val(s[*pos + 1u]),
                    h2 = hex_val(s[*pos + 2u]), h3 = hex_val(s[*pos + 3u]);
                if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return 0;
                *pos += 4u;
                dm_u32 cp = (dm_u32)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                if (cp >= 0xD800u && cp <= 0xDBFFu && *pos + 6u <= len &&
                    s[*pos] == '\\' && s[*pos + 1u] == 'u') {
                    int l0 = hex_val(s[*pos + 2u]), l1 = hex_val(s[*pos + 3u]),
                        l2 = hex_val(s[*pos + 4u]), l3 = hex_val(s[*pos + 5u]);
                    if (l0 >= 0 && l1 >= 0 && l2 >= 0 && l3 >= 0) {
                        dm_u32 low = (dm_u32)((l0 << 12) | (l1 << 8) | (l2 << 4) | l3);
                        if (low >= 0xDC00u && low <= 0xDFFFu) {
                            *pos += 6u;
                            cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                        }
                    }
                }
                if (out) {
                    dm_u32 before = opos;
                    if (!cp || (cp >= 0xD800u && cp <= 0xDFFFu)) return 0;
                    append_utf8_cp(out, out_cap, &opos, cp);
                    if (opos == before) return 0;
                }
            } else {
                return 0;
            }
        } else {
            if (out && opos + 1u < out_cap) { out[opos++] = c; out[opos] = '\0'; }
        }
    }
    return 0;
}

static int parse_json_u32(const char *s, dm_u32 len, dm_u32 *pos, dm_u32 *val_out) {
    skip_ws(s, len, pos);
    if (*pos >= len || s[*pos] < '0' || s[*pos] > '9') return 0;
    dm_u32 v = 0;
    while (*pos < len && s[*pos] >= '0' && s[*pos] <= '9') {
        v = v * 10u + (dm_u32)(s[*pos] - '0');
        (*pos)++;
    }
    *val_out = v;
    return 1;
}

static int parse_json_bool(const char *s, dm_u32 len, dm_u32 *pos, int *val_out) {
    skip_ws(s, len, pos);
    if (*pos + 4u <= len && s[*pos] == 't' && s[*pos + 1u] == 'r' && s[*pos + 2u] == 'u' && s[*pos + 3u] == 'e') {
        *pos += 4u; *val_out = 1; return 1;
    }
    if (*pos + 5u <= len && s[*pos] == 'f' && s[*pos + 1u] == 'a' && s[*pos + 2u] == 'l' && s[*pos + 3u] == 's' && s[*pos + 4u] == 'e') {
        *pos += 5u; *val_out = 0; return 1;
    }
    return 0;
}

static int skip_json_value(const char *s, dm_u32 len, dm_u32 *pos) {
    skip_ws(s, len, pos);
    if (*pos >= len) return 0;
    char c = s[*pos];
    if (c == '"') return parse_json_string(s, len, pos, NULL, 0u);
    if (c == '{' || c == '[') {
        char open = c, close = (c == '{') ? '}' : ']';
        int depth = 1;
        (*pos)++;
        while (*pos < len && depth > 0) {
            if (s[*pos] == '"') {
                if (!parse_json_string(s, len, pos, NULL, 0u)) return 0;
            } else {
                if (s[*pos] == open) depth++;
                else if (s[*pos] == close) depth--;
                (*pos)++;
            }
        }
        return depth == 0;
    }
    while (*pos < len) {
        c = s[*pos];
        if (c == ',' || c == '}' || c == ']' || c == ' ' || c == '\t' || c == '\r' || c == '\n') break;
        (*pos)++;
    }
    return 1;
}

int TelephonyParseReq(const char *line, dm_u32 len, TELEPHONY_REQ *out) {
    if (!line || !out || len == 0u) return 0;
    memset(out, 0, sizeof(*out));
    dm_u32 pos = 0;
    skip_ws(line, len, &pos);
    if (pos >= len || line[pos] != '{') return 0;
    pos++;

    while (pos < len) {
        skip_ws(line, len, &pos);
        if (pos < len && line[pos] == '}') {
            return out->Cmd != TELEPHONY_CMD_NONE ? 1 : 0;
        }
        char key[32];
        if (!parse_json_string(line, len, &pos, key, sizeof(key))) return 0;
        skip_ws(line, len, &pos);
        if (pos >= len || line[pos] != ':') return 0;
        pos++;
        skip_ws(line, len, &pos);

        if (strcmp(key, "id") == 0) {
            dm_u32 v = 0;
            if (!parse_json_u32(line, len, &pos, &v)) return 0;
            out->Id = v;
        } else if (strcmp(key, "cmd") == 0) {
            char cmd[32];
            if (!parse_json_string(line, len, &pos, cmd, sizeof(cmd))) return 0;
            if (strcmp(cmd, "ping") == 0) out->Cmd = TELEPHONY_CMD_PING;
            else if (strcmp(cmd, "get_state") == 0) out->Cmd = TELEPHONY_CMD_GET_STATE;
            else if (strcmp(cmd, "dial") == 0) out->Cmd = TELEPHONY_CMD_DIAL;
            else if (strcmp(cmd, "answer") == 0) out->Cmd = TELEPHONY_CMD_ANSWER;
            else if (strcmp(cmd, "hangup") == 0) out->Cmd = TELEPHONY_CMD_HANGUP;
            else if (strcmp(cmd, "dtmf") == 0) out->Cmd = TELEPHONY_CMD_DTMF;
            else if (strcmp(cmd, "send_sms") == 0) out->Cmd = TELEPHONY_CMD_SEND_SMS;
            else if (strcmp(cmd, "switch_slot") == 0) out->Cmd = TELEPHONY_CMD_SWITCH_SLOT;
            else if (strcmp(cmd, "set_audio") == 0) out->Cmd = TELEPHONY_CMD_SET_AUDIO;
            else if (strcmp(cmd, "sms_sync") == 0) out->Cmd = TELEPHONY_CMD_SMS_SYNC;
            else if (strcmp(cmd, "sms_ack") == 0) out->Cmd = TELEPHONY_CMD_SMS_ACK;
            else if (strcmp(cmd, "refresh_calls") == 0) out->Cmd = TELEPHONY_CMD_REFRESH_CALLS;
        } else if (strcmp(key, "receipt") == 0) {
            if (!parse_json_u32(line, len, &pos, &out->Receipt)) return 0;
        } else if (strcmp(key, "slot") == 0) {
            dm_u32 v = 0;
            if (!parse_json_u32(line, len, &pos, &v)) return 0;
            if (v >= TELEPHONY_MAX_SIMS) return 0;
            out->Slot = (dm_u8)v;
        } else if (strcmp(key, "call_id") == 0) {
            dm_u32 v = 0;
            if (!parse_json_u32(line, len, &pos, &v)) return 0;
            out->CallId = (dm_u8)(v & 0xFFu);
        } else if (strcmp(key, "number") == 0 || strcmp(key, "to") == 0) {
            if (!parse_json_string(line, len, &pos, out->Number, sizeof(out->Number))) return 0;
        } else if (strcmp(key, "digit") == 0 || strcmp(key, "digits") == 0 || strcmp(key, "text") == 0) {
            if (!parse_json_string(line, len, &pos, out->Text, sizeof(out->Text))) return 0;
        } else if (strcmp(key, "route") == 0) {
            if (!parse_json_string(line, len, &pos, out->Route, sizeof(out->Route))) return 0;
        } else if (strcmp(key, "mute") == 0) {
            int bv = 0;
            if (!parse_json_bool(line, len, &pos, &bv)) return 0;
            out->Mute = bv ? 1u : 0u;
            out->HasMute = 1u;
        } else {
            if (!skip_json_value(line, len, &pos)) return 0;
        }

        skip_ws(line, len, &pos);
        if (pos < len && line[pos] == ',') {
            pos++;
        } else if (pos < len && line[pos] == '}') {
            return out->Cmd != TELEPHONY_CMD_NONE ? 1 : 0;
        } else {
            return 0;
        }
    }
    return 0;
}

static void jb_call_obj(JBUF *j, dm_u8 slot, const QCOM_VOICE_CALL_INFO *c) {
    jb_raw(j, "{\"slot\":"); jb_u32(j, slot);
    jb_raw(j, ",\"call_id\":"); jb_u32(j, c->CallId);
    jb_raw(j, ",\"state\":"); jb_str(j, QcomVoiceStateName(c->State));
    jb_raw(j, ",\"state_code\":"); jb_u32(j, c->State);
    jb_raw(j, ",\"direction\":"); jb_str(j, QcomVoiceDirectionName(c->Direction));
    jb_raw(j, ",\"mode\":"); jb_str(j, QcomVoiceModeName(c->Mode));
    jb_raw(j, ",\"number\":"); jb_str(j, c->Number);
    jb_raw(j, ",\"multiparty\":"); jb_bool(j, c->Multiparty != 0u);
    jb_raw(j, ",\"end_reason\":"); jb_u32(j, c->EndReason);
    jb_ch(j, '}');
}

dm_u32 TelephonyFormatResp(char *out, dm_u32 cap, dm_u32 id, int ok, const char *err,
                           dm_u32 call_id, dm_u32 msg_id, dm_u32 parts) {
    if (!out || cap < 32u) return 0;
    JBUF j = { out, cap, 0 };
    jb_raw(&j, "{\"type\":\"resp\",\"id\":"); jb_u32(&j, id);
    jb_raw(&j, ",\"ok\":"); jb_bool(&j, ok);
    if (err && err[0]) {
        jb_raw(&j, ",\"error\":"); jb_str(&j, err);
    }
    if (call_id > 0u) {
        jb_raw(&j, ",\"call_id\":"); jb_u32(&j, call_id);
    }
    if (msg_id > 0u) {
        jb_raw(&j, ",\"msg_id\":"); jb_u32(&j, msg_id);
    }
    if (parts > 0u) {
        jb_raw(&j, ",\"parts\":"); jb_u32(&j, parts);
    }
    jb_raw(&j, "}\n");
    return j.Len;
}

dm_u32 TelephonyFormatState(char *out, dm_u32 cap, int is_event, dm_u32 req_id,
                            const TELEPHONY_STATE_SNAPSHOT *st) {
    if (!out || !st || cap < 64u) return 0;
    JBUF j = { out, cap, 0 };
    if (is_event) {
        jb_raw(&j, "{\"type\":\"event\",\"event\":\"state_changed\"");
    } else {
        jb_raw(&j, "{\"type\":\"resp\",\"id\":"); jb_u32(&j, req_id);
        jb_raw(&j, ",\"ok\":true");
    }
    jb_raw(&j, ",\"active_slot\":"); jb_u32(&j, st->ActiveSlot);
    jb_raw(&j, ",\"data_subscription\":"); jb_u32(&j, st->DataSubscription);
    jb_raw(&j, ",\"data_connected\":"); jb_bool(&j, st->DataConnected != 0);
    jb_raw(&j, ",\"voice_ready\":"); jb_bool(&j, st->VoiceReady != 0u);
    jb_raw(&j, ",\"sms_ready\":"); jb_bool(&j, st->SmsReady != 0u);
    jb_raw(&j, ",\"audio\":{\"route\":"); jb_str(&j, st->AudioRoute[0] ? st->AudioRoute : "earpiece");
    jb_raw(&j, ",\"mute\":"); jb_bool(&j, st->AudioMute != 0u);
    jb_raw(&j, ",\"ready\":"); jb_bool(&j, st->AudioReady != 0u);
    jb_raw(&j, "},\"sims\":[");
    for (dm_u32 i = 0; i < TELEPHONY_MAX_SIMS; i++) {
        const TELEPHONY_SIM_SNAPSHOT *s = &st->Sims[i];
        if (i > 0u) jb_ch(&j, ',');
        jb_raw(&j, "{\"slot\":"); jb_u32(&j, s->Slot);
        jb_raw(&j, ",\"active\":"); jb_bool(&j, s->Active != 0u);
        jb_raw(&j, ",\"present\":"); jb_bool(&j, s->Present != 0u);
        jb_raw(&j, ",\"ready\":"); jb_bool(&j, s->Ready != 0u);
        jb_raw(&j, ",\"registered\":"); jb_bool(&j, s->Registered != 0u);
        jb_raw(&j, ",\"voice_ready\":"); jb_bool(&j, s->VoiceReady != 0u);
        jb_raw(&j, ",\"sms_ready\":"); jb_bool(&j, s->SmsReady != 0u);
        if (s->Ready) { jb_raw(&j, ",\"subscription\":"); jb_u32(&j, s->Subscription); }
        jb_raw(&j, ",\"iccid\":"); jb_str(&j, s->Iccid);
        jb_raw(&j, ",\"plmn\":"); jb_str(&j, s->Plmn);
        jb_raw(&j, ",\"carrier\":"); jb_str(&j, s->Carrier);
        jb_raw(&j, ",\"home_carrier\":"); jb_str(&j, s->HomeCarrier);
        jb_raw(&j, ",\"home_plmn\":"); jb_str(&j, s->HomePlmn);
        jb_raw(&j, ",\"rat\":"); jb_str(&j, s->Rat);
        jb_raw(&j, ",\"signal_pct\":"); jb_u32(&j, s->SignalPct);
        jb_raw(&j, ",\"rsrp_dbm\":"); jb_i32(&j, s->RsrpDbm);
        jb_raw(&j, ",\"ims_reg\":"); jb_u32(&j, s->ImsReg);
        jb_raw(&j, ",\"ims_sms\":"); jb_u32(&j, s->ImsSms);
        jb_raw(&j, ",\"ims_voip\":"); jb_u32(&j, s->ImsVoip);
        jb_ch(&j, '}');
    }
    jb_raw(&j, "],\"calls\":[");
    for (dm_u32 i = 0; i < st->CallCount && i < TELEPHONY_MAX_SIMS * QCOM_VOICE_MAX_CALLS; i++) {
        if (i > 0u) jb_ch(&j, ',');
        jb_call_obj(&j, st->CallSlot[i], &st->Calls[i]);
    }
    jb_raw(&j, "]}\n");
    return j.Len;
}

dm_u32 TelephonyFormatCallEvent(char *out, dm_u32 cap, dm_u8 slot,
                                const QCOM_VOICE_CALL_INFO *calls, dm_u32 count) {
    if (!out || cap < 64u) return 0;
    JBUF j = { out, cap, 0 };
    jb_raw(&j, "{\"type\":\"event\",\"event\":\"call_status\",\"slot\":");
    jb_u32(&j, slot);
    jb_raw(&j, ",\"calls\":[");
    for (dm_u32 i = 0; i < count && i < QCOM_VOICE_MAX_CALLS; i++) {
        if (i > 0u) jb_ch(&j, ',');
        jb_call_obj(&j, slot, &calls[i]);
    }
    jb_raw(&j, "]}\n");
    return j.Len;
}

dm_u32 TelephonyFormatSmsEvent(char *out, dm_u32 cap, dm_u8 slot, const char *iccid,
                               const char *from, const char *text, const char *timestamp,
                               int on_ims, dm_u16 concat_ref, dm_u8 concat_seq, dm_u8 concat_total, dm_u32 receipt) {
    if (!out || cap < 64u) return 0;
    JBUF j = { out, cap, 0 };
    jb_raw(&j, "{\"type\":\"event\",\"event\":\"sms_received\",\"slot\":"); jb_u32(&j, slot);
    jb_raw(&j, ",\"iccid\":"); jb_str(&j, iccid);
    jb_raw(&j, ",\"from\":"); jb_str(&j, from);
    jb_raw(&j, ",\"text\":"); jb_str(&j, text);
    jb_raw(&j, ",\"timestamp\":"); jb_str(&j, timestamp);
    jb_raw(&j, ",\"ims\":"); jb_bool(&j, on_ims);
    jb_raw(&j, ",\"concat_ref\":"); jb_u32(&j, concat_ref);
    jb_raw(&j, ",\"concat_seq\":"); jb_u32(&j, concat_seq);
    jb_raw(&j, ",\"concat_total\":"); jb_u32(&j, concat_total);
    jb_raw(&j, ",\"receipt\":"); jb_u32(&j, receipt);
    jb_raw(&j, "}\n");
    return j.Len;
}
