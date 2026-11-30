#ifndef QCOM_MODEM_VOICE_H
#define QCOM_MODEM_VOICE_H

#include "abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QCOM_VOICE_IND_REGISTER         0x0003u
#define QCOM_VOICE_GET_SUPPORTED_MSGS   0x001Eu
#define QCOM_VOICE_DIAL_CALL            0x0020u
#define QCOM_VOICE_END_CALL             0x0021u
#define QCOM_VOICE_ANSWER_CALL          0x0022u
#define QCOM_VOICE_BURST_DTMF           0x0028u
#define QCOM_VOICE_START_CONT_DTMF      0x0029u
#define QCOM_VOICE_STOP_CONT_DTMF       0x002Au
#define QCOM_VOICE_ALL_CALL_STATUS_IND  0x002Eu
#define QCOM_VOICE_GET_ALL_CALL_INFO    0x002Fu
#define QCOM_VOICE_MANAGE_CALLS         0x0031u
#define QCOM_VOICE_BIND_SUBSCRIPTION    0x004Eu

#define QCOM_VOICE_STATE_UNKNOWN        0x00u
#define QCOM_VOICE_STATE_ORIGINATION    0x01u
#define QCOM_VOICE_STATE_INCOMING       0x02u
#define QCOM_VOICE_STATE_CONVERSATION   0x03u
#define QCOM_VOICE_STATE_CC_IN_PROGRESS 0x04u
#define QCOM_VOICE_STATE_ALERTING       0x05u
#define QCOM_VOICE_STATE_HOLD           0x06u
#define QCOM_VOICE_STATE_WAITING        0x07u
#define QCOM_VOICE_STATE_DISCONNECTING  0x08u
#define QCOM_VOICE_STATE_END            0x09u
#define QCOM_VOICE_STATE_SETUP          0x0Au
#define QCOM_VOICE_STATE_PRE_ALERTING   0x0Bu

#define QCOM_VOICE_TYPE_VOICE           0x00u
#define QCOM_VOICE_TYPE_VOIP            0x02u
#define QCOM_VOICE_TYPE_EMERGENCY       0x09u

#define QCOM_VOICE_DIR_UNKNOWN          0x00u
#define QCOM_VOICE_DIR_MO               0x01u
#define QCOM_VOICE_DIR_MT               0x02u

#define QCOM_VOICE_MODE_UNKNOWN         0x00u
#define QCOM_VOICE_MODE_CDMA            0x01u
#define QCOM_VOICE_MODE_GSM             0x02u
#define QCOM_VOICE_MODE_UMTS            0x03u
#define QCOM_VOICE_MODE_LTE             0x04u
#define QCOM_VOICE_MODE_NR5G            0x0Au

#define QCOM_VOICE_MAX_CALLS            8u

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u8 HasCallId;
    dm_u8 CallId;
} QCOM_VOICE_CALL_RESP;

typedef struct {
    dm_u8 CallId;
    dm_u8 State;
    dm_u8 Type;
    dm_u8 Direction;
    dm_u8 Mode;
    dm_u8 Multiparty;
    dm_u8 Als;
    dm_u8 AlertingType;
    dm_u8 Presentation;
    dm_u16 EndReason;
    char Number[32];
} QCOM_VOICE_CALL_INFO;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u32 Count;
    QCOM_VOICE_CALL_INFO Calls[QCOM_VOICE_MAX_CALLS];
} QCOM_VOICE_ALL_CALLS;

const char *QcomVoiceStateName(dm_u8 state);
const char *QcomVoiceDirectionName(dm_u8 dir);
const char *QcomVoiceModeName(dm_u8 mode);

dm_u32 QcomVoiceBuildBindSub(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 sub_id);
dm_u32 QcomVoiceBuildIndRegister(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id);
dm_u32 QcomVoiceBuildDialCall(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, const char *number, dm_u8 call_type);
dm_u32 QcomVoiceBuildEndCall(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 call_id);
dm_u32 QcomVoiceBuildAnswerCall(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 call_id);
dm_u32 QcomVoiceBuildBurstDtmf(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 call_id, const char *digits);
dm_u32 QcomVoiceBuildGetAllCallInfo(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id);

int QcomVoiceDecodeCallResp(const dm_u8 *buf, dm_u32 len, dm_u16 expected_msg_id, QCOM_VOICE_CALL_RESP *out);
int QcomVoiceDecodeAllCallStatus(const dm_u8 *buf, dm_u32 len, QCOM_VOICE_ALL_CALLS *out);

#ifdef __cplusplus
}
#endif

#endif
