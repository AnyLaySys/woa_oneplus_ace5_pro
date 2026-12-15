/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gh_abi.h - shared ABI between qcom_gunyah.sys (kernel driver) and user mode.
 *
 * This header is deliberately freestanding: it is included by both the WDM
 * driver (compiled against the WDK) and by the VMM (compiled against the
 * Windows SDK) so that the ioctl numbers and structure layouts can never
 * drift apart.
 *
 * The driver exposes a control device:
 *
 *     \\.\Gh
 *
 * and a per-VM handle obtained with GH_IOCTL_CREATE_VM. The VM handle owns
 * the Gunyah VMID, the shared memory parcels and the vCPU threads.
 */

#ifndef GH_ABI_H
#define GH_ABI_H

#if defined(_KERNEL_MODE) || defined(NTDDK)
#include <ntddk.h>
#else
#include <windows.h>
#include <winioctl.h>
#endif

#define GH_DEVICE_NAME   L"\\Device\\Gh"
#define GH_SYMLINK_NAME  L"\\??\\Gh"
#define GH_WIN32_NAME    L"\\\\.\\Gh"

/*
 * GH_IOCTL_TYPE 0x8a00..0x8aff is not assigned to any hardware driver we
 * could find on this platform, and the low two bits follow the standard
 * METHOD_BUFFERED | FILE_ANY_ACCESS convention used by the rest of this file.
 */
#define GH_DEVICE_TYPE  0x8a00
#define GH_CTL(fn) \
    CTL_CODE(GH_DEVICE_TYPE, (fn), METHOD_BUFFERED, FILE_ANY_ACCESS)

/* ------------------------------------------------------------------------- */
/* Capability probe                                                          */
/* ------------------------------------------------------------------------- */

/*
 * Identifies the hypervisor and the resource manager. Filled by the driver
 * during DriverEntry probing, cached, and returned by GH_IOCTL_QUERY.
 */
typedef struct _GH_INFO {
    ULONG64 GunyahUuid[4];      /* vendor hyp call UID, 0 if not Gunyah */
    ULONG64 ApiInfo;            /* hvc 0x8000 x0 */
    ULONG64 ApiFlags[3];        /* hvc 0x8000 x1..x3 */
    ULONG64 TxCapId;            /* RM tx msgqueue capability */
    ULONG64 RxCapId;            /* RM rx msgqueue capability */
    ULONG32 TxMaxMsgSize;       /* qcom,tx-message-size */
    ULONG32 RxMaxMsgSize;       /* qcom,rx-message-size */
    ULONG32 TxQueueDepth;
    ULONG32 RxQueueDepth;
    ULONG32 SelfVmid;           /* from HypBootInfo DTB, 0 if unknown */
    ULONG32 HaveSelfVmid;       /* 1 when SelfVmid came from the boot DTB */
    ULONG32 Flags;              /* GH_INFO_FLAG_* */
    ULONG32 PageSize;           /* host page size as seen by the VMM */
} GH_INFO;

#define GH_INFO_FLAG_GUNYAH_PRESENT  0x00000001
#define GH_INFO_FLAG_RM_QUEUES_FOUND 0x00000002
#define GH_INFO_FLAG_BOOT_DTB_FOUND  0x00000004

/* ------------------------------------------------------------------------- */
/* VM creation and memory                                                    */
/* ------------------------------------------------------------------------- */

/*
 * Blob kinds accepted by GH_IOCTL_CREATE_VM. The driver copies the blob
 * into locked, physically contiguous-ish pages and hands back the guest
 * physical address the VMM must program into the vCPU.
 */
#define GH_BLOB_GUEST_IMAGE 1    /* guest code/data, loaded at gpa 0 */
#define GH_BLOB_DTB         2    /* VM configuration devicetree */
/*
 * Firmware blob (pvmfw). A protected VM on this platform must have one: the
 * RM's firmware table marks it mandatory for auth_type 2 (Android/DICE), and
 * vm_firmware_copy_to_vm() answers NORESOURCE when the type is NONE. This is
 * edk2-aarch64-gunyah.fd, a plain AArch64 Image.
 */
#define GH_BLOB_FIRMWARE    3
#define GH_BLOB_DMA         4

typedef struct _GH_CREATE_VM {
    ULONG32 VcpuCount;
    ULONG32 Flags;
    ULONG32 BlobCount;
    ULONG32 Reserved0;
    ULONG64 BlobDescriptors;    /* in: -> GH_BLOB[] (user pointer) */
    ULONG32 Vmid;               /* out: allocated by the resource manager */
    ULONG32 Reserved1;
} GH_CREATE_VM;

#define GH_CREATE_FLAG_DEBUG 0x00000001
/*
 * Create a protected VM. This changes three things the RM checks hard:
 *
 *   - the parcel is LENDed, not SHAREd, and its ACL lists only the target
 *     VMID. memparcel_is_exclusive() then reports true, which is what
 *     vm->mem_private is derived from, and a protected VM without private
 *     memory is refused with DENIED.
 *
 *   - the image is authenticated as auth_type 2 (Android/DICE), which makes
 *     a firmware blob mandatory.
 *
 *   - ownership of the pages is handed to the target VMID through SCM, so
 *     HLOS must stop touching the parcel once it is lent.
 */
#define GH_CREATE_FLAG_PROTECTED 0x00000002

typedef struct _GH_BLOB {
    ULONG32 Kind;               /* GH_BLOB_* */
    ULONG32 Label;              /* Gunyah memory parcel label */
    ULONG32 Size;               /* in: bytes, rounded up by the driver */
    ULONG32 Flags;              /* GH_MEM_* */
    ULONG64 UserAddress;        /* in: source bytes, may be 0 */
    ULONG64 GuestPhysical;      /* in/out: requested gpa, 0 = driver picks */
} GH_BLOB;

/* Memory permissions, mirroring enum gh_mem_flags in the Linux uapi. */
#define GH_MEM_ALLOW_READ    0x1
#define GH_MEM_ALLOW_WRITE   0x2
#define GH_MEM_ALLOW_EXEC    0x4

/* ------------------------------------------------------------------------- */
/* Remote procedure calls to the resource manager                            */
/* ------------------------------------------------------------------------- */

/*
 * The RM speaks a little RPC protocol over a pair of Gunyah message queues.
 * The driver owns the queues (only one client may drain them) and the VMM
 * submits requests through this ioctl; the driver serialises them, matches
 * sequence numbers and returns the reply payload verbatim.
 */
typedef struct _GH_RM_CALL {
    ULONG32 MessageId;          /* 0x5100xxxx / 0x5600xxxx */
    ULONG32 RequestSize;
    ULONG64 Request;            /* user pointer to request payload */
    ULONG32 ReplyCapacity;
    ULONG32 ReplySize;          /* out */
    ULONG64 Reply;              /* user pointer to reply buffer */
    ULONG32 TimeoutMs;          /* 0 means default */
    ULONG32 Reserved;
    ULONG32 RmStatus;           /* out: err_code from the RM reply */
} GH_RM_CALL;

/* ------------------------------------------------------------------------- */
/* vCPU control                                                              */
/* ------------------------------------------------------------------------- */

/*
 * vCPU run result, mirroring enum gh_vcpu_exit from the Linux uapi.
 */
#define GH_VCPU_EXIT_UNKNOWN  0
#define GH_VCPU_EXIT_MMIO     1
#define GH_VCPU_EXIT_STATUS   2

#define GH_VM_STATUS_LOAD_FAILED 1
#define GH_VM_STATUS_EXITED      2
#define GH_VM_STATUS_CRASHED     3

typedef struct _GH_VCPU_RUN {
    /* in */
    ULONG32 VcpuIndex;
    ULONG32 ImmediateExit;
    ULONG64 ResumeData[3];      /* in/out, see the Gunyah vcpu_run ABI */
    /* out */
    ULONG64 GhError;            /* enum gh_error, 0 = OK */
    ULONG64 State;              /* gh_hypercall_vcpu_run_resp.state */
    ULONG64 StateData[3];
    ULONG64 ElapsedMicroseconds;
} GH_VCPU_RUN;

typedef struct _GH_VCPU_ARG {
    ULONG32 VcpuIndex;
    ULONG32 Reserved;
    ULONG64 CapId;              /* GH_IOCTL_GET_VCPU: out            */
                                /* GH_IOCTL_SET_VCPU: in             */
} GH_VCPU_ARG;

/*
 * Loads bytes into a parcel at a guest-physical offset. The VMM uses this to
 * place the guest image, the configuration DTB and the shared boot page
 * inside the single contiguous parcel, before the VM is started.
 */
typedef struct _GH_PARCEL_WRITE {
    ULONG32 Label;              /* in: parcel label                        */
    ULONG32 Size;               /* in: bytes to copy                       */
    ULONG64 GuestOffset;        /* in: byte offset inside the parcel       */
    ULONG64 UserAddress;        /* in: source bytes, kernel or user        */
} GH_PARCEL_WRITE;

/*
 * Reassigns memory ownership through the Qualcomm SCM "assign mem protect"
 * call before the parcel is handed to the RM. Android's Gunyah platform hook
 * does the same thing before MEM_SHARE; without it the hypervisor can refuse
 * to map memory that is still owned by HLOS.
 *
 * The driver builds the SCM descriptor table in non-paged memory, since the
 * secure world requires physically contiguous, identity-mapped arguments.
 */
typedef struct _GH_SCM_ASSIGN {
    ULONG64 PhysicalAddress;    /* in: start of the region                 */
    ULONG64 Size;               /* in: bytes                               */
    ULONG32 SourceVmid;         /* in: current owner (0 = this VM)         */
    ULONG32 DestVmid;           /* in: new owner                           */
    ULONG32 DestPerms;          /* in: GH_SCM_PERM_*                    */
    ULONG32 Result;             /* out: SCM return value                   */
    ULONG32 ScmStatus;          /* out: NTSTATUS from the call             */
    ULONG32 Reserved;
} GH_SCM_ASSIGN;

#define GH_SCM_PERM_READ   0x4
#define GH_SCM_PERM_WRITE  0x2
#define GH_SCM_PERM_EXEC   0x1

/*
 * Reads bytes back out of a parcel. The VMM uses this after the guest has
 * run to collect what the guest wrote into the shared page.
 */
typedef struct _GH_PARCEL_READ {
    ULONG32 Label;              /* in: parcel label                        */
    ULONG32 Size;               /* in: bytes to copy                       */
    ULONG64 GuestOffset;        /* in: byte offset inside the parcel       */
    ULONG64 UserAddress;        /* in: destination bytes                   */
} GH_PARCEL_READ;

/*
 * A parcel is physically contiguous, so one run describes all of it. The
 * VMM needs the run to build the RM's MEM_SHARE memory-entry list.
 */
typedef struct _GH_PARCEL_QUERY {
    ULONG32 Label;
    ULONG32 Size;
    ULONG64 GuestPhysical;      /* in: requested gpa, out: resolved     */
    ULONG64 PhysicalAddress;    /* out                                  */
    ULONG32 Flags;              /* out: GH_MEM_*                     */
    ULONG32 Reserved;
} GH_PARCEL_QUERY;

/*
 * Boot context: where the guest starts. Gunyah takes these through the RM
 * after the VM image has been configured and before VM_START.
 */
typedef struct _GH_VM_READY {
    ULONG32 Vmid;               /* in: VMID the VMM allocated              */
    ULONG32 VcpuCount;          /* in: must match CREATE_VM                */
    ULONG64 SharedPageGpa;      /* in: shared boot page, 0 = auto          */
} GH_VM_READY;

typedef struct _GH_BOOT_CONTEXT {
    ULONG32 VcpuIndex;
    ULONG32 Kind;               /* GH_BOOT_KIND_* */
    ULONG32 Register;           /* x0..x30 index, or 0 for PC/SP */
    ULONG32 Reserved;
    ULONG64 Value;
} GH_BOOT_CONTEXT;

#define GH_BOOT_KIND_SET_X    0
#define GH_BOOT_KIND_SET_PC   1
#define GH_BOOT_KIND_SET_SP   2
#define GH_BOOT_KIND_SET_FLAGS 3

/* ------------------------------------------------------------------------- */
/* ioctl codes                                                               */
/* ------------------------------------------------------------------------- */

#define GH_IOCTL_QUERY           GH_CTL(0x800) /* -> GH_INFO        */
#define GH_IOCTL_CREATE_VM       GH_CTL(0x801) /* GH_CREATE_VM*     */
#define GH_IOCTL_DESTROY_VM      GH_CTL(0x802) /* -                     */
#define GH_IOCTL_RM_CALL         GH_CTL(0x803) /* GH_RM_CALL*       */
#define GH_IOCTL_VM_START        GH_CTL(0x804) /* GH_VM_READY*      */
#define GH_IOCTL_GET_VCPU        GH_CTL(0x805) /* GH_VCPU_ARG*      */
#define GH_IOCTL_VCPU_RUN        GH_CTL(0x806) /* GH_VCPU_RUN*      */
#define GH_IOCTL_GET_PARCEL      GH_CTL(0x807) /* GH_PARCEL_QUERY*  */
#define GH_IOCTL_WRITE_PARCEL    GH_CTL(0x80a) /* GH_PARCEL_WRITE*  */
#define GH_IOCTL_READ_PARCEL     GH_CTL(0x80b) /* GH_PARCEL_READ*   */
#define GH_IOCTL_SCM_ASSIGN      GH_CTL(0x80c) /* GH_SCM_ASSIGN*    */
#define GH_IOCTL_QUERY_VMID      GH_CTL(0x80d) /* ULONG32*             */
#define GH_IOCTL_SET_VCPU        GH_CTL(0x808) /* GH_VCPU_ARG*      */
typedef struct _GH_DOORBELL {
    ULONG64 CapId;
    ULONG64 Asserted;
    ULONG64 Result;
} GH_DOORBELL;

#define GH_IOCTL_DOORBELL        GH_CTL(0x809)
#define GH_IOCTL_MAP_DMA         GH_CTL(0x80e) /* -> ULONG64 user VA */
#define GH_IOCTL_MAP_GPU         GH_CTL(0x80f) /* -> ULONG64 user VA */

/* ------------------------------------------------------------------------- */
/* Shared boot page                                                          */
/* ------------------------------------------------------------------------- */

/*
 * The driver reserves the first page of every guest image parcel as a
 * host/guest shared page. The VMM writes it before starting the guest and
 * reads it back afterwards; the guest payload publishes what it observed
 * there, which proves the parcel mapping really is coherent in both
 * directions rather than just "the guest started".
 */
#define GH_SHARED_MAGIC 0x314E574857474847ULL /* "GHGWHWN1" */

typedef struct _GH_SHARED {
    ULONG64 Magic;              /* GH_SHARED_MAGIC, host -> guest */
    ULONG32 Epoch;              /* host: bumped before every boot */
    ULONG32 Vmid;               /* host: our own Gunyah VMID */
    ULONG64 DtbGpa;             /* host: where the guest DTB was placed */
    ULONG32 DtbSize;            /* host */
    ULONG32 VcpuCount;          /* host */
    ULONG64 Echo;               /* guest: increments, host observes */
    ULONG64 CntFrq;             /* guest: CNTFRQ_EL0 */
    ULONG64 CntVct;             /* guest: CNTVCT_EL0 at entry */
    ULONG32 CurrentEl;          /* guest: CurrentEL, 1..3 */
    ULONG32 MpidrLow;           /* guest: MPIDR_EL1 low word */
    ULONG32 Pl011Writes;        /* guest: bytes written to the UART     */
    ULONG32 GuestMagicPad;
    ULONG64 GuestMagic;         /* guest: GH_GUEST_MAGIC when it ran */
} GH_SHARED;

#define GH_GUEST_MAGIC 0x3147485747555053ULL /* "SPUGWHG1" */

/*
 * Guest physical layout chosen by the VMM:
 *
 *   0x0000_0000 .. +4 KiB   shared boot page
 *   0x0000_1000 ..          guest image proper
 *   ...                     configuration devicetree
 *
 * The guest image is linked at GH_GUEST_ENTRY, which is where the boot
 * context points the vCPU.
 *
 * The base is 32 GiB, not the 2 GiB a bare-metal guest would normally use.
 * The resource manager reserves the bottom half of each VM's 36-bit IPA
 * space ([0, 32 GiB)) for virtual devices -- vm_address_range_tag_lower_half
 * -- so a memparcel placed below that boundary cannot be allocated and
 * VM_START reports NORESOURCE. Above it, the whole guest fits comfortably.
 */
#define GH_RAM_BASE     0x880000000ULL /* 34 GiB */
#define GH_SHARED_GPA   (GH_RAM_BASE + 0x00000000ULL)
#define GH_IMAGE_GPA    (GH_RAM_BASE + 0x00001000ULL)
#define GH_DTB_GPA      (GH_RAM_BASE + 0x00C00000ULL)
#define GH_GUEST_ENTRY  GH_IMAGE_GPA
#define GH_DTB_SIZE     0x00200000ULL  /* 2 MiB DTB slot, same as QEMU */
#define GH_GUEST_RAM    0x02000000ULL  /* 32 MiB of guest physical memory */
#define GH_LINUX_RAM    0x100000000ULL
#define GH_RAM_RUN_SIZE 0x01000000U
#define GH_MAX_RAM_RUNS (GH_LINUX_RAM / GH_RAM_RUN_SIZE)
#define GH_MAX_PARCELS  (GH_MAX_RAM_RUNS + 3)
#define GH_DMA_SIZE     0x10000000U
#define GH_DMA_LABEL    0x444D4100U
#define GH_GPU_LABEL    0x47505500U
#define GH_GPU_SIZE     0x10000000U
#define GH_UEFI_RAM     0x08000000ULL  /* EDK2 PrePi needs a 64 MiB region above the image. */

/*
 * Protected VMs boot through firmware instead of jumping straight at the
 * image. The firmware lives in its own IPA window, above the image parcel so
 * the two never overlap:
 *
 *   firmware  GH_FW_GPA   .. +GH_FW_SIZE_MAX
 *   image     GH_RAM_BASE .. +GH_GUEST_RAM      (ends at 0x882000000)
 *
 * The firmware is placed at 0x882000000 and given 2 MiB. Only the first
 * GH_FW_SIZE bytes are populated; the rest is the slot the RM is allowed
 * to use, which is what firmware-size-max in the DTB declares.
 */
#define GH_FW_GPA        (GH_RAM_BASE + GH_GUEST_RAM) /* 0x882000000 */
#define GH_FW_SIZE_MAX   0x00200000ULL  /* 2 MiB window for pvmfw */
#define GH_FW_MAX_BYTES  0x00100000UL   /* refuse anything above 1 MiB */

#endif /* GH_ABI_H */
