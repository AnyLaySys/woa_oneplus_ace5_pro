#include "modem.h"

#define QCOM_SCM_FN_SHM_BRIDGE_ENABLE   0x42000C1CULL
#define QCOM_SCM_FN_SHM_BRIDGE_DELETE   0x42000C1DULL
#define QCOM_SCM_FN_SHM_BRIDGE_CREATE   0x42000C1EULL
#define QCOM_SCM_FN_SMCINVOKE_CB_RSP    0x72000601ULL
#define QCOM_SCM_FN_SMCINVOKE_INVOKE    0x72000602ULL
#define QCOM_SCM_FN_QSEOS_DEREG_LISTENER 0x72000202ULL  
#define QCOM_SCM_ARGINFO_QSEOS_DEREG    0x0001ULL       

#define QCOM_SCM_ARGINFO_SHM_CREATE     0x0004ULL  
#define QCOM_SCM_ARGINFO_SHM_DELETE     0x0001ULL  
#define QCOM_SCM_ARGINFO_SMCINVOKE      0x0224ULL  
#define QCOM_SCM_ARGINFO_CB_RSP         0x0022ULL  

#define QCOM_SCM_VMID_HLOS              0x03ULL
#define QCOM_SCM_PERM_RW                0x06ULL
#define QCOM_SHM_BRIDGE_NUM_VM_SHIFT    9u
#define SHMBRIDGE_RESULT_NOTSUPP        4

#define QTEE_OBJ_NULL                   0u
#define QTEE_OBJ_ROOT                   1u
#define QTEE_OBJ_NS_BIT                 0x80000000u
#define QTEE_OBJ_PRIMORDIAL             QTEE_OBJ_NS_BIT
#define QTEE_OBJ_OP_MASK                0xFFFFu
#define QTEE_OBJ_OP_RETAIN              0xFFFEu
#define QTEE_OBJ_OP_RELEASE             0xFFFFu

#define QTEE_ROOT_OP_REG_WITH_CRED      5u
#define QTEE_CLIENT_ENV_OP_OPEN         0u
#define QTEE_FEATURE_VER_UID            2033u
#define QTEE_FEATURE_VER_OP_GET         0u
#define QTEE_FEATURE_VER_QTEE_ID        10u

#define QTEE_PRIM_OP_MAP_REGION         0u
#define QTEE_PRIM_OP_YIELD              1u
#define QTEE_PRIM_OP_SLEEP              2u

#define QTEE_LISTENER_OP_REQUEST        0u
#define QTEE_LISTENER_OP_WAIT           1u

#define QTEE_RESULT_INBOUND_REQ_NEEDED  3ULL

#define QTEE_MSG_OK                     0u
#define QTEE_MSG_ERROR                  1u
#define QTEE_MSG_ERROR_INVALID          2u
#define QTEE_MSG_ERROR_UNAVAIL          ((ULONG)-96)
#define QTEE_MSG_ERROR_TIMEOUT          ((ULONG)-103)

#define QTEE_INBUF_SIZE                 (4u * PAGE_SIZE)  
#define QTEE_OUTBUF_SIZE                PAGE_SIZE         
#define QTEE_MAX_LISTENERS              8u
#define QTEE_MAX_PENDING_CBS            8u
#define QTEE_MAX_SHM_SIZE               (520u * 1024u)
#define QTEE_POOL_TAG                   'eetQ'

#pragma pack(push, 1)
typedef union {
    struct {
        dm_u32 Offset;
        dm_u32 Size;
    } b;
    dm_u32 Obj;
} QTEE_MSG_ARG;

typedef struct {
    dm_u32 Cxt;
    dm_u32 Op;
    dm_u32 Counts;
    QTEE_MSG_ARG Args[1];
} QTEE_MSG_INVOKE;

typedef struct {
    dm_u32 Result;
    dm_u32 Cxt;
    dm_u32 Op;
    dm_u32 Counts;
    QTEE_MSG_ARG Args[1];
} QTEE_MSG_CALLBACK;

typedef struct {
    dm_u64 Paddr;
    dm_u64 Len;
    dm_u32 Perms;
} QTEE_MAPPING_INFO;
#pragma pack(pop)

C_ASSERT(sizeof(QTEE_MSG_ARG) == 8);
C_ASSERT(FIELD_OFFSET(QTEE_MSG_INVOKE, Args) == 12);
C_ASSERT(FIELD_OFFSET(QTEE_MSG_CALLBACK, Args) == 16);
C_ASSERT(sizeof(QTEE_MAPPING_INFO) == 20);

typedef struct {
    PUCHAR Vaddr;
    ULONGLONG Paddr;
    ULONG Size;
    ULONGLONG ShmHandle;
    BOOLEAN ShmBridged;
} QTEE_DMA_BUF;

typedef struct {
    BOOLEAN Used;
    BOOLEAN Registered;
    ULONG ListenerId;
    ULONG CboObjId;
    ULONG MemObjId;
    QTEE_DMA_BUF Shm;
} QTEE_LISTENER_SLOT;

typedef struct {
    BOOLEAN Used;
    BOOLEAN Dispatched;
    BOOLEAN Completed;
    ULONG CbId;
    ULONG ListenerId;
    ULONG ShmSlot;
    ULONG Op;
    ULONG ShmSize;
    LONG QteeResult;
    KEVENT DoneEvent;
} QTEE_PENDING_CB;

typedef struct {
    volatile LONG LockInit;
    KSPIN_LOCK Lock;
    KMUTEX InvokeMutex;
    KEVENT CbAvailEvent;
    BOOLEAN Ready;
    BOOLEAN ShmBridgeEnabled;
    LONG ShmBridgeEnableRet;
    LONG ShmBridgeCreateRet;
    ULONG ClientEnvId;
    ULONG RegObjId;
    ULONG QteeVersion;
    ULONG NextLocalObjId;
    ULONG NextCbId;
    QTEE_DMA_BUF InBuf;
    QTEE_DMA_BUF OutBuf;
    QTEE_LISTENER_SLOT Listeners[QTEE_MAX_LISTENERS];
    QTEE_PENDING_CB PendingCbs[QTEE_MAX_PENDING_CBS];
} QTEE_STATE;

static QTEE_STATE gQtee;

static __forceinline ULONG AlignUp8(ULONG v) {
    return (v + 7u) & ~7u;
}

static __forceinline ULONG AlignUpPage(ULONG v) {
    return (v + (PAGE_SIZE - 1u)) & ~(PAGE_SIZE - 1u);
}

static VOID QteeEnsureLocks(VOID) {
    if (InterlockedCompareExchange(&gQtee.LockInit, 1, 0) == 0) {
        KeInitializeSpinLock(&gQtee.Lock);
        KeInitializeMutex(&gQtee.InvokeMutex, 0);
        KeInitializeEvent(&gQtee.CbAvailEvent, NotificationEvent, FALSE);
        gQtee.NextLocalObjId = QTEE_OBJ_NS_BIT + 1u;
        gQtee.NextCbId = 1u;
        InterlockedExchange(&gQtee.LockInit, 2);
    } else {
        while (InterlockedCompareExchange(&gQtee.LockInit, 2, 2) != 2) {
            LARGE_INTEGER d;
            d.QuadPart = -10000LL;
            KeDelayExecutionThread(KernelMode, FALSE, &d);
        }
    }
}

static VOID QteeSleepMs(ULONG ms) {
    LARGE_INTEGER delay;
    delay.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
}

static NTSTATUS QteeAllocDmaBuf(ULONG size, BOOLEAN use_shm_bridge, QTEE_DMA_BUF *out, LONG *bridge_ret_out) {
    RtlZeroMemory(out, sizeof(*out));
    ULONG aligned = AlignUpPage(size);
    if (aligned == 0 || aligned > QTEE_MAX_SHM_SIZE) {
        return STATUS_INVALID_PARAMETER;
    }

    PHYSICAL_ADDRESS low = { .QuadPart = 0 };
    PHYSICAL_ADDRESS high = { .QuadPart = 0xFFFFFFFFULL };
    PHYSICAL_ADDRESS boundary = { .QuadPart = 0 };
    PUCHAR va = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(aligned, low, high, boundary, MmNonCached);
    if (!va) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(va, aligned);
    ULONGLONG pa = (ULONGLONG)MmGetPhysicalAddress(va).QuadPart;
    KeMemoryBarrier();

    out->Vaddr = va;
    out->Paddr = pa;
    out->Size = aligned;

    if (use_shm_bridge) {
        ULONGLONG a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        ULONGLONG pfn_ns = pa | QCOM_SCM_PERM_RW;
        ULONGLONG ipfn_s = pa | QCOM_SCM_PERM_RW;
        ULONGLONG sz_flags = (ULONGLONG)aligned | (1ULL << QCOM_SHM_BRIDGE_NUM_VM_SHIFT);
        NTSTATUS st = QcomScmCall4(
            QCOM_SCM_FN_SHM_BRIDGE_CREATE,
            QCOM_SCM_ARGINFO_SHM_CREATE,
            pfn_ns, ipfn_s, sz_flags, QCOM_SCM_VMID_HLOS,
            &a0, &a1, &a2, &a3);
        if (bridge_ret_out) {
            *bridge_ret_out = NT_SUCCESS(st) ? (LONG)a1 : (LONG)a0;
        }
        if (!NT_SUCCESS(st) || a1 != 0ULL) {
            MmFreeContiguousMemorySpecifyCache(va, aligned, MmNonCached);
            RtlZeroMemory(out, sizeof(*out));
            return STATUS_UNSUCCESSFUL;
        }
        out->ShmHandle = a2;
        out->ShmBridged = TRUE;
    }
    return STATUS_SUCCESS;
}

static VOID QteeFreeDmaBuf(QTEE_DMA_BUF *buf) {
    if (!buf->Vaddr) return;
    if (buf->ShmBridged) {
        ULONGLONG a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        (VOID)QcomScmCall4(
            QCOM_SCM_FN_SHM_BRIDGE_DELETE,
            QCOM_SCM_ARGINFO_SHM_DELETE,
            buf->ShmHandle, 0, 0, 0,
            &a0, &a1, &a2, &a3);
    }
    MmFreeContiguousMemorySpecifyCache(buf->Vaddr, buf->Size, MmNonCached);
    RtlZeroMemory(buf, sizeof(*buf));
}

static BOOLEAN QteeFindListenerByMemObj(ULONG mem_obj_id, ULONGLONG *paddr_out, ULONG *size_out) {
    KIRQL irql;
    BOOLEAN found = FALSE;
    KeAcquireSpinLock(&gQtee.Lock, &irql);
    for (ULONG i = 0; i < QTEE_MAX_LISTENERS; i++) {
        if (gQtee.Listeners[i].Used && gQtee.Listeners[i].MemObjId == mem_obj_id) {
            if (paddr_out) *paddr_out = gQtee.Listeners[i].Shm.Paddr;
            if (size_out) *size_out = gQtee.Listeners[i].Shm.Size;
            found = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);
    return found;
}

static BOOLEAN QteeFindListenerByCbo(ULONG cbo_id, ULONG *slot_out, ULONG *listener_id_out, ULONG *shm_size_out) {
    KIRQL irql;
    BOOLEAN found = FALSE;
    KeAcquireSpinLock(&gQtee.Lock, &irql);
    for (ULONG i = 0; i < QTEE_MAX_LISTENERS; i++) {
        if (gQtee.Listeners[i].Used && gQtee.Listeners[i].CboObjId == cbo_id) {
            if (slot_out) *slot_out = i;
            if (listener_id_out) *listener_id_out = gQtee.Listeners[i].ListenerId;
            if (shm_size_out) *shm_size_out = gQtee.Listeners[i].Shm.Size;
            found = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);
    return found;
}

static LONG QteeDispatchUserListenerCb(ULONG slot, ULONG listener_id, ULONG op, ULONG shm_size) {
    KIRQL irql;
    QTEE_PENDING_CB *cb = NULL;
    ULONG cb_id = 0;

    KeAcquireSpinLock(&gQtee.Lock, &irql);
    for (ULONG i = 0; i < QTEE_MAX_PENDING_CBS; i++) {
        if (!gQtee.PendingCbs[i].Used) {
            cb = &gQtee.PendingCbs[i];
            cb->Used = TRUE;
            cb->Dispatched = FALSE;
            cb->Completed = FALSE;
            cb->CbId = gQtee.NextCbId++;
            if (cb->CbId == 0) cb->CbId = gQtee.NextCbId++;
            cb->ListenerId = listener_id;
            cb->ShmSlot = slot;
            cb->Op = op;
            cb->ShmSize = shm_size;
            cb->QteeResult = (LONG)QTEE_MSG_ERROR;
            KeInitializeEvent(&cb->DoneEvent, NotificationEvent, FALSE);
            cb_id = cb->CbId;
            KeSetEvent(&gQtee.CbAvailEvent, IO_NO_INCREMENT, FALSE);
            break;
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);

    if (!cb) {
        return (LONG)QTEE_MSG_ERROR_UNAVAIL;
    }

    LARGE_INTEGER timeout;
    timeout.QuadPart = -150000000LL;  
    NTSTATUS wst = KeWaitForSingleObject(&cb->DoneEvent, Executive, KernelMode, FALSE, &timeout);

    LONG res = (LONG)QTEE_MSG_ERROR_TIMEOUT;
    KeAcquireSpinLock(&gQtee.Lock, &irql);
    if (cb->Used && cb->CbId == cb_id) {
        if (wst == STATUS_SUCCESS && cb->Completed) {
            res = cb->QteeResult;
        }
        cb->Used = FALSE;
        cb->Dispatched = FALSE;
        cb->Completed = FALSE;
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);
    return res;
}

static VOID QteeHandleCallback(PUCHAR out_buf, ULONG out_size, QCOM_MODEM_QTEE_INVOKE_REP *rep) {
    QTEE_MSG_CALLBACK *cb = (QTEE_MSG_CALLBACK *)out_buf;
    ULONG cxt = cb->Cxt;
    ULONG op = cb->Op & QTEE_OBJ_OP_MASK;
    ULONG counts = cb->Counts;
    ULONG n_ib = counts & 0xFu;
    ULONG n_ob = (counts >> 4) & 0xFu;
    ULONG n_io = (counts >> 8) & 0xFu;
    ULONG n_oo = (counts >> 12) & 0xFu;
    ULONG n_total = n_ib + n_ob + n_io + n_oo;

    if (rep) {
        rep->CbCount++;
        rep->LastCbCxt = cxt;
        rep->LastCbOp = cb->Op;
        rep->LastCbCounts = counts;
    }

    if (FIELD_OFFSET(QTEE_MSG_CALLBACK, Args) + n_total * sizeof(QTEE_MSG_ARG) > out_size) {
        cb->Result = QTEE_MSG_ERROR_INVALID;
        if (rep) rep->LastCbResult = (dm_i32)cb->Result;
        return;
    }

    if (op == QTEE_OBJ_OP_RETAIN || op == QTEE_OBJ_OP_RELEASE) {
        cb->Result = QTEE_MSG_OK;
        if (rep) rep->LastCbResult = 0;
        return;
    }

    if (cxt == QTEE_OBJ_PRIMORDIAL) {
        if (op == QTEE_PRIM_OP_YIELD) {
            LARGE_INTEGER zero;
            zero.QuadPart = 0;
            KeDelayExecutionThread(KernelMode, FALSE, &zero);
            cb->Result = QTEE_MSG_OK;
            if (rep) rep->LastCbResult = 0;
            return;
        }
        if (op == QTEE_PRIM_OP_SLEEP) {
            if (n_ib == 1u &&
                cb->Args[0].b.Size >= sizeof(ULONG) &&
                cb->Args[0].b.Offset + sizeof(ULONG) <= out_size) {
                ULONG ms = *(ULONG *)(out_buf + cb->Args[0].b.Offset);
                if (ms > 5000u) ms = 5000u;
                QteeSleepMs(ms);
                cb->Result = QTEE_MSG_OK;
            } else {
                cb->Result = QTEE_MSG_ERROR_INVALID;
            }
            if (rep) rep->LastCbResult = (dm_i32)cb->Result;
            return;
        }
        if (op == QTEE_PRIM_OP_MAP_REGION) {
            if (n_ib == 0u && n_ob == 1u && n_io == 1u && n_oo == 1u &&
                cb->Args[0].b.Size >= sizeof(QTEE_MAPPING_INFO) &&
                cb->Args[0].b.Offset + sizeof(QTEE_MAPPING_INFO) <= out_size) {
                ULONG mem_id = cb->Args[1].Obj;
                ULONGLONG pa = 0;
                ULONG sz = 0;
                if (QteeFindListenerByMemObj(mem_id, &pa, &sz)) {
                    KIRQL irql;
                    KeAcquireSpinLock(&gQtee.Lock, &irql);
                    ULONG map_id = gQtee.NextLocalObjId++;
                    KeReleaseSpinLock(&gQtee.Lock, irql);

                    QTEE_MAPPING_INFO *mi = (QTEE_MAPPING_INFO *)(out_buf + cb->Args[0].b.Offset);
                    mi->Paddr = pa;
                    mi->Len = sz;
                    mi->Perms = (dm_u32)QCOM_SCM_PERM_RW;
                    cb->Args[0].b.Size = sizeof(QTEE_MAPPING_INFO);
                    cb->Args[2].Obj = map_id;
                    cb->Result = QTEE_MSG_OK;
                    if (rep) rep->LastCbResult = 0;
                    return;
                }
            }
            cb->Result = QTEE_MSG_ERROR_INVALID;
            if (rep) rep->LastCbResult = (dm_i32)cb->Result;
            return;
        }
        cb->Result = QTEE_MSG_ERROR_INVALID;
        if (rep) rep->LastCbResult = (dm_i32)cb->Result;
        return;
    }

    if (QteeFindListenerByMemObj(cxt, NULL, NULL)) {
        cb->Result = QTEE_MSG_ERROR_INVALID;
        if (rep) rep->LastCbResult = (dm_i32)cb->Result;
        return;
    }

    ULONG slot = 0, lid = 0, shm_size = 0;
    if (QteeFindListenerByCbo(cxt, &slot, &lid, &shm_size)) {
        if (op == QTEE_LISTENER_OP_WAIT) {
            QteeSleepMs(1);
            cb->Result = QTEE_MSG_OK;
            if (rep) rep->LastCbResult = 0;
            return;
        }
        if (op == QTEE_LISTENER_OP_REQUEST) {
             
            if (n_ob >= 1u) {
                cb->Args[n_ib + 0u].b.Size = 0u;
            }
            if (n_ob >= 2u &&
                cb->Args[n_ib + 1u].b.Size >= sizeof(ULONG) &&
                cb->Args[n_ib + 1u].b.Offset + sizeof(ULONG) <= out_size) {
                *(ULONG *)(out_buf + cb->Args[n_ib + 1u].b.Offset) = 0u;
                cb->Args[n_ib + 1u].b.Size = sizeof(ULONG);
            }
            for (ULONG i = 0; i < n_oo; i++) {
                cb->Args[n_ib + n_ob + n_io + i].Obj = QTEE_OBJ_NULL;
            }

            LONG res = QteeDispatchUserListenerCb(slot, lid, op, shm_size);
            cb->Result = (dm_u32)res;
            if (rep) rep->LastCbResult = (dm_i32)cb->Result;
            return;
        }
        cb->Result = QTEE_MSG_ERROR_INVALID;
        if (rep) rep->LastCbResult = (dm_i32)cb->Result;
        return;
    }

    cb->Result = QTEE_MSG_ERROR_UNAVAIL;
    if (rep) rep->LastCbResult = (dm_i32)cb->Result;
}

static NTSTATUS QteeInvokeInternal(const QCOM_MODEM_QTEE_INVOKE_REQ *req, QCOM_MODEM_QTEE_INVOKE_REP *rep) {
    RtlZeroMemory(rep, sizeof(*rep));
    if (req->NumIb > QCOM_MODEM_QTEE_MAX_ARGS ||
        req->NumOb > QCOM_MODEM_QTEE_MAX_ARGS ||
        req->NumIo > QCOM_MODEM_QTEE_MAX_ARGS ||
        req->NumOo > QCOM_MODEM_QTEE_MAX_ARGS) {
        rep->NtStatus = (dm_i32)STATUS_INVALID_PARAMETER;
        return STATUS_INVALID_PARAMETER;
    }

    ULONG ib_total = 0;
    ULONG ob_total = 0;
    for (ULONG i = 0; i < req->NumIb; i++) {
        if (req->IbLen[i] > QCOM_MODEM_QTEE_MAX_DATA || ib_total + req->IbLen[i] > QCOM_MODEM_QTEE_MAX_DATA) {
            rep->NtStatus = (dm_i32)STATUS_INVALID_PARAMETER;
            return STATUS_INVALID_PARAMETER;
        }
        ib_total += req->IbLen[i];
    }
    for (ULONG i = 0; i < req->NumOb; i++) {
        if (req->ObMaxLen[i] > QCOM_MODEM_QTEE_MAX_DATA || ob_total + req->ObMaxLen[i] > QCOM_MODEM_QTEE_MAX_DATA) {
            rep->NtStatus = (dm_i32)STATUS_INVALID_PARAMETER;
            return STATUS_INVALID_PARAMETER;
        }
        ob_total += req->ObMaxLen[i];
    }

    ULONG n_total = req->NumIb + req->NumOb + req->NumIo + req->NumOo;
    ULONG hdr_end = AlignUp8((ULONG)FIELD_OFFSET(QTEE_MSG_INVOKE, Args) + n_total * (ULONG)sizeof(QTEE_MSG_ARG));
    ULONG msg_need = hdr_end;
    for (ULONG i = 0; i < req->NumIb; i++) msg_need += AlignUp8(req->IbLen[i]);
    for (ULONG i = 0; i < req->NumOb; i++) msg_need += AlignUp8(req->ObMaxLen[i]);
    if (msg_need > QTEE_INBUF_SIZE) {
        rep->NtStatus = (dm_i32)STATUS_INVALID_PARAMETER;
        rep->Reserved = (1u << 28);
        return STATUS_INVALID_PARAMETER;
    }

    KeWaitForSingleObject(&gQtee.InvokeMutex, Executive, KernelMode, FALSE, NULL);

    NTSTATUS st = STATUS_SUCCESS;
    LONG b_ret = 0;
    if (!gQtee.InBuf.Vaddr) {
        st = QteeAllocDmaBuf(QTEE_INBUF_SIZE, gQtee.ShmBridgeEnabled, &gQtee.InBuf, &b_ret);
        if (!NT_SUCCESS(st)) {
            rep->NtStatus = (dm_i32)st;
            rep->ScmRet = (dm_i32)b_ret;
            rep->Reserved = (1u << 28);
            KeReleaseMutex(&gQtee.InvokeMutex, FALSE);
            return st;
        }
    }
    if (!gQtee.OutBuf.Vaddr) {
        st = QteeAllocDmaBuf(QTEE_OUTBUF_SIZE, gQtee.ShmBridgeEnabled, &gQtee.OutBuf, &b_ret);
        if (!NT_SUCCESS(st)) {
            rep->NtStatus = (dm_i32)st;
            rep->ScmRet = (dm_i32)b_ret;
            rep->Reserved = (2u << 28);
            KeReleaseMutex(&gQtee.InvokeMutex, FALSE);
            return st;
        }
    }

    QTEE_DMA_BUF *in_buf = &gQtee.InBuf;
    QTEE_DMA_BUF *out_buf = &gQtee.OutBuf;
    RtlZeroMemory(in_buf->Vaddr, in_buf->Size);
    RtlZeroMemory(out_buf->Vaddr, out_buf->Size);

    QTEE_MSG_INVOKE *msg = (QTEE_MSG_INVOKE *)in_buf->Vaddr;
    msg->Cxt = req->ObjId;
    msg->Op = req->Op;
    msg->Counts = (req->NumIb & 0xFu) |
                  ((req->NumOb & 0xFu) << 4) |
                  ((req->NumIo & 0xFu) << 8) |
                  ((req->NumOo & 0xFu) << 12);

    ULONG offset = hdr_end;
    ULONG src_pos = 0;
    ULONG arg_idx = 0;
    for (ULONG i = 0; i < req->NumIb; i++, arg_idx++) {
        msg->Args[arg_idx].b.Offset = offset;
        msg->Args[arg_idx].b.Size = req->IbLen[i];
        if (req->IbLen[i] > 0) {
            RtlCopyMemory(in_buf->Vaddr + offset, req->Data + src_pos, req->IbLen[i]);
        }
        src_pos += req->IbLen[i];
        offset += AlignUp8(req->IbLen[i]);
    }
    for (ULONG i = 0; i < req->NumOb; i++, arg_idx++) {
        msg->Args[arg_idx].b.Offset = offset;
        msg->Args[arg_idx].b.Size = req->ObMaxLen[i];
        offset += AlignUp8(req->ObMaxLen[i]);
    }
    for (ULONG i = 0; i < req->NumIo; i++, arg_idx++) {
        msg->Args[arg_idx].Obj = req->InObj[i];
    }
    for (ULONG i = 0; i < req->NumOo; i++, arg_idx++) {
        msg->Args[arg_idx].Obj = QTEE_OBJ_NULL;
    }
    KeMemoryBarrier();

    BOOLEAN is_cb_rsp = FALSE;
    ULONGLONG a0 = 0, a1 = 0, a2 = 0, a3 = 0;
    ULONG total_wq_sleeps = 0, total_wq_timeouts = 0, last_wq_ctx = 0;

    for (ULONG cb_iter = 0; cb_iter < 256u; cb_iter++) {
        ULONG wqs = 0, wqt = 0, wqc = 0;
        ULONG step_tag = is_cb_rsp ? 4u : 3u;
        if (!is_cb_rsp) {
            st = QcomScmCall4Ex(
                QCOM_SCM_FN_SMCINVOKE_INVOKE,
                QCOM_SCM_ARGINFO_SMCINVOKE,
                in_buf->Paddr, in_buf->Size,
                out_buf->Paddr, out_buf->Size,
                &a0, &a1, &a2, &a3,
                &wqs, &wqt, &wqc);
        } else {
            st = QcomScmCall4Ex(
                QCOM_SCM_FN_SMCINVOKE_CB_RSP,
                QCOM_SCM_ARGINFO_CB_RSP,
                out_buf->Paddr, out_buf->Size,
                0, 0,
                &a0, &a1, &a2, &a3,
                &wqs, &wqt, &wqc);
        }
        total_wq_sleeps += wqs;
        total_wq_timeouts += wqt;
        if (wqs > 0) last_wq_ctx = wqc;

        rep->ScmRet = (dm_i32)a0;
        rep->ResponseType = (dm_u32)a1;
        rep->QteeResult = (dm_i32)a2;
        rep->Reserved = (step_tag << 28) |
                        ((total_wq_sleeps & 0xFFu) << 16) |
                        ((total_wq_timeouts & 0xFFu) << 8) |
                        (last_wq_ctx & 0xFFu);
        if (!NT_SUCCESS(st)) {
            rep->NtStatus = (dm_i32)st;
            goto done;
        }

        if (a1 != QTEE_RESULT_INBOUND_REQ_NEEDED) {
            if (a1 != 0ULL && rep->CbCount == 0u) {
                 
                rep->LastCbCxt = (dm_u32)a3;
                rep->LastCbOp = (dm_u32)a2;
            }
            break;
        }

        KeMemoryBarrier();
        QteeHandleCallback(out_buf->Vaddr, out_buf->Size, rep);
        KeMemoryBarrier();
        is_cb_rsp = TRUE;
    }

    KeMemoryBarrier();
    if (rep->ResponseType == QTEE_RESULT_INBOUND_REQ_NEEDED) {
        st = STATUS_IO_TIMEOUT;
        rep->NtStatus = (dm_i32)st;
        goto done;
    }

    if (rep->QteeResult == 0) {
        ULONG dst_pos = 0;
        ULONG ob_base = req->NumIb;
        for (ULONG i = 0; i < req->NumOb; i++) {
            ULONG ret_off = msg->Args[ob_base + i].b.Offset;
            ULONG ret_sz = msg->Args[ob_base + i].b.Size;
            if (ret_sz > req->ObMaxLen[i]) ret_sz = req->ObMaxLen[i];
            if (ret_off + ret_sz <= in_buf->Size && dst_pos + ret_sz <= QCOM_MODEM_QTEE_MAX_DATA) {
                if (ret_sz > 0) {
                    RtlCopyMemory(rep->Data + dst_pos, in_buf->Vaddr + ret_off, ret_sz);
                }
                rep->ObLen[i] = ret_sz;
                dst_pos += ret_sz;
            }
        }
        ULONG oo_base = req->NumIb + req->NumOb + req->NumIo;
        for (ULONG i = 0; i < req->NumOo; i++) {
            rep->OutObj[i] = msg->Args[oo_base + i].Obj;
        }
         
        if (req->Op == 0u && req->NumIb == 1u && req->IbLen[0] == 4u && req->NumIo == 2u) {
            KIRQL irql;
            KeAcquireSpinLock(&gQtee.Lock, &irql);
            for (ULONG i = 0; i < QTEE_MAX_LISTENERS; i++) {
                if (gQtee.Listeners[i].Used && gQtee.Listeners[i].CboObjId == req->InObj[0]) {
                    gQtee.Listeners[i].Registered = TRUE;
                    gQtee.RegObjId = req->ObjId;
                    break;
                }
            }
            KeReleaseSpinLock(&gQtee.Lock, irql);
        }
    }
    st = STATUS_SUCCESS;
    rep->NtStatus = (dm_i32)st;

done:
    KeReleaseMutex(&gQtee.InvokeMutex, FALSE);
    return st;
}

NTSTATUS QcomQteeInit(QCOM_MODEM_QTEE_INFO *info_out) {
    QteeEnsureLocks();
    RtlZeroMemory(info_out, sizeof(*info_out));
    info_out->Size = sizeof(*info_out);

    if (gQtee.Ready) {
        info_out->Ready = 1u;
        info_out->ShmBridgeEnabled = gQtee.ShmBridgeEnabled ? 1u : 0u;
        info_out->ShmBridgeEnableRet = (dm_i32)gQtee.ShmBridgeEnableRet;
        info_out->ShmBridgeCreateRet = (dm_i32)gQtee.ShmBridgeCreateRet;
        info_out->ClientEnvId = gQtee.ClientEnvId;
        info_out->QteeVersion = gQtee.QteeVersion;
        return STATUS_SUCCESS;
    }

    info_out->LastStep = 1u;
    ULONGLONG a0 = 0, a1 = 0, a2 = 0, a3 = 0;
    NTSTATUS st = QcomScmCall4(QCOM_SCM_FN_SHM_BRIDGE_ENABLE, 0, 0, 0, 0, 0, &a0, &a1, &a2, &a3);
    gQtee.ShmBridgeEnableRet = NT_SUCCESS(st) ? (LONG)a1 : (LONG)a0;
    gQtee.ShmBridgeCreateRet = -1;
    gQtee.ShmBridgeEnabled = FALSE;

    if (gQtee.ShmBridgeEnableRet != SHMBRIDGE_RESULT_NOTSUPP) {
        QTEE_DMA_BUF test_buf;
        LONG cret = 0;
        NTSTATUS cst = QteeAllocDmaBuf(PAGE_SIZE, TRUE, &test_buf, &cret);
        gQtee.ShmBridgeCreateRet = cret;
        if (NT_SUCCESS(cst)) {
            gQtee.ShmBridgeEnabled = TRUE;
            QteeFreeDmaBuf(&test_buf);
        }
    }

    info_out->ShmBridgeEnabled = gQtee.ShmBridgeEnabled ? 1u : 0u;
    info_out->ShmBridgeEnableRet = (dm_i32)gQtee.ShmBridgeEnableRet;
    info_out->ShmBridgeCreateRet = (dm_i32)gQtee.ShmBridgeCreateRet;

    ULONGLONG d0 = 0, d1 = 0, d2 = 0, d3 = 0;
    NTSTATUS dst = QcomScmCall4(QCOM_SCM_FN_QSEOS_DEREG_LISTENER, QCOM_SCM_ARGINFO_QSEOS_DEREG,
                                8192ULL, 0, 0, 0, &d0, &d1, &d2, &d3);
    dm_u32 dereg_diag = ((NT_SUCCESS(dst) ? 1u : 0u) << 31) |
                        (((dm_u32)d0 & 0xFFu) << 16) |
                        (((dm_u32)d1 & 0xFFu) << 8) |
                        ((dm_u32)d2 & 0xFFu);

    QCOM_MODEM_QTEE_INVOKE_REQ *req = (QCOM_MODEM_QTEE_INVOKE_REQ *)
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*req), QTEE_POOL_TAG);
    QCOM_MODEM_QTEE_INVOKE_REP *rep = (QCOM_MODEM_QTEE_INVOKE_REP *)
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rep), QTEE_POOL_TAG);
    if (!req || !rep) {
        if (req) ExFreePoolWithTag(req, QTEE_POOL_TAG);
        if (rep) ExFreePoolWithTag(rep, QTEE_POOL_TAG);
        info_out->LastNtStatus = (dm_i32)STATUS_INSUFFICIENT_RESOURCES;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    info_out->LastStep = 2u;
    RtlZeroMemory(req, sizeof(*req));
    req->ObjId = QTEE_OBJ_ROOT;
    req->Op = QTEE_ROOT_OP_REG_WITH_CRED;
    req->NumIo = 1u;
    req->InObj[0] = QTEE_OBJ_NULL;
    req->NumOo = 1u;
    st = QteeInvokeInternal(req, rep);
    info_out->LastNtStatus = rep->NtStatus;
    info_out->LastScmRet = rep->ScmRet;
    info_out->LastQteeResult = rep->QteeResult;
    info_out->Reserved = rep->Reserved;
    if (!NT_SUCCESS(st) || rep->QteeResult != 0 || rep->OutObj[0] == QTEE_OBJ_NULL) {
        goto cleanup;
    }
    gQtee.ClientEnvId = rep->OutObj[0];
    info_out->ClientEnvId = gQtee.ClientEnvId;

    info_out->LastStep = 3u;
    RtlZeroMemory(req, sizeof(*req));
    req->ObjId = gQtee.ClientEnvId;
    req->Op = QTEE_CLIENT_ENV_OP_OPEN;
    req->NumIb = 1u;
    req->IbLen[0] = sizeof(dm_u32);
    *(dm_u32 *)req->Data = QTEE_FEATURE_VER_UID;
    req->NumOo = 1u;
    st = QteeInvokeInternal(req, rep);
    if (NT_SUCCESS(st) && rep->QteeResult == 0 && rep->OutObj[0] != QTEE_OBJ_NULL) {
        ULONG feat_obj = rep->OutObj[0];
        info_out->LastStep = 4u;
        RtlZeroMemory(req, sizeof(*req));
        req->ObjId = feat_obj;
        req->Op = QTEE_FEATURE_VER_OP_GET;
        req->NumIb = 1u;
        req->IbLen[0] = sizeof(dm_u32);
        *(dm_u32 *)req->Data = QTEE_FEATURE_VER_QTEE_ID;
        req->NumOb = 1u;
        req->ObMaxLen[0] = sizeof(dm_u32);
        st = QteeInvokeInternal(req, rep);
        if (NT_SUCCESS(st) && rep->QteeResult == 0 && rep->ObLen[0] >= sizeof(dm_u32)) {
            gQtee.QteeVersion = *(dm_u32 *)rep->Data;
            info_out->QteeVersion = gQtee.QteeVersion;
        }
         
        RtlZeroMemory(req, sizeof(*req));
        req->ObjId = feat_obj;
        req->Op = QTEE_OBJ_OP_RELEASE;
        (VOID)QteeInvokeInternal(req, rep);
    }

    gQtee.Ready = TRUE;
    info_out->Ready = 1u;
    info_out->LastStep = 5u;
    info_out->LastNtStatus = (dm_i32)STATUS_SUCCESS;
    info_out->LastScmRet = 0;
    info_out->LastQteeResult = 0;
    info_out->Reserved = dereg_diag;
    st = STATUS_SUCCESS;

cleanup:
    ExFreePoolWithTag(req, QTEE_POOL_TAG);
    ExFreePoolWithTag(rep, QTEE_POOL_TAG);
    return st;
}

NTSTATUS QcomQteeInvoke(const QCOM_MODEM_QTEE_INVOKE_REQ *req, QCOM_MODEM_QTEE_INVOKE_REP *rep) {
    QteeEnsureLocks();
    if (!gQtee.Ready) {
        QCOM_MODEM_QTEE_INFO info;
        NTSTATUS ist = QcomQteeInit(&info);
        if (!NT_SUCCESS(ist)) {
            RtlZeroMemory(rep, sizeof(*rep));
            rep->NtStatus = (dm_i32)ist;
            rep->ScmRet = info.LastScmRet;
            rep->QteeResult = info.LastQteeResult;
            return ist;
        }
    }
    return QteeInvokeInternal(req, rep);
}

NTSTATUS QcomQteeListenerCreate(const QCOM_MODEM_QTEE_LISTENER_REQ *req, QCOM_MODEM_QTEE_LISTENER_REP *rep) {
    QteeEnsureLocks();
    RtlZeroMemory(rep, sizeof(*rep));
    if (!gQtee.Ready) {
        QCOM_MODEM_QTEE_INFO info;
        NTSTATUS ist = QcomQteeInit(&info);
        if (!NT_SUCCESS(ist)) {
            rep->NtStatus = (dm_i32)ist;
            return ist;
        }
    }

    ULONG shm_size = AlignUpPage(req->ShmSize);
    if (req->ListenerId == 0 || shm_size == 0 || shm_size > QTEE_MAX_SHM_SIZE) {
        rep->NtStatus = (dm_i32)STATUS_INVALID_PARAMETER;
        return STATUS_INVALID_PARAMETER;
    }

    KIRQL irql;
    KeAcquireSpinLock(&gQtee.Lock, &irql);
    for (ULONG i = 0; i < QTEE_MAX_LISTENERS; i++) {
        if (gQtee.Listeners[i].Used && gQtee.Listeners[i].ListenerId == req->ListenerId) {
            rep->NtStatus = (dm_i32)STATUS_SUCCESS;
            rep->ShmSlot = i;
            rep->CboObjId = gQtee.Listeners[i].CboObjId;
            rep->MemObjId = gQtee.Listeners[i].MemObjId;
            rep->ShmPhys = gQtee.Listeners[i].Shm.Paddr;
            rep->ShmSize = gQtee.Listeners[i].Shm.Size;
            rep->Reserved = gQtee.Listeners[i].Registered ? 1u : 0u;
            KeReleaseSpinLock(&gQtee.Lock, irql);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);

    QTEE_DMA_BUF shm;
    LONG bret = 0;
    NTSTATUS st = QteeAllocDmaBuf(shm_size, gQtee.ShmBridgeEnabled, &shm, &bret);
    if (!NT_SUCCESS(st)) {
        rep->NtStatus = (dm_i32)st;
        return st;
    }

    KeAcquireSpinLock(&gQtee.Lock, &irql);
    ULONG slot = QTEE_MAX_LISTENERS;
    for (ULONG i = 0; i < QTEE_MAX_LISTENERS; i++) {
        if (!gQtee.Listeners[i].Used) {
            slot = i;
            gQtee.Listeners[i].Used = TRUE;
            gQtee.Listeners[i].Registered = FALSE;
            gQtee.Listeners[i].ListenerId = req->ListenerId;
            gQtee.Listeners[i].CboObjId = gQtee.NextLocalObjId++;
            gQtee.Listeners[i].MemObjId = gQtee.NextLocalObjId++;
            gQtee.Listeners[i].Shm = shm;
            rep->NtStatus = (dm_i32)STATUS_SUCCESS;
            rep->ShmSlot = i;
            rep->CboObjId = gQtee.Listeners[i].CboObjId;
            rep->MemObjId = gQtee.Listeners[i].MemObjId;
            rep->ShmPhys = shm.Paddr;
            rep->ShmSize = shm.Size;
            break;
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);

    if (slot == QTEE_MAX_LISTENERS) {
        QteeFreeDmaBuf(&shm);
        rep->NtStatus = (dm_i32)STATUS_INSUFFICIENT_RESOURCES;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

NTSTATUS QcomQteeCbWait(ULONG timeout_ms, QCOM_MODEM_QTEE_CB_EVENT *ev_out) {
    QteeEnsureLocks();
    RtlZeroMemory(ev_out, sizeof(*ev_out));
    if (timeout_ms > 10000u) timeout_ms = 10000u;

    for (ULONG attempt = 0; attempt < 2u; attempt++) {
        KIRQL irql;
        BOOLEAN found = FALSE;
        BOOLEAN any_more = FALSE;

        KeAcquireSpinLock(&gQtee.Lock, &irql);
        for (ULONG i = 0; i < QTEE_MAX_PENDING_CBS; i++) {
            if (gQtee.PendingCbs[i].Used && !gQtee.PendingCbs[i].Dispatched) {
                if (!found) {
                    gQtee.PendingCbs[i].Dispatched = TRUE;
                    ev_out->CbId = gQtee.PendingCbs[i].CbId;
                    ev_out->ListenerId = gQtee.PendingCbs[i].ListenerId;
                    ev_out->ShmSlot = gQtee.PendingCbs[i].ShmSlot;
                    ev_out->Op = gQtee.PendingCbs[i].Op;
                    ev_out->ShmSize = gQtee.PendingCbs[i].ShmSize;
                    found = TRUE;
                } else {
                    any_more = TRUE;
                }
            }
        }
        if (!any_more) {
            KeClearEvent(&gQtee.CbAvailEvent);
        }
        KeReleaseSpinLock(&gQtee.Lock, irql);

        if (found) return STATUS_SUCCESS;
        if (attempt > 0 || timeout_ms == 0) break;

        LARGE_INTEGER delay;
        delay.QuadPart = -(LONGLONG)timeout_ms * 10000LL;
        NTSTATUS wst = KeWaitForSingleObject(&gQtee.CbAvailEvent, Executive, KernelMode, FALSE, &delay);
        if (wst != STATUS_SUCCESS) {
            return STATUS_IO_TIMEOUT;
        }
    }
    return STATUS_IO_TIMEOUT;
}

NTSTATUS QcomQteeCbReply(const QCOM_MODEM_QTEE_CB_REPLY *rep) {
    QteeEnsureLocks();
    KIRQL irql;
    NTSTATUS st = STATUS_NOT_FOUND;

    KeAcquireSpinLock(&gQtee.Lock, &irql);
    for (ULONG i = 0; i < QTEE_MAX_PENDING_CBS; i++) {
        if (gQtee.PendingCbs[i].Used && gQtee.PendingCbs[i].CbId == rep->CbId) {
            gQtee.PendingCbs[i].QteeResult = rep->QteeResult;
            gQtee.PendingCbs[i].Completed = TRUE;
            KeSetEvent(&gQtee.PendingCbs[i].DoneEvent, IO_NO_INCREMENT, FALSE);
            st = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);
    return st;
}

NTSTATUS QcomQteeShmRead(ULONG slot, ULONG offset, UCHAR *dst, ULONG len) {
    QteeEnsureLocks();
    if (slot >= QTEE_MAX_LISTENERS || len == 0 || len > QCOM_MODEM_QTEE_MAX_SHM_IO) {
        return STATUS_INVALID_PARAMETER;
    }
    KIRQL irql;
    NTSTATUS st = STATUS_INVALID_DEVICE_STATE;
    KeAcquireSpinLock(&gQtee.Lock, &irql);
    if (gQtee.Listeners[slot].Used && gQtee.Listeners[slot].Shm.Vaddr) {
        ULONG sz = gQtee.Listeners[slot].Shm.Size;
        if (offset <= sz && len <= sz - offset) {
            KeMemoryBarrier();
            RtlCopyMemory(dst, gQtee.Listeners[slot].Shm.Vaddr + offset, len);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);
    return st;
}

NTSTATUS QcomQteeShmWrite(ULONG slot, ULONG offset, const UCHAR *src, ULONG len) {
    QteeEnsureLocks();
    if (slot >= QTEE_MAX_LISTENERS || len == 0 || len > QCOM_MODEM_QTEE_MAX_SHM_IO) {
        return STATUS_INVALID_PARAMETER;
    }
    KIRQL irql;
    NTSTATUS st = STATUS_INVALID_DEVICE_STATE;
    KeAcquireSpinLock(&gQtee.Lock, &irql);
    if (gQtee.Listeners[slot].Used && gQtee.Listeners[slot].Shm.Vaddr) {
        ULONG sz = gQtee.Listeners[slot].Shm.Size;
        if (offset <= sz && len <= sz - offset) {
            RtlCopyMemory(gQtee.Listeners[slot].Shm.Vaddr + offset, src, len);
            KeMemoryBarrier();
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);
    return st;
}

VOID QcomQteeCleanup(VOID) {
    if (InterlockedCompareExchange(&gQtee.LockInit, 2, 2) != 2) {
        return;
    }
    KIRQL irql;
    KeAcquireSpinLock(&gQtee.Lock, &irql);
    for (ULONG i = 0; i < QTEE_MAX_PENDING_CBS; i++) {
        if (gQtee.PendingCbs[i].Used) {
            gQtee.PendingCbs[i].QteeResult = (LONG)QTEE_MSG_ERROR_UNAVAIL;
            gQtee.PendingCbs[i].Completed = TRUE;
            KeSetEvent(&gQtee.PendingCbs[i].DoneEvent, IO_NO_INCREMENT, FALSE);
        }
    }
    KeReleaseSpinLock(&gQtee.Lock, irql);

    if (gQtee.Ready && (gQtee.RegObjId != 0u || gQtee.ClientEnvId != 0u)) {
        QCOM_MODEM_QTEE_INVOKE_REQ *rel_req = (QCOM_MODEM_QTEE_INVOKE_REQ *)
            ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rel_req), QTEE_POOL_TAG);
        QCOM_MODEM_QTEE_INVOKE_REP *rel_rep = (QCOM_MODEM_QTEE_INVOKE_REP *)
            ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rel_rep), QTEE_POOL_TAG);
        if (rel_req && rel_rep) {
            if (gQtee.RegObjId != 0u) {
                RtlZeroMemory(rel_req, sizeof(*rel_req));
                rel_req->ObjId = gQtee.RegObjId;
                rel_req->Op = QTEE_OBJ_OP_RELEASE;
                (VOID)QteeInvokeInternal(rel_req, rel_rep);
            }
            if (gQtee.ClientEnvId != 0u) {
                RtlZeroMemory(rel_req, sizeof(*rel_req));
                rel_req->ObjId = gQtee.ClientEnvId;
                rel_req->Op = QTEE_OBJ_OP_RELEASE;
                (VOID)QteeInvokeInternal(rel_req, rel_rep);
            }
        }
        if (rel_req) ExFreePoolWithTag(rel_req, QTEE_POOL_TAG);
        if (rel_rep) ExFreePoolWithTag(rel_rep, QTEE_POOL_TAG);
        gQtee.RegObjId = 0u;
    }

    for (ULONG i = 0; i < QTEE_MAX_LISTENERS; i++) {
        if (gQtee.Listeners[i].Used) {
            QteeFreeDmaBuf(&gQtee.Listeners[i].Shm);
            gQtee.Listeners[i].Used = FALSE;
            gQtee.Listeners[i].Registered = FALSE;
        }
    }
    QteeFreeDmaBuf(&gQtee.OutBuf);
    QteeFreeDmaBuf(&gQtee.InBuf);
    gQtee.Ready = FALSE;
    gQtee.ClientEnvId = 0;
}
