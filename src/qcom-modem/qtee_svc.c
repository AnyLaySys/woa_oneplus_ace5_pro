#include "qtee_svc.h"
#include <winioctl.h>
#include <string.h>

#ifndef IOCTL_STORAGE_RPMB_COMMAND
#define IOCTL_STORAGE_RPMB_COMMAND 0x002D1C98u
#endif

#ifndef IOCTL_STORAGE_QUERY_PROPERTY
#define IOCTL_STORAGE_QUERY_PROPERTY 0x002D1400u
#endif

typedef struct {
    dm_u32 PropertyId;
    dm_u32 QueryType;
    dm_u8 AdditionalParameters[4];
} QSVC_STORAGE_PROPERTY_QUERY;

typedef struct {
    dm_u32 Version;
    dm_u32 Size;
    dm_u32 SizeInBytes;
    dm_u32 MaxReliableWriteSizeInBytes;
    dm_u32 FrameFormat;
} QSVC_STORAGE_RPMB_DESC;

static size_t qs_wlen(const WCHAR *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static int qs_shm_read_all(HANDLE dev, dm_u32 slot, dm_u32 off, dm_u8 *dst, dm_u32 len) {
    dm_u32 done = 0;
    while (done < len) {
        dm_u32 chunk = len - done;
        if (chunk > QCOM_MODEM_QTEE_MAX_SHM_IO) chunk = QCOM_MODEM_QTEE_MAX_SHM_IO;
        QCOM_MODEM_QTEE_SHM_READ_REQ req = { slot, off + done, chunk, 0u };
        DWORD got = 0;
        if (!DeviceIoControl(dev, QCOM_MODEM_QTEE_SHM_READ_IOCTL,
                             &req, sizeof(req), dst + done, chunk, &got, NULL) || got != chunk) {
            return 0;
        }
        done += chunk;
    }
    return 1;
}

static int qs_shm_write_all(HANDLE dev, dm_u32 slot, dm_u32 off, const dm_u8 *src, dm_u32 len) {
    static dm_u8 wbuf[16u + QCOM_MODEM_QTEE_MAX_SHM_IO];
    dm_u32 done = 0;
    while (done < len) {
        dm_u32 chunk = len - done;
        if (chunk > QCOM_MODEM_QTEE_MAX_SHM_IO) chunk = QCOM_MODEM_QTEE_MAX_SHM_IO;
        QCOM_MODEM_QTEE_SHM_WRITE_REQ *req = (QCOM_MODEM_QTEE_SHM_WRITE_REQ *)wbuf;
        req->ShmSlot = slot;
        req->Offset = off + done;
        req->Length = chunk;
        req->Reserved = 0u;
        memcpy(req->Data, src + done, chunk);
        DWORD got = 0;
        if (!DeviceIoControl(dev, QCOM_MODEM_QTEE_SHM_WRITE_IOCTL,
                             wbuf, 16u + chunk, NULL, 0, &got, NULL)) {
            return 0;
        }
        done += chunk;
    }
    return 1;
}

static int win32_rpmb_io(void *ctx, const dm_u8 *req_frame512, dm_u8 *resp_buf, dm_u32 resp_frames) {
    QCOM_QTEE_SVC *svc = (QCOM_QTEE_SVC *)ctx;
    if (!svc || svc->DiskDev == INVALID_HANDLE_VALUE || !req_frame512 || !resp_buf || resp_frames == 0) {
        return -1;
    }
    if (!QcomRpmbFrameIsReadOnly(req_frame512)) {
        return -1;
    }
    dm_u8 in_frame[QCOM_RPMB_FRAME_SIZE];
    memcpy(in_frame, req_frame512, QCOM_RPMB_FRAME_SIZE);
    DWORD out_len = resp_frames * QCOM_RPMB_FRAME_SIZE;
    DWORD got = 0;
    if (!DeviceIoControl(svc->DiskDev, IOCTL_STORAGE_RPMB_COMMAND,
                         in_frame, QCOM_RPMB_FRAME_SIZE,
                         resp_buf, out_len, &got, NULL)) {
        return -1;
    }
    if (got < out_len) {
        return -1;
    }
    return 0;
}

static int qs_load_pfm_dir(QCOM_QTEE_SVC *svc, const WCHAR *pfm_dir) {
    QcomMemfsInit(&svc->MemFs);
    dm_u32 arena_cap = 2u * 1024u * 1024u;
    svc->MemFsArena = (dm_u8 *)VirtualAlloc(NULL, arena_cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!svc->MemFsArena) return 0;

    WCHAR pattern[MAX_PATH];
    size_t dlen = qs_wlen(pfm_dir);
    if (dlen + 4 >= MAX_PATH) return 0;
    for (size_t i = 0; i < dlen; i++) pattern[i] = pfm_dir[i];
    pattern[dlen] = L'\\';
    pattern[dlen + 1] = L'*';
    pattern[dlen + 2] = 0;

    WIN32_FIND_DATAW fd;
    HANDLE fh = FindFirstFileW(pattern, &fd);
    if (fh == INVALID_HANDLE_VALUE) return 0;

    dm_u32 used = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        size_t flen = qs_wlen(fd.cFileName);
        if (flen == 0 || flen >= QCOM_MEMFS_NAME_MAX || dlen + 1 + flen >= MAX_PATH) continue;

        WCHAR full[MAX_PATH];
        for (size_t i = 0; i < dlen; i++) full[i] = pfm_dir[i];
        full[dlen] = L'\\';
        for (size_t i = 0; i <= flen; i++) full[dlen + 1 + i] = fd.cFileName[i];

        char ascii_name[QCOM_MEMFS_NAME_MAX];
        for (size_t i = 0; i <= flen; i++) ascii_name[i] = (char)(fd.cFileName[i] & 0x7Fu);

        dm_u32 fsz = fd.nFileSizeLow;
        if (fd.nFileSizeHigh != 0 || fsz > arena_cap - used) continue;

        HANDLE h = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        dm_u8 *dst = svc->MemFsArena + used;
        DWORD got = 0;
        int ok = (fsz == 0) ? 1 : (ReadFile(h, dst, fsz, &got, NULL) && got == fsz);
        CloseHandle(h);
        if (ok) {
            QcomMemfsAddFile(&svc->MemFs, ascii_name, dst, fsz);
            used += (fsz + 15u) & ~15u;
        }
    } while (FindNextFileW(fh, &fd));
    FindClose(fh);
    return (svc->MemFs.FileCount > 0) ? 1 : 0;
}

static int qs_open_rpmb_disk(QCOM_QTEE_SVC *svc) {
    svc->DiskDev = CreateFileW(L"\\\\?\\ACPI#QCOM24A5#0#{27447c21-bcc3-4d07-a05b-a3395bb4eee7}",
                               GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (svc->DiskDev == INVALID_HANDLE_VALUE) {
        svc->DiskDev = CreateFileW(L"\\\\.\\Scsi0:", GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    }
    if (svc->DiskDev == INVALID_HANDLE_VALUE) {
        return 0;
    }
    QSVC_STORAGE_PROPERTY_QUERY q = { 16u  , 0u, { 0 } };
    QSVC_STORAGE_RPMB_DESC desc;
    memset(&desc, 0, sizeof(desc));
    DWORD got = 0;
    if (!DeviceIoControl(svc->DiskDev, IOCTL_STORAGE_QUERY_PROPERTY,
                         &q, sizeof(q), &desc, sizeof(desc), &got, NULL) ||
        desc.SizeInBytes == 0) {
        CloseHandle(svc->DiskDev);
        svc->DiskDev = INVALID_HANDLE_VALUE;
        return 0;
    }
    svc->RpmbInfo.NumSectors = desc.SizeInBytes / QCOM_RPMB_FRAME_SIZE;
    svc->RpmbInfo.RelWrCount = desc.MaxReliableWriteSizeInBytes / QCOM_RPMB_FRAME_SIZE;
    if (svc->RpmbInfo.RelWrCount == 0) svc->RpmbInfo.RelWrCount = 1u;
    svc->RpmbInfo.DevType = QCOM_RPMB_DEV_TYPE_UFS;
    return 1;
}

static DWORD WINAPI qtee_listener_thread(LPVOID param) {
    QCOM_QTEE_SVC *svc = (QCOM_QTEE_SVC *)param;
    dm_u8 *work = (dm_u8 *)VirtualAlloc(NULL, QCOM_QTEE_SHM_SIZE_GPFS, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!work) return 1;

    while (WaitForSingleObject(svc->StopEvent, 0) != WAIT_OBJECT_0) {
        QCOM_MODEM_RX_REQ wreq = { 250u, 0u };
        QCOM_MODEM_QTEE_CB_EVENT ev;
        memset(&ev, 0, sizeof(ev));
        DWORD got = 0;
        if (!DeviceIoControl(svc->CbDev, QCOM_MODEM_QTEE_CB_WAIT_IOCTL,
                             &wreq, sizeof(wreq), &ev, sizeof(ev), &got, NULL)) {
            continue;
        }
        dm_i32 qres = 1;
        int disp_rc = -1;

        if (ev.ListenerId == QCOM_QTEE_LISTENER_RPMB && ev.ShmSize >= 20040u && ev.ShmSize <= QCOM_QTEE_SHM_SIZE_GPFS) {
            if (qs_shm_read_all(svc->CbDev, ev.ShmSlot, 0u, work, ev.ShmSize)) {
                disp_rc = QcomRpmbDispatch(work, ev.ShmSize, &svc->RpmbInfo, win32_rpmb_io, svc);
                if (disp_rc == 0 && qs_shm_write_all(svc->CbDev, ev.ShmSlot, 0u, work, ev.ShmSize)) {
                    qres = 0;
                }
            }
        } else if (ev.ListenerId == QCOM_QTEE_LISTENER_FS && ev.ShmSize >= 20040u && ev.ShmSize <= QCOM_QTEE_SHM_SIZE_GPFS) {
            if (qs_shm_read_all(svc->CbDev, ev.ShmSlot, 0u, work, ev.ShmSize)) {
                disp_rc = QcomFsDispatch(&svc->MemFs, work, ev.ShmSize);
                if (disp_rc == 0 && qs_shm_write_all(svc->CbDev, ev.ShmSlot, 0u, work, ev.ShmSize)) {
                    qres = 0;
                }
            }
        } else if (ev.ListenerId == QCOM_QTEE_LISTENER_GPFS && ev.ShmSize >= QCOM_QTEE_SHM_SIZE_GPFS) {
            if (qs_shm_read_all(svc->CbDev, ev.ShmSlot, 0u, work, 1024u)) {
                dm_u32 cmd_id = (dm_u32)work[0] | ((dm_u32)work[1] << 8) |
                                ((dm_u32)work[2] << 16) | ((dm_u32)work[3] << 24);
                disp_rc = QcomGpfsDispatch(&svc->MemFs, work, ev.ShmSize);
                dm_u32 wlen = 64u;
                if (disp_rc == 0 && (cmd_id == 0x04u || cmd_id == 0x08u)) {
                    dm_u32 nread = (dm_u32)work[8] | ((dm_u32)work[9] << 8) | ((dm_u32)work[10] << 16) | ((dm_u32)work[11] << 24);
                    if (nread <= 500u * 1024u) wlen = 12u + nread;
                }
                if (disp_rc == 0 && qs_shm_write_all(svc->CbDev, ev.ShmSlot, 0u, work, wlen)) {
                    qres = 0;
                }
            }
        }

        QCOM_MODEM_QTEE_CB_REPLY rep = { ev.CbId, qres };
        DeviceIoControl(svc->CbDev, QCOM_MODEM_QTEE_CB_REPLY_IOCTL, &rep, sizeof(rep), NULL, 0, &got, NULL);
    }

    VirtualFree(work, 0, MEM_RELEASE);
    return 0;
}

static int qs_invoke(QCOM_QTEE_SVC *svc, const QCOM_MODEM_QTEE_INVOKE_REQ *req, QCOM_MODEM_QTEE_INVOKE_REP *rep) {
    EnterCriticalSection(&svc->CallLock);
    memset(rep, 0, sizeof(*rep));
    DWORD got = 0;
    BOOL ok = DeviceIoControl(svc->CallDev, QCOM_MODEM_QTEE_INVOKE_IOCTL,
                              (LPVOID)req, sizeof(*req), rep, sizeof(*rep), &got, NULL);
    LeaveCriticalSection(&svc->CallLock);
    return (ok && rep->NtStatus == 0) ? 1 : 0;
}

int QcomQteeSvcOpenUid(QCOM_QTEE_SVC *svc, dm_u32 uid, dm_u32 *obj_id_out, dm_i32 *qtee_res) {
    if (obj_id_out) *obj_id_out = 0;
    if (qtee_res) *qtee_res = -1;
    if (!svc || !svc->ClientEnvId) return 0;

    static QCOM_MODEM_QTEE_INVOKE_REQ req;
    static QCOM_MODEM_QTEE_INVOKE_REP rep;
    EnterCriticalSection(&svc->CallLock);
    memset(&req, 0, sizeof(req));
    req.ObjId = svc->ClientEnvId;
    req.Op = 0u;
    req.NumIb = 1u;
    req.IbLen[0] = 4u;
    memcpy(req.Data, &uid, 4u);
    req.NumOo = 1u;
    DWORD got = 0;
    memset(&rep, 0, sizeof(rep));
    BOOL ok = DeviceIoControl(svc->CallDev, QCOM_MODEM_QTEE_INVOKE_IOCTL,
                              &req, sizeof(req), &rep, sizeof(rep), &got, NULL);
    dm_i32 qr = rep.QteeResult;
    dm_u32 oid = rep.OutObj[0];
    dm_i32 nt = rep.NtStatus;
    LeaveCriticalSection(&svc->CallLock);

    if (qtee_res) *qtee_res = qr;
    if (obj_id_out) *obj_id_out = oid;
    return (ok && nt == 0 && qr == 0 && oid != 0) ? 1 : 0;
}

void QcomQteeSvcReleaseObj(QCOM_QTEE_SVC *svc, dm_u32 obj_id) {
    if (!svc || !obj_id) return;
    QCOM_MODEM_QTEE_INVOKE_REQ *req = (QCOM_MODEM_QTEE_INVOKE_REQ *)
        VirtualAlloc(NULL, sizeof(*req) + sizeof(QCOM_MODEM_QTEE_INVOKE_REP), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!req) return;
    QCOM_MODEM_QTEE_INVOKE_REP *rep = (QCOM_MODEM_QTEE_INVOKE_REP *)(req + 1);
    req->ObjId = obj_id;
    req->Op = 0xFFFFu;
    (void)qs_invoke(svc, req, rep);
    VirtualFree(req, 0, MEM_RELEASE);
}

int QcomQteeSvcInvokeObj(
    QCOM_QTEE_SVC *svc,
    dm_u32 obj_id,
    dm_u32 op,
    const dm_u8 *in_data,
    dm_u32 in_len,
    dm_u8 *out_data,
    dm_u32 out_cap,
    dm_u32 *out_len,
    dm_i32 *qtee_res)
{
    if (out_len) *out_len = 0;
    if (qtee_res) *qtee_res = -1;
    if (!svc || !obj_id) return 0;
    if (in_len > QCOM_MODEM_QTEE_MAX_DATA || out_cap > QCOM_MODEM_QTEE_MAX_DATA) return 0;

    QCOM_MODEM_QTEE_INVOKE_REQ *req = (QCOM_MODEM_QTEE_INVOKE_REQ *)
        VirtualAlloc(NULL, sizeof(*req) + sizeof(QCOM_MODEM_QTEE_INVOKE_REP), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!req) return 0;
    QCOM_MODEM_QTEE_INVOKE_REP *rep = (QCOM_MODEM_QTEE_INVOKE_REP *)(req + 1);
    req->ObjId = obj_id;
    req->Op = op;
    if (in_data && in_len > 0) {
        req->NumIb = 1u;
        req->IbLen[0] = in_len;
        memcpy(req->Data, in_data, in_len);
    }
    if (out_data && out_cap > 0) {
        req->NumOb = 1u;
        req->ObMaxLen[0] = out_cap;
    }

    int ok = qs_invoke(svc, req, rep);
    dm_i32 qr = rep->QteeResult;
    dm_u32 ob0 = rep->ObLen[0];
    if (ok && qr == 0 && out_data && ob0 > 0) {
        if (ob0 > out_cap) ob0 = out_cap;
        memcpy(out_data, rep->Data, ob0);
    }
    VirtualFree(req, 0, MEM_RELEASE);
    if (qtee_res) *qtee_res = qr;
    if (out_len) *out_len = (ok && qr == 0) ? ob0 : 0u;
    return (ok && qr == 0) ? 1 : 0;
}

int QcomQteeSvcInvokePfm(
    QCOM_QTEE_SVC *svc,
    dm_u32 op,
    const dm_u8 *in_data,
    dm_u32 in_len,
    dm_u8 *out_data,
    dm_u32 out_cap,
    dm_u32 *out_len,
    dm_i32 *qtee_res)
{
    if (out_len) *out_len = 0;
    if (qtee_res) *qtee_res = -1;
    if (!svc || !svc->Started) return 0;
    if (in_len > QCOM_MODEM_QTEE_MAX_DATA || out_cap > QCOM_MODEM_QTEE_MAX_DATA) return 0;

    dm_u32 pfm_obj = 0;
    dm_i32 open_res = 0;
    if (!QcomQteeSvcOpenUid(svc, QCOM_QTEE_UID_PFM, &pfm_obj, &open_res)) {
        if (qtee_res) *qtee_res = open_res;
        return 0;
    }

    QCOM_MODEM_QTEE_INVOKE_REQ *req = (QCOM_MODEM_QTEE_INVOKE_REQ *)
        VirtualAlloc(NULL, sizeof(*req) + sizeof(QCOM_MODEM_QTEE_INVOKE_REP), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!req) {
        QcomQteeSvcReleaseObj(svc, pfm_obj);
        return 0;
    }
    QCOM_MODEM_QTEE_INVOKE_REP *rep = (QCOM_MODEM_QTEE_INVOKE_REP *)(req + 1);
    req->ObjId = pfm_obj;
    req->Op = op;
    if (in_data && in_len > 0) {
        req->NumIb = 1u;
        req->IbLen[0] = in_len;
        memcpy(req->Data, in_data, in_len);
    }
    if (out_data && out_cap > 0) {
        req->NumOb = 1u;
        req->ObMaxLen[0] = out_cap;
    }

    int ok = qs_invoke(svc, req, rep);
    dm_i32 qr = rep->QteeResult;
    dm_u32 ob0 = rep->ObLen[0];

    if (ok && qr == 0 && out_data && ob0 > 0) {
        if (ob0 > out_cap) ob0 = out_cap;
        memcpy(out_data, rep->Data, ob0);
    }
    VirtualFree(req, 0, MEM_RELEASE);
    QcomQteeSvcReleaseObj(svc, pfm_obj);

    if (qtee_res) *qtee_res = qr;
    if (out_len) *out_len = (ok && qr == 0) ? ob0 : 0u;
    return (ok && qr == 0) ? 1 : 0;
}

static dm_u32 qs_register_one_listener(QCOM_QTEE_SVC *svc, dm_u32 reg_obj, dm_u32 listener_id, dm_u32 shm_size) {
    QCOM_MODEM_QTEE_LISTENER_REQ lreq = { listener_id, shm_size };
    QCOM_MODEM_QTEE_LISTENER_REP lrep;
    memset(&lrep, 0, sizeof(lrep));
    DWORD got = 0;
    if (!DeviceIoControl(svc->CallDev, QCOM_MODEM_QTEE_LISTENER_IOCTL,
                         &lreq, sizeof(lreq), &lrep, sizeof(lrep), &got, NULL) ||
        lrep.NtStatus != 0) {
        return 0xFFFFFFFFu;
    }
    if (lrep.Reserved == 1u) {
        return 0u;
    }

    QCOM_MODEM_QTEE_INVOKE_REQ *req = (QCOM_MODEM_QTEE_INVOKE_REQ *)
        VirtualAlloc(NULL, sizeof(*req) + sizeof(QCOM_MODEM_QTEE_INVOKE_REP), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!req) return 0xFFFFFFFEu;
    QCOM_MODEM_QTEE_INVOKE_REP *rep = (QCOM_MODEM_QTEE_INVOKE_REP *)(req + 1);
    req->ObjId = reg_obj;
    req->Op = 0u;
    req->NumIb = 1u;
    req->IbLen[0] = 4u;
    memcpy(req->Data, &listener_id, 4u);
    req->NumIo = 2u;
    req->InObj[0] = lrep.CboObjId;
    req->InObj[1] = lrep.MemObjId;

    int ok = qs_invoke(svc, req, rep);
    dm_u32 res = ok ? (dm_u32)rep->QteeResult : 0xFFFFFFFDu;

    VirtualFree(req, 0, MEM_RELEASE);
    return res;
}

int QcomQteeSvcStart(QCOM_QTEE_SVC *svc, const WCHAR *pfm_dir, HANDLE stop_event) {
    memset(svc, 0, sizeof(*svc));
    svc->CallDev = INVALID_HANDLE_VALUE;
    svc->CbDev = INVALID_HANDLE_VALUE;
    svc->DiskDev = INVALID_HANDLE_VALUE;
    svc->StopEvent = stop_event;
    InitializeCriticalSection(&svc->CallLock);
    svc->LockInit = 1;

    svc->CallDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    svc->CbDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (svc->CallDev == INVALID_HANDLE_VALUE || svc->CbDev == INVALID_HANDLE_VALUE) {
        return 0;
    }

    (void)qs_open_rpmb_disk(svc);
    if (!qs_load_pfm_dir(svc, pfm_dir)) return 0;

    QCOM_MODEM_QTEE_INFO qi;
    memset(&qi, 0, sizeof(qi));
    DWORD got = 0;
    if (!DeviceIoControl(svc->CallDev, QCOM_MODEM_QTEE_INIT_IOCTL, NULL, 0, &qi, sizeof(qi), &got, NULL) || !qi.Ready) {
        return 0;
    }
    svc->ClientEnvId = qi.ClientEnvId;

    svc->Thread = CreateThread(NULL, 0, qtee_listener_thread, svc, 0, NULL);
    if (!svc->Thread) {
        return 0;
    }

    dm_u32 reg_obj = 0;
    dm_i32 open_res = 0;
    int open87_ok = QcomQteeSvcOpenUid(svc, QCOM_QTEE_UID_REG_LISTENER_CBO, &reg_obj, &open_res);

    dm_u32 fs_res = (dm_u32)open_res, rpmb_res = (dm_u32)open_res;
    if (open87_ok) {
        fs_res = qs_register_one_listener(svc, reg_obj, QCOM_QTEE_LISTENER_FS, QCOM_QTEE_SHM_SIZE_FS);
        (void)qs_register_one_listener(svc, reg_obj, QCOM_QTEE_LISTENER_GPFS, QCOM_QTEE_SHM_SIZE_GPFS);
        rpmb_res = qs_register_one_listener(svc, reg_obj, QCOM_QTEE_LISTENER_RPMB, QCOM_QTEE_SHM_SIZE_RPMB);
    }

    svc->Started = 1;

    static dm_u8 pfm_buf[2048];
    dm_u32 bytes = 0;
    dm_i32 result = -96;
    if (rpmb_res == 0u && fs_res == 0u) {
        (void)QcomQteeSvcInvokePfm(svc, 5u, NULL, 0u, pfm_buf, 1024u, NULL, NULL);
        (void)QcomQteeSvcInvokePfm(svc, 6u, NULL, 0u, pfm_buf, 1024u, &bytes, &result);
    }

    if (result == 0 && bytes >= 4u && (pfm_buf[0] & 0xE0u) == 0x80u) {
        dm_u32 off = 1u;
        if ((pfm_buf[0] & 0x1Fu) == 24u) off = 2u;
        if (off < bytes && (pfm_buf[off] & 0xE0u) == 0x40u) {
            dm_u32 slen = pfm_buf[off] & 0x1Fu;
            off++;
            if (slen == 24u && off < bytes) { slen = pfm_buf[off++]; }
            if (slen > 0 && slen <= 64u && off + slen <= bytes) {
                dm_u8 serial_in[64];
                memcpy(serial_in, pfm_buf + off, slen);
                (void)QcomQteeSvcInvokePfm(svc, 2u, serial_in, slen, pfm_buf, 2048u, NULL, NULL);
            }
        }
    }
    return 1;
}

void QcomQteeSvcStop(QCOM_QTEE_SVC *svc) {
    if (!svc) return;
    svc->Started = 0;
    if (svc->Thread) {
        WaitForSingleObject(svc->Thread, 3000);
        CloseHandle(svc->Thread);
        svc->Thread = NULL;
    }
    if (svc->DiskDev != INVALID_HANDLE_VALUE) { CloseHandle(svc->DiskDev); svc->DiskDev = INVALID_HANDLE_VALUE; }
    if (svc->CbDev != INVALID_HANDLE_VALUE) { CloseHandle(svc->CbDev); svc->CbDev = INVALID_HANDLE_VALUE; }
    if (svc->CallDev != INVALID_HANDLE_VALUE) { CloseHandle(svc->CallDev); svc->CallDev = INVALID_HANDLE_VALUE; }
    if (svc->MemFsArena) { VirtualFree(svc->MemFsArena, 0, MEM_RELEASE); svc->MemFsArena = NULL; }
}
