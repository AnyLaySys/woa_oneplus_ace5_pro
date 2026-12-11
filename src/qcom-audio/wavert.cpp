#include <ntifs.h>
#include <initguid.h>
#include <portcls.h>
#include <ksmedia.h>
#include "sia9177.h"
#include <devpkey.h>
#include <bthhfpddi.h>

void *operator new(size_t Size) { return ExAllocatePool2(POOL_FLAG_NON_PAGED, Size, 'avWS'); }
void operator delete(void *Pointer) { if (Pointer) ExFreePoolWithTag(Pointer, 'avWS'); }
void operator delete(void *Pointer, size_t) { operator delete(Pointer); }

static NTSTATUS QueryInterface(PUNKNOWN Object, REFIID Requested, REFIID Type, REFIID Base, PVOID *Result)
{
    *Result = nullptr;
    if (!IsEqualGUIDAligned(Requested, IID_IUnknown) && !IsEqualGUIDAligned(Requested, Type) &&
        !IsEqualGUIDAligned(Requested, Base)) return STATUS_NOINTERFACE;
    *Result = Object;
    Object->AddRef();
    return STATUS_SUCCESS;
}

static constexpr KSDATAFORMAT_WAVEFORMATEXTENSIBLE PcmFormat(USHORT channels, ULONG rate, USHORT bits)
{
    USHORT frame = channels * bits / 8;
    return {
        {sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE), 0, frame, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
         STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM), STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)},
        {{WAVE_FORMAT_EXTENSIBLE, channels, rate, rate * frame, frame, bits, 22},
         {bits}, (DWORD)(channels == 1 ? KSAUDIO_SPEAKER_MONO : KSAUDIO_SPEAKER_STEREO), STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM)}
    };
}

static constexpr KSDATAFORMAT_WAVEFORMATEXTENSIBLE Formats[] = {
    PcmFormat(2, SIA_PCM_RATE, 24), PcmFormat(2, SIA_PCM_RATE, 16), PcmFormat(1, 16000, 16)
};

static const KSDATAFORMAT_WAVEFORMATEXTENSIBLE &RouteFormat(ULONG route)
{
    return Formats[route == 3 ? 2 : route != 0];
}

static constexpr KSDATARANGE_AUDIO PcmRange(const KSDATAFORMAT_WAVEFORMATEXTENSIBLE &format)
{
    auto data = format.DataFormat;
    data.FormatSize = sizeof(KSDATARANGE_AUDIO);
    const auto &pcm = format.WaveFormatExt.Format;
    return {data, pcm.nChannels, pcm.wBitsPerSample, pcm.wBitsPerSample, pcm.nSamplesPerSec, pcm.nSamplesPerSec};
}
static KSDATARANGE_AUDIO Ranges[] = {PcmRange(Formats[0]), PcmRange(Formats[1]), PcmRange(Formats[2])};
static PKSDATARANGE PcmRanges[] = {&Ranges[0].DataRange, &Ranges[1].DataRange, &Ranges[2].DataRange};
static KSDATARANGE AnalogRange = {
    sizeof(KSDATARANGE), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
    STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG), STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE)
};
static PKSDATARANGE AnalogRanges[] = { &AnalogRange };
static PCPIN_DESCRIPTOR HfpWavePins[2][2];
static PCFILTER_DESCRIPTOR HfpWaveFilters[2];

static NTSTATUS CheckFormat(PKSDATAFORMAT Format, ULONG Route)
{
    if (!Format || Format->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX) ||
        !IsEqualGUIDAligned(Format->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) ||
        !IsEqualGUIDAligned(Format->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ||
        !IsEqualGUIDAligned(Format->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)) return STATUS_NO_MATCH;
    auto Wave = &((PKSDATAFORMAT_WAVEFORMATEX)Format)->WaveFormatEx;
    const auto &expected = RouteFormat(Route).WaveFormatExt;
    const auto &pcm = expected.Format;
    if (Wave->nChannels != pcm.nChannels || Wave->nSamplesPerSec != pcm.nSamplesPerSec ||
        Wave->wBitsPerSample != pcm.wBitsPerSample || Wave->nBlockAlign != pcm.nBlockAlign ||
        Wave->nAvgBytesPerSec != pcm.nAvgBytesPerSec) return STATUS_NO_MATCH;
    if (Wave->wFormatTag == WAVE_FORMAT_PCM) return STATUS_SUCCESS;
    if (Wave->wFormatTag != WAVE_FORMAT_EXTENSIBLE || Wave->cbSize < 22 ||
        Format->FormatSize < sizeof(Formats[0])) return STATUS_NO_MATCH;
    auto Extended = (PWAVEFORMATEXTENSIBLE)Wave;
    return Extended->Samples.wValidBitsPerSample == expected.Samples.wValidBitsPerSample && Extended->dwChannelMask == expected.dwChannelMask &&
        IsEqualGUIDAligned(Extended->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ? STATUS_SUCCESS : STATUS_NO_MATCH;
}

static NTSTATUS VolumeProperty(PPCPROPERTY_REQUEST Request);
static volatile LONG AudioLimits;
extern "C" ULONG SiaVolumeLimits(VOID) { return (ULONG)InterlockedCompareExchange(&AudioLimits,0,0); }
static constexpr ULONG VolumeAccess=KSPROPERTY_TYPE_GET|KSPROPERTY_TYPE_SET|KSPROPERTY_TYPE_BASICSUPPORT;
static PCPROPERTY_ITEM VolumeItems[]={{&KSPROPSETID_Audio,KSPROPERTY_AUDIO_VOLUMELEVEL,VolumeAccess,VolumeProperty}};
static PCPROPERTY_ITEM MuteItems[]={{&KSPROPSETID_Audio,KSPROPERTY_AUDIO_MUTE,VolumeAccess,VolumeProperty}};
DEFINE_PCAUTOMATION_TABLE_PROP(VolumeAutomation,VolumeItems);
DEFINE_PCAUTOMATION_TABLE_PROP(MuteAutomation,MuteItems);
static PCNODE_DESCRIPTOR TopologyNodes[]={{0,&VolumeAutomation,&KSNODETYPE_VOLUME,nullptr},{0,&MuteAutomation,&KSNODETYPE_MUTE,nullptr}};
static NTSTATUS JackProperty(PPCPROPERTY_REQUEST Request);
static PCPROPERTY_ITEM JackItems[] = {
    { &KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION,
      KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT, JackProperty }
};
DEFINE_PCAUTOMATION_TABLE_PROP(JackAutomation, JackItems);
static PCPIN_DESCRIPTOR WavePins[] = {
    {1, 1, 0, nullptr, {0, nullptr, 0, nullptr, 1, PcmRanges,
        KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_SINK, &KSCATEGORY_AUDIO, nullptr, 0}},
    {0, 0, 0, nullptr, {0, nullptr, 0, nullptr, 1, AnalogRanges,
        KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, nullptr, 0}}
};
static PCNODE_DESCRIPTOR WaveNodes[] = {{0, nullptr, &KSNODETYPE_DAC, nullptr}};
static PCCONNECTION_DESCRIPTOR WaveConnections[] = {
    {PCFILTER_NODE, 0, 0, 1}, {0, 0, PCFILTER_NODE, 1}
};
static PCFILTER_DESCRIPTOR WaveFilter = {
    0, nullptr, sizeof(PCPIN_DESCRIPTOR), 2, WavePins, sizeof(PCNODE_DESCRIPTOR), 1, WaveNodes,
    2, WaveConnections, 0, nullptr
};
static PCPIN_DESCRIPTOR TopologyPins[] = {
    {0, 0, 0, nullptr, {0, nullptr, 0, nullptr, 1, AnalogRanges,
        KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, nullptr, 0}},
    {0, 0, 0, nullptr, {0, nullptr, 0, nullptr, 1, AnalogRanges,
        KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &KSNODETYPE_SPEAKER, nullptr, 0}}
};
static PCCONNECTION_DESCRIPTOR TopologyConnections[]={{PCFILTER_NODE,0,0,1},{0,0,1,1},{1,0,PCFILTER_NODE,1}};
static PCCONNECTION_DESCRIPTOR MicConnections[]={{PCFILTER_NODE,0,0,1},{0,0,PCFILTER_NODE,1}};
static PCFILTER_DESCRIPTOR TopologyFilter = {
    0, &JackAutomation, sizeof(PCPIN_DESCRIPTOR), 2, TopologyPins, sizeof(PCNODE_DESCRIPTOR), 2, TopologyNodes,
    3, TopologyConnections, 0, nullptr
};

static PCPIN_DESCRIPTOR CapturePins[] = {
    {1, 1, 0, nullptr, {0, nullptr, 0, nullptr, 1, &PcmRanges[1],
        KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_SINK, &KSCATEGORY_AUDIO, nullptr, 0}},
    {0, 0, 0, nullptr, {0, nullptr, 0, nullptr, 1, AnalogRanges,
        KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, nullptr, 0}}
};
static PCNODE_DESCRIPTOR CaptureNodes[] = {{0, nullptr, &KSNODETYPE_ADC, nullptr}};
static PCCONNECTION_DESCRIPTOR CaptureConnections[] = {
    {PCFILTER_NODE, 1, 0, 1}, {0, 0, PCFILTER_NODE, 0}
};
static PCFILTER_DESCRIPTOR CaptureFilter = {
    0, nullptr, sizeof(PCPIN_DESCRIPTOR), 2, CapturePins, sizeof(PCNODE_DESCRIPTOR), 1, CaptureNodes,
    2, CaptureConnections, 0, nullptr
};
static PCPIN_DESCRIPTOR MicPins[] = {
    {0, 0, 0, nullptr, {0, nullptr, 0, nullptr, 1, AnalogRanges,
        KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE, &KSNODETYPE_MICROPHONE, nullptr, 0}},
    {0, 0, 0, nullptr, {0, nullptr, 0, nullptr, 1, AnalogRanges,
        KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, nullptr, 0}}
};
static PCFILTER_DESCRIPTOR MicFilter = {
    0, &JackAutomation, sizeof(PCPIN_DESCRIPTOR), 2, MicPins, sizeof(PCNODE_DESCRIPTOR), 1, TopologyNodes,
    2, MicConnections, 0, nullptr
};

class Stream final : public IMiniportWaveRTStreamNotification {
    LONG References = 1;
    PSIA_DEVICE Dev;
    PSIA_PCM Pcm;
    ULONG Route;
    PPORTWAVERTSTREAM Port;
    PMDL Mdl = nullptr;
    KSSTATE State = KSSTATE_STOP;
public:
    Stream(PSIA_DEVICE Device, PPORTWAVERTSTREAM StreamPort, ULONG Input) : Dev(Device), Pcm(&Device->Stream[Input]), Route(Input), Port(StreamPort) { Port->AddRef(); }
    ~Stream() {
        if (Mdl) FreeAudioBuffer(Mdl, Pcm->PcmSize);
        KIRQL Irql;
        KeAcquireSpinLock(&Pcm->NotifyLock, &Irql);
        Pcm->NotifyEvent = nullptr;
        KeReleaseSpinLock(&Pcm->NotifyLock, Irql);
        Port->Release();
        InterlockedExchange(&Pcm->StreamAllocated, 0);
    }
    STDMETHODIMP QueryInterface(REFIID Id, PVOID *Object) override {
        return ::QueryInterface(this, Id, IID_IMiniportWaveRTStreamNotification, IID_IMiniportWaveRTStream, Object);
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&References); }
    STDMETHODIMP_(ULONG) Release() override { auto Count = InterlockedDecrement(&References); if (!Count) delete this; return Count; }
    STDMETHODIMP SetFormat(PKSDATAFORMAT Format) override { return State == KSSTATE_STOP ? CheckFormat(Format, Route) : STATUS_INVALID_DEVICE_STATE; }
    STDMETHODIMP SetState(KSSTATE NewState) override {
        if (NewState > KSSTATE_RUN) return STATUS_INVALID_PARAMETER;
        NTSTATUS Status = STATUS_SUCCESS;
        if (NewState == KSSTATE_RUN) Status = SiaStreamStart(Dev, Route);
        else if (State == KSSTATE_RUN) SiaStreamStop(Dev, Route);
        if (NewState == KSSTATE_STOP) { Pcm->ReadOffset = 0; InterlockedExchange64(&Pcm->PlayedBytes, 0); }
        if (NT_SUCCESS(Status)) State = NewState;
        return Status;
    }
    STDMETHODIMP GetPosition(PKSAUDIO_POSITION Position) override {
        if (!Pcm->PcmSize) return STATUS_INVALID_DEVICE_STATE;
        if (!NT_SUCCESS(Pcm->Status)) return Pcm->Status;
        Position->PlayOffset = (ULONGLONG)InterlockedCompareExchange64(&Pcm->PlayedBytes, 0, 0) % Pcm->PcmSize;
        Position->WriteOffset = (Route & 1) ? Position->PlayOffset : Pcm->ReadOffset;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP AllocateAudioBuffer(ULONG Requested, PMDL *Buffer, ULONG *Actual, ULONG *Offset, MEMORY_CACHING_TYPE *Cache) override {
        return AllocateBufferWithNotification(0, Requested, Buffer, Actual, Offset, Cache);
    }
    STDMETHODIMP AllocateBufferWithNotification(ULONG Count, ULONG Requested, PMDL *Buffer,
        ULONG *Actual, ULONG *Offset, MEMORY_CACHING_TYPE *Cache) override {
        if (Mdl || !Requested || Count > 2 || Requested > 1024 * 1024) return STATUS_INVALID_PARAMETER;
        ULONG Unit = SiaPeriodBytes(Route) * 2;
        ULONG Size = ((Requested + Unit - 1) / Unit) * Unit;
        if (Size <= 2 * Unit) Size = 3 * Unit;
        PHYSICAL_ADDRESS Highest;
        Highest.QuadPart = MAXLONGLONG;
        Mdl = Port->AllocatePagesForMdl(Highest, Size);
        if (!Mdl) return STATUS_INSUFFICIENT_RESOURCES;
        Pcm->Pcm = (PUCHAR)Port->MapAllocatedPages(Mdl, MmCached);
        if (!Pcm->Pcm) { Port->FreePagesFromMdl(Mdl); Mdl = nullptr; return STATUS_INSUFFICIENT_RESOURCES; }
        RtlZeroMemory(Pcm->Pcm, Size);
        Pcm->PcmSize = Size;
        Pcm->NotifyBytes = Count ? Size / Count : 0;
        *Buffer = Mdl;
        *Actual = Size;
        *Offset = 0;
        *Cache = MmCached;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(VOID) FreeAudioBuffer(PMDL Buffer, ULONG Size) override {
        UNREFERENCED_PARAMETER(Size);
        if (!Buffer || Buffer != Mdl) return;
        SiaStreamStop(Dev, Route);
        Port->UnmapAllocatedPages(Pcm->Pcm, Mdl);
        Port->FreePagesFromMdl(Mdl);
        Pcm->Pcm = nullptr;
        Pcm->PcmSize = 0;
        Mdl = nullptr;
    }
    STDMETHODIMP_(VOID) FreeBufferWithNotification(PMDL Buffer, ULONG Size) override { FreeAudioBuffer(Buffer, Size); }
    STDMETHODIMP_(VOID) GetHWLatency(PKSRTAUDIO_HWLATENCY Latency) override {
        RtlZeroMemory(Latency, sizeof(*Latency));
        Latency->FifoSize = (Route & 1) ? 0 : 2 * SiaPeriodBytes(Route);
    }
    STDMETHODIMP GetPositionRegister(PKSRTAUDIO_HWREGISTER Register) override { UNREFERENCED_PARAMETER(Register); return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP GetClockRegister(PKSRTAUDIO_HWREGISTER Register) override { UNREFERENCED_PARAMETER(Register); return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP RegisterNotificationEvent(PKEVENT Event) override {
        KIRQL Irql;
        KeAcquireSpinLock(&Pcm->NotifyLock, &Irql);
        NTSTATUS Status = Pcm->NotifyEvent && Pcm->NotifyEvent != Event ? STATUS_INSUFFICIENT_RESOURCES : STATUS_SUCCESS;
        if (NT_SUCCESS(Status)) Pcm->NotifyEvent = Event;
        KeReleaseSpinLock(&Pcm->NotifyLock, Irql);
        return Status;
    }
    STDMETHODIMP UnregisterNotificationEvent(PKEVENT Event) override {
        KIRQL Irql;
        KeAcquireSpinLock(&Pcm->NotifyLock, &Irql);
        if (Pcm->NotifyEvent == Event) Pcm->NotifyEvent = nullptr;
        KeReleaseSpinLock(&Pcm->NotifyLock, Irql);
        return STATUS_SUCCESS;
    }
};

class Wave final : public IMiniportWaveRT {
    LONG References = 1;
    PSIA_DEVICE Dev;
    ULONG Route;
public:
    Wave(PSIA_DEVICE Device, ULONG Input) : Dev(Device), Route(Input) {}
    STDMETHODIMP QueryInterface(REFIID Id, PVOID *Object) override {
        return ::QueryInterface(this, Id, IID_IMiniportWaveRT, IID_IMiniport, Object);
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&References); }
    STDMETHODIMP_(ULONG) Release() override { auto Count = InterlockedDecrement(&References); if (!Count) delete this; return Count; }
    STDMETHODIMP Init(PUNKNOWN Adapter, PRESOURCELIST Resources, PPORTWAVERT Port) override {
        UNREFERENCED_PARAMETER(Adapter); UNREFERENCED_PARAMETER(Resources); UNREFERENCED_PARAMETER(Port); return STATUS_SUCCESS;
    }
    STDMETHODIMP GetDescription(PPCFILTER_DESCRIPTOR *Description) override { *Description = Route >= 2 ? &HfpWaveFilters[Route & 1] : Route ? &CaptureFilter : &WaveFilter; return STATUS_SUCCESS; }
    STDMETHODIMP DataRangeIntersection(ULONG Pin, PKSDATARANGE Range, PKSDATARANGE Match,
        ULONG Size, PVOID Result, PULONG Length) override {
        UNREFERENCED_PARAMETER(Match);
        if (Pin != 0 || Range->FormatSize < sizeof(KSDATARANGE_AUDIO)) return STATUS_NO_MATCH;
        auto Audio = (PKSDATARANGE_AUDIO)Range;
        const auto &format = RouteFormat(Route);
        const auto &pcm = format.WaveFormatExt.Format;
        if (Audio->MaximumChannels < pcm.nChannels || Audio->MinimumBitsPerSample > pcm.wBitsPerSample || Audio->MaximumBitsPerSample < pcm.wBitsPerSample ||
            Audio->MinimumSampleFrequency > pcm.nSamplesPerSec || Audio->MaximumSampleFrequency < pcm.nSamplesPerSec) return STATUS_NO_MATCH;
        *Length = sizeof(format);
        if (!Size) return STATUS_BUFFER_OVERFLOW;
        if (Size < sizeof(format)) return STATUS_BUFFER_TOO_SMALL;
        RtlCopyMemory(Result, &format, sizeof(format)); return STATUS_SUCCESS;
    }
    STDMETHODIMP NewStream(PMINIPORTWAVERTSTREAM *Result, PPORTWAVERTSTREAM Port,
        ULONG Pin, BOOLEAN Input, PKSDATAFORMAT Format) override {
        *Result = nullptr;
        if (Pin || Input != (Route & 1) || !NT_SUCCESS(CheckFormat(Format, Route))) return STATUS_INVALID_PARAMETER;
        if (InterlockedCompareExchange(&Dev->Stream[Route].StreamAllocated, 1, 0)) return STATUS_DEVICE_BUSY;
        auto Created = new Stream(Dev, Port, Route);
        if (!Created) { InterlockedExchange(&Dev->Stream[Route].StreamAllocated, 0); return STATUS_INSUFFICIENT_RESOURCES; }
        *Result = Created;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP GetDeviceDescription(PDEVICE_DESCRIPTION Description) override {
        RtlZeroMemory(Description, sizeof(*Description));
        Description->Version = DEVICE_DESCRIPTION_VERSION;
        Description->Master = TRUE;
        Description->ScatterGather = TRUE;
        Description->Dma64BitAddresses = TRUE;
        Description->InterfaceType = Internal;
        Description->MaximumLength = 1024 * 1024;
        return STATUS_SUCCESS;
    }
};

class Topology final : public IMiniportTopology {
    LONG References = 1;
public:
    BOOLEAN Capture;
    GUID Category{}, Container{};
    PCFILTER_DESCRIPTOR HfpFilter{};
    PCPIN_DESCRIPTOR HfpPins[2]{};
    PSIA_DEVICE Dev;
    explicit Topology(PSIA_DEVICE Device,BOOLEAN Input) : Capture(Input),Dev(Device) {}
    STDMETHODIMP QueryInterface(REFIID Id, PVOID *Object) override {
        return ::QueryInterface(this, Id, IID_IMiniportTopology, IID_IMiniport, Object);
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&References); }
    STDMETHODIMP_(ULONG) Release() override { auto Count = InterlockedDecrement(&References); if (!Count) delete this; return Count; }
    STDMETHODIMP Init(PUNKNOWN Adapter, PRESOURCELIST Resources, PPORTTOPOLOGY Port) override {
        UNREFERENCED_PARAMETER(Adapter); UNREFERENCED_PARAMETER(Resources); UNREFERENCED_PARAMETER(Port); return STATUS_SUCCESS;
    }
    STDMETHODIMP GetDescription(PPCFILTER_DESCRIPTOR *Description) override { *Description = HfpFilter.Pins ? &HfpFilter : Capture ? &MicFilter : &TopologyFilter; return STATUS_SUCCESS; }
    STDMETHODIMP DataRangeIntersection(ULONG Pin, PKSDATARANGE Range, PKSDATARANGE Match,
        ULONG Size, PVOID Result, PULONG Length) override {
        UNREFERENCED_PARAMETER(Pin); UNREFERENCED_PARAMETER(Range); UNREFERENCED_PARAMETER(Match);
        UNREFERENCED_PARAMETER(Size); UNREFERENCED_PARAMETER(Result); UNREFERENCED_PARAMETER(Length); return STATUS_NOT_IMPLEMENTED;
    }
};

static NTSTATUS JackProperty(PPCPROPERTY_REQUEST Request)
{
    auto top = static_cast<Topology*>(Request->MajorTarget);
    ULONG Pin = top->Capture ? 0 : 1;
    bool hfp = top->HfpFilter.Pins != nullptr;
    if (Request->InstanceSize < sizeof(ULONG) || *(ULONG *)Request->Instance != Pin) return STATUS_INVALID_PARAMETER;
    if (Request->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Request->ValueSize < sizeof(ULONG)) return STATUS_BUFFER_TOO_SMALL;
        *(ULONG *)Request->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
        Request->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    if (hfp && Request->PropertyItem->Id != KSPROPERTY_JACK_DESCRIPTION) {
        if (!Request->ValueSize) { Request->ValueSize = sizeof(GUID); return STATUS_BUFFER_OVERFLOW; }
        if (Request->ValueSize < sizeof(GUID)) return STATUS_BUFFER_TOO_SMALL;
        *(GUID*)Request->Value = top->Container;
        Request->ValueSize = sizeof(GUID);
        return STATUS_SUCCESS;
    }
    ULONG Size = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    if (!Request->ValueSize) { Request->ValueSize = Size; return STATUS_BUFFER_OVERFLOW; }
    if (Request->ValueSize < Size) return STATUS_BUFFER_TOO_SMALL;
    auto Multiple = (PKSMULTIPLE_ITEM)Request->Value;
    Multiple->Size = Size;
    Multiple->Count = 1;
    auto Jack = (PKSJACK_DESCRIPTION)(Multiple + 1);
    RtlZeroMemory(Jack, sizeof(*Jack));
    Jack->ChannelMapping = hfp && Pin == 0 ? KSAUDIO_SPEAKER_MONO : KSAUDIO_SPEAKER_STEREO;
    Jack->ConnectionType = hfp ? eConnTypeOtherDigital : eConnTypeUnknown;
    Jack->GeoLocation = eGeoLocNotApplicable;
    Jack->GenLocation = hfp ? eGenLocSeparate : eGenLocInternal;
    Jack->PortConnection = hfp ? ePortConnUnknown : ePortConnIntegratedDevice;
    Jack->IsConnected = TRUE;
    Request->ValueSize = Size;
    return STATUS_SUCCESS;
}

static NTSTATUS VolumeProperty(PPCPROPERTY_REQUEST Request)
{
    auto Top=static_cast<Topology*>(Request->MajorTarget);
    BOOLEAN Capture=Top->Capture;
    BOOLEAN Mute=Request->PropertyItem->Id==KSPROPERTY_AUDIO_MUTE;
    LONG Minimum=Capture?SIA_MIC_VOLUME_STEP:SIA_VOLUME_MIN,Maximum=Capture?SIA_MIC_VOLUME_MAX:0,Step=Capture?SIA_MIC_VOLUME_STEP:SIA_VOLUME_STEP;
    ULONG Channels=Capture?1:2,Access=VolumeAccess,Full=sizeof(KSPROPERTY_DESCRIPTION)+sizeof(KSPROPERTY_MEMBERSHEADER)+Channels*sizeof(KSPROPERTY_STEPPING_LONG);
    if(Request->Verb&KSPROPERTY_TYPE_BASICSUPPORT) {
        if(Request->ValueSize<sizeof(ULONG))return STATUS_BUFFER_TOO_SMALL;
        if(Request->ValueSize<sizeof(KSPROPERTY_DESCRIPTION)){*(ULONG*)Request->Value=Access;Request->ValueSize=sizeof(ULONG);return STATUS_SUCCESS;}
        auto Desc=(PKSPROPERTY_DESCRIPTION)Request->Value;RtlZeroMemory(Desc,sizeof(*Desc));
        Desc->AccessFlags=Access;Desc->DescriptionSize=Full;Desc->PropTypeSet.Set=KSPROPTYPESETID_General;Desc->PropTypeSet.Id=Mute?VT_BOOL:VT_I4;Desc->MembersListCount=1;
        if(Request->ValueSize>=Full) {
            auto Members=(PKSPROPERTY_MEMBERSHEADER)(Desc+1);*Members={KSPROPERTY_MEMBER_STEPPEDRANGES,sizeof(KSPROPERTY_STEPPING_LONG),Channels,Capture?0u:KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL};
            auto Range=(PKSPROPERTY_STEPPING_LONG)(Members+1);
            for(ULONG i=0;i<Channels;i++){Range[i].SteppingDelta=Mute?1:Step;Range[i].Reserved=0;Range[i].Bounds.SignedMinimum=Mute?0:Minimum;Range[i].Bounds.SignedMaximum=Mute?1:Maximum;}
            Request->ValueSize=Full;
        }else Request->ValueSize=sizeof(*Desc);
        return STATUS_SUCCESS;
    }
    if(Request->InstanceSize<sizeof(ULONG))return STATUS_INVALID_PARAMETER;
    ULONG Channel=*(ULONG*)Request->Instance;if(Channel>=Channels && Channel!=ULONG(-1))return STATUS_INVALID_PARAMETER;
    if(!Request->ValueSize){Request->ValueSize=sizeof(LONG);return STATUS_BUFFER_OVERFLOW;}
    if(Request->ValueSize<sizeof(LONG))return STATUS_BUFFER_TOO_SMALL;
    auto Dev=Top->Dev;auto Value=(LONG*)Request->Value;auto Levels=Capture?&Dev->MicVolume:(Mute?Dev->Muted:Dev->Volume);
    if(Request->Verb&KSPROPERTY_TYPE_GET)*Value=InterlockedCompareExchange(&Levels[Channel==ULONG(-1)?0:Channel],0,0);
    else if(Request->Verb&KSPROPERTY_TYPE_SET) {
        LONG Level=Mute?!!*Value:*Value;
        if(!Mute && (Level<Minimum || Level>Maximum))return STATUS_INVALID_PARAMETER;
        if(!Mute)Level=Capture?((Level+Step/2)/Step)*Step:-((-Level+Step/2)/Step)*Step;
        LONG Gain=Mute||Capture?0:SiaGain(Level);
        for(ULONG i=0;i<Channels;i++)if(Channel==i || Channel==ULONG(-1)) {
            if(!Mute && !Capture)InterlockedExchange(&Dev->Gain[i],Gain);
            LONG previous=InterlockedExchange(&Levels[i],Level);
            if(Capture && previous!=Level)KeSetEvent(&Dev->WorkEvent,IO_NO_INCREMENT,FALSE);
        }
        if(!Mute && !Capture) {
            LONG Master=max(InterlockedCompareExchange(&Dev->Volume[0],0,0),InterlockedCompareExchange(&Dev->Volume[1],0,0));
            InterlockedExchange(&AudioLimits,QH_VOLUME_READY|(Master==0?QH_VOLUME_MAX:0)|(Master==SIA_VOLUME_MIN?QH_VOLUME_MIN:0));
        }
    }else return STATUS_INVALID_DEVICE_REQUEST;
    Request->ValueSize=sizeof(LONG);return STATUS_SUCCESS;
}

struct Extension { UCHAR PortData[PORT_CLASS_DEVICE_EXTENSION_SIZE]; SIA_DEVICE Dev; };
static PSIA_DEVICE DeviceContext(PDEVICE_OBJECT Device) { return &((Extension *)Device->DeviceExtension)->Dev; }

static NTSTATUS Install(PDEVICE_OBJECT Device, PIRP Irp, PRESOURCELIST Resources,
    REFGUID Class, PWSTR Name, PUNKNOWN Miniport, PPORT *Port)
{
    NTSTATUS Status = PcNewPort(Port, Class);
    if (NT_SUCCESS(Status)) Status = (*Port)->Init(Device, Irp, Miniport, nullptr, Resources);
    if (NT_SUCCESS(Status)) Status = PcRegisterSubdevice(Device, Name, *Port);
    Miniport->Release();
    return Status;
}

#include "hfp.inc"

static NTSTATUS StartDevice(PDEVICE_OBJECT Device, PIRP Irp, PRESOURCELIST Resources)
{
    auto Memory = Resources->NumberOfEntriesOfType(CmResourceTypeMemory) ?
        Resources->FindTranslatedEntry(CmResourceTypeMemory, 0) : nullptr;
    if (!Memory) return STATUS_DEVICE_CONFIGURATION_ERROR;
    auto Dev = DeviceContext(Device);
    auto Irq=Resources->NumberOfEntriesOfType(CmResourceTypeInterrupt)?
        Resources->FindTranslatedEntry(CmResourceTypeInterrupt,0):nullptr;
    NTSTATUS Status = SiaHardwareStart(Dev,Device,Memory,Irq);
    if (!NT_SUCCESS(Status)) { SiaHardwareStop(Dev); return Status; }
    InterlockedExchange(&AudioLimits,QH_VOLUME_READY|QH_VOLUME_MAX);
    for (ULONG Index = 0; Index < 2 && NT_SUCCESS(Status); Index++) {
        auto Top = new Topology(Dev,(BOOLEAN)Index);
        auto Audio = new Wave(Dev, Index);
        if (!Top || !Audio) { if (Top) Top->Release(); if (Audio) Audio->Release(); Status = STATUS_INSUFFICIENT_RESOURCES; break; }
        PPORT TopPort = nullptr, WavePort = nullptr;
        Status = Install(Device, Irp, Resources, CLSID_PortTopology, Index ? L"TopologyMic" : L"Topology", Top, &TopPort);
        if (NT_SUCCESS(Status)) Status = Install(Device, Irp, Resources, CLSID_PortWaveRT, Index ? L"WaveMic" : L"Wave", Audio, &WavePort);
        else Audio->Release();
        if (NT_SUCCESS(Status)) Status = Index ? PcRegisterPhysicalConnection(Device, TopPort, 1, WavePort, 1) :
            PcRegisterPhysicalConnection(Device, WavePort, 1, TopPort, 0);
        if (TopPort) TopPort->Release();
        if (WavePort) WavePort->Release();
    }
    if (NT_SUCCESS(Status) && Resources->NumberOfEntriesOfType(CmResourceTypeMemory) > 1 &&
        Resources->NumberOfEntriesOfType(CmResourceTypeInterrupt) > 1) {
        auto bus = Resources->FindTranslatedEntry(CmResourceTypeMemory,1);
        auto irq = Resources->FindTranslatedEntry(CmResourceTypeInterrupt,1);
        if (bus && irq && bus->u.Memory.Start.QuadPart == 0x06ca0000 && bus->u.Memory.Length >= 0x7000 &&
            !(irq->Flags & CM_RESOURCE_INTERRUPT_LATCHED)) {
            Dev->BtBus = (PUCHAR)MmMapIoSpaceEx(bus->u.Memory.Start,0x7000,PAGE_READWRITE | PAGE_NOCACHE);
            if (Dev->BtBus) { Dev->BtIrq = *irq; Status = HfpStart(Device,Dev); }
        }
    }
    if (!NT_SUCCESS(Status)) SiaHardwareStop(Dev);
    return Status;
}

static NTSTATUS AddDevice(PDRIVER_OBJECT Driver, PDEVICE_OBJECT Device)
{
    return PcAddAdapterDevice(Driver, Device, StartDevice, 8, sizeof(Extension));
}

static NTSTATUS DispatchPnp(PDEVICE_OBJECT Device, PIRP Irp)
{
    auto Stack = IoGetCurrentIrpStackLocation(Irp);
    if (Stack->MinorFunction == IRP_MN_REMOVE_DEVICE) QchRemove();
    if (Stack->MinorFunction == IRP_MN_STOP_DEVICE || Stack->MinorFunction == IRP_MN_REMOVE_DEVICE ||
        Stack->MinorFunction == IRP_MN_SURPRISE_REMOVAL) { InterlockedExchange(&AudioLimits,0);SiaHardwareStop(DeviceContext(Device)); }
    return PcDispatchIrp(Device, Irp);
}

extern "C" DRIVER_INITIALIZE DriverEntry;
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    InitHfpFilters();
    SiaVoiceInit(Driver);
    QcomRpcInit();
    NTSTATUS Status = PcInitializeAdapterDriver(Driver, RegistryPath, AddDevice);
    if (NT_SUCCESS(Status)) Driver->MajorFunction[IRP_MJ_PNP] = DispatchPnp;
    if (NT_SUCCESS(Status)) Status=QchInit(Driver,RegistryPath);
    return Status;
}
