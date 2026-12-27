#include "battery.h"

static BOOLEAN BatGaugeRead(PBAT_DEVICE Dev,UCHAR Reg,PULONG Value)
{
    UCHAR Raw[2];
    if(!BatI2cRead(Dev,Reg,Raw,sizeof(Raw)))return FALSE;
    *Value=Raw[0]|((ULONG)Raw[1]<<8);
    return TRUE;
}

static BOOLEAN BatGaugeCells(PBAT_DEVICE Dev,QCB_POWER *S)
{
    UCHAR B[36];ULONG Sum=0;
    if(!BatI2cRead(Dev,0x3e,B,sizeof(B)) || B[0]!=0x71 || B[1] || B[35]<8 || B[35]>36)return FALSE;
    for(ULONG I=0;I<(ULONG)B[35]-2;I++)Sum+=B[I];
    if(((Sum+B[34])&255)!=255)return FALSE;
    S->Cell1Mv=B[2]|((ULONG)B[3]<<8);S->Cell2Mv=B[4]|((ULONG)B[5]<<8);
    if(S->Cell1Mv<2500 || S->Cell1Mv>5000 || S->Cell2Mv<2500 || S->Cell2Mv>5000 ||
       S->Cell1Mv+S->Cell2Mv+100<S->VoltageMv || S->Cell1Mv+S->Cell2Mv>S->VoltageMv+100)return FALSE;
    return BatGaugeRead(Dev,0x0a,&S->BatteryStatus) && BatGaugeRead(Dev,0x30,&S->ChargingVoltageMv) &&
        BatGaugeRead(Dev,0x32,&S->ChargingCurrentMa);
}

BOOLEAN BatGaugeSample(PBAT_DEVICE Dev)
{
    BAT_SNAPSHOT Next={0};
    QCB_POWER *S=&Next.Power;
    ULONG Current;
    if(!BatGaugeRead(Dev,BQ_REG_VOLT,&S->VoltageMv) || S->VoltageMv<5000 || S->VoltageMv>10000 ||
       !BatGaugeRead(Dev,BQ_REG_TEMP,&S->TemperatureDeciK) || S->TemperatureDeciK<2332 || S->TemperatureDeciK>3532 ||
       !BatGaugeRead(Dev,BQ_REG_SOC,&S->Soc) || S->Soc>100 ||
       !BatGaugeRead(Dev,BQ_REG_REMAIN,&S->RemainingMah) ||
       !BatGaugeRead(Dev,BQ_REG_FCC,&S->FullMah) || !S->FullMah ||
       !BatGaugeRead(Dev,BQ_REG_CYCLES,&Next.CycleCount) ||
       !BatGaugeRead(Dev,BQ_REG_DESIGN,&Next.DesignMah) ||
       !BatGaugeRead(Dev,BQ_REG_CURRENT,&Current))return FALSE;
    S->CurrentMa=(SHORT)Current;
    S->Valid=TRUE;
    S->SampleTimeMs=KeQueryInterruptTime()/10000;
    S->CellValid=BatGaugeCells(Dev,S);

    KIRQL Irql;
    KeAcquireSpinLock(&Dev->Lock,&Irql);
    Next.Online=BatSourceOnline(&Dev->Source,KeQueryInterruptTime()/10000);
    const QCB_POWER *Old=&Dev->Now.Power;
    BOOLEAN Changed=Next.Online!=Dev->Now.Online || S->Soc!=Old->Soc || S->VoltageMv!=Old->VoltageMv ||
        S->RemainingMah!=Old->RemainingMah || S->FullMah!=Old->FullMah || S->CurrentMa!=Old->CurrentMa;
    Dev->Now=Next;
    KeReleaseSpinLock(&Dev->Lock,Irql);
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
        if (BatGaugeSample (Dev) && Dev->ClassData != NULL) {
            (VOID)BatteryClassStatusNotify (Dev->ClassData);
        }
        BatPublishDisplay(Dev);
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
    *BatteryTag=snapshot.Power.Valid?BAT_BATTERY_TAG:0;
    return snapshot.Power.Valid?STATUS_SUCCESS:STATUS_NO_SUCH_DEVICE;
}

static ULONG BatEnergy(ULONG Mah)
{
    return Mah * BAT_NOMINAL_MV / 1000;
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
    if (!S.Power.Valid) {
        Status->Capacity = BATTERY_UNKNOWN_CAPACITY;
        Status->Rate = BATTERY_UNKNOWN_CURRENT;
        return STATUS_SUCCESS;
    }

    if (S.Power.CurrentMa < 0) Status->PowerState |= BATTERY_DISCHARGING;
    if (S.Power.CurrentMa > 0) Status->PowerState |= BATTERY_CHARGING;
    if (S.Power.Soc <= 5) {
        Status->PowerState |= BATTERY_CRITICAL;
    }

    Status->Capacity = BatEnergy(S.Power.RemainingMah);
    Status->Voltage = S.Power.VoltageMv;
    Status->Rate = (LONG)((LONGLONG)S.Power.CurrentMa * S.Power.VoltageMv / 1000);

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
    if(!S.Power.Valid)return STATUS_NO_SUCH_DEVICE;

    switch (Level) {
    case BatteryInformation:
        if (BufferLength < sizeof (BATTERY_INFORMATION)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        Info = (PBATTERY_INFORMATION)Buffer;
        RtlZeroMemory (Info, sizeof (*Info));
        Info->Capabilities = BATTERY_SYSTEM_BATTERY;
        Info->Technology = 1;
        RtlCopyMemory(Info->Chemistry,"LION",4);
        Info->DesignedCapacity = BatEnergy(S.DesignMah);
        Info->FullChargedCapacity = BatEnergy(S.Power.FullMah);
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
        Scale->Capacity = BatEnergy(S.Power.FullMah);
        *ReturnedLength = sizeof (*Scale);
        return STATUS_SUCCESS;

    case BatteryTemperature:
    case BatteryEstimatedTime:
        if (BufferLength < sizeof (ULONG)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(PULONG)Buffer = Level == BatteryTemperature ? S.Power.TemperatureDeciK : BATTERY_UNKNOWN_TIME;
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
