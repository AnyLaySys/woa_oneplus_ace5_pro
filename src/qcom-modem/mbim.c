#include "mbim.h"
#include <stddef.h>

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int v, size_t n);
int memcmp(const void *a, const void *b, size_t n);

const dm_u8 QCOM_MBIM_UUID_BASIC_CONNECT[16] = {
    0xA2, 0x89, 0xCC, 0x33, 0xBC, 0xBB, 0x8B, 0x4F,
    0xB6, 0xB0, 0x13, 0x3E, 0xC2, 0xAA, 0xE6, 0xDF
};
const dm_u8 QCOM_MBIM_UUID_SMS[16] = {
    0x53, 0x3F, 0xBE, 0xEB, 0x14, 0xFE, 0x44, 0x67,
    0x9F, 0x90, 0x33, 0xA2, 0x23, 0xE5, 0x6C, 0x3F
};
const dm_u8 QCOM_MBIM_UUID_MS_BC_EXT[16] = {
    0x3D, 0x01, 0xDC, 0xC5, 0xFE, 0xF5, 0x4D, 0x05,
    0x0D, 0x3A, 0xBE, 0xF7, 0x05, 0x8E, 0x9A, 0xAF
};
const dm_u8 QCOM_MBIM_UUID_CONTEXT_INTERNET[16] = {
    0x7E, 0x5E, 0x2A, 0x7E, 0x4E, 0x6F, 0x72, 0x72,
    0x73, 0x6B, 0x65, 0x6E, 0x7E, 0x5E, 0x2A, 0x7E
};

static dm_u16 rd16_le(const dm_u8 *p) {
    return (dm_u16)((dm_u16)p[0] | ((dm_u16)p[1] << 8));
}

static dm_u32 rd32_le(const dm_u8 *p) {
    return (dm_u32)p[0] | ((dm_u32)p[1] << 8) | ((dm_u32)p[2] << 16) | ((dm_u32)p[3] << 24);
}

static void wr16_le(dm_u8 *p, dm_u16 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
}

static void wr32_le(dm_u8 *p, dm_u32 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
    p[2] = (dm_u8)((v >> 16) & 0xFFu);
    p[3] = (dm_u8)((v >> 24) & 0xFFu);
}

static void wr64_le(dm_u8 *p, dm_u64 v) {
    wr32_le(p, (dm_u32)(v & 0xFFFFFFFFu));
    wr32_le(p + 4u, (dm_u32)(v >> 32));
}

static void wr32_be(dm_u8 *p, dm_u32 host_v) {
    p[0] = (dm_u8)((host_v >> 24) & 0xFFu);
    p[1] = (dm_u8)((host_v >> 16) & 0xFFu);
    p[2] = (dm_u8)((host_v >> 8) & 0xFFu);
    p[3] = (dm_u8)(host_v & 0xFFu);
}

static dm_u32 align4(dm_u32 v) {
    return (v + 3u) & ~3u;
}

static dm_u32 str_len(const char *s) {
    dm_u32 n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static void str_copy(char *dst, dm_u32 cap, const char *src) {
    if (!dst || cap == 0u) return;
    dm_u32 i = 0;
    if (src) {
        while (src[i] && i + 1u < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static int str_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return *a == *b;
}

static int mbim_append_utf16_max(dm_u8 *buf, dm_u32 cap, dm_u32 *pos, const char *ascii, dm_u32 max_chars, dm_u32 *out_off, dm_u32 *out_sz) {
    dm_u32 n = str_len(ascii);
    if (max_chars > 0u && n > max_chars) n = max_chars;
    if (n == 0u) {
        *out_off = 0u;
        *out_sz = 0u;
        return 1;
    }
    dm_u32 p = align4(*pos);
    dm_u32 bytes = n * 2u;
    if (p + align4(bytes) > cap) {
        *out_off = 0u;
        *out_sz = 0u;
        return 0;
    }
    if (p > *pos) memset(buf + *pos, 0, p - *pos);
    for (dm_u32 i = 0; i < n; i++) {
        buf[p + i * 2u] = (dm_u8)(ascii[i] & 0x7Fu);
        buf[p + i * 2u + 1u] = 0u;
    }
    dm_u32 end = align4(p + bytes);
    if (end > p + bytes) memset(buf + p + bytes, 0, end - (p + bytes));
    *out_off = p;
    *out_sz = bytes;
    *pos = end;
    return 1;
}

static int mbim_append_utf16(dm_u8 *buf, dm_u32 cap, dm_u32 *pos, const char *ascii, dm_u32 *out_off, dm_u32 *out_sz) {
    return mbim_append_utf16_max(buf, cap, pos, ascii, 0u, out_off, out_sz);
}

static void mbim_read_utf16(const dm_u8 *buf, dm_u32 len, dm_u32 off, dm_u32 sz, char *dst, dm_u32 dst_cap) {
    if (!dst || dst_cap == 0u) return;
    dst[0] = '\0';
    if (!buf || sz == 0u || off > len || sz > len - off) return;
    dm_u32 chars = sz / 2u;
    dm_u32 k = 0;
    for (dm_u32 i = 0; i < chars && k + 1u < dst_cap; i++) {
        dm_u16 ch = rd16_le(buf + off + i * 2u);
        if (ch == 0u) break;
        dst[k++] = (ch < 128u) ? (char)ch : '?';
    }
    dst[k] = '\0';
}

void QcomMbimStateInit(QCOM_MBIM_STATE *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->HostMbimVer = 0x0100u;
    st->HostMbimExtVer = 0x0200u;
    str_copy(st->HardwareInfo, sizeof(st->HardwareInfo), "OnePlus Ace 5 Pro SM8750-AB");
    str_copy(st->FirmwareInfo, sizeof(st->FirmwareInfo), "MPSS.DE.7.0");
    st->SlotCount = 2u;
    st->ActiveSlot = 0u;
    st->SlotStates[0] = QCOM_MBIM_SLOT_NOT_READY;
    st->SlotStates[1] = QCOM_MBIM_SLOT_OFF_EMPTY;
    st->HwRadioState = 1u;
    st->SwRadioState = 0u;
    st->RegisterState = QCOM_MBIM_REG_DEREGISTERED;
    st->RegisterMode = 1u;  
    st->PacketState = QCOM_MBIM_PS_DETACHED;
    st->UplinkSpeed = 500000000ULL;
    st->DownlinkSpeed = 2500000000ULL;
    st->Rssi = 99u;
    st->ErrorRate = 99u;
    st->SignalInterval = 5u;
    st->RssiThreshold = 2u;
    st->ActivationState = QCOM_MBIM_ACT_DEACTIVATED;
    st->IpType = 1u;
    st->Mtu = 1500u;
    st->SmsReady = 1u;
    st->SmsNextIndex = 1u;
}

static int sms_flag_matches(dm_u32 flag, dm_u32 target_index, dm_u32 msg_index, dm_u8 msg_status) {
    switch (flag) {
    case QCOM_MBIM_SMS_FLAG_ALL:   return 1;
    case QCOM_MBIM_SMS_FLAG_INDEX: return (msg_index == target_index) ? 1 : 0;
    case QCOM_MBIM_SMS_FLAG_NEW:   return (msg_status == QCOM_MBIM_SMS_STATUS_NEW) ? 1 : 0;
    case QCOM_MBIM_SMS_FLAG_OLD:   return (msg_status == QCOM_MBIM_SMS_STATUS_OLD) ? 1 : 0;
    case QCOM_MBIM_SMS_FLAG_SENT:  return (msg_status == QCOM_MBIM_SMS_STATUS_SENT) ? 1 : 0;
    case QCOM_MBIM_SMS_FLAG_DRAFT: return (msg_status == QCOM_MBIM_SMS_STATUS_DRAFT) ? 1 : 0;
    default: return 0;
    }
}

dm_u32 QcomMbimSmsStoreAdd(QCOM_MBIM_STATE *st, dm_u8 status, dm_u8 modem_storage,
                           dm_u32 modem_index, const dm_u8 *pdu, dm_u16 pdu_len) {
    if (!st || !pdu || pdu_len == 0u || pdu_len > QCOM_MBIM_SMS_MAX_PDU) return 0u;
     
    if (modem_storage != 0xFFu) {
        for (dm_u32 i = 0; i < QCOM_MBIM_SMS_MAX_SLOTS; i++) {
            if (st->Sms[i].Used && st->Sms[i].ModemStorage == modem_storage &&
                st->Sms[i].ModemIndex == modem_index) {
                st->Sms[i].Status = status;
                st->Sms[i].PduLen = pdu_len;
                memcpy(st->Sms[i].Pdu, pdu, pdu_len);
                return st->Sms[i].Index;
            }
        }
    }
    dm_u32 slot = QCOM_MBIM_SMS_MAX_SLOTS;
    for (dm_u32 i = 0; i < QCOM_MBIM_SMS_MAX_SLOTS; i++) {
        if (!st->Sms[i].Used) { slot = i; break; }
    }
    if (slot == QCOM_MBIM_SMS_MAX_SLOTS) {
         
        slot = 0u;
        for (dm_u32 i = 1u; i < QCOM_MBIM_SMS_MAX_SLOTS; i++) {
            if (st->Sms[i].Index < st->Sms[slot].Index) slot = i;
        }
    }
    if (st->SmsNextIndex == 0u) st->SmsNextIndex = 1u;
    dm_u32 idx = st->SmsNextIndex++;
    st->Sms[slot].Used = 1u;
    st->Sms[slot].Status = status;
    st->Sms[slot].ModemStorage = modem_storage;
    st->Sms[slot].Index = idx;
    st->Sms[slot].ModemIndex = modem_index;
    st->Sms[slot].PduLen = pdu_len;
    memcpy(st->Sms[slot].Pdu, pdu, pdu_len);
    if (status == QCOM_MBIM_SMS_STATUS_NEW) {
        st->SmsLastNewIndex = idx;
    }
    return idx;
}

void QcomMbimSmsStoreDeleteLocal(QCOM_MBIM_STATE *st, dm_u32 flag, dm_u32 index) {
    if (!st) return;
    for (dm_u32 i = 0; i < QCOM_MBIM_SMS_MAX_SLOTS; i++) {
        if (st->Sms[i].Used && sms_flag_matches(flag, index, st->Sms[i].Index, st->Sms[i].Status)) {
            st->Sms[i].Used = 0u;
            st->Sms[i].PduLen = 0u;
        }
    }
}

dm_u32 QcomMbimRsrpToRssi(dm_i32 rsrp_dbm) {
    if (rsrp_dbm >= 0 || rsrp_dbm < -140) return 99u;
     
    dm_i32 v = ((rsrp_dbm + 125) * 31) / 60;
    if (v < 0) v = 0;
    if (v > 31) v = 31;
    return (dm_u32)v;
}

const char *QcomMbimDefaultApnForPlmn(const char *plmn) {
    if (!plmn || !plmn[0]) return "ctnet";
    if (str_eq(plmn, "46003") || str_eq(plmn, "46005") || str_eq(plmn, "46011")) return "ctnet";
    if (str_eq(plmn, "46000") || str_eq(plmn, "46002") || str_eq(plmn, "46004") ||
        str_eq(plmn, "46007") || str_eq(plmn, "46008")) return "cmnet";
    if (str_eq(plmn, "46001") || str_eq(plmn, "46006") || str_eq(plmn, "46009")) return "3gnet";
    if (str_eq(plmn, "46015")) return "cbnnet";
    return "internet";
}

const char *QcomMbimProviderNameForPlmn(const char *plmn) {
    if (!plmn || !plmn[0]) return "";
    if (str_eq(plmn, "46003") || str_eq(plmn, "46005") || str_eq(plmn, "46011")) return "China Telecom";
    if (str_eq(plmn, "46000") || str_eq(plmn, "46002") || str_eq(plmn, "46004") ||
        str_eq(plmn, "46007") || str_eq(plmn, "46008")) return "China Mobile";
    if (str_eq(plmn, "46001") || str_eq(plmn, "46006") || str_eq(plmn, "46009")) return "China Unicom";
    if (str_eq(plmn, "46015")) return "China Broadnet";
    return plmn;
}

static dm_u32 encode_device_caps(const QCOM_MBIM_STATE *st, int is_v2, dm_u8 *info, dm_u32 cap) {
    dm_u32 hdr = is_v2 ? 68u : 64u;
    if (cap < hdr) return 0u;
    memset(info, 0, hdr);
    wr32_le(info + 0u, 1u);           
    wr32_le(info + 4u, 1u);           
    wr32_le(info + 8u, 1u);           
    wr32_le(info + 12u, 2u);          
    wr32_le(info + 16u, QCOM_MBIM_DC_LTE | QCOM_MBIM_DC_5G);
    wr32_le(info + 20u, 0x00000003u); 
    wr32_le(info + 24u, 0x00000001u); 
    wr32_le(info + 28u, 4u);          
    if (is_v2) {
        wr32_le(info + 64u, 0u);      
    }
    dm_u32 pos = hdr;
    dm_u32 off = 0, sz = 0;
     
    mbim_append_utf16_max(info, cap, &pos, st->DeviceId, 18u, &off, &sz);
    wr32_le(info + 40u, off); wr32_le(info + 44u, sz);
    mbim_append_utf16_max(info, cap, &pos, st->FirmwareInfo, 30u, &off, &sz);
    wr32_le(info + 48u, off); wr32_le(info + 52u, sz);
    mbim_append_utf16_max(info, cap, &pos, st->HardwareInfo, 30u, &off, &sz);
    wr32_le(info + 56u, off); wr32_le(info + 60u, sz);
    return pos;
}

static dm_u32 encode_subscriber_ready(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (cap < 28u) return 0u;
    memset(info, 0, 28u);
    wr32_le(info + 0u, st->ReadyState);
    wr32_le(info + 20u, 0u);  
    wr32_le(info + 24u, 0u);  
    dm_u32 pos = 28u;
    dm_u32 off = 0, sz = 0;
    mbim_append_utf16_max(info, cap, &pos, st->SubscriberId, 15u, &off, &sz);
    wr32_le(info + 4u, off); wr32_le(info + 8u, sz);
    mbim_append_utf16_max(info, cap, &pos, st->SimIccId, 20u, &off, &sz);
    wr32_le(info + 12u, off); wr32_le(info + 16u, sz);
    return pos;
}

static dm_u32 encode_radio_state(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (cap < 8u) return 0u;
    wr32_le(info + 0u, st->HwRadioState);
    wr32_le(info + 4u, st->SwRadioState);
    return 8u;
}

static dm_u32 encode_pin(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (cap < 12u) return 0u;
    wr32_le(info + 0u, st->PinState ? 2u : 0u);           
    wr32_le(info + 4u, st->PinState ? 1u : 0u);           
    wr32_le(info + 8u, st->PinState ? 3u : 0xFFFFFFFFu);  
    return 12u;
}

static dm_u32 encode_pin_list(dm_u8 *info, dm_u32 cap) {
    if (cap < 160u) return 0u;
    memset(info, 0, 160u);
     
    wr32_le(info + 0u, 2u);
    wr32_le(info + 4u, 1u);
    wr32_le(info + 8u, 4u);
    wr32_le(info + 12u, 8u);
    return 160u;
}

static dm_u32 encode_provider(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (cap < 32u) return 0u;
    memset(info, 0, 32u);
    dm_u32 pstate = (st->RegisterState == QCOM_MBIM_REG_HOME) ? (0x02u | 0x10u) : 0x02u;
    wr32_le(info + 8u, pstate);
    wr32_le(info + 20u, 1u);  
    wr32_le(info + 24u, st->Rssi);
    wr32_le(info + 28u, st->ErrorRate);
    dm_u32 pos = 32u;
    dm_u32 off = 0, sz = 0;
    const char *pname = st->ProviderName[0] ? st->ProviderName : QcomMbimProviderNameForPlmn(st->ProviderId);
    mbim_append_utf16_max(info, cap, &pos, st->ProviderId, 6u, &off, &sz);
    wr32_le(info + 0u, off); wr32_le(info + 4u, sz);
    mbim_append_utf16_max(info, cap, &pos, pname, 20u, &off, &sz);
    wr32_le(info + 12u, off); wr32_le(info + 16u, sz);
    return pos;
}

static dm_u32 encode_provider_list(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (!st->ProviderId[0]) {
        if (cap < 4u) return 0u;
        wr32_le(info + 0u, 0u);
        return 4u;
    }
    if (cap < 12u + 32u) return 0u;
    wr32_le(info + 0u, 1u);  
    dm_u32 plen = encode_provider(st, info + 12u, cap - 12u);
    if (!plen) return 0u;
    wr32_le(info + 4u, 12u);
    wr32_le(info + 8u, plen);
    return 12u + plen;
}

static dm_u32 encode_register_state(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
     
    dm_u32 hdr = (st->HostMbimExtVer >= 0x0200u) ? 52u : 48u;
    if (cap < hdr) return 0u;
    memset(info, 0, hdr);
    int registered = (st->RegisterState == QCOM_MBIM_REG_HOME ||
                      st->RegisterState == QCOM_MBIM_REG_ROAMING ||
                      st->RegisterState == QCOM_MBIM_REG_PARTNER) ? 1 : 0;
    dm_u32 avail_dc = 0u;
    if (registered) {
        if (st->DataClass == QCOM_MBIM_DC_5G) avail_dc = QCOM_MBIM_DC_LTE | QCOM_MBIM_DC_5G;
        else avail_dc = st->DataClass;
    }
    wr32_le(info + 0u, 0u);  
    wr32_le(info + 4u, st->RegisterState);
    wr32_le(info + 8u, st->RegisterMode ? st->RegisterMode : 1u);
    wr32_le(info + 12u, avail_dc);
    wr32_le(info + 16u, registered ? 1u : 0u);  
    wr32_le(info + 44u, registered ? 0x00000002u : 0u);  
    if (hdr >= 52u) {
        wr32_le(info + 48u, QCOM_MBIM_DC_LTE | QCOM_MBIM_DC_5G);  
    }
    dm_u32 pos = hdr;
    dm_u32 off = 0, sz = 0;
    const char *pname = st->ProviderName[0] ? st->ProviderName : QcomMbimProviderNameForPlmn(st->ProviderId);
    mbim_append_utf16_max(info, cap, &pos, st->ProviderId, 6u, &off, &sz);
    wr32_le(info + 20u, off); wr32_le(info + 24u, sz);
    mbim_append_utf16_max(info, cap, &pos, pname, 20u, &off, &sz);
    wr32_le(info + 28u, off); wr32_le(info + 32u, sz);
    return pos;
}

static dm_u32 encode_packet_service(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    dm_u32 sz = (st->HostMbimExtVer >= 0x0200u) ? 32u : 28u;
    if (cap < sz) return 0u;
    memset(info, 0, sz);
    wr32_le(info + 0u, 0u);  
    wr32_le(info + 4u, st->PacketState);
    wr32_le(info + 8u, st->DataClass);
    wr64_le(info + 12u, st->PacketState == QCOM_MBIM_PS_ATTACHED ? st->UplinkSpeed : 0ULL);
    wr64_le(info + 20u, st->PacketState == QCOM_MBIM_PS_ATTACHED ? st->DownlinkSpeed : 0ULL);
    if (sz >= 32u) {
        dm_u32 fr = (st->DataClass == QCOM_MBIM_DC_5G_SA || st->DataClass == QCOM_MBIM_DC_5G_NSA)
            ? (st->FrequencyRange ? st->FrequencyRange : 1u) : 0u;
        wr32_le(info + 28u, fr);
    }
    return sz;
}

static dm_u32 encode_signal_state(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    int ext2 = (st->HostMbimExtVer >= 0x0200u) ? 1 : 0;
    dm_u32 hdr = ext2 ? 28u : 20u;
    if (cap < hdr) return 0u;
    memset(info, 0, hdr);
    wr32_le(info + 0u, st->Rssi);
    wr32_le(info + 4u, st->ErrorRate);
    wr32_le(info + 8u, st->SignalInterval ? st->SignalInterval : 5u);
    wr32_le(info + 12u, st->RssiThreshold ? st->RssiThreshold : 2u);
    wr32_le(info + 16u, 0xFFFFFFFFu);  
    if (!ext2) return 20u;

    if (st->RsrpDbm < 0 && (st->DataClass == QCOM_MBIM_DC_5G_SA || st->DataClass == QCOM_MBIM_DC_5G_NSA || st->DataClass == QCOM_MBIM_DC_LTE) &&
        cap >= 28u + 24u) {
        dm_i32 rsrp_code = st->RsrpDbm + 157;
        if (rsrp_code < 0) rsrp_code = 0;
        if (rsrp_code > 126) rsrp_code = 126;
        dm_i32 snr_code = (st->SnrTenthDb / 5) + 46;
        if (snr_code < 0) snr_code = 0;
        if (snr_code > 127) snr_code = 127;

        wr32_le(info + 20u, 28u);  
        wr32_le(info + 24u, 24u);  
        wr32_le(info + 28u, 1u);   
         
        wr32_le(info + 32u, (dm_u32)rsrp_code);
        wr32_le(info + 36u, (dm_u32)snr_code);
        wr32_le(info + 40u, 0xFFFFFFFFu);  
        wr32_le(info + 44u, 0xFFFFFFFFu);  
        wr32_le(info + 48u, st->DataClass);
        return 52u;
    }
    return 28u;
}

static dm_u32 encode_connect(const QCOM_MBIM_STATE *st, dm_u32 session_id, dm_u8 *info, dm_u32 cap) {
    if (cap < 36u) return 0u;
    memset(info, 0, 36u);
    wr32_le(info + 0u, session_id);
    wr32_le(info + 4u, session_id == 0u ? st->ActivationState : QCOM_MBIM_ACT_DEACTIVATED);
    wr32_le(info + 8u, 0u);  
    wr32_le(info + 12u, st->IpType ? st->IpType : 1u);
    memcpy(info + 16u, QCOM_MBIM_UUID_CONTEXT_INTERNET, 16u);
    wr32_le(info + 32u, 0u);  
    return 36u;
}

static dm_u32 encode_ip_config(const QCOM_MBIM_STATE *st, dm_u32 session_id, dm_u8 *info, dm_u32 cap) {
    if (cap < 60u + 32u) return 0u;
    memset(info, 0, 60u);
    wr32_le(info + 0u, session_id);
    if (session_id != 0u || st->ActivationState != QCOM_MBIM_ACT_ACTIVATED || st->Ipv4HostOrder == 0u) {
        return 60u;
    }

    dm_u32 pos = 60u;
    dm_u32 v4_avail = 0x01u;  

    wr32_le(info + 12u, 1u);
    wr32_le(info + 16u, pos);
    wr32_le(info + pos + 0u, st->Ipv4PrefixLen ? (dm_u32)st->Ipv4PrefixLen : 30u);
    wr32_be(info + pos + 4u, st->Ipv4HostOrder);
    pos += 8u;

    if (st->Ipv4GwHostOrder != 0u) {
        v4_avail |= 0x02u;  
        wr32_le(info + 28u, pos);
        wr32_be(info + pos, st->Ipv4GwHostOrder);
        pos += 4u;
    }

    dm_u32 dns_cnt = 0u;
    dm_u32 dns_off = pos;
    if (st->Ipv4Dns1HostOrder != 0u) {
        wr32_be(info + pos, st->Ipv4Dns1HostOrder);
        pos += 4u;
        dns_cnt++;
    }
    if (st->Ipv4Dns2HostOrder != 0u) {
        wr32_be(info + pos, st->Ipv4Dns2HostOrder);
        pos += 4u;
        dns_cnt++;
    }
    if (dns_cnt > 0u) {
        v4_avail |= 0x04u;  
        wr32_le(info + 36u, dns_cnt);
        wr32_le(info + 40u, dns_off);
    }

    if (st->Mtu >= 576u) {
        v4_avail |= 0x08u;  
        wr32_le(info + 52u, st->Mtu);
    }
    wr32_le(info + 4u, v4_avail);
    return pos;
}

static dm_u32 encode_prov_contexts(const QCOM_MBIM_STATE *st, int is_v2, dm_u8 *info, dm_u32 cap) {
    if (st->ReadyState != QCOM_MBIM_READY_INITIALIZED) {
        if (cap < 4u) return 0u;
        wr32_le(info + 0u, 0u);
        return 4u;
    }
     
    dm_u32 ctx_hdr = is_v2 ? 68u : 52u;
    if (cap < 12u + ctx_hdr + 64u) return 0u;
    wr32_le(info + 0u, 1u);  
    dm_u8 *c = info + 12u;
    dm_u32 ccap = cap - 12u;
    memset(c, 0, ctx_hdr);
    wr32_le(c + 0u, 1u);  
    const char *apn = st->Apn[0] ? st->Apn : QcomMbimDefaultApnForPlmn(st->ProviderId);
    dm_u32 cpos = ctx_hdr;
    dm_u32 off = 0, sz = 0;

    if (!is_v2) {
        memcpy(c + 4u, QCOM_MBIM_UUID_CONTEXT_INTERNET, 16u);
        mbim_append_utf16(c, ccap, &cpos, apn, &off, &sz);
        wr32_le(c + 20u, off); wr32_le(c + 24u, sz);
        wr32_le(c + 44u, 0u);  
        wr32_le(c + 48u, 0u);  
    } else {
         
        if (cap < 12u + 72u + 64u) return 0u;
        memset(c, 0, 72u);
        cpos = 72u;
        wr32_le(c + 0u, 1u);   
        memcpy(c + 4u, QCOM_MBIM_UUID_CONTEXT_INTERNET, 16u);
        wr32_le(c + 20u, 1u);  
        wr32_le(c + 24u, 1u);  
        wr32_le(c + 28u, 0u);  
        wr32_le(c + 32u, 1u);  
        wr32_le(c + 36u, 3u);  
        mbim_append_utf16(c, ccap, &cpos, apn, &off, &sz);
        wr32_le(c + 40u, off); wr32_le(c + 44u, sz);
        wr32_le(c + 64u, 0u);  
        wr32_le(c + 68u, 0u);  
    }

    wr32_le(info + 4u, 12u);
    wr32_le(info + 8u, cpos);
    return 12u + cpos;
}

static dm_u32 encode_device_services(dm_u8 *info, dm_u32 cap) {
    static const dm_u32 kBcCids[18] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 19, 20, 22, 24 };
    static const dm_u32 kSmsCids[5] = { 1, 2, 3, 4, 5 };
    static const dm_u32 kExtCids[6] = { 1, 5, 6, 7, 8, 15 };
    dm_u32 off0 = 32u;
    dm_u32 sz0 = 24u + 18u * 4u;
    dm_u32 off1 = off0 + sz0;
    dm_u32 sz1 = 24u + 5u * 4u;
    dm_u32 off2 = off1 + sz1;
    dm_u32 sz2 = 24u + 6u * 4u;
    dm_u32 total = off2 + sz2;
    if (cap < total) return 0u;
    memset(info, 0, total);
    wr32_le(info + 0u, 3u);  
    wr32_le(info + 4u, 0u);  
    wr32_le(info + 8u, off0);  wr32_le(info + 12u, sz0);
    wr32_le(info + 16u, off1); wr32_le(info + 20u, sz1);
    wr32_le(info + 24u, off2); wr32_le(info + 28u, sz2);

    memcpy(info + off0, QCOM_MBIM_UUID_BASIC_CONNECT, 16u);
    wr32_le(info + off0 + 20u, 18u);
    for (dm_u32 i = 0; i < 18u; i++) wr32_le(info + off0 + 24u + i * 4u, kBcCids[i]);

    memcpy(info + off1, QCOM_MBIM_UUID_SMS, 16u);
    wr32_le(info + off1 + 20u, 5u);
    for (dm_u32 i = 0; i < 5u; i++) wr32_le(info + off1 + 24u + i * 4u, kSmsCids[i]);

    memcpy(info + off2, QCOM_MBIM_UUID_MS_BC_EXT, 16u);
    wr32_le(info + off2 + 20u, 6u);
    for (dm_u32 i = 0; i < 6u; i++) wr32_le(info + off2 + 24u + i * 4u, kExtCids[i]);

    return total;
}

static dm_u32 encode_packet_stats(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (cap < 48u) return 0u;
    wr32_le(info + 0u, st->InDiscards);
    wr32_le(info + 4u, 0u);
    wr64_le(info + 8u, st->InOctets);
    wr64_le(info + 16u, st->InPackets);
    wr64_le(info + 24u, st->OutOctets);
    wr64_le(info + 32u, st->OutPackets);
    wr32_le(info + 40u, 0u);
    wr32_le(info + 44u, st->OutDiscards);
    return 48u;
}

static dm_u32 encode_ms_sys_caps(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (cap < 20u) return 0u;
    wr32_le(info + 0u, 1u);  
    wr32_le(info + 4u, st->SlotCount ? st->SlotCount : 2u);
    wr32_le(info + 8u, 1u);  
    wr64_le(info + 12u, 0x0000000087500001ULL);
    return 20u;
}

static dm_u32 encode_ms_slot_mappings(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (cap < 16u) return 0u;
    wr32_le(info + 0u, 1u);   
    wr32_le(info + 4u, 12u);  
    wr32_le(info + 8u, 4u);   
    wr32_le(info + 12u, st->ActiveSlot);
    return 16u;
}

static dm_u32 encode_ms_slot_status(const QCOM_MBIM_STATE *st, dm_u32 slot_idx, dm_u8 *info, dm_u32 cap) {
    if (cap < 8u) return 0u;
    wr32_le(info + 0u, slot_idx);
    wr32_le(info + 4u, slot_idx < 2u ? st->SlotStates[slot_idx] : QCOM_MBIM_SLOT_OFF_EMPTY);
    return 8u;
}

static dm_u32 encode_sms_config(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
     
    if (cap < 24u) return 0u;
    memset(info, 0, 24u);
    dm_u32 pos = 24u, off = 0u, sz = 0u;
    wr32_le(info + 0u, st->SmsReady ? 1u : 0u);   
    wr32_le(info + 4u, 0u);                       
    wr32_le(info + 8u, QCOM_MBIM_SMS_MAX_SLOTS);  
    wr32_le(info + 12u, 160u);                    
    if (st->SmsScAddress[0]) {
        mbim_append_utf16(info, cap, &pos, st->SmsScAddress, &off, &sz);
    }
    wr32_le(info + 16u, off);
    wr32_le(info + 20u, sz);
    return pos;
}

static dm_u32 encode_sms_read(const QCOM_MBIM_STATE *st, dm_u32 flag, dm_u32 target_idx, dm_u8 *info, dm_u32 cap) {
     
    if (cap < 8u) return 0u;
    dm_u32 match_slots[QCOM_MBIM_SMS_MAX_SLOTS];
    dm_u32 match_cnt = 0u;
    for (dm_u32 i = 0; i < QCOM_MBIM_SMS_MAX_SLOTS; i++) {
        if (st->Sms[i].Used && st->Sms[i].PduLen > 0u &&
            sms_flag_matches(flag, target_idx, st->Sms[i].Index, st->Sms[i].Status)) {
            match_slots[match_cnt++] = i;
        }
    }
     
    dm_u32 count = 0u;
    dm_u32 needed_body = 0u;
    for (dm_u32 k = 0; k < match_cnt; k++) {
        dm_u32 rec_sz = 16u + align4(st->Sms[match_slots[k]].PduLen);
        if (8u + (count + 1u) * 8u + needed_body + rec_sz > cap) break;
        needed_body += rec_sz;
        count++;
    }

    wr32_le(info + 0u, 0u);     
    wr32_le(info + 4u, count);  
    dm_u32 pos = 8u + count * 8u;
    for (dm_u32 k = 0; k < count; k++) {
        dm_u32 si = match_slots[k];
        dm_u32 plen = st->Sms[si].PduLen;
        dm_u32 rec_sz = 16u + align4(plen);
        wr32_le(info + 8u + k * 8u + 0u, pos);
        wr32_le(info + 8u + k * 8u + 4u, 16u + plen);

        dm_u8 *rec = info + pos;
        memset(rec, 0, rec_sz);
        wr32_le(rec + 0u, st->Sms[si].Index);
        wr32_le(rec + 4u, st->Sms[si].Status);
        wr32_le(rec + 8u, 16u);  
        wr32_le(rec + 12u, plen);
        memcpy(rec + 16u, st->Sms[si].Pdu, plen);
        pos += rec_sz;
    }
    return pos;
}

static dm_u32 encode_sms_store_status(const QCOM_MBIM_STATE *st, dm_u8 *info, dm_u32 cap) {
    if (cap < 8u) return 0u;
    dm_u32 used_cnt = 0u;
    dm_u32 new_idx = 0u;
    for (dm_u32 i = 0; i < QCOM_MBIM_SMS_MAX_SLOTS; i++) {
        if (st->Sms[i].Used) {
            used_cnt++;
            if (st->Sms[i].Status == QCOM_MBIM_SMS_STATUS_NEW && st->Sms[i].Index > new_idx) {
                new_idx = st->Sms[i].Index;
            }
        }
    }
    dm_u32 flag = 0u;  
    dm_u32 idx = 0u;
    if (used_cnt >= QCOM_MBIM_SMS_MAX_SLOTS) {
        flag = 1u;  
        idx = new_idx;
    } else if (new_idx > 0u) {
        flag = 2u;  
        idx = new_idx;
    }
    wr32_le(info + 0u, flag);
    wr32_le(info + 4u, idx);
    return 8u;
}

dm_u32 QcomMbimHandleMessage(
    QCOM_MBIM_STATE *st,
    const QCOM_MBIM_OPS *ops,
    void *ops_ctx,
    const dm_u8 *req,
    dm_u32 req_len,
    dm_u8 *rsp,
    dm_u32 rsp_cap)
{
    if (!st || !req || !rsp || req_len < 12u || rsp_cap < 64u) return 0u;
    dm_u32 msg_type = rd32_le(req + 0u);
    dm_u32 txn_id = rd32_le(req + 8u);

    if (msg_type == QCOM_MBIM_OPEN_MSG) {
        st->Opened = 1u;
        wr32_le(rsp + 0u, QCOM_MBIM_OPEN_DONE);
        wr32_le(rsp + 4u, 16u);
        wr32_le(rsp + 8u, txn_id);
        wr32_le(rsp + 12u, QCOM_MBIM_STATUS_SUCCESS);
        return 16u;
    }
    if (msg_type == QCOM_MBIM_CLOSE_MSG) {
        st->Opened = 0u;
        wr32_le(rsp + 0u, QCOM_MBIM_CLOSE_DONE);
        wr32_le(rsp + 4u, 16u);
        wr32_le(rsp + 8u, txn_id);
        wr32_le(rsp + 12u, QCOM_MBIM_STATUS_SUCCESS);
        return 16u;
    }
    if (msg_type != QCOM_MBIM_COMMAND_MSG || req_len < 48u) return 0u;

    const dm_u8 *uuid = req + 20u;
    dm_u32 cid = rd32_le(req + 36u);
    dm_u32 cmd_type = rd32_le(req + 40u);
    dm_u32 in_len = rd32_le(req + 44u);
    if (48u + in_len > req_len) in_len = req_len - 48u;
    const dm_u8 *in_buf = req + 48u;

    dm_u8 *out_info = rsp + 48u;
    dm_u32 out_cap = rsp_cap - 48u;
    dm_u32 out_len = 0u;
    dm_u32 status = QCOM_MBIM_STATUS_NO_DEVICE_SUP;

    if (memcmp(uuid, QCOM_MBIM_UUID_BASIC_CONNECT, 16u) == 0) {
        switch (cid) {
        case QCOM_MBIM_CID_DEVICE_CAPS:
            out_len = encode_device_caps(st, 0, out_info, out_cap);
            status = out_len ? QCOM_MBIM_STATUS_SUCCESS : QCOM_MBIM_STATUS_FAILURE;
            break;
        case QCOM_MBIM_CID_SUBSCRIBER_READY:
            out_len = encode_subscriber_ready(st, out_info, out_cap);
            status = out_len ? QCOM_MBIM_STATUS_SUCCESS : QCOM_MBIM_STATUS_FAILURE;
            break;
        case QCOM_MBIM_CID_RADIO_STATE:
            if (cmd_type == QCOM_MBIM_CMD_SET && in_len >= 4u) {
                dm_u32 want = rd32_le(in_buf) ? 1u : 0u;
                if (ops && ops->OnSetRadio) {
                    if (!ops->OnSetRadio(ops_ctx, want, st)) {
                        status = QCOM_MBIM_STATUS_FAILURE;
                        break;
                    }
                } else {
                    st->SwRadioState = want;
                }
            }
            out_len = encode_radio_state(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_PIN:
            out_len = encode_pin(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_PIN_LIST:
            out_len = encode_pin_list(out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_HOME_PROVIDER:
            if (st->ProviderId[0]) {
                out_len = encode_provider(st, out_info, out_cap);
                status = QCOM_MBIM_STATUS_SUCCESS;
            } else {
                status = QCOM_MBIM_STATUS_NOT_INIT;
            }
            break;
        case QCOM_MBIM_CID_PREF_PROVIDERS:
        case QCOM_MBIM_CID_VISIBLE_PROVIDERS:
            out_len = encode_provider_list(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_REGISTER_STATE:
            if (cmd_type == QCOM_MBIM_CMD_SET && in_len >= 12u) {
                st->RegisterMode = 1u;  
            }
            out_len = encode_register_state(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_PACKET_SERVICE:
            out_len = encode_packet_service(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_SIGNAL_STATE:
            if (cmd_type == QCOM_MBIM_CMD_SET && in_len >= 8u) {
                dm_u32 iv = rd32_le(in_buf + 0u);
                dm_u32 th = rd32_le(in_buf + 4u);
                if (iv > 0u) st->SignalInterval = iv;
                if (th > 0u) st->RssiThreshold = th;
            }
            out_len = encode_signal_state(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_CONNECT: {
            dm_u32 sid = (in_len >= 4u) ? rd32_le(in_buf + 0u) : 0u;
            status = QCOM_MBIM_STATUS_SUCCESS;
            if (cmd_type == QCOM_MBIM_CMD_SET && in_len >= 60u) {
                dm_u32 act = rd32_le(in_buf + 4u);
                dm_u32 apn_off = rd32_le(in_buf + 8u);
                dm_u32 apn_sz = rd32_le(in_buf + 12u);
                dm_u32 ip_type = rd32_le(in_buf + 40u);
                char apn[64];
                mbim_read_utf16(in_buf, in_len, apn_off, apn_sz, apn, sizeof(apn));
                if (!apn[0]) str_copy(apn, sizeof(apn), QcomMbimDefaultApnForPlmn(st->ProviderId));
                if (ops && ops->OnConnect) {
                    int ok = ops->OnConnect(ops_ctx, sid, act, apn, ip_type ? ip_type : 1u, st);
                    if (!ok && act) status = QCOM_MBIM_STATUS_FAILURE;
                } else {
                    st->ActivationState = act ? QCOM_MBIM_ACT_ACTIVATED : QCOM_MBIM_ACT_DEACTIVATED;
                    str_copy(st->Apn, sizeof(st->Apn), apn);
                    st->IpType = ip_type ? ip_type : 1u;
                }
            }
            out_len = encode_connect(st, sid, out_info, out_cap);
            break;
        }
        case QCOM_MBIM_CID_PROV_CONTEXTS:
            out_len = encode_prov_contexts(st, 0, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_IP_CONFIGURATION: {
            dm_u32 sid = (in_len >= 4u) ? rd32_le(in_buf + 0u) : 0u;
            out_len = encode_ip_config(st, sid, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        }
        case QCOM_MBIM_CID_DEVICE_SERVICES:
            out_len = encode_device_services(out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_DEV_SVC_SUB_LIST:
            if (in_len <= out_cap) {
                if (in_len > 0u) memcpy(out_info, in_buf, in_len);
                out_len = in_len;
            }
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_PACKET_STATS:
            if (ops && ops->OnRefreshStats) ops->OnRefreshStats(ops_ctx, st);
            out_len = encode_packet_stats(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_IP_PACKET_FILTERS:
            if (out_cap >= 8u) {
                wr32_le(out_info + 0u, (in_len >= 4u) ? rd32_le(in_buf) : 0u);
                wr32_le(out_info + 4u, 0u);
                out_len = 8u;
            }
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_EMERGENCY_MODE:
            if (out_cap >= 4u) {
                wr32_le(out_info + 0u, 0u);  
                out_len = 4u;
            }
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        default:
            status = QCOM_MBIM_STATUS_NO_DEVICE_SUP;
            break;
        }
    } else if (memcmp(uuid, QCOM_MBIM_UUID_MS_BC_EXT, 16u) == 0) {
        switch (cid) {
        case QCOM_MBIM_CID_MS_PROV_CONTEXT_V2:
            out_len = encode_prov_contexts(st, 1, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_MS_SYS_CAPS:
            out_len = encode_ms_sys_caps(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_MS_DEVICE_CAPS_V2:
            out_len = encode_device_caps(st, 1, out_info, out_cap);
            status = out_len ? QCOM_MBIM_STATUS_SUCCESS : QCOM_MBIM_STATUS_FAILURE;
            break;
        case QCOM_MBIM_CID_MS_SLOT_MAPPINGS:
            if (cmd_type == QCOM_MBIM_CMD_SET && in_len >= 16u) {
                dm_u32 mcnt = rd32_le(in_buf + 0u);
                dm_u32 moff = rd32_le(in_buf + 4u);
                dm_u32 msz = rd32_le(in_buf + 8u);
                if (mcnt >= 1u && msz >= 4u && moff + 4u <= in_len) {
                    dm_u32 target_slot = rd32_le(in_buf + moff);
                    if (target_slot < st->SlotCount) {
                        if (ops && ops->OnSwitchSlot) {
                            (void)ops->OnSwitchSlot(ops_ctx, target_slot, st);
                        } else {
                            st->ActiveSlot = target_slot;
                        }
                    }
                }
            }
            out_len = encode_ms_slot_mappings(st, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        case QCOM_MBIM_CID_MS_SLOT_INFO_STATUS: {
            dm_u32 slot_idx = (in_len >= 4u) ? rd32_le(in_buf + 0u) : 0u;
            out_len = encode_ms_slot_status(st, slot_idx, out_info, out_cap);
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        }
        case QCOM_MBIM_CID_MS_VERSION:
            if (in_len >= 4u) {
                st->HostMbimVer = rd16_le(in_buf + 0u);
                st->HostMbimExtVer = rd16_le(in_buf + 2u);
            }
            if (out_cap >= 4u) {
                wr16_le(out_info + 0u, 0x0100u);
                wr16_le(out_info + 2u, (st->HostMbimExtVer >= 0x0200u) ? 0x0200u : 0x0100u);
                out_len = 4u;
            }
            status = QCOM_MBIM_STATUS_SUCCESS;
            break;
        default:
            status = QCOM_MBIM_STATUS_NO_DEVICE_SUP;
            break;
        }
    } else if (memcmp(uuid, QCOM_MBIM_UUID_SMS, 16u) == 0) {
        switch (cid) {
        case QCOM_MBIM_CID_SMS_CONFIG:
            if (cmd_type == QCOM_MBIM_CMD_SET && in_len >= 12u) {
                dm_u32 sc_off = rd32_le(in_buf + 4u);
                dm_u32 sc_sz = rd32_le(in_buf + 8u);
                if (sc_sz > 0u) {
                    char sc[32];
                    mbim_read_utf16(in_buf, in_len, sc_off, sc_sz, sc, sizeof(sc));
                    if (sc[0]) {
                        str_copy(st->SmsScAddress, sizeof(st->SmsScAddress), sc);
                        if (ops && ops->OnSmsSetConfig) {
                            (void)ops->OnSmsSetConfig(ops_ctx, sc, st);
                        }
                    }
                }
            }
            out_len = encode_sms_config(st, out_info, out_cap);
            status = out_len ? QCOM_MBIM_STATUS_SUCCESS : QCOM_MBIM_STATUS_FAILURE;
            break;
        case QCOM_MBIM_CID_SMS_READ: {
            dm_u32 flag = (in_len >= 8u) ? rd32_le(in_buf + 4u) : QCOM_MBIM_SMS_FLAG_ALL;
            dm_u32 idx = (in_len >= 12u) ? rd32_le(in_buf + 8u) : 0u;
            out_len = encode_sms_read(st, flag, idx, out_info, out_cap);
            status = out_len ? QCOM_MBIM_STATUS_SUCCESS : QCOM_MBIM_STATUS_FAILURE;
            break;
        }
        case QCOM_MBIM_CID_SMS_SEND:
            if (cmd_type == QCOM_MBIM_CMD_SET && in_len >= 12u && out_cap >= 4u) {
                dm_u32 fmt = rd32_le(in_buf + 0u);
                if (fmt != 0u) {
                    status = QCOM_MBIM_STATUS_INVALID_PARAM;
                } else {
                     
                    dm_u32 pdu_off = rd32_le(in_buf + 4u);
                    dm_u32 pdu_sz = rd32_le(in_buf + 8u);
                    const dm_u8 *pdu = NULL;
                    if (pdu_sz > 0u && pdu_sz <= QCOM_MBIM_SMS_MAX_PDU) {
                        if (4u + pdu_off <= in_len && pdu_sz <= in_len - (4u + pdu_off)) {
                            pdu = in_buf + 4u + pdu_off;
                        } else if (pdu_off >= 12u && pdu_off <= in_len && pdu_sz <= in_len - pdu_off) {
                            pdu = in_buf + pdu_off;
                        }
                    }
                    if (!pdu) {
                        status = QCOM_MBIM_STATUS_INVALID_PARAM;
                    } else {
                        dm_u32 msg_ref = 1u;
                        int ok = 1;
                        if (ops && ops->OnSmsSend) {
                            ok = ops->OnSmsSend(ops_ctx, pdu, (dm_u16)pdu_sz, &msg_ref, st);
                        }
                        if (ok) {
                            wr32_le(out_info + 0u, msg_ref);
                            out_len = 4u;
                            status = QCOM_MBIM_STATUS_SUCCESS;
                        } else {
                            status = QCOM_MBIM_STATUS_FAILURE;
                        }
                    }
                }
            } else {
                status = QCOM_MBIM_STATUS_INVALID_PARAM;
            }
            break;
        case QCOM_MBIM_CID_SMS_DELETE:
            if (cmd_type == QCOM_MBIM_CMD_SET && in_len >= 8u) {
                dm_u32 flag = rd32_le(in_buf + 0u);
                dm_u32 idx = rd32_le(in_buf + 4u);
                if (ops && ops->OnSmsDelete) {
                    (void)ops->OnSmsDelete(ops_ctx, flag, idx, st);
                } else {
                    QcomMbimSmsStoreDeleteLocal(st, flag, idx);
                }
                out_len = 0u;
                status = QCOM_MBIM_STATUS_SUCCESS;
            } else {
                status = QCOM_MBIM_STATUS_INVALID_PARAM;
            }
            break;
        case QCOM_MBIM_CID_SMS_STORE_STATUS:
            out_len = encode_sms_store_status(st, out_info, out_cap);
            status = out_len ? QCOM_MBIM_STATUS_SUCCESS : QCOM_MBIM_STATUS_FAILURE;
            break;
        default:
            status = QCOM_MBIM_STATUS_NO_DEVICE_SUP;
            break;
        }
    }

    dm_u32 total = 48u + out_len;
    wr32_le(rsp + 0u, QCOM_MBIM_COMMAND_DONE);
    wr32_le(rsp + 4u, total);
    wr32_le(rsp + 8u, txn_id);
    wr32_le(rsp + 12u, 1u);  
    wr32_le(rsp + 16u, 0u);  
    memcpy(rsp + 20u, uuid, 16u);
    wr32_le(rsp + 36u, cid);
    wr32_le(rsp + 40u, status);
    wr32_le(rsp + 44u, out_len);
    return total;
}

dm_u32 QcomMbimBuildIndicate(
    dm_u8 *out,
    dm_u32 cap,
    const dm_u8 uuid[16],
    dm_u32 cid,
    const dm_u8 *info,
    dm_u32 info_len)
{
    dm_u32 total = 44u + info_len;
    if (!out || total > cap) return 0u;
    wr32_le(out + 0u, QCOM_MBIM_INDICATE_STATUS_MSG);
    wr32_le(out + 4u, total);
    wr32_le(out + 8u, 0u);   
    wr32_le(out + 12u, 1u);  
    wr32_le(out + 16u, 0u);  
    memcpy(out + 20u, uuid, 16u);
    wr32_le(out + 36u, cid);
    wr32_le(out + 40u, info_len);
    if (info && info_len > 0u) memcpy(out + 44u, info, info_len);
    return total;
}

dm_u32 QcomMbimBuildIndSubscriberReady(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 128u) return 0u;
    dm_u32 ilen = encode_subscriber_ready(st, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_BASIC_CONNECT, QCOM_MBIM_CID_SUBSCRIBER_READY, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndRadioState(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 64u) return 0u;
    dm_u32 ilen = encode_radio_state(st, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_BASIC_CONNECT, QCOM_MBIM_CID_RADIO_STATE, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndRegisterState(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 160u) return 0u;
    dm_u32 ilen = encode_register_state(st, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_BASIC_CONNECT, QCOM_MBIM_CID_REGISTER_STATE, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndPacketService(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 96u) return 0u;
    dm_u32 ilen = encode_packet_service(st, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_BASIC_CONNECT, QCOM_MBIM_CID_PACKET_SERVICE, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndSignalState(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 128u) return 0u;
    dm_u32 ilen = encode_signal_state(st, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_BASIC_CONNECT, QCOM_MBIM_CID_SIGNAL_STATE, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndConnect(const QCOM_MBIM_STATE *st, dm_u32 session_id, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 96u) return 0u;
    dm_u32 ilen = encode_connect(st, session_id, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_BASIC_CONNECT, QCOM_MBIM_CID_CONNECT, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndIpConfig(const QCOM_MBIM_STATE *st, dm_u32 session_id, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 160u) return 0u;
    dm_u32 ilen = encode_ip_config(st, session_id, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_BASIC_CONNECT, QCOM_MBIM_CID_IP_CONFIGURATION, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndSlotStatus(const QCOM_MBIM_STATE *st, dm_u32 slot_idx, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 64u) return 0u;
    dm_u32 ilen = encode_ms_slot_status(st, slot_idx, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_MS_BC_EXT, QCOM_MBIM_CID_MS_SLOT_INFO_STATUS, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndSmsConfig(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 96u) return 0u;
    dm_u32 ilen = encode_sms_config(st, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_SMS, QCOM_MBIM_CID_SMS_CONFIG, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndSmsRead(const QCOM_MBIM_STATE *st, dm_u32 msg_index, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 96u) return 0u;
    dm_u32 ilen = encode_sms_read(st, QCOM_MBIM_SMS_FLAG_INDEX, msg_index, out + 44u, cap - 44u);
    return ilen ? QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_SMS, QCOM_MBIM_CID_SMS_READ, NULL, ilen) : 0u;
}

dm_u32 QcomMbimBuildIndSmsStatus(const QCOM_MBIM_STATE *st, dm_u32 flag, dm_u32 msg_index, dm_u8 *out, dm_u32 cap) {
    if (!st || !out || cap < 64u) return 0u;
    wr32_le(out + 44u, flag);
    wr32_le(out + 48u, msg_index);
    return QcomMbimBuildIndicate(out, cap, QCOM_MBIM_UUID_SMS, QCOM_MBIM_CID_SMS_STORE_STATUS, NULL, 8u);
}
