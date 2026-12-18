#include "../syna-touch/drv/hummer_rpmh.h"
#include "lock.h"

#define HR_TCS_OFF        0xD00u
#define HR_TCS_STRIDE     0x2A0u
#define HR_ACTIVE_N       3u
#define HR_DRV            2u
#define HR_WRITE_ACK      (8u | (1u << 8) | (1u << 16))
#define HR_DB_MAGIC       0x0C0330DBu
#define HR_DB_ENTRY       24u
#define HR_DB_SIZE        0x20000u

typedef struct _HR_LAYOUT
{
    ULONG Wait;
    ULONG Control;
    ULONG Status;
    ULONG Enable;
    ULONG MsgId;
    ULONG Addr;
    ULONG Data;
    ULONG CmdStatus;
    ULONG CmdStride;
} HR_LAYOUT;

static const HR_LAYOUT HrV2 = { 0x10, 0x14, 0x18, 0x1C, 0x30, 0x34, 0x38, 0x3C, 20 };
static const HR_LAYOUT HrV3 = { 0x20, 0x24, 0x28, 0x2C, 0x34, 0x38, 0x3C, 0x40, 24 };

static const UCHAR HrSBase[2] = { 8u, 16u };
static const USHORT HrHBase[2] = { 136u, 144u };

static
__declspec(noinline)
ULONG
HrRd (
    _In_ PUCHAR Base,
    _In_ ULONG  Off
    )
{
    return READ_REGISTER_ULONG ((PULONG)(Base + Off));
}

static
__declspec(noinline)
VOID
HrWr (
    _In_ PUCHAR Base,
    _In_ ULONG  Off,
    _In_ ULONG  Value
    )
{
    WRITE_REGISTER_ULONG ((PULONG)(Base + Off), Value);
    KeMemoryBarrier ();
}

static
NTSTATUS
HrSync (
    _In_ PHRPMH Ctx,
    _In_ ULONG  Off,
    _In_ ULONG  Value
    )
{
    ULONG Index;
    ULONG Observed = 0;

    HrWr (Ctx->Rsc, Off, Value);
    for (Index = 0; Index < 20; Index++) {
        Observed = HrRd (Ctx->Rsc, Off);
        if (Observed == Value) {
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor (1000);
    }
    return STATUS_IO_DEVICE_ERROR;
}

static
USHORT
HrDb16 (
    _In_ PHRPMH Ctx,
    _In_ ULONG  Off
    )
{
    return (USHORT)(HrRd (Ctx->Db, Off & ~3u) >> (8u * (Off & 3u)));
}

static
BOOLEAN
HrWalk (
    _In_  PHRPMH Ctx,
    _In_  const ULONG Key[2],
    _In_  ULONG SBase,
    _In_  ULONG HBase,
    _Out_ PULONG Address
    )
{
    ULONG Matches = 0;
    BOOLEAN HaveAddr = FALSE;
    ULONG I;
    ULONG J;

    for (I = 0; I < 8; I++) {
        ULONG Sh = SBase + 16u * I;
        ULONG Entries;
        ULONG Count;

        if (HrDb16 (Ctx, Sh) == 0) {
            break;
        }
        Entries = HBase + HrDb16 (Ctx, Sh + 2);
        Count = HrDb16 (Ctx, Sh + 6);
        if ((Entries & 3u) != 0 || Entries + Count * HR_DB_ENTRY > HR_DB_SIZE) {
            continue;
        }
        for (J = 0; J < Count; J++) {
            ULONG E = Entries + HR_DB_ENTRY * J;
            ULONG K0 = HrRd (Ctx->Db, E);
            ULONG K1 = HrRd (Ctx->Db, E + 4);
            ULONG A;

            if (K0 != Key[0] || K1 != Key[1]) {
                continue;
            }
            A = HrRd (Ctx->Db, E + 16);
            Matches++;
            if ((A & 0xFu) == 0 && !HaveAddr) {
                *Address = A;
                HaveAddr = TRUE;
            }
            if (!HaveAddr) {
                *Address = A;
            }
        }
    }

    return Matches != 0;
}

static
NTSTATUS
HrFind (
    _In_  PHRPMH Ctx,
    _In_  const CHAR *Res,
    _Out_ PULONG    Address
    )
{
    ULONG Key[2] = { 0, 0 };
    ULONG I;
    ULONG S;
    ULONG B;

    for (I = 0; I < 8 && Res[I] != 0; I++) {
        Key[I / 4] |= (ULONG)(UCHAR)Res[I] << (8u * (I % 4));
    }

    if (Ctx->SBase != 0) {
        if (HrWalk (Ctx, Key, Ctx->SBase, Ctx->HBase, Address)) return STATUS_SUCCESS;
    }

    for (S = 0; S < 2; S++) {
        for (B = 0; B < 2; B++) {
            if (HrWalk (Ctx, Key, HrSBase[S], HrHBase[B], Address)) {
                Ctx->SBase = HrSBase[S];
                Ctx->HBase = HrHBase[B];
                return STATUS_SUCCESS;
            }
        }
    }

    return STATUS_NOT_FOUND;
}

NTSTATUS
HrpmhInit (
    _Out_ PHRPMH Ctx,
    _In_  PUCHAR Rsc,
    _In_  PUCHAR CmdDb
    )
{
    ULONG Id;
    ULONG Config;
    ULONG NTcs;
    ULONG NCpt;
    ULONG DbMagic;

    if (Ctx == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory (Ctx, sizeof (*Ctx));
    Ctx->Rsc = Rsc;
    Ctx->Db = CmdDb;

    if (Rsc == NULL || CmdDb == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    Id = HrRd (Ctx->Rsc, 0);
    Config = HrRd (Ctx->Rsc, 0x0C);
    Ctx->Major = (Id >> 16) & 0xFFu;

    DbMagic = HrRd (Ctx->Db, 4);

    NTcs = (Config >> (6u * HR_DRV)) & 0x3Fu;
    NCpt = (Config >> 27) & 0x1Fu;

    if (!(Ctx->Major == 3 || Ctx->Major == 2) || NTcs < HR_ACTIVE_N || NTcs > 16 ||
        NCpt < 3 || NCpt > 16) {
        return STATUS_REVISION_MISMATCH;
    }

    if (DbMagic != HR_DB_MAGIC) return STATUS_NOT_FOUND;

    Ctx->Initialized = TRUE;
    return STATUS_SUCCESS;
}

static
NTSTATUS
HrTransferLocked (
    _In_ PHRPMH Ctx,
    _In_ ULONG Address,
    _In_ BOOLEAN Write,
    _Inout_ ULONG Values[3]
    )
{
    const HR_LAYOUT *L = Ctx->Major >= 3 ? &HrV3 : &HrV2;
    ULONG IrqEn;
    ULONG IrqSt;
    ULONG Chosen = 0xFFFFFFFFu;
    ULONG T;
    ULONG Base;
    ULONG Bit;
    static const ULONG Offsets[]={0,8,4};
    ULONG C;
    ULONG CmdBefore;
    ULONG IrqAfter;
    BOOLEAN Done = FALSE;
    BOOLEAN Triggered = FALSE;
    BOOLEAN CleanupOk = TRUE;
    ULONG Status;
    NTSTATUS NtStatus=STATUS_IO_DEVICE_ERROR;
    ULONGLONG Deadline;

    if (!Ctx->Initialized || Ctx->Faulted) return STATUS_INVALID_DEVICE_STATE;

    IrqEn = HrRd (Ctx->Rsc, HR_TCS_OFF);
    IrqSt = HrRd (Ctx->Rsc, HR_TCS_OFF + 4);
    if (IrqEn == MAXULONG || IrqSt == MAXULONG) {
        return STATUS_IO_DEVICE_ERROR;
    }

    ULONG Commands = (HrRd(Ctx->Rsc, 0xc) >> 27) & 31u;
    for (T = 0; T < HR_ACTIVE_N; T++) {
        ULONG B = HR_TCS_OFF + T * HR_TCS_STRIDE;
        ULONG St = HrRd(Ctx->Rsc, B + L->Status);
        ULONG Ctl = HrRd(Ctx->Rsc, B + L->Control);
        ULONG En = HrRd(Ctx->Rsc, B + L->Enable);
        ULONG Wt = HrRd(Ctx->Rsc, B + L->Wait);
        for (C = 0; C < Commands; C++) {
            ULONG Pending = HrRd(Ctx->Rsc, B + L->Addr + C * L->CmdStride);
            if ((En & (1u << C)) && (Pending & ~15u) == (Address & ~15u))return STATUS_DEVICE_BUSY;
        }
        if (St == MAXULONG || !(St & 1u) || Ctl || En || Wt || (IrqSt & (1u << T)))continue;
        if (Chosen == MAXULONG)Chosen = T;
    }

    if (Chosen == 0xFFFFFFFFu) {
        return STATUS_DEVICE_BUSY;
    }

    Base = HR_TCS_OFF + Chosen * HR_TCS_STRIDE;
    Bit = 1u << Chosen;

    if (!NT_SUCCESS (HrSync (Ctx, HR_TCS_OFF, IrqEn & ~Bit))) goto cleanup;

    for (C = 0; C < 3; C++) {
        ULONG Cmd = Base + C * L->CmdStride;
        if (!NT_SUCCESS (HrSync (Ctx, Cmd + L->MsgId, Write ? HR_WRITE_ACK : 0x108u)) ||
            !NT_SUCCESS (HrSync (Ctx, Cmd + L->Addr, Address + Offsets[C])) ||
            !NT_SUCCESS (HrSync (Ctx, Cmd + L->Data, Write ? Values[C] : 0u))) goto cleanup;
    }

    if (!NT_SUCCESS (HrSync (Ctx, Base + L->Wait, 7)) ||
        !NT_SUCCESS (HrSync (Ctx, Base + L->Enable, 7)) ||
        !NT_SUCCESS (HrSync (Ctx, Base + L->Control, 0)) ||
        !NT_SUCCESS (HrSync (Ctx, Base + L->Control, 1u << 16))) goto cleanup;

    for (C = 0; C < 3; C++) {
        CmdBefore = HrRd(Ctx->Rsc, Base + L->CmdStatus + C * L->CmdStride);
        if (CmdBefore == MAXULONG || (CmdBefore & 0x10100u) != 0) goto cleanup;
    }

    Triggered = TRUE;
    Deadline = KeQueryInterruptTime() + 1000000ULL;
    HrWr (Ctx->Rsc, Base + L->Control, (1u << 16) | (1u << 24));

    for (T = 0; T < 40 && !Done; T++) {
        BOOLEAN All = TRUE;
        ULONG C2;

        KeStallExecutionProcessor (1000);
        for (C2 = 0; C2 < 3; C2++) {
            ULONG Cs = HrRd (Ctx->Rsc, Base + L->CmdStatus + C2 * L->CmdStride);
            if (Cs == 0xFFFFFFFFu || (Cs & 0x10100u) != 0x10100u) {
                All = FALSE;
            }
        }
        Status = HrRd (Ctx->Rsc, Base + L->Status);
        Done = All && Status != 0 && Status != MAXULONG;
        if (KeQueryInterruptTime() >= Deadline) {
            break;
        }
    }

    NtStatus = Done ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
    if (Done && !Write) {
        for (C = 0; C < 3; C++) {
            Values[C] = HrRd(Ctx->Rsc, Base + L->CmdStatus + 4 + C * L->CmdStride);
            if (Values[C] == MAXULONG) NtStatus = STATUS_IO_DEVICE_ERROR;
        }
    }

cleanup:
    if (!Triggered || Done) {
        const ULONG reset[]={L->Control,L->Control,L->Enable,L->Wait};
        for(ULONG i=0;i<4;i++)
            if(!NT_SUCCESS(HrSync(Ctx,Base+reset[i],i?0:1u<<16)))CleanupOk=FALSE;
        if (Done) {
            HrWr (Ctx->Rsc, HR_TCS_OFF + 8, Bit);
            for (T = 0; T < 20; T++) {
                IrqAfter = HrRd(Ctx->Rsc, HR_TCS_OFF + 4);
                if (IrqAfter != MAXULONG && (IrqAfter & Bit) == 0) {
                    break;
                }
                KeStallExecutionProcessor(1000);
            }
            CleanupOk = T < 20 && CleanupOk;
        }
        if (CleanupOk) {
            ULONG Current = HrRd(Ctx->Rsc, HR_TCS_OFF);
            CleanupOk=Current!=MAXULONG && NT_SUCCESS(HrSync(Ctx,HR_TCS_OFF,(Current&~Bit)|(IrqEn&Bit)));
        }
    }
    if(!CleanupOk && NT_SUCCESS(NtStatus))NtStatus=STATUS_IO_DEVICE_ERROR;
    if(!NT_SUCCESS(NtStatus))Ctx->Faulted=TRUE;
    return NtStatus;
}
