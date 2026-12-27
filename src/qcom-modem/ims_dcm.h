#ifndef QCOM_MODEM_IMS_DCM_H
#define QCOM_MODEM_IMS_DCM_H

#include "abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QCOM_IMSDCM_INSTANCE            0x0101u
#define QCOM_IMSDCM_MUX_ID              200u

#define QCOM_IMSDCM_PDP_ACTIVATE        0x0020u
#define QCOM_IMSDCM_PDP_DEACTIVATE      0x0021u
#define QCOM_IMSDCM_GET_IP              0x0022u
#define QCOM_IMSDCM_LINK_ADDR            0x0023u
#define QCOM_IMSDCM_REGISTER_APP_STATE          0x002Eu
#define QCOM_IMSDCM_DESTROY_INSTANCE     0x0033u
#define QCOM_IMSDCM_SERVICE_ENABLE      0x0034u

#define QCOM_IMSA_GET_REG_STATUS        0x0020u
#define QCOM_IMSA_GET_SERVICES_STATUS   0x0021u
#define QCOM_IMSA_BIND_SUBSCRIPTION     0x0033u

typedef struct {
    char Apn[32];
    dm_u32 ApnType;
    dm_u32 Rat;
    dm_u32 Family;
    dm_u16 Profile;
    dm_u16 Profile3gpp2;
    dm_u32 Sequence;
    dm_u32 Subscription;
    dm_u32 Slot;
    dm_u32 Instance;
} QCOM_IMSDCM_ACTIVATE_REQ;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u8 HasLegacyReg;
    dm_u8 LegacyReg;
    dm_u8 HasRegStatus;
    dm_u8 RegStatus;
    dm_u16 RegError;
} QCOM_IMSA_REG_STATUS;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u8 HasSms;
    dm_u32 SmsStatus;
    dm_u8 HasVoip;
    dm_u32 VoipStatus;
    dm_u8 HasVt;
    dm_u32 VtStatus;
} QCOM_IMSA_SERVICES;

int QcomImsFormatIpv6(const dm_u8 addr[16], char *out, dm_u32 cap);
int QcomImsFormatIpv4(dm_u32 ipv4_host, char *out, dm_u32 cap);

int QcomImsDcmParseActivate(const dm_u8 *qmi, dm_u32 len, dm_u16 *txn_out, QCOM_IMSDCM_ACTIVATE_REQ *out);
dm_u32 QcomImsDcmBuildSimpleResp(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u16 msg_id, dm_u16 qmi_error);
dm_u32 QcomImsDcmBuildActivateResp(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id,
                                   const QCOM_IMSDCM_ACTIVATE_REQ *req, dm_u8 pdp_id);
dm_u32 QcomImsDcmBuildActivateInd(dm_u8 *buf, dm_u32 cap, dm_u16 ind_txn,
                                  const QCOM_IMSDCM_ACTIVATE_REQ *req, dm_u8 pdp_id,
                                  const char *ip_ascii, dm_u16 qmi_error);
dm_u32 QcomImsDcmBuildPdpResp(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u16 msg_id,
                                     dm_u8 pdp_id, const dm_u8 *opt_tlv10, dm_u16 opt_tlv10_len);

dm_u32 QcomImsaBuildBindSub(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 sub_id);
int QcomImsaDecodeRegStatus(const dm_u8 *buf, dm_u32 len, QCOM_IMSA_REG_STATUS *out);
int QcomImsaDecodeServices(const dm_u8 *buf, dm_u32 len, QCOM_IMSA_SERVICES *out);

#ifdef __cplusplus
}
#endif

#endif
