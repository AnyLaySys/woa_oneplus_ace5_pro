/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * driver.c - qcom_gunyah.sys: a WDM driver that exposes Gunyah to Windows user mode.
 *
 * The driver is deliberately small and does not try to be a virtualisation
 * framework. It provides exactly the primitives a VMM running on Windows
 * needs to drive Gunyah directly:
 *
 *   - capability discovery (hypervisor UUID, API version, RM queue IDs)
 *   - physically contiguous guest memory that the RM can be given
 *   - a serialised RPC channel to the Gunyah resource manager
 *   - the vCPU run hypercall
 *
 * Everything that decides *what* to ask the resource manager (allocating a
 * VMID, sharing a parcel, configuring the image, starting the VM) lives in
 * user mode, so protocol mistakes do not bugcheck the machine.
 */

#include <ntifs.h>

#include "gh.h"

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * The IOCTLs use METHOD_BUFFERED, so the request structure itself is always
 * kernel memory. What is not trusted is any pointer *inside* that structure:
 * those come straight from the caller. ProbeForRead raises on a bad address,
 * so it has to run inside SEH.
 */
static BOOLEAN GhCheckBuffer(PVOID Buffer, ULONG32 Length)
{
    if (Length == 0) {
        return TRUE;
    }
    if (Buffer == NULL) {
        return FALSE;
    }

    /*
     * Alignment 1: the caller's RM request and reply buffers are ordinary
     * user-mode allocations of arbitrary size (a 2-byte VMID is a common
     * one), so requiring 4-byte alignment here would reject valid buffers
     * with STATUS_DATATYPE_MISALIGNMENT.
     */
    __try {
        ProbeForRead(Buffer, Length, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }

    return TRUE;
}

static BOOLEAN GhCheckOutputBuffer(PVOID Buffer, ULONG32 Length)
{
    if (Length == 0) {
        return TRUE;
    }
    if (Buffer == NULL) {
        return FALSE;
    }

    __try {
        ProbeForWrite(Buffer, Length, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }

    return TRUE;
}

static NTSTATUS GhCopyOut(PVOID Target, PVOID Source, ULONG32 Length)
{
    if (Length == 0) {
        return STATUS_SUCCESS;
    }
    if (!GhCheckOutputBuffer(Target, Length)) {
        return STATUS_INVALID_USER_BUFFER;
    }

    __try {
        RtlCopyMemory(Target, Source, Length);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return STATUS_INVALID_USER_BUFFER;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS GhCopyIn(PVOID Target, PVOID Source, ULONG32 Length)
{
    if (Length == 0) {
        return STATUS_SUCCESS;
    }
    if (!GhCheckBuffer(Source, Length)) {
        return STATUS_INVALID_USER_BUFFER;
    }

    __try {
        RtlCopyMemory(Target, Source, Length);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return STATUS_INVALID_USER_BUFFER;
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* RM wrappers used by user mode                                            */
/* ------------------------------------------------------------------------- */

/*
 * The VMM submits one RM request at a time. The reply payload is copied back
 * verbatim, including the RM status word, so the VMM can inspect error codes
 * itself instead of guessing from a translated NTSTATUS.
 */
static NTSTATUS GhHandleRmCall(PGH_DEVICE_EXTENSION Dev,
                               GH_RM_CALL *Call, ULONG32 InputLength)
{
    const ULONG32 MemLend = 0x51000012;
    const ULONG32 MemShare = 0x51000013;
    const ULONG32 MemReclaim = 0x51000015;
    ULONG32 ReplySize = 0;
    ULONG32 RmStatus = 0;
    ULONG32 Handle = 0xffffffffUL;
    ULONG32 RequestWords[7 + 4 * GH_MAX_PARCELS];
    ULONG32 AclCount = Call->MessageId == MemLend ? 1 : 2;
    ULONG32 SglIndex = 3 + AclCount;
    BOOLEAN Transfer = Call->MessageId == MemLend || Call->MessageId == MemShare;
    ULONG32 i;
    BOOLEAN Submitted;
    BOOLEAN Transferred[GH_MAX_PARCELS] = {0};
    PVOID Request = (PVOID)(ULONG_PTR)Call->Request;
    PVOID Reply = (PVOID)(ULONG_PTR)Call->Reply;
    NTSTATUS Status;

    if (InputLength < sizeof(*Call)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (Call->RequestSize > GH_RM_MAX_FRAGMENTS * GH_MSGQ_MAX_MSG) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Call->ReplyCapacity > 64 * 1024) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!GhCheckBuffer((PVOID)(ULONG_PTR)Call->Request, Call->RequestSize)) {
        return STATUS_INVALID_USER_BUFFER;
    }
    if (!GhCheckOutputBuffer((PVOID)(ULONG_PTR)Call->Reply,
                             Call->ReplyCapacity)) {
        return STATUS_INVALID_USER_BUFFER;
    }

    /* Track every allocation referenced by the same RM memory handle. */
    if (Transfer || (Call->MessageId == MemReclaim && Call->RequestSize == 8)) {
        if (Call->RequestSize > sizeof(RequestWords)) {
            return STATUS_INVALID_PARAMETER;
        }
        Status = GhCopyIn(RequestWords, Request, Call->RequestSize);
        if (!NT_SUCCESS(Status)) {
            return Status;
        }
        Request = RequestWords;
    }
    if (Transfer) {
        if (Call->RequestSize < (SglIndex + 6) * sizeof(ULONG32) ||
            Call->ReplyCapacity != sizeof(Handle) ||
            RequestWords[2] != AclCount) {
            return STATUS_INVALID_PARAMETER;
        }
        ULONG32 Count = RequestWords[SglIndex];
        if (!Count || Count > GH_MAX_PARCELS ||
            Call->RequestSize != (SglIndex + 2 + 4 * Count) * sizeof(ULONG32)) {
            return STATUS_INVALID_PARAMETER;
        }
        for (i = 0; i < Count; i++) {
            const ULONG32 *Run = RequestWords + SglIndex + 1 + 4 * i;
            ULONG64 Physical = ((ULONG64)Run[1] << 32) | Run[0];
            ULONG64 Size = ((ULONG64)Run[3] << 32) | Run[2];
            for (ULONG32 j = 0; j < GH_MAX_PARCELS; j++) {
                GH_PARCEL *Parcel = &Dev->Vm.Parcels[j];
                if (Parcel->InUse && (ULONG64)Parcel->PhysicalAddress.QuadPart == Physical &&
                    Parcel->Size == Size) {
                    if (Parcel->Registered) {
                        return STATUS_DEVICE_BUSY;
                    }
                    Transferred[j] = TRUE;
                    break;
                }
            }
        }
        for (i = 0; i < GH_MAX_PARCELS; i++) {
            if (Transferred[i]) {
                Dev->Vm.Parcels[i].Registered = TRUE;
                Dev->Vm.Parcels[i].Lent = Call->MessageId == MemLend;
            }
        }
        Reply = &Handle;
    }

    /*
     * The RM channel exists independently of any VM this driver manages: the
     * VMM has to allocate a VMID before it can call CREATE_VM. Seed the queue
     * capabilities from the boot info so early calls work.
     */
    Dev->Vm.TxCapId = Dev->Boot.TxCapId;
    Dev->Vm.RxCapId = Dev->Boot.RxCapId;
    Dev->Vm.TxMsgSize = Dev->Boot.TxMsgSize;
    Dev->Vm.RxMsgSize = Dev->Boot.RxMsgSize;

    Status = GhRmCall(&Dev->Vm, Call->MessageId, Request, Call->RequestSize,
                      Reply, Call->ReplyCapacity,
                      &ReplySize, &RmStatus,
                      Call->TimeoutMs ? Call->TimeoutMs
                                      : GH_RM_DEFAULT_TIMEOUT_MS, &Submitted);

    Call->ReplySize = ReplySize;
    Call->RmStatus = RmStatus;

    if (Transfer) {
        for (i = 0; i < GH_MAX_PARCELS; i++) {
            if (!Transferred[i]) {
                continue;
            }
            GH_PARCEL *Parcel = &Dev->Vm.Parcels[i];
            if (!Submitted || (NT_SUCCESS(Status) && RmStatus != 0)) {
                Parcel->Lent = FALSE;
                Parcel->Registered = FALSE;
            } else if (NT_SUCCESS(Status) && ReplySize == sizeof(Handle)) {
                Parcel->MemHandle = Handle;
            }
        }
        return NT_SUCCESS(Status) ?
               GhCopyOut((PVOID)(ULONG_PTR)Call->Reply, &Handle, ReplySize) : Status;
    }
    if (NT_SUCCESS(Status) && Call->MessageId == MemReclaim &&
        Request == RequestWords && RmStatus == 0) {
        for (i = 0; i < GH_MAX_PARCELS; i++) {
            GH_PARCEL *Parcel = &Dev->Vm.Parcels[i];

            if (Parcel->Registered && Parcel->MemHandle == RequestWords[0]) {
                Parcel->Lent = FALSE;
                Parcel->Registered = FALSE;
                Parcel->MemHandle = 0xffffffffUL;
            }
        }
    }

    return Status;
}

/* ------------------------------------------------------------------------- */
/* VM creation                                                               */
/* ------------------------------------------------------------------------- */

static NTSTATUS GhHandleCreateVm(PGH_DEVICE_EXTENSION Dev,
                                 GH_CREATE_VM *Request, ULONG32 InputLength,
                                 ULONG32 OutputLength)
{
    GH_BLOB *Blobs;
    ULONG32 i;
    NTSTATUS Status;

    if (InputLength < sizeof(*Request) || OutputLength < sizeof(*Request)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (Request->BlobCount == 0 || Request->BlobCount > GH_MAX_PARCELS) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Request->VcpuCount == 0 || Request->VcpuCount > GH_MAX_VCPUS) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Request->BlobDescriptors == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    Blobs = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                            sizeof(GH_BLOB) * Request->BlobCount, GH_TAG);
    if (Blobs == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = GhCopyIn(Blobs, (PVOID)(ULONG_PTR)Request->BlobDescriptors,
                      sizeof(GH_BLOB) * Request->BlobCount);
    if (!NT_SUCCESS(Status)) {
        ExFreePoolWithTag(Blobs, GH_TAG);
        return Status;
    }

    if (Dev->Vm.InUse) {
        ExFreePoolWithTag(Blobs, GH_TAG);
        return STATUS_DEVICE_BUSY;
    }

    RtlZeroMemory(&Dev->Vm, sizeof(Dev->Vm));
    KeInitializeSpinLock(&Dev->Vm.QueueLock);
    Dev->Vm.TxCapId = Dev->Boot.TxCapId;
    Dev->Vm.RxCapId = Dev->Boot.RxCapId;
    Dev->Vm.TxMsgSize = Dev->Boot.TxMsgSize;
    Dev->Vm.RxMsgSize = Dev->Boot.RxMsgSize;
    Dev->Vm.VcpuCount = Request->VcpuCount;
    Dev->Vm.SelfVmid = Dev->Boot.SelfVmid;
    Dev->Vm.Protected =
        (Request->Flags & GH_CREATE_FLAG_PROTECTED) ? TRUE : FALSE;
    Dev->Vm.InUse = TRUE;

    for (i = 0; i < Request->BlobCount; i++) {
        GH_BLOB *Blob = &Blobs[i];
        GH_PARCEL *Parcel;

        /*
         * The firmware parcel is sized to the whole IPA window rather than to
         * the image, so it is validated against the window, not the file
         * limit (which the VMM already enforces on the file itself).
         */
        if (Blob->Kind == GH_BLOB_FIRMWARE &&
            Blob->Size > GH_FW_SIZE_MAX) {
            Status = STATUS_INVALID_PARAMETER;
            Dev->Vm.InUse = FALSE;
            GhVmDestroy(&Dev->Vm);
            ExFreePoolWithTag(Blobs, GH_TAG);
            return Status;
        }

        Status = GhParcelCreate(&Dev->Vm, Blob->Label,
                                (PVOID)(ULONG_PTR)Blob->UserAddress,
                                Blob->Size, Blob->GuestPhysical);
        if (!NT_SUCCESS(Status)) {
            Dev->Vm.InUse = FALSE;
            GhVmDestroy(&Dev->Vm);
            ExFreePoolWithTag(Blobs, GH_TAG);
            return Status;
        }

        Parcel = GhParcelByLabel(&Dev->Vm, Blob->Label);
        if (Parcel != NULL) {
            Blob->GuestPhysical = Parcel->GuestPhysical;
        }
    }

    /* Copy the resolved guest physical addresses back to the caller. */
    Status = GhCopyOut((PVOID)(ULONG_PTR)Request->BlobDescriptors, Blobs,
                       sizeof(GH_BLOB) * Request->BlobCount);
    ExFreePoolWithTag(Blobs, GH_TAG);

    if (!NT_SUCCESS(Status)) {
        Dev->Vm.InUse = FALSE;
        GhVmDestroy(&Dev->Vm);
        return Status;
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* vCPU                                                                      */
/* ------------------------------------------------------------------------- */

static NTSTATUS GhHandleGetVcpu(PGH_DEVICE_EXTENSION Dev, GH_VCPU_ARG *Arg,
                                ULONG32 InputLength)
{
    if (InputLength < sizeof(*Arg)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Dev->Vm.InUse || Arg->VcpuIndex >= Dev->Vm.VcpuCount) {
        return STATUS_INVALID_PARAMETER;
    }

    Arg->CapId = Dev->Vm.VcpuCapIds[Arg->VcpuIndex];
    if (Arg->CapId == 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS GhHandleSetVcpu(PGH_DEVICE_EXTENSION Dev, GH_VCPU_ARG *Arg,
                                ULONG32 InputLength)
{
    if (InputLength < sizeof(*Arg)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Dev->Vm.InUse || Arg->VcpuIndex >= Dev->Vm.VcpuCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Arg->CapId == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    Dev->Vm.VcpuCapIds[Arg->VcpuIndex] = Arg->CapId;
    return STATUS_SUCCESS;
}

static NTSTATUS GhHandleGetParcel(PGH_DEVICE_EXTENSION Dev,
                                  GH_PARCEL_QUERY *Query,
                                  ULONG32 InputLength)
{
    GH_PARCEL *Parcel;

    if (InputLength < sizeof(*Query)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Dev->Vm.InUse) {
        return STATUS_DEVICE_NOT_READY;
    }

    Parcel = GhParcelByLabel(&Dev->Vm, Query->Label);
    if (Parcel == NULL) {
        return STATUS_NOT_FOUND;
    }

    Query->Size = Parcel->Size;
    Query->GuestPhysical = Parcel->GuestPhysical;
    Query->PhysicalAddress = Parcel->PhysicalAddress.QuadPart;
    return STATUS_SUCCESS;
}

/*
 * Run one vCPU until Gunyah returns control. The caller owns the resume data
 * across MMIO exits, exactly like the Linux vcpu run ioctl: in the MMIO read
 * case the host puts the value it wants the guest to see in ResumeData[0].
 */
static NTSTATUS GhHandleVcpuRun(PGH_DEVICE_EXTENSION Dev, GH_VCPU_RUN *Run,
                                ULONG32 InputLength, ULONG32 OutputLength)
{
    GH_VCPU_HYPERCALL_RESULT Result;
    ULONG64 Start;
    ULONG64 End;
    ULONG64 CapId;

    if (InputLength < sizeof(*Run) || OutputLength < sizeof(*Run)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Dev->Vm.InUse || Run->VcpuIndex >= Dev->Vm.VcpuCount) {
        return STATUS_INVALID_PARAMETER;
    }

    CapId = Dev->Vm.VcpuCapIds[Run->VcpuIndex];
    if (CapId == 0) {
        return STATUS_DEVICE_NOT_READY;
    }

    Start = KeQueryInterruptTime();

    RtlZeroMemory(&Result, sizeof(Result));

    /*
     * Gunyah dereferences the resume-data buffer in the calling thread's
     * address space, so it must be non-paged and resident. It lives in the
     * IRP's kernel stack, which is never paged, and this call runs at
     * PASSIVE_LEVEL in a normal thread, like the Linux vcpu_run ioctl.
     * Nothing here allocates or waits, so it cannot be paged out mid-call.
     */
    GhVcpuRun(CapId, Run->ResumeData, &Result);

    End = KeQueryInterruptTime();
    Run->ElapsedMicroseconds = (End - Start) / 10;

    Run->GhError = Result.Error;
    Run->State = Result.State;
    Run->StateData[0] = Result.StateData[0];
    Run->StateData[1] = Result.StateData[1];
    Run->StateData[2] = Result.StateData[2];

    return STATUS_SUCCESS;
}

/*
 * Hand the parcel to the secure world before the RM sees it. On success the
 * memory belongs to the destination VMID and HLOS can no longer touch it,
 * which is why this must run after the image and DTB are in place.
 */
static NTSTATUS GhHandleScmAssign(GH_SCM_ASSIGN *Assign, ULONG32 InputLength)
{
    ULONG32 Result = 0;
    NTSTATUS Status;

    if (InputLength < sizeof(*Assign)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (Assign->Size == 0 || Assign->DestVmid == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    Status = GhScmAssignMemory(Assign->PhysicalAddress, Assign->Size,
                               Assign->DestVmid, Assign->DestPerms, &Result);

    Assign->Result = Result;
    Assign->ScmStatus = (ULONG32)Status;

    /*
     * Report the SCM outcome through the structure instead of through the
     * ioctl status. METHOD_BUFFERED only copies the output buffer back when
     * IoStatus.Information is non-zero, and that is zero for a failing
     * request, so returning failure here would hide the very error code the
     * caller needs to diagnose the call. The VMM decides what a non-zero
     * Result means.
     */
    return STATUS_SUCCESS;
}

/*
 * Ask the RM which VM this is. Needed before share/assign because the source
 * owner in an SCM assign is the caller's own VMID, not HLOS.
 */
static NTSTATUS GhHandleQueryVmid(PGH_DEVICE_EXTENSION Dev, PVOID Buffer,
                                  ULONG32 InputLength, ULONG32 OutputLength)
{
    ULONG32 *Vmid = Buffer;

    if (InputLength < sizeof(*Vmid) || OutputLength < sizeof(*Vmid)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Dev->Vm.InUse) {
        return STATUS_DEVICE_NOT_READY;
    }

    *Vmid = Dev->Vm.SelfVmid;
    return Dev->Vm.SelfVmid != 0 ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

static NTSTATUS GhHandleWriteParcel(PGH_DEVICE_EXTENSION Dev,
                                    GH_PARCEL_WRITE *Write,
                                    ULONG32 InputLength)
{
    if (InputLength < sizeof(*Write)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Dev->Vm.InUse) {
        return STATUS_DEVICE_NOT_READY;
    }
    if (Write->Size == 0 || Write->Size > (16u << 20)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!GhCheckBuffer((PVOID)(ULONG_PTR)Write->UserAddress, Write->Size)) {
        return STATUS_INVALID_USER_BUFFER;
    }

    return GhParcelWrite(&Dev->Vm, Write->Label, Write->GuestOffset,
                         (PVOID)(ULONG_PTR)Write->UserAddress, Write->Size);
}

static NTSTATUS GhHandleReadParcel(PGH_DEVICE_EXTENSION Dev,
                                   GH_PARCEL_READ *Read,
                                   ULONG32 InputLength)
{
    if (InputLength < sizeof(*Read)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Dev->Vm.InUse) {
        return STATUS_DEVICE_NOT_READY;
    }
    if (Read->Size == 0 || Read->Size > (16u << 20)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!GhCheckOutputBuffer((PVOID)(ULONG_PTR)Read->UserAddress, Read->Size)) {
        return STATUS_INVALID_USER_BUFFER;
    }

    return GhParcelRead(&Dev->Vm, Read->Label, Read->GuestOffset,
                        (PVOID)(ULONG_PTR)Read->UserAddress, Read->Size);
}

/*
 * The VM is started by the VMM, which is the party that has already driven
 * the resource manager through MEM_SHARE, VM_CONFIGURE and VM_INIT. All this
 * ioctl does is hand back the VMID the VMM allocated so the boot context
 * provenance is visible in one place.
 */
static NTSTATUS GhHandleVmStart(PGH_DEVICE_EXTENSION Dev, GH_VM_READY *Ready,
                                ULONG32 InputLength)
{
    GH_PARCEL *Shared;

    if (InputLength < sizeof(*Ready)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Dev->Vm.InUse || Ready->Vmid == 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    if (Ready->VcpuCount != Dev->Vm.VcpuCount) {
        return STATUS_INVALID_PARAMETER;
    }

    Shared = GhParcelByLabel(&Dev->Vm, 0);
    if (Shared == NULL) {
        return STATUS_NOT_FOUND;
    }
    if (Ready->SharedPageGpa >= Shared->Size) {
        return STATUS_INVALID_PARAMETER;
    }

    /*
     * The VMM has already written the shared page through WRITE_PARCEL, and
     * the guest will overwrite parts of it. Do not touch the contents here:
     * clobbering them would erase the epoch the VMM uses to tell a fresh
     * guest run from a stale one.
     */
    Dev->Vm.Vmid = Ready->Vmid;

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* Device control                                                            */
/* ------------------------------------------------------------------------- */

static NTSTATUS GhQueryInfo(PGH_DEVICE_EXTENSION Dev, GH_INFO *Info,
                            ULONG32 InputLength, ULONG32 OutputLength)
{
    if (InputLength < sizeof(*Info) || OutputLength < sizeof(*Info)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    RtlZeroMemory(Info, sizeof(*Info));

    Info->GunyahUuid[0] = Dev->Hyp.Uuid[0];
    Info->GunyahUuid[1] = Dev->Hyp.Uuid[1];
    Info->GunyahUuid[2] = Dev->Hyp.Uuid[2];
    Info->GunyahUuid[3] = Dev->Hyp.Uuid[3];
    Info->ApiInfo = Dev->Hyp.ApiInfo;
    Info->ApiFlags[0] = Dev->Hyp.ApiFlags[0];
    Info->ApiFlags[1] = Dev->Hyp.ApiFlags[1];
    Info->ApiFlags[2] = Dev->Hyp.ApiFlags[2];

    Info->TxCapId = Dev->Boot.TxCapId;
    Info->RxCapId = Dev->Boot.RxCapId;
    Info->TxMaxMsgSize = Dev->Boot.TxMsgSize;
    Info->RxMaxMsgSize = Dev->Boot.RxMsgSize;
    Info->SelfVmid = Dev->Boot.SelfVmid;
    Info->HaveSelfVmid = Dev->Boot.HaveVmid ? 1 : 0;
    Info->PageSize = PAGE_SIZE;

    if (Dev->Hyp.Present) {
        Info->Flags |= GH_INFO_FLAG_GUNYAH_PRESENT;
    }
    if (Dev->Boot.HaveRmQueues) {
        Info->Flags |= GH_INFO_FLAG_RM_QUEUES_FOUND;
    }
    if (Dev->Boot.Found) {
        Info->Flags |= GH_INFO_FLAG_BOOT_DTB_FOUND;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS GhComplete(PIRP Irp, NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    if (!NT_SUCCESS(Status)) Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS GhDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack;
    PGH_DEVICE_EXTENSION Dev = DeviceObject->DeviceExtension;
    ULONG32 Code;
    ULONG32 InputLength;
    ULONG32 OutputLength;
    PVOID SystemBuffer;
    NTSTATUS Status = IoAcquireRemoveLock(&Dev->RemoveLock, Irp);
    if (!NT_SUCCESS(Status)) return GhComplete(Irp, Status);
    if (!ReadAcquire(&Dev->Started) || ReadAcquire(&Dev->Quiesced)) {
        IoReleaseRemoveLock(&Dev->RemoveLock, Irp);
        return GhComplete(Irp, STATUS_DEVICE_NOT_READY);
    }

    Status = STATUS_INVALID_DEVICE_REQUEST;
    Stack = IoGetCurrentIrpStackLocation(Irp);
    Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    OutputLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    SystemBuffer = Irp->AssociatedIrp.SystemBuffer;

    /*
     * InputBufferLength and OutputBufferLength can differ. Hand the handlers
     * the smaller of the two so no handler trusts a length the method did not
     * actually allocate for.
     */
    if (InputLength > OutputLength) {
        InputLength = OutputLength;
    }

    switch (Code) {
    case GH_IOCTL_QUERY:
        Status = GhQueryInfo(Dev, SystemBuffer, InputLength, OutputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_INFO);
        }
        break;

    case GH_IOCTL_CREATE_VM:
        Status = GhHandleCreateVm(Dev, SystemBuffer, InputLength, OutputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_CREATE_VM);
        }
        break;

    case GH_IOCTL_RM_CALL:
        Status = GhHandleRmCall(Dev, SystemBuffer, InputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_RM_CALL);
        }
        break;

    case GH_IOCTL_GET_VCPU:
        Status = GhHandleGetVcpu(Dev, SystemBuffer, InputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_VCPU_ARG);
        }
        break;

    case GH_IOCTL_SET_VCPU:
        Status = GhHandleSetVcpu(Dev, SystemBuffer, InputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_VCPU_ARG);
        }
        break;

    case GH_IOCTL_GET_PARCEL:
        Status = GhHandleGetParcel(Dev, SystemBuffer, InputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_PARCEL_QUERY);
        }
        break;

    case GH_IOCTL_MAP_DMA:
    case GH_IOCTL_MAP_GPU:
        if (OutputLength < sizeof(ULONG64)) {
            Status = STATUS_BUFFER_TOO_SMALL;
        } else if (Stack->FileObject->FsContext != PsGetCurrentProcess() ||
                   IoGetRequestorProcess(Irp) != PsGetCurrentProcess()) {
            Status = STATUS_ACCESS_DENIED;
        } else {
            Status = GhMapShared(&Dev->Vm, Stack->Parameters.DeviceIoControl.IoControlCode == GH_IOCTL_MAP_GPU,
                                 Stack->FileObject, SystemBuffer);
            if (NT_SUCCESS(Status)) {
                Irp->IoStatus.Information = sizeof(ULONG64);
            }
        }
        break;

    case GH_IOCTL_SCM_ASSIGN:
        Status = GhHandleScmAssign(SystemBuffer, InputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_SCM_ASSIGN);
        }
        break;

    case GH_IOCTL_QUERY_VMID:
        Status = GhHandleQueryVmid(Dev, SystemBuffer, InputLength,
                                   OutputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(ULONG32);
        }
        break;

    case GH_IOCTL_WRITE_PARCEL:
        Status = GhHandleWriteParcel(Dev, SystemBuffer, InputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_PARCEL_WRITE);
        }
        break;

    case GH_IOCTL_READ_PARCEL:
        Status = GhHandleReadParcel(Dev, SystemBuffer, InputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_PARCEL_READ);
        }
        break;

    case GH_IOCTL_DOORBELL: {
        GH_DOORBELL *Bell = SystemBuffer;
        if (InputLength < sizeof(*Bell) || OutputLength < sizeof(*Bell)) {
            Status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        if (!Dev->Vm.InUse || Bell->Asserted > 1) {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
        Bell->Result = GhDoorbell(Bell->CapId, Bell->Asserted != 0);
        Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(*Bell);
        break;
    }

    case GH_IOCTL_VM_START:
        Status = GhHandleVmStart(Dev, SystemBuffer, InputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_VM_READY);
        }
        break;

    case GH_IOCTL_VCPU_RUN:
        Status = GhHandleVcpuRun(Dev, SystemBuffer, InputLength, OutputLength);
        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = sizeof(GH_VCPU_RUN);
        }
        break;

    default:
        Status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    IoReleaseRemoveLock(&Dev->RemoveLock, Irp);
    return GhComplete(Irp, Status);
}

static NTSTATUS GhCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PGH_DEVICE_EXTENSION Dev = DeviceObject->DeviceExtension;

    NTSTATUS Status = IoAcquireRemoveLock(&Dev->RemoveLock, Irp);
    Irp->IoStatus.Information = 0;
    if (!NT_SUCCESS(Status)) {
        if (Stack->MajorFunction == IRP_MJ_CLOSE && Stack->FileObject->FsContext) {
            ObDereferenceObject(Stack->FileObject->FsContext);
        }
        return GhComplete(Irp, Stack->MajorFunction == IRP_MJ_CREATE ? Status : STATUS_SUCCESS);
    }

    KeWaitForSingleObject(&Dev->HandleLock, Executive, KernelMode, FALSE, NULL);
    if (Stack->MajorFunction == IRP_MJ_CREATE) {
        if (!ReadAcquire(&Dev->Started) || ReadAcquire(&Dev->Quiesced)) {
            Status = STATUS_DEVICE_NOT_READY;
        } else {
            PEPROCESS Process = IoGetRequestorProcess(Irp);
            if (!Process) Process = PsGetCurrentProcess();
            ObReferenceObject(Process);
            Stack->FileObject->FsContext = Process;
            Dev->HandleCount++;
        }
    } else if (Stack->MajorFunction == IRP_MJ_CLEANUP) {
        if (Dev->Vm.Gpu.File == Stack->FileObject) GhUnmapShared(&Dev->Vm.Gpu);
        if (Dev->Vm.Dma.File == Stack->FileObject) GhUnmapShared(&Dev->Vm.Dma);
    } else if (Stack->FileObject->FsContext) {
        ObDereferenceObject(Stack->FileObject->FsContext);
        if (--Dev->HandleCount == 0 && Dev->Vm.InUse) {
            BOOLEAN Registered = FALSE;
            for (ULONG i = 0; i < GH_MAX_PARCELS; i++) {
                Registered |= Dev->Vm.Parcels[i].Registered;
            }
            if (!Registered) GhVmDestroy(&Dev->Vm);
        }
    }
    KeReleaseMutex(&Dev->HandleLock, FALSE);
    IoReleaseRemoveLock(&Dev->RemoveLock, Irp);
    return GhComplete(Irp, Status);
}

static NTSTATUS GhForwardDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    PGH_DEVICE_EXTENSION Dev = Context;
    if (Irp->PendingReturned) IoMarkIrpPending(Irp);
    IoReleaseRemoveLock(&Dev->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS GhForwardLocked(PGH_DEVICE_EXTENSION Dev, PIRP Irp)
{
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, GhForwardDone, Dev, TRUE, TRUE, TRUE);
    return IoCallDriver(Dev->LowerDevice, Irp);
}

static NTSTATUS GhForward(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PGH_DEVICE_EXTENSION Dev = DeviceObject->DeviceExtension;
    NTSTATUS Status = IoAcquireRemoveLock(&Dev->RemoveLock, Irp);
    return NT_SUCCESS(Status) ? GhForwardLocked(Dev, Irp) : GhComplete(Irp, Status);
}

static NTSTATUS GhPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PGH_DEVICE_EXTENSION Dev = DeviceObject->DeviceExtension;
    NTSTATUS Status = IoAcquireRemoveLock(&Dev->RemoveLock, Irp);
    if (!NT_SUCCESS(Status)) return GhComplete(Irp, Status);

    switch (IoGetCurrentIrpStackLocation(Irp)->MinorFunction) {
    case IRP_MN_START_DEVICE:
        if (!IoForwardIrpSynchronously(Dev->LowerDevice, Irp)) {
            Status = STATUS_UNSUCCESSFUL;
        } else {
            Status = Irp->IoStatus.Status;
        }
        if (NT_SUCCESS(Status)) {
            RtlZeroMemory(&Dev->Boot, sizeof(Dev->Boot));
            if (!NT_SUCCESS(GhHypIdentify(&Dev->Hyp))) {
                RtlZeroMemory(&Dev->Hyp, sizeof(Dev->Hyp));
            }
            if (Dev->Hyp.Present) GhDiscoverBootInfo(&Dev->Boot);
            InterlockedExchange(&Dev->Quiesced, 0);
            InterlockedExchange(&Dev->Started, 1);
        }
        IoReleaseRemoveLock(&Dev->RemoveLock, Irp);
        return GhComplete(Irp, Status);

    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
        KeWaitForSingleObject(&Dev->HandleLock, Executive, KernelMode, FALSE, NULL);
        if (Dev->HandleCount || Dev->Vm.InUse) Status = STATUS_DEVICE_BUSY;
        else InterlockedExchange(&Dev->Quiesced, 1);
        KeReleaseMutex(&Dev->HandleLock, FALSE);
        if (!NT_SUCCESS(Status)) {
            IoReleaseRemoveLock(&Dev->RemoveLock, Irp);
            return GhComplete(Irp, Status);
        }
        if (!IoForwardIrpSynchronously(Dev->LowerDevice, Irp)) {
            Status = STATUS_UNSUCCESSFUL;
        } else {
            Status = Irp->IoStatus.Status;
        }
        if (!NT_SUCCESS(Status)) InterlockedExchange(&Dev->Quiesced, 0);
        IoReleaseRemoveLock(&Dev->RemoveLock, Irp);
        return GhComplete(Irp, Status);

    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
        InterlockedExchange(&Dev->Quiesced, 0);
        break;

    case IRP_MN_STOP_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
        InterlockedExchange(&Dev->Started, 0);
        break;

    case IRP_MN_REMOVE_DEVICE: {
        UNICODE_STRING Link = RTL_CONSTANT_STRING(GH_SYMLINK_NAME);
        InterlockedExchange(&Dev->Started, 0);
        IoDeleteSymbolicLink(&Link);
        IoReleaseRemoveLockAndWait(&Dev->RemoveLock, Irp);
        GhVmDestroy(&Dev->Vm);
        IoSkipCurrentIrpStackLocation(Irp);
        Status = IoCallDriver(Dev->LowerDevice, Irp);
        IoDetachDevice(Dev->LowerDevice);
        IoDeleteDevice(DeviceObject);
        return Status;
    }
    }
    return GhForwardLocked(Dev, Irp);
}

static NTSTATUS GhAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PhysicalDevice)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(GH_DEVICE_NAME);
    UNICODE_STRING Link = RTL_CONSTANT_STRING(GH_SYMLINK_NAME);
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status = IoCreateDevice(DriverObject, sizeof(GH_DEVICE_EXTENSION),
                                     &Name, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                                     FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status)) return Status;

    PGH_DEVICE_EXTENSION Dev = DeviceObject->DeviceExtension;
    IoInitializeRemoveLock(&Dev->RemoveLock, GH_TAG, 0, 0);
    KeInitializeMutex(&Dev->HandleLock, 0);
    Status = IoAttachDeviceToDeviceStackSafe(DeviceObject, PhysicalDevice, &Dev->LowerDevice);
    if (NT_SUCCESS(Status)) {
        Status = IoCreateSymbolicLink(&Link, &Name);
        if (NT_SUCCESS(Status)) {
            DeviceObject->Flags |= DO_BUFFERED_IO | (Dev->LowerDevice->Flags & DO_POWER_PAGABLE);
            DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
            return STATUS_SUCCESS;
        }
        IoDetachDevice(Dev->LowerDevice);
    }

    IoDeleteDevice(DeviceObject);
    return Status;
}

static VOID GhUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);
    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        DriverObject->MajorFunction[i] = GhForward;
    }
    DriverObject->DriverExtension->AddDevice = GhAddDevice;
    DriverObject->DriverUnload = GhUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = GhCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = GhCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = GhCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = GhDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = GhPnp;
    return STATUS_SUCCESS;
}
