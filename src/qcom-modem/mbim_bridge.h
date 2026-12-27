#ifndef QCOM_MODEM_MBIM_BRIDGE_H
#define QCOM_MODEM_MBIM_BRIDGE_H

#include <windows.h>
#include "mbim.h"
#include "wms.h"
#include "ims_dcm_svc.h"
#include "voice.h"
#include "phone_ipc.h"
#include "../qcom-wwan/wwan_abi.h"

#define QCOM_MBIM_QRTR_Q_SLOTS  16u
#define QCOM_MBIM_VOICE_IND_SLOTS 8u

typedef struct {
    dm_u32 Len;
    dm_u8 Data[2048];
} QCOM_MBIM_QRTR_SLOT;

typedef struct {
    HANDLE Event;
    CRITICAL_SECTION Lock;
    QCOM_MBIM_QRTR_SLOT Items[QCOM_MBIM_QRTR_Q_SLOTS];
    dm_u32 Head, Tail;
} QCOM_QMI_QUEUE;

typedef struct QCOM_MBIM_BRIDGE {
    struct QCOM_MBIM_BRIDGE *Root, *Peer;
    dm_u32 PortOffset;
    int NasBound;
    int StandbyConfigured, StandbyAttempts;
    volatile LONG DefaultSlot, SlotRequest, SlotBusy;
    HANDLE SlotDone;
    const char *SlotError;
    dm_u32 DataSubscription, BoundSubscription;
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
    volatile LONG ImsaDirty, ImsSubscriptionDirty;
    QCOM_QMI_QUEUE Qrtr, Wms, Voice;
    CRITICAL_SECTION WmsOpLock;
    QCOM_WMS_EVENT_IND WmsIndQ[256];
    dm_u16 NextAckTxn;
    dm_u32 WmsIndHead;
    dm_u32 WmsIndTail;
    dm_u16 NextWmsTxn;
    dm_u8 NextSmsConcatRef;
    int WmsInitialized;
    int ImsaBound;
    dm_u32 ImsSub;
    int LastImsReg;
    dm_u32 LastImsSms;
    dm_u32 LastImsVoip;

    CRITICAL_SECTION VoiceOpLock;
    QCOM_MBIM_QRTR_SLOT VoiceIndQ[QCOM_MBIM_VOICE_IND_SLOTS];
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
    TELEPHONY_IPC PhoneIpc;

    dm_u16 NextQmiTxn;
    dm_u32 ActivePdh;
    int DataChanged, NetworkSyncPending;
    int WdaConfigured;
    dm_u8 ActiveSubscription;
    struct {
        char Iccid[32], Imsi[32];
        dm_u8 Provisioned;
        dm_u8 Attempts;
        ULONGLONG RetryAt;
    } Sim[2];
    dm_u8 StateSubscriptions;
    int WwanRefreshed, RadioRecovered;
    HANDLE RefreshThread;
    int Started;
    QCOM_IMSDCM_SVC *ImsDcm;
    QCOM_MBIM_STATE State;
} QCOM_MBIM_BRIDGE;

int QcomMbimBridgeStart(QCOM_MBIM_BRIDGE *b, QCOM_MBIM_BRIDGE *peer, HANDLE modem_dev, HANDLE stop_event);
void QcomMbimBridgeSetImsDcm(QCOM_MBIM_BRIDGE *b, QCOM_IMSDCM_SVC *ims_dcm);
void QcomMbimBridgeDeliverQrtr(QCOM_MBIM_BRIDGE *b, const dm_u8 *data, dm_u32 len);
void QcomMbimBridgeDeliverWms(QCOM_MBIM_BRIDGE *b, dm_u32 src_node, dm_u32 src_port, const dm_u8 *data, dm_u32 len);
void QcomMbimBridgeDeliverVoice(QCOM_MBIM_BRIDGE *b, const dm_u8 *data, dm_u32 len);
void QcomMbimBridgeStop(QCOM_MBIM_BRIDGE *b);

#endif
