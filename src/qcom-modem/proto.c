#include "proto.h"
#include <string.h>

static dm_u16 rd16(const dm_u8 *p) {
    return (dm_u16)((dm_u16)p[0] | ((dm_u16)p[1] << 8));
}
static dm_u32 rd32(const dm_u8 *p) {
    return (dm_u32)p[0] | ((dm_u32)p[1] << 8) | ((dm_u32)p[2] << 16) | ((dm_u32)p[3] << 24);
}
static void wr16(dm_u8 *p, dm_u16 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
}
static void wr32(dm_u8 *p, dm_u32 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
    p[2] = (dm_u8)((v >> 16) & 0xFFu);
    p[3] = (dm_u8)((v >> 24) & 0xFFu);
}
static void wr64(dm_u8 *p, dm_u64 v) {
    wr32(p, (dm_u32)(v & 0xFFFFFFFFu));
    wr32(p + 4, (dm_u32)(v >> 32));
}
static dm_u16 rd16be(const dm_u8 *p) {
    return (dm_u16)(((dm_u16)p[0] << 8) | (dm_u16)p[1]);
}
static void wr16be(dm_u8 *p, dm_u16 v) {
    p[0] = (dm_u8)((v >> 8) & 0xFFu);
    p[1] = (dm_u8)(v & 0xFFu);
}

static size_t p_strnlen(const char *s, size_t cap) {
    size_t n = 0;
    while (n < cap && s[n] != '\0') n++;
    return n;
}

static int p_streq_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static int parse_u32_dec(const char *s, dm_u32 *out) {
    if (!s || !s[0]) return 0;
    dm_u64 acc = 0;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        acc = acc * 10u + (dm_u64)(s[i] - '0');
        if (acc > 0xFFFFFFFFULL) return 0;
    }
    *out = (dm_u32)acc;
    return 1;
}

static dm_u32 fmt_u32_dec(char *buf, dm_u32 cap, dm_u32 v) {
    char tmp[16];
    dm_u32 n = 0;
    if (v == 0) tmp[n++] = '0';
    else {
        while (v > 0 && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    if (n + 1u > cap) return 0;
    for (dm_u32 i = 0; i < n; i++) buf[i] = tmp[n - 1u - i];
    buf[n] = '\0';
    return n;
}

dm_u32 QcomQrtrPackV1(dm_u8 *out, dm_u32 cap, dm_u32 type, dm_u32 src_node, dm_u32 src_port,
                      dm_u32 dst_node, dm_u32 dst_port, const dm_u8 *payload, dm_u32 payload_len) {
    if (!out || cap < 32u || payload_len > cap - 32u) return 0;
    dm_u32 padded = (payload_len + 3u) & ~3u;
    if (32u + padded > cap) padded = payload_len;
    wr32(out + 0, QCOM_QRTR_VER_1);
    wr32(out + 4, type);
    wr32(out + 8, src_node);
    wr32(out + 12, src_port);
    wr32(out + 16, 0u);
    wr32(out + 20, payload_len);
    wr32(out + 24, dst_node);
    wr32(out + 28, dst_port);
    if (payload && payload_len > 0) memcpy(out + 32, payload, payload_len);
    if (padded > payload_len) memset(out + 32 + payload_len, 0, padded - payload_len);
    return 32u + padded;
}

dm_u32 QcomQrtrPackNewServer(dm_u8 *out, dm_u32 cap, dm_u32 service, dm_u32 instance,
                             dm_u32 node, dm_u32 port, dm_u32 dst_node) {
    dm_u8 ctrl[20];
    wr32(ctrl + 0, QCOM_QRTR_TYPE_NEW_SERVER);
    wr32(ctrl + 4, service);
    wr32(ctrl + 8, instance);
    wr32(ctrl + 12, node);
    wr32(ctrl + 16, port);
    return QcomQrtrPackV1(out, cap, QCOM_QRTR_TYPE_NEW_SERVER, node, QCOM_QRTR_PORT_CTRL,
                          dst_node, QCOM_QRTR_PORT_CTRL, ctrl, sizeof(ctrl));
}

dm_u32 QcomQrtrPackDelServer(dm_u8 *out, dm_u32 cap, dm_u32 service, dm_u32 instance,
                             dm_u32 node, dm_u32 port, dm_u32 dst_node) {
    dm_u8 ctrl[20];
    wr32(ctrl + 0, QCOM_QRTR_TYPE_DEL_SERVER);
    wr32(ctrl + 4, service);
    wr32(ctrl + 8, instance);
    wr32(ctrl + 12, node);
    wr32(ctrl + 16, port);
    return QcomQrtrPackV1(out, cap, QCOM_QRTR_TYPE_DEL_SERVER, node, QCOM_QRTR_PORT_CTRL,
                          dst_node, QCOM_QRTR_PORT_CTRL, ctrl, sizeof(ctrl));
}

int QcomQrtrUnpack(const dm_u8 *raw, dm_u32 len, QCOM_QRTR_PACKET *pkt) {
    if (!raw || !pkt || len < 16u) return 0;
    memset(pkt, 0, sizeof(*pkt));
    dm_u32 v1 = rd32(raw);
    if (v1 == QCOM_QRTR_VER_1) {
        if (len < 32u) return 0;
        dm_u32 sz = rd32(raw + 20);
        if (sz > len - 32u) return 0;
        pkt->Version = QCOM_QRTR_VER_1;
        pkt->Type = rd32(raw + 4);
        pkt->SrcNode = rd32(raw + 8);
        pkt->SrcPort = rd32(raw + 12);
        pkt->ConfirmRx = rd32(raw + 16);
        pkt->Size = sz;
        pkt->DstNode = rd32(raw + 24);
        pkt->DstPort = rd32(raw + 28);
        pkt->Payload = raw + 32;
        return 1;
    }
    if (raw[0] == QCOM_QRTR_VER_2) {
        dm_u32 opt_len = raw[3];
        if (16u + opt_len > len) return 0;
        dm_u32 sz = rd32(raw + 4);
        if (sz > len - 16u - opt_len) return 0;
        pkt->Version = QCOM_QRTR_VER_2;
        pkt->Type = raw[1];
        pkt->ConfirmRx = (raw[2] & 1u) ? 1u : 0u;
        pkt->Size = sz;
        pkt->SrcNode = rd16(raw + 8);
        pkt->SrcPort = rd16(raw + 10);
        pkt->DstNode = rd16(raw + 12);
        pkt->DstPort = rd16(raw + 14);
        if (pkt->SrcPort == 0xFFFFu) pkt->SrcPort = QCOM_QRTR_PORT_CTRL;
        if (pkt->DstPort == 0xFFFFu) pkt->DstPort = QCOM_QRTR_PORT_CTRL;
        pkt->Payload = raw + 16 + opt_len;
        return 1;
    }
    return 0;
}

int QcomQmiDecode(const dm_u8 *buf, dm_u32 len, QCOM_QMI_MSG *msg) {
    if (!buf || !msg || len < 7u) return 0;
    dm_u16 tlv_len = rd16(buf + 5);
    if ((dm_u32)tlv_len > len - 7u) return 0;
    msg->Flags = buf[0];
    msg->TxnId = rd16(buf + 1);
    msg->MsgId = rd16(buf + 3);
    msg->TlvLen = tlv_len;
    msg->Tlvs = buf + 7;
    return 1;
}

dm_u32 QcomQmiBegin(dm_u8 *buf, dm_u32 cap, dm_u8 flags, dm_u16 txn_id, dm_u16 msg_id) {
    if (!buf || cap < 7u) return 0;
    buf[0] = flags;
    wr16(buf + 1, txn_id);
    wr16(buf + 3, msg_id);
    wr16(buf + 5, 0u);
    return 7u;
}

dm_u32 QcomQmiAddTlv(dm_u8 *buf, dm_u32 cap, dm_u32 pos, dm_u8 type, const void *val, dm_u16 len) {
    if (!buf || pos < 7u || pos + 3u > cap || (dm_u32)len > cap - pos - 3u) return 0;
    buf[pos] = type;
    wr16(buf + pos + 1, len);
    if (len > 0 && val) memcpy(buf + pos + 3, val, len);
    return pos + 3u + len;
}

dm_u32 QcomQmiAddResult(dm_u8 *buf, dm_u32 cap, dm_u32 pos, dm_u16 result, dm_u16 error) {
    dm_u8 v[4];
    wr16(v, result);
    wr16(v + 2, error);
    return QcomQmiAddTlv(buf, cap, pos, 0x02u, v, 4u);
}

void QcomQmiFinish(dm_u8 *buf, dm_u32 total_len) {
    if (buf && total_len >= 7u) {
        wr16(buf + 5, (dm_u16)(total_len - 7u));
    }
}

int QcomQmiTlvNext(const dm_u8 *tlvs, dm_u32 tlv_len, dm_u32 *cursor, QCOM_QMI_TLV *out) {
    if (!tlvs || !cursor || !out || *cursor + 3u > tlv_len) return 0;
    dm_u8 type = tlvs[*cursor];
    dm_u16 len = rd16(tlvs + *cursor + 1u);
    if ((dm_u32)len > tlv_len - *cursor - 3u) return 0;
    out->Type = type;
    out->Len = len;
    out->Val = tlvs + *cursor + 3u;
    *cursor += 3u + len;
    return 1;
}

const char *QcomRmtfsMapPath(const char *modem_path) {
    if (!modem_path) return NULL;
    if (strcmp(modem_path, "/boot/modem_fs1") == 0) return "modemst1";
    if (strcmp(modem_path, "/boot/modem_fs2") == 0) return "modemst2";
    if (strcmp(modem_path, "/boot/modem_fsg") == 0) return "fsg";
    if (strcmp(modem_path, "/boot/modem_fsc") == 0) return "fsc";
    if (strcmp(modem_path, "/oem/nvbk/static") == 0) return "oplusstanvbk";
    if (strcmp(modem_path, "/oem/nvbk/dynamic") == 0) return "oplusdycnvbk";
    return NULL;
}

void QcomRmtfsInit(QCOM_RMTFS_SERVER *srv, dm_u64 shmem_phys, dm_u32 shmem_size,
                   const QCOM_RMTFS_OPS *ops, void *ops_ctx) {
    memset(srv, 0, sizeof(*srv));
    srv->ShmemPhys = shmem_phys;
    srv->ShmemSize = shmem_size;
    srv->NextCallerId = 1u;
    srv->Ops = ops;
    srv->OpsCtx = ops_ctx;
}

static QCOM_RMTFS_HANDLE *rmtfs_find(QCOM_RMTFS_SERVER *srv, dm_u32 caller_id) {
    for (dm_u32 i = 0; i < QCOM_RMTFS_MAX_HANDLES; i++) {
        if (srv->Handles[i].Used && srv->Handles[i].CallerId == caller_id) {
            return &srv->Handles[i];
        }
    }
    return NULL;
}

dm_u32 QcomRmtfsHandleQmi(QCOM_RMTFS_SERVER *srv, const dm_u8 *req, dm_u32 req_len,
                          dm_u8 *resp, dm_u32 resp_cap) {
    QCOM_QMI_MSG q;
    if (!srv || !QcomQmiDecode(req, req_len, &q) || q.Flags != QCOM_QMI_REQUEST) return 0;

    dm_u32 pos = QcomQmiBegin(resp, resp_cap, QCOM_QMI_RESPONSE, q.TxnId, q.MsgId);
    if (!pos) return 0;

    if (q.MsgId == QCOM_RMTFS_OPEN) {
        char path[64];
        memset(path, 0, sizeof(path));
        dm_u32 cur = 0;
        QCOM_QMI_TLV tlv;
        while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
            if (tlv.Type == 0x01u && tlv.Len > 0) {
                dm_u32 n = tlv.Len < sizeof(path) - 1u ? tlv.Len : (dm_u32)(sizeof(path) - 1u);
                memcpy(path, tlv.Val, n);
                path[n] = '\0';
            }
        }
        const char *mapped = QcomRmtfsMapPath(path);
        if (!mapped) {
            pos = QcomQmiAddResult(resp, resp_cap, pos, 1u, 0x0030u  );
            QcomQmiFinish(resp, pos);
            return pos;
        }
        QCOM_RMTFS_HANDLE *slot = NULL;
        for (dm_u32 i = 0; i < QCOM_RMTFS_MAX_HANDLES; i++) {
            if (!srv->Handles[i].Used) { slot = &srv->Handles[i]; break; }
        }
        if (!slot) {
            pos = QcomQmiAddResult(resp, resp_cap, pos, 1u, 0x001Cu  );
            QcomQmiFinish(resp, pos);
            return pos;
        }
        slot->Used = 1;
        slot->CallerId = srv->NextCallerId++;
        size_t ml = p_strnlen(mapped, sizeof(slot->PartName) - 1u);
        memcpy(slot->PartName, mapped, ml);
        slot->PartName[ml] = '\0';
        srv->OpenCount++;

        dm_u8 cid_le[4];
        wr32(cid_le, slot->CallerId);
        pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        pos = QcomQmiAddTlv(resp, resp_cap, pos, 0x10u, cid_le, 4u);
        QcomQmiFinish(resp, pos);
        return pos;
    }

    if (q.MsgId == QCOM_RMTFS_CLOSE) {
        dm_u32 caller_id = 0;
        dm_u32 cur = 0;
        QCOM_QMI_TLV tlv;
        while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
            if (tlv.Type == 0x01u && tlv.Len == 4u) caller_id = rd32(tlv.Val);
        }
        QCOM_RMTFS_HANDLE *h = rmtfs_find(srv, caller_id);
        if (!h) {
            pos = QcomQmiAddResult(resp, resp_cap, pos, 1u, 0x0009u  );
        } else {
            h->Used = 0;
            pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        }
        QcomQmiFinish(resp, pos);
        return pos;
    }

    if (q.MsgId == QCOM_RMTFS_ALLOC_BUFF) {
        dm_u32 ask_size = 0;
        dm_u32 cur = 0;
        QCOM_QMI_TLV tlv;
        while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
            if (tlv.Type == 0x02u && tlv.Len == 4u) ask_size = rd32(tlv.Val);
        }
        if (srv->ShmemPhys == 0 || ask_size == 0 || ask_size > srv->ShmemSize) {
            pos = QcomQmiAddResult(resp, resp_cap, pos, 1u, 0x001Cu);
        } else {
            dm_u8 addr_le[8];
            wr64(addr_le, srv->ShmemPhys);
            pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
            pos = QcomQmiAddTlv(resp, resp_cap, pos, 0x10u, addr_le, 8u);
        }
        QcomQmiFinish(resp, pos);
        return pos;
    }

    if (q.MsgId == QCOM_RMTFS_GET_DEV_ERROR) {
        dm_u8 status_le[4] = { 0, 0, 0, 0 };
        pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        pos = QcomQmiAddTlv(resp, resp_cap, pos, 0x10u, status_le, 4u);
        QcomQmiFinish(resp, pos);
        return pos;
    }

    if (q.MsgId == QCOM_RMTFS_FORCE_SYNC) {
        dm_u32 caller_id = 0;
        dm_u32 cur = 0;
        QCOM_QMI_TLV tlv;
        while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
            if (tlv.Type == 0x01u && tlv.Len >= 4u) caller_id = rd32(tlv.Val);
        }
        QCOM_RMTFS_HANDLE *h = rmtfs_find(srv, caller_id);
        if (h && srv->Ops && srv->Ops->SyncPartition) {
            srv->Ops->SyncPartition(srv->OpsCtx, h->PartName);
        }
        pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        QcomQmiFinish(resp, pos);
        return pos;
    }

    if (q.MsgId == QCOM_RMTFS_RW_IOVEC) {
        dm_u32 caller_id = 0;
        dm_u8 direction = 0;
        dm_u8 force_sync = 0;
        const dm_u8 *iov_tlv = NULL;
        dm_u16 iov_len = 0;

        dm_u32 cur = 0;
        QCOM_QMI_TLV tlv;
        while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
            if (tlv.Type == 0x01u && tlv.Len == 4u) caller_id = rd32(tlv.Val);
            else if (tlv.Type == 0x02u && tlv.Len == 1u) direction = tlv.Val[0];
            else if (tlv.Type == 0x03u && tlv.Len >= 1u) { iov_tlv = tlv.Val; iov_len = tlv.Len; }
            else if (tlv.Type == 0x04u && tlv.Len == 1u) force_sync = tlv.Val[0];
        }

        QCOM_RMTFS_HANDLE *h = rmtfs_find(srv, caller_id);
        if (!h || !iov_tlv || !srv->Ops) {
            pos = QcomQmiAddResult(resp, resp_cap, pos, 1u, 0x0030u);
            QcomQmiFinish(resp, pos);
            return pos;
        }
        dm_u32 count = iov_tlv[0];
        if (1u + count * 12u > iov_len) {
            pos = QcomQmiAddResult(resp, resp_cap, pos, 1u, 0x0030u);
            QcomQmiFinish(resp, pos);
            return pos;
        }

        int ok = 1;
        dm_u8 chunk[4096];
        for (dm_u32 i = 0; i < count && ok; i++) {
            const dm_u8 *e = iov_tlv + 1u + i * 12u;
            dm_u32 sector_addr = rd32(e + 0);
            dm_u32 raw_addr = rd32(e + 4);
            dm_u32 num_sector = rd32(e + 8);
            if (num_sector == 0) continue;
            if (num_sector > srv->ShmemSize / QCOM_RMTFS_SECTOR_SIZE) { ok = 0; break; }
            dm_u32 bytes = num_sector * QCOM_RMTFS_SECTOR_SIZE;
             
            dm_u32 shmem_off;
            if (raw_addr < srv->ShmemSize) {
                shmem_off = raw_addr;
            } else if (srv->ShmemPhys != 0 && (dm_u64)raw_addr >= srv->ShmemPhys &&
                       (dm_u64)raw_addr - srv->ShmemPhys < (dm_u64)srv->ShmemSize) {
                shmem_off = (dm_u32)((dm_u64)raw_addr - srv->ShmemPhys);
            } else {
                ok = 0;
                break;
            }
            if (bytes > srv->ShmemSize - shmem_off) { ok = 0; break; }

            dm_u64 file_off = (dm_u64)sector_addr * (dm_u64)QCOM_RMTFS_SECTOR_SIZE;
            dm_u32 done = 0;
            while (done < bytes) {
                dm_u32 step = (bytes - done) < sizeof(chunk) ? (bytes - done) : (dm_u32)sizeof(chunk);
                if (direction == 0u) {
                     
                    if (!srv->Ops->ReadPartition || !srv->Ops->WriteShmem ||
                        !srv->Ops->ReadPartition(srv->OpsCtx, h->PartName, file_off + done, chunk, step) ||
                        !srv->Ops->WriteShmem(srv->OpsCtx, shmem_off + done, chunk, step)) {
                        ok = 0;
                        break;
                    }
                } else {
                     
                    if (!srv->Ops->ReadShmem || !srv->Ops->WritePartition ||
                        !srv->Ops->ReadShmem(srv->OpsCtx, shmem_off + done, chunk, step) ||
                        !srv->Ops->WritePartition(srv->OpsCtx, h->PartName, file_off + done, chunk, step)) {
                        ok = 0;
                        break;
                    }
                }
                done += step;
            }
            if (ok) {
                if (direction == 0u) srv->ReadSectors += num_sector;
                else srv->WriteSectors += num_sector;
            }
        }
        if (ok && direction != 0u && force_sync && srv->Ops->SyncPartition) {
            srv->Ops->SyncPartition(srv->OpsCtx, h->PartName);
        }
        pos = QcomQmiAddResult(resp, resp_cap, pos, ok ? 0u : 1u, ok ? 0u : 0x0003u);
        QcomQmiFinish(resp, pos);
        return pos;
    }

    pos = QcomQmiAddResult(resp, resp_cap, pos, 1u, 0x0001u  );
    QcomQmiFinish(resp, pos);
    return pos;
}

void QcomPdMapInit(QCOM_PDMAP_DB *db) {
    memset(db, 0, sizeof(*db));
    db->DbRevCount = 1u;
}

static const char *skip_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *parse_json_str(const char *p, const char *end, char *out, dm_u32 cap) {
    p = skip_ws(p, end);
    if (p >= end || *p != '"') return NULL;
    p++;
    dm_u32 n = 0;
    while (p < end && *p != '"') {
        if (*p == '\\' && p + 1 < end) p++;
        if (n + 1u < cap) out[n++] = *p;
        p++;
    }
    if (p >= end || *p != '"') return NULL;
    if (cap > 0) out[n] = '\0';
    return p + 1;
}

static const char *parse_json_u32(const char *p, const char *end, dm_u32 *out) {
    p = skip_ws(p, end);
    if (p >= end) return NULL;
    if (*p == '"') {
        char tmp[32];
        p = parse_json_str(p, end, tmp, sizeof(tmp));
        if (!p || !parse_u32_dec(tmp, out)) return NULL;
        return p;
    }
    if (*p < '0' || *p > '9') return NULL;
    dm_u64 acc = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        acc = acc * 10u + (dm_u64)(*p - '0');
        p++;
    }
    *out = (dm_u32)acc;
    return p;
}

static const char *find_key_in_range(const char *p, const char *end, const char *key) {
    size_t klen = p_strnlen(key, 64u);
    while (p < end) {
        if (*p == '"') {
            const char *s = p + 1;
            if ((size_t)(end - s) > klen && memcmp(s, key, klen) == 0 && s[klen] == '"') {
                const char *after = skip_ws(s + klen + 1, end);
                if (after < end && *after == ':') return after + 1;
            }
        }
        p++;
    }
    return NULL;
}

static const char *find_matching_delim(const char *p, const char *end, char open_c, char close_c) {
    p = skip_ws(p, end);
    if (p >= end || *p != open_c) return NULL;
    int depth = 0;
    int in_str = 0;
    while (p < end) {
        if (in_str) {
            if (*p == '\\' && p + 1 < end) p++;
            else if (*p == '"') in_str = 0;
        } else {
            if (*p == '"') in_str = 1;
            else if (*p == open_c) depth++;
            else if (*p == close_c) {
                depth--;
                if (depth == 0) return p;
            }
        }
        p++;
    }
    return NULL;
}

int QcomPdMapLoadJson(QCOM_PDMAP_DB *db, const char *json, dm_u32 len) {
    if (!db || !json || len < 2u || db->DomainCount >= QCOM_PDMAP_MAX_DOMAINS) return 0;
    const char *end = json + len;

    const char *dom_val = find_key_in_range(json, end, "sr_domain");
    if (!dom_val) return 0;
    const char *dom_open = skip_ws(dom_val, end);
    const char *dom_close = find_matching_delim(dom_open, end, '{', '}');
    if (!dom_close) return 0;

    QCOM_PD_DOMAIN dom;
    memset(&dom, 0, sizeof(dom));
    char soc[24] = { 0 }, domain_name[24] = { 0 }, subdomain[24] = { 0 };
    const char *v;
    if ((v = find_key_in_range(dom_open, dom_close, "soc")) != NULL) parse_json_str(v, dom_close, soc, sizeof(soc));
    if ((v = find_key_in_range(dom_open, dom_close, "domain")) != NULL) parse_json_str(v, dom_close, domain_name, sizeof(domain_name));
    if ((v = find_key_in_range(dom_open, dom_close, "subdomain")) != NULL) parse_json_str(v, dom_close, subdomain, sizeof(subdomain));
    if ((v = find_key_in_range(dom_open, dom_close, "qmi_instance_id")) != NULL) parse_json_u32(v, dom_close, &dom.Instance);
    else if ((v = find_key_in_range(dom_open, dom_close, "qmi-instance-id")) != NULL) parse_json_u32(v, dom_close, &dom.Instance);
    if ((v = find_key_in_range(dom_open, dom_close, "service_data_valid")) != NULL) {
        dm_u32 tmp = 0;
        if (parse_json_u32(v, dom_close, &tmp)) dom.ServiceDataValid = (dm_u8)(tmp != 0);
    }
    if ((v = find_key_in_range(dom_open, dom_close, "service_data")) != NULL) parse_json_u32(v, dom_close, &dom.ServiceData);

    if (!soc[0] || !domain_name[0] || !subdomain[0]) return 0;
     
    dm_u32 pos = 0;
    const char *parts[3] = { soc, domain_name, subdomain };
    for (int k = 0; k < 3; k++) {
        if (k > 0 && pos + 1u < sizeof(dom.Name)) dom.Name[pos++] = '/';
        for (size_t i = 0; parts[k][i] && pos + 1u < sizeof(dom.Name); i++) {
            dom.Name[pos++] = parts[k][i];
        }
    }
    dom.Name[pos] = '\0';

    dm_u32 dom_idx = db->DomainCount++;
    db->Domains[dom_idx] = dom;

    const char *svc_val = find_key_in_range(json, end, "sr_service");
    if (!svc_val) return 1;
    const char *arr_open = skip_ws(svc_val, end);
    const char *arr_close = find_matching_delim(arr_open, end, '[', ']');
    if (!arr_close) return 1;

    const char *p = arr_open + 1;
    while (p < arr_close && db->ServiceCount < QCOM_PDMAP_MAX_SERVICES) {
        p = skip_ws(p, arr_close);
        if (p >= arr_close) break;
        if (*p != '{') { p++; continue; }
        const char *obj_end = find_matching_delim(p, arr_close, '{', '}');
        if (!obj_end) break;

        char provider[32] = { 0 }, service[32] = { 0 };
        if ((v = find_key_in_range(p, obj_end, "provider")) != NULL) parse_json_str(v, obj_end, provider, sizeof(provider));
        if ((v = find_key_in_range(p, obj_end, "service")) != NULL) parse_json_str(v, obj_end, service, sizeof(service));
        if (provider[0] && service[0]) {
            QCOM_PD_SERVICE *s = &db->Services[db->ServiceCount++];
            dm_u32 sp = 0;
            for (size_t i = 0; provider[i] && sp + 2u < sizeof(s->ServiceName); i++) s->ServiceName[sp++] = provider[i];
            s->ServiceName[sp++] = '/';
            for (size_t i = 0; service[i] && sp + 1u < sizeof(s->ServiceName); i++) s->ServiceName[sp++] = service[i];
            s->ServiceName[sp] = '\0';
            s->DomainIdx = dom_idx;
        }
        p = obj_end + 1;
    }
    return 1;
}

dm_u32 QcomPdMapHandleQmi(const QCOM_PDMAP_DB *db, const dm_u8 *req, dm_u32 req_len,
                          dm_u8 *resp, dm_u32 resp_cap) {
    QCOM_QMI_MSG q;
    if (!db || !QcomQmiDecode(req, req_len, &q) || q.Flags != QCOM_QMI_REQUEST) return 0;

    dm_u32 pos = QcomQmiBegin(resp, resp_cap, QCOM_QMI_RESPONSE, q.TxnId, q.MsgId);
    if (!pos) return 0;

    if (q.MsgId == QCOM_SERVREG_IND_REGISTER || q.MsgId == QCOM_SERVREG_PFR) {
        pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        QcomQmiFinish(resp, pos);
        return pos;
    }

    if (q.MsgId == QCOM_SERVREG_GET_DOMAIN_LIST) {
        char wanted[QCOM_PDMAP_STR_MAX];
        memset(wanted, 0, sizeof(wanted));
        dm_u32 domain_offset = 0;
        dm_u32 cur = 0;
        QCOM_QMI_TLV tlv;
        while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
            if (tlv.Type == 0x01u && tlv.Len > 0) {
                dm_u32 n = tlv.Len < sizeof(wanted) - 1u ? tlv.Len : (dm_u32)(sizeof(wanted) - 1u);
                memcpy(wanted, tlv.Val, n);
                wanted[n] = '\0';
            } else if (tlv.Type == 0x10u && tlv.Len >= 1u) {
                domain_offset = tlv.Val[0];
            }
        }

        dm_u32 matches[QCOM_PDMAP_MAX_DOMAINS];
        dm_u32 match_count = 0;
        for (dm_u32 i = 0; i < db->ServiceCount; i++) {
            if (strcmp(db->Services[i].ServiceName, wanted) == 0) {
                dm_u32 di = db->Services[i].DomainIdx;
                int dup = 0;
                for (dm_u32 j = 0; j < match_count; j++) if (matches[j] == di) dup = 1;
                if (!dup && match_count < QCOM_PDMAP_MAX_DOMAINS) matches[match_count++] = di;
            }
        }

        pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        dm_u8 u16_le[2];
        wr16(u16_le, (dm_u16)match_count);
        pos = QcomQmiAddTlv(resp, resp_cap, pos, 0x10u, u16_le, 2u);
        wr16(u16_le, db->DbRevCount);
        pos = QcomQmiAddTlv(resp, resp_cap, pos, 0x11u, u16_le, 2u);

        dm_u8 list_buf[1024];
        dm_u32 lp = 1u;
        dm_u8 emitted = 0;
        for (dm_u32 i = domain_offset; i < match_count && emitted < 32u; i++) {
            const QCOM_PD_DOMAIN *d = &db->Domains[matches[i]];
            dm_u32 nlen = (dm_u32)p_strnlen(d->Name, QCOM_PDMAP_STR_MAX - 1u);
            if (lp + 1u + nlen + 9u > sizeof(list_buf)) break;
            list_buf[lp++] = (dm_u8)nlen;
            memcpy(list_buf + lp, d->Name, nlen);
            lp += nlen;
            wr32(list_buf + lp, d->Instance); lp += 4u;
            list_buf[lp++] = d->ServiceDataValid;
            wr32(list_buf + lp, d->ServiceData); lp += 4u;
            emitted++;
        }
        list_buf[0] = emitted;
        pos = QcomQmiAddTlv(resp, resp_cap, pos, 0x12u, list_buf, (dm_u16)lp);
        QcomQmiFinish(resp, pos);
        return pos;
    }

    pos = QcomQmiAddResult(resp, resp_cap, pos, 1u, 0x0001u);
    QcomQmiFinish(resp, pos);
    return pos;
}

int QcomTqftpResolvePath(const char *tftp_path, int is_write, QCOM_TQFTP_PATH *out) {
    if (!tftp_path || !out || !tftp_path[0]) return 0;
    memset(out, 0, sizeof(*out));

    const char *p = tftp_path;
    while (*p == '/') p++;

    if (strncmp(p, "readonly/", 9) == 0) {
        if (is_write) return 0;
        out->Domain = QCOM_TQFTP_DOMAIN_RO;
        p += 9;
    } else if (strncmp(p, "readwrite/", 10) == 0) {
        out->Domain = QCOM_TQFTP_DOMAIN_RW;
        p += 10;
    } else if (strncmp(p, "shared/", 7) == 0) {
        out->Domain = is_write ? QCOM_TQFTP_DOMAIN_RW : QCOM_TQFTP_DOMAIN_SHARED;
        p += 7;
    } else {
        out->Domain = is_write ? QCOM_TQFTP_DOMAIN_RW : QCOM_TQFTP_DOMAIN_SHARED;
    }

    dm_u32 dst = 0;
    const char *seg_start = p;
    for (size_t i = 0; ; i++) {
        char c = p[i];
        if (c == '\\' || c == ':' || (c != '\0' && (unsigned char)c < 0x20u)) return 0;
        if (c == '/' || c == '\0') {
            size_t slen = (size_t)(&p[i] - seg_start);
            if (slen == 0) {
                if (c == '\0') break;
                seg_start = &p[i + 1];
                continue;
            }
            if ((slen == 1 && seg_start[0] == '.') ||
                (slen == 2 && seg_start[0] == '.' && seg_start[1] == '.')) {
                return 0;
            }
            if (dst > 0) {
                if (dst + 1u >= sizeof(out->RelPath)) return 0;
                out->RelPath[dst++] = '/';
            }
            if (dst + slen >= sizeof(out->RelPath)) return 0;
            memcpy(out->RelPath + dst, seg_start, slen);
            dst += (dm_u32)slen;
            if (c == '\0') break;
            seg_start = &p[i + 1];
        }
    }
    if (dst == 0) return 0;
    out->RelPath[dst] = '\0';
    return 1;
}

static dm_u32 tftp_error(dm_u8 *resp, dm_u32 cap, dm_u16 code, const char *msg) {
    size_t ml = p_strnlen(msg, 64u);
    if (cap < 5u + ml) return 0;
    wr16be(resp, QCOM_TFTP_OP_ERROR);
    wr16be(resp + 2, code);
    memcpy(resp + 4, msg, ml);
    resp[4 + ml] = '\0';
    return (dm_u32)(5u + ml);
}

static dm_u32 tftp_append_opt(dm_u8 *resp, dm_u32 cap, dm_u32 pos, const char *k, dm_u32 v) {
    char vbuf[16];
    dm_u32 vl = fmt_u32_dec(vbuf, sizeof(vbuf), v);
    size_t kl = p_strnlen(k, 32u);
    if (!vl || pos + kl + 1u + vl + 1u > cap) return pos;
    memcpy(resp + pos, k, kl + 1u);
    pos += (dm_u32)(kl + 1u);
    memcpy(resp + pos, vbuf, vl + 1u);
    pos += vl + 1u;
    return pos;
}

static dm_u32 tftp_send_block(QCOM_TQFTP_SESSION *sess, const QCOM_TQFTP_OPS *ops, void *ops_ctx,
                              dm_u16 block, dm_u8 *resp, dm_u32 resp_cap) {
    if (!ops || !ops->ReadFileAt || resp_cap < 4u) {
        return tftp_error(resp, resp_cap, 0u, "io error");
    }
    dm_u32 off = sess->SeekOffset + (dm_u32)(block - 1u) * sess->BlkSize;
    dm_u32 limit = sess->EndOffset;
    dm_u32 got = 0;
    if (off < limit) {
        dm_u32 want = limit - off;
        if (want > sess->BlkSize) want = sess->BlkSize;
        if (resp_cap < 4u + want) {
            return tftp_error(resp, resp_cap, 0u, "io error");
        }
        if (!ops->ReadFileAt(ops_ctx, &sess->Path, off, resp + 4, want, &got)) {
            return tftp_error(resp, resp_cap, 1u, "read failed");
        }
        if (got > want) got = want;
    }
    wr16be(resp, QCOM_TFTP_OP_DATA);
    wr16be(resp + 2, block);
    if (got < sess->BlkSize) sess->Finished = 1;
    return 4u + got;
}

void QcomTqftpServerInit(QCOM_TQFTP_SERVER *srv) {
    if (srv) memset(srv, 0, sizeof(*srv));
}

dm_u32 QcomTqftpHandlePacket(QCOM_TQFTP_SESSION *sess, const QCOM_TQFTP_OPS *ops, void *ops_ctx,
                             dm_u32 src_node, dm_u32 src_port,
                             const dm_u8 *req, dm_u32 req_len, dm_u8 *resp, dm_u32 resp_cap) {
    if (!sess || !req || req_len < 4u || !resp || resp_cap < 16u) return 0;
    dm_u16 op = rd16be(req);

    if (op == QCOM_TFTP_OP_RRQ) {
         
        const char *p = (const char *)(req + 2);
        const char *end = (const char *)(req + req_len);
        const char *z = (const char *)memchr(p, '\0', (size_t)(end - p));
        if (!z) return tftp_error(resp, resp_cap, 4u, "bad rrq");
        const char *fname = p;
        p = z + 1;
        z = (const char *)memchr(p, '\0', (size_t)(end - p));
        if (!z) return tftp_error(resp, resp_cap, 4u, "bad mode");
        p = z + 1;

        QCOM_TQFTP_PATH resolved;
        if (!QcomTqftpResolvePath(fname, 0, &resolved)) {
            return tftp_error(resp, resp_cap, 2u, "access violation");
        }
        dm_u32 fsize = 0;
        if (!ops || !ops->StatFile || !ops->StatFile(ops_ctx, &resolved, &fsize)) {
            return tftp_error(resp, resp_cap, 1u, "file not found");
        }

        dm_u32 blksize = 512u;
        dm_u32 seek = 0u;
        dm_u32 rsize = 0u;
        dm_u32 timeout_s = 0u;
        dm_u32 timeout_ms = 0u;
        int has_opts = 0, want_blksize = 0, want_tsize = 0, want_seek = 0;
        int want_rsize = 0, want_wsize = 0, want_timeout = 0, want_timeoutms = 0;
        while (p < end) {
            const char *kz = (const char *)memchr(p, '\0', (size_t)(end - p));
            if (!kz) break;
            const char *key = p;
            p = kz + 1;
            if (p >= end) break;
            const char *vz = (const char *)memchr(p, '\0', (size_t)(end - p));
            if (!vz) break;
            const char *val = p;
            p = vz + 1;

            dm_u32 num = 0;
            if (p_streq_ci(key, "blksize") && parse_u32_dec(val, &num)) {
                if (num < 8u) num = 8u;
                if (num > 8192u) num = 8192u;
                blksize = num;
                want_blksize = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "tsize")) {
                want_tsize = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "seek") && parse_u32_dec(val, &num)) {
                seek = num;
                want_seek = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "rsize") && parse_u32_dec(val, &num)) {
                rsize = num;
                want_rsize = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "wsize") && parse_u32_dec(val, &num)) {
                 
                want_wsize = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "timeoutms") && parse_u32_dec(val, &num)) {
                timeout_ms = num ? num : 1000u;
                want_timeoutms = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "timeout") && parse_u32_dec(val, &num)) {
                timeout_s = num ? num : 1u;
                want_timeout = 1;
                has_opts = 1;
            }
        }

        dm_u32 avail = (seek < fsize) ? (fsize - seek) : 0u;
        dm_u32 rsize_eff = want_rsize ? (rsize < avail ? rsize : avail) : avail;

        dm_u32 saved_seq = sess->LastSeq;
        memset(sess, 0, sizeof(*sess));
        sess->Active = 1;
        sess->Path = resolved;
        sess->FileSize = fsize;
        sess->SeekOffset = seek;
        sess->EndOffset = seek + rsize_eff;
        sess->BlkSize = blksize;
        sess->NextBlock = 1u;
        sess->RemoteNode = src_node;
        sess->RemotePort = src_port;
        sess->LastSeq = saved_seq;

        if (has_opts) {
            wr16be(resp, QCOM_TFTP_OP_OACK);
            dm_u32 pos = 2u;
            if (want_blksize) pos = tftp_append_opt(resp, resp_cap, pos, "blksize", blksize);
            if (want_tsize) pos = tftp_append_opt(resp, resp_cap, pos, "tsize", fsize);
            if (want_seek) pos = tftp_append_opt(resp, resp_cap, pos, "seek", seek);
            if (want_rsize) pos = tftp_append_opt(resp, resp_cap, pos, "rsize", rsize_eff);
            if (want_wsize) pos = tftp_append_opt(resp, resp_cap, pos, "wsize", 1u);
            if (want_timeoutms) pos = tftp_append_opt(resp, resp_cap, pos, "timeoutms", timeout_ms);
            if (want_timeout) pos = tftp_append_opt(resp, resp_cap, pos, "timeout", timeout_s);
            return pos;
        }
        return tftp_send_block(sess, ops, ops_ctx, 1u, resp, resp_cap);
    }

    if (op == QCOM_TFTP_OP_ACK) {
        if (!sess->Active || sess->IsWrite || sess->RemoteNode != src_node || sess->RemotePort != src_port) return 0;
        if (sess->Finished) {
            sess->Active = 0;
            sess->Finished = 0;
            return 0;
        }
        dm_u16 ack_blk = rd16be(req + 2);
        dm_u16 next_blk = (dm_u16)(ack_blk + 1u);
        sess->NextBlock = next_blk;
        return tftp_send_block(sess, ops, ops_ctx, next_blk, resp, resp_cap);
    }

    if (op == QCOM_TFTP_OP_WRQ) {
        const char *p = (const char *)(req + 2);
        const char *end = (const char *)(req + req_len);
        const char *z = (const char *)memchr(p, '\0', (size_t)(end - p));
        if (!z) return tftp_error(resp, resp_cap, 4u, "bad wrq");
        const char *fname = p;
        p = z + 1;
        z = (const char *)memchr(p, '\0', (size_t)(end - p));
        if (!z) return tftp_error(resp, resp_cap, 4u, "bad mode");
        p = z + 1;

        QCOM_TQFTP_PATH resolved;
        if (!QcomTqftpResolvePath(fname, 1, &resolved) || resolved.Domain != QCOM_TQFTP_DOMAIN_RW) {
            return tftp_error(resp, resp_cap, 2u, "access violation");
        }
        if (!ops || !ops->WriteFileAt) {
            return tftp_error(resp, resp_cap, 2u, "read-only tqftp");
        }

        dm_u32 blksize = 512u;
        dm_u32 seek = 0u;
        dm_u32 tsize = 0u;
        dm_u32 timeout_s = 0u;
        dm_u32 timeout_ms = 0u;
        dm_u32 append_val = 0u;
        dm_u32 unlink_val = 0u;
        int has_opts = 0, want_blksize = 0, want_seek = 0, want_tsize = 0;
        int want_wsize = 0, want_timeout = 0, want_timeoutms = 0, want_append = 0, want_unlink = 0;
        while (p < end) {
            const char *kz = (const char *)memchr(p, '\0', (size_t)(end - p));
            if (!kz) break;
            const char *key = p;
            p = kz + 1;
            if (p >= end) break;
            const char *vz = (const char *)memchr(p, '\0', (size_t)(end - p));
            if (!vz) break;
            const char *val = p;
            p = vz + 1;

            dm_u32 num = 0;
            if (p_streq_ci(key, "blksize") && parse_u32_dec(val, &num)) {
                if (num < 8u) num = 8u;
                if (num > 8192u) num = 8192u;
                blksize = num;
                want_blksize = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "seek") && parse_u32_dec(val, &num)) {
                seek = num;
                want_seek = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "tsize") && parse_u32_dec(val, &num)) {
                tsize = num;
                want_tsize = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "wsize") && parse_u32_dec(val, &num)) {
                want_wsize = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "timeoutms") && parse_u32_dec(val, &num)) {
                timeout_ms = num ? num : 1000u;
                want_timeoutms = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "timeout") && parse_u32_dec(val, &num)) {
                timeout_s = num ? num : 1u;
                want_timeout = 1;
                has_opts = 1;
            } else if (p_streq_ci(key, "append") && parse_u32_dec(val, &num)) {
                append_val = num;
                want_append = 1;
                has_opts = 1;
            } else if ((p_streq_ci(key, "do_unlink") || p_streq_ci(key, "unlink")) && parse_u32_dec(val, &num)) {
                unlink_val = p_streq_ci(key, "unlink") ? 1u : num;
                want_unlink = 1;
                has_opts = 1;
            }
        }

        if (want_unlink && unlink_val != 0u) {
            if (ops->DeleteFile && !ops->DeleteFile(ops_ctx, &resolved)) {
                return tftp_error(resp, resp_cap, 2u, "unlink failed");
            }
            sess->Active = 0;
            if (has_opts) {
                wr16be(resp, QCOM_TFTP_OP_OACK);
                dm_u32 pos = 2u;
                pos = tftp_append_opt(resp, resp_cap, pos, "unlink", 0u);
                return pos;
            }
            wr16be(resp, QCOM_TFTP_OP_ACK);
            wr16be(resp + 2, 0u);
            return 4u;
        }

        int truncate = 1;
        if (want_append && append_val != 0u) {
            dm_u32 cur_sz = 0u;
            if (ops->StatFile && ops->StatFile(ops_ctx, &resolved, &cur_sz)) {
                seek = cur_sz;
            } else {
                seek = 0u;
            }
            truncate = 0;
        } else if (want_seek) {
            truncate = 0;
        }

        if (!ops->WriteFileAt(ops_ctx, &resolved, seek, NULL, 0u, truncate)) {
            return tftp_error(resp, resp_cap, 2u, "open write failed");
        }

        dm_u32 saved_seq = sess->LastSeq;
        memset(sess, 0, sizeof(*sess));
        sess->Active = 1;
        sess->IsWrite = 1;
        sess->Path = resolved;
        sess->BlkSize = blksize;
        sess->SeekOffset = seek;
        sess->NextBlock = 1u;
        sess->RemoteNode = src_node;
        sess->RemotePort = src_port;
        sess->LastSeq = saved_seq;

        if (has_opts) {
            wr16be(resp, QCOM_TFTP_OP_OACK);
            dm_u32 pos = 2u;
            if (want_blksize) pos = tftp_append_opt(resp, resp_cap, pos, "blksize", blksize);
            if (want_tsize) pos = tftp_append_opt(resp, resp_cap, pos, "tsize", tsize);
            if (want_seek) pos = tftp_append_opt(resp, resp_cap, pos, "seek", seek);
            if (want_wsize) pos = tftp_append_opt(resp, resp_cap, pos, "wsize", 1u);
            if (want_timeoutms) pos = tftp_append_opt(resp, resp_cap, pos, "timeoutms", timeout_ms);
            if (want_timeout) pos = tftp_append_opt(resp, resp_cap, pos, "timeout", timeout_s);
            if (want_append) pos = tftp_append_opt(resp, resp_cap, pos, "append", append_val ? 1u : 0u);
            return pos;
        }
        wr16be(resp, QCOM_TFTP_OP_ACK);
        wr16be(resp + 2, 0u);
        return 4u;
    }

    if (op == QCOM_TFTP_OP_DATA) {
        if (!sess->Active || !sess->IsWrite || sess->RemoteNode != src_node || sess->RemotePort != src_port) {
            return tftp_error(resp, resp_cap, 5u, "unknown transfer");
        }
        if (!ops || !ops->WriteFileAt) {
            return tftp_error(resp, resp_cap, 0u, "io error");
        }
        dm_u16 blk = rd16be(req + 2);
        dm_u32 dlen = req_len - 4u;
        if (blk == 0u || dlen > sess->BlkSize) {
            return tftp_error(resp, resp_cap, 4u, "bad data block");
        }
        dm_u32 off = sess->SeekOffset + (dm_u32)(blk - 1u) * sess->BlkSize;
        if (dlen > 0 && !ops->WriteFileAt(ops_ctx, &sess->Path, off, req + 4, dlen, 0)) {
            return tftp_error(resp, resp_cap, 3u, "write failed");
        }
        if (dlen < sess->BlkSize) sess->Active = 0;
        wr16be(resp, QCOM_TFTP_OP_ACK);
        wr16be(resp + 2, blk);
        return 4u;
    }

    if (op == QCOM_TFTP_OP_ERROR) {
        if (sess->Active && sess->RemoteNode == src_node && sess->RemotePort == src_port) {
            sess->Active = 0;
            sess->Finished = 0;
        }
        return 0;
    }
    return 0;
}

dm_u32 QcomTqftpServerHandlePacket(QCOM_TQFTP_SERVER *srv, const QCOM_TQFTP_OPS *ops, void *ops_ctx,
                                   dm_u32 src_node, dm_u32 src_port,
                                   const dm_u8 *req, dm_u32 req_len, dm_u8 *resp, dm_u32 resp_cap) {
    if (!srv || !req || req_len < 4u || !resp || resp_cap < 16u) return 0;
    dm_u16 op = rd16be(req);
    QCOM_TQFTP_SESSION *slot = NULL;

    for (dm_u32 i = 0; i < QCOM_TQFTP_MAX_SESSIONS; i++) {
        if (srv->Sessions[i].Active &&
            srv->Sessions[i].RemoteNode == src_node &&
            srv->Sessions[i].RemotePort == src_port) {
            slot = &srv->Sessions[i];
            break;
        }
    }

    if (op == QCOM_TFTP_OP_RRQ || op == QCOM_TFTP_OP_WRQ) {
        if (!slot) {
            for (dm_u32 i = 0; i < QCOM_TQFTP_MAX_SESSIONS; i++) {
                if (!srv->Sessions[i].Active) {
                    slot = &srv->Sessions[i];
                    break;
                }
            }
        }
        if (!slot) {
            slot = &srv->Sessions[0];
            for (dm_u32 i = 1; i < QCOM_TQFTP_MAX_SESSIONS; i++) {
                if (srv->Sessions[i].LastSeq < slot->LastSeq) slot = &srv->Sessions[i];
            }
        }
        slot->LastSeq = ++srv->Seq;
        return QcomTqftpHandlePacket(slot, ops, ops_ctx, src_node, src_port, req, req_len, resp, resp_cap);
    }

    if (!slot) {
        if (op == QCOM_TFTP_OP_DATA) {
            return tftp_error(resp, resp_cap, 5u, "unknown transfer");
        }
        return 0;
    }
    slot->LastSeq = ++srv->Seq;
    return QcomTqftpHandlePacket(slot, ops, ops_ctx, src_node, src_port, req, req_len, resp, resp_cap);
}

dm_u32 QcomQmiBuildEmptyReq(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u16 msg_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, msg_id);
    if (pos) QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomDmsBuildSetOpMode(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 mode) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_DMS_SET_OP_MODE);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &mode, 1u);
    if (pos) QcomQmiFinish(buf, pos);
    return pos;
}

int QcomDmsDecodeStringResp(const dm_u8 *buf, dm_u32 len, dm_u16 expected_msg_id, QCOM_DMS_INFO *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != expected_msg_id) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2);
        } else if (tlv.Type == 0x01u && tlv.Len > 0) {
            dm_u32 n = tlv.Len < sizeof(out->Text) - 1u ? tlv.Len : (dm_u32)(sizeof(out->Text) - 1u);
            memcpy(out->Text, tlv.Val, n);
            out->Text[n] = '\0';
        }
    }
    return 1;
}

int QcomDmsDecodeOpModeResp(const dm_u8 *buf, dm_u32 len, QCOM_DMS_INFO *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_DMS_GET_OP_MODE) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2);
        } else if (tlv.Type == 0x01u && tlv.Len >= 1u) {
            out->OperatingMode = tlv.Val[0];
            out->HasOperatingMode = 1u;
        }
    }
    return 1;
}

int QcomUimDecodeCardStatus(const dm_u8 *buf, dm_u32 len, QCOM_UIM_CARD_STATUS *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_UIM_GET_CARD_STATUS) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2);
        } else if (tlv.Type == 0x10u && tlv.Len >= 9u) {
             
            const dm_u8 *p = tlv.Val + 8u;
            const dm_u8 *end = tlv.Val + tlv.Len;
            dm_u8 slots = *p++;
            out->SlotCount = slots;
            for (dm_u8 s = 0; s < slots && p + 6u <= end; s++) {
                dm_u8 card_state = p[0];
                dm_u8 upin_state = p[1];
                 
                dm_u8 num_app = p[5];
                p += 6u;
                if (s < 2u) {
                    out->CardState[s] = card_state;
                    out->UpinState[s] = upin_state;
                    out->AppCount[s] = num_app;
                }
                for (dm_u8 a = 0; a < num_app && p + 3u <= end; a++) {
                    dm_u8 app_type = p[0];
                     
                    if (p + 7u > end) { p = end; break; }
                    dm_u8 aid_len = p[6];
                    if (s < 2u && a == 0u) out->PrimaryAppType[s] = app_type;
                     
                    dm_u32 entry_len = 7u + aid_len + 7u;
                    if ((dm_u32)(end - p) < entry_len) { p = end; break; }
                    p += entry_len;
                }
            }
        }
    }
    return 1;
}

int QcomNasDecodeServingSystem(const dm_u8 *buf, dm_u32 len, QCOM_NAS_SERVING_SYSTEM *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_NAS_GET_SERVING_SYSTEM) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2);
        } else if (tlv.Type == 0x01u && tlv.Len >= 5u) {
            out->RegState = tlv.Val[0];
            out->CsAttach = tlv.Val[1];
            out->PsAttach = tlv.Val[2];
            out->SelectedNetwork = tlv.Val[3];
            dm_u8 n = tlv.Val[4];
            if (n > tlv.Len - 5u) n = (dm_u8)(tlv.Len - 5u);
            if (n > 8u) n = 8u;
            out->RadioIfCount = n;
            memcpy(out->RadioIf, tlv.Val + 5u, n);
        } else if (tlv.Type == 0x12u && tlv.Len >= 5u) {
             
            out->Mcc = rd16(tlv.Val + 0);
            out->Mnc = rd16(tlv.Val + 2);
            out->HasPlmn = 1u;
            dm_u8 dlen = tlv.Val[4];
            if (dlen > tlv.Len - 5u) dlen = (dm_u8)(tlv.Len - 5u);
            if (dlen >= sizeof(out->OperatorName)) dlen = (dm_u8)(sizeof(out->OperatorName) - 1u);
            memcpy(out->OperatorName, tlv.Val + 5u, dlen);
            out->OperatorName[dlen] = '\0';
        }
    }
    return 1;
}

int QcomNasDecodeSignalInfo(const dm_u8 *buf, dm_u32 len, QCOM_NAS_SIGNAL_INFO *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_NAS_GET_SIGNAL_INFO) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2);
        } else if (tlv.Type == 0x14u && tlv.Len >= 6u) {
             
            out->HasLte = 1u;
            out->LteRssi = (dm_i32)(signed char)tlv.Val[0];
            out->LteRsrq = (dm_i32)(signed char)tlv.Val[1];
            out->LteRsrp = (dm_i32)(signed short)rd16(tlv.Val + 2);
            out->LteSnr  = (dm_i32)(signed short)rd16(tlv.Val + 4);
        } else if (tlv.Type == 0x17u && tlv.Len >= 4u) {
             
            out->HasNr5g = 1u;
            out->Nr5gRsrp = (dm_i32)(signed short)rd16(tlv.Val + 0);
            out->Nr5gSnr  = (dm_i32)(signed short)rd16(tlv.Val + 2);
            if (tlv.Len >= 6u) out->Nr5gRsrq = (dm_i32)(signed short)rd16(tlv.Val + 4);
        }
    }
    return 1;
}

void QcomIpaQmiServerInit(QCOM_IPA_QMI_SERVER *srv) {
    memset(srv, 0, sizeof(*srv));
    srv->NextIndTxn = 1u;
    srv->NextCliTxn = 1u;
}

static dm_u32 add_tlv_u32(dm_u8 *buf, dm_u32 cap, dm_u32 pos, dm_u8 type, dm_u32 v) {
    dm_u8 tmp[4];
    wr32(tmp, v);
    return QcomQmiAddTlv(buf, cap, pos, type, tmp, 4u);
}

static dm_u32 add_tlv_pair32(dm_u8 *buf, dm_u32 cap, dm_u32 pos, dm_u8 type, dm_u32 a, dm_u32 b) {
    dm_u8 tmp[8];
    wr32(tmp, a);
    wr32(tmp + 4u, b);
    return QcomQmiAddTlv(buf, cap, pos, type, tmp, 8u);
}

dm_u32 QcomIpaBuildInitDriverReq(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 mem_offset, dm_u8 skip_uc_load) {
     
    const dm_u32 modem_route_last = 10u;  
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_IPA_QMI_INIT_DRIVER);
    if (!pos) return 0u;

    pos = add_tlv_u32(buf, cap, pos, 0x10u, 3u);
     
    pos = add_tlv_pair32(buf, cap, pos, 0x11u, mem_offset + 0x1708u, mem_offset + 0x1708u + 0x0240u - 1u);
     
    pos = add_tlv_pair32(buf, cap, pos, 0x12u, mem_offset + 0x1528u, modem_route_last);
     
    pos = add_tlv_pair32(buf, cap, pos, 0x13u, mem_offset + 0x1668u, modem_route_last);
     
    pos = add_tlv_u32(buf, cap, pos, 0x14u, mem_offset + 0x1308u);
     
    pos = add_tlv_u32(buf, cap, pos, 0x15u, mem_offset + 0x1408u);
     
    pos = add_tlv_pair32(buf, cap, pos, 0x16u, mem_offset + 0x3938u, 0x0D48u);
     
    pos = add_tlv_u32(buf, cap, pos, 0x17u, 24u);
     
    pos = QcomQmiAddTlv(buf, cap, pos, 0x18u, &skip_uc_load, 1u);
     
    pos = add_tlv_pair32(buf, cap, pos, 0x19u, mem_offset + 0x1B40u, mem_offset + 0x1B40u + 0x0B20u - 1u);
     
    pos = add_tlv_pair32(buf, cap, pos, 0x1Bu, mem_offset + 0x1488u, modem_route_last);
     
    pos = add_tlv_pair32(buf, cap, pos, 0x1Cu, mem_offset + 0x15C8u, modem_route_last);
     
    pos = add_tlv_u32(buf, cap, pos, 0x1Du, mem_offset + 0x1288u);
     
    pos = add_tlv_u32(buf, cap, pos, 0x1Eu, mem_offset + 0x1388u);
     
    pos = add_tlv_u32(buf, cap, pos, 0x1Fu, mem_offset + 0x2868u);
    pos = add_tlv_u32(buf, cap, pos, 0x20u, 0x0060u);
     
    pos = add_tlv_u32(buf, cap, pos, 0x21u, mem_offset + 0x3910u);
    pos = add_tlv_u32(buf, cap, pos, 0x22u, 0x0020u);
     
    {
        dm_u8 fstats[10];
        wr32(fstats, 0x2CD0u);
        wr32(fstats + 4u, 68u * 16u);
        fstats[8] = 128u;
        fstats[9] = 195u;
        pos = QcomQmiAddTlv(buf, cap, pos, 0x23u, fstats, sizeof(fstats));
    }
     
    pos = add_tlv_pair32(buf, cap, pos, 0x24u, 0u, 0xD800u);

    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomIpaBuildInitCompleteInd(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_INDICATION, txn_id, QCOM_IPA_QMI_INIT_COMPLETE);
    if (!pos) return 0u;
    pos = QcomQmiAddResult(buf, cap, pos, 0u, 0u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomIpaHandleServerQmi(QCOM_IPA_QMI_SERVER *srv, dm_u32 src_node, dm_u32 src_port,
                              const dm_u8 *req, dm_u32 req_len, dm_u8 *resp, dm_u32 resp_cap,
                              int *should_send_ind_out) {
    if (should_send_ind_out) *should_send_ind_out = 0;
    QCOM_QMI_MSG q;
    if (!srv || !QcomQmiDecode(req, req_len, &q) || q.Flags != QCOM_QMI_REQUEST) return 0u;

    if (q.MsgId == QCOM_IPA_QMI_IND_REGISTER) {
        srv->ModemClientNode = src_node;
        srv->ModemClientPort = src_port;
        srv->IndRegistered = 1;
        if (srv->ModemReady && srv->UcReady && !srv->InitCompleteSent && should_send_ind_out) {
            *should_send_ind_out = 1;
        }
        dm_u32 pos = QcomQmiBegin(resp, resp_cap, QCOM_QMI_RESPONSE, q.TxnId, q.MsgId);
        pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        if (!pos) return 0u;
        QcomQmiFinish(resp, pos);
        return pos;
    }
    if (q.MsgId == QCOM_IPA_QMI_DRIVER_INIT_DONE) {
        srv->UcReady = 1;
        if (srv->ModemReady && srv->IndRegistered && !srv->InitCompleteSent && should_send_ind_out) {
            *should_send_ind_out = 1;
        }
        dm_u32 pos = QcomQmiBegin(resp, resp_cap, QCOM_QMI_RESPONSE, q.TxnId, q.MsgId);
        pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        if (!pos) return 0u;
        QcomQmiFinish(resp, pos);
        return pos;
    }
     
    {
        dm_u32 pos = QcomQmiBegin(resp, resp_cap, QCOM_QMI_RESPONSE, q.TxnId, q.MsgId);
        pos = QcomQmiAddResult(resp, resp_cap, pos, 0u, 0u);
        if (!pos) return 0u;
        QcomQmiFinish(resp, pos);
        return pos;
    }
}

int QcomIpaHandleClientResp(QCOM_IPA_QMI_SERVER *srv, const dm_u8 *resp, dm_u32 resp_len,
                            dm_u16 *qmi_res_out, dm_u16 *qmi_err_out, int *should_send_ind_out) {
    if (qmi_res_out) *qmi_res_out = 0xFFFFu;
    if (qmi_err_out) *qmi_err_out = 0xFFFFu;
    if (should_send_ind_out) *should_send_ind_out = 0;
    QCOM_QMI_MSG q;
    if (!srv || !QcomQmiDecode(resp, resp_len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_IPA_QMI_INIT_DRIVER) {
        return 0;
    }
    dm_u16 res = 0xFFFFu, err = 0xFFFFu;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            res = rd16(tlv.Val);
            err = rd16(tlv.Val + 2u);
        }
    }
    if (qmi_res_out) *qmi_res_out = res;
    if (qmi_err_out) *qmi_err_out = err;
    if (res == 0u) {
        srv->ModemReady = 1;
        if (srv->UcReady && srv->IndRegistered && !srv->InitCompleteSent && should_send_ind_out) {
            *should_send_ind_out = 1;
        }
    }
    return 1;
}

dm_u32 QcomDpmBuildOpenPort(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id,
                            dm_u32 ep_type, dm_u32 iface_id, dm_u32 rx_id, dm_u32 tx_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_DPM_OPEN_PORT);
    if (!pos) return 0u;
     
    dm_u8 hw[17];
    hw[0] = 1u;
    wr32(hw + 1u, ep_type);
    wr32(hw + 5u, iface_id);
    wr32(hw + 9u, rx_id);
    wr32(hw + 13u, tx_id);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x11u, hw, sizeof(hw));
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWdaBuildSetDataFormat(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id,
                                 dm_u32 aggr_proto, dm_u32 dl_max_size, dm_u32 iface_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WDA_SET_DATA_FORMAT);
    if (!pos) return 0u;
    pos = add_tlv_u32(buf, cap, pos, 0x11u, QCOM_WDA_LINK_RAW_IP);
    pos = add_tlv_u32(buf, cap, pos, 0x12u, aggr_proto);
    pos = add_tlv_u32(buf, cap, pos, 0x13u, aggr_proto);
    pos = add_tlv_u32(buf, cap, pos, 0x15u, 32u);
    pos = add_tlv_u32(buf, cap, pos, 0x16u, dl_max_size);
    pos = add_tlv_pair32(buf, cap, pos, 0x17u, QCOM_WDA_EP_TYPE_EMBEDDED, iface_id);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

int QcomWdaDecodeSetDataFormat(const dm_u8 *buf, dm_u32 len, QCOM_WDA_FORMAT_RESP *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_WDA_SET_DATA_FORMAT) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x11u && tlv.Len == 4u) out->LinkProtocol = rd32(tlv.Val);
        else if (tlv.Type == 0x12u && tlv.Len == 4u) out->UlAggrProto = rd32(tlv.Val);
        else if (tlv.Type == 0x13u && tlv.Len == 4u) out->DlAggrProto = rd32(tlv.Val);
        else if (tlv.Type == 0x15u && tlv.Len == 4u) out->DlMaxDatagrams = rd32(tlv.Val);
        else if (tlv.Type == 0x16u && tlv.Len == 4u) out->DlMaxSize = rd32(tlv.Val);
    }
    return 1;
}

dm_u32 QcomWdsBuildBindSubscription(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 subscription) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WDS_BIND_SUBSCRIPTION);
    if (!pos) return 0u;
    pos = add_tlv_u32(buf, cap, pos, 0x01u, subscription);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWdsBuildBindMux(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 iface_id, dm_u8 mux_id) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WDS_BIND_MUX_DATA_PORT);
    if (!pos) return 0u;
    pos = add_tlv_pair32(buf, cap, pos, 0x10u, QCOM_WDA_EP_TYPE_EMBEDDED, iface_id);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x11u, &mux_id, 1u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWdsBuildSetIpFamily(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 family) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WDS_SET_IP_FAMILY);
    if (!pos) return 0u;
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &family, 1u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWdsBuildStartNet(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, const char *apn, dm_u8 ip_family) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WDS_START_NET);
    if (!pos) return 0u;
    if (apn && apn[0]) {
        dm_u16 alen = (dm_u16)strlen(apn);
        pos = QcomQmiAddTlv(buf, cap, pos, 0x14u, apn, alen);
    }
    if (ip_family) {
        pos = QcomQmiAddTlv(buf, cap, pos, 0x19u, &ip_family, 1u);
    }
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWdsBuildStartNetIms(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, const char *apn,
                               dm_u8 ip_family, dm_u8 profile_3gpp, dm_u8 call_type) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WDS_START_NET);
    if (!pos) return 0u;
    if (apn && apn[0]) {
        dm_u16 alen = (dm_u16)strlen(apn);
        pos = QcomQmiAddTlv(buf, cap, pos, 0x14u, apn, alen);
    }
    if (ip_family) {
        pos = QcomQmiAddTlv(buf, cap, pos, 0x19u, &ip_family, 1u);
    }
    if (profile_3gpp) {
        pos = QcomQmiAddTlv(buf, cap, pos, 0x31u, &profile_3gpp, 1u);
    }
    pos = QcomQmiAddTlv(buf, cap, pos, 0x35u, &call_type, 1u);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

int QcomWdsDecodeStartNet(const dm_u8 *buf, dm_u32 len, QCOM_WDS_START_RESP *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_WDS_START_NET) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x01u && tlv.Len == 4u) {
            out->PacketDataHandle = rd32(tlv.Val);
        } else if (tlv.Type == 0x10u && tlv.Len == 2u) {
            out->CallEndReason = rd16(tlv.Val);
        } else if (tlv.Type == 0x11u && tlv.Len == 4u) {
            out->VerboseType = rd16(tlv.Val);
            out->VerboseReason = rd16(tlv.Val + 2u);
        }
    }
    return 1;
}

dm_u32 QcomWdsBuildGetSettingsMask(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 req_mask) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WDS_GET_SETTINGS);
    if (!pos) return 0u;
    pos = add_tlv_u32(buf, cap, pos, 0x10u, req_mask);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomWdsBuildGetSettings(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id) {
     
    return QcomWdsBuildGetSettingsMask(buf, cap, txn_id, 0x00003718u);
}

int QcomWdsDecodeSettings(const dm_u8 *buf, dm_u32 len, QCOM_WDS_SETTINGS *out) {
    QCOM_QMI_MSG q;
    if (!out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_WDS_GET_SETTINGS) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            out->QmiResult = rd16(tlv.Val);
            out->QmiError = rd16(tlv.Val + 2u);
        } else if (tlv.Type == 0x15u && tlv.Len == 4u) out->Dns1 = rd32(tlv.Val);
        else if (tlv.Type == 0x16u && tlv.Len == 4u) out->Dns2 = rd32(tlv.Val);
        else if (tlv.Type == 0x1Eu && tlv.Len == 4u) { out->Ipv4Addr = rd32(tlv.Val); out->HasIpv4 = 1u; }
        else if (tlv.Type == 0x20u && tlv.Len == 4u) out->Gateway = rd32(tlv.Val);
        else if (tlv.Type == 0x21u && tlv.Len == 4u) out->SubnetMask = rd32(tlv.Val);
        else if (tlv.Type == 0x23u || tlv.Type == 0x24u || tlv.Type == 0x2Cu) out->HasPcscf = 1u;
        else if (tlv.Type == 0x25u && tlv.Len == 17u) {
            memcpy(out->Ipv6Addr, tlv.Val, 16u);
            out->Ipv6Prefix = tlv.Val[16];
            out->HasIpv6 = 1u;
        }
        else if (tlv.Type == 0x29u && tlv.Len == 4u) out->Mtu = rd32(tlv.Val);
        else if (tlv.Type == 0x2Bu && tlv.Len == 1u) out->IpFamily = tlv.Val[0];
    }
    return 1;
}

int QcomWdsDecodePktSrvcStatus(const dm_u8 *buf, dm_u32 len, dm_u8 *conn_status_out) {
    QCOM_QMI_MSG q;
    if (!conn_status_out || !QcomQmiDecode(buf, len, &q) ||
        q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_WDS_GET_PKT_SRVC_STATUS) {
        return 0;
    }
    *conn_status_out = 0u;
    dm_u16 res = 1u;
    int got_status = 0;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            res = rd16(tlv.Val);
        } else if (tlv.Type == 0x01u && tlv.Len >= 1u) {
            *conn_status_out = tlv.Val[0];
            got_status = 1;
        }
    }
    return (res == 0u && got_status) ? 1 : 0;
}

dm_u32 QcomWdsBuildStopNet(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u32 pdh) {
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_WDS_STOP_NET);
    if (!pos) return 0u;
    pos = add_tlv_u32(buf, cap, pos, 0x01u, pdh);
    if (!pos) return 0u;
    QcomQmiFinish(buf, pos);
    return pos;
}

dm_u32 QcomQmapV1Pack(dm_u8 *out, dm_u32 cap, dm_u8 mux_id, const dm_u8 *ip_pkt, dm_u32 ip_len) {
    if (!out || !ip_pkt || ip_len == 0u || ip_len > 0xFFFFu) return 0u;
    if (4u + ip_len > cap) return 0u;
    out[0] = 0u;  
    out[1] = mux_id;
    out[2] = (dm_u8)(ip_len >> 8);
    out[3] = (dm_u8)(ip_len & 0xFFu);
    memcpy(out + 4u, ip_pkt, ip_len);
    return 4u + ip_len;
}

dm_u32 QcomQmapV5Pack(dm_u8 *out, dm_u32 cap, dm_u8 mux_id, const dm_u8 *ip_pkt, dm_u32 ip_len) {
    if (!out || !ip_pkt || ip_len == 0u || ip_len > 0xFFFFu) return 0u;
    if (8u + ip_len > cap) return 0u;
     
    out[0] = QCOM_QMAP_FLAG_NEXT_HDR;
    out[1] = mux_id;
    out[2] = (dm_u8)(ip_len >> 8);
    out[3] = (dm_u8)(ip_len & 0xFFu);
     
    out[4] = QCOM_QMAPV5_HDR_TYPE_CSUM;
    out[5] = 0u;
    out[6] = 0u;
    out[7] = 0u;
    memcpy(out + 8u, ip_pkt, ip_len);
    return 8u + ip_len;
}

int QcomQmapNextFrame(const dm_u8 *buf, dm_u32 len, dm_u32 *cursor, QCOM_QMAP_FRAME *out) {
    if (!buf || !cursor || !out || *cursor + 4u > len) return 0;
    dm_u32 start = *cursor;
    dm_u8 flags = buf[start + 0u];
    dm_u8 mux_id = buf[start + 1u];
    dm_u16 pkt_len = (dm_u16)(((dm_u16)buf[start + 2u] << 8) | buf[start + 3u]);
    dm_u8 pad = flags & QCOM_QMAP_FLAG_PAD_MASK;
    dm_u8 is_cmd = (flags & QCOM_QMAP_FLAG_CMD) ? 1u : 0u;
    dm_u8 has_next = (flags & QCOM_QMAP_FLAG_NEXT_HDR) ? 1u : 0u;

    dm_u32 off = start + 4u;
    if (has_next) {
         
        for (dm_u32 hop = 0; hop < 8u; hop++) {
            if (off + 4u > len) return 0;
            dm_u8 hinfo = buf[off];
            off += 4u;
            if ((hinfo & 1u) == 0u) break;
        }
    }
    if (pkt_len < pad || off + pkt_len > len) return 0;

    out->MuxId = mux_id;
    out->IsCmd = is_cmd;
    out->HasNextHdr = has_next;
    out->PadLen = pad;
    out->PayloadOff = off;
    out->PayloadLen = (dm_u32)(pkt_len - pad);
    out->FrameBytes = (off - start) + pkt_len;
    *cursor = off + pkt_len;
    return 1;
}

dm_u16 QcomInetChecksum(const dm_u8 *data, dm_u32 len) {
    dm_u32 sum = 0u;
    for (dm_u32 i = 0; i + 1u < len; i += 2u) {
        sum += ((dm_u32)data[i] << 8) | data[i + 1u];
    }
    if (len & 1u) sum += (dm_u32)data[len - 1u] << 8;
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return (dm_u16)(~sum & 0xFFFFu);
}

dm_u32 QcomBuildIpv4IcmpEcho(dm_u8 *out, dm_u32 cap, dm_u32 src_ip, dm_u32 dst_ip,
                             dm_u16 icmp_id, dm_u16 icmp_seq, dm_u32 payload_len) {
    if (payload_len > 1400u) payload_len = 1400u;
    dm_u32 total = 20u + 8u + payload_len;
    if (!out || total > cap) return 0u;
    memset(out, 0, total);

    out[0] = 0x45u;
    out[1] = 0x00u;
    out[2] = (dm_u8)(total >> 8);
    out[3] = (dm_u8)(total & 0xFFu);
    out[4] = (dm_u8)(icmp_seq >> 8);
    out[5] = (dm_u8)(icmp_seq & 0xFFu);
    out[6] = 0x40u;  
    out[7] = 0x00u;
    out[8] = 64u;    
    out[9] = 1u;     
    out[12] = (dm_u8)(src_ip >> 24);
    out[13] = (dm_u8)(src_ip >> 16);
    out[14] = (dm_u8)(src_ip >> 8);
    out[15] = (dm_u8)(src_ip & 0xFFu);
    out[16] = (dm_u8)(dst_ip >> 24);
    out[17] = (dm_u8)(dst_ip >> 16);
    out[18] = (dm_u8)(dst_ip >> 8);
    out[19] = (dm_u8)(dst_ip & 0xFFu);
    dm_u16 ip_csum = QcomInetChecksum(out, 20u);
    out[10] = (dm_u8)(ip_csum >> 8);
    out[11] = (dm_u8)(ip_csum & 0xFFu);

    dm_u8 *icmp = out + 20u;
    icmp[0] = 8u;
    icmp[1] = 0u;
    icmp[4] = (dm_u8)(icmp_id >> 8);
    icmp[5] = (dm_u8)(icmp_id & 0xFFu);
    icmp[6] = (dm_u8)(icmp_seq >> 8);
    icmp[7] = (dm_u8)(icmp_seq & 0xFFu);
    for (dm_u32 i = 0; i < payload_len; i++) icmp[8u + i] = (dm_u8)('a' + (i % 26u));
    dm_u16 icmp_csum = QcomInetChecksum(icmp, 8u + payload_len);
    icmp[2] = (dm_u8)(icmp_csum >> 8);
    icmp[3] = (dm_u8)(icmp_csum & 0xFFu);
    return total;
}

int QcomParseIpv4IcmpReply(const dm_u8 *pkt, dm_u32 len, dm_u32 *src_ip_out, dm_u32 *dst_ip_out,
                           dm_u8 *ttl_out, dm_u16 *id_out, dm_u16 *seq_out) {
    if (!pkt || len < 28u) return 0;
    if ((pkt[0] >> 4) != 4u) return 0;
    dm_u32 ihl = (dm_u32)(pkt[0] & 0x0Fu) * 4u;
    if (ihl < 20u || ihl + 8u > len) return 0;
    if (pkt[9] != 1u) return 0;  
    const dm_u8 *icmp = pkt + ihl;
    if (icmp[0] != 0u || icmp[1] != 0u) return 0;  
    if (src_ip_out) *src_ip_out = ((dm_u32)pkt[12] << 24) | ((dm_u32)pkt[13] << 16) | ((dm_u32)pkt[14] << 8) | pkt[15];
    if (dst_ip_out) *dst_ip_out = ((dm_u32)pkt[16] << 24) | ((dm_u32)pkt[17] << 16) | ((dm_u32)pkt[18] << 8) | pkt[19];
    if (ttl_out) *ttl_out = pkt[8];
    if (id_out) *id_out = (dm_u16)(((dm_u16)icmp[4] << 8) | icmp[5]);
    if (seq_out) *seq_out = (dm_u16)(((dm_u16)icmp[6] << 8) | icmp[7]);
    return 1;
}

void QcomWwanComputeSubnet(dm_u32 ip_host, dm_u32 *mask_out, dm_u32 *gw_out, dm_u8 *prefix_out) {
    static const dm_u8 kPrefixes[6] = { 30u, 29u, 28u, 24u, 16u, 8u };
    dm_u8 best_p = 8u;
    dm_u32 best_mask = 0xFF000000u;
    for (int i = 0; i < 6; i++) {
        dm_u8 p = kPrefixes[i];
        dm_u32 mask = 0xFFFFFFFFu << (32u - p);
        dm_u32 host = ip_host & ~mask;
        dm_u32 bcast = ~mask;
        if (host != 0u && host != bcast) {
            best_p = p;
            best_mask = mask;
            break;
        }
    }
    dm_u32 net = ip_host & best_mask;
    dm_u32 host = ip_host & ~best_mask;
    dm_u32 gw = net | ((host == 1u) ? 2u : 1u);
    if (mask_out) *mask_out = best_mask;
    if (gw_out) *gw_out = gw;
    if (prefix_out) *prefix_out = best_p;
}

int QcomWwanHandleTxEth(const dm_u8 *eth, dm_u32 eth_len,
                        const dm_u8 local_mac[6], const dm_u8 gw_mac[6],
                        dm_u32 local_ip, dm_u32 gw_ip,
                        dm_u8 mux_id, dm_u32 aggr_proto,
                        dm_u8 *qmap_out, dm_u32 qmap_cap, dm_u32 *qmap_len_out,
                        dm_u8 *arp_reply_out, dm_u32 arp_cap, dm_u32 *arp_len_out) {
    if (qmap_len_out) *qmap_len_out = 0u;
    if (arp_len_out) *arp_len_out = 0u;
    if (!eth || eth_len < 14u || !local_mac || !gw_mac) return 0;

    dm_u16 etype = (dm_u16)(((dm_u16)eth[12] << 8) | eth[13]);

    if (etype == 0x0806u && eth_len >= 42u && arp_reply_out && arp_cap >= 42u) {
        const dm_u8 *arp = eth + 14u;
        dm_u16 htype = (dm_u16)(((dm_u16)arp[0] << 8) | arp[1]);
        dm_u16 ptype = (dm_u16)(((dm_u16)arp[2] << 8) | arp[3]);
        dm_u16 oper = (dm_u16)(((dm_u16)arp[6] << 8) | arp[7]);
        if (htype == 1u && ptype == 0x0800u && arp[4] == 6u && arp[5] == 4u && oper == 1u) {
            dm_u32 spa = ((dm_u32)arp[14] << 24) | ((dm_u32)arp[15] << 16) | ((dm_u32)arp[16] << 8) | arp[17];
            dm_u32 tpa = ((dm_u32)arp[24] << 24) | ((dm_u32)arp[25] << 16) | ((dm_u32)arp[26] << 8) | arp[27];
             
            if (tpa != 0u && tpa != local_ip && (tpa == gw_ip || spa == local_ip)) {
                memcpy(arp_reply_out + 0u, arp + 8u, 6u);   
                memcpy(arp_reply_out + 6u, gw_mac, 6u);     
                arp_reply_out[12] = 0x08u;
                arp_reply_out[13] = 0x06u;
                dm_u8 *r = arp_reply_out + 14u;
                r[0] = 0x00u; r[1] = 0x01u;  
                r[2] = 0x08u; r[3] = 0x00u;  
                r[4] = 6u;    r[5] = 4u;
                r[6] = 0x00u; r[7] = 0x02u;  
                memcpy(r + 8u, gw_mac, 6u);      
                memcpy(r + 14u, arp + 24u, 4u);  
                memcpy(r + 18u, arp + 8u, 6u);   
                memcpy(r + 24u, arp + 14u, 4u);  
                if (arp_len_out) *arp_len_out = 42u;
                return 2;  
            }
        }
        return 0;
    }

    if (etype == 0x0800u && eth_len >= 34u && qmap_out) {
         
        if (eth[0] & 0x01u) return 0;
        const dm_u8 *ip = eth + 14u;
        dm_u32 ip_len = eth_len - 14u;
        if ((ip[0] >> 4) != 4u) return 0;
        dm_u16 tot_len = (dm_u16)(((dm_u16)ip[2] << 8) | ip[3]);
        if (tot_len < 20u || (dm_u32)tot_len > ip_len) return 0;
         
        dm_u32 qlen = (aggr_proto == QCOM_WDA_AGGR_QMAP)
            ? QcomQmapV1Pack(qmap_out, qmap_cap, mux_id, ip, tot_len)
            : QcomQmapV5Pack(qmap_out, qmap_cap, mux_id, ip, tot_len);
        if (qlen == 0u) return 0;
        if (qmap_len_out) *qmap_len_out = qlen;
        return 1;  
    }

    return 0;
}

dm_u32 QcomWwanWrapRxIpv4(const dm_u8 *ip_pkt, dm_u32 ip_len,
                          const dm_u8 local_mac[6], const dm_u8 gw_mac[6],
                          dm_u8 *eth_out, dm_u32 eth_cap) {
    if (!ip_pkt || !local_mac || !gw_mac || !eth_out) return 0u;
    if (ip_len < 20u || ip_len > 1500u || (ip_pkt[0] >> 4) != 4u) return 0u;
    if (14u + ip_len > eth_cap) return 0u;
    memcpy(eth_out + 0u, local_mac, 6u);
    memcpy(eth_out + 6u, gw_mac, 6u);
    eth_out[12] = 0x08u;
    eth_out[13] = 0x00u;
    memcpy(eth_out + 14u, ip_pkt, ip_len);
    return 14u + ip_len;
}

int QcomDmsDecodeImei(const dm_u8 *buf, dm_u32 len, char *imei_out, dm_u32 cap) {
    QCOM_QMI_MSG q;
    if (!imei_out || cap == 0u) return 0;
    imei_out[0] = '\0';
    if (!QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE || q.MsgId != QCOM_DMS_GET_IDS) {
        return 0;
    }
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    int got = 0;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x11u && tlv.Len > 0) {
            dm_u32 n = tlv.Len < cap - 1u ? tlv.Len : cap - 1u;
            memcpy(imei_out, tlv.Val, n);
            imei_out[n] = '\0';
            got = 1;
        }
    }
    return got;
}

dm_u32 QcomUimBuildReadTransparent(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id,
                                   dm_u8 session_type, dm_u16 file_id,
                                   const dm_u8 *path, dm_u8 path_len) {
    if (!buf || path_len > 16u) return 0u;
    dm_u8 sess[2] = { session_type, 0u };
    dm_u8 fdesc[3 + 16];
    fdesc[0] = (dm_u8)(file_id & 0xFFu);
    fdesc[1] = (dm_u8)((file_id >> 8) & 0xFFu);
    fdesc[2] = path_len;
    if (path && path_len > 0u) memcpy(fdesc + 3u, path, path_len);
    dm_u8 rinfo[4] = { 0u, 0u, 0u, 0u };  

    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_UIM_READ_TRANSPARENT);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, sess, 2u);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x02u, fdesc, (dm_u16)(3u + path_len));
    pos = QcomQmiAddTlv(buf, cap, pos, 0x03u, rinfo, 4u);
    if (pos) QcomQmiFinish(buf, pos);
    return pos;
}

int QcomUimDecodeReadTransparent(const dm_u8 *buf, dm_u32 len,
                                 dm_u8 *data_out, dm_u32 cap, dm_u32 *len_out) {
    QCOM_QMI_MSG q;
    if (len_out) *len_out = 0u;
    if (!data_out || !QcomQmiDecode(buf, len, &q) || q.Flags != QCOM_QMI_RESPONSE ||
        q.MsgId != QCOM_UIM_READ_TRANSPARENT) {
        return 0;
    }
    dm_u16 qres = 1u;
    dm_u32 cur = 0;
    QCOM_QMI_TLV tlv;
    int got = 0;
    while (QcomQmiTlvNext(q.Tlvs, q.TlvLen, &cur, &tlv)) {
        if (tlv.Type == 0x02u && tlv.Len == 4u) {
            qres = rd16(tlv.Val);
        } else if (tlv.Type == 0x11u && tlv.Len >= 2u) {
            dm_u16 dlen = rd16(tlv.Val);
            if ((dm_u32)dlen + 2u <= tlv.Len) {
                dm_u32 n = dlen <= cap ? (dm_u32)dlen : cap;
                memcpy(data_out, tlv.Val + 2u, n);
                if (len_out) *len_out = n;
                got = 1;
            }
        }
    }
    return (qres == 0u && got) ? 1 : 0;
}

void QcomUimDecodeIccidBcd(const dm_u8 *bcd, dm_u32 bcd_len, char *out, dm_u32 cap) {
    if (!out || cap == 0u) return;
    dm_u32 k = 0;
    for (dm_u32 i = 0; i < bcd_len && k + 1u < cap; i++) {
        dm_u8 lo = (dm_u8)(bcd[i] & 0x0Fu);
        dm_u8 hi = (dm_u8)((bcd[i] >> 4) & 0x0Fu);
        if (lo <= 9u && k + 1u < cap) out[k++] = (char)('0' + lo);
        if (hi <= 9u && k + 1u < cap) out[k++] = (char)('0' + hi);
    }
    out[k] = '\0';
}

void QcomUimDecodeImsiBcd(const dm_u8 *bcd, dm_u32 bcd_len, char *out, dm_u32 cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!bcd || bcd_len < 2u) return;
    dm_u32 nbytes = bcd[0];
    if (nbytes + 1u > bcd_len) nbytes = bcd_len - 1u;
    dm_u32 k = 0;
     
    dm_u8 d0 = (dm_u8)((bcd[1] >> 4) & 0x0Fu);
    if (d0 <= 9u && k + 1u < cap) out[k++] = (char)('0' + d0);
    for (dm_u32 i = 2u; i <= nbytes && k + 1u < cap; i++) {
        dm_u8 lo = (dm_u8)(bcd[i] & 0x0Fu);
        dm_u8 hi = (dm_u8)((bcd[i] >> 4) & 0x0Fu);
        if (lo <= 9u && k + 1u < cap) out[k++] = (char)('0' + lo);
        if (hi <= 9u && k + 1u < cap) out[k++] = (char)('0' + hi);
    }
    out[k] = '\0';
}

dm_u32 QcomUimBuildSwitchSlot(dm_u8 *buf, dm_u32 cap, dm_u16 txn_id, dm_u8 logical_slot, dm_u32 physical_slot) {
    dm_u8 p_le[4] = {
        (dm_u8)(physical_slot & 0xFFu),
        (dm_u8)((physical_slot >> 8) & 0xFFu),
        (dm_u8)((physical_slot >> 16) & 0xFFu),
        (dm_u8)((physical_slot >> 24) & 0xFFu)
    };
    dm_u32 pos = QcomQmiBegin(buf, cap, QCOM_QMI_REQUEST, txn_id, QCOM_UIM_SWITCH_SLOT);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x01u, &logical_slot, 1u);
    pos = QcomQmiAddTlv(buf, cap, pos, 0x02u, p_le, 4u);
    if (pos) QcomQmiFinish(buf, pos);
    return pos;
}
