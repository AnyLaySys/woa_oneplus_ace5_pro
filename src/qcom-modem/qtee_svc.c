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

static void qs_log(QCOM_QTEE_SVC *svc, const char *s) {
    if (svc && svc->LogFn && s) svc->LogFn(s);
}

static void qs_append_str(char *buf, size_t cap, size_t *pos, const char *s) {
    while (*s && *pos + 1 < cap) buf[(*pos)++] = *s++;
    buf[*pos] = '\0';
}

static void qs_append_u32(char *buf, size_t cap, size_t *pos, dm_u32 v) {
    char tmp[16];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    else while (v > 0 && n < 16) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n > 0 && *pos + 1 < cap) buf[(*pos)++] = tmp[--n];
    buf[*pos] = '\0';
}

static void qs_append_i32(char *buf, size_t cap, size_t *pos, dm_i32 v) {
    if (v < 0) {
        qs_append_str(buf, cap, pos, "-");
        qs_append_u32(buf, cap, pos, (dm_u32)(-(dm_i64)v));
    } else {
        qs_append_u32(buf, cap, pos, (dm_u32)v);
    }
}

static void qs_append_hex32(char *buf, size_t cap, size_t *pos, dm_u32 v) {
    static const char kHex[] = "0123456789abcdef";
    qs_append_str(buf, cap, pos, "0x");
    for (int i = 7; i >= 0; i--) {
        if (*pos + 1 < cap) buf[(*pos)++] = kHex[(v >> (i * 4)) & 0xFu];
    }
    buf[*pos] = '\0';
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
        svc->RpmbStats.RejectedWrites++;
        return -1;
    }
    dm_u8 in_frame[QCOM_RPMB_FRAME_SIZE];
    memcpy(in_frame, req_frame512, QCOM_RPMB_FRAME_SIZE);
    DWORD out_len = resp_frames * QCOM_RPMB_FRAME_SIZE;
    DWORD got = 0;
    if (!DeviceIoControl(svc->DiskDev, IOCTL_STORAGE_RPMB_COMMAND,
                         in_frame, QCOM_RPMB_FRAME_SIZE,
                         resp_buf, out_len, &got, NULL)) {
        char line[128];
        size_t p = 0;
        qs_append_str(line, sizeof(line), &p, "QTEE_RPMB_IOCTL_FAIL frames=");
        qs_append_u32(line, sizeof(line), &p, resp_frames);
        qs_append_str(line, sizeof(line), &p, " err=");
        qs_append_u32(line, sizeof(line), &p, GetLastError());
        qs_log(svc, line);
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
    svc->MemFsArenaSize = arena_cap;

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
        svc->CbTotal++;
        dm_i32 qres = 1;  
        dm_u32 cmd_id = 0;
        int disp_rc = -1;

        if (ev.ListenerId == QCOM_QTEE_LISTENER_RPMB && ev.ShmSize >= 20040u && ev.ShmSize <= QCOM_QTEE_SHM_SIZE_GPFS) {
            if (qs_shm_read_all(svc->CbDev, ev.ShmSlot, 0u, work, ev.ShmSize)) {
                cmd_id = (dm_u32)work[0] | ((dm_u32)work[1] << 8) | ((dm_u32)work[2] << 16) | ((dm_u32)work[3] << 24);
                disp_rc = QcomRpmbDispatch(work, ev.ShmSize, &svc->RpmbInfo, win32_rpmb_io, svc, &svc->RpmbStats);
                if (disp_rc == 0 && qs_shm_write_all(svc->CbDev, ev.ShmSlot, 0u, work, ev.ShmSize)) {
                    qres = 0;
                }
            }
        } else if (ev.ListenerId == QCOM_QTEE_LISTENER_FS && ev.ShmSize >= 20040u && ev.ShmSize <= QCOM_QTEE_SHM_SIZE_GPFS) {
            if (qs_shm_read_all(svc->CbDev, ev.ShmSlot, 0u, work, ev.ShmSize)) {
                cmd_id = (dm_u32)work[0] | ((dm_u32)work[1] << 8) | ((dm_u32)work[2] << 16) | ((dm_u32)work[3] << 24);
                disp_rc = QcomFsDispatch(&svc->MemFs, work, ev.ShmSize);
                if (disp_rc == 0 && qs_shm_write_all(svc->CbDev, ev.ShmSlot, 0u, work, ev.ShmSize)) {
                    qres = 0;
                }
            }
        } else if (ev.ListenerId == QCOM_QTEE_LISTENER_GPFS && ev.ShmSize >= QCOM_QTEE_SHM_SIZE_GPFS) {
             
            if (qs_shm_read_all(svc->CbDev, ev.ShmSlot, 0u, work, 1024u)) {
                cmd_id = (dm_u32)work[0] | ((dm_u32)work[1] << 8) | ((dm_u32)work[2] << 16) | ((dm_u32)work[3] << 24);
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

        if (svc->CbTotal <= 25u) {
            char cline[160];
            size_t cp = 0;
            qs_append_str(cline, sizeof(cline), &cp, "QTEE_CB #"); qs_append_u32(cline, sizeof(cline), &cp, svc->CbTotal);
            qs_append_str(cline, sizeof(cline), &cp, " lid="); qs_append_u32(cline, sizeof(cline), &cp, ev.ListenerId);
            qs_append_str(cline, sizeof(cline), &cp, " cmd="); qs_append_hex32(cline, sizeof(cline), &cp, cmd_id);
            qs_append_str(cline, sizeof(cline), &cp, " rc="); qs_append_i32(cline, sizeof(cline), &cp, (dm_i32)disp_rc);
            qs_append_str(cline, sizeof(cline), &cp, " qres="); qs_append_i32(cline, sizeof(cline), &cp, qres);
            qs_log(svc, cline);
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
    DWORD werr = ok ? 0u : GetLastError();
    dm_i32 qr = rep.QteeResult;
    dm_u32 oid = rep.OutObj[0];
    dm_i32 nt = rep.NtStatus;
    dm_i32 scm = rep.ScmRet;
    dm_u32 rtype = rep.ResponseType;
    dm_u32 cbs = rep.CbCount;
    dm_u32 lcxt = rep.LastCbCxt;
    dm_u32 lop = rep.LastCbOp;
    dm_u32 diag = rep.Reserved;
    LeaveCriticalSection(&svc->CallLock);

    if (!ok || nt != 0 || qr != 0 || oid == 0) {
        char line[256];
        size_t p = 0;
        qs_append_str(line, sizeof(line), &p, "QTEE_OPEN uid="); qs_append_u32(line, sizeof(line), &p, uid);
        qs_append_str(line, sizeof(line), &p, " ok="); qs_append_u32(line, sizeof(line), &p, (dm_u32)ok);
        qs_append_str(line, sizeof(line), &p, " werr="); qs_append_u32(line, sizeof(line), &p, werr);
        qs_append_str(line, sizeof(line), &p, " nt="); qs_append_hex32(line, sizeof(line), &p, (dm_u32)nt);
        qs_append_str(line, sizeof(line), &p, " scm="); qs_append_hex32(line, sizeof(line), &p, (dm_u32)scm);
        qs_append_str(line, sizeof(line), &p, " diag="); qs_append_hex32(line, sizeof(line), &p, diag);
        qs_append_str(line, sizeof(line), &p, " rtype="); qs_append_u32(line, sizeof(line), &p, rtype);
        qs_append_str(line, sizeof(line), &p, " qres="); qs_append_i32(line, sizeof(line), &p, qr);
        qs_append_str(line, sizeof(line), &p, " cbs="); qs_append_u32(line, sizeof(line), &p, cbs);
        qs_append_str(line, sizeof(line), &p, " lc=("); qs_append_hex32(line, sizeof(line), &p, lcxt);
        qs_append_str(line, sizeof(line), &p, ","); qs_append_hex32(line, sizeof(line), &p, lop);
        qs_append_str(line, sizeof(line), &p, ")");
        qs_log(svc, line);
    }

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
        char oline[128];
        size_t op_pos = 0;
        qs_append_str(oline, sizeof(oline), &op_pos, "QTEE_OPEN119_FAIL res=");
        qs_append_i32(oline, sizeof(oline), &op_pos, open_res);
        qs_log(svc, oline);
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
    {
        char line[256];
        size_t p = 0;
        qs_append_str(line, sizeof(line), &p, "QTEE_PFM op="); qs_append_u32(line, sizeof(line), &p, op);
        qs_append_str(line, sizeof(line), &p, " obj="); qs_append_u32(line, sizeof(line), &p, pfm_obj);
        qs_append_str(line, sizeof(line), &p, " ok="); qs_append_u32(line, sizeof(line), &p, (dm_u32)ok);
        qs_append_str(line, sizeof(line), &p, " scm="); qs_append_hex32(line, sizeof(line), &p, (dm_u32)rep->ScmRet);
        qs_append_str(line, sizeof(line), &p, " diag="); qs_append_hex32(line, sizeof(line), &p, rep->Reserved);
        qs_append_str(line, sizeof(line), &p, " rtype="); qs_append_u32(line, sizeof(line), &p, rep->ResponseType);
        qs_append_str(line, sizeof(line), &p, " qres="); qs_append_i32(line, sizeof(line), &p, qr);
        qs_append_str(line, sizeof(line), &p, " ob0="); qs_append_u32(line, sizeof(line), &p, ob0);
        qs_append_str(line, sizeof(line), &p, " cbs="); qs_append_u32(line, sizeof(line), &p, rep->CbCount);
        qs_append_str(line, sizeof(line), &p, " lastCb=("); qs_append_hex32(line, sizeof(line), &p, rep->LastCbCxt);
        qs_append_str(line, sizeof(line), &p, ","); qs_append_hex32(line, sizeof(line), &p, rep->LastCbOp);
        qs_append_str(line, sizeof(line), &p, ","); qs_append_hex32(line, sizeof(line), &p, rep->LastCbCounts);
        qs_append_str(line, sizeof(line), &p, ","); qs_append_i32(line, sizeof(line), &p, rep->LastCbResult);
        qs_append_str(line, sizeof(line), &p, ")");
        qs_log(svc, line);
    }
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

static dm_u32 qs_register_one_listener(QCOM_QTEE_SVC *svc, dm_u32 reg_obj, dm_u32 listener_id, dm_u32 shm_size, dm_u32 *slot_out) {
    QCOM_MODEM_QTEE_LISTENER_REQ lreq = { listener_id, shm_size };
    QCOM_MODEM_QTEE_LISTENER_REP lrep;
    memset(&lrep, 0, sizeof(lrep));
    DWORD got = 0;
    if (!DeviceIoControl(svc->CallDev, QCOM_MODEM_QTEE_LISTENER_IOCTL,
                         &lreq, sizeof(lreq), &lrep, sizeof(lrep), &got, NULL) ||
        lrep.NtStatus != 0) {
        return 0xFFFFFFFFu;
    }
    if (slot_out) *slot_out = lrep.ShmSlot;
    if (lrep.Reserved == 1u) {
        char rline[128];
        size_t rp = 0;
        qs_append_str(rline, sizeof(rline), &rp, "QTEE_REG lid="); qs_append_u32(rline, sizeof(rline), &rp, listener_id);
        qs_append_str(rline, sizeof(rline), &rp, " reused=1 slot="); qs_append_u32(rline, sizeof(rline), &rp, lrep.ShmSlot);
        qs_log(svc, rline);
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

    char line[256];
    size_t p = 0;
    qs_append_str(line, sizeof(line), &p, "QTEE_REG lid="); qs_append_u32(line, sizeof(line), &p, listener_id);
    qs_append_str(line, sizeof(line), &p, " cbo="); qs_append_hex32(line, sizeof(line), &p, lrep.CboObjId);
    qs_append_str(line, sizeof(line), &p, " mem="); qs_append_hex32(line, sizeof(line), &p, lrep.MemObjId);
    qs_append_str(line, sizeof(line), &p, " scm="); qs_append_hex32(line, sizeof(line), &p, (dm_u32)rep->ScmRet);
    qs_append_str(line, sizeof(line), &p, " diag="); qs_append_hex32(line, sizeof(line), &p, rep->Reserved);
    qs_append_str(line, sizeof(line), &p, " res="); qs_append_i32(line, sizeof(line), &p, (dm_i32)res);
    qs_append_str(line, sizeof(line), &p, " cbs="); qs_append_u32(line, sizeof(line), &p, rep->CbCount);
    qs_append_str(line, sizeof(line), &p, " lastCb=("); qs_append_hex32(line, sizeof(line), &p, rep->LastCbCxt);
    qs_append_str(line, sizeof(line), &p, ","); qs_append_hex32(line, sizeof(line), &p, rep->LastCbOp);
    qs_append_str(line, sizeof(line), &p, ","); qs_append_hex32(line, sizeof(line), &p, rep->LastCbCounts);
    qs_append_str(line, sizeof(line), &p, ","); qs_append_i32(line, sizeof(line), &p, rep->LastCbResult);
    qs_append_str(line, sizeof(line), &p, ")");
    qs_log(svc, line);

    VirtualFree(req, 0, MEM_RELEASE);
    return res;
}

int QcomQteeSvcStart(QCOM_QTEE_SVC *svc, const WCHAR *pfm_dir, HANDLE stop_event, QCOM_QTEE_LOG_FN log_fn) {
    memset(svc, 0, sizeof(*svc));
    svc->CallDev = INVALID_HANDLE_VALUE;
    svc->CbDev = INVALID_HANDLE_VALUE;
    svc->DiskDev = INVALID_HANDLE_VALUE;
    svc->StopEvent = stop_event;
    svc->LogFn = log_fn;
    InitializeCriticalSection(&svc->CallLock);
    svc->LockInit = 1;

    svc->CallDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    svc->CbDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (svc->CallDev == INVALID_HANDLE_VALUE || svc->CbDev == INVALID_HANDLE_VALUE) {
        qs_log(svc, "QTEE_SVC failed to open \\\\.\\QcomModem");
        return 0;
    }

    int disk_ok = qs_open_rpmb_disk(svc);
    int pfm_ok = qs_load_pfm_dir(svc, pfm_dir);

    QCOM_MODEM_QTEE_INFO qi;
    memset(&qi, 0, sizeof(qi));
    DWORD got = 0;
    if (!DeviceIoControl(svc->CallDev, QCOM_MODEM_QTEE_INIT_IOCTL, NULL, 0, &qi, sizeof(qi), &got, NULL) || !qi.Ready) {
        char iline[256];
        size_t ip = 0;
        qs_append_str(iline, sizeof(iline), &ip, "QTEE_INIT_FAIL step="); qs_append_u32(iline, sizeof(iline), &ip, qi.LastStep);
        qs_append_str(iline, sizeof(iline), &ip, " nt="); qs_append_hex32(iline, sizeof(iline), &ip, (dm_u32)qi.LastNtStatus);
        qs_append_str(iline, sizeof(iline), &ip, " scm="); qs_append_hex32(iline, sizeof(iline), &ip, (dm_u32)qi.LastScmRet);
        qs_append_str(iline, sizeof(iline), &ip, " qres="); qs_append_i32(iline, sizeof(iline), &ip, qi.LastQteeResult);
        qs_append_str(iline, sizeof(iline), &ip, " diag="); qs_append_hex32(iline, sizeof(iline), &ip, qi.Reserved);
        qs_log(svc, iline);
        return 0;
    }
    svc->ClientEnvId = qi.ClientEnvId;
    svc->QteeVersion = qi.QteeVersion;
    svc->ShmBridgeEnabled = qi.ShmBridgeEnabled;

    svc->Thread = CreateThread(NULL, 0, qtee_listener_thread, svc, 0, NULL);
    if (!svc->Thread) {
        qs_log(svc, "QTEE_SVC CreateThread failed");
        return 0;
    }

    dm_u32 reg_obj = 0;
    dm_i32 open_res = 0;
    int open87_ok = QcomQteeSvcOpenUid(svc, QCOM_QTEE_UID_REG_LISTENER_CBO, &reg_obj, &open_res);
    {
        char oline[128];
        size_t op = 0;
        qs_append_str(oline, sizeof(oline), &op, "QTEE_OPEN87 ok="); qs_append_u32(oline, sizeof(oline), &op, (dm_u32)open87_ok);
        qs_append_str(oline, sizeof(oline), &op, " obj="); qs_append_u32(oline, sizeof(oline), &op, reg_obj);
        qs_append_str(oline, sizeof(oline), &op, " res="); qs_append_i32(oline, sizeof(oline), &op, open_res);
        qs_log(svc, oline);
    }
    if (open87_ok) {
         
        svc->RegFsRes = qs_register_one_listener(svc, reg_obj, QCOM_QTEE_LISTENER_FS, QCOM_QTEE_SHM_SIZE_FS, &svc->SlotFs);
        svc->RegGpfsRes = qs_register_one_listener(svc, reg_obj, QCOM_QTEE_LISTENER_GPFS, QCOM_QTEE_SHM_SIZE_GPFS, &svc->SlotGpfs);
        svc->RegRpmbRes = qs_register_one_listener(svc, reg_obj, QCOM_QTEE_LISTENER_RPMB, QCOM_QTEE_SHM_SIZE_RPMB, &svc->SlotRpmb);
    } else {
        svc->RegRpmbRes = (dm_u32)open_res;
        svc->RegFsRes = (dm_u32)open_res;
        svc->RegGpfsRes = (dm_u32)open_res;
    }

    svc->Started = 1;

    static dm_u8 pfm_buf[2048];
    if (svc->RegRpmbRes == 0u && svc->RegFsRes == 0u) {
        (void)QcomQteeSvcInvokePfm(svc, 5u, NULL, 0u, pfm_buf, 1024u, &svc->WarmupOp5Bytes, &svc->WarmupOp5Res);
        (void)QcomQteeSvcInvokePfm(svc, 6u, NULL, 0u, pfm_buf, 1024u, &svc->WarmupOp6Bytes, &svc->WarmupOp6Res);
    } else {
        svc->WarmupOp5Res = -96;
        svc->WarmupOp6Res = -96;
        qs_log(svc, "QTEE_PFM_SKIPPED listeners not all registered");
    }

    if (svc->WarmupOp6Res == 0 && svc->WarmupOp6Bytes >= 4u && (pfm_buf[0] & 0xE0u) == 0x80u) {
        dm_u32 off = 1u;
        if ((pfm_buf[0] & 0x1Fu) == 24u) off = 2u;
        if (off < svc->WarmupOp6Bytes && (pfm_buf[off] & 0xE0u) == 0x40u) {
            dm_u32 slen = pfm_buf[off] & 0x1Fu;
            off++;
            if (slen == 24u && off < svc->WarmupOp6Bytes) { slen = pfm_buf[off++]; }
            if (slen > 0 && slen <= 64u && off + slen <= svc->WarmupOp6Bytes) {
                dm_u8 serial_in[64];
                memcpy(serial_in, pfm_buf + off, slen);
                (void)QcomQteeSvcInvokePfm(svc, 2u, serial_in, slen, pfm_buf, 2048u, &svc->WarmupOp2Bytes, &svc->WarmupOp2Res);
            }
        }
    }

    char line[256];
    size_t p = 0;
    qs_append_str(line, sizeof(line), &p, "QTEE_READY disk="); qs_append_u32(line, sizeof(line), &p, (dm_u32)disk_ok);
    qs_append_str(line, sizeof(line), &p, " pfmFiles="); qs_append_u32(line, sizeof(line), &p, svc->MemFs.FileCount);
    qs_append_str(line, sizeof(line), &p, " pfmOk="); qs_append_u32(line, sizeof(line), &p, (dm_u32)pfm_ok);
    qs_append_str(line, sizeof(line), &p, " reg=(");
    qs_append_u32(line, sizeof(line), &p, svc->RegRpmbRes); qs_append_str(line, sizeof(line), &p, ",");
    qs_append_u32(line, sizeof(line), &p, svc->RegFsRes); qs_append_str(line, sizeof(line), &p, ",");
    qs_append_u32(line, sizeof(line), &p, svc->RegGpfsRes); qs_append_str(line, sizeof(line), &p, ")");
    qs_append_str(line, sizeof(line), &p, " op5=("); qs_append_i32(line, sizeof(line), &p, svc->WarmupOp5Res);
    qs_append_str(line, sizeof(line), &p, ","); qs_append_u32(line, sizeof(line), &p, svc->WarmupOp5Bytes);
    qs_append_str(line, sizeof(line), &p, ") op6=("); qs_append_i32(line, sizeof(line), &p, svc->WarmupOp6Res);
    qs_append_str(line, sizeof(line), &p, ","); qs_append_u32(line, sizeof(line), &p, svc->WarmupOp6Bytes);
    qs_append_str(line, sizeof(line), &p, ") op2=("); qs_append_i32(line, sizeof(line), &p, svc->WarmupOp2Res);
    qs_append_str(line, sizeof(line), &p, ","); qs_append_u32(line, sizeof(line), &p, svc->WarmupOp2Bytes);
    qs_append_str(line, sizeof(line), &p, ") cbs="); qs_append_u32(line, sizeof(line), &p, svc->CbTotal);
    qs_append_str(line, sizeof(line), &p, " rpmbRd="); qs_append_u32(line, sizeof(line), &p, svc->RpmbStats.ReadCalls);
    qs_append_str(line, sizeof(line), &p, " fs="); qs_append_u32(line, sizeof(line), &p, svc->MemFs.FsCalls);
    qs_append_str(line, sizeof(line), &p, " gpfs="); qs_append_u32(line, sizeof(line), &p, svc->MemFs.GpfsCalls);
    qs_log(svc, line);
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
