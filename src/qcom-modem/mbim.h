#ifndef QCOM_MODEM_MBIM_H
#define QCOM_MODEM_MBIM_H

#include "abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QCOM_MBIM_OPEN_MSG              0x00000001u
#define QCOM_MBIM_CLOSE_MSG             0x00000002u
#define QCOM_MBIM_COMMAND_MSG           0x00000003u
#define QCOM_MBIM_HOST_ERROR_MSG        0x00000004u
#define QCOM_MBIM_OPEN_DONE             0x80000001u
#define QCOM_MBIM_CLOSE_DONE            0x80000002u
#define QCOM_MBIM_COMMAND_DONE          0x80000003u
#define QCOM_MBIM_FUNCTION_ERROR_MSG    0x80000004u
#define QCOM_MBIM_INDICATE_STATUS_MSG   0x80000007u

#define QCOM_MBIM_CMD_QUERY             0u
#define QCOM_MBIM_CMD_SET               1u

#define QCOM_MBIM_STATUS_SUCCESS        0u
#define QCOM_MBIM_STATUS_BUSY           1u
#define QCOM_MBIM_STATUS_FAILURE        2u
#define QCOM_MBIM_STATUS_SIM_NOT_INS    3u
#define QCOM_MBIM_STATUS_NOT_INIT       14u
#define QCOM_MBIM_STATUS_NO_DATA_CLASS  15u
#define QCOM_MBIM_STATUS_NOT_REG        16u
#define QCOM_MBIM_STATUS_NO_DEVICE_SUP  20u
#define QCOM_MBIM_STATUS_INVALID_PARAM  22u
#define QCOM_MBIM_STATUS_CONTEXT_NOT_ACT 28u

#define QCOM_MBIM_CID_DEVICE_CAPS           1u
#define QCOM_MBIM_CID_SUBSCRIBER_READY      2u
#define QCOM_MBIM_CID_RADIO_STATE           3u
#define QCOM_MBIM_CID_PIN                   4u
#define QCOM_MBIM_CID_PIN_LIST              5u
#define QCOM_MBIM_CID_HOME_PROVIDER         6u
#define QCOM_MBIM_CID_PREF_PROVIDERS        7u
#define QCOM_MBIM_CID_VISIBLE_PROVIDERS     8u
#define QCOM_MBIM_CID_REGISTER_STATE        9u
#define QCOM_MBIM_CID_PACKET_SERVICE        10u
#define QCOM_MBIM_CID_SIGNAL_STATE          11u
#define QCOM_MBIM_CID_CONNECT               12u
#define QCOM_MBIM_CID_PROV_CONTEXTS         13u
#define QCOM_MBIM_CID_IP_CONFIGURATION      15u
#define QCOM_MBIM_CID_DEVICE_SERVICES       16u
#define QCOM_MBIM_CID_DEV_SVC_SUB_LIST      19u
#define QCOM_MBIM_CID_PACKET_STATS          20u
#define QCOM_MBIM_CID_IP_PACKET_FILTERS     22u
#define QCOM_MBIM_CID_MULTICARRIER_PROV     23u
#define QCOM_MBIM_CID_EMERGENCY_MODE        24u

#define QCOM_MBIM_CID_MS_PROV_CONTEXT_V2    1u
#define QCOM_MBIM_CID_MS_NET_BLACKLIST      2u
#define QCOM_MBIM_CID_MS_LTE_ATTACH_CFG     3u
#define QCOM_MBIM_CID_MS_LTE_ATTACH_STATUS  4u
#define QCOM_MBIM_CID_MS_SYS_CAPS           5u
#define QCOM_MBIM_CID_MS_DEVICE_CAPS_V2     6u
#define QCOM_MBIM_CID_MS_SLOT_MAPPINGS      7u
#define QCOM_MBIM_CID_MS_SLOT_INFO_STATUS   8u
#define QCOM_MBIM_CID_MS_VERSION            15u

#define QCOM_MBIM_CID_SMS_CONFIG            1u
#define QCOM_MBIM_CID_SMS_READ              2u
#define QCOM_MBIM_CID_SMS_SEND              3u
#define QCOM_MBIM_CID_SMS_DELETE            4u
#define QCOM_MBIM_CID_SMS_STORE_STATUS      5u

#define QCOM_MBIM_SMS_FLAG_ALL              0u
#define QCOM_MBIM_SMS_FLAG_INDEX            1u
#define QCOM_MBIM_SMS_FLAG_NEW              2u
#define QCOM_MBIM_SMS_FLAG_OLD              3u
#define QCOM_MBIM_SMS_FLAG_SENT             4u
#define QCOM_MBIM_SMS_FLAG_DRAFT            5u

#define QCOM_MBIM_SMS_STATUS_NEW            0u
#define QCOM_MBIM_SMS_STATUS_OLD            1u
#define QCOM_MBIM_SMS_STATUS_DRAFT          2u
#define QCOM_MBIM_SMS_STATUS_SENT           3u

#define QCOM_MBIM_SMS_MAX_SLOTS             32u
#define QCOM_MBIM_SMS_MAX_PDU               180u

#define QCOM_MBIM_DC_NONE               0x00000000u
#define QCOM_MBIM_DC_LTE                0x00000020u
#define QCOM_MBIM_DC_5G                 0x00000040u
#define QCOM_MBIM_DC_5G_NSA             0x00000040u
#define QCOM_MBIM_DC_5G_SA              0x00000040u

#define QCOM_MBIM_READY_OFF             0u
#define QCOM_MBIM_READY_INITIALIZED     1u
#define QCOM_MBIM_READY_SIM_NOT_INS     2u
#define QCOM_MBIM_READY_BAD_SIM         3u
#define QCOM_MBIM_READY_FAILURE         4u
#define QCOM_MBIM_READY_DEVICE_LOCKED   6u

#define QCOM_MBIM_REG_UNKNOWN           0u
#define QCOM_MBIM_REG_DEREGISTERED      1u
#define QCOM_MBIM_REG_SEARCHING         2u
#define QCOM_MBIM_REG_HOME              3u
#define QCOM_MBIM_REG_ROAMING           4u
#define QCOM_MBIM_REG_PARTNER           5u
#define QCOM_MBIM_REG_DENIED            6u

#define QCOM_MBIM_PS_UNKNOWN            0u
#define QCOM_MBIM_PS_ATTACHING          1u
#define QCOM_MBIM_PS_ATTACHED           2u
#define QCOM_MBIM_PS_DETACHING          3u
#define QCOM_MBIM_PS_DETACHED           4u

#define QCOM_MBIM_ACT_UNKNOWN           0u
#define QCOM_MBIM_ACT_ACTIVATED         1u
#define QCOM_MBIM_ACT_ACTIVATING        2u
#define QCOM_MBIM_ACT_DEACTIVATED       3u
#define QCOM_MBIM_ACT_DEACTIVATING      4u

#define QCOM_MBIM_SLOT_UNKNOWN          0u
#define QCOM_MBIM_SLOT_OFF_EMPTY        1u
#define QCOM_MBIM_SLOT_OFF              2u
#define QCOM_MBIM_SLOT_EMPTY            3u
#define QCOM_MBIM_SLOT_NOT_READY        4u
#define QCOM_MBIM_SLOT_ACTIVE           5u

extern const dm_u8 QCOM_MBIM_UUID_BASIC_CONNECT[16];
extern const dm_u8 QCOM_MBIM_UUID_SMS[16];
extern const dm_u8 QCOM_MBIM_UUID_MS_BC_EXT[16];
extern const dm_u8 QCOM_MBIM_UUID_CONTEXT_INTERNET[16];

typedef struct {
    dm_u32 Opened;
    dm_u16 HostMbimVer;
    dm_u16 HostMbimExtVer;

    char DeviceId[32];         
    char FirmwareInfo[96];     
    char HardwareInfo[64];     

    dm_u32 ReadyState;         
    char SubscriberId[32];     
    char SimIccId[32];         
    dm_u32 PinState;           
    dm_u32 SlotCount;          
    dm_u32 ActiveSlot;         
    dm_u32 SlotStates[2];      

    dm_u32 HwRadioState;       
    dm_u32 SwRadioState;       
    dm_u32 RegisterState;      
    dm_u32 RegisterMode;       
    dm_u32 DataClass;          
    dm_u32 PacketState;        
    dm_u32 FrequencyRange;     
    dm_u64 UplinkSpeed;        
    dm_u64 DownlinkSpeed;      
    char ProviderId[16];       
    char ProviderName[48];     

    dm_u32 Rssi;               
    dm_u32 ErrorRate;          
    dm_i32 RsrpDbm;            
    dm_i32 SnrTenthDb;         
    dm_u32 SignalInterval;     
    dm_u32 RssiThreshold;      

    dm_u32 ActivationState;    
    dm_u32 IpType;             
    char Apn[64];              
    dm_u32 Ipv4HostOrder;
    dm_u8 Ipv4PrefixLen;
    dm_u32 Ipv4GwHostOrder;
    dm_u32 Ipv4Dns1HostOrder;
    dm_u32 Ipv4Dns2HostOrder;
    dm_u32 Mtu;

    dm_u64 InOctets;
    dm_u64 InPackets;
    dm_u64 OutOctets;
    dm_u64 OutPackets;
    dm_u32 InDiscards;
    dm_u32 OutDiscards;

    dm_u32 SmsReady;
    char SmsScAddress[32];
    dm_u32 SmsNextIndex;
    dm_u32 SmsLastNewIndex;
    struct {
        dm_u8 Used;
        dm_u8 Status;        
        dm_u8 ModemStorage;  
        dm_u32 Index;        
        dm_u32 ModemIndex;
        dm_u16 PduLen;
        dm_u8 Pdu[QCOM_MBIM_SMS_MAX_PDU];
    } Sms[QCOM_MBIM_SMS_MAX_SLOTS];
} QCOM_MBIM_STATE;

typedef struct {
    int (*OnSetRadio)(void *ctx, dm_u32 radio_on, QCOM_MBIM_STATE *st);
    int (*OnConnect)(void *ctx, dm_u32 session_id, dm_u32 activate, const char *apn, dm_u32 ip_type, QCOM_MBIM_STATE *st);
    int (*OnSwitchSlot)(void *ctx, dm_u32 slot_index, QCOM_MBIM_STATE *st);
    void (*OnRefreshStats)(void *ctx, QCOM_MBIM_STATE *st);
    int (*OnSmsSend)(void *ctx, const dm_u8 *pdu, dm_u16 pdu_len, dm_u32 *msg_ref_out, QCOM_MBIM_STATE *st);
    int (*OnSmsDelete)(void *ctx, dm_u32 flag, dm_u32 index, QCOM_MBIM_STATE *st);
    int (*OnSmsSetConfig)(void *ctx, const char *sc_addr, QCOM_MBIM_STATE *st);
} QCOM_MBIM_OPS;

void QcomMbimStateInit(QCOM_MBIM_STATE *st);
dm_u32 QcomMbimSmsStoreAdd(QCOM_MBIM_STATE *st, dm_u8 status, dm_u8 modem_storage,
                           dm_u32 modem_index, const dm_u8 *pdu, dm_u16 pdu_len);
void QcomMbimSmsStoreDeleteLocal(QCOM_MBIM_STATE *st, dm_u32 flag, dm_u32 index);
dm_u32 QcomMbimRsrpToRssi(dm_i32 rsrp_dbm);
const char *QcomMbimDefaultApnForPlmn(const char *plmn);
const char *QcomMbimProviderNameForPlmn(const char *plmn);

dm_u32 QcomMbimHandleMessage(
    QCOM_MBIM_STATE *st,
    const QCOM_MBIM_OPS *ops,
    void *ops_ctx,
    const dm_u8 *req,
    dm_u32 req_len,
    dm_u8 *rsp,
    dm_u32 rsp_cap);

dm_u32 QcomMbimBuildIndicate(
    dm_u8 *out,
    dm_u32 cap,
    const dm_u8 uuid[16],
    dm_u32 cid,
    const dm_u8 *info,
    dm_u32 info_len);

dm_u32 QcomMbimBuildIndSubscriberReady(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndRadioState(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndRegisterState(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndPacketService(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndSignalState(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndConnect(const QCOM_MBIM_STATE *st, dm_u32 session_id, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndIpConfig(const QCOM_MBIM_STATE *st, dm_u32 session_id, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndSlotStatus(const QCOM_MBIM_STATE *st, dm_u32 slot_idx, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndSmsConfig(const QCOM_MBIM_STATE *st, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndSmsRead(const QCOM_MBIM_STATE *st, dm_u32 msg_index, dm_u8 *out, dm_u32 cap);
dm_u32 QcomMbimBuildIndSmsStatus(const QCOM_MBIM_STATE *st, dm_u32 flag, dm_u32 msg_index, dm_u8 *out, dm_u32 cap);

#ifdef __cplusplus
}
#endif

#endif
