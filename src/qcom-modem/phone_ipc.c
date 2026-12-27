#include "phone_ipc.h"
#include <sddl.h>

#include <string.h>

static int pipe_write_all(TELEPHONY_CLIENT *cli, const char *data, dm_u32 len) {
    if (!cli || !cli->Active || cli->Pipe == INVALID_HANDLE_VALUE || !data || len == 0u) return 0;
    int ok = 1;
    EnterCriticalSection(&cli->WriteLock);
    if (!cli->Active || cli->Pipe == INVALID_HANDLE_VALUE) {
        LeaveCriticalSection(&cli->WriteLock);
        return 0;
    }
    dm_u32 sent = 0;
    while (sent < len) {
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        ov.hEvent = cli->WriteEv;
        ResetEvent(cli->WriteEv);
        DWORD wr = 0;
        BOOL b = WriteFile(cli->Pipe, data + sent, len - sent, &wr, &ov);
        if (!b) {
            DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                ok = 0;
                break;
            }
            DWORD w = WaitForSingleObject(cli->WriteEv, 1000u);
            if (w != WAIT_OBJECT_0 || !GetOverlappedResult(cli->Pipe, &ov, &wr, FALSE)) {
                CancelIoEx(cli->Pipe, &ov);
                ok = 0;
                break;
            }
        }
        if (wr == 0u) { ok = 0; break; }
        sent += (dm_u32)wr;
    }
    LeaveCriticalSection(&cli->WriteLock);
    return ok;
}

void TelephonyIpcSms(TELEPHONY_IPC *ipc, const char *data, dm_u32 len, dm_u32 receipt) {
    if (!len || len > sizeof(ipc->Pending[0].Data)) return;
    EnterCriticalSection(&ipc->ClientsLock);
    TELEPHONY_SMS_ITEM *item = ipc->Pending;
    for (dm_u32 i = 0; i < TELEPHONY_PENDING_SMS; ++i) {
        if (ipc->Pending[i].Receipt < item->Receipt) item = &ipc->Pending[i];
        if (!item->Receipt) break;
    }
    item->Receipt = receipt;
    item->Length = len;
    memcpy(item->Data, data, len);
    LeaveCriticalSection(&ipc->ClientsLock);
    TelephonyIpcBroadcast(ipc, data, len);
}

static int sms_sync(TELEPHONY_CLIENT *cli, dm_u32 receipt) {
    TELEPHONY_IPC *ipc = cli->Owner;
    for (dm_u32 i = 0; i < TELEPHONY_PENDING_SMS; ++i) {
        TELEPHONY_SMS_ITEM copy;
        EnterCriticalSection(&ipc->ClientsLock);
        TELEPHONY_SMS_ITEM *item = &ipc->Pending[i];
        if (receipt && item->Receipt == receipt) {
            SecureZeroMemory(item, sizeof(*item));
            LeaveCriticalSection(&ipc->ClientsLock);
            return 1;
        }
        dm_u32 send = receipt ? 0u : item->Length;
        if (send) copy = *item;
        LeaveCriticalSection(&ipc->ClientsLock);
        if (send && !pipe_write_all(cli, copy.Data, send)) return 0;
    }
    return 1;
}

static DWORD WINAPI client_thread_fn(LPVOID param) {
    TELEPHONY_CLIENT *cli = (TELEPHONY_CLIENT *)param;
    TELEPHONY_IPC *ipc = cli->Owner;
    char *line = (char *)VirtualAlloc(NULL, TELEPHONY_LINE_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    char *resp = (char *)VirtualAlloc(NULL, 8192u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    char chunk[512];
    dm_u32 line_len = 0;

    if (line && resp) {
        while (WaitForSingleObject(ipc->StopEvent, 0) != WAIT_OBJECT_0 && cli->Active) {
            OVERLAPPED ov;
            memset(&ov, 0, sizeof(ov));
            ov.hEvent = cli->ReadEv;
            ResetEvent(cli->ReadEv);
            DWORD got = 0;
            BOOL b = ReadFile(cli->Pipe, chunk, sizeof(chunk), &got, &ov);
            if (!b) {
                DWORD err = GetLastError();
                if (err != ERROR_IO_PENDING) break;
                HANDLE hs[2] = { ipc->StopEvent, cli->ReadEv };
                DWORD w = WaitForMultipleObjects(2u, hs, FALSE, INFINITE);
                if (w != WAIT_OBJECT_0 + 1u) {
                    CancelIoEx(cli->Pipe, &ov);
                    break;
                }
                if (!GetOverlappedResult(cli->Pipe, &ov, &got, FALSE)) break;
            }
            if (got == 0u) break;

            for (DWORD i = 0; i < got; i++) {
                char c = chunk[i];
                if (c == '\n') {
                    if (line_len > 0u) {
                        line[line_len] = '\0';
                        TELEPHONY_REQ req;
                        dm_u32 rlen = 0;
                        if (TelephonyParseReq(line, line_len, &req)) {
                            if (req.Cmd == TELEPHONY_CMD_SMS_SYNC || req.Cmd == TELEPHONY_CMD_SMS_ACK) {
                                int ok = req.Cmd == TELEPHONY_CMD_SMS_SYNC ? sms_sync(cli, 0u) :
                                    (req.Receipt && sms_sync(cli, req.Receipt));
                                rlen = TelephonyFormatResp(resp, 8192u, req.Id, ok, ok ? NULL : "sms_sync_failed", 0u, 0u, 0u);
                            } else if (ipc->OnReq) {
                                rlen = ipc->OnReq(ipc->OnReqCtx, &req, resp, 8192u);
                            } else {
                                rlen = TelephonyFormatResp(resp, 8192u, req.Id, 0, "no_handler", 0u, 0u, 0u);
                            }
                        } else {
                            rlen = TelephonyFormatResp(resp, 8192u, 0u, 0, "bad_json", 0u, 0u, 0u);
                        }
                        if (rlen > 0u) {
                            if (!pipe_write_all(cli, resp, rlen)) {
                                cli->Active = 0;
                                break;
                            }
                        }
                    }
                    line_len = 0u;
                } else if (c != '\r') {
                    if (line_len + 1u < TELEPHONY_LINE_BYTES) line[line_len++] = c;
                }
            }
        }
    }

    if (line) VirtualFree(line, 0, MEM_RELEASE);
    if (resp) VirtualFree(resp, 0, MEM_RELEASE);

    EnterCriticalSection(&cli->WriteLock);
    cli->Active = 0;
    if (cli->Pipe != INVALID_HANDLE_VALUE) {
        DisconnectNamedPipe(cli->Pipe);
        CloseHandle(cli->Pipe);
        cli->Pipe = INVALID_HANDLE_VALUE;
    }
    LeaveCriticalSection(&cli->WriteLock);
    return 0;
}

static HANDLE create_pipe_instance(void) {
    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;

    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL has_sd = ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:(A;;GRGW;;;AU)(A;;GRGW;;;SY)(A;;GRGW;;;BA)",
        SDDL_REVISION_1, &sd, NULL);
    if (has_sd && sd) {
        sa.lpSecurityDescriptor = sd;
    }

    HANDLE h = CreateNamedPipeW(
        TELEPHONY_IPC_PIPE_NAME_W,
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        TELEPHONY_IPC_MAX_CLIENTS + 1u,
        16384u,
        8192u,
        0u,
        has_sd ? &sa : NULL);

    if (sd) LocalFree(sd);
    return h;
}

static DWORD WINAPI accept_thread_fn(LPVOID param) {
    TELEPHONY_IPC *ipc = (TELEPHONY_IPC *)param;
    HANDLE conn_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!conn_ev) return 0;

    while (WaitForSingleObject(ipc->StopEvent, 0) != WAIT_OBJECT_0) {
        HANDLE h = create_pipe_instance();
        if (h == INVALID_HANDLE_VALUE) {
            Sleep(500);
            continue;
        }

        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        ov.hEvent = conn_ev;
        ResetEvent(conn_ev);

        BOOL connected = ConnectNamedPipe(h, &ov);
        if (!connected) {
            DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED) {
                connected = TRUE;
            } else if (err == ERROR_IO_PENDING) {
                HANDLE hs[2] = { ipc->StopEvent, conn_ev };
                DWORD w = WaitForMultipleObjects(2u, hs, FALSE, INFINITE);
                if (w == WAIT_OBJECT_0 + 1u) {
                    DWORD dummy = 0;
                    connected = GetOverlappedResult(h, &ov, &dummy, FALSE);
                } else {
                    CancelIoEx(h, &ov);
                    CloseHandle(h);
                    break;
                }
            }
        }

        if (!connected) {
            CloseHandle(h);
            continue;
        }

        int assigned = 0;
        EnterCriticalSection(&ipc->ClientsLock);
        for (dm_u32 i = 0; i < TELEPHONY_IPC_MAX_CLIENTS; i++) {
            TELEPHONY_CLIENT *c = &ipc->Clients[i];
            if (!c->Active && c->Pipe == INVALID_HANDLE_VALUE) {
                if (c->Thread) {
                    WaitForSingleObject(c->Thread, 100u);
                    CloseHandle(c->Thread);
                    c->Thread = NULL;
                }
                c->Pipe = h;
                c->Active = 1;
                c->Thread = CreateThread(NULL, 0, client_thread_fn, c, 0, NULL);
                if (c->Thread) {
                    assigned = 1;
                } else {
                    c->Active = 0;
                    c->Pipe = INVALID_HANDLE_VALUE;
                }
                break;
            }
        }
        LeaveCriticalSection(&ipc->ClientsLock);

        if (!assigned) {
            DisconnectNamedPipe(h);
            CloseHandle(h);
        }
    }

    CloseHandle(conn_ev);
    return 0;
}

int TelephonyIpcStart(TELEPHONY_IPC *ipc, HANDLE stop_event,
                      TELEPHONY_REQ_FN on_req, void *on_req_ctx) {
    if (!ipc || !stop_event) return 0;
    memset(ipc, 0, sizeof(*ipc));
    ipc->StopEvent = stop_event;
    ipc->OnReq = on_req;
    ipc->OnReqCtx = on_req_ctx;
    InitializeCriticalSection(&ipc->ClientsLock);
    for (dm_u32 i = 0; i < TELEPHONY_IPC_MAX_CLIENTS; i++) {
        ipc->Clients[i].Owner = ipc;
        ipc->Clients[i].Pipe = INVALID_HANDLE_VALUE;
        ipc->Clients[i].ReadEv = CreateEventW(NULL, TRUE, FALSE, NULL);
        ipc->Clients[i].WriteEv = CreateEventW(NULL, TRUE, FALSE, NULL);
        InitializeCriticalSection(&ipc->Clients[i].WriteLock);
    }
    ipc->Started = 1;
    ipc->AcceptThread = CreateThread(NULL, 0, accept_thread_fn, ipc, 0, NULL);
    return ipc->AcceptThread != NULL ? 1 : 0;
}

void TelephonyIpcBroadcast(TELEPHONY_IPC *ipc, const char *data, dm_u32 len) {
    if (!ipc || !ipc->Started || !data || len == 0u) return;
    for (dm_u32 i = 0; i < TELEPHONY_IPC_MAX_CLIENTS; i++) {
        if (ipc->Clients[i].Active) {
            (void)pipe_write_all(&ipc->Clients[i], data, len);
        }
    }
}

void TelephonyIpcStop(TELEPHONY_IPC *ipc) {
    if (!ipc || !ipc->Started) return;
    ipc->Started = 0;
    if (ipc->AcceptThread) {
        WaitForSingleObject(ipc->AcceptThread, 2000u);
        CloseHandle(ipc->AcceptThread);
        ipc->AcceptThread = NULL;
    }
    for (dm_u32 i = 0; i < TELEPHONY_IPC_MAX_CLIENTS; i++) {
        TELEPHONY_CLIENT *c = &ipc->Clients[i];
        c->Active = 0;
        if (c->Pipe != INVALID_HANDLE_VALUE) {
            CancelIoEx(c->Pipe, NULL);
        }
        if (c->Thread) {
            WaitForSingleObject(c->Thread, 1500u);
            CloseHandle(c->Thread);
            c->Thread = NULL;
        }
        if (c->Pipe != INVALID_HANDLE_VALUE) {
            DisconnectNamedPipe(c->Pipe);
            CloseHandle(c->Pipe);
            c->Pipe = INVALID_HANDLE_VALUE;
        }
        if (c->ReadEv) { CloseHandle(c->ReadEv); c->ReadEv = NULL; }
        if (c->WriteEv) { CloseHandle(c->WriteEv); c->WriteEv = NULL; }
        DeleteCriticalSection(&c->WriteLock);
    }
    DeleteCriticalSection(&ipc->ClientsLock);
}
