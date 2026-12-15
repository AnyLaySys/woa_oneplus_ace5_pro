/* SPDX-License-Identifier: GPL-2.0-only */
#include <ntifs.h>

#include "gh.h"

static CONST PHYSICAL_ADDRESS GhLowestPhysical = { .QuadPart = 0 };
static CONST PHYSICAL_ADDRESS GhHighestPhysical = { .QuadPart = MAXULONG64 };
static CONST PHYSICAL_ADDRESS GhNoBoundary = { .QuadPart = 0 };

GH_PARCEL *GhParcelByLabel(GH_VM *Vm, ULONG32 Label)
{
    ULONG32 i;

    for (i = 0; i < GH_MAX_PARCELS; i++) {
        if (Vm->Parcels[i].InUse && Vm->Parcels[i].Label == Label) {
            return &Vm->Parcels[i];
        }
    }
    return NULL;
}

NTSTATUS GhParcelCreate(GH_VM *Vm, ULONG32 Label, PVOID Source,
                        ULONG32 Size, ULONG64 GuestPhysical)
{
    GH_PARCEL *Parcel = NULL;
    ULONG32 i;
    SIZE_T Aligned;
    NTSTATUS Status;

    if (Size == 0 || Size > GH_PARCEL_MAX_PAGES * PAGE_SIZE) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < GH_MAX_PARCELS; i++) {
        if (!Vm->Parcels[i].InUse) {
            Parcel = &Vm->Parcels[i];
            break;
        }
    }
    if (Parcel == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Guest memory must be page aligned in both size and placement, and the
     * Linux uapi requires page alignment from userspace as well. */
    Aligned = ROUND_TO_PAGES(Size);
    if ((GuestPhysical & (PAGE_SIZE - 1)) != 0) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Parcel, sizeof(*Parcel));

    Parcel->VirtualAddress = MmAllocateContiguousMemorySpecifyCacheNode(
        Aligned, GhLowestPhysical, GhHighestPhysical, GhNoBoundary,
        (Label == GH_DMA_LABEL || Label == GH_GPU_LABEL) ? MmCached : MmNonCached,
        MM_ANY_NODE_OK);
    if (Parcel->VirtualAddress == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Parcel->VirtualAddress, Aligned);

    if (Source != NULL) {
        __try {
            ProbeForRead(Source, Size, 1);
            RtlCopyMemory(Parcel->VirtualAddress, Source, Size);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Status = STATUS_INVALID_USER_BUFFER;
            goto fail;
        }
    }

    Parcel->PhysicalAddress = MmGetPhysicalAddress(Parcel->VirtualAddress);
    if (Parcel->PhysicalAddress.QuadPart == 0) {
        Status = STATUS_INVALID_PARAMETER;
        goto fail;
    }

    /*
     * No MDL is kept: the RM is given physical addresses and the hypervisor
     * maps the pages itself, so building a scatter list would only add state
     * that nothing consumes. The contiguous allocation is the interface.
     */
    Parcel->InUse = TRUE;
    Parcel->Label = Label;
    Parcel->Size = (ULONG32)Aligned;
    Parcel->GuestPhysical = GuestPhysical;
    Parcel->MemHandle = 0xffffffffUL;

    return STATUS_SUCCESS;

fail:
    MmFreeContiguousMemory(Parcel->VirtualAddress);
    RtlZeroMemory(Parcel, sizeof(*Parcel));
    return Status;
}

/*
 * Copy bytes into a parcel at a guest-physical offset. The offset is checked
 * against the parcel bounds, not the guest's idea of bounds, so a bad offset
 * cannot walk into the adjacent pool allocation.
 */
NTSTATUS GhParcelWrite(GH_VM *Vm, ULONG32 Label, ULONG64 GuestOffset,
                       PVOID Source, ULONG32 Size)
{
    GH_PARCEL *Parcel = GhParcelByLabel(Vm, Label);

    if (Parcel == NULL) {
        return STATUS_NOT_FOUND;
    }
    if (Parcel->Lent) {
        return STATUS_DEVICE_BUSY;
    }
    if (GuestOffset > Parcel->Size || Size > Parcel->Size - GuestOffset) {
        return STATUS_INVALID_PARAMETER;
    }

    __try {
        ProbeForRead(Source, Size, 1);
        RtlCopyMemory((PUCHAR)Parcel->VirtualAddress + GuestOffset, Source,
                      Size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }

    return STATUS_SUCCESS;
}

/* Copy bytes out of a parcel. Same bounds check as the write path. */
NTSTATUS GhParcelRead(GH_VM *Vm, ULONG32 Label, ULONG64 GuestOffset,
                      PVOID Dest, ULONG32 Size)
{
    GH_PARCEL *Parcel = GhParcelByLabel(Vm, Label);

    if (Parcel == NULL) {
        return STATUS_NOT_FOUND;
    }
    if (Parcel->Lent) {
        return STATUS_DEVICE_BUSY;
    }
    if (GuestOffset > Parcel->Size || Size > Parcel->Size - GuestOffset) {
        return STATUS_INVALID_PARAMETER;
    }

    __try {
        ProbeForWrite(Dest, Size, 1);
        RtlCopyMemory(Dest, (PUCHAR)Parcel->VirtualAddress + GuestOffset, Size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }

    return STATUS_SUCCESS;
}

VOID GhParcelDestroy(GH_VM *Vm, GH_PARCEL *Parcel)
{
    UNREFERENCED_PARAMETER(Vm);

    if (Parcel == NULL || !Parcel->InUse || Parcel->Registered) {
        return;
    }

    if (Parcel->VirtualAddress != NULL) {
        MmFreeContiguousMemory(Parcel->VirtualAddress);
    }

    RtlZeroMemory(Parcel, sizeof(*Parcel));
}

NTSTATUS GhMapShared(GH_VM *Vm, BOOLEAN Gpu, PFILE_OBJECT File, PULONG64 Address)
{
    GH_MAPPING *Map = Gpu ? &Vm->Gpu : &Vm->Dma;
    GH_PARCEL *Parcel = GhParcelByLabel(Vm, Gpu ? GH_GPU_LABEL : GH_DMA_LABEL);
    if (!Parcel || Parcel->Lent || Parcel->Size != (Gpu ? GH_GPU_SIZE : GH_DMA_SIZE)) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (Map->Address) {
        if (Map->File != File || Map->Process != PsGetCurrentProcess()) {
            return STATUS_ACCESS_DENIED;
        }
        *Address = (ULONG_PTR)Map->Address;
        return STATUS_SUCCESS;
    }

    PMDL Mdl = IoAllocateMdl(Parcel->VirtualAddress, Parcel->Size, FALSE, FALSE, NULL);
    if (!Mdl) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(Mdl);
    PVOID Mapping;
    __try {
        Mapping = MmMapLockedPagesSpecifyCache(Mdl, UserMode, MmCached, NULL,
                                               FALSE, NormalPagePriority | MdlMappingNoExecute);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        IoFreeMdl(Mdl);
        return GetExceptionCode();
    }

    Map->Mdl = Mdl;
    Map->Address = Mapping;
    Map->Process = PsGetCurrentProcess();
    ObReferenceObject(Map->Process);
    Map->File = File;
    *Address = (ULONG_PTR)Mapping;
    return STATUS_SUCCESS;
}

VOID GhUnmapShared(GH_MAPPING *Map)
{
    if (!Map->Address) {
        return;
    }
    KAPC_STATE State;
    BOOLEAN Attached = PsGetCurrentProcess() != Map->Process;
    if (Attached) {
        KeStackAttachProcess(Map->Process, &State);
    }
    MmUnmapLockedPages(Map->Address, Map->Mdl);
    if (Attached) {
        KeUnstackDetachProcess(&State);
    }
    IoFreeMdl(Map->Mdl);
    ObDereferenceObject(Map->Process);
    RtlZeroMemory(Map, sizeof(*Map));
}

VOID GhVmDestroy(GH_VM *Vm)
{
    ULONG32 i;

    GhUnmapShared(&Vm->Gpu);
    GhUnmapShared(&Vm->Dma);
    for (i = 0; i < GH_MAX_PARCELS; i++) {
        GhParcelDestroy(Vm, &Vm->Parcels[i]);
    }

    RtlZeroMemory(Vm, sizeof(*Vm));
}
