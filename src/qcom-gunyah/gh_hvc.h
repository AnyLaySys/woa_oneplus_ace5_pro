/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gh_hvc.h - Gunyah hypercall transport and low-level helpers.
 */

#ifndef GH_HVC_H
#define GH_HVC_H

#include <ntddk.h>

/* Raw HVC results: x0..x7 as returned by the hypervisor. */
typedef struct _GH_HVC_RESULT {
    ULONG64 X[8];
} GH_HVC_RESULT;

/* Gunyah error codes (enum gh_error), sign-extended into a 64-bit register. */
#define GH_ERROR_OK            0
#define GH_ERROR_UNIMPLEMENTED (-1LL)
#define GH_ERROR_RETRY         (-2LL)
#define GH_ERROR_ARG_INVAL     1
#define GH_ERROR_ARG_SIZE      2
#define GH_ERROR_NOMEM         10
#define GH_ERROR_DENIED        30
#define GH_ERROR_BUSY          31
#define GH_ERROR_MSGQUEUE_EMPTY 60
#define GH_ERROR_MSGQUEUE_FULL  61

/* vCPU run states (enum gh_hypercall_vcpu_run_resp.state). */
#define GH_VCPU_STATE_READY           0
#define GH_VCPU_STATE_EXPECTS_WAKEUP  1
#define GH_VCPU_STATE_POWERED_OFF     2
#define GH_VCPU_STATE_BLOCKED         3
#define GH_VCPU_ADDRSPACE_VMMIO_READ  4
#define GH_VCPU_ADDRSPACE_VMMIO_WRITE 5

typedef struct _GH_HYPERVISOR_INFO {
    BOOLEAN Present;
    ULONG64 Uuid[4];
    ULONG64 ApiInfo;
    ULONG64 ApiFlags[3];
    ULONG64 InfoAreaIpa;
    ULONG64 InfoAreaSize;
} GH_HYPERVISOR_INFO;

typedef struct _GH_VCPU_HYPERCALL_RESULT {
    ULONG64 Error;          /* enum gh_error */
    ULONG64 State;          /* enum gh_hypercall_vcpu_run_resp.state */
    ULONG64 StateData[3];
} GH_VCPU_HYPERCALL_RESULT;

NTSTATUS GhHypIdentify(GH_HYPERVISOR_INFO *Info);

NTSTATUS GhMsgqSend(ULONG64 CapId, PVOID Buffer, ULONG32 Length, BOOLEAN Push,
                    PBOOLEAN NotFull);
NTSTATUS GhMsgqRecv(ULONG64 CapId, PVOID Buffer, ULONG32 Capacity,
                    PULONG32 Received, PBOOLEAN NotEmpty);
ULONG64 GhDoorbell(ULONG64 CapId, BOOLEAN Asserted);
NTSTATUS GhVcpuRun(ULONG64 CapId, const ULONG64 ResumeData[3],
                   GH_VCPU_HYPERCALL_RESULT *Result);

#endif /* GH_HVC_H */
