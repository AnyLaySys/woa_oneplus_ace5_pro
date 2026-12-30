#pragma once
#include <ntifs.h>
#define PEP_KERNEL_INFORMATION_VERSION 3
#include <pepfx.h>
#include "policy.h"

#define SM_THERMAL_INTERVAL 900000u
#define SM_CPU_SUSPEND 0xC4000001u

typedef struct {
    ULONG ShortReturns;
    LONG64 RetryAt;
} SM_CORE;
typedef struct {
    PUCHAR Mailbox,Doorbell,ScmiRx;
    PKINTERRUPT Interrupts[3];
    PDEVICE_OBJECT ResourcePdo,ShutdownDevice;
    ULONG64 ScmiRxMap,ScmiRxEnable;
    KEVENT ScmiDone;
    KDPC ScmiDpc;
    ULONG Token;
    LARGE_INTEGER CounterHz;
    SM_CORE Core[8];
    volatile LONG RegisteredMask,Fault,Stopping,Retention;
    ULONG NominalKhz[2];
    volatile LONG Applied[2];
    volatile LONG Requested[2];
    KEVENT Wake;
    KDPC WakeDpc;
    KMUTEX Hardware;
    volatile LONG ThermalPending;
    ULONG ThermalMask[2],ThermalEnable[2],ThermalTrips[2][15];
    BOOLEAN ThermalInterrupts;
    PETHREAD Thread;
    BOOLEAN ShutdownRegistered;
    PUCHAR Thermal[2];
    PVOID TsensRegistration;
    PCALLBACK_OBJECT ThermalEvents;
    volatile LONG ThermalLimit[2],TemperatureAverage[2];
    ULONGLONG ThermalAt[2];
} SM_CONTEXT;
extern SM_CONTEXT Sm;

NTSTATUS SmScmiInitialize(VOID);
VOID SmScmiClose(VOID);
NTSTATUS SmScmiConnect(PHYSICAL_ADDRESS address,PCM_PARTIAL_RESOURCE_DESCRIPTOR resource);
VOID SmScmiDisconnect(VOID);
NTSTATUS SmConnectInterrupt(PCM_PARTIAL_RESOURCE_DESCRIPTOR resource,PKSERVICE_ROUTINE routine,
                           PVOID context,PKINTERRUPT *interrupt);
VOID SmDisconnectInterrupt(PKINTERRUPT interrupt);
NTSTATUS SmScmiSet(ULONG domain,ULONG index);
LONG SmPsci(ULONG function,ULONG state);
KDEFERRED_ROUTINE SmSignalEvent;
VOID SmRequestLevel(ULONG domain,ULONG level);
VOID SmThermalInitialize(VOID);
VOID SmThermalClose(VOID);
ULONG SmThermalUpdate(VOID);
NTSTATUS SmThermalConnect(PCM_PARTIAL_RESOURCE_DESCRIPTOR *resources);
VOID SmThermalDisconnect(VOID);
DRIVER_ADD_DEVICE SmAddDevice;
DRIVER_DISPATCH SmPnp;
DRIVER_DISPATCH SmForward;
ULONG SmEffectiveCeiling(ULONG domain);
PEPCALLBACKNOTIFYDPM SmDeviceNotification;
PEPCALLBACKNOTIFYPPM SmProcessorNotification;
