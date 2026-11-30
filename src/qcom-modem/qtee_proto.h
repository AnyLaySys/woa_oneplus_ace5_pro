#ifndef QCOM_MODEM_QTEE_PROTO_H
#define QCOM_MODEM_QTEE_PROTO_H

#include "abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QCOM_QTEE_UID_REG_LISTENER_CBO  87u
#define QCOM_QTEE_UID_PFM               119u
#define QCOM_QTEE_UID_QWESC_SVC102      102u
#define QCOM_QTEE_UID_MODEM_124         124u

#define QCOM_QTEE_LISTENER_FS           0x000Au    
#define QCOM_QTEE_LISTENER_RPMB         0x2000u    
#define QCOM_QTEE_LISTENER_GPFS         0x7000u    

#define QCOM_QTEE_SHM_SIZE_FS           20480u     
#define QCOM_QTEE_SHM_SIZE_RPMB         20480u     
#define QCOM_QTEE_SHM_SIZE_GPFS         516096u    

#define QCOM_RPMB_FRAME_SIZE            512u
#define QCOM_RPMB_CMD_INIT              0x101u
#define QCOM_RPMB_CMD_READ              0x102u
#define QCOM_RPMB_CMD_WRITE             0x103u
#define QCOM_RPMB_CMD_PARTITION         0x104u
#define QCOM_RPMB_DEV_TYPE_UFS          9u

#define QCOM_RPMB_REQ_KEY_PROVISION     0x0001u
#define QCOM_RPMB_REQ_READ_WR_COUNTER   0x0002u
#define QCOM_RPMB_REQ_AUTH_WRITE        0x0003u
#define QCOM_RPMB_REQ_AUTH_READ         0x0004u
#define QCOM_RPMB_REQ_READ_RESULT       0x0005u

typedef struct {
    dm_u32 NumSectors;      
    dm_u32 RelWrCount;      
    dm_u32 DevType;         
} QCOM_RPMB_INFO;

typedef struct {
    dm_u32 InitCalls;
    dm_u32 ReadCalls;
    dm_u32 ReadFrames;
    dm_u32 RejectedWrites;
    dm_u32 Errors;
} QCOM_RPMB_STATS;

typedef int (*QCOM_RPMB_IO_FN)(
    void *ctx,
    const dm_u8 *req_frame512,
    dm_u8 *resp_buf,
    dm_u32 resp_frames);

int QcomRpmbFrameIsReadOnly(const dm_u8 *frame512);

int QcomRpmbDispatch(
    dm_u8 *buf,
    dm_u32 buf_len,
    const QCOM_RPMB_INFO *info,
    QCOM_RPMB_IO_FN io_fn,
    void *io_ctx,
    QCOM_RPMB_STATS *stats);

#define QCOM_MEMFS_MAX_FILES            32u
#define QCOM_MEMFS_MAX_FDS              16u
#define QCOM_MEMFS_MAX_DIRS             4u
#define QCOM_MEMFS_NAME_MAX             128u

typedef struct {
    char Name[QCOM_MEMFS_NAME_MAX];
    const dm_u8 *Data;
    dm_u32 Size;
} QCOM_MEMFS_FILE;

typedef struct {
    dm_u32 Used;
    dm_u32 FileIdx;
    dm_u32 Pos;
} QCOM_MEMFS_FD;

typedef struct {
    dm_u32 Used;
    dm_u32 NextIdx;
} QCOM_MEMFS_DIR;

typedef struct {
    dm_u32 FileCount;
    QCOM_MEMFS_FILE Files[QCOM_MEMFS_MAX_FILES];
    QCOM_MEMFS_FD Fds[QCOM_MEMFS_MAX_FDS];
    QCOM_MEMFS_DIR Dirs[QCOM_MEMFS_MAX_DIRS];
    dm_i32 LastErrno;
    dm_u32 FsCalls;
    dm_u32 GpfsCalls;
    dm_u32 ReadBytes;
    dm_u32 RejectedWrites;
} QCOM_MEMFS;

void QcomMemfsInit(QCOM_MEMFS *fs);
int QcomMemfsAddFile(QCOM_MEMFS *fs, const char *name, const dm_u8 *data, dm_u32 size);
int QcomMemfsFindFile(const QCOM_MEMFS *fs, const char *raw_path);
int QcomMemfsIsDirPath(const char *raw_path);

int QcomFsDispatch(QCOM_MEMFS *fs, dm_u8 *buf, dm_u32 buf_len);
int QcomGpfsDispatch(QCOM_MEMFS *fs, dm_u8 *buf, dm_u32 buf_len);

#define QCOM_LXCOM_REQUEST              1u
#define QCOM_LXCOM_SUCCESS              2u
#define QCOM_LXCOM_ERROR                3u
#define QCOM_LXCOM_CLOSE                4u

typedef struct {
    dm_u32 Size;
    dm_u32 Type;
    dm_u32 InvokeId;
    dm_i32 Handle;
    dm_i32 Op;
    dm_i32 Counts;
    dm_u32 NumIb;
    dm_u32 NumOb;
    dm_u32 NumIo;
    dm_u32 NumOo;
    const dm_u8 *Ib0;
    dm_u32 Ib0Len;
    dm_u32 Ob0Max;
} QCOM_LXCOM_REQ;

int QcomLxcomParseReq(const dm_u8 *pkt, dm_u32 len, QCOM_LXCOM_REQ *out);
dm_u32 QcomLxcomBuildErr(dm_u8 *out, dm_u32 cap, dm_u32 invoke_id, dm_i32 err);
dm_u32 QcomLxcomBuildSuccObj(dm_u8 *out, dm_u32 cap, dm_u32 invoke_id, dm_u16 obj_flags, dm_u16 obj_handle);
dm_u32 QcomLxcomBuildSuccBuf(dm_u8 *out, dm_u32 cap, dm_u32 invoke_id, const dm_u8 *buf, dm_u32 len);

#define QCOM_QTEELS_MAX_PAYLOAD         1024u
#define QCOM_QTEELS_MAX_IND_LEN         1052u  

typedef struct {
    dm_u16 QmiTxn;
    dm_u16 MsgId;
    dm_u32 Field0;
    dm_u16 Transaction;
    dm_u8 Secure;
    dm_u8 HasTransaction;
    dm_u8 HasSecure;
    dm_u8 BlobTag;
    const dm_u8 *Payload;
    dm_u32 PayloadLen;
} QCOM_QTEELS_REQ;

int QcomQteelsParseReq(const dm_u8 *qmi_pkt, dm_u32 qmi_len, QCOM_QTEELS_REQ *out);
dm_u32 QcomQteelsBuildInd(
    dm_u8 *out,
    dm_u32 cap,
    dm_u16 qmi_txn,
    dm_u16 msg_id,
    dm_u32 status,
    dm_u16 transaction,
    dm_u8 secure,
    const dm_u8 *payload,
    dm_u32 payload_len);

#ifdef __cplusplus
}
#endif

#endif
