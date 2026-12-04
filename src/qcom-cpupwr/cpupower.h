#pragma once
#include <ntifs.h>
#define PEP_KERNEL_INFORMATION_VERSION 3
#include <pepfx.h>
#include "policy.h"

#define SM_CPU_SUSPEND 0xC4000001u

typedef struct { ULONG Number; } SM_CORE;
typedef struct {
    PUCHAR Mailbox,Doorbell;
    ULONG Token;
    SM_CORE Core[8];
    volatile LONG RegisteredMask,Fault,Stopping,Retention;
    ULONG NominalKhz[2];
    volatile LONG Applied[2];
    volatile LONG Requested[2];
    KEVENT Wake;
    PETHREAD Thread;
    BOOLEAN ShutdownRegistered;
    PUCHAR Thermal[2];
    volatile LONG ThermalLimit[2],TemperatureAverage[2];
    ULONGLONG ThermalAt[2];
} SM_CONTEXT;
extern SM_CONTEXT Sm;

NTSTATUS SmScmiInitialize(VOID);
VOID SmScmiClose(VOID);
NTSTATUS SmScmiSet(ULONG domain,ULONG index);
LONG SmPsci(ULONG function,ULONG state);
VOID SmRequestLevel(ULONG domain,ULONG level);
VOID SmThermalInitialize(VOID);
VOID SmThermalClose(VOID);
VOID SmThermalUpdate(VOID);
ULONG SmEffectiveCeiling(ULONG domain);
PEPCALLBACKNOTIFYDPM SmDeviceNotification;
PEPCALLBACKNOTIFYPPM SmProcessorNotification;
