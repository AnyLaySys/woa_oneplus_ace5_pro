#pragma once
#define QCB_POWER_EXCHANGE CTL_CODE(FILE_DEVICE_BATTERY, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define QCB_POWER_MAX_AGE_MS 6000ull
#define QCB_SOURCE_MAX_AGE_MS 3000ull
typedef struct _QCB_SOURCE {ULONGLONG TimeMs;ULONG Valid,Online;} QCB_SOURCE;
typedef struct _QCB_POWER {
    ULONGLONG SampleTimeMs;
    ULONG Valid,Soc,TemperatureDeciK,VoltageMv;
    LONG CurrentMa;
    ULONG RemainingMah,CellValid,Cell1Mv,Cell2Mv,BatteryStatus,ChargingVoltageMv,ChargingCurrentMa;
    ULONG FullMah;
} QCB_POWER;
C_ASSERT(sizeof(QCB_SOURCE)==16);
C_ASSERT(sizeof(QCB_POWER)==64);

#define QCB_DISPLAY_VALID 0x100u
#define QCB_DISPLAY_CHARGING 0x200u
#define QCB_DISPLAY_LEVEL 0xffu
static __forceinline NTSTATUS QcbDisplayChannel(PCALLBACK_OBJECT *Channel)
{
    UNICODE_STRING Name=RTL_CONSTANT_STRING(L"\\Callback\\WoABatteryDisplay");
    OBJECT_ATTRIBUTES Attributes;
    InitializeObjectAttributes(&Attributes,&Name,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE|OBJ_PERMANENT,NULL,NULL);
    return ExCreateCallback(Channel,&Attributes,TRUE,TRUE);
}
