#define NOMINMAX
#include <windows.h>
#include <wdf.h>
#include <initguid.h>
#include <devpkey.h>
#include <SensorsCx.h>
#include <SensorsUtils.h>
#include <propvarutil.h>
#include <cmath>
#include "../abi.h"
#include <cfgmgr32.h>
#include <poclass.h>
#include <memory>
struct SENSOR;
struct NATIVE_CONFIG {
    ULONG Kind;
    const GUID *Type, *Category;
    const WCHAR *Name, *Manufacturer;
    const PROPERTYKEY *Fields, *Extra;
    ULONG Count, RangeCount, ThresholdCount;
    float Resolution, Minimum, Maximum;
    BOOLEAN Personal;
    VOID (*Initialize)(SENSOR *);
    VOID (*Report)(SENSOR *, const QCOM_ROTATION *);
};
struct SENSOR {
    WDFDEVICE Device;
    WDFWAITLOCK Lock;
    WDFTIMER Timer;
    PTP_WAIT Change;
    OVERLAPPED Transfer;
    THERMAL_WAIT_READ Window;
    ULONG Temperature;
    BOOLEAN Pending;
    const NATIVE_CONFIG *Config;
    ULONG Interval, Subscribed;
    BOOLEAN Started, First;
    ULONGLONG Last;
    PSENSOR_COLLECTION_LIST Enumeration, Properties, Data, Thresholds, Range;
    PSENSOR_PROPERTY_LIST Fields;
};
struct DEVICE {
    HANDLE Backend;
    WDFWAITLOCK Lock;
    SENSOROBJECT Sensors[4];
    volatile LONG Powered;
    ULONG First;
};
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SENSOR, Sensor);
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE, Device);
#define SENSOR_NATIVE
#include "../magnetometer.inc"
#include "../pedometer.inc"
#include "../activity.inc"
#include "../proximity.inc"
#include "../hall.inc"
#undef SENSOR_NATIVE
static NTSTATUS FirstSensor(WDFDEVICE device, ULONG *first) {
    WDF_DEVICE_PROPERTY_DATA property;
    WDF_DEVICE_PROPERTY_DATA_INIT(&property, &DEVPKEY_Device_MatchingDeviceId);
    WCHAR id[32] = { 0 };
    ULONG bytes;
    DEVPROPTYPE type;
    NTSTATUS status = WdfDeviceQueryPropertyEx(device, &property, sizeof(id), id, &bytes, &type);
    if (NT_SUCCESS(status) && type == DEVPROP_TYPE_STRING) {
        if (!_wcsicmp(id, L"ACPI\\HMRS0003")) *first = 4;
        if (!_wcsicmp(id, L"ACPI\\HMRS0004")) *first = 5;
        if (!_wcsicmp(id, L"ACPI\\HMRS0005")) *first = 6;
    }
    return status;
}
static const PROPERTYKEY TemperatureFields[] = { PKEY_SensorData_Timestamp, PKEY_SensorData_Temperature_Celsius };
static VOID InitTemperature(SENSOR *s) {
    InitPropVariantFromFloat(0, &s->Data->List[1].Value);
}
static VOID ReportTemperature(SENSOR *s, const QCOM_ROTATION *q) {
    InitPropVariantFromFloat(q->Micro[0] / 1000.0f, &s->Data->List[1].Value);
}
static constexpr NATIVE_CONFIG Temperature(ULONG kind, const WCHAR *name, float resolution) {
    return { kind, &GUID_SensorType_Temperature, &GUID_SensorCategory_Environmental, name, L"OnePlus",
        TemperatureFields, nullptr, 2, 1, 0, resolution, -40, 127, FALSE, InitTemperature, ReportTemperature };
}
static const auto Skin = Temperature(QcomSensorCount, L"Body Temperature", 0.1f);
static const auto Battery = Temperature(QcomSensorCount+1, L"Battery Temperature", 0.1f);
static const NATIVE_CONFIG *const Configs[] = { &MagnetometerConfig, &PedometerConfig, &ActivityConfig,
    &ProximityConfig, &HallConfig, &Skin, &Battery };
static NTSTATUS Collection(SENSOROBJECT parent, ULONG count, PSENSOR_COLLECTION_LIST *list) {
    WDF_OBJECT_ATTRIBUTES a;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = parent;
    WDFMEMORY memory;
    ULONG bytes = SENSOR_COLLECTION_LIST_SIZE(count);
    NTSTATUS status = WdfMemoryCreate(&a, PagedPool, 0, bytes, &memory, (PVOID *)list);
    if (NT_SUCCESS(status)) {
        SENSOR_COLLECTION_LIST_INIT(*list, bytes);
        (*list)->Count = count;
    }
    return status;
}
static VOID Clear(PSENSOR_COLLECTION_LIST p) {
    if (p)
        for (ULONG i = 0; i < p->Count; i++) PropVariantClear(&p->List[i].Value);
}
static VOID CleanupSensor(WDFOBJECT object) {
    SENSOR *s = Sensor(object);
    if (s->Timer) WdfTimerStop(s->Timer, TRUE);
    if (s->Change) {
        SetThreadpoolWait(s->Change, nullptr, nullptr);
        WaitForThreadpoolWaitCallbacks(s->Change, TRUE);
        CloseThreadpoolWait(s->Change);
    }
    if (s->Transfer.hEvent) CloseHandle(s->Transfer.hEvent);
    Clear(s->Enumeration);
    Clear(s->Properties);
    Clear(s->Data);
    Clear(s->Thresholds);
    Clear(s->Range);
}
static VOID CleanupDevice(WDFOBJECT object) {
    DEVICE *d = Device(object);
    if (d->Backend != INVALID_HANDLE_VALUE) CloseHandle(d->Backend);
}
static NTSTATUS CopyCollection(PSENSOR_COLLECTION_LIST source, PSENSOR_COLLECTION_LIST output, PULONG size) {
    if (!size) return STATUS_INVALID_PARAMETER;
    *size = CollectionsListGetMarshalledSize(source);
    if (!output) return STATUS_SUCCESS;
    if (output->AllocatedSizeInBytes < *size) return STATUS_BUFFER_TOO_SMALL;
    return CollectionsListCopyAndMarshall(output, source);
}
static EVT_SENSOR_DRIVER_GET_PROPERTIES GetProperties;
static NTSTATUS GetProperties(SENSOROBJECT object, PSENSOR_COLLECTION_LIST output, PULONG size) {
    SENSOR *s = Sensor(object);
    WdfWaitLockAcquire(s->Lock, NULL);
    NTSTATUS status = CopyCollection(s->Properties, output, size);
    WdfWaitLockRelease(s->Lock);
    return status;
}
static EVT_SENSOR_DRIVER_GET_SUPPORTED_DATA_FIELDS GetFields;
static NTSTATUS GetFields(SENSOROBJECT object, PSENSOR_PROPERTY_LIST output, PULONG size) {
    SENSOR *s = Sensor(object);
    if (!size) return STATUS_INVALID_PARAMETER;
    *size = s->Fields->AllocatedSizeInBytes;
    if (!output) return STATUS_SUCCESS;
    if (output->AllocatedSizeInBytes < *size) return STATUS_BUFFER_TOO_SMALL;
    return PropertiesListCopy(output, s->Fields);
}
static EVT_SENSOR_DRIVER_GET_DATA_FIELD_PROPERTIES GetRange;
static NTSTATUS GetRange(
    SENSOROBJECT object, const PROPERTYKEY *key, PSENSOR_COLLECTION_LIST output, PULONG size) {
    SENSOR *s = Sensor(object);
    if (!key) return STATUS_NOT_SUPPORTED;
    for (ULONG i = 1; i <= s->Config->RangeCount; i++)
        if (*key == s->Fields->List[i]) return CopyCollection(s->Range, output, size);
    return STATUS_NOT_SUPPORTED;
}
static EVT_SENSOR_DRIVER_GET_DATA_INTERVAL GetInterval;
static NTSTATUS GetInterval(SENSOROBJECT object, PULONG interval) {
    if (!interval) return STATUS_INVALID_PARAMETER;
    *interval = Sensor(object)->Interval;
    return STATUS_SUCCESS;
}
static EVT_SENSOR_DRIVER_SET_DATA_INTERVAL SetInterval;
static NTSTATUS SetInterval(SENSOROBJECT object, ULONG interval) {
    SENSOR *s = Sensor(object);
    ULONG minimum = s->Properties->List[1].Value.ulVal;
    if (!interval) interval = minimum;
    if (interval < minimum || interval > 60000) return STATUS_INVALID_PARAMETER;
    WdfWaitLockAcquire(s->Lock, NULL);
    s->Interval = interval;
    WdfWaitLockRelease(s->Lock);
    return STATUS_SUCCESS;
}
static EVT_SENSOR_DRIVER_GET_DATA_THRESHOLDS GetThresholds;
static NTSTATUS GetThresholds(SENSOROBJECT object, PSENSOR_COLLECTION_LIST output, PULONG size) {
    SENSOR *s = Sensor(object);
    WdfWaitLockAcquire(s->Lock, NULL);
    NTSTATUS status = CopyCollection(s->Thresholds, output, size);
    WdfWaitLockRelease(s->Lock);
    return status;
}
static EVT_SENSOR_DRIVER_SET_DATA_THRESHOLDS SetThresholds;
static NTSTATUS SetThresholds(SENSOROBJECT object, PSENSOR_COLLECTION_LIST input) {
    if (!input) return STATUS_INVALID_PARAMETER;
    SENSOR *s = Sensor(object);
    WdfWaitLockAcquire(s->Lock, NULL);
    NTSTATUS status = STATUS_SUCCESS;
    for (ULONG i = 0; i < input->Count; i++) {
        ULONG j = 0;
        for (; j < s->Thresholds->Count; j++)
            if (input->List[i].Key == s->Thresholds->List[j].Key) break;
        if (j == s->Thresholds->Count) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        PROPVARIANT *v = &input->List[i].Value;
        if (v->vt != s->Thresholds->List[j].Value.vt) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (v->vt == VT_I4 && v->lVal < 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (v->vt == VT_R4 && (!std::isfinite(v->fltVal) || v->fltVal < 0)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (input->List[i].Key == PKEY_SensorData_SubscribedActivityStates &&
            (v->ulVal & ~QCOM_ACTIVITY_SUPPORTED)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
    }
    if (NT_SUCCESS(status))
        for (ULONG i = 0; i < input->Count; i++)
            for (ULONG j = 0; j < s->Thresholds->Count; j++)
                if (input->List[i].Key == s->Thresholds->List[j].Key) {
                    s->Thresholds->List[j].Value = input->List[i].Value;
                    if (input->List[i].Key == PKEY_SensorData_SubscribedActivityStates)
                        s->Subscribed = input->List[i].Value.ulVal;
                }
    WdfWaitLockRelease(s->Lock);
    return status;
}
static BOOLEAN Read(SENSOR *s, QCOM_ROTATION *sample) {
    DEVICE *d = Device(s->Device);
    WdfWaitLockAcquire(d->Lock, NULL);
    DWORD bytes = 0;
    BOOLEAN ok = FALSE;
    if (d->First) ok = ReadHall(d->Backend, sample);
    else ok = DeviceIoControl(d->Backend, QCOM_SENSOR_READ, (PVOID)&s->Config->Kind,
                              sizeof(s->Config->Kind), sample, sizeof(*sample), &bytes, NULL) && bytes == sizeof(*sample);
    WdfWaitLockRelease(d->Lock);
    return ok;
}
static VOID CALLBACK Changed(PTP_CALLBACK_INSTANCE, PVOID context, PTP_WAIT, TP_WAIT_RESULT) {
    SENSOR *s = static_cast<SENSOR *>(context);
    WdfWaitLockAcquire(s->Lock, NULL);
    if (s->Pending && s->Started && Device(s->Device)->Powered)
        WdfTimerStart(s->Timer, WDF_REL_TIMEOUT_IN_MS(1));
    WdfWaitLockRelease(s->Lock);
}
static VOID CancelSample(SENSOR *s) {
    if (s->Timer) WdfTimerStop(s->Timer, FALSE);
    if (!s->Pending) return;
    SetThreadpoolWait(s->Change, nullptr, nullptr);
    HANDLE handle = Device(s->Device)->Backend;
    CancelIoEx(handle, &s->Transfer);
    DWORD bytes;
    GetOverlappedResult(handle, &s->Transfer, &bytes, TRUE);
    s->Pending = FALSE;
}
static BOOLEAN ReadTemperature(SENSOR *s, QCOM_ROTATION *q) {
    HANDLE handle = Device(s->Device)->Backend;
    DWORD bytes = 0;
    if (!s->Pending) {
        s->Window = {s->First ? 0u : INFINITE, s->Temperature, s->Temperature};
        ResetEvent(s->Transfer.hEvent);
        if (!DeviceIoControl(handle, IOCTL_THERMAL_READ_TEMPERATURE, &s->Window, sizeof(s->Window),
                             &s->Temperature, sizeof(s->Temperature), &bytes, &s->Transfer)) {
            if (GetLastError() != ERROR_IO_PENDING) return FALSE;
            s->Pending = TRUE;
            SetThreadpoolWait(s->Change, s->Transfer.hEvent, nullptr);
            return TRUE;
        }
    } else {
        if (!GetOverlappedResult(handle, &s->Transfer, &bytes, FALSE)) {
            if (GetLastError() == ERROR_IO_INCOMPLETE) return TRUE;
            s->Pending = FALSE;
            return FALSE;
        }
        s->Pending = FALSE;
    }
    if (bytes != sizeof(s->Temperature)) return FALSE;
    q->Micro[0] = (LONG)s->Temperature * 100 - 273150;
    q->Time = GetTickCount64();
    return TRUE;
}
static EVT_WDF_TIMER Poll;
static VOID Poll(WDFTIMER timer) {
    SENSOROBJECT object = WdfTimerGetParentObject(timer);
    SENSOR *s = Sensor(object);
    WdfWaitLockAcquire(s->Lock, NULL);
    if (!s->Started || !InterlockedCompareExchange(&Device(s->Device)->Powered, 0, 0)) {
        WdfWaitLockRelease(s->Lock);
        return;
    }
    QCOM_ROTATION q{};
    if (!(s->Change ? ReadTemperature(s, &q) : Read(s, &q))) {
        InitPropVariantFromUInt32(SensorState_Error, &s->Properties->List[0].Value);
        if (s->Change) WdfTimerStart(timer, WDF_REL_TIMEOUT_IN_MS(s->Interval));
        WdfWaitLockRelease(s->Lock);
        return;
    }
    if (q.Status >= 0 && q.Time && (s->First || q.Time != s->Last)) {
        FILETIME time;
        GetSystemTimePreciseAsFileTime(&time);
        InitPropVariantFromFileTime(&time, &s->Data->List[0].Value);
        s->Config->Report(s, &q);
        InitPropVariantFromUInt32(SensorState_Active, &s->Properties->List[0].Value);
        SensorsCxSensorDataReady(object, s->Data);
        s->Last = q.Time;
        s->First = FALSE;
    }
    if (!s->Pending) WdfTimerStart(timer, WDF_REL_TIMEOUT_IN_MS(s->Interval));
    WdfWaitLockRelease(s->Lock);
}
static EVT_SENSOR_DRIVER_START_SENSOR Start;
static NTSTATUS Start(SENSOROBJECT object) {
    SENSOR *s = Sensor(object);
    WdfWaitLockAcquire(s->Lock, NULL);
    s->Started = TRUE;
    s->First = TRUE;
    s->Last = 0;
    InitPropVariantFromUInt32(SensorState_Active, &s->Properties->List[0].Value);
    if (InterlockedCompareExchange(&Device(s->Device)->Powered, 0, 0))
        WdfTimerStart(s->Timer, WDF_REL_TIMEOUT_IN_MS(1));
    WdfWaitLockRelease(s->Lock);
    return STATUS_SUCCESS;
}
static EVT_SENSOR_DRIVER_STOP_SENSOR Stop;
static NTSTATUS Stop(SENSOROBJECT object) {
    SENSOR *s = Sensor(object);
    if (s->Lock) WdfWaitLockAcquire(s->Lock, NULL);
    s->Started = FALSE;
    if (s->Properties) InitPropVariantFromUInt32(SensorState_Idle, &s->Properties->List[0].Value);
    CancelSample(s);
    if (s->Lock) WdfWaitLockRelease(s->Lock);
    return STATUS_SUCCESS;
}
static NTSTATUS Initialize(WDFDEVICE device, SENSOROBJECT object, ULONG index) {
    SENSOR *s = Sensor(object);
    s->Device = device;
    s->Config = Configs[index];
    const NATIVE_CONFIG *c = s->Config;
    s->Interval = c->Type == &GUID_SensorType_Temperature ? 1000 : 100;
    s->Subscribed = QCOM_ACTIVITY_SUPPORTED;
    WDF_OBJECT_ATTRIBUTES a;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = object;
    NTSTATUS status = WdfWaitLockCreate(&a, &s->Lock);
    if (!NT_SUCCESS(status)) return status;
    WDF_TIMER_CONFIG timer;
    WDF_TIMER_CONFIG_INIT(&timer, Poll);
    timer.AutomaticSerialization = FALSE;
    a.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfTimerCreate(&timer, &a, &s->Timer);
    if (!NT_SUCCESS(status)) return status;
    if (c->Type == &GUID_SensorType_Temperature) {
        s->Transfer.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        s->Change = CreateThreadpoolWait(Changed, s, nullptr);
        if (!s->Transfer.hEvent || !s->Change) return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = Collection(object, c->Count, &s->Data);
    if (!NT_SUCCESS(status)) return status;
    for (ULONG i = 0; i < c->Count; i++) s->Data->List[i].Key = c->Fields[i];
    FILETIME now;
    GetSystemTimePreciseAsFileTime(&now);
    InitPropVariantFromFileTime(&now, &s->Data->List[0].Value);
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = object;
    WDFMEMORY memory;
    ULONG bytes = SENSOR_PROPERTY_LIST_SIZE(c->Count);
    status = WdfMemoryCreate(&a, PagedPool, 0, bytes, &memory, (PVOID *)&s->Fields);
    if (!NT_SUCCESS(status)) return status;
    SENSOR_PROPERTY_LIST_INIT(s->Fields, bytes);
    s->Fields->Count = c->Count;
    for (ULONG i = 0; i < c->Count; i++) s->Fields->List[i] = c->Fields[i];
    status = Collection(object, c->Extra ? 12 : 11, &s->Enumeration);
    if (!NT_SUCCESS(status)) return status;
    const PROPERTYKEY enumkeys[] = { DEVPKEY_Sensor_Type, DEVPKEY_Sensor_Manufacturer, DEVPKEY_Sensor_Model,
        DEVPKEY_Sensor_ConnectionType, DEVPKEY_Sensor_PersistentUniqueId, DEVPKEY_Sensor_IsPrimary,
        DEVPKEY_Sensor_Name, DEVPKEY_Sensor_Category, PKEY_Sensor_Power_Milliwatts,
        PKEY_SensorHistory_MaxSize_Bytes, PKEY_Sensor_MinimumDataInterval_Ms };
    for (ULONG i = 0; i < RTL_NUMBER_OF(enumkeys); i++) s->Enumeration->List[i].Key = enumkeys[i];
    if (c->Extra) s->Enumeration->List[11].Key = *c->Extra;
    InitPropVariantFromCLSID(*c->Type, &s->Enumeration->List[0].Value);
    InitPropVariantFromString(c->Manufacturer, &s->Enumeration->List[1].Value);
    InitPropVariantFromString(c->Name, &s->Enumeration->List[2].Value);
    InitPropVariantFromUInt32(0, &s->Enumeration->List[3].Value);
    GUID id = { 0x9a123600u + c->Kind, 0x2026, 0x1119, { 0xa1, 0x61, 0x53, 0x45, 0x4e, 0x53, 0x4f, 0x52 } };
    InitPropVariantFromCLSID(id, &s->Enumeration->List[4].Value);
    InitPropVariantFromBoolean(c != &Battery, &s->Enumeration->List[5].Value);
    InitPropVariantFromString(c->Name, &s->Enumeration->List[6].Value);
    InitPropVariantFromCLSID(*c->Category, &s->Enumeration->List[7].Value);
    InitPropVariantFromFloat(0, &s->Enumeration->List[8].Value);
    InitPropVariantFromUInt32(0, &s->Enumeration->List[9].Value);
    InitPropVariantFromUInt32(s->Interval, &s->Enumeration->List[10].Value);
    status = Collection(object, c->Personal ? 9 : 4, &s->Properties);
    if (!NT_SUCCESS(status)) return status;
    const PROPERTYKEY props[] = { PKEY_Sensor_State, PKEY_Sensor_MinimumDataInterval_Ms,
        PKEY_Sensor_MaximumDataFieldSize_Bytes, PKEY_Sensor_Type, PKEY_Sensor_Power_Milliwatts,
        PKEY_SensorHistory_MaxSize_Bytes, PKEY_SensorHistory_Interval_Ms,
        PKEY_SensorHistory_MaximumRecordSize_Bytes };
    for (ULONG i = 0; i < (c->Personal ? 8u : 4u); i++) s->Properties->List[i].Key = props[i];
    if (c->Personal) s->Properties->List[8].Key = *c->Extra;
    InitPropVariantFromUInt32(SensorState_Idle, &s->Properties->List[0].Value);
    InitPropVariantFromUInt32(s->Interval, &s->Properties->List[1].Value);
    InitPropVariantFromCLSID(*c->Type, &s->Properties->List[3].Value);
    if (c->Personal) {
        InitPropVariantFromFloat(0, &s->Properties->List[4].Value);
        for (ULONG i = 5; i < 8; i++) InitPropVariantFromUInt32(0, &s->Properties->List[i].Value);
    }
    if (c->RangeCount) {
        status = Collection(object, 3, &s->Range);
        if (!NT_SUCCESS(status)) return status;
        const PROPERTYKEY ranges[] = { PKEY_SensorDataField_Resolution, PKEY_SensorDataField_RangeMinimum,
            PKEY_SensorDataField_RangeMaximum };
        for (ULONG i = 0; i < 3; i++) s->Range->List[i].Key = ranges[i];
        InitPropVariantFromFloat(c->Resolution, &s->Range->List[0].Value);
        InitPropVariantFromFloat(c->Minimum, &s->Range->List[1].Value);
        InitPropVariantFromFloat(c->Maximum, &s->Range->List[2].Value);
    }
    status = Collection(object, c->ThresholdCount, &s->Thresholds);
    if (!NT_SUCCESS(status)) return status;
    c->Initialize(s);
    InitPropVariantFromUInt32(CollectionsListGetMarshalledSize(s->Data), &s->Properties->List[2].Value);
    SENSOR_CONFIG config;
    SENSOR_CONFIG_INIT(&config);
    config.pEnumerationList = s->Enumeration;
    return SensorsCxSensorInitialize(object, &config);
}
static NTSTATUS Prepare(WDFDEVICE device, WDFCMRESLIST, WDFCMRESLIST) {
    DEVICE *d = Device(device);
    for (ULONG i = 0; i < (d->First ? 1u : RTL_NUMBER_OF(d->Sensors)); i++) {
        WDF_OBJECT_ATTRIBUTES a;
        WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, SENSOR);
        a.EvtCleanupCallback = CleanupSensor;
        NTSTATUS status = SensorsCxSensorCreate(device, &a, &d->Sensors[i]);
        if (!NT_SUCCESS(status)) return status;
        status = Initialize(device, d->Sensors[i], d->First+i);
        if (!NT_SUCCESS(status)) return status;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS Release(WDFDEVICE device, WDFCMRESLIST) {
    DEVICE *d = Device(device);
    for (auto &object : d->Sensors)
        if (object) {
            Stop(object);
            WdfObjectDelete(object);
            object = NULL;
        }
    return STATUS_SUCCESS;
}
static HANDLE OpenBackend(ULONG first) {
    PCWSTR path = first ? L"\\\\.\\QcomHaptics" : L"\\\\.\\QcomSensorData";
    std::unique_ptr<WCHAR[]> list;
    if (first >= 5) {
        ULONG size;
        GUID type = GUID_DEVINTERFACE_TEMPERATURE_SENSOR;
        if (CM_Get_Device_Interface_List_SizeW(&size, &type, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            return INVALID_HANDLE_VALUE;
        list.reset(new(std::nothrow) WCHAR[size]);
        if (!list || CM_Get_Device_Interface_ListW(&type, nullptr, list.get(), size, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            return INVALID_HANDLE_VALUE;
        for (path = list.get(); *path; path += wcslen(path)+1) {
            PCWSTR name = wcsrchr(path, L'\\');
            if (name && !_wcsicmp(name+1, first == 5 ? L"skin" : L"battery")) break;
        }
        if (!*path) return INVALID_HANDLE_VALUE;
    }
    return CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, first >= 5 ? FILE_FLAG_OVERLAPPED : 0, NULL);
}
static NTSTATUS Enter(WDFDEVICE device, WDF_POWER_DEVICE_STATE) {
    DEVICE *d = Device(device);
    d->Backend = OpenBackend(d->First);
    if (d->Backend == INVALID_HANDLE_VALUE) return STATUS_DEVICE_NOT_CONNECTED;
    InterlockedExchange(&d->Powered, TRUE);
    for (auto object : d->Sensors)
        if (object) {
            SENSOR *s = Sensor(object);
            WdfWaitLockAcquire(s->Lock, NULL);
            if (s->Started) WdfTimerStart(s->Timer, WDF_REL_TIMEOUT_IN_MS(1));
            WdfWaitLockRelease(s->Lock);
        }
    return STATUS_SUCCESS;
}
static NTSTATUS Exit(WDFDEVICE device, WDF_POWER_DEVICE_STATE) {
    DEVICE *d = Device(device);
    InterlockedExchange(&d->Powered, FALSE);
    for (auto object : d->Sensors)
        if (object) {
            SENSOR *s = Sensor(object);
            WdfWaitLockAcquire(s->Lock, NULL);
            CancelSample(s);
            s->First = TRUE;
            WdfWaitLockRelease(s->Lock);
        }
    WdfWaitLockAcquire(d->Lock, NULL);
    CloseHandle(d->Backend);
    d->Backend = INVALID_HANDLE_VALUE;
    WdfWaitLockRelease(d->Lock);
    return STATUS_SUCCESS;
}
static NTSTATUS Add(WDFDRIVER, PWDFDEVICE_INIT init) {
    WDF_OBJECT_ATTRIBUTES a;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, DEVICE);
    a.EvtCleanupCallback = CleanupDevice;
    NTSTATUS status = SensorsCxDeviceInitConfig(init, &a, 0);
    if (!NT_SUCCESS(status)) return status;
    WDF_PNPPOWER_EVENT_CALLBACKS p;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&p);
    p.EvtDevicePrepareHardware = Prepare;
    p.EvtDeviceReleaseHardware = Release;
    p.EvtDeviceD0Entry = Enter;
    p.EvtDeviceD0Exit = Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &p);
    WDFDEVICE device;
    status = WdfDeviceCreate(&init, &a, &device);
    if (!NT_SUCCESS(status)) return status;
    DEVICE *d = Device(device);
    d->Backend = INVALID_HANDLE_VALUE;
    status = FirstSensor(device, &d->First);
    if (!NT_SUCCESS(status)) return status;
    WDF_DEVICE_PNP_CAPABILITIES caps;
    WDF_DEVICE_PNP_CAPABILITIES_INIT(&caps);
    caps.NoDisplayInUI = d->First ? WdfFalse : WdfTrue;
    WdfDeviceSetPnpCapabilities(device, &caps);
    WDF_OBJECT_ATTRIBUTES lock;
    WDF_OBJECT_ATTRIBUTES_INIT(&lock);
    lock.ParentObject = device;
    status = WdfWaitLockCreate(&lock, &d->Lock);
    if (!NT_SUCCESS(status)) return status;
    SENSOR_CONTROLLER_CONFIG c;
    SENSOR_CONTROLLER_CONFIG_INIT(&c);
    c.DriverIsPowerPolicyOwner = WdfUseDefault;
    c.EvtSensorStart = Start;
    c.EvtSensorStop = Stop;
    c.EvtSensorGetSupportedDataFields = GetFields;
    c.EvtSensorGetProperties = GetProperties;
    c.EvtSensorGetDataFieldProperties = GetRange;
    c.EvtSensorGetDataInterval = GetInterval;
    c.EvtSensorSetDataInterval = SetInterval;
    c.EvtSensorGetDataThresholds = GetThresholds;
    c.EvtSensorSetDataThresholds = SetThresholds;
    return SensorsCxDeviceInitialize(device, &c);
}
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path) {
    WDF_DRIVER_CONFIG c;
    WDF_DRIVER_CONFIG_INIT(&c, Add);
    return WdfDriverCreate(driver, path, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE);
}
