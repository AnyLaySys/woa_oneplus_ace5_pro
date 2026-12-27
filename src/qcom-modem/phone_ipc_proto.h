#ifndef QCOM_MODEM_PHONE_IPC_PROTO_H
#define QCOM_MODEM_PHONE_IPC_PROTO_H

#include "abi.h"
#include "voice.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TELEPHONY_SMS_PARTS 255u
#define TELEPHONY_SMS_BYTES (TELEPHONY_SMS_PARTS * 67u * 3u + 1u)
#define TELEPHONY_LINE_BYTES (TELEPHONY_SMS_PARTS * 153u * 6u + 1024u)
#define TELEPHONY_MAX_SIMS             2u

typedef enum {
    TELEPHONY_CMD_NONE = 0,
    TELEPHONY_CMD_PING,
    TELEPHONY_CMD_GET_STATE,
    TELEPHONY_CMD_DIAL,
    TELEPHONY_CMD_ANSWER,
    TELEPHONY_CMD_HANGUP,
    TELEPHONY_CMD_DTMF,
    TELEPHONY_CMD_SEND_SMS,
    TELEPHONY_CMD_SWITCH_SLOT,
    TELEPHONY_CMD_SET_AUDIO,
    TELEPHONY_CMD_REFRESH_CALLS,
    TELEPHONY_CMD_SMS_SYNC,
    TELEPHONY_CMD_SMS_ACK
} TELEPHONY_CMD;

typedef struct {
    dm_u32 Id;
    TELEPHONY_CMD Cmd;
    dm_u32 Receipt;
    dm_u8 Slot;
    dm_u8 CallId;
    dm_u8 Mute;
    dm_u8 HasMute;
    char Number[32];
    char Route[16];
    char Text[TELEPHONY_SMS_BYTES];
} TELEPHONY_REQ;

typedef struct {
    dm_u8 Slot;
    dm_u8 Active;
    dm_u8 Present;
    dm_u8 Ready;
    dm_u8 Registered, VoiceReady, SmsReady, Subscription;
    char Iccid[32];
    char Plmn[16];
    char Carrier[64], HomeCarrier[64], HomePlmn[16];
    char Rat[16];
    dm_u32 SignalPct;
    dm_i32 RsrpDbm;
    dm_u8 ImsReg;
    dm_u8 ImsSms;
    dm_u8 ImsVoip;
} TELEPHONY_SIM_SNAPSHOT;

typedef struct {
    dm_u8 ActiveSlot;
    dm_u32 DataSubscription, DataConnected;
    dm_u8 VoiceReady;
    dm_u8 SmsReady;
    char AudioRoute[16];
    dm_u8 AudioMute;
    dm_u8 AudioReady;
    TELEPHONY_SIM_SNAPSHOT Sims[TELEPHONY_MAX_SIMS];
    dm_u32 CallCount;
    dm_u8 CallSlot[TELEPHONY_MAX_SIMS * QCOM_VOICE_MAX_CALLS];
    QCOM_VOICE_CALL_INFO Calls[TELEPHONY_MAX_SIMS * QCOM_VOICE_MAX_CALLS];
} TELEPHONY_STATE_SNAPSHOT;

int TelephonyParseReq(const char *line, dm_u32 len, TELEPHONY_REQ *out);

dm_u32 TelephonyFormatResp(char *out, dm_u32 cap, dm_u32 id, int ok, const char *err,
                           dm_u32 call_id, dm_u32 msg_id, dm_u32 parts);

dm_u32 TelephonyFormatState(char *out, dm_u32 cap, int is_event, dm_u32 req_id,
                            const TELEPHONY_STATE_SNAPSHOT *st);

dm_u32 TelephonyFormatCallEvent(char *out, dm_u32 cap, dm_u8 slot,
                                const QCOM_VOICE_CALL_INFO *calls, dm_u32 count);

dm_u32 TelephonyFormatSmsEvent(char *out, dm_u32 cap, dm_u8 slot, const char *iccid,
                               const char *from, const char *text, const char *timestamp,
                               int on_ims, dm_u16 concat_ref, dm_u8 concat_seq, dm_u8 concat_total, dm_u32 receipt);

#ifdef __cplusplus
}
#endif

#endif
