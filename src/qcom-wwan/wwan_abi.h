#ifndef QCOM_WWAN_ABI_H
#define QCOM_WWAN_ABI_H

#include "../qcom-modem/abi.h"

#define QCOM_WWAN_DEVICE_NAME_W       L"\\Device\\QcomWwan"
#define QCOM_WWAN_SYMLINK_NAME_W      L"\\DosDevices\\QcomWwan"
#define QCOM_WWAN_USER_PATH_W         L"\\\\.\\QcomWwan"

#define QCOM_WWAN_CTL_CODE(fn)        ((0x00000022u << 16) | ((fn) << 2))
#define QCOM_WWAN_IOCTL_BASE          0x820u
#define QCOM_WWAN_SET_LINK_IOCTL      QCOM_WWAN_CTL_CODE(QCOM_WWAN_IOCTL_BASE + 0u)
#define QCOM_WWAN_GET_STATS_IOCTL     QCOM_WWAN_CTL_CODE(QCOM_WWAN_IOCTL_BASE + 1u)
#define QCOM_WWAN_MBIM_ATTACH_IOCTL   QCOM_WWAN_CTL_CODE(QCOM_WWAN_IOCTL_BASE + 2u)
#define QCOM_WWAN_MBIM_RX_IOCTL       QCOM_WWAN_CTL_CODE(QCOM_WWAN_IOCTL_BASE + 3u)
#define QCOM_WWAN_MBIM_TX_IOCTL       QCOM_WWAN_CTL_CODE(QCOM_WWAN_IOCTL_BASE + 4u)

#define QCOM_WWAN_MBIM_MAX_FRAG       4096u

typedef struct {
    dm_u32 Size;
    dm_u32 LinkUp;          
    dm_u32 Ipv4HostOrder;   
    dm_u32 GwHostOrder;     
    dm_u32 Mtu;             
    dm_u32 MuxId;           
    dm_u32 AggrProto;       
    dm_u32 SessionId;       
} QCOM_WWAN_LINK_CFG;

typedef struct {
    dm_u32 Attach;          
    dm_u32 Reserved;
} QCOM_WWAN_MBIM_ATTACH_REQ;

typedef struct {
    dm_u32 TimeoutMs;
    dm_u32 Reserved;
} QCOM_WWAN_MBIM_WAIT_REQ;

typedef struct {
    dm_u32 Length;
    dm_u32 Flags;
    dm_u8 Data[QCOM_WWAN_MBIM_MAX_FRAG];
} QCOM_WWAN_MBIM_MSG;

typedef struct {
    dm_u32 Size;
    dm_u32 LinkUp;
    dm_u32 ModemConnected;
    dm_u32 Ipv4HostOrder;
    dm_u32 GwHostOrder;
    dm_u32 Mtu;
    dm_u32 MuxId;
    dm_u32 AggrProto;
    dm_u64 TxEthFrames;
    dm_u64 TxIpv4Sent;
    dm_u64 TxArpReplies;
    dm_u64 TxDropped;
    dm_u64 RxQmapBatches;
    dm_u64 RxIpv4Delivered;
    dm_u64 RxDropped;
    dm_i32 LastModemStatus;
    dm_u32 ServiceAttached;
    dm_u32 AdapterCount;
    dm_u32 MbimCmdRx;
    dm_u32 MbimRspTx;
    dm_u32 MbimFallback;
    dm_u32 MbimCmdDropped;
    dm_u32 MbimRspDropped;
} QCOM_WWAN_STATS;

#endif
