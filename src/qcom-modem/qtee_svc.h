#ifndef QCOM_MODEM_QTEE_SVC_H
#define QCOM_MODEM_QTEE_SVC_H

#include <windows.h>
#include "abi.h"
#include "qtee_proto.h"

typedef void (*QCOM_QTEE_LOG_FN)(const char *line);

typedef struct {
    HANDLE CallDev;
    HANDLE CbDev;
    HANDLE DiskDev;
    HANDLE StopEvent;
    HANDLE Thread;
    CRITICAL_SECTION CallLock;
    int LockInit;
    QCOM_QTEE_LOG_FN LogFn;

    dm_u32 ClientEnvId;
    dm_u32 QteeVersion;
    dm_u32 ShmBridgeEnabled;

    dm_u32 SlotRpmb;
    dm_u32 SlotFs;
    dm_u32 SlotGpfs;
    dm_u32 RegRpmbRes;
    dm_u32 RegFsRes;
    dm_u32 RegGpfsRes;

    QCOM_RPMB_INFO RpmbInfo;
    QCOM_RPMB_STATS RpmbStats;
    QCOM_MEMFS MemFs;
    dm_u8 *MemFsArena;
    dm_u32 MemFsArenaSize;

    dm_i32 WarmupOp5Res;
    dm_u32 WarmupOp5Bytes;
    dm_i32 WarmupOp6Res;
    dm_u32 WarmupOp6Bytes;
    dm_i32 WarmupOp2Res;
    dm_u32 WarmupOp2Bytes;

    dm_u32 CbTotal;
    int Started;
} QCOM_QTEE_SVC;

int QcomQteeSvcStart(QCOM_QTEE_SVC *svc, const WCHAR *pfm_dir, HANDLE stop_event, QCOM_QTEE_LOG_FN log_fn);
void QcomQteeSvcStop(QCOM_QTEE_SVC *svc);

int QcomQteeSvcInvokePfm(
    QCOM_QTEE_SVC *svc,
    dm_u32 op,
    const dm_u8 *in_data,
    dm_u32 in_len,
    dm_u8 *out_data,
    dm_u32 out_cap,
    dm_u32 *out_len,
    dm_i32 *qtee_res);

int QcomQteeSvcOpenUid(
    QCOM_QTEE_SVC *svc,
    dm_u32 uid,
    dm_u32 *obj_id_out,
    dm_i32 *qtee_res);

int QcomQteeSvcInvokeObj(
    QCOM_QTEE_SVC *svc,
    dm_u32 obj_id,
    dm_u32 op,
    const dm_u8 *in_data,
    dm_u32 in_len,
    dm_u8 *out_data,
    dm_u32 out_cap,
    dm_u32 *out_len,
    dm_i32 *qtee_res);

void QcomQteeSvcReleaseObj(QCOM_QTEE_SVC *svc, dm_u32 obj_id);

#endif
