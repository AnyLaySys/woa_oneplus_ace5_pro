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

#define QCOM_MODEM_MAX_QRTR_PKT         16384u
#define QCOM_MODEM_MAX_QRTR_SERVERS     64u
#define QCOM_MODEM_PORT_GNSS            0x402Cu
#define QCOM_MODEM_MAX_RMTFS_IO         65536u

#define QCOM_MODEM_SNAPSHOT_IOCTL       0x80022004u
#define QCOM_MODEM_BOOT_MPSS_IOCTL      0x80022008u
#define QCOM_MODEM_SHUTDOWN_MPSS_IOCTL  0x8002200Cu
#define QCOM_MODEM_QRTR_TX_IOCTL        0x80022010u
#define QCOM_MODEM_QRTR_RX_IOCTL        0x80022014u
#define QCOM_MODEM_RMTFS_INFO_IOCTL     0x80022018u
#define QCOM_MODEM_RMTFS_READ_IOCTL     0x8002201Cu
#define QCOM_MODEM_RMTFS_WRITE_IOCTL    0x80022020u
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

#define QCOM_WDA_AGGR_QMAPV5            9u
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
    dm_u32 MpssAlive;
    dm_u32 IpcrtrOpen;
    dm_u32 ServerCount;
    QCOM_MODEM_QRTR_SERVER Servers[QCOM_MODEM_MAX_QRTR_SERVERS];
} QCOM_MODEM_SNAPSHOT;

typedef struct {
    dm_i32 NtStatus;
    dm_u64 ScmRes0;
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
    dm_u32 Started;
    dm_u32 DataEnabled;
    dm_i32 NtStatus;
    dm_u32 MemOffset;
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
    dm_u32 Reserved0;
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
