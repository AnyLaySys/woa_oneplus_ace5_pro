/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gh.h - internal declarations for qcom_gunyah.sys.
 *
 * Layering:
 *
 *   gh.c    WDM driver entry, device control, ioctl dispatch, vCPU threads
 *   gh_dtb.c   HypBootInfo discovery and the RM capability IDs
 *   gh_rm.c    resource manager RPC transport over Gunyah message queues
 *   gh_mem.c   guest memory parcels: contiguous, locked, mapped for the guest
 *   gh_hvc.c   hypercall wrappers (assembly in gh_hvc_asm.S)
 */

#ifndef GH_H
#define GH_H

#include <ntddk.h>

#include "gh_abi.h"
#include "gh_hvc.h"

#define GH_TAG 'nwHG'

#define GH_MAX_VCPUS         8
#define GH_PARCEL_MAX_PAGES  262144      /* 1 GiB at 4 KiB pages */
#define GH_MSGQ_MAX_MSG      240
#define GH_RM_MAX_FRAGMENTS  62
#define GH_RM_DEFAULT_TIMEOUT_MS 2000

/* ------------------------------------------------------------------------- */
/* Boot information                                                          */
/* ------------------------------------------------------------------------- */

typedef struct _GH_BOOT_INFO {
    BOOLEAN Found;
    BOOLEAN HaveRmQueues;
    BOOLEAN HaveVmid;
    ULONG64 HeaderPhys;
    ULONG32 SelfVmid;
    ULONG64 TxCapId;
    ULONG64 RxCapId;
    ULONG32 TxMsgSize;
    ULONG32 RxMsgSize;
} GH_BOOT_INFO;

NTSTATUS GhDiscoverBootInfo(GH_BOOT_INFO *Info);

/* ------------------------------------------------------------------------- */
/* VM and guest memory                                                       */
/* ------------------------------------------------------------------------- */

typedef struct _GH_PARCEL {
    BOOLEAN InUse;
    BOOLEAN Registered;             /* backing pages referenced by the RM */
    BOOLEAN Lent;                   /* Windows cannot access the pages */
    ULONG32 Label;
    ULONG64 GuestPhysical;
    ULONG32 Size;
    PVOID VirtualAddress;           /* non-paged kernel VA */
    PHYSICAL_ADDRESS PhysicalAddress;
    ULONG32 MemHandle;              /* RM handle once shared with the RM */
} GH_PARCEL;

typedef struct {
    PMDL Mdl;
    PVOID Address;
    PEPROCESS Process;
    PFILE_OBJECT File;
} GH_MAPPING;

typedef struct _GH_VM {
    BOOLEAN InUse;
    BOOLEAN Protected;              /* GH_CREATE_FLAG_PROTECTED */
    ULONG32 Vmid;
    ULONG32 SelfVmid;               /* our own VMID, from the boot info */
    ULONG32 VcpuCount;
    ULONG64 TxCapId;
    ULONG64 RxCapId;
    ULONG32 TxMsgSize;
    ULONG32 RxMsgSize;
    KSPIN_LOCK QueueLock;           /* serialises msgq access */
    USHORT NextSequence;            /* RM request sequence counter */
    ULONG64 VcpuCapIds[GH_MAX_VCPUS];
    GH_MAPPING Dma, Gpu;
    GH_PARCEL Parcels[GH_MAX_PARCELS];
} GH_VM;

typedef struct _GH_DEVICE_EXTENSION {
    PDEVICE_OBJECT LowerDevice;
    IO_REMOVE_LOCK RemoveLock;
    KMUTEX HandleLock;
    volatile LONG Started, Quiesced;
    GH_HYPERVISOR_INFO Hyp;
    GH_BOOT_INFO Boot;
    volatile LONG HandleCount;      /* open handles; VM dies with the last */
    GH_VM Vm;                       /* this driver supports one VM at a time */
} GH_DEVICE_EXTENSION, *PGH_DEVICE_EXTENSION;

/* gh_mem.c */
NTSTATUS GhParcelCreate(GH_VM *Vm, ULONG32 Label, PVOID Source,
                        ULONG32 Size, ULONG64 GuestPhysical);
VOID GhParcelDestroy(GH_VM *Vm, GH_PARCEL *Parcel);
VOID GhVmDestroy(GH_VM *Vm);
NTSTATUS GhMapShared(GH_VM *Vm, BOOLEAN Gpu, PFILE_OBJECT File, PULONG64 Address);
VOID GhUnmapShared(GH_MAPPING *Mapping);
GH_PARCEL *GhParcelByLabel(GH_VM *Vm, ULONG32 Label);
NTSTATUS GhParcelWrite(GH_VM *Vm, ULONG32 Label, ULONG64 GuestOffset,
                       PVOID Source, ULONG32 Size);
NTSTATUS GhParcelRead(GH_VM *Vm, ULONG32 Label, ULONG64 GuestOffset,
                      PVOID Dest, ULONG32 Size);

/* gh_rm.c */
NTSTATUS GhRmCall(GH_VM *Vm, ULONG32 MessageId, PVOID Request,
                  ULONG32 RequestSize, PVOID Reply, ULONG32 ReplyCapacity,
                  PULONG32 ReplySize, PULONG32 RmStatus, ULONG32 TimeoutMs,
                  PBOOLEAN Submitted);
VOID GhRmDrain(GH_VM *Vm);

/* gh_scm.c */
NTSTATUS GhScmAssignMemory(ULONG64 Physical, ULONG64 Size, ULONG32 DestVmid,
                           ULONG32 DestPerms, ULONG32 *Result);

#endif /* GH_H */
