#ifndef QCOM_MODEM_PHONE_IPC_H
#define QCOM_MODEM_PHONE_IPC_H

#include <windows.h>
#include "phone_ipc_proto.h"

#define TELEPHONY_IPC_PIPE_NAME_W       L"\\\\.\\pipe\\Telephony"
#define TELEPHONY_IPC_MAX_CLIENTS       4u

typedef dm_u32 (*TELEPHONY_REQ_FN)(void *ctx, const TELEPHONY_REQ *req, char *resp_out, dm_u32 resp_cap);

typedef struct TELEPHONY_IPC TELEPHONY_IPC;

typedef struct {
    TELEPHONY_IPC *Owner;
    HANDLE Pipe;
    HANDLE Thread;
    HANDLE ReadEv;
    HANDLE WriteEv;
    CRITICAL_SECTION WriteLock;
    volatile LONG Active;
} TELEPHONY_CLIENT;

#define TELEPHONY_PENDING_SMS 512u
typedef struct {
    dm_u32 Receipt;
    dm_u32 Length;
    char Data[2048];
} TELEPHONY_SMS_ITEM;

struct TELEPHONY_IPC {
    volatile LONG NextReceipt;
    TELEPHONY_SMS_ITEM Pending[TELEPHONY_PENDING_SMS];
    HANDLE StopEvent;
    HANDLE AcceptThread;
    CRITICAL_SECTION ClientsLock;
    TELEPHONY_CLIENT Clients[TELEPHONY_IPC_MAX_CLIENTS];
    TELEPHONY_REQ_FN OnReq;
    void *OnReqCtx;
    int Started;
};

int TelephonyIpcStart(TELEPHONY_IPC *ipc, HANDLE stop_event,
                      TELEPHONY_REQ_FN on_req, void *on_req_ctx);
void TelephonyIpcSms(TELEPHONY_IPC *ipc, const char *data, dm_u32 len, dm_u32 receipt);
void TelephonyIpcBroadcast(TELEPHONY_IPC *ipc, const char *data, dm_u32 len);
void TelephonyIpcStop(TELEPHONY_IPC *ipc);

#endif
