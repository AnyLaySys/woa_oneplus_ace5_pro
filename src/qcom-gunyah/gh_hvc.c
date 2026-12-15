/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gh_hvc.c - Gunyah hypercalls and capability discovery for Windows.
 *
 * The hypervisor identifies itself through the ARM SMCCC vendor UID call
 * (HVC #0 with function ID 0x8600ff01). Once the UUID matches, the rest of
 * the Gunyah calls are usable: those encode their call number in the HVC
 * immediate, not in x0.
 */

#include <ntddk.h>

#include "gh.h"

#ifdef _M_ARM64
extern VOID GhHvc0(ULONG64 CallNumber, GH_HVC_RESULT *Result);
extern VOID GhHvc6(ULONG64 CallNumber, ULONG64 X0, ULONG64 X1, ULONG64 X2,
                   ULONG64 X3, ULONG64 X4, ULONG64 X5, GH_HVC_RESULT *Result);
extern VOID SmcccHvc1(ULONG64 FunctionId, GH_HVC_RESULT *Result);
extern BOOLEAN GhCurrentElIsHypervisorGuest(VOID);
#else
static VOID GhHvc0(ULONG64 CallNumber, GH_HVC_RESULT *Result)
{
    RtlZeroMemory(Result, sizeof(*Result));
}
static VOID GhHvc6(ULONG64 CallNumber, ULONG64 X0, ULONG64 X1, ULONG64 X2,
                   ULONG64 X3, ULONG64 X4, ULONG64 X5, GH_HVC_RESULT *Result)
{
    RtlZeroMemory(Result, sizeof(*Result));
}
static VOID SmcccHvc1(ULONG64 FunctionId, GH_HVC_RESULT *Result)
{
    RtlZeroMemory(Result, sizeof(*Result));
}
static BOOLEAN GhCurrentElIsHypervisorGuest(VOID)
{
    return FALSE;
}
#endif

/*
 * Gunyah call numbers use the ARM SMCCC encoding with the vendor-hypervisor
 * owner: fast call (0x80000000), SMC64 convention (0x40000000), owner 6
 * (0x60000) and the function number. The verified probe on this device used
 * exactly these values, e.g. msgq send 0xc600801b and vcpu run 0xc6008065.
 */
#define GH_FN(fn)             (0xc6000000ULL | (fn))
#define GH_HYP_IDENTIFY       GH_FN(0x8000)
#define GH_BELL_SEND          GH_FN(0x8012)
#define GH_BELL_RECEIVE       GH_FN(0x8013)
#define GH_MSGQ_SEND          GH_FN(0x801B)
#define GH_MSGQ_RECV          GH_FN(0x801C)
#define GH_HVC_VCPU_RUN           GH_FN(0x8065)
#define GH_ADDRSPACE_INFO     GH_FN(0x806A)

/* The vendor-hyp UUID call is an SMCCC function ID, not a Gunyah call. */
#define GH_VENDOR_UID         0x8600ff01ULL

/*
 * {c1d58fcd-a453-5fdb-9265-ce36673d5f14} in the order the hypervisor returns
 * it: the four result registers hold the little-endian words of the UUID, so
 * a0 = 0xcd8fd5c1, not the textual "c1d58fcd".
 */
static const ULONG32 GhGunyahUuid[4] = {
    0xcd8fd5c1, 0xdb5f53a4, 0x36ce6592, 0x145f3d67,
};

NTSTATUS GhHypIdentify(GH_HYPERVISOR_INFO *Info)
{
    GH_HVC_RESULT Res;

    RtlZeroMemory(Info, sizeof(*Info));

    if (!GhCurrentElIsHypervisorGuest()) {
        return STATUS_NOT_SUPPORTED;
    }

    RtlZeroMemory(&Res, sizeof(Res));
    SmcccHvc1(GH_VENDOR_UID, &Res);

    Info->Uuid[0] = (ULONG32)Res.X[0];
    Info->Uuid[1] = (ULONG32)Res.X[1];
    Info->Uuid[2] = (ULONG32)Res.X[2];
    Info->Uuid[3] = (ULONG32)Res.X[3];

    if (Info->Uuid[0] != GhGunyahUuid[0] || Info->Uuid[1] != GhGunyahUuid[1] ||
        Info->Uuid[2] != GhGunyahUuid[2] || Info->Uuid[3] != GhGunyahUuid[3]) {
        return STATUS_NOT_SUPPORTED;
    }

    RtlZeroMemory(&Res, sizeof(Res));
    GhHvc0(GH_HYP_IDENTIFY, &Res);
    Info->ApiInfo = Res.X[0];
    Info->ApiFlags[0] = Res.X[1];
    Info->ApiFlags[1] = Res.X[2];
    Info->ApiFlags[2] = Res.X[3];

    RtlZeroMemory(&Res, sizeof(Res));
    GhHvc0(GH_ADDRSPACE_INFO, &Res);
    if (Res.X[0] == GH_ERROR_OK) {
        Info->InfoAreaIpa = Res.X[1];
        Info->InfoAreaSize = Res.X[2];
    }

    Info->Present = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS GhMsgqSend(ULONG64 CapId, PVOID Buffer, ULONG32 Length, BOOLEAN Push,
                    PBOOLEAN NotFull)
{
    GH_HVC_RESULT Res;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(&Res, sizeof(Res));
    GhHvc6(GH_MSGQ_SEND, CapId, Length, (ULONG64)(ULONG_PTR)Buffer,
           Push ? 1 : 0, 0, 0, &Res);

    if (Res.X[0] != GH_ERROR_OK) {
        if (Res.X[0] == (ULONG64)(LONG64)GH_ERROR_MSGQUEUE_FULL) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Res.X[0] == (ULONG64)(LONG64)GH_ERROR_DENIED) {
            return STATUS_ACCESS_DENIED;
        }
        return STATUS_UNSUCCESSFUL;
    }

    if (NotFull != NULL) {
        *NotFull = (Res.X[1] & 1) != 0;
    }
    return STATUS_SUCCESS;
}

NTSTATUS GhMsgqRecv(ULONG64 CapId, PVOID Buffer, ULONG32 Capacity,
                    PULONG32 Received, PBOOLEAN NotEmpty)
{
    GH_HVC_RESULT Res;

    RtlZeroMemory(&Res, sizeof(Res));
    GhHvc6(GH_MSGQ_RECV, CapId, (ULONG64)(ULONG_PTR)Buffer, Capacity, 0, 0, 0,
           &Res);

    if (Res.X[0] != GH_ERROR_OK) {
        if (Res.X[0] == (ULONG64)(LONG64)GH_ERROR_MSGQUEUE_EMPTY) {
            return STATUS_NO_MORE_ENTRIES;
        }
        return STATUS_UNSUCCESSFUL;
    }

    if (Received != NULL) {
        *Received = (ULONG32)Res.X[1];
    }
    if (NotEmpty != NULL) {
        *NotEmpty = (Res.X[2] & 1) != 0;
    }
    return STATUS_SUCCESS;
}

ULONG64 GhDoorbell(ULONG64 CapId, BOOLEAN Asserted)
{
    GH_HVC_RESULT Result = {0};
    GhHvc6(Asserted ? GH_BELL_SEND : GH_BELL_RECEIVE, CapId, 1, 0, 0, 0, 0,
           &Result);
    return Result.X[0];
}

NTSTATUS GhVcpuRun(ULONG64 CapId, const ULONG64 ResumeData[3],
                   GH_VCPU_HYPERCALL_RESULT *Result)
{
    GH_HVC_RESULT Res;

    RtlZeroMemory(&Res, sizeof(Res));
    GhHvc6(GH_HVC_VCPU_RUN, CapId, ResumeData[0], ResumeData[1], ResumeData[2], 0,
           0, &Res);

    Result->Error = Res.X[0];
    Result->State = Res.X[1];
    Result->StateData[0] = Res.X[2];
    Result->StateData[1] = Res.X[3];
    Result->StateData[2] = Res.X[4];

    return STATUS_SUCCESS;
}
