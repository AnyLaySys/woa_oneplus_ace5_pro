/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gh_scm.c - Qualcomm SCM "assign memory protection" from a Windows driver.
 *
 * Before the resource manager can be given a memory parcel, the pages have to
 * stop belonging to HLOS. On Android this is done by
 * qcom_scm_assign_mem() in the Gunyah platform hooks; Windows has no such
 * driver, so the SCM call is made here directly.
 *
 * The call is an SMC in the SIP owner space:
 *
 *     x0 = 0xC2000C16   SMC64 fast call, owner SIP (2), function 0x0C16
 *     x1 = arginfo      0x1117: 7 args, RO, VAL, RO, VAL, RO, VAL, VAL
 *     x2 = memory args  physical address of a { addr, size } pair
 *     x3 = memory args length
 *     x4 = source VMID list physical address
 *     x5 = source VMID list length
 *     x6 = destination list physical address
 *     x7 = destination list length
 *
 * The argument blocks must be physically contiguous and readable by the
 * secure world, so they are allocated from the non-paged pool with an MDL.
 */

#include <ntddk.h>

#include "gh.h"

#define SCM_SVC_MP            0x0c
#define SCM_MP_ASSIGN         0x16
#define SCM_OWNER_SIP         2
#define SCM_SMC_FNID(s, c)    ((((s) & 0xff) << 8) | ((c) & 0xff))
#define SCM_CALL_VAL(type, conv, owner, fn) \
    ((ULONG64)(type) | ((ULONG64)(conv) << 12) | ((ULONG64)(owner) << 16) | \
     ((ULONG64)(fn) << 32))

/* ARM_SMCCC_FAST_CALL == 0, ARM_SMCCC_SMC_64 == 0 */
#define SCM_ASSIGN_CALL \
    SCM_CALL_VAL(0, 0, SCM_OWNER_SIP, SCM_SMC_FNID(SCM_SVC_MP, SCM_MP_ASSIGN))

/* QCOM_SCM_ARGS(7, RO, VAL, RO, VAL, RO, VAL, VAL) */
#define SCM_ASSIGN_ARGINFO    0x1117UL

#define SCM_VMID_HLOS         0x3

typedef struct _SCM_CURRENT_PERM {
    ULONG32 Vmid;
    ULONG32 Perm;
    ULONG64 Context;
    ULONG32 ContextSize;
    ULONG32 Unused;
} SCM_CURRENT_PERM;

typedef struct _SCM_MEM_MAP {
    ULONG64 Address;
    ULONG64 Size;
} SCM_MEM_MAP;

typedef struct _SCM_ASSIGN_ARGS {
    ULONG32 SourceVmid;             /* offset 0x00: source VMID array      */
    UCHAR Padding0[60];
    SCM_MEM_MAP Map;                /* offset 0x40: { address, size }      */
    UCHAR Padding1[48];
    SCM_CURRENT_PERM Dest;          /* offset 0x80: { vmid, perm, ... }    */
} SCM_ASSIGN_ARGS, *PSCM_ASSIGN_ARGS;

/*
 * The secure world wants the source-VMID array, the memory map and the
 * destination array each 64-byte aligned. The layout above gives the map at
 * 0x40 and the destination at 0x80.
 */
C_ASSERT(FIELD_OFFSET(SCM_ASSIGN_ARGS, Map) == 64);
C_ASSERT(FIELD_OFFSET(SCM_ASSIGN_ARGS, Dest) == 128);

extern VOID GhQualcommSmc(ULONG64 CallNumber, ULONG64 X0, ULONG64 X1,
                          ULONG64 X2, ULONG64 X3, ULONG64 X4, ULONG64 X5,
                          GH_HVC_RESULT *Result);

/*
 * Seven-argument SMC: the assign call needs x0..x6, one more than the other
 * SCM calls in this driver use. The arguments travel in a structure so the
 * stub does not depend on the stack calling convention for the ninth word.
 */
typedef struct _GH_SMC7_ARGS {
    ULONG64 CallNumber;
    ULONG64 X[7];
    ULONG64 Result[4];
} GH_SMC7_ARGS;

extern VOID GhSmc7(GH_SMC7_ARGS *Args);

NTSTATUS GhScmAssignMemory(ULONG64 Physical, ULONG64 Size, ULONG32 DestVmid,
                           ULONG32 DestPerms, ULONG32 *Result)
{
    PHYSICAL_ADDRESS Low;
    PHYSICAL_ADDRESS High;
    PSCM_ASSIGN_ARGS Args;
    PHYSICAL_ADDRESS ArgsPhysical;
    PMDL Mdl;
    GH_HVC_RESULT Res;

    *Result = 0;

    if ((Size & (PAGE_SIZE - 1)) != 0 || Size == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    Low.QuadPart = 0;
    High.QuadPart = MAXULONG64;

    Args = MmAllocateContiguousMemorySpecifyCacheNode(
        sizeof(*Args), Low, High, Low, MmNonCached, MM_ANY_NODE_OK);
    if (Args == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Args, sizeof(*Args));

    Mdl = IoAllocateMdl(Args, sizeof(*Args), FALSE, FALSE, NULL);
    if (Mdl == NULL) {
        MmFreeContiguousMemory(Args);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(Mdl);

    ArgsPhysical = MmGetPhysicalAddress(Args);

    Args->SourceVmid = SCM_VMID_HLOS;
    Args->Map.Address = Physical;
    Args->Map.Size = Size;
    Args->Dest.Vmid = DestVmid;
    Args->Dest.Perm = DestPerms;
    Args->Dest.Context = 0;
    Args->Dest.ContextSize = 0;

    /*
     * Source list is one VMID, destination list is one entry: the "length"
     * arguments are byte counts of those arrays.
     */
    RtlZeroMemory(&Res, sizeof(Res));
    {
        GH_SMC7_ARGS Smc;

        RtlZeroMemory(&Smc, sizeof(Smc));
        Smc.CallNumber = SCM_ASSIGN_CALL;
        Smc.X[0] = SCM_ASSIGN_ARGINFO;
        Smc.X[1] = ArgsPhysical.QuadPart +
                   FIELD_OFFSET(SCM_ASSIGN_ARGS, Map);
        Smc.X[2] = sizeof(SCM_MEM_MAP);
        Smc.X[3] = ArgsPhysical.QuadPart +
                   FIELD_OFFSET(SCM_ASSIGN_ARGS, SourceVmid);
        Smc.X[4] = sizeof(ULONG32);
        Smc.X[5] = ArgsPhysical.QuadPart +
                   FIELD_OFFSET(SCM_ASSIGN_ARGS, Dest);
        Smc.X[6] = sizeof(SCM_CURRENT_PERM);

        GhSmc7(&Smc);
        Res.X[0] = Smc.Result[0];
        Res.X[1] = Smc.Result[1];
        Res.X[2] = Smc.Result[2];
        Res.X[3] = Smc.Result[3];
    }

    /* x0 is the SCM return value; x1 is the error class when x0 != 0. */
    *Result = (ULONG32)Res.X[0];

    IoFreeMdl(Mdl);
    MmFreeContiguousMemory(Args);

    if (Res.X[0] != 0) {
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}
