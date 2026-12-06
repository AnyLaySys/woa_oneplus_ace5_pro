#pragma once
#include <ntifs.h>
#include <wdf.h>
#include "policy.h"

typedef struct { ULONG Address,Unit,Width,Original,Applied; } DDR_BCM;
typedef struct {
    PUCHAR Monitor[2],Rsc,Db;
    WDFINTERRUPT Interrupt,RscInterrupt;
    KEVENT Wake,Complete;
    HANDLE Thread;
    ULONG Pending,Bytes[2],Demand[2],Level,TcsMask;
    DDR_BCM Bcm[2];
    BOOLEAN Stopping,Saved,Fault;
} DDR_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DDR_CONTEXT,DdrContext)

static inline ULONG DdrRead(PUCHAR base,ULONG offset) { return READ_REGISTER_ULONG((PULONG)(base+offset)); }
static inline VOID DdrWrite(PUCHAR base,ULONG offset,ULONG value) { WRITE_REGISTER_ULONG((PULONG)(base+offset),value); }
NTSTATUS DdrPowerInitialize(DDR_CONTEXT *context);
NTSTATUS DdrPowerSet(DDR_CONTEXT *context,ULONG level);
NTSTATUS DdrPowerRestore(DDR_CONTEXT *context);
EVT_WDF_INTERRUPT_ISR DdrRscIsr;
