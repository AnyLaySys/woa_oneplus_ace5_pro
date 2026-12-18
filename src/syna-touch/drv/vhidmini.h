#pragma once
#include <ntddk.h>
#include <wdf.h>
#include <hidport.h>
#include "hummer_spi.h"
#include "hummer_rpmh.h"
#include "tap.h"
#include "..\..\qcom-gpu\uapi.h"
#include "..\..\qcom-keys\haptics.h"

#define S3910_REPORT_ID 0x54
#define S3910_BUTTON_ID 0x55
#define S3910_KEYBOARD_ID 0x56
#define S3910_WAKE_ID 0x57
#define S3910_CONTACTS 10
#define S3910_TOUCH_BYTES 160
typedef struct { UCHAR Id,Points[S3910_CONTACTS][6],Count; } TOUCH_REPORT;
C_ASSERT(sizeof(TOUCH_REPORT)==62);
C_ASSERT(35+12*(S3910_CONTACTS-1)+4<S3910_TOUCH_BYTES);
enum { TOUCH_IDLE,TOUCH_READY,TOUCH_REPLAY,TOUCH_DEFERRED };

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE OnPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE OnReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY OnD0Entry;
EVT_WDF_DEVICE_D0_EXIT OnD0Exit;
EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL EvtIoDeviceControl;

typedef struct {
    WDFDEVICE Device;
    WDFQUEUE Reports;
    WDFTIMER InitTimer,DeadlineTimer;
    WDFWAITLOCK InputLock;
    WDFWORKITEM InputWork;
    PHSP_CTX Spi;
    HRPMH Rpmh;
    volatile LONG Stopping;
    BOOLEAN Ready,InterruptEnabled;
    ULONG PanelMaxX,PanelMaxY,MappedCount;
    PVOID MappedBase[8];
    UCHAR Reply[S3910_TOUCH_BYTES];
    WDFIOTARGET Control;
    UCHAR Rotation;
    PVOID DisplayCallback;
    volatile LONG DisplayOff;
    BOOLEAN Aod,WakePending;
    WAKE_TAP WakeTap;
    WDFDEVICE Guard;
    volatile LONG Suppressed;
    ULONG FingerGeneration,FingerActive;
    UCHAR FingerId;
    ULONGLONG FingerSince;
    UCHAR Action,Keys;
    ULONGLONG KeyDue;
    TOUCH_REPORT Touch;
    UCHAR DeferredPoint[6],TouchPending;
    TAP Tap;
} DEVICE_CONTEXT,*PDEVICE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT,GetDeviceContext);
