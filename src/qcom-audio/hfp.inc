struct HfpAdapter {
    PSIA_DEVICE Dev;
    PDEVICE_OBJECT Device;
    KMUTEX Lock;
    PFILE_OBJECT File, StreamingFile;
    KEVENT Changed;
    HANDLE Thread;
    PVOID Notification;
    volatile LONG Stop;
    PPORT Wave[2], Top[2];
    BOOLEAN Linked[2];
};

static NTSTATUS HfpIo(PFILE_OBJECT file, ULONG code, PVOID input = nullptr, ULONG inSize = 0,
                      PVOID output = nullptr, ULONG outSize = 0, ULONG_PTR *bytes = nullptr)
{
    KEVENT event;
    IO_STATUS_BLOCK result{};
    KeInitializeEvent(&event, NotificationEvent, FALSE);
    auto target = IoGetRelatedDeviceObject(file);
    auto irp = IoBuildDeviceIoControlRequest(code,target,input,inSize,output,outSize,FALSE,&event,&result);
    if (!irp) return STATUS_INSUFFICIENT_RESOURCES;
    IoGetNextIrpStackLocation(irp)->FileObject = file;
    NTSTATUS status = IoCallDriver(target,irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event,Executive,KernelMode,FALSE,nullptr);
        status = result.Status;
    }
    if (bytes) *bytes = result.Information;
    return status;
}

extern "C" NTSTATUS SiaHfpOpen(PSIA_DEVICE dev)
{
    auto h = (HfpAdapter*)dev->Hfp;
    if (!h) return STATUS_DEVICE_NOT_CONNECTED;
    KeWaitForSingleObject(&h->Lock,Executive,KernelMode,FALSE,nullptr);
    auto file = h->File;
    if (file) ObReferenceObject(file);
    KeReleaseMutex(&h->Lock,FALSE);
    if (!file) return STATUS_DEVICE_NOT_CONNECTED;
    NTSTATUS status = HfpIo(file, IOCTL_BTHHFP_STREAM_OPEN);
    if (NT_SUCCESS(status)) {
        HFP_BYPASS_CODEC_ID_VERSION version = REQ_HFP_BYPASS_CODEC_ID_V1;
        HFP_BYPASS_CODEC_ID_V1 codec{};
        status = HfpIo(file, IOCTL_BTHHFP_DEVICE_GET_CODEC_ID, &version,sizeof(version),&codec,sizeof(codec));
        if (NT_SUCCESS(status) && codec.CodecId != 1) status = STATUS_NOT_SUPPORTED;
        if (NT_SUCCESS(status)) { h->StreamingFile = file; return status; }
        HfpIo(file, IOCTL_BTHHFP_STREAM_CLOSE);
    }
    ObDereferenceObject(file);
    return status;
}

extern "C" VOID SiaHfpClose(PSIA_DEVICE dev)
{
    auto h = (HfpAdapter*)dev->Hfp;
    if (h && h->StreamingFile) {
        HfpIo(h->StreamingFile, IOCTL_BTHHFP_STREAM_CLOSE);
        ObDereferenceObject(h->StreamingFile);
        h->StreamingFile = nullptr;
    }
}

static PCPROPERTY_ITEM HfpJackItems[] = {
    {&KSPROPSETID_Jack,KSPROPERTY_JACK_DESCRIPTION,KSPROPERTY_TYPE_GET|KSPROPERTY_TYPE_BASICSUPPORT,JackProperty},
    {&KSPROPSETID_Jack,KSPROPERTY_JACK_CONTAINERID,KSPROPERTY_TYPE_GET|KSPROPERTY_TYPE_BASICSUPPORT,JackProperty}
};
DEFINE_PCAUTOMATION_TABLE_PROP(HfpJackAutomation,HfpJackItems);

static void InitHfpFilters()
{
    for (ULONG i = 0; i < 2; i++) {
        HfpWaveFilters[i] = i ? CaptureFilter : WaveFilter;
        RtlCopyMemory(HfpWavePins[i], HfpWaveFilters[i].Pins, sizeof(HfpWavePins[i]));
        HfpWavePins[i][0].KsPinDescriptor.DataRanges = &PcmRanges[i + 1];
        HfpWaveFilters[i].Pins = HfpWavePins[i];
    }
}

static void HfpUnregister(PDEVICE_OBJECT device, PPORT &port)
{
    if (!port) return;
    PUNREGISTERSUBDEVICE sub;
    if (NT_SUCCESS(port->QueryInterface(IID_IUnregisterSubdevice,(PVOID*)&sub))) {
        sub->UnregisterSubdevice(device,port);
        sub->Release();
    }
    port->Release();
    port = nullptr;
}

static void HfpRemove(HfpAdapter *h)
{
    KeWaitForSingleObject(&h->Lock,Executive,KernelMode,FALSE,nullptr);
    h->File = nullptr;
    KeReleaseMutex(&h->Lock,FALSE);
    InterlockedAnd(&h->Dev->Running, ~12L);
    KeSetEvent(&h->Dev->WorkEvent,IO_NO_INCREMENT,FALSE);
    for (ULONG i = 0; i < 2; i++) {
        if (h->Linked[i]) {
            PUNREGISTERPHYSICALCONNECTION link;
            if (NT_SUCCESS(h->Top[i]->QueryInterface(IID_IUnregisterPhysicalConnection,(PVOID*)&link))) {
                link->UnregisterPhysicalConnection(h->Device,i?h->Top[i]:h->Wave[i],1,i?h->Wave[i]:h->Top[i],i?1:0);
                link->Release();
            }
            h->Linked[i] = FALSE;
        }
        HfpUnregister(h->Device,h->Wave[i]);
        HfpUnregister(h->Device,h->Top[i]);
    }
}

static NTSTATUS HfpPublish(HfpAdapter *h, PFILE_OBJECT file, PBTHHFP_DESCRIPTOR2 desc)
{
    static const PCWSTR topNames[] = {L"HfpSpeaker",L"HfpMic"};
    static const PCWSTR waveNames[] = {L"HfpWave",L"HfpWaveMic"};
    static PCCONNECTION_DESCRIPTOR render = {PCFILTER_NODE,0,PCFILTER_NODE,1};
    KeWaitForSingleObject(&h->Lock,Executive,KernelMode,FALSE,nullptr);
    h->File = file;
    KeReleaseMutex(&h->Lock,FALSE);
    for (ULONG i = 0; i < 2; i++) {
        UNICODE_STRING ref, symbolic;
        RtlInitUnicodeString(&ref, topNames[i]);
        NTSTATUS status = IoRegisterDeviceInterface(h->Dev->Pdo,&KSCATEGORY_AUDIO,&ref,&symbolic);
        if (!NT_SUCCESS(status)) return status;
        status = IoSetDeviceInterfacePropertyData(&symbolic,&DEVPKEY_DeviceInterface_FriendlyName,0,0,
            DEVPROP_TYPE_STRING,desc->FriendlyName.Length + sizeof(WCHAR),desc->FriendlyName.Buffer);
        RtlFreeUnicodeString(&symbolic);
        if (!NT_SUCCESS(status)) return status;
        auto top = new Topology(h->Dev, (BOOLEAN)i);
        if (!top) return STATUS_INSUFFICIENT_RESOURCES;
        top->HfpFilter = i ? MicFilter : TopologyFilter;
        top->Category = i ? desc->InputPinCategory : desc->OutputPinCategory;
        top->Container = desc->ContainerId;
        RtlCopyMemory(top->HfpPins,top->HfpFilter.Pins,sizeof(top->HfpPins));
        top->HfpPins[i?0:1].KsPinDescriptor.Category = &top->Category;
        top->HfpFilter.Pins = top->HfpPins;
        top->HfpFilter.AutomationTable = &HfpJackAutomation;
        top->HfpFilter.NodeCount = 0;
        top->HfpFilter.Nodes = nullptr;
        top->HfpFilter.Connections = &render;
        top->HfpFilter.ConnectionCount = 1;
        status = Install(h->Device,nullptr,nullptr,CLSID_PortTopology,(PWSTR)topNames[i],top,&h->Top[i]);
        if (!NT_SUCCESS(status)) return status;
        auto wave = new Wave(h->Dev, i+2);
        if (!wave) return STATUS_INSUFFICIENT_RESOURCES;
        status = Install(h->Device,nullptr,nullptr,CLSID_PortWaveRT,(PWSTR)waveNames[i],wave,&h->Wave[i]);
        if (!NT_SUCCESS(status)) return status;
        status = PcRegisterPhysicalConnection(h->Device,i?h->Top[i]:h->Wave[i],1,i?h->Wave[i]:h->Top[i],i?1:0);
        if (!NT_SUCCESS(status)) return status;
        h->Linked[i] = TRUE;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS HfpComplete(PDEVICE_OBJECT, PIRP, PVOID context)
{
    KeSetEvent((PKEVENT)context,IO_NO_INCREMENT,FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS HfpWait(HfpAdapter *h,PFILE_OBJECT file,BOOL *connected)
{
    auto target = IoGetRelatedDeviceObject(file);
    auto irp = IoAllocateIrp(target->StackSize,FALSE);
    if (!irp) return STATUS_INSUFFICIENT_RESOURCES;
    BOOL immediate = FALSE;
    KEVENT done;
    KeInitializeEvent(&done,NotificationEvent,FALSE);
    irp->RequestorMode = KernelMode;
    irp->UserBuffer = connected;
    auto stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    stack->FileObject = file;
    auto &params = stack->Parameters.DeviceIoControl;
    params.IoControlCode = IOCTL_BTHHFP_DEVICE_GET_CONNECTION_STATUS_UPDATE;
    params.Type3InputBuffer = &immediate;
    params.InputBufferLength = params.OutputBufferLength = sizeof(BOOL);
    IoSetCompletionRoutine(irp,HfpComplete,&done,TRUE,TRUE,TRUE);
    IoCallDriver(target,irp);
    PVOID events[] = {&h->Changed,&done};
    NTSTATUS wait = KeWaitForMultipleObjects(2,events,WaitAny,Executive,KernelMode,FALSE,nullptr,nullptr);
    if (wait == STATUS_WAIT_0) {
        IoCancelIrp(irp);
        KeWaitForSingleObject(&done,Executive,KernelMode,FALSE,nullptr);
    }
    NTSTATUS status = wait == STATUS_WAIT_0 ? STATUS_CANCELLED : irp->IoStatus.Status;
    IoFreeIrp(irp);
    return status;
}

static VOID HfpWorker(PVOID context)
{
    auto h = (HfpAdapter*)context;
    for (;;) {
        KeClearEvent(&h->Changed);
        if (h->Stop) break;
        PWSTR links = nullptr;
        NTSTATUS status = IoGetDeviceInterfaces(&GUID_DEVINTERFACE_BLUETOOTH_HFP_SCO_HCIBYPASS,nullptr,0,&links);
        PFILE_OBJECT file = nullptr;
        if (NT_SUCCESS(status) && *links) {
            UNICODE_STRING name;
            PDEVICE_OBJECT target;
            RtlInitUnicodeString(&name, links);
            IoGetDeviceObjectPointer(&name,STANDARD_RIGHTS_ALL,&file,&target);
        }
        if (links) ExFreePool(links);
        if (file) {
            ULONG_PTR size = 0;
            status = HfpIo(file,IOCTL_BTHHFP_DEVICE_GET_DESCRIPTOR2,nullptr,0,nullptr,0,&size);
            auto desc = status == STATUS_BUFFER_TOO_SMALL && size >= sizeof(BTHHFP_DESCRIPTOR2) && size <= 65536 ?
                (PBTHHFP_DESCRIPTOR2)ExAllocatePool2(POOL_FLAG_NON_PAGED,size,'pfHS') : nullptr;
            if (desc) {
                status = HfpIo(file,IOCTL_BTHHFP_DEVICE_GET_DESCRIPTOR2,nullptr,0,desc,(ULONG)size);
                auto name = (ULONG_PTR)desc->FriendlyName.Buffer, base = (ULONG_PTR)desc;
                if (name < base || name - base > size || desc->FriendlyName.Length + sizeof(WCHAR) > size - (name-base))
                    status = STATUS_INVALID_PARAMETER;
                BOOL connected = FALSE, immediate = TRUE;
                if (NT_SUCCESS(status)) {
                    status = HfpIo(file,IOCTL_BTHHFP_DEVICE_GET_CONNECTION_STATUS_UPDATE,&immediate,sizeof(immediate),&connected,sizeof(connected));
                    if (NT_SUCCESS(status) && !connected) HfpIo(file,IOCTL_BTHHFP_DEVICE_REQUEST_CONNECT);
                }
                while (NT_SUCCESS(status) && !h->Stop && !KeReadStateEvent(&h->Changed)) {
                    if (connected && !h->File) {
                        status = HfpPublish(h,file,desc);
                        if (!NT_SUCCESS(status)) break;
                    } else if (!connected && h->File) HfpRemove(h);
                    status = HfpWait(h,file,&connected);
                }
                if (h->File) HfpRemove(h);
                ExFreePool(desc);
            }
            ObDereferenceObject(file);
        }
        KeWaitForSingleObject(&h->Changed,Executive,KernelMode,FALSE,nullptr);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS HfpNotify(PVOID, PVOID context)
{
    KeSetEvent(&((HfpAdapter*)context)->Changed,IO_NO_INCREMENT,FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS HfpStart(PDEVICE_OBJECT device,PSIA_DEVICE dev)
{
    auto h = new HfpAdapter{};
    if (!h) return STATUS_INSUFFICIENT_RESOURCES;
    h->Device = device;
    h->Dev = dev;
    KeInitializeMutex(&h->Lock,0);
    KeInitializeEvent(&h->Changed,NotificationEvent,FALSE);
    dev->Hfp = h;
    NTSTATUS status = IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange,0,
        (PVOID)&GUID_DEVINTERFACE_BLUETOOTH_HFP_SCO_HCIBYPASS,device->DriverObject,HfpNotify,h,&h->Notification);
    if (!NT_SUCCESS(status)) return status;
    OBJECT_ATTRIBUTES attr;
    InitializeObjectAttributes(&attr,nullptr,OBJ_KERNEL_HANDLE,nullptr,nullptr);
    return PsCreateSystemThread(&h->Thread,THREAD_ALL_ACCESS,&attr,nullptr,nullptr,HfpWorker,h);
}

extern "C" VOID SiaHfpStop(PSIA_DEVICE dev)
{
    auto h = (HfpAdapter*)dev->Hfp;
    if (!h) return;
    if (h->Notification) IoUnregisterPlugPlayNotificationEx(h->Notification);
    InterlockedExchange(&h->Stop,1);
    KeSetEvent(&h->Changed,IO_NO_INCREMENT,FALSE);
    if (h->Thread) {
        ZwWaitForSingleObject(h->Thread,FALSE,nullptr);
        ZwClose(h->Thread);
    }
    dev->Hfp = nullptr;
    delete h;
}
