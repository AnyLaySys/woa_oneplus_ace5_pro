#ifndef QCOM_MODEM_MBIM_BRIDGE_H
#define QCOM_MODEM_MBIM_BRIDGE_H

#include <windows.h>
#include "mbim.h"
#include "ims_dcm_svc.h"
#include "voice.h"
#include "phone_ipc.h"
#include "../qcom-wwan/wwan_abi.h"

#define QCOM_MBIM_QRTR_Q_SLOTS  16u
#define QCOM_MBIM_WMS_IND_SLOTS 8u

typedef struct {
    dm_u32 SrcNode;
    dm_u32 SrcPort;
    dm_u32 Len;
    dm_u8 Data[2048];
} QCOM_MBIM_QRTR_SLOT;

typedef struct {
    HANDLE ModemDev;
    HANDLE ModemTxDev;
    int OwnsModemTxDev;
    HANDLE WwanDev;
    HANDLE StopEvent;
    HANDLE Thread;
    HANDLE WorkEvent;
    HANDLE MbimRxThread;
    HANDLE MbimRxReady;
    HANDLE MbimRxConsumed;
    QCOM_WWAN_MBIM_MSG MbimRx;
    DWORD MbimRxError;
    volatile LONG DynamicDirty;
    volatile LONG ImsaDirty;
    HANDLE QrtrRxEvent;
    CRITICAL_SECTION QrtrLock;
    QCOM_MBIM_QRTR_SLOT QrtrQ[QCOM_MBIM_QRTR_Q_SLOTS];
    dm_u32 QrtrHead;
    dm_u32 QrtrTail;

    HANDLE WmsRxEvent;
    CRITICAL_SECTION WmsLock;
    CRITICAL_SECTION WmsOpLock;
    QCOM_MBIM_QRTR_SLOT WmsQ[QCOM_MBIM_QRTR_Q_SLOTS];
    dm_u32 WmsHead;
    dm_u32 WmsTail;
    QCOM_MBIM_QRTR_SLOT WmsIndQ[QCOM_MBIM_WMS_IND_SLOTS];
    dm_u32 WmsIndHead;
    dm_u32 WmsIndTail;
    dm_u16 NextWmsTxn;
    dm_u8 NextSmsConcatRef;
    int WmsInitialized;
    int ImsaBound;
    int LastImsReg;
    dm_u32 LastImsSms;
    dm_u32 LastImsVoip;

    HANDLE VoiceRxEvent;
    CRITICAL_SECTION VoiceLock;
    CRITICAL_SECTION VoiceOpLock;
    QCOM_MBIM_QRTR_SLOT VoiceQ[QCOM_MBIM_QRTR_Q_SLOTS];
    dm_u32 VoiceHead;
    dm_u32 VoiceTail;
    QCOM_MBIM_QRTR_SLOT VoiceIndQ[QCOM_MBIM_WMS_IND_SLOTS];
    dm_u32 VoiceIndHead;
    dm_u32 VoiceIndTail;
    dm_u16 NextVoiceTxn;
    int VoiceInitialized;
    int VoiceFailedDial;
    int VoiceNeedsReconcile;

    CRITICAL_SECTION StateLock;
    QCOM_VOICE_ALL_CALLS CurrentCalls;
    char AudioRoute[16];
    dm_u8 AudioMute;
    dm_u8 AudioReady;
    dm_u32 AudioRequest;
    HANDLE AudioEvent, AudioThread;
    QCOM_PHONE_IPC PhoneIpc;

    dm_u16 NextQmiTxn;
    dm_u32 ActivePdh;
    int WdaConfigured;
    int UserRadioOff;
    int SimProvisioned;
    dm_u8 StateSubscriptions;
    int WwanRefreshed;
    int Started;
    QCOM_IMSDCM_SVC *ImsDcm;
    QCOM_MBIM_STATE State;
} QCOM_MBIM_BRIDGE;

int QcomMbimBridgeStart(QCOM_MBIM_BRIDGE *b, HANDLE modem_dev, HANDLE stop_event);
void QcomMbimBridgeSetImsDcm(QCOM_MBIM_BRIDGE *b, QCOM_IMSDCM_SVC *ims_dcm);
void QcomMbimBridgeDeliverQrtr(QCOM_MBIM_BRIDGE *b, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len);
void QcomMbimBridgeDeliverWms(QCOM_MBIM_BRIDGE *b, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len);
void QcomMbimBridgeDeliverVoice(QCOM_MBIM_BRIDGE *b, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len);
void QcomMbimBridgeStop(QCOM_MBIM_BRIDGE *b);

#endif
