#ifndef QCOM_MODEM_ABI_H
#define QCOM_MODEM_ABI_H

#ifdef _KERNEL_MODE
#include <ntddk.h>
typedef UCHAR dm_u8;
typedef USHORT dm_u16;
typedef ULONG dm_u32;
typedef LONG dm_i32;
typedef ULONGLONG dm_u64;
typedef LONGLONG dm_i64;
#else
#include <stdint.h>
typedef uint8_t dm_u8;
typedef uint16_t dm_u16;
typedef uint32_t dm_u32;
typedef int32_t dm_i32;
typedef uint64_t dm_u64;
typedef int64_t dm_i64;
#endif

#define QCOM_MODEM_ABI_VERSION          1u
#define QCOM_MODEM_MAX_QRTR_PKT         16384u
#define QCOM_MODEM_MAX_QRTR_SERVERS     64u
#define QCOM_MODEM_MAX_RMTFS_IO         65536u
#define QCOM_MODEM_MAX_AT_BYTES         1024u
#define QCOM_MODEM_CRASH_REASON_MAX     128u

#define QCOM_MODEM_SNAPSHOT_IOCTL       0x80022004u
#define QCOM_MODEM_BOOT_MPSS_IOCTL      0x80022008u
#define QCOM_MODEM_SHUTDOWN_MPSS_IOCTL  0x8002200Cu
#define QCOM_MODEM_QRTR_TX_IOCTL        0x80022010u
#define QCOM_MODEM_QRTR_RX_IOCTL        0x80022014u
#define QCOM_MODEM_RMTFS_INFO_IOCTL     0x80022018u
#define QCOM_MODEM_RMTFS_READ_IOCTL     0x8002201Cu
#define QCOM_MODEM_RMTFS_WRITE_IOCTL    0x80022020u
#define QCOM_MODEM_AT_TX_IOCTL          0x80022024u
#define QCOM_MODEM_AT_RX_IOCTL          0x80022028u
#define QCOM_MODEM_DUMP_SMEM_IOCTL      0x8002202Cu
#define QCOM_MODEM_IPA_START_IOCTL      0x80022030u
#define QCOM_MODEM_IPA_ENABLE_DATA_IOCTL 0x80022034u
#define QCOM_MODEM_IPA_STATUS_IOCTL     0x80022038u
#define QCOM_MODEM_IPA_TX_IOCTL         0x8002203Cu
#define QCOM_MODEM_IPA_RX_IOCTL         0x80022040u
#define QCOM_MODEM_QTEE_INIT_IOCTL      0x80022044u
#define QCOM_MODEM_QTEE_INVOKE_IOCTL    0x80022048u
#define QCOM_MODEM_QTEE_LISTENER_IOCTL  0x8002204Cu
#define QCOM_MODEM_QTEE_CB_WAIT_IOCTL   0x80022050u
#define QCOM_MODEM_QTEE_CB_REPLY_IOCTL  0x80022054u
#define QCOM_MODEM_QTEE_SHM_READ_IOCTL  0x80022058u
#define QCOM_MODEM_QTEE_SHM_WRITE_IOCTL 0x8002205Cu

#define QCOM_MODEM_MAX_IPA_TX           4096u
#define QCOM_MODEM_MAX_IPA_RX           8192u
#define QCOM_MODEM_QTEE_MAX_ARGS        4u
#define QCOM_MODEM_QTEE_MAX_DATA        4096u
#define QCOM_MODEM_QTEE_MAX_SHM_IO      65536u

typedef struct {
    dm_u32 Service;
    dm_u32 Instance;
    dm_u32 Node;
    dm_u32 Port;
} QCOM_MODEM_QRTR_SERVER;

typedef struct {
    dm_u32 Size;
    dm_u32 Version;
    dm_u32 MpssBooted;
    dm_u32 MpssAlive;
    dm_u32 DsmAssigned;
    dm_u32 RmtfsAssigned;
    dm_u64 RmtfsPhys;
    dm_u32 RmtfsSize;
    dm_u32 RmtfsVmCount;

    dm_u32 SmemPartitionOff;
    dm_u32 SmemPartitionSize;
    dm_u32 Smp2pInValid;
    dm_u32 Smp2pInEntries;
    dm_u32 Smp2pSlaveBits;
    dm_u32 Smp2pIpaBits;
    dm_u32 Smp2pOutBits;

    dm_u32 GlinkVersionReady;
    dm_i32 LinkStatus;
    dm_u32 IpcrtrOpen;
    dm_u32 IpcrtrRcid;
    dm_u32 DsOpen;
    dm_u32 DsRcid;

    dm_u32 QrtrTxPackets;
    dm_u32 QrtrRxPackets;
    dm_u32 QrtrRxDropped;
    dm_u32 QrtrRxQueued;
    dm_u32 AtTxPackets;
    dm_u32 AtRxPackets;
    dm_u32 AtRxQueued;

    dm_u32 ServerCount;
    QCOM_MODEM_QRTR_SERVER Servers[QCOM_MODEM_MAX_QRTR_SERVERS];
    char CrashReason[QCOM_MODEM_CRASH_REASON_MAX];
} QCOM_MODEM_SNAPSHOT;

typedef struct {
    dm_u32 Size;
    dm_u32 Step;
    dm_i32 NtStatus;
    dm_i32 ScmRet;
    dm_u64 ScmRes0;
    dm_u64 ScmRes1;
    dm_u64 ScmRes2;
    dm_u32 WaitqSleeps;
    dm_u32 InterruptedRetries;
    dm_u32 DtbCrc32;
    dm_u32 ModemCrc32;
    dm_u32 DsmAssigned;
    dm_u32 RmtfsAssigned;
    dm_u64 RmtfsPhys;
    dm_u32 RmtfsSize;
    dm_u32 Smp2pSlaveBits;
    dm_u32 GlinkVersionReady;
    dm_u32 Reserved;
} QCOM_MODEM_BOOT_REPLY;

typedef struct {
    dm_u32 TimeoutMs;
    dm_u32 Reserved;
} QCOM_MODEM_RX_REQ;

typedef struct {
    dm_u32 Bytes;
    dm_u32 Remaining;
    dm_u32 RxPackets;
    dm_u32 RxDropped;
    dm_u8 Data[QCOM_MODEM_MAX_QRTR_PKT];
} QCOM_MODEM_QRTR_RX_REP;

typedef struct {
    dm_u32 Bytes;
    dm_u32 Remaining;
    dm_u32 RxPackets;
    dm_u32 Reserved;
    dm_u8 Data[QCOM_MODEM_MAX_AT_BYTES];
} QCOM_MODEM_AT_RX_REP;

typedef struct {
    dm_u32 Size;
    dm_u32 Assigned;
    dm_u64 PhysAddr;
    dm_u32 BufferSize;
    dm_u32 VmCount;
} QCOM_MODEM_RMTFS_INFO;

typedef struct {
    dm_u32 Offset;
    dm_u32 Length;
} QCOM_MODEM_RMTFS_READ_REQ;

typedef struct {
    dm_u32 Offset;
    dm_u32 Length;
    dm_u8 Data[1];  
} QCOM_MODEM_RMTFS_WRITE_REQ;

typedef struct {
    dm_u32 Size;
    dm_u32 PartitionOff;
    dm_u32 PartitionSize;
    dm_u32 DescLen;
    dm_u32 TxLen;
    dm_u32 RxLen;
    dm_u32 Smp2pInLen;
    dm_u32 Smp2pOutLen;
    dm_u8 Desc[32];
    dm_u8 TxHead[2048];
    dm_u8 RxHead[2048];
    dm_u8 Smp2pIn[128];
    dm_u8 Smp2pOut[128];
} QCOM_MODEM_SMEM_DUMP;

typedef struct {
    dm_u32 Size;
    dm_u32 Started;
    dm_u32 DataEnabled;
    dm_u32 Step;
    dm_i32 NtStatus;
    dm_i32 ScmRet;
    dm_u32 SmmuReady;
    dm_u32 SmmuReason;
    dm_u32 Ip0Vote;
    dm_u32 GsiStatus;
    dm_u32 HwFlavor0;
    dm_u32 HwParam2;
    dm_u32 HwParam4;
    dm_u32 MemOffset;
    dm_u32 MemSize;
    dm_u64 Smem497Phys;
    dm_u32 ChStateCmdTx;
    dm_u32 ChStateLanRx;
    dm_u32 ChStateModemTx;
    dm_u32 ChStateModemRx;
    dm_u32 GsiErrorLog;
    dm_u32 TxPackets;
    dm_u32 TxCompleted;
    dm_u32 RxPackets;
    dm_u32 RxDropped;
    dm_u32 RxQueued;
    dm_u32 LanRxPackets;
    dm_u32 SmmuS2cr;
    dm_u32 IpaIrqStts;
    dm_u32 UcRespWord;   
    dm_u32 UcEventWord;  
    dm_u32 UcStateWord;  
    dm_u32 UcVerWord;    
} QCOM_MODEM_IPA_STATUS;

typedef struct {
    dm_u32 Bytes;
    dm_u32 Remaining;
    dm_u32 RxPackets;
    dm_u32 RxDropped;
    dm_u8 Data[QCOM_MODEM_MAX_IPA_RX];
} QCOM_MODEM_IPA_RX_REP;

typedef struct {
    dm_u32 Size;
    dm_u32 Ready;
    dm_u32 ShmBridgeEnabled;
    dm_i32 ShmBridgeEnableRet;
    dm_i32 ShmBridgeCreateRet;
    dm_u32 ClientEnvId;
    dm_u32 QteeVersion;
    dm_u32 LastStep;
    dm_i32 LastNtStatus;
    dm_i32 LastScmRet;
    dm_i32 LastQteeResult;
    dm_u32 Reserved;
} QCOM_MODEM_QTEE_INFO;

typedef struct {
    dm_u32 ObjId;
    dm_u32 Op;
    dm_u32 NumIb;
    dm_u32 NumOb;
    dm_u32 NumIo;
    dm_u32 NumOo;
    dm_u32 InObj[QCOM_MODEM_QTEE_MAX_ARGS];
    dm_u32 IbLen[QCOM_MODEM_QTEE_MAX_ARGS];
    dm_u32 ObMaxLen[QCOM_MODEM_QTEE_MAX_ARGS];
    dm_u8 Data[QCOM_MODEM_QTEE_MAX_DATA];
} QCOM_MODEM_QTEE_INVOKE_REQ;

typedef struct {
    dm_i32 NtStatus;
    dm_i32 ScmRet;
    dm_i32 QteeResult;
    dm_u32 ResponseType;
    dm_u32 CbCount;
    dm_u32 LastCbCxt;
    dm_u32 LastCbOp;
    dm_u32 LastCbCounts;
    dm_i32 LastCbResult;
    dm_u32 Reserved;
    dm_u32 OutObj[QCOM_MODEM_QTEE_MAX_ARGS];
    dm_u32 ObLen[QCOM_MODEM_QTEE_MAX_ARGS];
    dm_u8 Data[QCOM_MODEM_QTEE_MAX_DATA];
} QCOM_MODEM_QTEE_INVOKE_REP;

typedef struct {
    dm_u32 ListenerId;
    dm_u32 ShmSize;
} QCOM_MODEM_QTEE_LISTENER_REQ;

typedef struct {
    dm_i32 NtStatus;
    dm_u32 ShmSlot;
    dm_u32 CboObjId;
    dm_u32 MemObjId;
    dm_u64 ShmPhys;
    dm_u32 ShmSize;
    dm_u32 Reserved;
} QCOM_MODEM_QTEE_LISTENER_REP;

typedef struct {
    dm_u32 CbId;
    dm_u32 ListenerId;
    dm_u32 ShmSlot;
    dm_u32 Op;
    dm_u32 ShmSize;
    dm_u32 Reserved;
} QCOM_MODEM_QTEE_CB_EVENT;

typedef struct {
    dm_u32 CbId;
    dm_i32 QteeResult;
} QCOM_MODEM_QTEE_CB_REPLY;

typedef struct {
    dm_u32 ShmSlot;
    dm_u32 Offset;
    dm_u32 Length;
    dm_u32 Reserved;
} QCOM_MODEM_QTEE_SHM_READ_REQ;

typedef struct {
    dm_u32 ShmSlot;
    dm_u32 Offset;
    dm_u32 Length;
    dm_u32 Reserved;
    dm_u8 Data[1];  
} QCOM_MODEM_QTEE_SHM_WRITE_REQ;

#endif
