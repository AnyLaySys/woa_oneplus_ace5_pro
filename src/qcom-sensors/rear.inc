#if defined(SENSOR_SEE)
static VOID SeeRear(ULONG kind, ULONG id, SEE_PB payload) {
    UNREFERENCED_PARAMETER(id);
    ULONG tag;
    ULONGLONG value;
    SEE_PB data;
    while (payload.At < payload.End) {
        if (!SeeField(&payload, &tag, &data, &value)) return;
        if (tag != 1 || !data.At) continue;
        ULONG channels[4];
        if (data.End - data.At < sizeof(channels)) return;
        RtlCopyMemory(channels, data.At, sizeof(channels));
        for (ULONG i = 0; i < RTL_NUMBER_OF(channels); i++)
            if ((channels[i] & 0x7f800000u) == 0x7f800000u) return;
        SeePublish(&Samples[kind], (const LONG *)channels, 0, STATUS_SUCCESS);
        return;
    }
}
static const SEE_TYPE RearColorSource = { "rgb_rear", QcomRearColor, 513, SeeRear };
#elif defined(SENSORSCX_DRIVER)
static const GUID RearType = { 0x27d72292, 0xffbb, 0x4ac9, { 0x8d, 0x14, 0x45, 0x7b, 0xa4, 0x92, 0x97, 0x68 } };
static VOID ReportRear(SENSOR *s, const QCOM_ROTATION *q) {
    float channels[4];
    memcpy(channels, q->Micro, sizeof(channels));
    for (ULONG i = 0; i < ARRAYSIZE(channels); i++)
        InitPropVariantFromFloat(channels[i], &s->Data->List[i + 1].Value);
}
static VOID InitRear(SENSOR *s) {
    QCOM_ROTATION initial{};
    ReportRear(s, &initial);
    InitPropVariantFromCLSID(RearType, &s->Enumeration->List[11].Value);
}
static const SENSORSCX_CONFIG RearConfig = { QcomRearColor, &GUID_SensorType_Custom, &GUID_SensorCategory_Light,
    L"Sensortek STK37600 Rear Color Sensor", L"Sensortek", CustomFields, &DEVPKEY_Sensor_VendorDefinedSubType,
    5, 0, 0, 0, 0, 0, FALSE, InitRear, ReportRear };
#endif
