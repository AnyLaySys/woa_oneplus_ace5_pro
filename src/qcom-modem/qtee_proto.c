#include "qtee_proto.h"
#include "proto.h"

#ifdef _KERNEL_MODE
#include <ntddk.h>
#define qp_memcpy RtlCopyMemory
#define qp_memset RtlZeroMemory
#define qp_memmove RtlMoveMemory
#else
#include <stddef.h>
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int v, size_t n);
void *memmove(void *dst, const void *src, size_t n);
#define qp_memcpy memcpy
#define qp_memset(p, n) memset((p), 0, (n))
#define qp_memmove memmove
#endif

static dm_u16 rd16_be(const dm_u8 *p) {
    return (dm_u16)(((dm_u16)p[0] << 8) | (dm_u16)p[1]);
}

static dm_u16 rd16_le(const dm_u8 *p) {
    return (dm_u16)((dm_u16)p[0] | ((dm_u16)p[1] << 8));
}
static dm_u32 rd32_le(const dm_u8 *p) {
    return ((dm_u32)p[0]) | ((dm_u32)p[1] << 8) | ((dm_u32)p[2] << 16) | ((dm_u32)p[3] << 24);
}
static dm_u64 rd64_le(const dm_u8 *p) {
    return (dm_u64)rd32_le(p) | ((dm_u64)rd32_le(p + 4) << 32);
}
static void wr16_le(dm_u8 *p, dm_u16 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
}
static void wr32_le(dm_u8 *p, dm_u32 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
    p[2] = (dm_u8)((v >> 16) & 0xFFu);
    p[3] = (dm_u8)((v >> 24) & 0xFFu);
}
static void wr64_le(dm_u8 *p, dm_u64 v) {
    wr32_le(p, (dm_u32)(v & 0xFFFFFFFFu));
    wr32_le(p + 4, (dm_u32)(v >> 32));
}

static dm_u32 qp_strnlen(const char *s, dm_u32 max_len) {
    dm_u32 n = 0;
    while (n < max_len && s[n] != '\0') n++;
    return n;
}

static int qp_streq(const char *a, const char *b) {
    while (*a && *b) {
        if (*a != *b) return 0;
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int qp_contains(const char *hay, dm_u32 hay_len, const char *needle) {
    dm_u32 nlen = qp_strnlen(needle, 64u);
    if (nlen == 0 || nlen > hay_len) return 0;
    for (dm_u32 i = 0; i + nlen <= hay_len; i++) {
        dm_u32 j = 0;
        while (j < nlen && hay[i + j] == needle[j]) j++;
        if (j == nlen) return 1;
    }
    return 0;
}

int QcomRpmbFrameIsReadOnly(const dm_u8 *frame512) {
    if (!frame512) return 0;
    dm_u16 req_type = rd16_be(frame512 + 510u);
    return (req_type == QCOM_RPMB_REQ_READ_WR_COUNTER ||
            req_type == QCOM_RPMB_REQ_AUTH_READ ||
            req_type == QCOM_RPMB_REQ_READ_RESULT) ? 1 : 0;
}

int QcomRpmbDispatch(
    dm_u8 *buf,
    dm_u32 buf_len,
    const QCOM_RPMB_INFO *info,
    QCOM_RPMB_IO_FN io_fn,
    void *io_ctx,
    QCOM_RPMB_STATS *stats)
{
    if (!buf || buf_len < 20040u || !info) {
        if (stats) stats->Errors++;
        return -1;
    }

    dm_u32 cmd_id = rd32_le(buf + 0u);
    if (cmd_id == QCOM_RPMB_CMD_INIT) {
        dm_u32 version = rd32_le(buf + 4u);
        if (stats) stats->InitCalls++;
        if (version == 1u) {
            qp_memset(buf, 20u);
            wr32_le(buf + 0u, cmd_id);
            wr32_le(buf + 4u, 1u);
            wr32_le(buf + 8u, 0u);
            wr32_le(buf + 12u, info->NumSectors);
            wr32_le(buf + 16u, info->RelWrCount);
        } else if (version >= 2u) {
            qp_memset(buf, 40u);
            wr32_le(buf + 0u, cmd_id);
            wr32_le(buf + 4u, 2u);
            wr32_le(buf + 8u, 0u);
            wr32_le(buf + 12u, info->NumSectors);
            wr32_le(buf + 16u, info->RelWrCount);
            wr32_le(buf + 20u, info->DevType);
        } else {
            qp_memset(buf, 20u);
            wr32_le(buf + 0u, cmd_id);
            wr32_le(buf + 4u, 1u);
            wr32_le(buf + 8u, (dm_u32)-1);
        }
        return 0;
    }

    if (cmd_id == QCOM_RPMB_CMD_WRITE) {
         
        dm_u32 version = rd32_le(buf + 16u);
        if (stats) stats->RejectedWrites++;
        wr32_le(buf + 0u, cmd_id);
        wr32_le(buf + 4u, (dm_u32)-1);  
        wr32_le(buf + 8u, 0u);          
        wr32_le(buf + 12u, 20u);        
        wr32_le(buf + 16u, version);
        return 0;
    }

    if (cmd_id == QCOM_RPMB_CMD_PARTITION) {
        wr32_le(buf + 0u, cmd_id);
        wr32_le(buf + 4u, (dm_u32)-1);  
        wr32_le(buf + 8u, 0u);          
        wr32_le(buf + 12u, 16u);        
        return 0;
    }

    if (cmd_id == QCOM_RPMB_CMD_READ) {
        dm_u32 num_sectors = rd32_le(buf + 4u);
        dm_u32 req_buff_len = rd32_le(buf + 8u);
        dm_u32 req_buff_offset = rd32_le(buf + 12u);
        dm_u32 version = rd32_le(buf + 16u);
        (void)req_buff_len;

        if (stats) stats->ReadCalls++;

        dm_u32 rel = info->RelWrCount ? info->RelWrCount : 32u;
        dm_u32 max_resp_frames = (buf_len - 20u) / QCOM_RPMB_FRAME_SIZE;
        if (!io_fn || num_sectors == 0 || num_sectors > max_resp_frames) {
            if (stats) stats->Errors++;
            wr32_le(buf + 0u, cmd_id);
            wr32_le(buf + 4u, (dm_u32)-1);
            wr32_le(buf + 8u, 0u);
            wr32_le(buf + 12u, 20u);
            wr32_le(buf + 16u, version);
            return 0;
        }

        dm_u32 num_trans = (num_sectors + rel - 1u) / rel;
        if (num_trans == 0 || num_trans > 8u ||
            req_buff_offset > buf_len ||
            num_trans * QCOM_RPMB_FRAME_SIZE > buf_len - req_buff_offset) {
            if (stats) stats->Errors++;
            wr32_le(buf + 0u, cmd_id);
            wr32_le(buf + 4u, (dm_u32)-1);
            wr32_le(buf + 8u, 0u);
            wr32_le(buf + 12u, 20u);
            wr32_le(buf + 16u, version);
            return 0;
        }

        dm_u8 req_copy[8u * QCOM_RPMB_FRAME_SIZE];
        qp_memcpy(req_copy, buf + req_buff_offset, num_trans * QCOM_RPMB_FRAME_SIZE);
        for (dm_u32 t = 0; t < num_trans; t++) {
            if (!QcomRpmbFrameIsReadOnly(req_copy + t * QCOM_RPMB_FRAME_SIZE)) {
                if (stats) stats->RejectedWrites++;
                wr32_le(buf + 0u, cmd_id);
                wr32_le(buf + 4u, (dm_u32)-1);
                wr32_le(buf + 8u, 0u);
                wr32_le(buf + 12u, 20u);
                wr32_le(buf + 16u, version);
                return 0;
            }
        }

        dm_u32 rem = num_sectors;
        dm_u32 out_off = 20u;
        int io_rc = 0;
        for (dm_u32 t = 0; t < num_trans; t++) {
            dm_u32 chunk = (rem > rel) ? rel : rem;
            io_rc = io_fn(io_ctx, req_copy + t * QCOM_RPMB_FRAME_SIZE, buf + out_off, chunk);
            if (io_rc != 0) break;
            out_off += chunk * QCOM_RPMB_FRAME_SIZE;
            rem -= chunk;
        }

        if (io_rc != 0) {
            if (stats) stats->Errors++;
            wr32_le(buf + 0u, cmd_id);
            wr32_le(buf + 4u, (dm_u32)-1);
            wr32_le(buf + 8u, 0u);
            wr32_le(buf + 12u, 20u);
            wr32_le(buf + 16u, version);
        } else {
            if (stats) stats->ReadFrames += num_sectors;
            wr32_le(buf + 0u, cmd_id);
            wr32_le(buf + 4u, 0u);
            wr32_le(buf + 8u, num_sectors * QCOM_RPMB_FRAME_SIZE);
            wr32_le(buf + 12u, 20u);
            wr32_le(buf + 16u, version);
        }
        return 0;
    }

    if (stats) stats->Errors++;
    return -1;
}

#define TZ_CM_MAX_NAME_LEN      256u
#define TZ_CM_MAX_DATA_LEN      20000u
#define TZ_GPFS_FILE_SIZE       (500u * 1024u)

#define TZ_FS_CMD_OPEN          0x202u
#define TZ_FS_CMD_OPENAT        0x203u
#define TZ_FS_CMD_UNLINKAT      0x204u
#define TZ_FS_CMD_FCNTL         0x205u
#define TZ_FS_CMD_CREAT         0x206u
#define TZ_FS_CMD_READ          0x207u
#define TZ_FS_CMD_WRITE         0x208u
#define TZ_FS_CMD_CLOSE         0x209u
#define TZ_FS_CMD_LSEEK         0x20Au
#define TZ_FS_CMD_LINK          0x20Bu
#define TZ_FS_CMD_UNLINK        0x20Cu
#define TZ_FS_CMD_RMDIR         0x20Du
#define TZ_FS_CMD_FSTAT         0x20Eu
#define TZ_FS_CMD_LSTAT         0x20Fu
#define TZ_FS_CMD_MKDIR         0x210u
#define TZ_FS_CMD_TESTDIR       0x211u
#define TZ_FS_CMD_TELLDIR       0x212u
#define TZ_FS_CMD_REMOVE        0x213u
#define TZ_FS_CMD_CHOWN_CHMOD   0x214u
#define TZ_FS_CMD_SYNC          0x216u
#define TZ_FS_CMD_RENAME        0x217u
#define TZ_FS_CMD_PAR_FR_SIZE   0x218u
#define TZ_FS_CMD_DIR_OPEN      0x219u
#define TZ_FS_CMD_DIR_READ      0x21Au
#define TZ_FS_CMD_DIR_CLOSE     0x21Bu
#define TZ_FS_CMD_GET_ERRNO     0x21Cu

#define TZ_GPFS_CMD_DATA_READ       0x04u
#define TZ_GPFS_CMD_DATA_WRITE      0x05u
#define TZ_GPFS_CMD_DATA_REMOVE     0x06u
#define TZ_GPFS_CMD_DATA_RENAME     0x07u
#define TZ_GPFS_CMD_PERSIST_READ    0x08u
#define TZ_GPFS_CMD_PERSIST_WRITE   0x09u
#define TZ_GPFS_CMD_PERSIST_REMOVE  0x0Au
#define TZ_GPFS_CMD_PERSIST_RENAME  0x0Bu
#define TZ_GPFS_CMD_VERSION         0x0Cu

#define LINUX_ENOENT            2
#define LINUX_EBADF             9
#define LINUX_EINVAL            22
#define LINUX_EMFILE            24
#define LINUX_EROFS             30
#define LINUX_O_CREAT           0x40
#define LINUX_O_TRUNC           0x200

void QcomMemfsInit(QCOM_MEMFS *fs) {
    qp_memset(fs, sizeof(*fs));
}

int QcomMemfsAddFile(QCOM_MEMFS *fs, const char *name, const dm_u8 *data, dm_u32 size) {
    if (!fs || !name || fs->FileCount >= QCOM_MEMFS_MAX_FILES) return -1;
    dm_u32 nlen = qp_strnlen(name, QCOM_MEMFS_NAME_MAX - 1u);
    if (nlen == 0) return -1;
    QCOM_MEMFS_FILE *f = &fs->Files[fs->FileCount++];
    qp_memset(f->Name, sizeof(f->Name));
    qp_memcpy(f->Name, name, nlen);
    f->Data = data;
    f->Size = size;
    return 0;
}

static int path_is_safe(const char *p, dm_u32 len) {
    if (len == 0 || len >= TZ_CM_MAX_NAME_LEN) return 0;
    if (qp_contains(p, len, "..")) return 0;
    return 1;
}

int QcomMemfsFindFile(const QCOM_MEMFS *fs, const char *raw_path) {
    if (!fs || !raw_path) return -1;
    dm_u32 len = qp_strnlen(raw_path, TZ_CM_MAX_NAME_LEN);
    if (!path_is_safe(raw_path, len)) return -1;

    while (len > 0 && (raw_path[len - 1u] == '/' || raw_path[len - 1u] == '\\')) len--;
    if (len == 0) return -1;

    dm_u32 base_off = len;
    while (base_off > 0 && raw_path[base_off - 1u] != '/' && raw_path[base_off - 1u] != '\\') {
        base_off--;
    }
    char base[QCOM_MEMFS_NAME_MAX];
    dm_u32 blen = len - base_off;
    if (blen == 0 || blen >= sizeof(base)) return -1;
    qp_memset(base, sizeof(base));
    qp_memcpy(base, raw_path + base_off, blen);

    for (dm_u32 i = 0; i < fs->FileCount; i++) {
        if (qp_streq(fs->Files[i].Name, base)) {
            return (int)i;
        }
    }
    return -1;
}

int QcomMemfsIsDirPath(const char *raw_path) {
    if (!raw_path) return 0;
    dm_u32 len = qp_strnlen(raw_path, TZ_CM_MAX_NAME_LEN);
    if (!path_is_safe(raw_path, len)) return 0;
    while (len > 0 && (raw_path[len - 1u] == '/' || raw_path[len - 1u] == '\\')) len--;
    if (len == 0) return 1;  
    dm_u32 base_off = len;
    while (base_off > 0 && raw_path[base_off - 1u] != '/' && raw_path[base_off - 1u] != '\\') {
        base_off--;
    }
    char base[64];
    dm_u32 blen = len - base_off;
    if (blen == 0 || blen >= sizeof(base)) return 0;
    qp_memset(base, sizeof(base));
    qp_memcpy(base, raw_path + base_off, blen);
    return (qp_streq(base, "licenses") ||
            qp_streq(base, "pfm") ||
            qp_streq(base, "data") ||
            qp_streq(base, "persist") ||
            qp_streq(base, "qwes")) ? 1 : 0;
}

static void fill_tz_stat(dm_u8 *dst, dm_u32 size, dm_u32 mode, dm_u64 ino) {
     
    qp_memset(dst, 104u);
    wr64_le(dst + 0u, 1u);                          
    wr32_le(dst + 12u, (dm_u32)ino);                
    wr32_le(dst + 16u, mode);                       
    wr32_le(dst + 20u, 1u);                         
    wr64_le(dst + 44u, (dm_u64)size);               
    wr32_le(dst + 52u, 4096u);                      
    wr64_le(dst + 56u, ((dm_u64)size + 511u) / 512u);  
    wr64_le(dst + 96u, ino);                        
}

int QcomFsDispatch(QCOM_MEMFS *fs, dm_u8 *buf, dm_u32 buf_len) {
    if (!fs || !buf || buf_len < 20040u) return -1;
    dm_u32 cmd = rd32_le(buf + 0u);
    fs->FsCalls++;

    switch (cmd) {
    case TZ_FS_CMD_OPEN:
    case TZ_FS_CMD_OPENAT: {
        const char *path = (const char *)(buf + (cmd == TZ_FS_CMD_OPEN ? 4u : 8u));
        dm_u32 flags = rd32_le(buf + (cmd == TZ_FS_CMD_OPEN ? (4u + TZ_CM_MAX_NAME_LEN) : (8u + TZ_CM_MAX_NAME_LEN)));
        int idx = QcomMemfsFindFile(fs, path);
        if (idx < 0) {
            fs->LastErrno = (flags & LINUX_O_CREAT) ? LINUX_EROFS : LINUX_ENOENT;
            if (flags & LINUX_O_CREAT) fs->RejectedWrites++;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u, (dm_u32)-1);
            return 0;
        }
        if (flags & LINUX_O_TRUNC) {
            fs->LastErrno = LINUX_EROFS;
            fs->RejectedWrites++;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u, (dm_u32)-1);
            return 0;
        }
        int fd = -1;
        for (dm_u32 i = 0; i < QCOM_MEMFS_MAX_FDS; i++) {
            if (!fs->Fds[i].Used) {
                fs->Fds[i].Used = 1u;
                fs->Fds[i].FileIdx = (dm_u32)idx;
                fs->Fds[i].Pos = 0u;
                fd = (int)(i + 10u);
                break;
            }
        }
        if (fd < 0) {
            fs->LastErrno = LINUX_EMFILE;
        } else {
            fs->LastErrno = 0;
        }
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, (dm_u32)fd);
        return 0;
    }

    case TZ_FS_CMD_READ: {
        dm_i32 fd = (dm_i32)rd32_le(buf + 4u);
        dm_u32 count = rd32_le(buf + 8u);
        if (fd < 10 || fd >= (dm_i32)(10u + QCOM_MEMFS_MAX_FDS) || !fs->Fds[fd - 10].Used) {
            fs->LastErrno = LINUX_EBADF;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u + TZ_CM_MAX_DATA_LEN, (dm_u32)-1);
            return 0;
        }
        QCOM_MEMFS_FD *h = &fs->Fds[fd - 10];
        const QCOM_MEMFS_FILE *f = &fs->Files[h->FileIdx];
        if (count > TZ_CM_MAX_DATA_LEN) count = TZ_CM_MAX_DATA_LEN;
        dm_u32 avail = (h->Pos < f->Size) ? (f->Size - h->Pos) : 0u;
        dm_u32 n = (count < avail) ? count : avail;
        if (n > 0) {
            qp_memcpy(buf + 4u, f->Data + h->Pos, n);
            h->Pos += n;
            fs->ReadBytes += n;
        }
        fs->LastErrno = 0;
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u + TZ_CM_MAX_DATA_LEN, n);
        return 0;
    }

    case TZ_FS_CMD_CLOSE: {
        dm_i32 fd = (dm_i32)rd32_le(buf + 4u);
        if (fd >= 10 && fd < (dm_i32)(10u + QCOM_MEMFS_MAX_FDS) && fs->Fds[fd - 10].Used) {
            fs->Fds[fd - 10].Used = 0u;
            fs->LastErrno = 0;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u, 0u);
        } else {
            fs->LastErrno = LINUX_EBADF;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u, (dm_u32)-1);
        }
        return 0;
    }

    case TZ_FS_CMD_LSEEK: {
        dm_i32 fd = (dm_i32)rd32_le(buf + 4u);
        dm_i32 off = (dm_i32)rd32_le(buf + 8u);
        dm_i32 whence = (dm_i32)rd32_le(buf + 12u);
        if (fd < 10 || fd >= (dm_i32)(10u + QCOM_MEMFS_MAX_FDS) || !fs->Fds[fd - 10].Used) {
            fs->LastErrno = LINUX_EBADF;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u, (dm_u32)-1);
            return 0;
        }
        QCOM_MEMFS_FD *h = &fs->Fds[fd - 10];
        dm_i64 base = 0;
        if (whence == 0) base = 0;
        else if (whence == 1) base = (dm_i64)h->Pos;
        else if (whence == 2) base = (dm_i64)fs->Files[h->FileIdx].Size;
        else {
            fs->LastErrno = LINUX_EINVAL;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u, (dm_u32)-1);
            return 0;
        }
        dm_i64 np = base + (dm_i64)off;
        if (np < 0) {
            fs->LastErrno = LINUX_EINVAL;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u, (dm_u32)-1);
            return 0;
        }
        h->Pos = (dm_u32)np;
        fs->LastErrno = 0;
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, h->Pos);
        return 0;
    }

    case TZ_FS_CMD_FSTAT: {
        dm_i32 fd = (dm_i32)rd32_le(buf + 4u);
        if (fd < 10 || fd >= (dm_i32)(10u + QCOM_MEMFS_MAX_FDS) || !fs->Fds[fd - 10].Used) {
            fs->LastErrno = LINUX_EBADF;
            wr32_le(buf + 0u, cmd);
            wr32_le(buf + 4u + 104u, (dm_u32)-1);
            return 0;
        }
        const QCOM_MEMFS_FILE *f = &fs->Files[fs->Fds[fd - 10].FileIdx];
        wr32_le(buf + 0u, cmd);
        fill_tz_stat(buf + 4u, f->Size, 0100644u, (dm_u64)(fs->Fds[fd - 10].FileIdx + 100u));
        wr32_le(buf + 4u + 104u, 0u);
        fs->LastErrno = 0;
        return 0;
    }

    case TZ_FS_CMD_LSTAT: {
        char path[TZ_CM_MAX_NAME_LEN];
        qp_memcpy(path, buf + 4u, TZ_CM_MAX_NAME_LEN);
        path[TZ_CM_MAX_NAME_LEN - 1u] = '\0';
        int idx = QcomMemfsFindFile(fs, path);
        wr32_le(buf + 0u, cmd);
        if (idx >= 0) {
            fill_tz_stat(buf + 4u, fs->Files[idx].Size, 0100644u, (dm_u64)(idx + 100));
            wr32_le(buf + 4u + 104u, 0u);
            fs->LastErrno = 0;
        } else if (QcomMemfsIsDirPath(path)) {
            fill_tz_stat(buf + 4u, 4096u, 0040755u, 10u);
            wr32_le(buf + 4u + 104u, 0u);
            fs->LastErrno = 0;
        } else {
            qp_memset(buf + 4u, 104u);
            wr32_le(buf + 4u + 104u, (dm_u32)-1);
            fs->LastErrno = LINUX_ENOENT;
        }
        return 0;
    }

    case TZ_FS_CMD_TESTDIR: {
        char path[TZ_CM_MAX_NAME_LEN];
        qp_memcpy(path, buf + 4u, TZ_CM_MAX_NAME_LEN);
        path[TZ_CM_MAX_NAME_LEN - 1u] = '\0';
        wr32_le(buf + 0u, cmd);
        if (QcomMemfsIsDirPath(path)) {
            wr32_le(buf + 4u, 0u);
            fs->LastErrno = 0;
        } else {
            wr32_le(buf + 4u, (dm_u32)-1);
            fs->LastErrno = LINUX_ENOENT;
        }
        return 0;
    }

    case TZ_FS_CMD_DIR_OPEN: {
        char path[TZ_CM_MAX_NAME_LEN];
        qp_memcpy(path, buf + 4u, TZ_CM_MAX_NAME_LEN);
        path[TZ_CM_MAX_NAME_LEN - 1u] = '\0';
        wr32_le(buf + 0u, cmd);
        if (!QcomMemfsIsDirPath(path)) {
            wr64_le(buf + 4u, 0u);
            wr32_le(buf + 12u, (dm_u32)-1);
            fs->LastErrno = LINUX_ENOENT;
            return 0;
        }
        dm_u64 handle = 0;
        for (dm_u32 i = 0; i < QCOM_MEMFS_MAX_DIRS; i++) {
            if (!fs->Dirs[i].Used) {
                fs->Dirs[i].Used = 1u;
                fs->Dirs[i].NextIdx = 0u;
                handle = (dm_u64)(i + 1u);
                break;
            }
        }
        if (!handle) {
            wr64_le(buf + 4u, 0u);
            wr32_le(buf + 12u, (dm_u32)-1);
            fs->LastErrno = LINUX_EMFILE;
        } else {
            wr64_le(buf + 4u, handle);
            wr32_le(buf + 12u, 0u);
            fs->LastErrno = 0;
        }
        return 0;
    }

    case TZ_FS_CMD_DIR_READ: {
        dm_u64 handle = rd64_le(buf + 4u);
         
        wr32_le(buf + 0u, cmd);
        qp_memset(buf + 4u, 275u);
        if (handle == 0 || handle > QCOM_MEMFS_MAX_DIRS || !fs->Dirs[handle - 1u].Used) {
            wr32_le(buf + 4u + 275u, (dm_u32)-1);
            fs->LastErrno = LINUX_EBADF;
            return 0;
        }
        QCOM_MEMFS_DIR *d = &fs->Dirs[handle - 1u];
        if (d->NextIdx >= fs->FileCount) {
            wr32_le(buf + 4u + 275u, (dm_u32)-1);  
            fs->LastErrno = 0;
            return 0;
        }
        dm_u32 idx = d->NextIdx++;
        wr64_le(buf + 4u + 0u, (dm_u64)(idx + 100u));  
        wr64_le(buf + 4u + 8u, (dm_u64)(idx + 1u));    
        wr16_le(buf + 4u + 16u, 275u);                 
        buf[4u + 18u] = 8u;                            
        dm_u32 nlen = qp_strnlen(fs->Files[idx].Name, QCOM_MEMFS_NAME_MAX - 1u);
        qp_memcpy(buf + 4u + 19u, fs->Files[idx].Name, nlen);
        wr32_le(buf + 4u + 275u, 0u);
        fs->LastErrno = 0;
        return 0;
    }

    case TZ_FS_CMD_DIR_CLOSE: {
        dm_u64 handle = rd64_le(buf + 4u);
        wr32_le(buf + 0u, cmd);
        if (handle >= 1u && handle <= QCOM_MEMFS_MAX_DIRS && fs->Dirs[handle - 1u].Used) {
            fs->Dirs[handle - 1u].Used = 0u;
            wr32_le(buf + 4u, 0u);
            fs->LastErrno = 0;
        } else {
            wr32_le(buf + 4u, (dm_u32)-1);
            fs->LastErrno = LINUX_EBADF;
        }
        return 0;
    }

    case TZ_FS_CMD_SYNC:
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, 0u);
        fs->LastErrno = 0;
        return 0;

    case TZ_FS_CMD_PAR_FR_SIZE:
        wr32_le(buf + 0u, cmd);
        wr64_le(buf + 4u, 64ULL * 1024ULL * 1024ULL);
        wr32_le(buf + 12u, 0u);
        fs->LastErrno = 0;
        return 0;

    case TZ_FS_CMD_GET_ERRNO:
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, (dm_u32)fs->LastErrno);
        return 0;

    case TZ_FS_CMD_WRITE:
    case TZ_FS_CMD_CREAT:
    case TZ_FS_CMD_LINK:
    case TZ_FS_CMD_UNLINK:
    case TZ_FS_CMD_UNLINKAT:
    case TZ_FS_CMD_RMDIR:
    case TZ_FS_CMD_MKDIR:
    case TZ_FS_CMD_REMOVE:
    case TZ_FS_CMD_RENAME:
    case TZ_FS_CMD_CHOWN_CHMOD:
        fs->RejectedWrites++;
        fs->LastErrno = LINUX_EROFS;
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, (dm_u32)-1);
        return 0;

    default:
        fs->LastErrno = LINUX_EINVAL;
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, (dm_u32)-1);
        return 0;
    }
}

int QcomGpfsDispatch(QCOM_MEMFS *fs, dm_u8 *buf, dm_u32 buf_len) {
    if (!fs || !buf || buf_len < QCOM_QTEE_SHM_SIZE_GPFS) return -1;
    dm_u32 cmd = rd32_le(buf + 0u);
    fs->GpfsCalls++;

    switch (cmd) {
    case TZ_GPFS_CMD_VERSION:
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, 2u);  
        wr32_le(buf + 8u, 0u);  
        return 0;

    case TZ_GPFS_CMD_DATA_READ:
    case TZ_GPFS_CMD_PERSIST_READ: {
        char path[TZ_CM_MAX_NAME_LEN];
        qp_memcpy(path, buf + 4u, TZ_CM_MAX_NAME_LEN);
        path[TZ_CM_MAX_NAME_LEN - 1u] = '\0';
        dm_i32 offset = (dm_i32)rd32_le(buf + 4u + TZ_CM_MAX_NAME_LEN);
        dm_u32 count = rd32_le(buf + 8u + TZ_CM_MAX_NAME_LEN);

        int idx = QcomMemfsFindFile(fs, path);
        wr32_le(buf + 0u, cmd);
        if (idx < 0) {
            wr32_le(buf + 4u, (dm_u32)LINUX_ENOENT);
            wr32_le(buf + 8u, 0u);
            return 0;
        }
        const QCOM_MEMFS_FILE *f = &fs->Files[idx];
        if (offset < 0 || (dm_u32)offset > f->Size) {
            wr32_le(buf + 4u, (dm_u32)LINUX_EINVAL);
            wr32_le(buf + 8u, 0u);
            return 0;
        }
        if (count > TZ_GPFS_FILE_SIZE) count = TZ_GPFS_FILE_SIZE;
        dm_u32 avail = f->Size - (dm_u32)offset;
        dm_u32 n = (count < avail) ? count : avail;
        if (n > 0) {
            qp_memcpy(buf + 12u, f->Data + (dm_u32)offset, n);
            fs->ReadBytes += n;
        }
        wr32_le(buf + 4u, 0u);  
        wr32_le(buf + 8u, n);   
        return 0;
    }

    case TZ_GPFS_CMD_DATA_WRITE:
    case TZ_GPFS_CMD_PERSIST_WRITE:
        fs->RejectedWrites++;
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, (dm_u32)LINUX_EROFS);
        wr32_le(buf + 8u, 0u);
        return 0;

    case TZ_GPFS_CMD_DATA_REMOVE:
    case TZ_GPFS_CMD_PERSIST_REMOVE:
    case TZ_GPFS_CMD_DATA_RENAME:
    case TZ_GPFS_CMD_PERSIST_RENAME:
        fs->RejectedWrites++;
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, (dm_u32)LINUX_EROFS);
        return 0;

    default:
        wr32_le(buf + 0u, cmd);
        wr32_le(buf + 4u, (dm_u32)-1);
        return 0;
    }
}

static dm_u32 align8(dm_u32 v) {
    return (v + 7u) & ~7u;
}

int QcomLxcomParseReq(const dm_u8 *pkt, dm_u32 len, QCOM_LXCOM_REQ *out) {
    if (!pkt || !out || len < 12u) return 0;
    qp_memset(out, sizeof(*out));
    out->Size = rd32_le(pkt + 0u);
    out->Type = rd32_le(pkt + 4u);
    out->InvokeId = rd32_le(pkt + 8u);
    if (out->Type != QCOM_LXCOM_REQUEST) return 1;
    if (len < 24u) return 0;

    out->Handle = (dm_i32)rd32_le(pkt + 12u);
    out->Op = (dm_i32)rd32_le(pkt + 16u);
    out->Counts = (dm_i32)rd32_le(pkt + 20u);

    dm_u32 k = (dm_u32)out->Counts;
    out->NumIb = k & 0xFu;
    out->NumOb = (k >> 4) & 0xFu;
    out->NumIo = (k >> 8) & 0xFu;
    out->NumOo = (k >> 12) & 0xFu;
    dm_u32 num_in = out->NumIb + out->NumOb + out->NumIo;
    dm_u32 hdr_end = 24u + num_in * 4u;
    if (hdr_end > len) return 0;

    dm_u32 data_off = align8(hdr_end);
    if (out->NumIb >= 1u) {
        dm_u32 sz0 = rd32_le(pkt + 24u);
        if (data_off + sz0 <= len) {
            out->Ib0 = pkt + data_off;
            out->Ib0Len = sz0;
        }
    }
    if (out->NumOb >= 1u) {
        out->Ob0Max = rd32_le(pkt + 24u + out->NumIb * 4u);
    }
    return 1;
}

dm_u32 QcomLxcomBuildErr(dm_u8 *out, dm_u32 cap, dm_u32 invoke_id, dm_i32 err) {
    if (!out || cap < 16u) return 0;
    wr32_le(out + 0u, 16u);
    wr32_le(out + 4u, QCOM_LXCOM_ERROR);
    wr32_le(out + 8u, invoke_id);
    wr32_le(out + 12u, (dm_u32)err);
    return 16u;
}

dm_u32 QcomLxcomBuildSuccObj(dm_u8 *out, dm_u32 cap, dm_u32 invoke_id, dm_u16 obj_flags, dm_u16 obj_handle) {
    if (!out || cap < 16u) return 0;
    wr32_le(out + 0u, 16u);
    wr32_le(out + 4u, QCOM_LXCOM_SUCCESS);
    wr32_le(out + 8u, invoke_id);
    wr16_le(out + 12u, obj_flags);
    wr16_le(out + 14u, obj_handle);
    return 16u;
}

dm_u32 QcomLxcomBuildSuccBuf(dm_u8 *out, dm_u32 cap, dm_u32 invoke_id, const dm_u8 *buf, dm_u32 len) {
    dm_u32 total = 16u + align8(len);
    if (!out || cap < total) return 0;
    qp_memset(out, total);
    wr32_le(out + 0u, total);
    wr32_le(out + 4u, QCOM_LXCOM_SUCCESS);
    wr32_le(out + 8u, invoke_id);
    wr32_le(out + 12u, len);
    if (len > 0 && buf) {
        qp_memcpy(out + 16u, buf, len);
    }
    return total;
}

int QcomQteelsParseReq(const dm_u8 *qmi_pkt, dm_u32 qmi_len, QCOM_QTEELS_REQ *out) {
    if (!qmi_pkt || !out) return 0;
    QCOM_QMI_MSG q;
    if (!QcomQmiDecode(qmi_pkt, qmi_len, &q)) return 0;

    qp_memset(out, sizeof(*out));
    out->QmiTxn = q.TxnId;
    out->MsgId = q.MsgId;
    out->Secure = 1u;  

    const dm_u8 *best_blob = NULL;
    dm_u32 best_len = 0;
    dm_u8 best_tag = 0;

    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x01u && tlv.Len == 4u) {
            out->Field0 = rd32_le(tlv.Val);
        } else if (tlv.Type == 0x02u && tlv.Len == 2u) {
            out->Transaction = rd16_le(tlv.Val);
            out->HasTransaction = 1u;
        } else if (tlv.Type == 0x03u && tlv.Len == 1u) {
            out->Secure = tlv.Val[0];
            out->HasSecure = 1u;
        } else if (tlv.Type == 0x04u) {
            best_blob = tlv.Val;
            best_len = tlv.Len;
            best_tag = tlv.Type;
        } else if (best_tag != 0x04u && tlv.Len > best_len) {
            best_blob = tlv.Val;
            best_len = tlv.Len;
            best_tag = tlv.Type;
        }
    }

    if (best_blob && best_len > 0) {
        out->BlobTag = best_tag;
        if (best_len >= 2u) {
            dm_u16 cnt = rd16_le(best_blob);
            if ((dm_u32)cnt + 2u == best_len) {
                out->Payload = best_blob + 2u;
                out->PayloadLen = cnt;
                return 1;
            }
        }
        out->Payload = best_blob;
        out->PayloadLen = best_len;
    }
    return 1;
}

dm_u32 QcomQteelsBuildInd(
    dm_u8 *out,
    dm_u32 cap,
    dm_u16 qmi_txn,
    dm_u16 msg_id,
    dm_u32 status,
    dm_u16 transaction,
    dm_u8 secure,
    const dm_u8 *payload,
    dm_u32 payload_len)
{
    if (!out || payload_len > QCOM_QTEELS_MAX_PAYLOAD) return 0;
    dm_u32 pos = QcomQmiBegin(out, cap, QCOM_QMI_INDICATION, qmi_txn, msg_id);
    if (!pos) return 0;

    dm_u8 st_le[4], tx_le[2];
    wr32_le(st_le, status);
    wr16_le(tx_le, transaction);

    pos = QcomQmiAddTlv(out, cap, pos, 0x01u, st_le, 4u);
    pos = QcomQmiAddTlv(out, cap, pos, 0x02u, tx_le, 2u);
    pos = QcomQmiAddTlv(out, cap, pos, 0x03u, &secure, 1u);
    if (!pos) return 0;

    if (payload && payload_len > 0) {
        dm_u32 tlv_len = 2u + payload_len;
        if (pos + 3u + tlv_len > cap) return 0;
        out[pos + 0u] = 0x04u;
        wr16_le(out + pos + 1u, (dm_u16)tlv_len);
        wr16_le(out + pos + 3u, (dm_u16)payload_len);
        qp_memcpy(out + pos + 5u, payload, payload_len);
        pos += 3u + tlv_len;
    }

    QcomQmiFinish(out, pos);
    return pos;
}
