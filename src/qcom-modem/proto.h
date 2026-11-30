#ifndef QCOM_MODEM_PROTO_H
#define QCOM_MODEM_PROTO_H

#include <stddef.h>
#include "abi.h"

#define QCOM_QRTR_VER_1                 1u
#define QCOM_QRTR_VER_2                 3u
#define QCOM_QRTR_TYPE_DATA             1u
#define QCOM_QRTR_TYPE_HELLO            2u
#define QCOM_QRTR_TYPE_BYE              3u
#define QCOM_QRTR_TYPE_NEW_SERVER       4u
#define QCOM_QRTR_TYPE_DEL_SERVER       5u
#define QCOM_QRTR_TYPE_RESUME_TX        7u
#define QCOM_QRTR_TYPE_NEW_LOOKUP       10u
#define QCOM_QRTR_TYPE_DEL_LOOKUP       11u
#define QCOM_QRTR_PORT_CTRL             0xFFFFFFFEu
#define QCOM_QRTR_LOCAL_NODE            1u

#define QCOM_QMI_SVC_WDS                0x01u
#define QCOM_QMI_SVC_DMS                0x02u
#define QCOM_QMI_SVC_NAS                0x03u
#define QCOM_QMI_SVC_WMS                0x05u
#define QCOM_QMI_SVC_VOICE              0x09u
#define QCOM_QMI_SVC_UIM                0x0Bu
#define QCOM_QMI_SVC_RMTFS              0x0Eu    
#define QCOM_QMI_SVC_IMS                0x12u    
#define QCOM_QMI_SVC_WDA                0x1Au
#define QCOM_QMI_SVC_IMSA               0x21u    
#define QCOM_QMI_SVC_DPM                0x2Fu    
#define QCOM_QMI_SVC_IPA                0x31u    
#define QCOM_QMI_SVC_SERVREG_LOC        0x40u    
#define QCOM_QRTR_SVC_QWESC             0x55u    
#define QCOM_QMI_SVC_IMSDCM             0x0302u  
#define QCOM_QRTR_SVC_QTEELS            0x0423u  
#define QCOM_QRTR_SVC_TQFTP             0x1000u  
#define QCOM_QRTR_SVC_MINK_MODEM        0x1395u  

#define QCOM_MODEM_PORT_RMTFS           0x4010u
#define QCOM_MODEM_PORT_PDMAP           0x4011u
#define QCOM_MODEM_PORT_TQFTP           0x4012u
#define QCOM_MODEM_PORT_IPA             0x4013u
#define QCOM_MODEM_PORT_IPA_CLIENT      0x4014u
#define QCOM_MODEM_PORT_MINK            0x4015u
#define QCOM_MODEM_PORT_QTEELS          0x4016u
#define QCOM_MODEM_PORT_QWESC_CLI       0x4017u
#define QCOM_MODEM_PORT_IMSDCM          0x4018u
#define QCOM_MODEM_PORT_QMI_CLIENT      0x4020u
#define QCOM_MODEM_PORT_MBIM_CLI        0x4028u
#define QCOM_MODEM_PORT_IMS_WDS         0x4029u
#define QCOM_MODEM_PORT_WMS_CLI         0x402Au
#define QCOM_MODEM_PORT_VOICE_CLI       0x402Bu
#define QCOM_MODEM_PORT_VOICE_CLI1      0x402Cu
#define QCOM_MODEM_PORT_WMS_CLI1        0x402Du

#define QCOM_QMI_REQUEST                0x00u
#define QCOM_QMI_RESPONSE               0x02u
#define QCOM_QMI_INDICATION             0x04u

#define QCOM_RMTFS_OPEN                 0x01u
#define QCOM_RMTFS_CLOSE                0x02u
#define QCOM_RMTFS_RW_IOVEC             0x03u
#define QCOM_RMTFS_ALLOC_BUFF           0x04u
#define QCOM_RMTFS_GET_DEV_ERROR        0x05u
#define QCOM_RMTFS_FORCE_SYNC           0x06u

#define QCOM_RMTFS_SECTOR_SIZE          512u
#define QCOM_RMTFS_MAX_HANDLES          8u

#define QCOM_SERVREG_IND_REGISTER       0x20u
#define QCOM_SERVREG_GET_DOMAIN_LIST    0x21u
#define QCOM_SERVREG_PFR                0x22u

#define QCOM_DMS_GET_MODEL              0x0022u
#define QCOM_DMS_GET_REV                0x0023u
#define QCOM_DMS_GET_IDS                0x0025u
#define QCOM_DMS_GET_OP_MODE            0x002Du
#define QCOM_DMS_SET_OP_MODE            0x002Eu
#define QCOM_UIM_READ_TRANSPARENT       0x0020u
#define QCOM_UIM_GET_CARD_STATUS        0x002Fu
#define QCOM_UIM_SWITCH_SLOT            0x0047u
#define QCOM_UIM_GET_SLOTS_STATUS       0x0048u
#define QCOM_NAS_GET_SERVING_SYSTEM     0x0024u
#define QCOM_NAS_GET_SIGNAL_INFO        0x004Fu

#define QCOM_IPA_QMI_IND_REGISTER       0x0020u
#define QCOM_IPA_QMI_INIT_DRIVER        0x0021u
#define QCOM_IPA_QMI_INIT_COMPLETE      0x0022u
#define QCOM_IPA_QMI_DRIVER_INIT_DONE   0x0035u

#define QCOM_WDA_SET_DATA_FORMAT        0x0020u
#define QCOM_WDA_GET_DATA_FORMAT        0x0021u
#define QCOM_DPM_OPEN_PORT              0x0020u
#define QCOM_DPM_CLOSE_PORT             0x0021u
#define QCOM_WDA_EP_TYPE_EMBEDDED       4u  
#define QCOM_WDA_LINK_RAW_IP            2u
#define QCOM_WDA_AGGR_QMAP              5u
#define QCOM_WDA_AGGR_QMAPV5            9u

#define QCOM_WDS_START_NET              0x0020u
#define QCOM_WDS_STOP_NET               0x0021u
#define QCOM_WDS_GET_PKT_SRVC_STATUS    0x0022u
#define QCOM_WDS_GET_SETTINGS           0x002Du
#define QCOM_WDS_SET_IP_FAMILY          0x004Du
#define QCOM_WDS_BIND_SUBSCRIPTION      0x00AFu
#define QCOM_WDS_BIND_MUX_DATA_PORT     0x00A2u

#define QCOM_QMAP_FLAG_PAD_MASK         0x3Fu
#define QCOM_QMAP_FLAG_NEXT_HDR         0x40u
#define QCOM_QMAP_FLAG_CMD              0x80u
#define QCOM_QMAPV5_HDR_TYPE_CSUM       0x04u  

#define QCOM_TFTP_OP_RRQ                1u
#define QCOM_TFTP_OP_WRQ                2u
#define QCOM_TFTP_OP_DATA               3u
#define QCOM_TFTP_OP_ACK                4u
#define QCOM_TFTP_OP_ERROR              5u
#define QCOM_TFTP_OP_OACK               6u

typedef struct {
    dm_u32 Version;
    dm_u32 Type;
    dm_u32 SrcNode;
    dm_u32 SrcPort;
    dm_u32 ConfirmRx;
    dm_u32 Size;
    dm_u32 DstNode;
    dm_u32 DstPort;
    const dm_u8 *Payload;
} QCOM_QRTR_PACKET;

typedef struct {
    dm_u8 Flags;
    dm_u16 TxnId;
    dm_u16 MsgId;
    dm_u16 TlvLen;
    const dm_u8 *Tlvs;
} QCOM_QMI_MSG;

typedef struct {
    dm_u8 Type;
    dm_u16 Len;
    const dm_u8 *Val;
} QCOM_QMI_TLV;

dm_u32 QcomQrtrPackV1(dm_u8 *out, dm_u32 cap, dm_u32 type, dm_u32 src_node, dm_u32 src_port,
                      dm_u32 dst_node, dm_u32 dst_port, const dm_u8 *payload, dm_u32 payload_len);
dm_u32 QcomQrtrPackNewServer(dm_u8 *out, dm_u32 cap, dm_u32 service, dm_u32 instance,
                             dm_u32 node, dm_u32 port, dm_u32 dst_node);
dm_u32 QcomQrtrPackDelServer(dm_u8 *out, dm_u32 cap, dm_u32 service, dm_u32 instance,
                             dm_u32 node, dm_u32 port, dm_u32 dst_node);
int QcomQrtrUnpack(const dm_u8 *raw, dm_u32 len, QCOM_QRTR_PACKET *pkt);

int QcomQmiDecode(const dm_u8 *buf, dm_u32 len, QCOM_QMI_MSG *msg);
dm_u32 QcomQmiBegin(dm_u8 *buf, dm_u32 cap, dm_u8 flags, dm_u16 txn_id, dm_u16 msg_id);
dm_u32 QcomQmiAddTlv(dm_u8 *buf, dm_u32 cap, dm_u32 pos, dm_u8 type, const void *val, dm_u16 len);
dm_u32 QcomQmiAddResult(dm_u8 *buf, dm_u32 cap, dm_u32 pos, dm_u16 result, dm_u16 error);
void QcomQmiFinish(dm_u8 *buf, dm_u32 total_len);
int QcomQmiTlvNext(const dm_u8 *tlvs, dm_u32 tlv_len, dm_u32 *cursor, QCOM_QMI_TLV *out);

typedef struct {
    int (*ReadPartition)(void *ctx, const char *part_name, dm_u64 byte_off, dm_u8 *dst, dm_u32 len);
    int (*WritePartition)(void *ctx, const char *part_name, dm_u64 byte_off, const dm_u8 *src, dm_u32 len);
    int (*SyncPartition)(void *ctx, const char *part_name);
    int (*ReadShmem)(void *ctx, dm_u32 shmem_off, dm_u8 *dst, dm_u32 len);
    int (*WriteShmem)(void *ctx, dm_u32 shmem_off, const dm_u8 *src, dm_u32 len);
} QCOM_RMTFS_OPS;

typedef struct {
    int Used;
    dm_u32 CallerId;
    char PartName[16];
} QCOM_RMTFS_HANDLE;

typedef struct {
    dm_u64 ShmemPhys;
    dm_u32 ShmemSize;
    dm_u32 NextCallerId;
    QCOM_RMTFS_HANDLE Handles[QCOM_RMTFS_MAX_HANDLES];
    const QCOM_RMTFS_OPS *Ops;
    void *OpsCtx;
    dm_u32 OpenCount;
    dm_u32 ReadSectors;
    dm_u32 WriteSectors;
} QCOM_RMTFS_SERVER;

const char *QcomRmtfsMapPath(const char *modem_path);
void QcomRmtfsInit(QCOM_RMTFS_SERVER *srv, dm_u64 shmem_phys, dm_u32 shmem_size,
                   const QCOM_RMTFS_OPS *ops, void *ops_ctx);
dm_u32 QcomRmtfsHandleQmi(QCOM_RMTFS_SERVER *srv, const dm_u8 *req, dm_u32 req_len,
                          dm_u8 *resp, dm_u32 resp_cap);

#define QCOM_PDMAP_MAX_DOMAINS          16u
#define QCOM_PDMAP_MAX_SERVICES         128u
#define QCOM_PDMAP_STR_MAX              64u

typedef struct {
    char Name[QCOM_PDMAP_STR_MAX];
    dm_u32 Instance;
    dm_u8 ServiceDataValid;
    dm_u32 ServiceData;
} QCOM_PD_DOMAIN;

typedef struct {
    char ServiceName[QCOM_PDMAP_STR_MAX];
    dm_u32 DomainIdx;
} QCOM_PD_SERVICE;

typedef struct {
    dm_u32 DomainCount;
    dm_u32 ServiceCount;
    dm_u16 DbRevCount;
    QCOM_PD_DOMAIN Domains[QCOM_PDMAP_MAX_DOMAINS];
    QCOM_PD_SERVICE Services[QCOM_PDMAP_MAX_SERVICES];
} QCOM_PDMAP_DB;

void QcomPdMapInit(QCOM_PDMAP_DB *db);
int QcomPdMapLoadJson(QCOM_PDMAP_DB *db, const char *json, dm_u32 len);
dm_u32 QcomPdMapHandleQmi(const QCOM_PDMAP_DB *db, const dm_u8 *req, dm_u32 req_len,
                          dm_u8 *resp, dm_u32 resp_cap);

#define QCOM_TQFTP_DOMAIN_RO            1
#define QCOM_TQFTP_DOMAIN_RW            2
#define QCOM_TQFTP_DOMAIN_SHARED        3
#define QCOM_TQFTP_MAX_SESSIONS         16u

typedef struct {
    int Domain;
    char RelPath[128];
} QCOM_TQFTP_PATH;

typedef struct {
    int (*StatFile)(void *ctx, const QCOM_TQFTP_PATH *path, dm_u32 *size_out);
    int (*ReadFileAt)(void *ctx, const QCOM_TQFTP_PATH *path, dm_u32 offset, dm_u8 *dst, dm_u32 len, dm_u32 *got_out);
    int (*WriteFileAt)(void *ctx, const QCOM_TQFTP_PATH *path, dm_u32 offset, const dm_u8 *src, dm_u32 len, int truncate);
    int (*DeleteFile)(void *ctx, const QCOM_TQFTP_PATH *path);
} QCOM_TQFTP_OPS;

typedef struct {
    int Active;
    int IsWrite;
    int Finished;
    QCOM_TQFTP_PATH Path;
    dm_u32 FileSize;
    dm_u32 EndOffset;
    dm_u32 BlkSize;
    dm_u32 SeekOffset;
    dm_u16 NextBlock;
    dm_u32 RemoteNode;
    dm_u32 RemotePort;
    dm_u32 LastSeq;
} QCOM_TQFTP_SESSION;

typedef struct {
    dm_u32 Seq;
    QCOM_TQFTP_SESSION Sessions[QCOM_TQFTP_MAX_SESSIONS];
} QCOM_TQFTP_SERVER;

int QcomTqftpResolvePath(const char *tftp_path, int is_write, QCOM_TQFTP_PATH *out);
void QcomTqftpServerInit(QCOM_TQFTP_SERVER *srv);
dm_u32 QcomTqftpHandlePacket(QCOM_TQFTP_SESSION *sess, const QCOM_TQFTP_OPS *ops, void *ops_ctx,
                             dm_u32 src_node, dm_u32 src_port,
                             const dm_u8 *req, dm_u32 req_len, dm_u8 *resp, dm_u32 resp_cap);
dm_u32 QcomTqftpServerHandlePacket(QCOM_TQFTP_SERVER *srv, const QCOM_TQFTP_OPS *ops, void *ops_ctx,
                                   dm_u32 src_node, dm_u32 src_port,
                                   const dm_u8 *req, dm_u32 req_len, dm_u8 *resp, dm_u32 resp_cap);

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    char Text[128];
    dm_u8 OperatingMode;
    dm_u8 HasOperatingMode;
} QCOM_DMS_INFO;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u8 SlotCount;
    dm_u8 CardState[2];  
    dm_u8 UpinState[2];
    dm_u8 AppCount[2];
    dm_u8 PrimaryAppType[2];  
} QCOM_UIM_CARD_STATUS;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u8 RegState;  
    dm_u8 CsAttach;
    dm_u8 PsAttach;
    dm_u8 SelectedNetwork;
    dm_u8 RadioIfCount;
    dm_u8 RadioIf[8];  
    dm_u16 Mcc;
    dm_u16 Mnc;
    dm_u8 HasPlmn;
    char OperatorName[64];
} QCOM_NAS_SERVING_SYSTEM;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u8 HasLte;
    dm_i32 LteRssi;
    dm_i32 LteRsrq;
    dm_i32 LteRsrp;
    dm_i32 LteSnr;
    dm_u8 HasNr5g;
    dm_i32 Nr5gRsrp;
    dm_i32 Nr5gSnr;
    dm_i32 Nr5gRsrq;
} QCOM_NAS_SIGNAL_INFO;

dm_u32 QcomQmiBuildEmptyReq(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u16 msg_id);
dm_u32 QcomDmsBuildSetOpMode(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 mode);
int QcomDmsDecodeStringResp(const dm_u8 *buf, dm_u32 len, dm_u16 expected_msg_id, QCOM_DMS_INFO *out);
int QcomDmsDecodeOpModeResp(const dm_u8 *buf, dm_u32 len, QCOM_DMS_INFO *out);
int QcomUimDecodeCardStatus(const dm_u8 *buf, dm_u32 len, QCOM_UIM_CARD_STATUS *out);
int QcomNasDecodeServingSystem(const dm_u8 *buf, dm_u32 len, QCOM_NAS_SERVING_SYSTEM *out);
int QcomNasDecodeSignalInfo(const dm_u8 *buf, dm_u32 len, QCOM_NAS_SIGNAL_INFO *out);

typedef struct {
    int ModemReady;
    int IndRegistered;
    int UcReady;
    int InitDriverSent;
    int InitCompleteSent;
    dm_u32 ModemClientNode;
    dm_u32 ModemClientPort;
    dm_u16 NextIndTxn;
    dm_u16 NextCliTxn;
} QCOM_IPA_QMI_SERVER;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u32 LinkProtocol;
    dm_u32 UlAggrProto;
    dm_u32 DlAggrProto;
    dm_u32 DlMaxDatagrams;
    dm_u32 DlMaxSize;
} QCOM_WDA_FORMAT_RESP;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u32 PacketDataHandle;
    dm_u16 CallEndReason;
    dm_u16 VerboseType;
    dm_u16 VerboseReason;
} QCOM_WDS_START_RESP;

typedef struct {
    dm_u16 QmiResult;
    dm_u16 QmiError;
    dm_u8 HasIpv4;
    dm_u32 Ipv4Addr;     
    dm_u32 SubnetMask;
    dm_u32 Gateway;
    dm_u32 Dns1;
    dm_u32 Dns2;
    dm_u32 Mtu;
    dm_u8 IpFamily;
    dm_u8 HasIpv6;
    dm_u8 Ipv6Addr[16];  
    dm_u8 Ipv6Prefix;
    dm_u8 HasPcscf;
} QCOM_WDS_SETTINGS;

typedef struct {
    dm_u8 MuxId;
    dm_u8 IsCmd;
    dm_u8 HasNextHdr;
    dm_u8 PadLen;
    dm_u32 PayloadOff;
    dm_u32 PayloadLen;
    dm_u32 FrameBytes;
} QCOM_QMAP_FRAME;

void QcomIpaQmiServerInit(QCOM_IPA_QMI_SERVER *srv);
dm_u32 QcomIpaBuildInitDriverReq(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 mem_offset, dm_u8 skip_uc_load);
dm_u32 QcomIpaBuildInitCompleteInd(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id);
dm_u32 QcomIpaHandleServerQmi(QCOM_IPA_QMI_SERVER *srv, dm_u32 src_node, dm_u32 src_port,
                              const dm_u8 *req, dm_u32 req_len, dm_u8 *resp, dm_u32 resp_cap,
                              int *should_send_ind_out);
int QcomIpaHandleClientResp(QCOM_IPA_QMI_SERVER *srv, const dm_u8 *resp, dm_u32 resp_len,
                            dm_u16 *qmi_res_out, dm_u16 *qmi_err_out, int *should_send_ind_out);

dm_u32 QcomDpmBuildOpenPort(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id,
                            dm_u32 ep_type, dm_u32 iface_id, dm_u32 rx_id, dm_u32 tx_id);
dm_u32 QcomWdaBuildSetDataFormat(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id,
                                 dm_u32 aggr_proto, dm_u32 dl_max_size, dm_u32 iface_id);
int QcomWdaDecodeSetDataFormat(const dm_u8 *buf, dm_u32 len, QCOM_WDA_FORMAT_RESP *out);

dm_u32 QcomWdsBuildBindSubscription(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 subscription);
dm_u32 QcomWdsBuildBindMux(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 iface_id, dm_u8 mux_id);
dm_u32 QcomWdsBuildSetIpFamily(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 family);
dm_u32 QcomWdsBuildStartNet(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, const char *apn, dm_u8 ip_family);
dm_u32 QcomWdsBuildStartNetIms(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, const char *apn,
                               dm_u8 ip_family, dm_u8 profile_3gpp, dm_u8 call_type);
int QcomWdsDecodeStartNet(const dm_u8 *buf, dm_u32 len, QCOM_WDS_START_RESP *out);
dm_u32 QcomWdsBuildGetSettings(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id);
dm_u32 QcomWdsBuildGetSettingsMask(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 req_mask);
int QcomWdsDecodeSettings(const dm_u8 *buf, dm_u32 len, QCOM_WDS_SETTINGS *out);
int QcomWdsDecodePktSrvcStatus(const dm_u8 *buf, dm_u32 len, dm_u8 *conn_status_out);
dm_u32 QcomWdsBuildStopNet(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 pdh);

dm_u32 QcomQmapV1Pack(dm_u8 *out, dm_u32 cap, dm_u8 mux_id, const dm_u8 *ip_pkt, dm_u32 ip_len);
dm_u32 QcomQmapV5Pack(dm_u8 *out, dm_u32 cap, dm_u8 mux_id, const dm_u8 *ip_pkt, dm_u32 ip_len);
int QcomQmapNextFrame(const dm_u8 *buf, dm_u32 len, dm_u32 *cursor, QCOM_QMAP_FRAME *out);

dm_u16 QcomInetChecksum(const dm_u8 *data, dm_u32 len);
dm_u32 QcomBuildIpv4IcmpEcho(dm_u8 *out, dm_u32 cap, dm_u32 src_ip, dm_u32 dst_ip,
                             dm_u16 icmp_id, dm_u16 icmp_seq, dm_u32 payload_len);
int QcomParseIpv4IcmpReply(const dm_u8 *pkt, dm_u32 len, dm_u32 *src_ip_out, dm_u32 *dst_ip_out,
                           dm_u8 *ttl_out, dm_u16 *id_out, dm_u16 *seq_out);

void QcomWwanComputeSubnet(dm_u32 ip_host, dm_u32 *mask_out, dm_u32 *gw_out, dm_u8 *prefix_out);
int QcomWwanHandleTxEth(const dm_u8 *eth, dm_u32 eth_len,
                        const dm_u8 local_mac[6], const dm_u8 gw_mac[6],
                        dm_u32 local_ip, dm_u32 gw_ip,
                        dm_u8 mux_id, dm_u32 aggr_proto,
                        dm_u8 *qmap_out, dm_u32 qmap_cap, dm_u32 *qmap_len_out,
                        dm_u8 *arp_reply_out, dm_u32 arp_cap, dm_u32 *arp_len_out);
dm_u32 QcomWwanWrapRxIpv4(const dm_u8 *ip_pkt, dm_u32 ip_len,
                          const dm_u8 local_mac[6], const dm_u8 gw_mac[6],
                          dm_u8 *eth_out, dm_u32 eth_cap);

int QcomDmsDecodeImei(const dm_u8 *buf, dm_u32 len, char *imei_out, dm_u32 cap);
dm_u32 QcomUimBuildReadTransparent(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id,
                                   dm_u8 session_type, dm_u16 file_id,
                                   const dm_u8 *path, dm_u8 path_len);
int QcomUimDecodeReadTransparent(const dm_u8 *buf, dm_u32 len,
                                 dm_u8 *data_out, dm_u32 cap, dm_u32 *len_out);
void QcomUimDecodeIccidBcd(const dm_u8 *bcd, dm_u32 bcd_len, char *out, dm_u32 cap);
void QcomUimDecodeImsiBcd(const dm_u8 *bcd, dm_u32 bcd_len, char *out, dm_u32 cap);
dm_u32 QcomUimBuildSwitchSlot(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 logical_slot, dm_u32 physical_slot);

#endif
