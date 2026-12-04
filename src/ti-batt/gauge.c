#include "battery.h"

static BOOLEAN
BatGaugeRead (
    _In_ PBAT_DEVICE Dev,
    _In_ UCHAR Reg,
    _Out_ PULONG Value
    )
{
    UCHAR Raw[2];
    NTSTATUS Status = BatI2cTransfer(Dev,1,Reg,NULL,1,FALSE);
    if(NT_SUCCESS(Status))Status=BatI2cTransfer(Dev,2,0,Raw,sizeof(Raw),TRUE);
    *Value = NT_SUCCESS (Status) ? Raw[0]|((ULONG)Raw[1]<<8) : 0;
    return NT_SUCCESS (Status);
}

static BOOLEAN BatGaugeCells(PBAT_DEVICE Dev,BAT_SNAPSHOT *S)
{
    UCHAR B[36];ULONG Sum=0;LARGE_INTEGER Wait;
    if(!NT_SUCCESS(BatI2cTransfer(Dev,1,0x713e,NULL,3,TRUE)))return FALSE;
    Wait.QuadPart=-10000;KeDelayExecutionThread(KernelMode,FALSE,&Wait);
    if(!NT_SUCCESS(BatI2cTransfer(Dev,1,0x3e,NULL,1,FALSE)) ||
       !NT_SUCCESS(BatI2cTransfer(Dev,2,0,B,sizeof(B),TRUE)) ||
       B[0]!=0x71 || B[1] || B[35]<8 || B[35]>36)return FALSE;
    for(ULONG I=0;I<(ULONG)B[35]-2;I++)Sum+=B[I];
    if(((Sum+B[34])&255)!=255)return FALSE;
    S->Cell1Mv=B[2]|((ULONG)B[3]<<8);S->Cell2Mv=B[4]|((ULONG)B[5]<<8);
    if(S->Cell1Mv<2500 || S->Cell1Mv>5000 || S->Cell2Mv<2500 || S->Cell2Mv>5000 ||
       S->Cell1Mv+S->Cell2Mv+100<S->VoltageMv || S->Cell1Mv+S->Cell2Mv>S->VoltageMv+100)return FALSE;
    return BatGaugeRead(Dev,0x0a,&S->BatteryStatus) && BatGaugeRead(Dev,0x30,&S->ChargingVoltageMv) &&
        BatGaugeRead(Dev,0x32,&S->ChargingCurrentMa);
}

BOOLEAN
BatGaugeSample (
    _In_ PBAT_DEVICE Dev
    )
{
    BAT_SNAPSHOT S;
    KIRQL OldIrql;
    BOOLEAN Changed;

    RtlZeroMemory (&S, sizeof (S));
    if (!Dev->I2cReady || !BatGaugeRead (Dev, BQ_REG_VOLT, &S.VoltageMv)) {
        goto Store;
    }

    ULONG Current;
    if (!BatGaugeRead(Dev,BQ_REG_TEMP,&S.TempDeciK) || !BatGaugeRead(Dev,BQ_REG_SOC,&S.Soc) ||
        !BatGaugeRead(Dev,BQ_REG_REMAIN,&S.RemainingMah) || !BatGaugeRead(Dev,BQ_REG_FCC,&S.FullMah) ||
        !BatGaugeRead(Dev,BQ_REG_CYCLES,&S.CycleCount) || !BatGaugeRead(Dev,BQ_REG_DESIGN,&S.DesignMah) ||
        !BatGaugeRead(Dev,BQ_REG_CURRENT,&Current))goto Store;
    S.CurrentMa = (LONG)(SHORT)Current;

    S.CellValid = BatGaugeCells(Dev,&S);

    S.Valid = Dev->I2cReady && S.TempDeciK >= 2332 && S.TempDeciK <= 3532 &&
              S.VoltageMv >= 5000 && S.VoltageMv <= 10000 && S.Soc <= 100 && S.FullMah != 0;
    if (S.Valid) S.SampleTimeMs = KeQueryInterruptTime () / 10000;

Store:
    KeAcquireSpinLock (&Dev->Lock, &OldIrql);
    ULONGLONG Now = KeQueryInterruptTime () / 10000;
    S.Online = Dev->Source.Valid && Dev->Source.Online && Dev->Source.TimeMs <= Now &&
               Now - Dev->Source.TimeMs <= QCB_SOURCE_MAX_AGE_MS;
    Changed = (S.Online != Dev->Now.Online) || (S.Valid != Dev->Now.Valid) || (S.Soc != Dev->Now.Soc) ||
              (S.VoltageMv != Dev->Now.VoltageMv) || (S.RemainingMah != Dev->Now.RemainingMah) ||
              (S.FullMah != Dev->Now.FullMah) ||
              (S.CurrentMa != Dev->Now.CurrentMa);
    Dev->Now = S;
    KeReleaseSpinLock (&Dev->Lock, OldIrql);

    return Changed;
}

VOID
BatPollThread (
    _In_ PVOID Context
    )
{
    PBAT_DEVICE Dev = (PBAT_DEVICE)Context;
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = -10000LL * BAT_POLL_MS;
    while (KeWaitForSingleObject (&Dev->StopEvent, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT) {
        if (BatGaugeSample (Dev)) {
            if (Dev->ClassData != NULL) {
                (VOID)BatteryClassStatusNotify (Dev->ClassData);
            }
        }
        if(!Dev->I2cReady)break;
    }
    PsTerminateSystemThread (STATUS_SUCCESS);
}

static NTSTATUS
BatQueryTag (
    _In_ PVOID Context,
    _Out_ PULONG BatteryTag
    )
{
    BAT_SNAPSHOT snapshot;
    BatSnapshotGet((PBAT_DEVICE)Context,&snapshot);
    *BatteryTag=snapshot.Valid?BAT_BATTERY_TAG:0;
    return snapshot.Valid?STATUS_SUCCESS:STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS
BatQueryStatus (
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _Out_ PBATTERY_STATUS Status
    )
{
    PBAT_DEVICE Dev = (PBAT_DEVICE)Context;
    BAT_SNAPSHOT S;

    UNREFERENCED_PARAMETER (BatteryTag);

    RtlZeroMemory (Status, sizeof (*Status));
    BatSnapshotGet (Dev, &S);
    Status->PowerState = S.Online ? BATTERY_POWER_ON_LINE : 0;
    if (!S.Valid) {
        Status->Capacity = BATTERY_UNKNOWN_CAPACITY;
        Status->Rate = BATTERY_UNKNOWN_CURRENT;
        return STATUS_SUCCESS;
    }

    if (S.CurrentMa < 0) Status->PowerState |= BATTERY_DISCHARGING;
    if (S.CurrentMa > 0) Status->PowerState |= BATTERY_CHARGING;
    if (S.Soc <= 5) {
        Status->PowerState |= BATTERY_CRITICAL;
    }

    Status->Capacity = (ULONG)((ULONGLONG)S.RemainingMah * BAT_NOMINAL_MV / 1000);
    Status->Voltage = S.VoltageMv;
    Status->Rate = (LONG)((LONGLONG)S.CurrentMa * S.VoltageMv / 1000);

    return STATUS_SUCCESS;
}

static NTSTATUS
BatQueryInformation (
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ BATTERY_QUERY_INFORMATION_LEVEL Level,
    _In_ LONG AtRate,
    _Out_writes_bytes_to_ (BufferLength, *ReturnedLength) PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG ReturnedLength
    )
{
    static const WCHAR DeviceName[] = BAT_DEVICE_NAME;
    static const WCHAR Manufacturer[] = L"OnePlus";
    static const WCHAR UniqueId[] = L"ACPI\\HMRB0001\\0";
    static const WCHAR Empty[] = L"";
    PBAT_DEVICE Dev = (PBAT_DEVICE)Context;
    BAT_SNAPSHOT S;
    PBATTERY_INFORMATION Info;
    PBATTERY_REPORTING_SCALE Scale;

    UNREFERENCED_PARAMETER (BatteryTag);
    UNREFERENCED_PARAMETER (AtRate);

    *ReturnedLength = 0;
    BatSnapshotGet (Dev, &S);
    if(!S.Valid)return STATUS_NO_SUCH_DEVICE;

    switch (Level) {
    case BatteryInformation:
        if (BufferLength < sizeof (BATTERY_INFORMATION)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        Info = (PBATTERY_INFORMATION)Buffer;
        RtlZeroMemory (Info, sizeof (*Info));
        Info->Capabilities = BATTERY_SYSTEM_BATTERY;
        Info->Technology = 1;
        Info->Chemistry[0] = 'L';
        Info->Chemistry[1] = 'I';
        Info->Chemistry[2] = 'O';
        Info->Chemistry[3] = 'N';
        Info->DesignedCapacity = (ULONG)((ULONGLONG)S.DesignMah * BAT_NOMINAL_MV / 1000);
        Info->FullChargedCapacity = (ULONG)((ULONGLONG)S.FullMah * BAT_NOMINAL_MV / 1000);
        Info->DefaultAlert1 = Info->DesignedCapacity / 10;
        Info->DefaultAlert2 = Info->DesignedCapacity / 20;
        Info->CycleCount = S.CycleCount;
        *ReturnedLength = sizeof (*Info);

        return STATUS_SUCCESS;

    case BatteryGranularityInformation:
        if (BufferLength < sizeof (BATTERY_REPORTING_SCALE)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        Scale = (PBATTERY_REPORTING_SCALE)Buffer;
        Scale->Granularity = 1;
        Scale->Capacity = (ULONG)((ULONGLONG)S.FullMah * BAT_NOMINAL_MV / 1000);
        *ReturnedLength = sizeof (*Scale);
        return STATUS_SUCCESS;

    case BatteryTemperature:
        if (BufferLength < sizeof (ULONG)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(PULONG)Buffer = S.TempDeciK;
        *ReturnedLength = sizeof (ULONG);
        return STATUS_SUCCESS;

    case BatteryEstimatedTime:
        if (BufferLength < sizeof (ULONG)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(PULONG)Buffer = BATTERY_UNKNOWN_TIME;
        *ReturnedLength = sizeof (ULONG);
        return STATUS_SUCCESS;

    case BatteryDeviceName:
    case BatteryManufactureName:
    case BatteryUniqueID:
    case BatterySerialNumber: {
        const WCHAR *value=Level==BatteryDeviceName?DeviceName:Level==BatteryManufactureName?Manufacturer:
            Level==BatteryUniqueID?UniqueId:Empty;
        ULONG bytes=(ULONG)((wcslen(value)+1)*sizeof(WCHAR));
        if(BufferLength<bytes)return STATUS_BUFFER_TOO_SMALL;
        RtlCopyMemory(Buffer,value,bytes);*ReturnedLength=bytes;
        return STATUS_SUCCESS;
    }

    default:
        return STATUS_NOT_SUPPORTED;
    }
}

static NTSTATUS
BatSetInformation (
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ BATTERY_SET_INFORMATION_LEVEL Level,
    _In_opt_ PVOID Buffer
    )
{
    UNREFERENCED_PARAMETER (Context);
    UNREFERENCED_PARAMETER (BatteryTag);
    UNREFERENCED_PARAMETER (Buffer);

    return Level == BatteryCriticalBias ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
}

static NTSTATUS
BatSetStatusNotify (
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ PBATTERY_NOTIFY Notify
    )
{
    UNREFERENCED_PARAMETER (Context);
    UNREFERENCED_PARAMETER (BatteryTag);
    UNREFERENCED_PARAMETER (Notify);

    return STATUS_SUCCESS;
}

static NTSTATUS
BatDisableStatusNotify (
    _In_ PVOID Context
    )
{
    UNREFERENCED_PARAMETER (Context);

    return STATUS_SUCCESS;
}

NTSTATUS
BatMiniportInit (
    _In_ PBAT_DEVICE Dev
    )
{
    RtlZeroMemory (&Dev->Info, sizeof (Dev->Info));
    Dev->Info.MajorVersion = BATTERY_CLASS_MAJOR_VERSION;
    Dev->Info.MinorVersion = BATTERY_CLASS_MINOR_VERSION_1;
    Dev->Info.Context = Dev;
    Dev->Info.QueryTag = BatQueryTag;
    Dev->Info.QueryInformation = BatQueryInformation;
    Dev->Info.SetInformation = BatSetInformation;
    Dev->Info.QueryStatus = BatQueryStatus;
    Dev->Info.SetStatusNotify = BatSetStatusNotify;
    Dev->Info.DisableStatusNotify = BatDisableStatusNotify;
    Dev->Info.Pdo = Dev->Pdo;
    Dev->Info.Fdo = Dev->Self;

    return BatteryClassInitializeDevice ((PBATTERY_MINIPORT_INFO)&Dev->Info, &Dev->ClassData);
}

VOID
BatMiniportStop (
    _In_ PBAT_DEVICE Dev
    )
{
    if (Dev->ClassData != NULL) {
        if(Dev->WmiRegistered){IoWMIRegistrationControl(Dev->Self,WMIREG_ACTION_DEREGISTER);Dev->WmiRegistered=FALSE;}
        (VOID)BatteryClassUnload (Dev->ClassData);
        Dev->ClassData = NULL;
    }
}
