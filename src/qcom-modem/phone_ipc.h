#ifndef QCOM_MODEM_PHONE_IPC_H
#define QCOM_MODEM_PHONE_IPC_H

#include <windows.h>
#include "phone_ipc_proto.h"

#define QCOM_PHONE_IPC_PIPE_NAME_W      L"\\\\.\\pipe\\QcomPhone"
#define QCOM_PHONE_IPC_MAX_CLIENTS      4u

typedef void (*QCOM_PHONE_LOG_FN)(const char *line);
typedef dm_u32 (*QCOM_PHONE_REQ_FN)(void *ctx, const QCOM_PHONE_REQ *req, char *resp_out, dm_u32 resp_cap);

typedef struct QCOM_PHONE_IPC QCOM_PHONE_IPC;

typedef struct {
    QCOM_PHONE_IPC *Owner;
    HANDLE Pipe;
    HANDLE Thread;
    HANDLE ReadEv;
    HANDLE WriteEv;
    CRITICAL_SECTION WriteLock;
    volatile LONG Active;
} QCOM_PHONE_CLIENT;

struct QCOM_PHONE_IPC {
    HANDLE StopEvent;
    HANDLE AcceptThread;
    CRITICAL_SECTION ClientsLock;
    QCOM_PHONE_CLIENT Clients[QCOM_PHONE_IPC_MAX_CLIENTS];
    QCOM_PHONE_REQ_FN OnReq;
    void *OnReqCtx;
    QCOM_PHONE_LOG_FN LogFn;
    int Started;
};

int QcomPhoneIpcStart(QCOM_PHONE_IPC *ipc, HANDLE stop_event,
                      QCOM_PHONE_REQ_FN on_req, void *on_req_ctx,
                      QCOM_PHONE_LOG_FN log_fn);
void QcomPhoneIpcBroadcast(QCOM_PHONE_IPC *ipc, const char *data, dm_u32 len);
void QcomPhoneIpcStop(QCOM_PHONE_IPC *ipc);

#endif
