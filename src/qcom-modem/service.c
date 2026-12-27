#include <windows.h>
#include <winioctl.h>
#include <string.h>
#include "abi.h"
#include "proto.h"
#include "qtee_svc.h"
#include "mbim_bridge.h"
#include "ims_dcm_svc.h"

static HANDLE gStopEvent = NULL;
static HANDLE gDev = INVALID_HANDLE_VALUE;
static SERVICE_STATUS_HANDLE gSvcStatusHandle = NULL;
static SERVICE_STATUS gSvcStatus = { SERVICE_WIN32_OWN_PROCESS, 0, 0, 0, 0, 0, 0 };

typedef struct {
    WCHAR RoRoot[MAX_PATH];
    WCHAR RwRoot[MAX_PATH];
    HANDLE Dev;
} MODEM_SVC_CTX;

static size_t w_len(const WCHAR *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static int join_path_ascii(const WCHAR *root, const char *rel, WCHAR *out, size_t cap) {
    size_t rlen = w_len(root);
    if (rlen + 2 >= cap) return 0;
    for (size_t i = 0; i < rlen; i++) out[i] = root[i];
    size_t pos = rlen;
    if (rel && rel[0]) {
        if (pos > 0 && out[pos - 1] != L'\\') out[pos++] = L'\\';
        for (size_t i = 0; rel[i]; i++) {
            if (pos + 1 >= cap) return 0;
            out[pos++] = (rel[i] == '/') ? L'\\' : (WCHAR)(unsigned char)rel[i];
        }
    }
    out[pos] = 0;
    return 1;
}

static void ensure_dirs_for_file(const WCHAR *full) {
    WCHAR tmp[MAX_PATH];
    size_t n = w_len(full);
    if (n >= MAX_PATH) return;
    for (size_t i = 0; i <= n; i++) tmp[i] = full[i];
    for (size_t i = 3; i < n; i++) {
        if (tmp[i] == L'\\') {
            tmp[i] = 0;
            CreateDirectoryW(tmp, NULL);
            tmp[i] = L'\\';
        }
    }
}

static int file_matches(const WCHAR *path, const dm_u8 *data, DWORD size) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER length;
    int same = GetFileSizeEx(file, &length) && length.QuadPart == size;
    if (same && size) {
        HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
        const void *view = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, size) : NULL;
        same = view && !memcmp(view, data, size);
        if (view) UnmapViewOfFile(view);
        if (map) CloseHandle(map);
    }
    CloseHandle(file);
    return same;
}

static int provision_firmware(MODEM_SVC_CTX *ctx) {
    for (WORD id = 101; id <= 102; id++) {
        HRSRC resource = FindResourceW(NULL, MAKEINTRESOURCEW(id), RT_RCDATA);
        const dm_u8 *p = (const dm_u8 *)LockResource(LoadResource(NULL, resource));
        DWORD remaining = SizeofResource(NULL, resource);
        if (!p || !remaining) return 0;
        while (remaining >= 8) {
            DWORD name, size;
            memcpy(&name, p, 4); memcpy(&size, p + 4, 4);
            p += 8; remaining -= 8;
            if (!name || name >= MAX_PATH || name > remaining || size > remaining - name) return 0;
            char relative[MAX_PATH]; WCHAR path[MAX_PATH];
            memcpy(relative, p, name); relative[name] = 0;
            p += name; remaining -= name;
            if (!join_path_ascii(ctx->RoRoot, relative, path, MAX_PATH)) return 0;
            if (!file_matches(path, p, size)) {
                ensure_dirs_for_file(path);
                HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
                if (file == INVALID_HANDLE_VALUE) return 0;
                DWORD written = 0;
                int ok = WriteFile(file, p, size, &written, NULL) && written == size;
                CloseHandle(file);
                if (!ok) return 0;
            }
            p += size; remaining -= size;
        }
        if (remaining) return 0;
    }
    return 1;
}

static int seed_cow_efs(MODEM_SVC_CTX *ctx) {
    static const char *const kParts[] = { "modemst1", "modemst2", "fsg", "fsc", "oplusstanvbk", "oplusdycnvbk" };
    for (size_t i = 0; i < sizeof(kParts) / sizeof(kParts[0]); i++) {
        char rel[32];
        memcpy(rel, "efs\\", 4);
        size_t nl = strlen(kParts[i]);
        memcpy(rel + 4, kParts[i], nl + 1);

        WCHAR ro_p[MAX_PATH], rw_p[MAX_PATH];
        if (!join_path_ascii(ctx->RoRoot, rel, ro_p, MAX_PATH) ||
            !join_path_ascii(ctx->RwRoot, rel, rw_p, MAX_PATH)) {
            return 0;
        }
        WIN32_FILE_ATTRIBUTE_DATA attributes;
        if (!GetFileAttributesExW(ro_p, GetFileExInfoStandard, &attributes) ||
            (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (!attributes.nFileSizeHigh && !attributes.nFileSizeLow)) return 0;
        ensure_dirs_for_file(rw_p);
        if (GetFileAttributesW(rw_p) == INVALID_FILE_ATTRIBUTES && !CopyFileW(ro_p, rw_p, TRUE)) return 0;
    }
    return 1;
}

static int svc_efs_path(MODEM_SVC_CTX *ctx, const char *part_name, WCHAR *out, size_t cap) {
    char rel[32];
    memcpy(rel, "efs\\", 4);
    size_t nl = strlen(part_name);
    if (nl + 5 >= sizeof(rel)) return 0;
    memcpy(rel + 4, part_name, nl + 1);
    return join_path_ascii(ctx->RwRoot, rel, out, cap);
}

static int rmtfs_read_part(void *cookie, const char *part_name, dm_u64 off, dm_u8 *dst, dm_u32 len) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    WCHAR path[MAX_PATH];
    if (!svc_efs_path(ctx, part_name, path, MAX_PATH)) return 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)off;
    DWORD got = 0;
    int ok = SetFilePointerEx(h, li, NULL, FILE_BEGIN) && ReadFile(h, dst, len, &got, NULL);
    CloseHandle(h);
    return ok && got == len;
}

static int rmtfs_write_part(void *cookie, const char *part_name, dm_u64 off, const dm_u8 *src, dm_u32 len) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    WCHAR path[MAX_PATH];
    if (!svc_efs_path(ctx, part_name, path, MAX_PATH)) return 0;
    ensure_dirs_for_file(path);
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)off;
    DWORD wr = 0;
    int ok = SetFilePointerEx(h, li, NULL, FILE_BEGIN) && WriteFile(h, src, len, &wr, NULL) && wr == len;
    CloseHandle(h);
    return ok;
}

static int rmtfs_sync_part(void *cookie, const char *part_name) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    WCHAR path[MAX_PATH];
    if (!svc_efs_path(ctx, part_name, path, MAX_PATH)) return 0;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(h);
        CloseHandle(h);
    }
    return 1;
}

static int rmtfs_read_shmem(void *cookie, dm_u32 shmem_off, dm_u8 *dst, dm_u32 len) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    QCOM_MODEM_RMTFS_READ_REQ req = { shmem_off, len };
    DWORD ret = 0;
    return DeviceIoControl(ctx->Dev, QCOM_MODEM_RMTFS_READ_IOCTL, &req, sizeof(req), dst, len, &ret, NULL) && ret == len;
}

static int rmtfs_write_shmem(void *cookie, dm_u32 shmem_off, const dm_u8 *src, dm_u32 len) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    static dm_u8 io_buf[8 + 4096];
    if (len > 4096u) return 0;
    QCOM_MODEM_RMTFS_WRITE_REQ *req = (QCOM_MODEM_RMTFS_WRITE_REQ *)io_buf;
    req->Offset = shmem_off;
    req->Length = len;
    memcpy(req->Data, src, len);
    DWORD ret = 0;
    return DeviceIoControl(ctx->Dev, QCOM_MODEM_RMTFS_WRITE_IOCTL, io_buf, 8u + len, NULL, 0, &ret, NULL) != 0;
}

static int tqftp_build_win_path_root(const WCHAR *root, const QCOM_TQFTP_PATH *tp, WCHAR *out, size_t cap) {
    char rel[160];
    memcpy(rel, "rfs\\", 4);
    size_t rl = strlen(tp->RelPath);
    if (rl + 5 >= sizeof(rel)) return 0;
    memcpy(rel + 4, tp->RelPath, rl + 1);
    return join_path_ascii(root, rel, out, cap);
}

static int tqftp_build_win_path(MODEM_SVC_CTX *ctx, const QCOM_TQFTP_PATH *tp, WCHAR *out, size_t cap) {
    const WCHAR *root = (tp->Domain == QCOM_TQFTP_DOMAIN_RO) ? ctx->RoRoot : ctx->RwRoot;
    return tqftp_build_win_path_root(root, tp, out, cap);
}

static int tqftp_stat(void *cookie, const QCOM_TQFTP_PATH *tp, dm_u32 *size_out) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    WCHAR path[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (tqftp_build_win_path(ctx, tp, path, MAX_PATH) &&
        GetFileAttributesExW(path, GetFileExInfoStandard, &fad) &&
        !(fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        *size_out = fad.nFileSizeLow;
        return 1;
    }
    if ((tp->Domain == QCOM_TQFTP_DOMAIN_RW || tp->Domain == QCOM_TQFTP_DOMAIN_SHARED) &&
        tqftp_build_win_path_root(ctx->RoRoot, tp, path, MAX_PATH) &&
        GetFileAttributesExW(path, GetFileExInfoStandard, &fad) &&
        !(fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        *size_out = fad.nFileSizeLow;
        return 1;
    }
    return 0;
}

static int tqftp_read_at(void *cookie, const QCOM_TQFTP_PATH *tp, dm_u32 offset,
                         dm_u8 *dst, dm_u32 len, dm_u32 *got_out) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    WCHAR path[MAX_PATH];
    HANDLE h = INVALID_HANDLE_VALUE;
    if (tqftp_build_win_path(ctx, tp, path, MAX_PATH)) {
        h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (h == INVALID_HANDLE_VALUE &&
        (tp->Domain == QCOM_TQFTP_DOMAIN_RW || tp->Domain == QCOM_TQFTP_DOMAIN_SHARED) &&
        tqftp_build_win_path_root(ctx->RoRoot, tp, path, MAX_PATH)) {
        h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)offset;
    DWORD got = 0;
    int ok = SetFilePointerEx(h, li, NULL, FILE_BEGIN) && ReadFile(h, dst, len, &got, NULL);
    CloseHandle(h);
    if (!ok) return 0;
    *got_out = (dm_u32)got;
    return 1;
}

static int tqftp_write_at(void *cookie, const QCOM_TQFTP_PATH *tp, dm_u32 offset,
                          const dm_u8 *src, dm_u32 len, int truncate) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    if (tp->Domain != QCOM_TQFTP_DOMAIN_RW) return 0;
    WCHAR path[MAX_PATH];
    if (!tqftp_build_win_path(ctx, tp, path, MAX_PATH)) return 0;
    ensure_dirs_for_file(path);
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, truncate ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int ok = 1;
    if (len > 0 && src) {
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)offset;
        DWORD wr = 0;
        ok = SetFilePointerEx(h, li, NULL, FILE_BEGIN) && WriteFile(h, src, len, &wr, NULL) && wr == len;
    }
    CloseHandle(h);
    return ok;
}

static int tqftp_delete(void *cookie, const QCOM_TQFTP_PATH *tp) {
    MODEM_SVC_CTX *ctx = (MODEM_SVC_CTX *)cookie;
    if (tp->Domain != QCOM_TQFTP_DOMAIN_RW) return 0;
    WCHAR path[MAX_PATH];
    if (!tqftp_build_win_path(ctx, tp, path, MAX_PATH)) return 0;
    if (DeleteFileW(path)) return 1;
    DWORD err = GetLastError();
    return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? 1 : 0;
}

static void load_pd_jsons(MODEM_SVC_CTX *ctx, QCOM_PDMAP_DB *db) {
    WCHAR pattern[MAX_PATH];
    if (!join_path_ascii(ctx->RoRoot, "pd\\*.jsn", pattern, MAX_PATH)) return;
    WIN32_FIND_DATAW fd;
    HANDLE fh = FindFirstFileW(pattern, &fd);
    if (fh == INVALID_HANDLE_VALUE) return;
    static char json_buf[32768];
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        WCHAR full[MAX_PATH];
        if (!join_path_ascii(ctx->RoRoot, "pd", full, MAX_PATH)) continue;
        size_t n = w_len(full);
        size_t fl = w_len(fd.cFileName);
        if (n + 1 + fl >= MAX_PATH) continue;
        full[n++] = L'\\';
        for (size_t i = 0; i <= fl; i++) full[n + i] = fd.cFileName[i];

        HANDLE h = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD got = 0;
            if (ReadFile(h, json_buf, sizeof(json_buf) - 1, &got, NULL) && got > 0) {
                json_buf[got] = '\0';
                QcomPdMapLoadJson(db, json_buf, (dm_u32)got);
            }
            CloseHandle(h);
        }
    } while (FindNextFileW(fh, &fd));
    FindClose(fh);
}

static void send_qrtr(HANDLE dev, const dm_u8 *pkt, dm_u32 len) {
    if (!len) return;
    DWORD ret = 0;
    DeviceIoControl(dev, QCOM_MODEM_QRTR_TX_IOCTL, (LPVOID)pkt, len, NULL, 0, &ret, NULL);
}

static void publish_local_services(HANDLE dev, dm_u32 mpss_node, int include_ipa) {
    dm_u8 pkt[64];
    dm_u32 n;
    n = QcomQrtrPackNewServer(pkt, sizeof(pkt), QCOM_QMI_SVC_RMTFS, 1u, QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_RMTFS, mpss_node);
    send_qrtr(dev, pkt, n);
    n = QcomQrtrPackNewServer(pkt, sizeof(pkt), QCOM_QMI_SVC_SERVREG_LOC, 0x0101u, QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_PDMAP, mpss_node);
    send_qrtr(dev, pkt, n);
    n = QcomQrtrPackNewServer(pkt, sizeof(pkt), QCOM_QRTR_SVC_TQFTP, 1u, QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_TQFTP, mpss_node);
    send_qrtr(dev, pkt, n);
    if (include_ipa) {
        n = QcomQrtrPackNewServer(pkt, sizeof(pkt), QCOM_QMI_SVC_IPA, 0x0101u, QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_IPA, mpss_node);
        send_qrtr(dev, pkt, n);
    }
    n = QcomQrtrPackNewServer(pkt, sizeof(pkt), QCOM_QRTR_SVC_MINK_MODEM, 1u, QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_MINK, mpss_node);
    send_qrtr(dev, pkt, n);
    n = QcomQrtrPackNewServer(pkt, sizeof(pkt), QCOM_QRTR_SVC_QTEELS, 1u, QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_QTEELS, mpss_node);
    send_qrtr(dev, pkt, n);
}

#define MINK_MAX_HANDLES 32u
typedef struct {
    dm_u32 QteeObjId[MINK_MAX_HANDLES];
} MINK_BRIDGE_STATE;

static dm_u32 handle_mink_5013(QCOM_QTEE_SVC *qtee, MINK_BRIDGE_STATE *mb,
                               const dm_u8 *req_buf, dm_u32 req_len,
                               dm_u8 *resp_buf, dm_u32 resp_cap) {
    QCOM_LXCOM_REQ lr;

    if (!QcomLxcomParseReq(req_buf, req_len, &lr)) {
        return 0u;
    }

    if (lr.Type == QCOM_LXCOM_CLOSE) {
        if (lr.Handle > 0 && (dm_u32)lr.Handle < MINK_MAX_HANDLES && mb->QteeObjId[lr.Handle]) {
            QcomQteeSvcReleaseObj(qtee, mb->QteeObjId[lr.Handle]);
            mb->QteeObjId[lr.Handle] = 0u;
        }
        return 0u;
    }
    if (lr.Type != QCOM_LXCOM_REQUEST) {
        return 0u;
    }

    if (lr.Handle == 0 && lr.Op == 0 && lr.Ib0 && lr.Ib0Len == 4u) {
        dm_u32 uid = (dm_u32)lr.Ib0[0] | ((dm_u32)lr.Ib0[1] << 8) |
                     ((dm_u32)lr.Ib0[2] << 16) | ((dm_u32)lr.Ib0[3] << 24);
        dm_u32 qobj = 0;
        dm_i32 qres = -1;
        int ok = QcomQteeSvcOpenUid(qtee, uid, &qobj, &qres);
        if (ok && qobj != 0) {
            dm_u16 slot = 0;
            for (dm_u16 i = 1; i < MINK_MAX_HANDLES; i++) {
                if (mb->QteeObjId[i] == 0u) {
                    mb->QteeObjId[i] = qobj;
                    slot = i;
                    break;
                }
            }
            if (slot != 0) {
                return QcomLxcomBuildSuccObj(resp_buf, resp_cap, lr.InvokeId, 0u, slot);
            }
            QcomQteeSvcReleaseObj(qtee, qobj);
            return QcomLxcomBuildErr(resp_buf, resp_cap, lr.InvokeId, -93);
        }
        return QcomLxcomBuildErr(resp_buf, resp_cap, lr.InvokeId, qres ? qres : 1);
    }

    if (lr.Handle > 0 && (dm_u32)lr.Handle < MINK_MAX_HANDLES && mb->QteeObjId[lr.Handle]) {
        dm_u32 qobj = mb->QteeObjId[lr.Handle];
        dm_u32 op = (dm_u32)lr.Op & 0xFFFFu;
        if (op == 0xFFFFu) {
            QcomQteeSvcReleaseObj(qtee, qobj);
            mb->QteeObjId[lr.Handle] = 0u;
            return QcomLxcomBuildSuccBuf(resp_buf, resp_cap, lr.InvokeId, NULL, 0u);
        }
        static dm_u8 out_tmp[4096];
        dm_u32 out_cap = lr.Ob0Max <= sizeof(out_tmp) ? lr.Ob0Max : sizeof(out_tmp);
        dm_u32 out_len = 0;
        dm_i32 qres = -1;
        int ok = QcomQteeSvcInvokeObj(qtee, qobj, op, lr.Ib0, lr.Ib0Len,
                                      out_cap ? out_tmp : NULL, out_cap, &out_len, &qres);
        if (ok && qres == 0) {
            return QcomLxcomBuildSuccBuf(resp_buf, resp_cap, lr.InvokeId, out_cap ? out_tmp : NULL, out_len);
        }
        return QcomLxcomBuildErr(resp_buf, resp_cap, lr.InvokeId, qres ? qres : 1);
    }

    return QcomLxcomBuildErr(resp_buf, resp_cap, lr.InvokeId, 2);
}

static void handle_qteels_1059(HANDLE dev, QCOM_QTEE_SVC *qtee,
                               dm_u32 src_node, dm_u32 src_port,
                               const dm_u8 *req_buf, dm_u32 req_len) {

    QCOM_QTEELS_REQ qr;
    if (!QcomQteelsParseReq(req_buf, req_len, &qr)) {
        return;
    }

    dm_u8 ack_qmi[64], qrtr_pkt[1400];
    dm_u32 apos = QcomQmiBegin(ack_qmi, sizeof(ack_qmi), QCOM_QMI_RESPONSE, qr.QmiTxn, qr.MsgId);
    apos = QcomQmiAddResult(ack_qmi, sizeof(ack_qmi), apos, 0u, 0u);
    QcomQmiFinish(ack_qmi, apos);
    dm_u32 qlen = QcomQrtrPackV1(qrtr_pkt, sizeof(qrtr_pkt), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_QTEELS,
                                 src_node, src_port, ack_qmi, apos);
    send_qrtr(dev, qrtr_pkt, qlen);

    if (qr.Payload && qr.PayloadLen > 0 && qtee->Started) {
        static dm_u8 pfm_out[QCOM_QTEELS_MAX_PAYLOAD];
        dm_u32 pfm_out_len = 0;
        dm_i32 pfm_res = -1;
        dm_u32 pfm_op = qr.Secure ? 4u : 7u;
        int ok = QcomQteeSvcInvokePfm(qtee, pfm_op, qr.Payload, qr.PayloadLen,
                                      pfm_out, sizeof(pfm_out), &pfm_out_len, &pfm_res);

        static dm_u8 ind_qmi[QCOM_QTEELS_MAX_IND_LEN + 16u];
        dm_u32 status_val = (ok && pfm_res == 0) ? 0u : 6u;
        dm_u32 ipos = QcomQteelsBuildInd(ind_qmi, sizeof(ind_qmi), qr.QmiTxn, qr.MsgId,
                                         status_val, qr.Transaction, qr.Secure,
                                         (ok && pfm_res == 0) ? pfm_out : NULL,
                                         (ok && pfm_res == 0) ? pfm_out_len : 0u);

        if (ipos > 0) {
            qlen = QcomQrtrPackV1(qrtr_pkt, sizeof(qrtr_pkt), QCOM_QRTR_TYPE_DATA,
                                  QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_QTEELS,
                                  src_node, src_port, ind_qmi, ipos);
            send_qrtr(dev, qrtr_pkt, qlen);
        }
    }
}

static void maybe_finish_ipa_handshake(HANDLE dev, QCOM_IPA_QMI_SERVER *ipaqmi, int send_ind) {
    if (!send_ind || ipaqmi->InitCompleteSent) return;
    dm_u8 ind_qmi[32], ind_qrtr[96];
    dm_u32 ilen = QcomIpaBuildInitCompleteInd(ind_qmi, sizeof(ind_qmi), ipaqmi->NextIndTxn++);
    dm_u32 qlen = QcomQrtrPackV1(ind_qrtr, sizeof(ind_qrtr), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_IPA,
                                 ipaqmi->ModemClientNode, ipaqmi->ModemClientPort, ind_qmi, ilen);
    send_qrtr(dev, ind_qrtr, qlen);
    ipaqmi->InitCompleteSent = 1;
    QCOM_MODEM_IPA_STATUS ist;
    DWORD iret = 0;
    memset(&ist, 0, sizeof(ist));
    DeviceIoControl(dev, QCOM_MODEM_IPA_ENABLE_DATA_IOCTL, NULL, 0, &ist, sizeof(ist), &iret, NULL);

}

static void maybe_send_ipa_init_driver(HANDLE dev, QCOM_IPA_QMI_SERVER *ipaqmi, dm_u32 mem_offset,
                                       dm_u32 dst_node, dm_u32 dst_port) {
    if (ipaqmi->InitDriverSent) return;
    dm_u8 qmi_req[256], qrtr_pkt[320];
    dm_u32 qmilen = QcomIpaBuildInitDriverReq(qmi_req, sizeof(qmi_req), ipaqmi->NextCliTxn++, mem_offset, 0u);
    dm_u32 qlen = QcomQrtrPackV1(qrtr_pkt, sizeof(qrtr_pkt), QCOM_QRTR_TYPE_DATA,
                                 QCOM_QRTR_LOCAL_NODE, QCOM_MODEM_PORT_IPA_CLIENT,
                                 dst_node, dst_port, qmi_req, qmilen);
    if (qlen) {
        send_qrtr(dev, qrtr_pkt, qlen);
        ipaqmi->InitDriverSent = 1;

    }
}

static DWORD run_modem_loop(void) {
    static MODEM_SVC_CTX ctx;
    static QCOM_RMTFS_SERVER rmtfs;
    static QCOM_PDMAP_DB pdmap;
    static QCOM_TQFTP_SERVER tqftp;
    static QCOM_IPA_QMI_SERVER ipaqmi;
    static QCOM_QTEE_SVC qtee_svc;
    static MINK_BRIDGE_STATE mink_bridge;
    static QCOM_MBIM_BRIDGE mbim_bridge, secondary;
    static QCOM_IMSDCM_SVC ims_dcm;
    static QCOM_MODEM_QRTR_RX_REP rx_rep;
    static dm_u8 resp_qmi[12288];
    static dm_u8 resp_qrtr[12384];

    memset(&ctx, 0, sizeof(ctx));
    memset(&qtee_svc, 0, sizeof(qtee_svc));
    memset(&mink_bridge, 0, sizeof(mink_bridge));
    const WCHAR *ro = L"C:\\ProgramData\\Qcom\\Modem\\ro";
    const WCHAR *rw = L"C:\\ProgramData\\Qcom\\Modem\\rw";
    memcpy(ctx.RoRoot, ro, (w_len(ro) + 1) * sizeof(WCHAR));
    memcpy(ctx.RwRoot, rw, (w_len(rw) + 1) * sizeof(WCHAR));
    CreateDirectoryW(L"C:\\ProgramData\\Qcom", NULL);
    CreateDirectoryW(L"C:\\ProgramData\\Qcom\\Modem", NULL);
    CreateDirectoryW(ctx.RoRoot, NULL);
    CreateDirectoryW(ctx.RwRoot, NULL);

    if (!provision_firmware(&ctx)) return ERROR_FILE_NOT_FOUND;
    if (!seed_cow_efs(&ctx)) return ERROR_FILE_NOT_FOUND;
    QcomPdMapInit(&pdmap);
    load_pd_jsons(&ctx, &pdmap);
    QcomTqftpServerInit(&tqftp);
    QcomIpaQmiServerInit(&ipaqmi);

    while (WaitForSingleObject(gStopEvent, 0) != WAIT_OBJECT_0) {
        gDev = CreateFileW(L"\\\\.\\QcomModem", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (gDev == INVALID_HANDLE_VALUE) {
            WaitForSingleObject(gStopEvent, 500);
            continue;
        }
        ctx.Dev = gDev;

        int effective_no_boot = 0;
        if (!effective_no_boot) {
            static QCOM_MODEM_SNAPSHOT pre_snap;
            DWORD pret = 0;
            memset(&pre_snap, 0, sizeof(pre_snap));
            if (DeviceIoControl(gDev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &pre_snap, sizeof(pre_snap), &pret, NULL) &&
                pre_snap.MpssAlive && pre_snap.IpcrtrOpen) {
                effective_no_boot = 1;
            }
        }

        if (!qtee_svc.Started) {
            if (!QcomQteeSvcStart(&qtee_svc, L"C:\\ProgramData\\Qcom\\Modem\\ro\\pfm\\licenses", gStopEvent)) goto failed;
        }

        int ipa_started = 0;
        dm_u32 ipa_mem_off = 0;
        if (!effective_no_boot) {
            QCOM_MODEM_IPA_STATUS ipa_st;
            DWORD iret = 0;
            memset(&ipa_st, 0, sizeof(ipa_st));
            if (DeviceIoControl(gDev, QCOM_MODEM_IPA_START_IOCTL, NULL, 0, &ipa_st, sizeof(ipa_st), &iret, NULL)) {
                ipa_started = ipa_st.Started ? 1 : 0;
                ipa_mem_off = ipa_st.MemOffset;

                if (ipa_st.NtStatus != 0) {
                    goto failed;
                }
            } else {
                goto failed;
            }

            QCOM_MODEM_BOOT_REPLY boot_rep;
            DWORD ret = 0;
            if (!DeviceIoControl(gDev, QCOM_MODEM_BOOT_MPSS_IOCTL, NULL, 0,
                                 &boot_rep, sizeof(boot_rep), &ret, NULL) || boot_rep.NtStatus != 0)
                goto failed;
        } else {
            QCOM_MODEM_IPA_STATUS ipa_st;
            DWORD iret = 0;
            memset(&ipa_st, 0, sizeof(ipa_st));
            if (DeviceIoControl(gDev, QCOM_MODEM_IPA_STATUS_IOCTL, NULL, 0, &ipa_st, sizeof(ipa_st), &iret, NULL)) {
                ipa_started = ipa_st.Started ? 1 : 0;
                ipa_mem_off = ipa_st.MemOffset;
                if (ipa_st.DataEnabled) {
                    ipaqmi.InitDriverSent = 1;
                    ipaqmi.InitCompleteSent = 1;
                }
            }
        }

        (void)QcomImsDcmSvcStart(&ims_dcm, gStopEvent);
        if (!QcomMbimBridgeStart(&mbim_bridge, &secondary, gDev, gStopEvent)) goto failed;
        QcomMbimBridgeSetImsDcm(&mbim_bridge, &ims_dcm);

        QCOM_MODEM_RMTFS_INFO rinfo;
        DWORD rret = 0;
        memset(&rinfo, 0, sizeof(rinfo));
        DeviceIoControl(gDev, QCOM_MODEM_RMTFS_INFO_IOCTL, NULL, 0, &rinfo, sizeof(rinfo), &rret, NULL);

        static const QCOM_RMTFS_OPS kRmtfsOps = {
            rmtfs_read_part, rmtfs_write_part, rmtfs_sync_part, rmtfs_read_shmem, rmtfs_write_shmem
        };
        static const QCOM_TQFTP_OPS kTqftpOps = { tqftp_stat, tqftp_read_at, tqftp_write_at, tqftp_delete };
        QcomRmtfsInit(&rmtfs, rinfo.PhysAddr, rinfo.BufferSize, &kRmtfsOps, &ctx);

        int published = 0;
        int broadcast_sent = 0;
        while (WaitForSingleObject(gStopEvent, 0) != WAIT_OBJECT_0) {
            if (!broadcast_sent || (ipa_started && !ipaqmi.InitDriverSent)) {
                QCOM_MODEM_SNAPSHOT snap;
                DWORD sret = 0;
                memset(&snap, 0, sizeof(snap));
                if (DeviceIoControl(gDev, QCOM_MODEM_SNAPSHOT_IOCTL, NULL, 0, &snap, sizeof(snap), &sret, NULL)) {
                    if (!broadcast_sent && snap.IpcrtrOpen) {
                        publish_local_services(gDev, 0xFFFFFFFFu, ipa_started);
                        broadcast_sent = 1;
                    }
                    if (ipa_started && !ipaqmi.InitDriverSent) {
                        for (dm_u32 i = 0; i < snap.ServerCount; i++) {
                            if (snap.Servers[i].Service == QCOM_QMI_SVC_IPA &&
                                snap.Servers[i].Node != QCOM_QRTR_LOCAL_NODE) {
                                maybe_send_ipa_init_driver(gDev, &ipaqmi, ipa_mem_off,
                                                           snap.Servers[i].Node, snap.Servers[i].Port);
                                break;
                            }
                        }
                    }
                }
            }
            QCOM_MODEM_RX_REQ rx_req = { 100u, 0u };
            DWORD got = 0;
            if (!DeviceIoControl(gDev, QCOM_MODEM_QRTR_RX_IOCTL, &rx_req, sizeof(rx_req),
                                 &rx_rep, sizeof(rx_rep), &got, NULL)) {
                DWORD err = GetLastError();
                if (err == ERROR_SEM_TIMEOUT || err == WAIT_TIMEOUT) continue;
                Sleep(50);
                continue;
            }
            QCOM_QRTR_PACKET pkt;
            if (!QcomQrtrUnpack(rx_rep.Data, rx_rep.Bytes, &pkt)) continue;

            if (pkt.Type == QCOM_QRTR_TYPE_HELLO || (!published && pkt.SrcNode != QCOM_QRTR_LOCAL_NODE)) {
                publish_local_services(gDev, pkt.SrcNode, ipa_started);
                published = 1;
                if (pkt.Type == QCOM_QRTR_TYPE_HELLO) continue;
            }
            if (pkt.Type == QCOM_QRTR_TYPE_NEW_SERVER && pkt.Size >= 20u) {
                dm_u32 svc = (dm_u32)pkt.Payload[4] | ((dm_u32)pkt.Payload[5] << 8) |
                             ((dm_u32)pkt.Payload[6] << 16) | ((dm_u32)pkt.Payload[7] << 24);
                dm_u32 node = (dm_u32)pkt.Payload[12] | ((dm_u32)pkt.Payload[13] << 8) |
                              ((dm_u32)pkt.Payload[14] << 16) | ((dm_u32)pkt.Payload[15] << 24);
                dm_u32 port = (dm_u32)pkt.Payload[16] | ((dm_u32)pkt.Payload[17] << 8) |
                              ((dm_u32)pkt.Payload[18] << 16) | ((dm_u32)pkt.Payload[19] << 24);
                if (svc == QCOM_QMI_SVC_IPA && ipa_started && !ipaqmi.InitDriverSent && node != QCOM_QRTR_LOCAL_NODE) {
                    maybe_send_ipa_init_driver(gDev, &ipaqmi, ipa_mem_off, node, port);
                } else if (svc == QCOM_QRTR_SVC_QWESC && node != QCOM_QRTR_LOCAL_NODE) {
                    dm_u32 obj102 = 0;
                    dm_i32 res102 = -1;
                    int ok102 = QcomQteeSvcOpenUid(&qtee_svc, QCOM_QTEE_UID_QWESC_SVC102, &obj102, &res102);

                    if (ok102 && obj102) QcomQteeSvcReleaseObj(&qtee_svc, obj102);
                }
                continue;
            }
            if (pkt.Type != QCOM_QRTR_TYPE_DATA) continue;

            dm_u32 rlen = 0;
            if (pkt.DstPort == QCOM_MODEM_PORT_RMTFS) {
                rlen = QcomRmtfsHandleQmi(&rmtfs, pkt.Payload, pkt.Size, resp_qmi, sizeof(resp_qmi));
            } else if (pkt.DstPort == QCOM_MODEM_PORT_PDMAP) {
                rlen = QcomPdMapHandleQmi(&pdmap, pkt.Payload, pkt.Size, resp_qmi, sizeof(resp_qmi));
            } else if (pkt.DstPort == QCOM_MODEM_PORT_TQFTP) {
                rlen = QcomTqftpServerHandlePacket(&tqftp, &kTqftpOps, &ctx, pkt.SrcNode, pkt.SrcPort,
                                                   pkt.Payload, pkt.Size, resp_qmi, sizeof(resp_qmi));
            } else if (pkt.DstPort == QCOM_MODEM_PORT_IPA) {
                int send_ind = 0;
                rlen = QcomIpaHandleServerQmi(&ipaqmi, pkt.SrcNode, pkt.SrcPort,
                                              pkt.Payload, pkt.Size, resp_qmi, sizeof(resp_qmi), &send_ind);
                if (rlen > 0) {
                    dm_u32 qlen = QcomQrtrPackV1(resp_qrtr, sizeof(resp_qrtr), QCOM_QRTR_TYPE_DATA,
                                                 QCOM_QRTR_LOCAL_NODE, pkt.DstPort,
                                                 pkt.SrcNode, pkt.SrcPort, resp_qmi, rlen);
                    send_qrtr(gDev, resp_qrtr, qlen);
                    rlen = 0u;
                }
                maybe_finish_ipa_handshake(gDev, &ipaqmi, send_ind);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_IPA_CLIENT) {
                dm_u16 qres = 0xFFFFu, qerr = 0xFFFFu;
                int send_ind = 0;
                if (QcomIpaHandleClientResp(&ipaqmi, pkt.Payload, pkt.Size, &qres, &qerr, &send_ind)) {

                    maybe_finish_ipa_handshake(gDev, &ipaqmi, send_ind);
                }
            } else if (pkt.DstPort == QCOM_MODEM_PORT_MINK) {
                rlen = handle_mink_5013(&qtee_svc, &mink_bridge,
                                        pkt.Payload, pkt.Size, resp_qmi, sizeof(resp_qmi));
            } else if (pkt.DstPort == QCOM_MODEM_PORT_QTEELS) {
                handle_qteels_1059(gDev, &qtee_svc, pkt.SrcNode, pkt.SrcPort, pkt.Payload, pkt.Size);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_IMSDCM || pkt.DstPort == QCOM_MODEM_PORT_IMSDCM_SECONDARY) {
                QcomImsDcmSvcDeliverDcm(&ims_dcm, pkt.DstPort, pkt.SrcNode, pkt.SrcPort, pkt.Payload, pkt.Size);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_IMS_WDS || pkt.DstPort == QCOM_MODEM_PORT_IMS_WDS + QCOM_MODEM_SECONDARY_OFFSET) {
                QcomImsDcmSvcDeliverWds(&ims_dcm, pkt.SrcNode, pkt.SrcPort, pkt.Payload, pkt.Size);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_MBIM_CLI + QCOM_MODEM_SECONDARY_OFFSET) {
                QcomMbimBridgeDeliverQrtr(&secondary, pkt.Payload, pkt.Size);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_MBIM_CLI) {
                QcomMbimBridgeDeliverQrtr(&mbim_bridge, pkt.Payload, pkt.Size);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_WMS_CLI + QCOM_MODEM_SECONDARY_OFFSET) {
                QcomMbimBridgeDeliverWms(&secondary, pkt.SrcNode, pkt.SrcPort, pkt.Payload, pkt.Size);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_WMS_CLI) {
                QcomMbimBridgeDeliverWms(&mbim_bridge, pkt.SrcNode, pkt.SrcPort, pkt.Payload, pkt.Size);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_VOICE_CLI + QCOM_MODEM_SECONDARY_OFFSET) {
                QcomMbimBridgeDeliverVoice(&secondary, pkt.Payload, pkt.Size);
            } else if (pkt.DstPort == QCOM_MODEM_PORT_VOICE_CLI) {
                QcomMbimBridgeDeliverVoice(&mbim_bridge, pkt.Payload, pkt.Size);
            }
            if (rlen > 0) {
                dm_u32 qlen = QcomQrtrPackV1(resp_qrtr, sizeof(resp_qrtr), QCOM_QRTR_TYPE_DATA,
                                             QCOM_QRTR_LOCAL_NODE, pkt.DstPort,
                                             pkt.SrcNode, pkt.SrcPort, resp_qmi, rlen);
                send_qrtr(gDev, resp_qrtr, qlen);
            }
        }
        QcomMbimBridgeStop(&mbim_bridge);
        QcomImsDcmSvcStop(&ims_dcm);
        QcomQteeSvcStop(&qtee_svc);
        CloseHandle(gDev);
        gDev = INVALID_HANDLE_VALUE;
    }
    return ERROR_SUCCESS;
failed:
    SetEvent(gStopEvent);
    QcomMbimBridgeStop(&mbim_bridge);
    QcomImsDcmSvcStop(&ims_dcm);
    QcomQteeSvcStop(&qtee_svc);
    if (gDev != INVALID_HANDLE_VALUE) { CloseHandle(gDev); gDev = INVALID_HANDLE_VALUE; }
    return ERROR_NOT_READY;
}

static void WINAPI svc_ctrl_handler(DWORD ctrl) {
    if (ctrl == SERVICE_CONTROL_STOP || ctrl == SERVICE_CONTROL_SHUTDOWN) {
        gSvcStatus.dwCurrentState = SERVICE_STOP_PENDING;
        SetServiceStatus(gSvcStatusHandle, &gSvcStatus);
        if (gStopEvent) SetEvent(gStopEvent);
    }
}

static void WINAPI svc_main(DWORD argc, LPWSTR *argv) {
    (void)argc; (void)argv;
    gSvcStatusHandle = RegisterServiceCtrlHandlerW(L"qcom_modem_service", svc_ctrl_handler);
    if (!gSvcStatusHandle) return;
    gSvcStatus.dwCurrentState = SERVICE_RUNNING;
    gSvcStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    SetServiceStatus(gSvcStatusHandle, &gSvcStatus);
    gSvcStatus.dwWin32ExitCode = run_modem_loop();
    gSvcStatus.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(gSvcStatusHandle, &gSvcStatus);
}

int wmain(void) {
    gStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!gStopEvent) return (int)GetLastError();
    SERVICE_TABLE_ENTRYW table[] = {
        { L"qcom_modem_service", svc_main }, { NULL, NULL }
    };
    DWORD result = StartServiceCtrlDispatcherW(table) ? ERROR_SUCCESS : GetLastError();
    CloseHandle(gStopEvent);
    return (int)result;
}
