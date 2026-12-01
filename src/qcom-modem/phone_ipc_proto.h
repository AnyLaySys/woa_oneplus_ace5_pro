#ifndef QCOM_MODEM_PHONE_IPC_PROTO_H
#define QCOM_MODEM_PHONE_IPC_PROTO_H

#include "abi.h"
#include "voice.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QCOM_PHONE_MAX_SIMS             2u

typedef enum {
    QCOM_PHONE_CMD_NONE = 0,
    QCOM_PHONE_CMD_PING,
    QCOM_PHONE_CMD_GET_STATE,
    QCOM_PHONE_CMD_DIAL,
    QCOM_PHONE_CMD_ANSWER,
    QCOM_PHONE_CMD_HANGUP,
    QCOM_PHONE_CMD_DTMF,
    QCOM_PHONE_CMD_SEND_SMS,
    QCOM_PHONE_CMD_SWITCH_SLOT,
    QCOM_PHONE_CMD_SET_AUDIO,
    QCOM_PHONE_CMD_REFRESH_CALLS
} QCOM_PHONE_CMD;

typedef struct {
    dm_u32 Id;
    QCOM_PHONE_CMD Cmd;
    dm_u8 Slot;
    dm_u8 CallId;
    dm_u8 Mute;
    dm_u8 HasMute;
    char Number[32];
    char Route[16];
    char Text[1024];
} QCOM_PHONE_REQ;

typedef struct {
    dm_u8 Slot;
    dm_u8 Active;
    dm_u8 Present;
    dm_u8 Ready;
    char Iccid[32];
    char Imsi[32];
    char Plmn[16];
    char Carrier[64]; /* Preserve a complete UTF-8 NAS OperatorName. */
    char Rat[16];
    dm_u32 SignalPct;
    dm_i32 RsrpDbm;
    dm_u8 ImsReg;
    dm_u8 ImsSms;
    dm_u8 ImsVoip;
    char Smsc[32];
} QCOM_PHONE_SIM_SNAPSHOT;

typedef struct {
    dm_u8 ActiveSlot;
    dm_u8 VoiceReady;
    dm_u8 SmsReady;
    char AudioRoute[16];
    dm_u8 AudioMute;
    dm_u8 AudioReady;
    QCOM_PHONE_SIM_SNAPSHOT Sims[QCOM_PHONE_MAX_SIMS];
    dm_u32 CallCount;
    dm_u8 CallSlot[QCOM_VOICE_MAX_CALLS];
    QCOM_VOICE_CALL_INFO Calls[QCOM_VOICE_MAX_CALLS];
} QCOM_PHONE_STATE_SNAPSHOT;

int QcomPhoneParseReq(const char *line, dm_u32 len, QCOM_PHONE_REQ *out);

dm_u32 QcomPhoneFormatResp(char *out, dm_u32 cap, dm_u32 id, int ok, const char *err,
                           dm_u32 call_id, dm_u32 msg_id, dm_u32 parts);

dm_u32 QcomPhoneFormatState(char *out, dm_u32 cap, int is_event, dm_u32 req_id,
                            const QCOM_PHONE_STATE_SNAPSHOT *st);

dm_u32 QcomPhoneFormatCallEvent(char *out, dm_u32 cap, dm_u8 slot,
                                const QCOM_VOICE_CALL_INFO *calls, dm_u32 count);

dm_u32 QcomPhoneFormatSmsEvent(char *out, dm_u32 cap, dm_u8 slot, const char *iccid,
                               const char *from, const char *text, const char *timestamp,
                               int on_ims, dm_u16 concat_ref, dm_u8 concat_seq, dm_u8 concat_total);

#ifdef __cplusplus
}
#endif

#endif
