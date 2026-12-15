#pragma once

#include <ntddk.h>
#include <batclass.h>
#include <wmilib.h>
#include <wmistr.h>
#include "power.h"

#define BAT_GAUGE_ADDRESS       0x55u

#define BAT_TLMM_PHYS           0x0F142000ull
#define BAT_TLMM_SIZE           0x00002000u
#define BAT_SE_PHYS             0x00984000ull
#define BAT_SE_SIZE             0x00004000u
#define BAT_CLOCK_PHYS          0x00117020ull
#define BAT_CLOCK_SIZE          0x0000001Cu

#define BAT_TLMM_STRIDE         0x1000u

#define BQ_REG_TEMP             0x06u
#define BQ_REG_VOLT             0x08u
#define BQ_REG_REMAIN           0x10u
#define BQ_REG_FCC              0x12u
#define BQ_REG_CURRENT          0x14u
#define BQ_REG_CYCLES           0x2Au
#define BQ_REG_SOC              0x2Cu
#define BQ_REG_DESIGN           0x3Cu

#define BAT_POLL_MS             3000u
#define BAT_BATTERY_TAG         1u
#define BAT_DEVICE_NAME         L"OnePlus Ace 5 Pro Battery"
#define BAT_NOMINAL_MV          7740u

typedef struct _BAT_SNAPSHOT
{
    BOOLEAN Valid;
    BOOLEAN Online;
    ULONGLONG SampleTimeMs;
    ULONG   Soc;
    ULONG   VoltageMv;
    ULONG   RemainingMah;
    ULONG   FullMah;
    ULONG   DesignMah;
    ULONG   CycleCount;
    ULONG   TempDeciK;
    LONG    CurrentMa;
    ULONG CellValid,Cell1Mv,Cell2Mv,BatteryStatus,ChargingVoltageMv,ChargingCurrentMa;
} BAT_SNAPSHOT;

typedef struct _BAT_DEVICE
{
    PDEVICE_OBJECT             Self;
    PDEVICE_OBJECT             Lower;
    PDEVICE_OBJECT             Pdo;
    PVOID                      ClassData;
    BATTERY_MINIPORT_INFO_V1_1 Info;
    WMILIB_CONTEXT             Wmi;
    BOOLEAN                    WmiRegistered;
    PUCHAR                     Tlmm,Se,Clock;
    CM_PARTIAL_RESOURCE_DESCRIPTOR Irq;
    PKINTERRUPT                Interrupt;
    KDPC                       Dpc;
    KEVENT                     TransferDone;
    volatile NTSTATUS          TransferStatus;
    UCHAR                      *Rx;
    ULONG                      RxLength,RxRead;
    HANDLE                     Thread;
    KEVENT                     StopEvent;
    volatile LONG              Stopping;
    BOOLEAN                    I2cReady;
    KSPIN_LOCK                 Lock;
    BAT_SNAPSHOT               Now;
    QCB_SOURCE                 Source;
    PCALLBACK_OBJECT           DisplayChannel;
    FAST_MUTEX                 DisplayLock;
} BAT_DEVICE, *PBAT_DEVICE;

static __forceinline BOOLEAN BatSourceOnline(const QCB_SOURCE *Source,ULONGLONG Now)
{
    return Source->Valid && Source->Online && Source->TimeMs <= Now &&
           Now - Source->TimeMs <= QCB_SOURCE_MAX_AGE_MS;
}

VOID
BatSnapshotGet (
    _In_ PBAT_DEVICE Dev,
    _Out_ BAT_SNAPSHOT *Snapshot
    );

BOOLEAN
BatGaugeSample (
    _In_ PBAT_DEVICE Dev
    );

NTSTATUS
BatI2cInit (
    _In_ PBAT_DEVICE Dev
    );

VOID BatPublishDisplay(PBAT_DEVICE Dev);
VOID BatI2cStop(PBAT_DEVICE Dev);
NTSTATUS BatI2cTransfer(PBAT_DEVICE Dev,ULONG Opcode,ULONG Tx,UCHAR *Data,ULONG Length,BOOLEAN Stop);

NTSTATUS
BatMiniportInit (
    _In_ PBAT_DEVICE Dev
    );

VOID
BatMiniportStop (
    _In_ PBAT_DEVICE Dev
    );

VOID
BatPollThread (
    _In_ PVOID Context
    );
