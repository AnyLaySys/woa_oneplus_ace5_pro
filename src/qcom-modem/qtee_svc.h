#ifndef QCOM_MODEM_QTEE_SVC_H
#define QCOM_MODEM_QTEE_SVC_H

#include <windows.h>
#include "abi.h"
#include "qtee_proto.h"

typedef struct {
    HANDLE CallDev;
    HANDLE CbDev;
    HANDLE DiskDev;
    HANDLE StopEvent;
    HANDLE Thread;
    CRITICAL_SECTION CallLock;
    int LockInit;

    dm_u32 ClientEnvId;

    QCOM_RPMB_INFO RpmbInfo;
    QCOM_MEMFS MemFs;
    dm_u8 *MemFsArena;
    int Started;
} QCOM_QTEE_SVC;

int QcomQteeSvcStart(QCOM_QTEE_SVC *svc, const WCHAR *pfm_dir, HANDLE stop_event);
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
