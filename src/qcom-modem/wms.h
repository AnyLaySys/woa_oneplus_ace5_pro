#ifndef QCOM_MODEM_WMS_H
#define QCOM_MODEM_WMS_H

#include "abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QCOM_WMS_SET_EVENT_REPORT       0x0001u
#define QCOM_WMS_EVENT_REPORT_IND       0x0001u
#define QCOM_WMS_RAW_SEND               0x0020u
#define QCOM_WMS_RAW_READ               0x0022u
#define QCOM_WMS_DELETE                 0x0024u
#define QCOM_WMS_LIST_MESSAGES          0x0031u
#define QCOM_WMS_GET_SMSC_ADDRESS       0x0034u
#define QCOM_WMS_GET_DOMAIN_PREF        0x0040u
#define QCOM_WMS_SEND_ACK               0x0044u
#define QCOM_WMS_GET_TRANSPORT_REG      0x0048u
#define QCOM_WMS_BIND_SUBSCRIPTION      0x004Cu
#define QCOM_WMS_GET_READY              0x005Cu

#define QCOM_WMS_STORAGE_UIM            0x00u
#define QCOM_WMS_STORAGE_NV             0x01u
#define QCOM_WMS_STORAGE_NONE           0xFFu

#define QCOM_WMS_FORMAT_GW_PP           0x06u  
#define QCOM_WMS_MODE_GW                0x01u  
#define QCOM_WMS_PROTO_WCDMA            0x01u  

#define QCOM_WMS_TAG_MT_READ            0x00u
#define QCOM_WMS_TAG_MT_NOT_READ        0x01u
#define QCOM_WMS_TAG_MO_SENT            0x02u
#define QCOM_WMS_TAG_MO_NOT_SENT        0x03u

#define QCOM_SMS_MAX_PDU_BYTES          180u
#define QCOM_WMS_LIST_MAX               32u

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u16 MessageId;
    dm_u8 HasRpCause;
    dm_u16 RpCause;
    dm_u8 HasTpCause;
    dm_u8 TpCause;
    dm_u8 SmsOnIms;
} QCOM_WMS_SEND_RESP;

typedef struct {
    dm_u32 MemoryIndex;
    dm_u8 Tag;
} QCOM_WMS_LIST_ITEM;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u32 Count;
    QCOM_WMS_LIST_ITEM Items[QCOM_WMS_LIST_MAX];
} QCOM_WMS_LIST_RESP;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u8 Tag;
    dm_u8 Format;
    dm_u16 PduLen;
    dm_u8 Pdu[QCOM_SMS_MAX_PDU_BYTES];
} QCOM_WMS_READ_RESP;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    char Type[4];
    char Digits[32];
} QCOM_WMS_SMSC_RESP;

typedef struct {
     
    dm_u8 Kind;
     
    dm_u8 StorageType;
    dm_u32 MemoryIndex;
     
    dm_u8 AckRequired;  
    dm_u32 TransactionId;
    dm_u8 Format;
    dm_u16 PduLen;
    dm_u8 Pdu[QCOM_SMS_MAX_PDU_BYTES];
     
    dm_u8 SmsOnIms;
} QCOM_WMS_EVENT_IND;

typedef struct {
    char Sender[32];
    char Timestamp[24];  
    dm_u8 Dcs;
    dm_u8 HasUdh;
    dm_u16 ConcatRef;    
    dm_u8 ConcatTotal;   
    dm_u8 ConcatSeq;     
    char Text[512];      
} QCOM_SMS_DECODED;

dm_u32 QcomWmsBuildBindSub(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 sub_id);
dm_u32 QcomWmsBuildSetEventReport(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 enable_mt);
dm_u32 QcomWmsBuildSendAck(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 ind_txn_id, dm_u8 proto, dm_u8 success);
dm_u32 QcomWmsBuildRawSend(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, const dm_u8 *pdu, dm_u16 pdu_len);
int QcomWmsDecodeRawSend(const dm_u8 *buf, dm_u32 len, QCOM_WMS_SEND_RESP *out);
dm_u32 QcomWmsBuildListMessages(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 storage_type);
int QcomWmsDecodeListMessages(const dm_u8 *buf, dm_u32 len, QCOM_WMS_LIST_RESP *out);
dm_u32 QcomWmsBuildRawRead(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 storage_type, dm_u32 index);
int QcomWmsDecodeRawRead(const dm_u8 *buf, dm_u32 len, QCOM_WMS_READ_RESP *out);
dm_u32 QcomWmsBuildDelete(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 storage_type,
                          int has_index, dm_u32 index, int has_tag, dm_u8 tag);
int QcomWmsDecodeSmsc(const dm_u8 *buf, dm_u32 len, QCOM_WMS_SMSC_RESP *out);
int QcomWmsDecodeEventInd(const dm_u8 *buf, dm_u32 len, QCOM_WMS_EVENT_IND *out);
int QcomWmsDecodeSimpleU8(const dm_u8 *buf, dm_u32 len, dm_u16 expected_msg_id,
                          dm_u8 tlv_type, dm_u8 *val_out);

int QcomSmsNormalizeDeliverPdu(const dm_u8 *raw, dm_u16 raw_len,
                               dm_u8 *out, dm_u32 out_cap, dm_u16 *out_len);
int QcomSmsEncodeSubmitPdu(const char *recipient, const char *utf8_text,
                           dm_u8 *pdu_out, dm_u32 cap, dm_u16 *len_out);
 
int QcomSmsEncodeSubmitMultipart(const char *recipient, const char *utf8_text, dm_u8 concat_ref,
                                 dm_u8 (*pdus_out)[QCOM_SMS_MAX_PDU_BYTES], dm_u16 *lens_out,
                                 dm_u32 max_parts, dm_u32 *part_count_out);
int QcomSmsDecodeDeliverPdu(const dm_u8 *pdu, dm_u32 pdu_len, QCOM_SMS_DECODED *out);

#ifdef __cplusplus
}
#endif

#endif
