#ifndef QCOM_MODEM_H
#define QCOM_MODEM_H

#include <ntifs.h>
#include <wdf.h>
#include "abi.h"

#define QCOM_SMEM_PHYS              0x81D00000ULL
#define QCOM_SMEM_SIZE              0x00200000u
#define QCOM_TCSR_MUTEX_PHYS        0x01F43000ULL
#define QCOM_IPCC_PHYS              0x00406000ULL

#define QCOM_SMEM_TOC_MAGIC         0x434F5424u
#define QCOM_SMEM_PART_MAGIC        0x54525024u
#define QCOM_SMEM_CANARY            0xA5A5u

#define QCOM_MPSS_LOCAL_PID         0u
#define QCOM_MPSS_REMOTE_PID        1u
#define QCOM_MPSS_CRASH_SMEM_ITEM   421u

#define QCOM_IPCC_SEND_ID           0x0Cu
#define QCOM_IPCC_CLIENT_MPSS       2u
#define QCOM_IPCC_SIGNAL_GLINK      0u
#define QCOM_IPCC_SIGNAL_SMP2P      2u

#define QCOM_SMP2P_MAGIC            0x504D5324u
#define QCOM_MPSS_SMP2P_IN_ITEM     435u  
#define QCOM_MPSS_SMP2P_OUT_ITEM    428u  
#define QCOM_SMP2P_ITEM_SIZE        0x158u

#define QCOM_GLINK_DESC_ITEM        478u
#define QCOM_GLINK_TX_ITEM          479u
#define QCOM_GLINK_RX_ITEM          480u

#define GLINK_CMD_VERSION           0u
#define GLINK_CMD_VERSION_ACK       1u
#define GLINK_CMD_OPEN              2u
#define GLINK_CMD_CLOSE             3u
#define GLINK_CMD_OPEN_ACK          4u
#define GLINK_CMD_INTENT            5u
#define GLINK_CMD_RX_DONE           6u
#define GLINK_CMD_RX_INTENT_REQ     7u
#define GLINK_CMD_INTENT_REQ_ACK    8u
#define GLINK_CMD_TX_DATA           9u
#define GLINK_CMD_CLOSE_ACK         11u
#define GLINK_CMD_TX_DATA_CONT      12u
#define GLINK_CMD_READ_NOTIF        13u
#define GLINK_CMD_RX_DONE_REUSE     14u
#define GLINK_CMD_SIGNALS           15u
#define GLINK_FEATURES              1u

#define QCOM_MODEM_IPCRTR_CID       1u
#define QCOM_MODEM_DS_CID           2u

#define MPSS_DTB_PAS_ID             0x26u
#define MPSS_DTB_MEM_PHYS           0x9B000000ULL
#define MPSS_DTB_MEM_SIZE           0x00080000u

#define MPSS_PAS_ID                 4u
#define MPSS_MEM_PHYS               0x8BA00000ULL
#define MPSS_MEM_SIZE               0x0F600000u

#define MPSS_DSM1_PHYS              0x84A00000ULL
#define MPSS_DSM1_SIZE              0x04900000u
#define MPSS_DSM2_PHYS              0x89300000ULL
#define MPSS_DSM2_SIZE              0x00A80000u

#define MPSS_RMTFS_SIZE             0x00400000u

#define QCOM_IPA_REG_PHYS           0x03F40000ULL
#define QCOM_IPA_REG_SIZE           0x00010000u
#define QCOM_IPA_MEM_PHYS           0x03F50000ULL
#define QCOM_IPA_MEM_SIZE           0x00005000u
#define QCOM_IPA_GSI_PHYS           0x03E04000ULL
#define QCOM_IPA_GSI_SIZE           0x000FC000u
#define QCOM_IPA_PAS_ID             15u  
#define QCOM_IPA_GSI_MEM_PHYS       0x9B090000ULL
#define QCOM_IPA_GSI_MEM_SIZE       0x0000A000u
#define QCOM_IPA_SMEM_ITEM          497u
#define QCOM_IPA_SMEM_SIZE          0x0000D800u
#define QCOM_IPA_SMMU_SID_0         0x4A0u
#define QCOM_IPA_SMMU_SID_1         0x4A2u

NTSTATUS QcomModemTransportStart(VOID);
VOID QcomModemTransportStop(VOID);
VOID QcomModemTransportWake(VOID);
BOOLEAN QcomModemTransportIsAlive(VOID);
VOID QcomModemFillSnapshot(QCOM_MODEM_SNAPSHOT *snap);
VOID QcomModemDumpSmem(QCOM_MODEM_SMEM_DUMP *dump);
NTSTATUS QcomModemSmemAllocItem(ULONG item, ULONG size, ULONGLONG *phys_out);
NTSTATUS QcomModemQrtrSend(const UCHAR *data, ULONG len);
NTSTATUS QcomModemQrtrRecv(ULONG timeout_ms, ULONG filter_port, QCOM_MODEM_QRTR_RX_REP *rep);
NTSTATUS QcomModemAtSend(const UCHAR *data, ULONG len);
NTSTATUS QcomModemAtRecv(ULONG timeout_ms, QCOM_MODEM_AT_RX_REP *rep);

NTSTATUS QcomScmCall4Ex(
    ULONGLONG fn_id,
    ULONGLONG arginfo,
    ULONGLONG arg0,
    ULONGLONG arg1,
    ULONGLONG arg2,
    ULONGLONG arg3,
    ULONGLONG *res_a0,
    ULONGLONG *res_a1,
    ULONGLONG *res_a2,
    ULONGLONG *res_a3,
    ULONG *wq_sleeps_out,
    ULONG *wq_timeouts_out,
    ULONG *last_wq_ctx_out);
NTSTATUS QcomScmCall4(
    ULONGLONG fn_id,
    ULONGLONG arginfo,
    ULONGLONG arg0,
    ULONGLONG arg1,
    ULONGLONG arg2,
    ULONGLONG arg3,
    ULONGLONG *res_a0,
    ULONGLONG *res_a1,
    ULONGLONG *res_a2,
    ULONGLONG *res_a3);
NTSTATUS QcomMpssBootFromWindows(QCOM_MODEM_BOOT_REPLY *reply);
NTSTATUS QcomMpssShutdownFromWindows(QCOM_MODEM_BOOT_REPLY *reply);
NTSTATUS QcomPasVoteIpaPower(BOOLEAN enable, ULONG *ip0_vote_out);
NTSTATUS QcomPasBootIpaFws(QCOM_MODEM_BOOT_REPLY *reply);
VOID QcomMpssGetRmtfsInfo(QCOM_MODEM_RMTFS_INFO *info);
BOOLEAN QcomMpssIsBooted(VOID);
BOOLEAN QcomMpssIsDsmAssigned(VOID);
NTSTATUS QcomMpssRmtfsRead(ULONG offset, UCHAR *dst, ULONG len);
NTSTATUS QcomMpssRmtfsWrite(ULONG offset, const UCHAR *src, ULONG len);
VOID QcomMpssCleanup(VOID);

NTSTATUS QcomQteeInit(QCOM_MODEM_QTEE_INFO *info_out);
NTSTATUS QcomQteeInvoke(const QCOM_MODEM_QTEE_INVOKE_REQ *req, QCOM_MODEM_QTEE_INVOKE_REP *rep);
NTSTATUS QcomQteeListenerCreate(const QCOM_MODEM_QTEE_LISTENER_REQ *req, QCOM_MODEM_QTEE_LISTENER_REP *rep);
NTSTATUS QcomQteeCbWait(ULONG timeout_ms, QCOM_MODEM_QTEE_CB_EVENT *ev_out);
NTSTATUS QcomQteeCbReply(const QCOM_MODEM_QTEE_CB_REPLY *rep);
NTSTATUS QcomQteeShmRead(ULONG slot, ULONG offset, UCHAR *dst, ULONG len);
NTSTATUS QcomQteeShmWrite(ULONG slot, ULONG offset, const UCHAR *src, ULONG len);
VOID QcomQteeCleanup(VOID);

VOID QcomIpaSetDevice(WDFDEVICE device);
NTSTATUS QcomIpaStart(QCOM_MODEM_IPA_STATUS *status_out);
NTSTATUS QcomIpaEnableData(QCOM_MODEM_IPA_STATUS *status_out);
VOID QcomIpaGetStatus(QCOM_MODEM_IPA_STATUS *status_out);
NTSTATUS QcomIpaTx(const UCHAR *data, ULONG len);
NTSTATUS QcomIpaRx(ULONG timeout_ms, QCOM_MODEM_IPA_RX_REP *rep);
VOID QcomIpaStop(VOID);

#endif
