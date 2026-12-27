#ifndef QCOM_MODEM_IMS_DCM_SVC_H
#define QCOM_MODEM_IMS_DCM_SVC_H

#include <windows.h>
#include "abi.h"
#include "ims_dcm.h"

#define QCOM_IMSDCM_Q_SLOTS 16u

typedef struct {
    dm_u32 LocalPort;
    dm_u32 SrcNode;
    dm_u32 SrcPort;
    dm_u32 Len;
    dm_u8 Data[1024];
} QCOM_IMSDCM_QRTR_ITEM;

typedef struct {
    HANDLE ModemTxDev;
    HANDLE StopEvent;
    HANDLE Thread;
    HANDLE DcmEvent;
    HANDLE WdsEvent;
    CRITICAL_SECTION DcmLock;
    CRITICAL_SECTION WdsLock;
    QCOM_IMSDCM_QRTR_ITEM DcmQ[QCOM_IMSDCM_Q_SLOTS];
    dm_u32 DcmHead;
    dm_u32 DcmTail;
    QCOM_IMSDCM_QRTR_ITEM WdsQ[QCOM_IMSDCM_Q_SLOTS];
    dm_u32 WdsHead;
    dm_u32 WdsTail;
    volatile LONG Registered;
    dm_u8 Session;
    int Started;
    int Published;
    int WdaDone;
    dm_u32 MpssNode;
    dm_u16 NextWdsTxn;
    dm_u16 NextIndTxn;
    struct {
        dm_u32 ImsPdh;
        QCOM_IMSDCM_ACTIVATE_REQ ActiveReq;
        char ActiveIp[64];
    } Bearer[2];
} QCOM_IMSDCM_SVC;

int QcomImsDcmSvcStart(QCOM_IMSDCM_SVC *s, HANDLE stop_event);
void QcomImsDcmSvcSetRegistered(QCOM_IMSDCM_SVC *s, dm_u32 registered_mask);
void QcomImsDcmSvcDeliverDcm(QCOM_IMSDCM_SVC *s, dm_u32 local_port, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len);
void QcomImsDcmSvcDeliverWds(QCOM_IMSDCM_SVC *s, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len);
void QcomImsDcmSvcStop(QCOM_IMSDCM_SVC *s);

#endif
