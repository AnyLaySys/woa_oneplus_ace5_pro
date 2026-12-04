#include "modem.h"
#include "../platform/lock.h"

VOID QcomSmc(ULONGLONG *regs);

#define CMD_DB_PHYS             0x81C60000ULL
#define CMD_DB_SIZE             0x00020000u
#define CMD_DB_MAGIC            0x0C0330DBu

#define RSC_PHYS                0x16520000ULL
#define RSC_SIZE                0x00003000u
#define RSC_TCS_OFF             0x0D00u
#define RSC_TCS_STRIDE          0x02A0u
#define RSC_ACTIVE_TCS          3u
#define RSC_IRQ_ENABLE          0x00u
#define RSC_IRQ_STATUS          0x04u
#define RSC_IRQ_CLEAR           0x08u
#define RSC_AMC_ENABLE          (1u << 16)
#define RSC_AMC_TRIGGER         (1u << 24)
#define RSC_CMD_DONE            ((1u << 8) | (1u << 16))

#define QMP_PHYS                0x0C300000ULL
#define QMP_SIZE                0x00000400u
#define QMP_MAP_SIZE            0x00001000u
#define QMP_MAGIC               0x4D41494Cu
#define QMP_STATE_UP            0x0000FFFFu
#define QMP_MSG_LEN             64u

#define MDT_TYPE_MASK           (7u << 24)
#define MDT_TYPE_HASH           (2u << 24)
#define MDT_RELOCATABLE         (1u << 27)
#define ELF_PT_LOAD             1u

#define BCM_TCS_CMD(x, y)       ((1u << 30) | (1u << 29) | (((x) & 0x3FFFu) << 14) | ((y) & 0x3FFFu))

#define QCOM_SCM_STD_FNID(s, c)  (0x42000000ULL | (((ULONGLONG)(s) & 0xFFULL) << 8) | ((ULONGLONG)(c) & 0xFFULL))
#define QCOM_SCM_FAST_FNID(s, c) (0xC2000000ULL | (((ULONGLONG)(s) & 0xFFULL) << 8) | ((ULONGLONG)(c) & 0xFFULL))

#define QCOM_SCM_FN_PAS_INIT_IMAGE      QCOM_SCM_STD_FNID(0x02u, 0x01u)
#define QCOM_SCM_FN_PAS_MEM_SETUP       QCOM_SCM_STD_FNID(0x02u, 0x02u)
#define QCOM_SCM_FN_PAS_AUTH_AND_RESET  QCOM_SCM_STD_FNID(0x02u, 0x05u)
#define QCOM_SCM_FN_PAS_SHUTDOWN        QCOM_SCM_STD_FNID(0x02u, 0x06u)
#define QCOM_SCM_FN_MP_ASSIGN           QCOM_SCM_STD_FNID(0x0Cu, 0x16u)
#define QCOM_SCM_FN_WAITQ_RESUME        QCOM_SCM_STD_FNID(0x24u, 0x02u)
#define QCOM_SCM_FN_WAITQ_GET_WQ_CTX    QCOM_SCM_FAST_FNID(0x24u, 0x03u)

#define QCOM_SCM_MP_ASSIGN_ARGINFO      0x1117ULL

#define QCOM_SCM_INTERRUPTED            1
#define QCOM_SCM_WAITQ_SLEEP            2
#define QCOM_SCM_V2_EBUSY               (-12)

#define QCOM_SCM_VMID_HLOS              0x03u
#define QCOM_SCM_VMID_MSS_MSA           0x0Fu
#define QCOM_SCM_VMID_NAV               0x2Bu
#define QCOM_SCM_PERM_RW                0x06u

#pragma pack(push, 1)
typedef struct {
    UCHAR  Ident[16];
    USHORT Type;
    USHORT Machine;
    ULONG  Version;
    ULONG  Entry;
    ULONG  PhOff;
    ULONG  ShOff;
    ULONG  Flags;
    USHORT EhSize;
    USHORT PhEntSize;
    USHORT PhNum;
    USHORT ShEntSize;
    USHORT ShNum;
    USHORT ShStrNdx;
} MPSS_ELF32_EHDR;

typedef struct {
    ULONG Type;
    ULONG Offset;
    ULONG VAddr;
    ULONG PAddr;
    ULONG FileSz;
    ULONG MemSz;
    ULONG Flags;
    ULONG Align;
} MPSS_ELF32_PHDR;

typedef struct {
    ULONGLONG MemAddr;
    ULONGLONG MemSize;
} QCOM_SCM_MEM_MAP_INFO;

typedef struct {
    ULONG Vmid;
    ULONG Perm;
    ULONGLONG Ctx;
    ULONG CtxSize;
    ULONG Reserved;
} QCOM_SCM_DST_VM_PERM;
#pragma pack(pop)

C_ASSERT(sizeof(QCOM_SCM_MEM_MAP_INFO) == 16);
C_ASSERT(sizeof(QCOM_SCM_DST_VM_PERM) == 24);

typedef struct {
    ULONG Wait, Control, Status, Enable, MsgId, CmdStride;
} RSC_LAYOUT;

static const RSC_LAYOUT kRscV2 = { 0x10, 0x14, 0x18, 0x1C, 0x30, 20 };
static const RSC_LAYOUT kRscV3 = { 0x20, 0x24, 0x28, 0x2C, 0x34, 24 };

typedef struct {
    ULONGLONG a0, a1, a2, a3, a6;
} QCOM_SMC_RES;

typedef struct {
    PUCHAR CmdDb;
    PUCHAR Rsc;
    PUCHAR Qmp;
    PUCHAR Ipcc;
} MPSS_HW_MAP;

static volatile LONG gMpssBusy = 0;
static volatile LONG gRpmhFaulted = 0;
static volatile LONG gMpssBooted = 0;
static volatile LONG gDsmAssigned = 0;
static volatile LONG64 gWokenWqMask = 0;

static PUCHAR gRmtfsBuf = NULL;
static ULONGLONG gRmtfsPhys = 0;
static ULONG gRmtfsAssigned = 0;
static ULONG gRmtfsVmCount = 0;
static KSPIN_LOCK gRmtfsLock;
static BOOLEAN gRmtfsLockInit = FALSE;

static VOID EnsureRmtfsLock(VOID) {
    if (!gRmtfsLockInit) {
        KeInitializeSpinLock(&gRmtfsLock);
        gRmtfsLockInit = TRUE;
    }
}

static __forceinline ULONG MmioRd32(PUCHAR base, ULONG off) {
    return READ_REGISTER_ULONG((volatile ULONG *)(base + off));
}
static __forceinline USHORT MmioRd16(PUCHAR base, ULONG off) {
    return READ_REGISTER_USHORT((volatile USHORT *)(base + off));
}
static __forceinline VOID MmioWr32(PUCHAR base, ULONG off, ULONG val) {
    WRITE_REGISTER_ULONG((volatile ULONG *)(base + off), val);
    KeMemoryBarrier();
}

static VOID PasSleepMs(ULONG ms) {
    LARGE_INTEGER delay;
    delay.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
}

static __declspec(noinline) VOID SmcccSmcQuirk(
    ULONGLONG fn_id,
    ULONGLONG arginfo,
    ULONGLONG arg0,
    ULONGLONG arg1,
    ULONGLONG arg2,
    ULONGLONG arg3,
    ULONGLONG quirk_a6,
    QCOM_SMC_RES *out)
{
    ULONGLONG regs[8] = {fn_id, arginfo, arg0, arg1, arg2, arg3, quirk_a6, 0};
    QcomSmc(regs);
    out->a0 = regs[0];
    out->a1 = regs[1];
    out->a2 = regs[2];
    out->a3 = regs[3];
    out->a6 = regs[6];
}

static VOID SmcDoQuirkLoop(
    ULONGLONG fn_id,
    ULONGLONG arginfo,
    ULONGLONG arg0,
    ULONGLONG arg1,
    ULONGLONG arg2,
    ULONGLONG arg3,
    QCOM_SMC_RES *res)
{
    ULONGLONG cur_fn = fn_id;
    ULONGLONG a6 = 0;
    for (ULONG iter = 0; iter < 500000u; iter++) {
        SmcccSmcQuirk(cur_fn, arginfo, arg0, arg1, arg2, arg3, a6, res);
        if ((LONG)res->a0 != QCOM_SCM_INTERRUPTED) return;
        cur_fn = res->a0;
        a6 = res->a6;
    }
}

static BOOLEAN PollWaitqReady(ULONG target_wq, ULONG max_polls) {
    const LONG64 bit = (LONG64)(1ULL << (target_wq & 63u));
    for (ULONG poll = 0; poll < max_polls; poll++) {
        if ((InterlockedOr64(&gWokenWqMask, 0) & bit) != 0) {
            if ((InterlockedAnd64(&gWokenWqMask, ~bit) & bit) != 0) {
                return TRUE;
            }
        }
        for (ULONG drain = 0; drain < 16u; drain++) {
            QCOM_SMC_RES wq_res;
            RtlZeroMemory(&wq_res, sizeof(wq_res));
            SmcDoQuirkLoop(QCOM_SCM_FN_WAITQ_GET_WQ_CTX, 0, 0, 0, 0, 0, &wq_res);
            if ((LONG)wq_res.a0 != 0) break;
            ULONG woken_wq = (ULONG)wq_res.a1;
            ULONG more = (ULONG)wq_res.a3;
            InterlockedOr64(&gWokenWqMask, (LONG64)(1ULL << (woken_wq & 63u)));
            if (!more) break;
        }
        if ((InterlockedOr64(&gWokenWqMask, 0) & bit) != 0) {
            if ((InterlockedAnd64(&gWokenWqMask, ~bit) & bit) != 0) {
                return TRUE;
            }
        }
        PasSleepMs(1);
    }
    return FALSE;
}

static NTSTATUS ScmCall4(
    ULONGLONG fn_id,
    ULONGLONG arginfo,
    ULONGLONG arg0,
    ULONGLONG arg1,
    ULONGLONG arg2,
    ULONGLONG arg3,
    ULONGLONG *res_a0,
    ULONGLONG *res_a1,
    ULONGLONG *res_a2,
    ULONGLONG *res_a3,
    ULONG wait_polls,
    ULONG max_timeouts)
{
    PLATFORM_LOCK_GUARD guard = { 0 };
    NTSTATUS status = PlatformLockAcquireNamed(&guard, L"\\Device\\AnyLaySys.Scm.Serialization.v1", 30000);
    if (!NT_SUCCESS(status)) return status;
    __try {
        ULONG wq_timeouts = 0;

        for (ULONG busy_try = 0; busy_try <= 20u; busy_try++) {
            ULONGLONG cur_fn = fn_id;
            ULONGLONG cur_info = arginfo;
            ULONGLONG c0 = arg0, c1 = arg1, c2 = arg2, c3 = arg3;
            QCOM_SMC_RES res;
            RtlZeroMemory(&res, sizeof(res));

            for (ULONG wq_try = 0; wq_try < 500u; wq_try++) {
                SmcDoQuirkLoop(cur_fn, cur_info, c0, c1, c2, c3, &res);
                if ((LONG)res.a0 != QCOM_SCM_WAITQ_SLEEP) break;

                ULONG wq_ctx = (ULONG)res.a1;
                ULONG smc_call_ctx = (ULONG)res.a2;
                if (!PollWaitqReady(wq_ctx, wait_polls)) {
                    wq_timeouts++;
                    PasSleepMs(2);
                }
                cur_fn = QCOM_SCM_FN_WAITQ_RESUME;
                cur_info = 1ULL;
                c0 = smc_call_ctx;
                c1 = 0;
                c2 = 0;
                c3 = 0;
                if (wq_timeouts >= max_timeouts) break;
            }

            if (res_a0) *res_a0 = res.a0;
            if (res_a1) *res_a1 = res.a1;
            if (res_a2) *res_a2 = res.a2;
            if (res_a3) *res_a3 = res.a3;

            if ((LONG)res.a0 == QCOM_SCM_V2_EBUSY) {
                PasSleepMs(30);
                continue;
            }
            if ((LONG)res.a0 != 0) {
                return STATUS_UNSUCCESSFUL;
            }
            return STATUS_SUCCESS;
        }
        return STATUS_DEVICE_BUSY;
    } __finally {
        PlatformLockRelease(&guard);
    }
}

NTSTATUS QcomScmCall4(
    ULONGLONG fn_id,
    ULONGLONG arginfo,
    ULONGLONG arg0,
    ULONGLONG arg1,
    ULONGLONG arg2,
    ULONGLONG arg3,
    ULONGLONG *res_a0,
    ULONGLONG *res_a1,
    ULONGLONG *res_a2,
    ULONGLONG *res_a3)
{
    return ScmCall4(fn_id, arginfo, arg0, arg1, arg2, arg3,
                    res_a0, res_a1, res_a2, res_a3, 500u, 2u);
}

static NTSTATUS MpssScmCall4(
    ULONGLONG fn_id,
    ULONGLONG arginfo,
    ULONGLONG arg0,
    ULONGLONG arg1,
    ULONGLONG arg2,
    ULONGLONG arg3,
    QCOM_MODEM_BOOT_REPLY *reply)
{
    ULONGLONG result = 0;
    NTSTATUS status = ScmCall4(fn_id, arginfo, arg0, arg1, arg2, arg3,
                              NULL, &result, NULL, NULL, 3000u, MAXULONG);
    if (reply) reply->ScmRes0 = result;
    return NT_SUCCESS(status) && result != 0 ? STATUS_UNSUCCESSFUL : status;
}

static NTSTATUS QcomScmAssignMem(
    ULONGLONG mem_phys,
    ULONGLONG mem_size,
    const ULONG *src_vmids,
    ULONG src_count,
    const QCOM_SCM_DST_VM_PERM *dst_vms,
    ULONG dst_count,
    QCOM_MODEM_BOOT_REPLY *reply)
{
    if (!src_count || src_count > 4u || !dst_count || dst_count > 4u) {
        return STATUS_INVALID_PARAMETER;
    }
    PHYSICAL_ADDRESS low = { .QuadPart = 0 }, high = { .QuadPart = 0xFFFFFFFFULL }, boundary = { .QuadPart = 0 };
    PUCHAR page = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, low, high, boundary, MmNonCached);
    if (!page) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(page, PAGE_SIZE);

    ULONGLONG page_phys = (ULONGLONG)MmGetPhysicalAddress(page).QuadPart;
    ULONG src_sz = src_count * sizeof(ULONG);
    ULONG map_sz = sizeof(QCOM_SCM_MEM_MAP_INFO);
    ULONG dst_sz = dst_count * sizeof(QCOM_SCM_DST_VM_PERM);

    ULONG off_src = 0x000u;
    ULONG off_map = 0x040u;
    ULONG off_dst = 0x080u;
    ULONG off_ext = 0x100u;

    RtlCopyMemory(page + off_src, src_vmids, src_sz);

    QCOM_SCM_MEM_MAP_INFO *map_info = (QCOM_SCM_MEM_MAP_INFO *)(page + off_map);
    map_info->MemAddr = mem_phys;
    map_info->MemSize = mem_size;

    RtlCopyMemory(page + off_dst, dst_vms, dst_sz);

    ULONGLONG *ext = (ULONGLONG *)(page + off_ext);
    ext[0] = (ULONGLONG)src_sz;
    ext[1] = page_phys + off_dst;
    ext[2] = (ULONGLONG)dst_sz;
    ext[3] = 0ULL;
    KeMemoryBarrier();

    NTSTATUS st = MpssScmCall4(
        QCOM_SCM_FN_MP_ASSIGN,
        QCOM_SCM_MP_ASSIGN_ARGINFO,
        page_phys + off_map,
        (ULONGLONG)map_sz,
        page_phys + off_src,
        page_phys + off_ext,
        reply);
    MmFreeContiguousMemorySpecifyCache(page, PAGE_SIZE, MmNonCached);
    return st;
}

static NTSTATUS EnsureRmtfsSharedMemory(QCOM_MODEM_BOOT_REPLY *reply) {
    EnsureRmtfsLock();
    if (gRmtfsBuf && gRmtfsAssigned) return STATUS_SUCCESS;

    if (!gRmtfsBuf) {
        PHYSICAL_ADDRESS low = { .QuadPart = 0 }, high = { .QuadPart = 0xFFFFFFFFULL }, boundary = { .QuadPart = 0 };
        PUCHAR buf = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(MPSS_RMTFS_SIZE, low, high, boundary, MmNonCached);
        if (!buf) return STATUS_INSUFFICIENT_RESOURCES;
        RtlZeroMemory(buf, MPSS_RMTFS_SIZE);
        KeMemoryBarrier();
        gRmtfsBuf = buf;
        gRmtfsPhys = (ULONGLONG)MmGetPhysicalAddress(buf).QuadPart;
    }

    const ULONG src_vm[1] = { QCOM_SCM_VMID_HLOS };
    QCOM_SCM_DST_VM_PERM dst3[3];
    RtlZeroMemory(dst3, sizeof(dst3));
    dst3[0].Vmid = QCOM_SCM_VMID_HLOS;    dst3[0].Perm = QCOM_SCM_PERM_RW;
    dst3[1].Vmid = QCOM_SCM_VMID_MSS_MSA; dst3[1].Perm = QCOM_SCM_PERM_RW;
    dst3[2].Vmid = QCOM_SCM_VMID_NAV;     dst3[2].Perm = QCOM_SCM_PERM_RW;

    NTSTATUS st = QcomScmAssignMem(gRmtfsPhys, MPSS_RMTFS_SIZE, src_vm, 1u, dst3, 3u, reply);
    if (NT_SUCCESS(st)) {
        gRmtfsAssigned = 1u;
        gRmtfsVmCount = 3u;
        return STATUS_SUCCESS;
    }

    st = QcomScmAssignMem(gRmtfsPhys, MPSS_RMTFS_SIZE, src_vm, 1u, dst3, 2u, reply);
    if (NT_SUCCESS(st)) {
        gRmtfsAssigned = 1u;
        gRmtfsVmCount = 2u;
    }
    return st;
}

static NTSTATUS AssignDsmPartitions(QCOM_MODEM_BOOT_REPLY *reply) {
    if (InterlockedCompareExchange(&gDsmAssigned, 0, 0) != 0) return STATUS_SUCCESS;

    const ULONG src_vm[1] = { QCOM_SCM_VMID_HLOS };
    QCOM_SCM_DST_VM_PERM dst[1];
    RtlZeroMemory(dst, sizeof(dst));
    dst[0].Vmid = QCOM_SCM_VMID_MSS_MSA;
    dst[0].Perm = QCOM_SCM_PERM_RW;

    NTSTATUS st = QcomScmAssignMem(MPSS_DSM1_PHYS, MPSS_DSM1_SIZE, src_vm, 1u, dst, 1u, reply);
    if (!NT_SUCCESS(st)) return st;

    st = QcomScmAssignMem(MPSS_DSM2_PHYS, MPSS_DSM2_SIZE, src_vm, 1u, dst, 1u, reply);
    if (!NT_SUCCESS(st)) {

        const ULONG rb_src[1] = { QCOM_SCM_VMID_MSS_MSA };
        QCOM_SCM_DST_VM_PERM rb_dst[1];
        RtlZeroMemory(rb_dst, sizeof(rb_dst));
        rb_dst[0].Vmid = QCOM_SCM_VMID_HLOS;
        rb_dst[0].Perm = QCOM_SCM_PERM_RW;
        (VOID)QcomScmAssignMem(MPSS_DSM1_PHYS, MPSS_DSM1_SIZE, rb_src, 1u, rb_dst, 1u, NULL);
        return st;
    }

    InterlockedExchange(&gDsmAssigned, 1);
    return STATUS_SUCCESS;
}

static VOID UnassignDsmPartitions(QCOM_MODEM_BOOT_REPLY *reply) {
    if (InterlockedCompareExchange(&gDsmAssigned, 0, 0) == 0) return;

    const ULONG src_vm[1] = { QCOM_SCM_VMID_MSS_MSA };
    QCOM_SCM_DST_VM_PERM dst[1];
    RtlZeroMemory(dst, sizeof(dst));
    dst[0].Vmid = QCOM_SCM_VMID_HLOS;
    dst[0].Perm = QCOM_SCM_PERM_RW;

    (VOID)QcomScmAssignMem(MPSS_DSM1_PHYS, MPSS_DSM1_SIZE, src_vm, 1u, dst, 1u, reply);
    (VOID)QcomScmAssignMem(MPSS_DSM2_PHYS, MPSS_DSM2_SIZE, src_vm, 1u, dst, 1u, reply);
    InterlockedExchange(&gDsmAssigned, 0);
}

static ULONG CmdDbFindEntry(PUCHAR db, const CHAR *name, ULONG *out_hdr) {
    if (MmioRd32(db, 4) != CMD_DB_MAGIC) return 0;
    ULONG id[2] = { 0, 0 };
    for (ULONG i = 0; i < 8 && name[i]; i++) {
        id[i / 4u] |= (ULONG)(UCHAR)name[i] << (8u * (i % 4u));
    }
    for (ULONG s = 0; s < 8; s++) {
        ULONG slv = 8u + s * 16u;
        if (MmioRd16(db, slv) == 0) break;
        ULONG entry = 144u + MmioRd16(db, slv + 2u);
        ULONG count = MmioRd16(db, slv + 6u);
        for (; count > 0 && entry + 24u <= CMD_DB_SIZE; count--, entry += 24u) {
            if (MmioRd32(db, entry) == id[0] && MmioRd32(db, entry + 4u) == id[1]) {
                if (out_hdr) *out_hdr = slv;
                return entry;
            }
        }
    }
    return 0;
}

static ULONG CmdDbAddr(PUCHAR db, const CHAR *name) {
    ULONG e = CmdDbFindEntry(db, name, NULL);
    return e ? MmioRd32(db, e + 16u) : 0;
}

static USHORT CmdDbAuxLen(PUCHAR db, const CHAR *name) {
    ULONG e = CmdDbFindEntry(db, name, NULL);
    return e ? MmioRd16(db, e + 20u) : 0;
}

static USHORT CmdDbAuxWord(PUCHAR db, const CHAR *name, ULONG idx) {
    ULONG hdr = 0;
    ULONG e = CmdDbFindEntry(db, name, &hdr);
    if (!e || (idx + 1u) * 2u > MmioRd16(db, e + 20u)) return 0;
    ULONG off = 144u + MmioRd16(db, hdr + 4u) + MmioRd16(db, e + 22u) + idx * 2u;
    return (off + 2u <= CMD_DB_SIZE) ? MmioRd16(db, off) : 0;
}

static BOOLEAN RscWriteSync(PUCHAR rsc, ULONG off, ULONG val) {
    MmioWr32(rsc, off, val);
    for (ULONG i = 0; i < 1000u; i++) {
        if (MmioRd32(rsc, off) == val) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static NTSTATUS RpmhTransferLocked(MPSS_HW_MAP *hw, ULONG address, ULONG *value, BOOLEAN write) {
    if (InterlockedCompareExchange(&gRpmhFaulted, 0, 0)) return STATUS_DEVICE_HARDWARE_ERROR;
    ULONG major = (MmioRd32(hw->Rsc, 0) >> 16) & 0xFFu;
    ULONG config = MmioRd32(hw->Rsc, 0x0Cu);
    ULONG commands = (config >> 27) & 0x1Fu;
    if ((major != 2u && major != 3u) || config == MAXULONG ||
        ((config >> 12) & 0x3Fu) < RSC_ACTIVE_TCS || !commands || commands > 16u)
        return STATUS_REVISION_MISMATCH;
    const RSC_LAYOUT *layout = major == 3u ? &kRscV3 : &kRscV2;
    ULONG irq_en = MmioRd32(hw->Rsc, RSC_TCS_OFF + RSC_IRQ_ENABLE);
    ULONG pending = MmioRd32(hw->Rsc, RSC_TCS_OFF + RSC_IRQ_STATUS);
    if (irq_en == MAXULONG || pending == MAXULONG) return STATUS_IO_DEVICE_ERROR;
    ULONG chosen = RSC_ACTIVE_TCS, base = 0;
    for (ULONG tcs = 0; tcs < RSC_ACTIVE_TCS; tcs++) {
        ULONG b = RSC_TCS_OFF + tcs * RSC_TCS_STRIDE;
        ULONG enabled = MmioRd32(hw->Rsc, b + layout->Enable);
        if (enabled == MAXULONG) return STATUS_IO_DEVICE_ERROR;
        for (ULONG cmd = 0; cmd < commands; cmd++) {
            if ((enabled & (1u << cmd)) &&
                MmioRd32(hw->Rsc, b + layout->MsgId + 4u + cmd * layout->CmdStride) == address)
                return STATUS_DEVICE_BUSY;
        }
        ULONG state = MmioRd32(hw->Rsc, b + layout->Status);
        if (chosen == RSC_ACTIVE_TCS && !enabled && state != MAXULONG && (state & 1u) &&
            !MmioRd32(hw->Rsc, b + layout->Control) &&
            !MmioRd32(hw->Rsc, b + layout->Wait) && !(pending & (1u << tcs))) {
            chosen = tcs; base = b;
        }
    }
    if (chosen == RSC_ACTIVE_TCS) return STATUS_DEVICE_BUSY;
    ULONG bit = 1u << chosen;
    BOOLEAN ok = RscWriteSync(hw->Rsc, RSC_TCS_OFF + RSC_IRQ_ENABLE, irq_en & ~bit);
    ok = ok && RscWriteSync(hw->Rsc, base + layout->MsgId, 8u | (1u << 8) | (write ? (1u << 16) : 0));
    ok = ok && RscWriteSync(hw->Rsc, base + layout->MsgId + 4u, address);
    ok = ok && RscWriteSync(hw->Rsc, base + layout->MsgId + 8u, write ? *value : 0);
    ok = ok && RscWriteSync(hw->Rsc, base + layout->Wait, 1u);
    ok = ok && RscWriteSync(hw->Rsc, base + layout->Enable, 1u);
    ok = ok && RscWriteSync(hw->Rsc, base + layout->Control, RSC_AMC_ENABLE);
    ULONG before = MmioRd32(hw->Rsc, base + layout->MsgId + 12u);
    ok = ok && before != MAXULONG && !(before & RSC_CMD_DONE);
    BOOLEAN done = FALSE, triggered = ok;
    if (triggered) {
        MmioWr32(hw->Rsc, base + layout->Control, RSC_AMC_ENABLE | RSC_AMC_TRIGGER);
        for (ULONG retry = 0; retry < 1000u && !done; retry++) {
            KeStallExecutionProcessor(100);
            ULONG state = MmioRd32(hw->Rsc, base + layout->Status);
            ULONG command = MmioRd32(hw->Rsc, base + layout->MsgId + 12u);
            done = state != MAXULONG && (state & 1u) && command != MAXULONG &&
                   (command & RSC_CMD_DONE) == RSC_CMD_DONE;
        }
    }
    NTSTATUS status = ok ? (done ? STATUS_SUCCESS : STATUS_IO_TIMEOUT) : STATUS_IO_DEVICE_ERROR;

    if (done && !write) {
        *value = MmioRd32(hw->Rsc, base + layout->MsgId + 16u);
        if (*value == MAXULONG) status = STATUS_IO_DEVICE_ERROR;
    }
    BOOLEAN clean = TRUE;
    if (!triggered || done) {
        clean = RscWriteSync(hw->Rsc, base + layout->Control, RSC_AMC_ENABLE);
        clean = RscWriteSync(hw->Rsc, base + layout->Control, 0) && clean;
        clean = RscWriteSync(hw->Rsc, base + layout->Enable, 0) && clean;
        clean = RscWriteSync(hw->Rsc, base + layout->Wait, 0) && clean;
        if (done) {
            MmioWr32(hw->Rsc, RSC_TCS_OFF + RSC_IRQ_CLEAR, bit);
            BOOLEAN cleared = FALSE;
            for (ULONG i = 0; i < 1000u; i++) {
                ULONG irq = MmioRd32(hw->Rsc, RSC_TCS_OFF + RSC_IRQ_STATUS);
                if (irq != MAXULONG && !(irq & bit)) { cleared = TRUE; break; }
                KeStallExecutionProcessor(1);
            }
            clean = clean && cleared;
        }
        if (clean) {
            ULONG current = MmioRd32(hw->Rsc, RSC_TCS_OFF + RSC_IRQ_ENABLE);
            clean = current != MAXULONG && RscWriteSync(hw->Rsc, RSC_TCS_OFF + RSC_IRQ_ENABLE,
                                                       (current & ~bit) | (irq_en & bit));
        }
    }
    if (!NT_SUCCESS(status) || !clean) InterlockedExchange(&gRpmhFaulted, 1);
    if (!clean && NT_SUCCESS(status)) status = STATUS_IO_DEVICE_ERROR;
    return status;
}

static NTSTATUS RpmhWriteSingle(MPSS_HW_MAP *hw, ULONG address, ULONG value) {
    PLATFORM_LOCK_GUARD guard = { 0 };
    NTSTATUS status = PlatformLockAcquire(&guard, FALSE);
    if (!NT_SUCCESS(status)) return status;
    ULONG previous = 0;
    status = RpmhTransferLocked(hw, address, &previous, FALSE);
    if (NT_SUCCESS(status)) {
        ULONG slave = (address >> 16) & 0xFu;
        if (slave == 3u) value = max(value, previous);
        else if (slave == 5u) {
            ULONG x = max((value >> 14) & 0x3FFFu, (previous >> 14) & 0x3FFFu);
            ULONG y = max(value & 0x3FFFu, previous & 0x3FFFu);

            value = ((value | previous) & 0x60000000u) | (x << 14) | y;
        } else status = STATUS_DEVICE_CONFIGURATION_ERROR;
        if (NT_SUCCESS(status)) status = RpmhTransferLocked(hw, address, &value, TRUE);
        if (NT_SUCCESS(status)) {
            ULONG observed = 0;
            status = RpmhTransferLocked(hw, address, &observed, FALSE);
            if (NT_SUCCESS(status)) {
                BOOLEAN valid = slave == 3u ? observed >= value :
                    (!(value & (1u << 29)) || (observed & (1u << 29))) &&
                    ((observed >> 14) & 0x3FFFu) >= ((value >> 14) & 0x3FFFu) &&
                    (observed & 0x3FFFu) >= (value & 0x3FFFu);
                if (!valid) {
                    status = STATUS_IO_DEVICE_ERROR;
                    InterlockedExchange(&gRpmhFaulted, 1);
                }
            }
        }
    }
    NTSTATUS released = PlatformLockRelease(&guard);
    return NT_SUCCESS(status) ? released : status;
}

static NTSTATUS VoteArcRail(MPSS_HW_MAP *hw, const CHAR *name) {
    ULONG addr = CmdDbAddr(hw->CmdDb, name);
    ULONG count = min((ULONG)(CmdDbAuxLen(hw->CmdDb, name) / 2u), 16u);
    for (ULONG lvl = 1; lvl < count; lvl++) {
        if (CmdDbAuxWord(hw->CmdDb, name, lvl) == 0) {
            count = lvl;
            break;
        }
    }
    if (!addr || !count) return STATUS_NOT_FOUND;
    return RpmhWriteSingle(hw, addr, count - 1u);
}

static BOOLEAN QmpWait32(PUCHAR qmp, ULONG off, ULONG val) {
    for (ULONG i = 0; i < 1000u; i++) {
        if (MmioRd32(qmp, off) == val) return TRUE;
        PasSleepMs(1);
    }
    return FALSE;
}

static NTSTATUS QmpSendMessageLocked(MPSS_HW_MAP *hw, const CHAR *msg) {
    if (MmioRd32(hw->Qmp, 0) != QMP_MAGIC || MmioRd32(hw->Qmp, 4u) != 1u) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    if (MmioRd32(hw->Qmp, 0x34u) < sizeof(ULONG) + QMP_MSG_LEN ||
        MmioRd32(hw->Qmp, 0x38u) > QMP_SIZE - sizeof(ULONG) - QMP_MSG_LEN) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    if (!(MmioRd32(hw->Qmp, 0x24u) == QMP_STATE_UP &&
          MmioRd32(hw->Qmp, 0x28u) == QMP_STATE_UP &&
          MmioRd32(hw->Qmp, 0x2Cu) == QMP_STATE_UP &&
          MmioRd32(hw->Qmp, 0x14u) == QMP_STATE_UP &&
          MmioRd32(hw->Qmp, 0x18u) == QMP_STATE_UP &&
          MmioRd32(hw->Qmp, 0x30u) == QMP_STATE_UP)) {
        MmioWr32(hw->Qmp, 0x10u, MmioRd32(hw->Qmp, 0x0Cu));
        MmioWr32(hw->Qmp, 0x24u, QMP_STATE_UP);
        MmioWr32(hw->Ipcc, QCOM_IPCC_SEND_ID, 0);
        if (!QmpWait32(hw->Qmp, 0x28u, QMP_STATE_UP)) return STATUS_IO_TIMEOUT;
        MmioWr32(hw->Qmp, 0x2Cu, QMP_STATE_UP);
        MmioWr32(hw->Ipcc, QCOM_IPCC_SEND_ID, 0);
        if (!QmpWait32(hw->Qmp, 0x14u, QMP_STATE_UP)) return STATUS_IO_TIMEOUT;
        MmioWr32(hw->Qmp, 0x18u, QMP_STATE_UP);
        MmioWr32(hw->Ipcc, QCOM_IPCC_SEND_ID, 0);
        if (!QmpWait32(hw->Qmp, 0x30u, QMP_STATE_UP)) return STATUS_IO_TIMEOUT;
    }

    ULONG msg_len = 0;
    while (msg[msg_len] && msg_len < QMP_MSG_LEN) msg_len++;

    ULONG words[QMP_MSG_LEN / sizeof(ULONG)];
    RtlZeroMemory(words, sizeof(words));
    RtlCopyMemory(words, msg, msg_len);
    ULONG mbox = MmioRd32(hw->Qmp, 0x38u);
    if (!QmpWait32(hw->Qmp, mbox, 0)) return STATUS_DEVICE_BUSY;
    for (ULONG w = 0; w < RTL_NUMBER_OF(words); w++) {
        MmioWr32(hw->Qmp, mbox + sizeof(ULONG) * (w + 1u), words[w]);
    }
    MmioWr32(hw->Qmp, mbox, QMP_MSG_LEN);
    (VOID)MmioRd32(hw->Qmp, mbox);
    MmioWr32(hw->Ipcc, QCOM_IPCC_SEND_ID, 0);
    if (!QmpWait32(hw->Qmp, mbox, 0)) return STATUS_IO_TIMEOUT;
    return STATUS_SUCCESS;
}

static NTSTATUS QmpSendMessage(MPSS_HW_MAP *hw, const CHAR *msg) {
    PLATFORM_LOCK_GUARD guard = { 0 };
    NTSTATUS status = PlatformLockAcquire(&guard, FALSE);
    if (!NT_SUCCESS(status)) return status;
    status = QmpSendMessageLocked(hw, msg);
    NTSTATUS released = PlatformLockRelease(&guard);
    return NT_SUCCESS(status) ? released : status;
}

static NTSTATUS QmpSendModemLoadState(MPSS_HW_MAP *hw, BOOLEAN on) {
    return QmpSendMessage(hw, on
        ? "{class: image, res: load_state, name: modem, val: on}"
        : "{class: image, res: load_state, name: modem, val: off}");
}

static NTSTATUS OpenFirmwareFile(const WCHAR *dir_prefix, const WCHAR *leaf, HANDLE *out_handle, ULONGLONG *out_size) {
    WCHAR full[160];
    ULONG pos = 0;
    for (ULONG i = 0; dir_prefix[i] && pos + 2 < RTL_NUMBER_OF(full); i++) full[pos++] = dir_prefix[i];
    full[pos++] = L'\\';
    for (ULONG i = 0; leaf[i] && pos + 1 < RTL_NUMBER_OF(full); i++) full[pos++] = leaf[i];
    full[pos] = 0;

    UNICODE_STRING us;
    RtlInitUnicodeString(&us, full);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    IO_STATUS_BLOCK iosb;
    RtlZeroMemory(&iosb, sizeof(iosb));
    HANDLE h = NULL;
    NTSTATUS st = ZwCreateFile(&h, FILE_GENERIC_READ, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                               FILE_SHARE_READ, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                               NULL, 0);
    if (!NT_SUCCESS(st)) return st;

    FILE_STANDARD_INFORMATION fsi;
    RtlZeroMemory(&fsi, sizeof(fsi));
    st = ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
    if (!NT_SUCCESS(st)) {
        ZwClose(h);
        return st;
    }
    *out_handle = h;
    *out_size = (ULONGLONG)fsi.EndOfFile.QuadPart;
    return STATUS_SUCCESS;
}

static NTSTATUS StreamSegmentToMapped(const WCHAR *dir_prefix, const WCHAR *stem, ULONG index, PUCHAR dst, ULONG expected_size) {
    WCHAR leaf[32];
    ULONG pos = 0;
    for (ULONG i = 0; stem[i] && pos + 6 < RTL_NUMBER_OF(leaf); i++) leaf[pos++] = stem[i];
    leaf[pos++] = L'.';
    leaf[pos++] = L'b';
    leaf[pos++] = (WCHAR)(L'0' + ((index / 10u) % 10u));
    leaf[pos++] = (WCHAR)(L'0' + (index % 10u));
    leaf[pos] = 0;

    HANDLE h = NULL;
    ULONGLONG fsize = 0;
    NTSTATUS st = OpenFirmwareFile(dir_prefix, leaf, &h, &fsize);
    if (!NT_SUCCESS(st)) return st;
    if (fsize != expected_size) {
        ZwClose(h);
        return STATUS_DATA_ERROR;
    }

    const ULONG chunk_cap = 0x40000u;
    PUCHAR scratch = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, min(expected_size, chunk_cap), 'MdaD');
    if (!scratch) {
        ZwClose(h);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ULONG done = 0;
    while (done < expected_size) {
        ULONG ask = min(expected_size - done, chunk_cap);
        IO_STATUS_BLOCK iosb;
        RtlZeroMemory(&iosb, sizeof(iosb));
        st = ZwReadFile(h, NULL, NULL, NULL, &iosb, scratch, ask, NULL, NULL);
        if (!NT_SUCCESS(st) || iosb.Information != ask) {
            st = NT_SUCCESS(st) ? STATUS_DATA_ERROR : st;
            break;
        }
        RtlCopyMemory(dst + done, scratch, ask);
        done += ask;
    }

    ExFreePoolWithTag(scratch, 'MdaD');
    ZwClose(h);
    return st;
}

static NTSTATUS PilLoadAndAuth(
    const WCHAR *dir_prefix,
    const WCHAR *stem,
    ULONG pas_id,
    ULONGLONG mem_phys,
    ULONG mem_size,
    PUCHAR *retained_meta,
    ULONG *retained_meta_size,
    QCOM_MODEM_BOOT_REPLY *reply)
{
    *retained_meta = NULL;
    *retained_meta_size = 0;

    WCHAR mdt_name[32];
    ULONG pos = 0;
    for (ULONG i = 0; stem[i] && pos + 6 < RTL_NUMBER_OF(mdt_name); i++) mdt_name[pos++] = stem[i];
    mdt_name[pos++] = L'.'; mdt_name[pos++] = L'm'; mdt_name[pos++] = L'd'; mdt_name[pos++] = L't';
    mdt_name[pos] = 0;

    HANDLE h_mdt = NULL;
    ULONGLONG mdt_fsize = 0;
    NTSTATUS st = OpenFirmwareFile(dir_prefix, mdt_name, &h_mdt, &mdt_fsize);
    if (!NT_SUCCESS(st)) return st;
    if (mdt_fsize < sizeof(MPSS_ELF32_EHDR) || mdt_fsize > 0x40000u) {
        ZwClose(h_mdt);
        return STATUS_DATA_ERROR;
    }

    ULONG mdt_size = (ULONG)mdt_fsize;
    PUCHAR mdt = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, mdt_size, 'MdaD');
    if (!mdt) {
        ZwClose(h_mdt);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    IO_STATUS_BLOCK iosb;
    RtlZeroMemory(&iosb, sizeof(iosb));
    st = ZwReadFile(h_mdt, NULL, NULL, NULL, &iosb, mdt, mdt_size, NULL, NULL);
    ZwClose(h_mdt);
    if (!NT_SUCCESS(st) || iosb.Information != mdt_size) {
        ExFreePoolWithTag(mdt, 'MdaD');
        return NT_SUCCESS(st) ? STATUS_DATA_ERROR : st;
    }

    const MPSS_ELF32_EHDR *ehdr = (const MPSS_ELF32_EHDR *)mdt;
    if (*(const ULONG *)ehdr->Ident != 0x464C457Fu || ehdr->Ident[4] != 1u || ehdr->Ident[5] != 1u ||
        (ehdr->PhOff & 3u) != 0 || ehdr->PhEntSize != sizeof(MPSS_ELF32_PHDR) || ehdr->PhNum < 2u ||
        (ULONGLONG)ehdr->PhOff + (ULONGLONG)ehdr->PhNum * sizeof(MPSS_ELF32_PHDR) > mdt_size) {
        ExFreePoolWithTag(mdt, 'MdaD');
        return STATUS_DATA_ERROR;
    }

    const MPSS_ELF32_PHDR *phdrs = (const MPSS_ELF32_PHDR *)(mdt + ehdr->PhOff);
    ULONG hash_idx = 0;
    for (ULONG i = 1; i < ehdr->PhNum; i++) {
        if ((phdrs[i].Flags & MDT_TYPE_MASK) == MDT_TYPE_HASH) {
            hash_idx = i;
            break;
        }
    }
    if (phdrs[0].Type == ELF_PT_LOAD || hash_idx == 0 ||
        phdrs[0].FileSz < ehdr->PhOff + (ULONG)ehdr->PhNum * sizeof(MPSS_ELF32_PHDR)) {
        ExFreePoolWithTag(mdt, 'MdaD');
        return STATUS_DATA_ERROR;
    }

    ULONG ehdr_size = phdrs[0].FileSz;
    ULONG hash_size = phdrs[hash_idx].FileSz;
    ULONG meta_size = ehdr_size + hash_size;
    if (ehdr_size > mdt_size || meta_size == 0 || meta_size > 0x40000u) {
        ExFreePoolWithTag(mdt, 'MdaD');
        return STATUS_DATA_ERROR;
    }

    BOOLEAN is_split = FALSE;
    for (ULONG i = 0; i < ehdr->PhNum; i++) {
        if (!phdrs[i].FileSz) continue;
        if ((ULONGLONG)phdrs[i].Offset + phdrs[i].FileSz > mdt_size) {
            is_split = TRUE;
            break;
        }
    }

    ULONGLONG min_addr = MAXULONGLONG, max_addr = 0;
    BOOLEAN relocate = FALSE;
    for (ULONG i = 0; i < ehdr->PhNum; i++) {
        if (phdrs[i].Type != ELF_PT_LOAD || (phdrs[i].Flags & MDT_TYPE_MASK) == MDT_TYPE_HASH || phdrs[i].MemSz == 0) {
            continue;
        }
        if (phdrs[i].FileSz > phdrs[i].MemSz || (phdrs[i].PAddr & 3u) != 0) {
            ExFreePoolWithTag(mdt, 'MdaD');
            return STATUS_DATA_ERROR;
        }
        if (phdrs[i].Flags & MDT_RELOCATABLE) relocate = TRUE;
        if (phdrs[i].PAddr < min_addr) min_addr = phdrs[i].PAddr;
        ULONGLONG seg_end = ((ULONGLONG)phdrs[i].PAddr + phdrs[i].MemSz + 0xFFFu) & ~0xFFFULL;
        if (seg_end > max_addr) max_addr = seg_end;
    }
    ULONGLONG reloc = relocate ? min_addr : mem_phys;
    if (max_addr <= min_addr || (max_addr - reloc) > mem_size) {
        ExFreePoolWithTag(mdt, 'MdaD');
        return STATUS_BUFFER_OVERFLOW;
    }

    ULONG meta_alloc = (meta_size + PAGE_SIZE - 1u) & ~(PAGE_SIZE - 1u);
    PHYSICAL_ADDRESS low = { .QuadPart = 0 }, high = { .QuadPart = 0xFFFFFFFFULL }, boundary = { .QuadPart = 0 };
    PUCHAR meta_buf = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(meta_alloc, low, high, boundary, MmNonCached);
    if (!meta_buf) {
        ExFreePoolWithTag(mdt, 'MdaD');
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(meta_buf, meta_alloc);
    RtlCopyMemory(meta_buf, mdt, ehdr_size);
    if (meta_size == mdt_size) {
        RtlCopyMemory(meta_buf + ehdr_size, mdt + ehdr_size, hash_size);
    } else if ((ULONGLONG)phdrs[hash_idx].Offset + hash_size <= mdt_size) {
        RtlCopyMemory(meta_buf + ehdr_size, mdt + phdrs[hash_idx].Offset, hash_size);
    } else {
        st = StreamSegmentToMapped(dir_prefix, stem, hash_idx, meta_buf + ehdr_size, hash_size);
        if (!NT_SUCCESS(st)) goto out;
    }
    KeMemoryBarrier();
    PHYSICAL_ADDRESS meta_phys = MmGetPhysicalAddress(meta_buf);

    st = MpssScmCall4(QCOM_SCM_FN_PAS_INIT_IMAGE, 0x82ULL, pas_id, (ULONGLONG)meta_phys.QuadPart, 0, 0, reply);
    if (!NT_SUCCESS(st)) goto out;

    if (relocate) {

        st = MpssScmCall4(QCOM_SCM_FN_PAS_MEM_SETUP, 0x03ULL, pas_id, mem_phys, max_addr - min_addr, 0, reply);
        if (!NT_SUCCESS(st)) goto out;
    }

    PHYSICAL_ADDRESS seg_pa = { .QuadPart = (LONGLONG)mem_phys };
    PUCHAR mapped = (PUCHAR)MmMapIoSpaceEx(seg_pa, mem_size, PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!mapped) {
        st = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }
    for (ULONG i = 0; i < ehdr->PhNum; i++) {
        if (phdrs[i].Type != ELF_PT_LOAD || (phdrs[i].Flags & MDT_TYPE_MASK) == MDT_TYPE_HASH || phdrs[i].MemSz == 0) {
            continue;
        }
        ULONG off = (ULONG)(phdrs[i].PAddr - reloc);
        if (phdrs[i].FileSz > 0) {
            if (!is_split && (ULONGLONG)phdrs[i].Offset + phdrs[i].FileSz <= mdt_size) {
                RtlCopyMemory(mapped + off, mdt + phdrs[i].Offset, phdrs[i].FileSz);
            } else {
                st = StreamSegmentToMapped(dir_prefix, stem, i, mapped + off, phdrs[i].FileSz);
                if (!NT_SUCCESS(st)) break;
            }
        }
        if (phdrs[i].MemSz > phdrs[i].FileSz) {
            RtlZeroMemory(mapped + off + phdrs[i].FileSz, phdrs[i].MemSz - phdrs[i].FileSz);
        }
    }
    KeMemoryBarrier();
    MmUnmapIoSpace(mapped, mem_size);
    if (!NT_SUCCESS(st)) goto out;

    st = MpssScmCall4(QCOM_SCM_FN_PAS_AUTH_AND_RESET, 0x01ULL, pas_id, 0, 0, 0, reply);

out:
    if (NT_SUCCESS(st)) {
        *retained_meta = meta_buf;
        *retained_meta_size = meta_alloc;
    } else {
        MmFreeContiguousMemorySpecifyCache(meta_buf, meta_alloc, MmNonCached);
    }
    ExFreePoolWithTag(mdt, 'MdaD');
    return st;
}

NTSTATUS QcomModemValidateMemory(VOID) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_LEVEL;
    static const struct { ULONGLONG Base, Size; } reserved[] = {
        { MPSS_DSM1_PHYS, MPSS_DSM1_SIZE }, { MPSS_DSM2_PHYS, MPSS_DSM2_SIZE },
        { MPSS_MEM_PHYS, MPSS_MEM_SIZE }, { MPSS_DTB_MEM_PHYS, MPSS_DTB_MEM_SIZE },
        { QCOM_IPA_GSI_MEM_PHYS, QCOM_IPA_GSI_MEM_SIZE }, { QCOM_SMEM_PHYS, QCOM_SMEM_SIZE }
    };
    PPHYSICAL_MEMORY_RANGE ranges = MmGetPhysicalMemoryRangesEx2(NULL, 0);
    if (!ranges) return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = STATUS_SUCCESS;
    for (PPHYSICAL_MEMORY_RANGE r = ranges; r->NumberOfBytes.QuadPart; r++) {
        ULONGLONG start = (ULONGLONG)r->BaseAddress.QuadPart;
        ULONGLONG bytes = (ULONGLONG)r->NumberOfBytes.QuadPart;
        if (r->BaseAddress.QuadPart < 0 || r->NumberOfBytes.QuadPart < 0 || bytes > ~0ULL - start) {
            status = STATUS_DATA_ERROR; break;
        }
        for (ULONG i = 0; i < RTL_NUMBER_OF(reserved); i++) {
            if (start < reserved[i].Base + reserved[i].Size && start + bytes > reserved[i].Base) {
                status = STATUS_CONFLICTING_ADDRESSES; break;
            }
        }
        if (!NT_SUCCESS(status)) break;
    }
    ExFreePool(ranges);
    return status;
}

static NTSTATUS MpssShutdown(QCOM_MODEM_BOOT_REPLY *reply) {
    NTSTATUS st = MpssScmCall4(QCOM_SCM_FN_PAS_SHUTDOWN, 0x01ULL, MPSS_PAS_ID, 0, 0, 0, reply);
    if (!NT_SUCCESS(st)) return st;
    (VOID)MpssScmCall4(QCOM_SCM_FN_PAS_SHUTDOWN, 0x01ULL, MPSS_DTB_PAS_ID, 0, 0, 0, NULL);
    UnassignDsmPartitions(NULL);
    InterlockedExchange(&gMpssBooted, 0);
    return st;
}

NTSTATUS QcomMpssBootFromWindows(QCOM_MODEM_BOOT_REPLY *reply) {
    RtlZeroMemory(reply, sizeof(*reply));

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {

        reply->NtStatus = (dm_i32)STATUS_INVALID_LEVEL;
        return STATUS_INVALID_LEVEL;
    }
    NTSTATUS memory_status = QcomModemValidateMemory();
    if (!NT_SUCCESS(memory_status)) {  reply->NtStatus = (dm_i32)memory_status; return memory_status; }
    if (InterlockedCompareExchange(&gMpssBooted, 0, 0) != 0) {
        NTSTATUS st = QcomModemTransportIsAlive() ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
        reply->NtStatus = (dm_i32)st;
        return st;
    }
    if (InterlockedCompareExchange(&gMpssBusy, 1, 0) != 0) {

        reply->NtStatus = (dm_i32)STATUS_DEVICE_BUSY;
        return STATUS_DEVICE_BUSY;
    }

    static const WCHAR *const kDirs[] = {
        L"\\??\\C:\\ProgramData\\Qcom\\Modem\\ro\\firmware",
        L"\\??\\C:\\ProgramData\\Qcom\\Modem\\firmware"
    };
    const WCHAR *chosen_dir = NULL;
    for (ULONG i = 0; i < RTL_NUMBER_OF(kDirs); i++) {
        HANDLE h = NULL;
        ULONGLONG sz = 0;
        if (NT_SUCCESS(OpenFirmwareFile(kDirs[i], L"modem.mdt", &h, &sz))) {
            ZwClose(h);
            if (NT_SUCCESS(OpenFirmwareFile(kDirs[i], L"modem_dtb.mdt", &h, &sz))) {
                ZwClose(h);
                chosen_dir = kDirs[i];
                break;
            }
        }
    }
    if (!chosen_dir) {
        InterlockedExchange(&gMpssBusy, 0);

        reply->NtStatus = (dm_i32)STATUS_OBJECT_NAME_NOT_FOUND;
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    PUCHAR dtb_meta = NULL, modem_meta = NULL;
    ULONG dtb_meta_sz = 0, modem_meta_sz = 0;

    MPSS_HW_MAP hw;
    RtlZeroMemory(&hw, sizeof(hw));
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = CMD_DB_PHYS;
    hw.CmdDb = (PUCHAR)MmMapIoSpaceEx(pa, CMD_DB_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    pa.QuadPart = RSC_PHYS;
    hw.Rsc = (PUCHAR)MmMapIoSpaceEx(pa, RSC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = QMP_PHYS;
    hw.Qmp = (PUCHAR)MmMapIoSpaceEx(pa, QMP_MAP_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = QCOM_IPCC_PHYS;
    hw.Ipcc = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);

    NTSTATUS st = STATUS_SUCCESS;
    if (!hw.CmdDb || !hw.Rsc || !hw.Qmp || !hw.Ipcc) {

        st = STATUS_INSUFFICIENT_RESOURCES;
        goto cleanup;
    }

    st = EnsureRmtfsSharedMemory(reply);

    if (!NT_SUCCESS(st)) goto cleanup;

    st = AssignDsmPartitions(reply);

    if (!NT_SUCCESS(st)) goto cleanup;

    st = QmpSendModemLoadState(&hw, TRUE);
    if (!NT_SUCCESS(st)) goto cleanup;

    ULONG xo_addr = CmdDbAddr(hw.CmdDb, "xo.lvl");
    if (!xo_addr) { st = STATUS_NOT_FOUND; goto cleanup; }
    st = RpmhWriteSingle(&hw, xo_addr, 3u);
    if (!NT_SUCCESS(st)) goto cleanup;

    st = VoteArcRail(&hw, "cx.lvl");
    if (!NT_SUCCESS(st)) goto cleanup;

    st = VoteArcRail(&hw, "mss.lvl");
    if (!NT_SUCCESS(st)) goto cleanup;

    static const struct { const CHAR *Name; ULONG Val; } kBcms[] = {
        { "CE0", 0x80u }, { "SN3", 0x80u }, { "SH1", 1u }, { "MC0", 0x80u }
    };

    for (ULONG i = 0; i < RTL_NUMBER_OF(kBcms); i++) {
        ULONG addr = CmdDbAddr(hw.CmdDb, kBcms[i].Name);
        if (!addr) continue;
        st = RpmhWriteSingle(&hw, addr, BCM_TCS_CMD(kBcms[i].Val, kBcms[i].Val));
        if (!NT_SUCCESS(st)) break;
    }
    if (!NT_SUCCESS(st)) goto cleanup;

    st = QcomModemTransportPrepareBoot();
    if (!NT_SUCCESS(st)) goto cleanup;

    st = PilLoadAndAuth(chosen_dir, L"modem_dtb", MPSS_DTB_PAS_ID, MPSS_DTB_MEM_PHYS, MPSS_DTB_MEM_SIZE, &dtb_meta, &dtb_meta_sz, reply);
    if (!NT_SUCCESS(st)) goto cleanup;

    st = PilLoadAndAuth(chosen_dir, L"modem", MPSS_PAS_ID, MPSS_MEM_PHYS, MPSS_MEM_SIZE, &modem_meta, &modem_meta_sz, reply);
    if (!NT_SUCCESS(st)) goto cleanup;

    InterlockedExchange(&gMpssBooted, 1);

    QcomModemTransportWake();

    for (ULONG w = 0; w < 250u && !QcomModemTransportIsAlive(); w++) {
        PasSleepMs(20);
    }
    if (!QcomModemTransportIsAlive()) {
        (VOID)MpssShutdown(NULL);
        st = STATUS_IO_TIMEOUT;
    }

cleanup:
    if (modem_meta) MmFreeContiguousMemorySpecifyCache(modem_meta, modem_meta_sz, MmNonCached);
    if (dtb_meta) MmFreeContiguousMemorySpecifyCache(dtb_meta, dtb_meta_sz, MmNonCached);
    if (hw.Ipcc) MmUnmapIoSpace(hw.Ipcc, PAGE_SIZE);
    if (hw.Qmp) MmUnmapIoSpace(hw.Qmp, QMP_MAP_SIZE);
    if (hw.Rsc) MmUnmapIoSpace(hw.Rsc, RSC_SIZE);
    if (hw.CmdDb) MmUnmapIoSpace(hw.CmdDb, CMD_DB_SIZE);
    reply->NtStatus = (dm_i32)st;
    InterlockedExchange(&gMpssBusy, 0);
    return st;
}

NTSTATUS QcomMpssShutdownFromWindows(QCOM_MODEM_BOOT_REPLY *reply) {
    RtlZeroMemory(reply, sizeof(*reply));

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        reply->NtStatus = (dm_i32)STATUS_INVALID_LEVEL;
        return STATUS_INVALID_LEVEL;
    }
    if (InterlockedCompareExchange(&gMpssBusy, 1, 0) != 0) {
        reply->NtStatus = (dm_i32)STATUS_DEVICE_BUSY;
        return STATUS_DEVICE_BUSY;
    }

    NTSTATUS st = MpssShutdown(reply);

    reply->NtStatus = (dm_i32)st;
    InterlockedExchange(&gMpssBusy, 0);
    return st;
}

VOID QcomMpssGetRmtfsInfo(QCOM_MODEM_RMTFS_INFO *info) {
    RtlZeroMemory(info, sizeof(*info));
    info->Size = sizeof(*info);
    info->Assigned = gRmtfsAssigned;
    info->PhysAddr = gRmtfsPhys;
    info->BufferSize = gRmtfsBuf ? MPSS_RMTFS_SIZE : 0u;
    info->VmCount = gRmtfsVmCount;
}

BOOLEAN QcomMpssIsBooted(VOID) {
    return InterlockedCompareExchange(&gMpssBooted, 0, 0) != 0;
}

NTSTATUS QcomMpssRmtfsRead(ULONG offset, UCHAR *dst, ULONG len) {
    if (!gRmtfsBuf || !gRmtfsAssigned) return STATUS_DEVICE_NOT_READY;
    if (!dst || len == 0 || len > QCOM_MODEM_MAX_RMTFS_IO || offset > MPSS_RMTFS_SIZE || len > MPSS_RMTFS_SIZE - offset) {
        return STATUS_INVALID_PARAMETER;
    }
    EnsureRmtfsLock();
    KIRQL irql;
    KeAcquireSpinLock(&gRmtfsLock, &irql);
    KeMemoryBarrier();
    RtlCopyMemory(dst, gRmtfsBuf + offset, len);
    KeReleaseSpinLock(&gRmtfsLock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS QcomMpssRmtfsWrite(ULONG offset, const UCHAR *src, ULONG len) {
    if (!gRmtfsBuf || !gRmtfsAssigned) return STATUS_DEVICE_NOT_READY;
    if (!src || len == 0 || len > QCOM_MODEM_MAX_RMTFS_IO || offset > MPSS_RMTFS_SIZE || len > MPSS_RMTFS_SIZE - offset) {
        return STATUS_INVALID_PARAMETER;
    }
    EnsureRmtfsLock();
    KIRQL irql;
    KeAcquireSpinLock(&gRmtfsLock, &irql);
    RtlCopyMemory(gRmtfsBuf + offset, src, len);
    KeMemoryBarrier();
    KeReleaseSpinLock(&gRmtfsLock, irql);
    return STATUS_SUCCESS;
}

VOID QcomMpssCleanup(VOID) {

    if (gRmtfsBuf && !gRmtfsAssigned) {
        MmFreeContiguousMemorySpecifyCache(gRmtfsBuf, MPSS_RMTFS_SIZE, MmNonCached);
        gRmtfsBuf = NULL;
        gRmtfsPhys = 0;
    }
}

NTSTATUS QcomPasVoteIpaPower(BOOLEAN enable, ULONG *ip0_vote_out) {
    if (ip0_vote_out) *ip0_vote_out = 0u;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_LEVEL;

    MPSS_HW_MAP hw;
    RtlZeroMemory(&hw, sizeof(hw));
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = CMD_DB_PHYS;
    hw.CmdDb = (PUCHAR)MmMapIoSpaceEx(pa, CMD_DB_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    pa.QuadPart = RSC_PHYS;
    hw.Rsc = (PUCHAR)MmMapIoSpaceEx(pa, RSC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = QMP_PHYS;
    hw.Qmp = (PUCHAR)MmMapIoSpaceEx(pa, QMP_MAP_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = QCOM_IPCC_PHYS;
    hw.Ipcc = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);

    NTSTATUS st = STATUS_SUCCESS;
    if (!hw.CmdDb || !hw.Rsc || !hw.Qmp || !hw.Ipcc) {
        st = STATUS_INSUFFICIENT_RESOURCES;
        goto cleanup;
    }

    ULONG ip0_addr = CmdDbAddr(hw.CmdDb, "IP0");
    if (!ip0_addr) {
        st = STATUS_NOT_FOUND;
        goto cleanup;
    }
    ULONG vote = 0u;
    if (enable) {
        ULONG unit_khz = (ULONG)CmdDbAuxWord(hw.CmdDb, "IP0", 0u) |
                         ((ULONG)CmdDbAuxWord(hw.CmdDb, "IP0", 1u) << 16);
        if (unit_khz == 0u) unit_khz = 1000u;
        ULONGLONG hz = (ULONGLONG)unit_khz * 1000ULL;
        vote = (ULONG)(120000000ULL / hz);
        if (vote == 0u) vote = 1u;
        if (vote > 0x3FFFu) vote = 0x3FFFu;
    }
    if (ip0_vote_out) *ip0_vote_out = vote;
    ULONG tcs_data = enable ? BCM_TCS_CMD(0u, vote) : (1u << 30);
    st = RpmhWriteSingle(&hw, ip0_addr, tcs_data);
    if (!NT_SUCCESS(st)) goto cleanup;

    if (enable) {
        static const struct { const CHAR *Name; ULONG Val; } kIpaBcms[] = {
            { "CN0", 1u }, { "SN0", 0x80u }, { "SH0", 0x80u }, { "MC0", 0x80u }
        };
        for (ULONG i = 0; i < RTL_NUMBER_OF(kIpaBcms); i++) {
            ULONG addr = CmdDbAddr(hw.CmdDb, kIpaBcms[i].Name);
            if (!addr) continue;
            st = RpmhWriteSingle(&hw, addr, BCM_TCS_CMD(kIpaBcms[i].Val, kIpaBcms[i].Val));
            if (!NT_SUCCESS(st)) goto cleanup;
        }
    }

    st = QmpSendMessage(&hw, enable
        ? "{class: bcm, res: ipa_pc, val: 0}"
        : "{class: bcm, res: ipa_pc, val: 1}");

cleanup:
    if (hw.Ipcc) MmUnmapIoSpace(hw.Ipcc, PAGE_SIZE);
    if (hw.Qmp) MmUnmapIoSpace(hw.Qmp, QMP_MAP_SIZE);
    if (hw.Rsc) MmUnmapIoSpace(hw.Rsc, RSC_SIZE);
    if (hw.CmdDb) MmUnmapIoSpace(hw.CmdDb, CMD_DB_SIZE);
    return st;
}

NTSTATUS QcomPasBootIpaFws(QCOM_MODEM_BOOT_REPLY *reply) {
    RtlZeroMemory(reply, sizeof(*reply));

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        reply->NtStatus = (dm_i32)STATUS_INVALID_LEVEL;
        return STATUS_INVALID_LEVEL;
    }

    static const WCHAR *const kDirs[] = {
        L"\\??\\C:\\ProgramData\\Qcom\\Modem\\ro\\firmware",
        L"\\??\\C:\\ProgramData\\Qcom\\Modem\\firmware"
    };
    const WCHAR *chosen_dir = NULL;
    for (ULONG i = 0; i < RTL_NUMBER_OF(kDirs); i++) {
        HANDLE h = NULL;
        ULONGLONG sz = 0;
        if (NT_SUCCESS(OpenFirmwareFile(kDirs[i], L"ipa_fws.mdt", &h, &sz))) {
            ZwClose(h);
            chosen_dir = kDirs[i];
            break;
        }
    }
    if (!chosen_dir) {

        reply->NtStatus = (dm_i32)STATUS_OBJECT_NAME_NOT_FOUND;
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    PUCHAR meta = NULL;
    ULONG meta_sz = 0;
    NTSTATUS st = PilLoadAndAuth(chosen_dir, L"ipa_fws", QCOM_IPA_PAS_ID,
                                 QCOM_IPA_GSI_MEM_PHYS, QCOM_IPA_GSI_MEM_SIZE, &meta, &meta_sz, reply);
    if (meta) MmFreeContiguousMemorySpecifyCache(meta, meta_sz, MmNonCached);
    reply->NtStatus = (dm_i32)st;
    return st;
}
