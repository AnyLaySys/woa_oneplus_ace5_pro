/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gh_dtb.c - find the Gunyah HypBootInfo and harvest the resource manager
 *            capability IDs from the devicetree fragments it points at.
 *
 * Qualcomm firmware describes the Gunyah environment with an SMC that returns
 * a small structure in firmware memory:
 *
 *     u32 magic;        0xc06b0071
 *     u32 version;      1
 *     u32 header_size;  0x60
 *     u32 reserved0;    1
 *     u32 fragment_count;
 *     u32 reserved1;
 *     struct { u64 phys; u32 size; u32 reserved; } fragment[2];
 *
 * Each fragment is a devicetree overlay. Fragment 0 adds
 * /hypervisor/qcom,resource-manager-rpc@<txcapid> whose reg property holds
 * the TX and RX message queue capability IDs, and /hypervisor/qcom,gunyah-vm
 * whose qcom,vmid property is the VMID this instance of Windows is running
 * as. Fragment 1 only touches the watchdog and SCM nodes.
 *
 * This is exactly the data the Linux driver gets from the live devicetree;
 * Windows has no devicetree, so it is read out of firmware memory here.
 */

#include <ntddk.h>

#include "gh.h"

#define HYP_INFO_GET_HYP_DTB_ADDRESS 0x42000609ULL
#define GH_BOOT_INFO_MAGIC           0xc06b0071UL
#define GH_BOOT_INFO_HEADER_SIZE     0x60
#define GH_BOOT_INFO_MAX_FRAGMENTS   2
#define GH_DTB_MAX_FRAGMENT          4096

#define FDT_MAGIC        0xd00dfeedUL
#define FDT_BEGIN_NODE   0x1
#define FDT_END_NODE     0x2
#define FDT_PROP         0x3
#define FDT_NOP          0x4
#define FDT_END          0x9
#define FDT_HDR_SIZE     40

extern VOID GhQualcommSmc(ULONG64 CallNumber, ULONG64 X0, ULONG64 X1,
                          ULONG64 X2, ULONG64 X3, ULONG64 X4, ULONG64 X5,
                          GH_HVC_RESULT *Result);

/* ------------------------------------------------------------------------- */
/* Small string helpers: the kernel CRT is not linked in.                    */
/* ------------------------------------------------------------------------- */

static BOOLEAN GhStrEq(const char *A, const char *B)
{
    while (*A != '\0' && *A == *B) {
        A++;
        B++;
    }
    return *A == *B;
}

static BOOLEAN GhStrPrefix(const char *String, const char *Prefix)
{
    while (*Prefix != '\0') {
        if (*String++ != *Prefix++) {
            return FALSE;
        }
    }
    return TRUE;
}

/* ------------------------------------------------------------------------- */
/* Big-endian readers and the read-only fragment copy                        */
/* ------------------------------------------------------------------------- */

static ULONG32 GhLe32(const UINT8 *P)
{
    return ((ULONG32)P[3] << 24) | ((ULONG32)P[2] << 16) |
           ((ULONG32)P[1] << 8) | (ULONG32)P[0];
}

static ULONG64 GhLe64(const UINT8 *P)
{
    return ((ULONG64)GhLe32(P + 4) << 32) | GhLe32(P);
}

static ULONG32 GhBe32(const UINT8 *P)
{
    return ((ULONG32)P[0] << 24) | ((ULONG32)P[1] << 16) |
           ((ULONG32)P[2] << 8) | (ULONG32)P[3];
}

static ULONG64 GhBe64(const UINT8 *P)
{
    return ((ULONG64)GhBe32(P) << 32) | GhBe32(P + 4);
}

static ULONG32 GhAlign4(ULONG32 Value)
{
    return (Value + 3) & ~3UL;
}

/*
 * Firmware regions are not mapped as normal memory for Windows; read a
 * fragment through a non-cached I/O mapping instead of memcpy.
 */
static NTSTATUS GhReadFirmware(ULONG64 Physical, PVOID Buffer, ULONG32 Length)
{
    UINT8 *Out = Buffer;
    ULONG32 Done = 0;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    /*
     * Walk page by page: a fragment may straddle a page boundary, and
     * MmMapIoSpaceEx only lets us map a bounded run. Firmware is not mapped
     * as normal memory for Windows, so this must be an I/O mapping.
     */
    while (Done < Length) {
        ULONG64 Current = Physical + Done;
        PHYSICAL_ADDRESS Page;
        ULONG32 OffsetInPage = (ULONG32)(Current & 0xFFF);
        ULONG32 Chunk = 0x1000 - OffsetInPage;
        const volatile UINT8 *Mapping;
        ULONG32 i;

        if (Chunk > Length - Done) {
            Chunk = Length - Done;
        }

        Page.QuadPart = Current & ~0xFFFULL;
        Mapping = MmMapIoSpaceEx(Page, 0x1000, PAGE_READONLY | PAGE_NOCACHE);
        if (Mapping == NULL) {
            Mapping = MmMapIoSpaceEx(Page, 0x1000, PAGE_READONLY);
        }
        if (Mapping == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        for (i = 0; i < Chunk; i++) {
            Out[Done + i] = Mapping[OffsetInPage + i];
        }

        MmUnmapIoSpace((PVOID)Mapping, 0x1000);
        Done += Chunk;
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* Minimal devicetree walker                                                 */
/* ------------------------------------------------------------------------- */

typedef struct _GH_FDT_WALK {
    const UINT8 *Struct;
    ULONG32 StructLength;
    const UINT8 *Strings;
    ULONG32 StringsLength;
    ULONG32 Depth;
    BOOLEAN InRmNode;
    BOOLEAN InVmNode;
    GH_BOOT_INFO *Info;
} GH_FDT_WALK;

static const char *GhNodeName(GH_FDT_WALK *W, ULONG32 Offset,
                              ULONG32 *NextOffset)
{
    ULONG32 End = Offset;

    while (End < W->StructLength && W->Struct[End] != 0) {
        End++;
    }
    if (End >= W->StructLength) {
        return NULL;
    }
    *NextOffset = GhAlign4(End + 1);
    return (const char *)(W->Struct + Offset);
}

static const char *GhPropName(GH_FDT_WALK *W, ULONG32 NameOffset)
{
    if (NameOffset >= W->StringsLength) {
        return NULL;
    }
    return (const char *)(W->Strings + NameOffset);
}

static VOID GhTakeProperty(GH_FDT_WALK *W, const char *Name, const UINT8 *Value,
                           ULONG32 Length)
{
    if (W->InRmNode) {
        if (GhStrEq(Name, "reg") && Length >= 16) {
            /* One address per entry with #size-cells = 0, so the property is
             * <tx_capid rx_capid>. Accept the two-entry form too in case a
             * future firmware adds sizes. */
            W->Info->TxCapId = GhBe64(Value);
            W->Info->RxCapId = GhBe64(Value + 8);
            W->Info->HaveRmQueues = TRUE;
        } else if (GhStrEq(Name, "qcom,tx-message-size") && Length >= 4) {
            W->Info->TxMsgSize = GhBe32(Value);
        } else if (GhStrEq(Name, "qcom,rx-message-size") && Length >= 4) {
            W->Info->RxMsgSize = GhBe32(Value);
        }
    } else if (W->InVmNode) {
        if (GhStrEq(Name, "qcom,vmid") && Length >= 4) {
            W->Info->SelfVmid = GhBe32(Value);
            W->Info->HaveVmid = TRUE;
        }
    }
}

static NTSTATUS GhWalkFdt(const UINT8 *Blob, ULONG32 Length, GH_BOOT_INFO *Info)
{
    GH_FDT_WALK W;
    ULONG32 Total;
    ULONG32 StructOffset;
    ULONG32 StructLength;
    ULONG32 StringsOffset;
    ULONG32 StringsLength;
    ULONG32 Offset = 0;

    if (Length < FDT_HDR_SIZE || GhBe32(Blob) != FDT_MAGIC) {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    Total = GhBe32(Blob + 4);
    StructOffset = GhBe32(Blob + 8);
    StringsOffset = GhBe32(Blob + 12);
    StructLength = GhBe32(Blob + 36);
    StringsLength = GhBe32(Blob + 32);

    if (Total > Length || StructOffset + StructLength > Length ||
        StringsOffset + StringsLength > Length) {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    RtlZeroMemory(&W, sizeof(W));
    W.Struct = Blob + StructOffset;
    W.StructLength = StructLength;
    W.Strings = Blob + StringsOffset;
    W.StringsLength = StringsLength;
    W.Info = Info;

    while (Offset + 4 <= W.StructLength) {
        ULONG32 Token = GhBe32(W.Struct + Offset);

        Offset += 4;

        switch (Token) {
        case FDT_BEGIN_NODE: {
            ULONG32 Next = 0;
            const char *Name = GhNodeName(&W, Offset, &Next);

            if (Name == NULL) {
                return STATUS_INVALID_IMAGE_FORMAT;
            }
            Offset = Next;
            W.Depth++;

            /* Track exactly the two nodes whose properties we consume. Both
             * are leaves, so a single pair of flags is enough. */
            if (GhStrPrefix(Name, "qcom,resource-manager-rpc@")) {
                W.InRmNode = TRUE;
            } else if (GhStrEq(Name, "qcom,gunyah-vm")) {
                W.InVmNode = TRUE;
            }
            break;
        }

        case FDT_END_NODE:
            if (W.Depth == 0) {
                return STATUS_INVALID_IMAGE_FORMAT;
            }
            W.Depth--;
            /* The RM and VM nodes are leaves, so their end node always
             * closes them. */
            if (W.InRmNode || W.InVmNode) {
                W.InRmNode = FALSE;
                W.InVmNode = FALSE;
            }
            break;

        case FDT_PROP: {
            ULONG32 PropLength;
            ULONG32 NameOffset;
            ULONG32 ValueOffset;
            const char *Name;

            if (Offset + 8 > W.StructLength) {
                return STATUS_INVALID_IMAGE_FORMAT;
            }
            PropLength = GhBe32(W.Struct + Offset);
            NameOffset = GhBe32(W.Struct + Offset + 4);
            Offset += 8;

            if (Offset + PropLength > W.StructLength) {
                return STATUS_INVALID_IMAGE_FORMAT;
            }
            ValueOffset = Offset;
            Offset = GhAlign4(Offset + PropLength);

            Name = GhPropName(&W, NameOffset);
            if (Name != NULL) {
                GhTakeProperty(&W, Name, W.Struct + ValueOffset, PropLength);
            }
            break;
        }

        case FDT_NOP:
            break;

        case FDT_END:
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_IMAGE_FORMAT;
        }
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* Entry point                                                               */
/* ------------------------------------------------------------------------- */

NTSTATUS GhDiscoverBootInfo(GH_BOOT_INFO *Info)
{
    GH_HVC_RESULT Res;
    UINT8 Header[GH_BOOT_INFO_HEADER_SIZE];
    ULONG64 Address;
    ULONG32 FragmentCount;
    ULONG32 Index;
    NTSTATUS Status;

    RtlZeroMemory(Info, sizeof(*Info));

    RtlZeroMemory(&Res, sizeof(Res));
    GhQualcommSmc(HYP_INFO_GET_HYP_DTB_ADDRESS, 0, 0, 0, 0, 0, 0, &Res);

    if (Res.X[0] != 0 || Res.X[1] == 0) {
        return STATUS_NOT_FOUND;
    }

    Address = Res.X[1];
    Info->HeaderPhys = Address;

    Status = GhReadFirmware(Address, Header, sizeof(Header));
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    /* The HypBootInfo header is a little-endian firmware structure: two
     * 32-bit words (magic, version), two words (header size 0x60, flags),
     * the fragment count, and a reserved word, then the fragment array. */
    if (GhLe32(Header) != GH_BOOT_INFO_MAGIC) {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    FragmentCount = GhLe32(Header + 20);
    if (FragmentCount == 0 || FragmentCount > GH_BOOT_INFO_MAX_FRAGMENTS) {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    Info->Found = TRUE;

    for (Index = 0; Index < FragmentCount; Index++) {
        /* Header layout after the 24-byte preamble (see the comment at the
         * top of the file): fragment[].phys / .size are 16 bytes apart. */
        ULONG64 Phys = GhLe64(Header + 24 + Index * 16);
        ULONG32 Size = GhLe32(Header + 24 + Index * 16 + 8);
        PUCHAR Fragment;

        if (Phys == 0 || Size == 0 || Size > GH_DTB_MAX_FRAGMENT) {
            continue;
        }

        Fragment = ExAllocatePool2(POOL_FLAG_NON_PAGED, GH_DTB_MAX_FRAGMENT,
                                   GH_TAG);
        if (Fragment == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Status = GhReadFirmware(Phys, Fragment, Size);
        if (NT_SUCCESS(Status)) {
            GhWalkFdt(Fragment, Size, Info);
        }

        ExFreePoolWithTag(Fragment, GH_TAG);
    }

    return Info->HaveRmQueues ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}
