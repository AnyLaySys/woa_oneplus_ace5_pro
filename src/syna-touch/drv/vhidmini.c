#include "vhidmini.h"

static NTSTATUS S3910BringUp(PDEVICE_CONTEXT d);
static EVT_WDF_TIMER InitializeTimer,DeadlineTimer;
static EVT_WDF_WORKITEM InputWork;
static EVT_WDF_IO_QUEUE_STATE ReportsReady;
static EVT_WDF_INTERRUPT_ISR TouchInterrupt;
static EVT_WDF_INTERRUPT_ENABLE EnableInterrupt;
static EVT_WDF_INTERRUPT_DISABLE DisableInterrupt;
static VOID ArmDeadline(PDEVICE_CONTEXT d);
static NTSTATUS CreateTouchGuard(WDFDEVICE device);
static EVT_WDF_OBJECT_CONTEXT_CLEANUP TouchGuardCleanup;
static VOID ResetInput(PDEVICE_CONTEXT d);

#define S3910_POINT 0x05,0x0d,0x09,0x22,0xa1,0x02,0x09,0x42,0x25,0x01,0x75,0x01,0x81,0x02,0x09,0x32, \
    0x81,0x02,0x09,0x47,0x81,0x02,0x95,0x05,0x81,0x03,0x75,0x08,0x95,0x01,0x09,0x51, \
    0x25,0x0f,0x81,0x02,0x05,0x01,0x26,0xff,0x7f,0x75,0x10,0x09,0x30,0x81,0x02,0x26,0xff,0x7f, \
    0x09,0x31,0x81,0x02,0xc0
static const UCHAR ReportDescriptor[]={
    0x05,0x0d,0x09,0x04,0xa1,0x01,0x85,S3910_REPORT_ID,0x15,0x00,0x95,0x01,
    S3910_POINT,
    S3910_POINT,S3910_POINT,S3910_POINT,S3910_POINT,S3910_POINT,S3910_POINT,S3910_POINT,S3910_POINT,S3910_POINT,
    0x05,0x0d,0x09,0x54,0x75,0x08,0x25,0x0a,0x81,0x02,0x09,0x55,0xb1,0x02,0xc0,
    0x05,0x01,0x09,0x0d,0xa1,0x01,0x85,S3910_BUTTON_ID,0x09,0x81,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x01,0x81,0x02,0x05,0x0c,0x09,0xe9,0x09,0xea,
    0x95,0x02,0x81,0x02,0x95,0x05,0x81,0x03,0xc0,
    0x05,0x01,0x09,0x06,0xa1,0x01,0x85,S3910_KEYBOARD_ID,
    0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x08,0x81,0x02,
    0x19,0x00,0x29,0x65,0x25,0x65,0x75,0x08,0x95,0x01,0x81,0x00,0xc0,
    0x05,0x01,0x09,0x80,0xa1,0x01,0x85,S3910_WAKE_ID,0x09,0x83,
    0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x01,0x81,0x02,0x75,0x07,0x81,0x03,0xc0,
};
#undef S3910_POINT
static const ULONG MappedSizes[]={0x4000,0x4000,0x4000,0x60000,0x10000,0x20000,0x2000,0x2000};
static const HID_DESCRIPTOR HidDescriptor={9,0x21,0x0100,0,1,{0x22,sizeof(ReportDescriptor)}};
static const HID_DEVICE_ATTRIBUTES Attributes={sizeof(HID_DEVICE_ATTRIBUTES),0xDEED,0xFEED,0x0101};

NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING path) {
    WDF_DRIVER_CONFIG config;
    ExInitializeDriverRuntime(DrvRtPoolNxOptIn);
    WDF_DRIVER_CONFIG_INIT(&config,EvtDeviceAdd);
    return WdfDriverCreate(object,path,WDF_NO_OBJECT_ATTRIBUTES,&config,WDF_NO_HANDLE);
}
NTSTATUS EvtDeviceAdd(WDFDRIVER driver,PWDFDEVICE_INIT init) {
    UNREFERENCED_PARAMETER(driver);
    WDF_PNPPOWER_EVENT_CALLBACKS callbacks;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&callbacks);
    callbacks.EvtDevicePrepareHardware=OnPrepareHardware;
    callbacks.EvtDeviceReleaseHardware=OnReleaseHardware;
    callbacks.EvtDeviceD0Entry=OnD0Entry;callbacks.EvtDeviceD0Exit=OnD0Exit;
    WdfFdoInitSetFilter(init);WdfDeviceInitSetPnpPowerEventCallbacks(init,&callbacks);
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes,DEVICE_CONTEXT);attributes.EvtCleanupCallback=TouchGuardCleanup;
    WDFDEVICE device;
    NTSTATUS status=WdfDeviceCreate(&init,&attributes,&device);
    if(!NT_SUCCESS(status))return status;
    PDEVICE_CONTEXT d=GetDeviceContext(device);d->Device=device;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);attributes.ParentObject=device;
    status=WdfWaitLockCreate(&attributes,&d->InputLock);
    if(!NT_SUCCESS(status))return status;
    WDF_WORKITEM_CONFIG work;WDF_WORKITEM_CONFIG_INIT(&work,InputWork);work.AutomaticSerialization=FALSE;
    status=WdfWorkItemCreate(&work,&attributes,&d->InputWork);
    if(!NT_SUCCESS(status))return status;
    WDF_IO_QUEUE_CONFIG queue;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue,WdfIoQueueDispatchParallel);
    queue.EvtIoInternalDeviceControl=EvtIoDeviceControl;
    status=WdfIoQueueCreate(device,&queue,WDF_NO_OBJECT_ATTRIBUTES,WDF_NO_HANDLE);
    if(!NT_SUCCESS(status))return status;
    WDF_IO_QUEUE_CONFIG_INIT(&queue,WdfIoQueueDispatchManual);
    status=WdfIoQueueCreate(device,&queue,WDF_NO_OBJECT_ATTRIBUTES,&d->Reports);
    if(NT_SUCCESS(status))status=WdfIoQueueReadyNotify(d->Reports,ReportsReady,d);
    if(NT_SUCCESS(status))status=WdfIoTargetCreate(device,WDF_NO_OBJECT_ATTRIBUTES,&d->Control);
    return NT_SUCCESS(status)?CreateTouchGuard(device):status;
}
static NTSTATUS DisplayChanged(LPCGUID setting,PVOID value,ULONG bytes,PVOID context) {
    UNREFERENCED_PARAMETER(setting);
    if(bytes!=sizeof(ULONG))return STATUS_INVALID_PARAMETER;
    PDEVICE_CONTEXT d=context;
    InterlockedExchange(&d->DisplayOff,*(ULONG UNALIGNED *)value==0);
    return STATUS_SUCCESS;
}
NTSTATUS OnPrepareHardware(WDFDEVICE device,WDFCMRESLIST raw,WDFCMRESLIST resources) {
    static const ULONG bases[]={0x00A90000,0x00A14000,0x0F130000,0x00100000,0x16520000,0x81C60000,0x0F1A1000,0x0B220000};
    PDEVICE_CONTEXT d=GetDeviceContext(device);d->MappedCount=0;
    WDF_INTERRUPT_CONFIG irq;WDF_INTERRUPT_CONFIG_INIT(&irq,TouchInterrupt,NULL);
    irq.PassiveHandling=TRUE;irq.AutomaticSerialization=FALSE;
    irq.EvtInterruptEnable=EnableInterrupt;irq.EvtInterruptDisable=DisableInterrupt;
    for(ULONG i=0;i<WdfCmResourceListGetCount(resources);i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(resources,i);
        if(r->Type==CmResourceTypeInterrupt) {
            if(irq.InterruptTranslated)return STATUS_DEVICE_CONFIGURATION_ERROR;
            irq.InterruptTranslated=r;irq.InterruptRaw=WdfCmResourceListGetDescriptor(raw,i);
        }
        if(r->Type!=CmResourceTypeMemory)continue;
        ULONG n=d->MappedCount;
        if(n>=2 || r->u.Memory.Start.QuadPart!=bases[n] ||
            (r->u.Memory.Length!=MappedSizes[n] && !(n==1 && r->u.Memory.Length==0x10000)))return STATUS_DEVICE_CONFIGURATION_ERROR;
        d->MappedBase[n]=MmMapIoSpaceEx(r->u.Memory.Start,MappedSizes[n],PAGE_READWRITE|PAGE_NOCACHE);
        if(!d->MappedBase[n])return STATUS_INSUFFICIENT_RESOURCES;
        d->MappedCount++;
    }
    if(d->MappedCount!=2 || !irq.InterruptTranslated)return STATUS_DEVICE_CONFIGURATION_ERROR;
    for(ULONG n=2;n<RTL_NUMBER_OF(bases);n++) {
        PHYSICAL_ADDRESS address;address.QuadPart=bases[n];
        d->MappedBase[n]=MmMapIoSpaceEx(address,MappedSizes[n],(n==5?PAGE_READONLY:PAGE_READWRITE)|PAGE_NOCACHE);
        if(!d->MappedBase[n])return STATUS_INSUFFICIENT_RESOURCES;
        d->MappedCount++;
    }
    WDFINTERRUPT interrupt;
    NTSTATUS status=WdfInterruptCreate(device,&irq,WDF_NO_OBJECT_ATTRIBUTES,&interrupt);
    static const GUID display={0x6fe69556,0x704a,0x47a0,{0x8f,0x24,0xc2,0x8d,0x93,0x6f,0xda,0x47}};
    return NT_SUCCESS(status)?PoRegisterPowerSettingCallback(WdfDeviceWdmGetDeviceObject(device),
        &display,DisplayChanged,d,&d->DisplayCallback):status;
}
static VOID SetInterrupt(PDEVICE_CONTEXT d,BOOLEAN enabled) {
    if(d->MappedCount<8)return;
    PULONG gpio=(PULONG)((PUCHAR)d->MappedBase[6]+0x1008);
    PUCHAR pdc=d->MappedBase[7];PULONG config=(PULONG)(pdc+0x2c4);
    ULONG value=READ_REGISTER_ULONG(config)&~15u;
    if((READ_REGISTER_ULONG((PULONG)(pdc+0x1000))&0xffffff00)>=0x30200) {
        WRITE_REGISTER_ULONG(config,value|(enabled?8u:0));
    } else {
        WRITE_REGISTER_ULONG(config,value);
        PULONG bank=(PULONG)(pdc+0x1c);
        value=READ_REGISTER_ULONG(bank)&~(1u<<13);
        WRITE_REGISTER_ULONG(bank,value|(enabled?1u<<13:0));
    }
    value=READ_REGISTER_ULONG(gpio)&~(1u<<7);
    WRITE_REGISTER_ULONG(gpio,value|(enabled?1u<<7:0));
}
static NTSTATUS EnableInterrupt(WDFINTERRUPT interrupt,WDFDEVICE device) {
    UNREFERENCED_PARAMETER(interrupt);PDEVICE_CONTEXT d=GetDeviceContext(device);
    WdfWaitLockAcquire(d->InputLock,NULL);d->InterruptEnabled=TRUE;
    SetInterrupt(d,d->Ready && !InterlockedCompareExchange(&d->Stopping,0,0));
    WdfWaitLockRelease(d->InputLock);return STATUS_SUCCESS;
}
static NTSTATUS DisableInterrupt(WDFINTERRUPT interrupt,WDFDEVICE device) {
    UNREFERENCED_PARAMETER(interrupt);PDEVICE_CONTEXT d=GetDeviceContext(device);
    WdfWaitLockAcquire(d->InputLock,NULL);d->InterruptEnabled=FALSE;SetInterrupt(d,FALSE);
    WdfWaitLockRelease(d->InputLock);return STATUS_SUCCESS;
}
static NTSTATUS ReleaseSpi(PDEVICE_CONTEXT d) {
    if(d->Spi) {
        NTSTATUS status=HspDeinit(d->Spi);
        if(!NT_SUCCESS(status))return status;
        ExFreePoolWithTag(d->Spi,'PSh9');d->Spi=NULL;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS Stop(PDEVICE_CONTEXT d) {
    InterlockedExchange(&d->Stopping,1);
    if(d->InitTimer)WdfTimerStop(d->InitTimer,TRUE);
    if(d->DeadlineTimer)WdfTimerStop(d->DeadlineTimer,TRUE);
    WdfWaitLockAcquire(d->InputLock,NULL);SetInterrupt(d,FALSE);ResetInput(d);
    d->Ready=FALSE;NTSTATUS status=ReleaseSpi(d);WdfWaitLockRelease(d->InputLock);
    WdfWorkItemFlush(d->InputWork);return status;
}
NTSTATUS OnReleaseHardware(WDFDEVICE device,WDFCMRESLIST resources) {
    UNREFERENCED_PARAMETER(resources);
    PDEVICE_CONTEXT d=GetDeviceContext(device);
    if(d->DisplayCallback){PoUnregisterPowerSettingCallback(d->DisplayCallback);d->DisplayCallback=NULL;}
    NTSTATUS status=Stop(d);if(!NT_SUCCESS(status))return status;
    for(ULONG i=0;i<d->MappedCount;i++) {
        MmUnmapIoSpace(d->MappedBase[i],MappedSizes[i]);d->MappedBase[i]=NULL;
    }
    d->MappedCount=0;return STATUS_SUCCESS;
}
NTSTATUS OnD0Exit(WDFDEVICE device,WDF_POWER_DEVICE_STATE state) {
    UNREFERENCED_PARAMETER(state);return Stop(GetDeviceContext(device));
}
static NTSTATUS CreateTimer(PDEVICE_CONTEXT d,PFN_WDF_TIMER callback,WDFTIMER *timer) {
    WDF_TIMER_CONFIG config;WDF_TIMER_CONFIG_INIT(&config,callback);config.AutomaticSerialization=FALSE;
    config.UseHighResolutionTimer=callback==DeadlineTimer;
    WDF_OBJECT_ATTRIBUTES attributes;WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject=d->Device;attributes.ExecutionLevel=WdfExecutionLevelPassive;
    return WdfTimerCreate(&config,&attributes,timer);
}
NTSTATUS OnD0Entry(WDFDEVICE device,WDF_POWER_DEVICE_STATE state) {
    UNREFERENCED_PARAMETER(state);PDEVICE_CONTEXT d=GetDeviceContext(device);
    d->Ready=FALSE;InterlockedExchange(&d->Stopping,0);
    if(!d->InitTimer) {
        NTSTATUS status=CreateTimer(d,InitializeTimer,&d->InitTimer);
        if(NT_SUCCESS(status))status=CreateTimer(d,DeadlineTimer,&d->DeadlineTimer);
        if(!NT_SUCCESS(status))return status;
    }
    WdfTimerStart(d->InitTimer,WDF_REL_TIMEOUT_IN_MS(500));return STATUS_SUCCESS;
}
static NTSTATUS CopyReport(WDFREQUEST request,const VOID *source,size_t bytes) {
    WDFMEMORY memory;NTSTATUS status=WdfRequestRetrieveOutputMemory(request,&memory);
    if(!NT_SUCCESS(status))return status;
    size_t size;WdfMemoryGetBuffer(memory,&size);
    if(size<bytes)return STATUS_INVALID_BUFFER_SIZE;
    status=WdfMemoryCopyFromBuffer(memory,0,(PVOID)source,bytes);
    if(NT_SUCCESS(status))WdfRequestSetInformation(request,bytes);
    return status;
}
static BOOLEAN SendReport(PDEVICE_CONTEXT d,const VOID *data,size_t bytes) {
    WDFREQUEST request;
    if(!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(d->Reports,&request)))return FALSE;
    NTSTATUS status=CopyReport(request,data,bytes);WdfRequestComplete(request,status);
    return NT_SUCCESS(status);
}
static VOID ReleaseTouch(PDEVICE_CONTEXT d,ULONG active) {
    TOUCH_REPORT report={0};report.Id=S3910_REPORT_ID;
    for(UCHAR i=0;i<d->Touch.Count;i++)if(active&(1u<<d->Touch.Points[i][1])) {
        UCHAR *point=report.Points[report.Count++];RtlCopyMemory(point,d->Touch.Points[i],6);point[0]=0x06;
    }
    if(!report.Count){report.Count=1;report.Points[0][0]=0x06;}
    d->Touch=report;if(!d->TouchPending)d->TouchPending=TOUCH_READY;
}
static VOID FlushTouch(PDEVICE_CONTEXT d,UCHAR action) {
    if(d->TouchPending==TOUCH_DEFERRED) {
        if(d->Tap.Edge)return;
        d->TouchPending=action?TOUCH_IDLE:TOUCH_REPLAY;
    }
    if(d->TouchPending==TOUCH_REPLAY) {
        TOUCH_REPORT report={0};report.Id=S3910_REPORT_ID;report.Count=1;
        RtlCopyMemory(report.Points[0],d->DeferredPoint,sizeof(d->DeferredPoint));
        if(!SendReport(d,&report,sizeof(report)))return;
        d->TouchPending=TOUCH_READY;
    }
    if(d->TouchPending==TOUCH_READY && SendReport(d,&d->Touch,sizeof(d->Touch)))d->TouchPending=TOUCH_IDLE;
}
static VOID FlushKeys(PDEVICE_CONTEXT d) {
    if(!d->Keys || (d->Keys==1 && KeQueryInterruptTime()<d->KeyDue))return;
    static const UCHAR keys[][2]={{3,0},{8,0x07},{8,0x2b},{9,0x50},{9,0x4f}};
    UCHAR report[3]={S3910_KEYBOARD_ID,0,0};
    if(d->Action==TAP_WAKE) {
        report[0]=S3910_WAKE_ID;report[1]=d->Keys==2;
    } else {
        if(d->Action==1)report[0]=S3910_BUTTON_ID;
        if(d->Keys==2)RtlCopyMemory(report+1,keys[d->Action-1],sizeof(keys[0]));
    }
    if(SendReport(d,report,report[0]==S3910_KEYBOARD_ID?3:2)){d->Keys--;d->KeyDue=KeQueryInterruptTime()+600000;}
}
static VOID ResetInput(PDEVICE_CONTEXT d) {
    if(d->Tap.Active || d->TouchPending!=TOUCH_READY){d->TouchPending=TOUCH_IDLE;ReleaseTouch(d,d->Tap.Active);}
    RtlZeroMemory(&d->Tap,sizeof(d->Tap));
    RtlZeroMemory(&d->WakeTap,sizeof(d->WakeTap));d->WakePending=FALSE;
    if(d->Keys==2)d->Keys=0;
    d->KeyDue=0;FlushKeys(d);FlushTouch(d,0);
}
#include "guard.inc"
static NTSTATUS GetFeature(WDFREQUEST request) {
    WDF_REQUEST_PARAMETERS parameters;WDF_REQUEST_PARAMETERS_INIT(&parameters);
    WdfRequestGetParameters(request,&parameters);
    if(parameters.Parameters.DeviceIoControl.OutputBufferLength<sizeof(HID_XFER_PACKET))return STATUS_BUFFER_TOO_SMALL;
    HID_XFER_PACKET packet;RtlCopyMemory(&packet,WdfRequestWdmGetIrp(request)->UserBuffer,sizeof(packet));
    if(packet.reportId!=S3910_REPORT_ID)return STATUS_INVALID_PARAMETER;
    if(packet.reportBufferLen<2)return STATUS_INVALID_BUFFER_SIZE;
    packet.reportBuffer[0]=S3910_REPORT_ID;packet.reportBuffer[1]=S3910_CONTACTS;
    WdfRequestSetInformation(request,2);return STATUS_SUCCESS;
}
static NTSTATUS GetString(WDFREQUEST request,BOOLEAN indexed) {
    WDF_REQUEST_PARAMETERS parameters;WDF_REQUEST_PARAMETERS_INIT(&parameters);
    WdfRequestGetParameters(request,&parameters);
    ULONG id=PtrToUlong(parameters.Parameters.DeviceIoControl.Type3InputBuffer)&0xffff;
    static const WCHAR manufacturer[]=L"Synaptics",product[]=L"Synaptics S3910 Touchscreen Controller";
    if(indexed)return id==5?CopyReport(request,product,sizeof(product)):STATUS_INVALID_PARAMETER;
    switch(id) {
    case HID_STRING_ID_IMANUFACTURER:return CopyReport(request,manufacturer,sizeof(manufacturer));
    case HID_STRING_ID_IPRODUCT:return CopyReport(request,product,sizeof(product));
    case HID_STRING_ID_ISERIALNUMBER:return STATUS_NOT_SUPPORTED;
    default:return STATUS_INVALID_PARAMETER;
    }
}
VOID EvtIoDeviceControl(WDFQUEUE queue,WDFREQUEST request,size_t output,size_t input,ULONG code) {
    UNREFERENCED_PARAMETER(output);UNREFERENCED_PARAMETER(input);
    NTSTATUS status;
    switch(code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:status=CopyReport(request,&HidDescriptor,sizeof(HidDescriptor));break;
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:status=CopyReport(request,&Attributes,sizeof(Attributes));break;
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:status=CopyReport(request,ReportDescriptor,sizeof(ReportDescriptor));break;
    case IOCTL_HID_READ_REPORT:
        status=WdfRequestForwardToIoQueue(request,GetDeviceContext(WdfIoQueueGetDevice(queue))->Reports);
        if(NT_SUCCESS(status))return;
        break;
    case IOCTL_HID_GET_FEATURE:status=GetFeature(request);break;
    case IOCTL_HID_GET_STRING:status=GetString(request,FALSE);break;
    case IOCTL_HID_GET_INDEXED_STRING:status=GetString(request,TRUE);break;
    default:status=STATUS_NOT_IMPLEMENTED;break;
    }
    WdfRequestComplete(request,status);
}
static VOID InitializeTimer(WDFTIMER timer) {
    PDEVICE_CONTEXT d=GetDeviceContext(WdfTimerGetParentObject(timer));
    WdfWaitLockAcquire(d->InputLock,NULL);
    if(!InterlockedCompareExchange(&d->Stopping,0,0) && !d->Ready) {
        NTSTATUS status=ReleaseSpi(d);
        if(NT_SUCCESS(status)&&!d->Rpmh.Faulted)status=S3910BringUp(d);
        if(NT_SUCCESS(status) && d->Ready) {
            SetInterrupt(d,d->InterruptEnabled && !InterlockedCompareExchange(&d->Stopping,0,0));
            WdfWorkItemEnqueue(d->InputWork);
        }
        else if(!d->Rpmh.Faulted &&
            (d->Spi || status==STATUS_INSUFFICIENT_RESOURCES || status==STATUS_IO_TIMEOUT ||
             status==STATUS_DEVICE_BUSY || status==STATUS_IO_DEVICE_ERROR || status==STATUS_DEVICE_NOT_READY) &&
            !InterlockedCompareExchange(&d->Stopping,0,0))WdfTimerStart(timer,WDF_REL_TIMEOUT_IN_MS(1000));
    }
    WdfWaitLockRelease(d->InputLock);
}
static NTSTATUS SendControl(PDEVICE_CONTEXT d,PCWSTR path,ULONG code,ULONG *value,BOOLEAN output) {
    UNICODE_STRING name;RtlInitUnicodeString(&name,path);WDF_IO_TARGET_OPEN_PARAMS p;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&p,&name,output || !value?GENERIC_READ:GENERIC_WRITE);
    p.ShareAccess=FILE_SHARE_READ|FILE_SHARE_WRITE;
    NTSTATUS status=WdfIoTargetOpen(d->Control,&p);if(!NT_SUCCESS(status))return status;
    if(value) {
        WDF_REQUEST_SEND_OPTIONS options;WDF_REQUEST_SEND_OPTIONS_INIT(&options,WDF_REQUEST_SEND_OPTION_TIMEOUT);
        WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&options,WDF_REL_TIMEOUT_IN_MS(10));
        WDF_MEMORY_DESCRIPTOR buffer;WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&buffer,value,sizeof(*value));
        status=WdfIoTargetSendIoctlSynchronously(d->Control,NULL,code,output?NULL:&buffer,output?&buffer:NULL,&options,NULL);
    } else status=WdfIoTargetSendInternalIoctlSynchronously(d->Control,NULL,code,NULL,NULL,NULL,NULL);
    WdfIoTargetClose(d->Control);return status;
}
static VOID Pulse(PDEVICE_CONTEXT d,ULONG voltage) {SendControl(d,L"\\Device\\QcomHaptics",QH_PULSE,&voltage,FALSE);}
static VOID ReadDisplay(PDEVICE_CONTEXT d) {
    ULONG state=0;
    NTSTATUS status=SendControl(d,L"\\Device\\QcomGpu",GPU_IOCTL_DISPLAY_STATE,&state,TRUE);
    if(status==STATUS_INVALID_DEVICE_REQUEST || status==STATUS_DEVICE_NOT_READY)
        status=SendControl(d,L"\\Device\\QcomGpu",GPU_IOCTL_DISPLAY_ROTATION,&state,TRUE);
    if(!NT_SUCCESS(status))return;
    d->Aod=(state&GPU_DISPLAY_AOD)!=0;
    state&=~GPU_DISPLAY_AOD;
    if(state>=1 && state<=4)d->Rotation=(UCHAR)(state-1);
}
static BOOLEAN DisplayOff(PDEVICE_CONTEXT d) {return ReadAcquire(&d->DisplayOff)!=0 || d->Aod;}
static VOID ArmDeadline(PDEVICE_CONTEXT d) {
    if(!d->DeadlineTimer || !d->Ready || InterlockedCompareExchange(&d->Stopping,0,0))return;
    ULONGLONG now=KeQueryInterruptTime(),due=MAXULONGLONG;
    if(d->Keys==1 && d->KeyDue>now)due=d->KeyDue;
    TAP *tap=&d->Tap;
    if(tap->Edge && tap->Up)due=min(due,tap->Moved+TAP_OVERVIEW_DELAY);
    for(ULONG pending=tap->Pending|tap->Edge;pending;pending&=pending-1) {
        ULONG i;
        BitScanForward(&i,pending);
        TAP_POINT *p=&tap->Points[i];
        if(tap->Edge==(1u<<i) && !tap->Up &&
            TapDistance(tap->AnchorX,p->X)<=512 && TapDistance(tap->AnchorY,p->Y)<=512)
            due=min(due,p->Started+1800000);
        if(tap->Pending&(1u<<i))due=min(due,p->Started+4950001);
    }
    if(due==MAXULONGLONG)WdfTimerStop(d->DeadlineTimer,FALSE);
    else WdfTimerStart(d->DeadlineTimer,-(LONGLONG)(due>now?due-now:1));
}
static VOID ProcessInput(PDEVICE_CONTEXT d,ULONG pressed) {
    ULONG consumed=d->Tap.Consumed,held=d->Tap.Active?TapHold(&d->Tap,KeQueryInterruptTime()):0;
    if(held && !pressed)ReadDisplay(d);
    if(DisplayOff(d)) {
        if(d->Tap.Active)ResetInput(d);
        ArmDeadline(d);return;
    }
    if(d->Tap.Consumed!=consumed)ReleaseTouch(d,d->Tap.Active);
    UCHAR action=(UCHAR)((pressed|held)>>16);
    FlushTouch(d,action);
    if(action && !d->Keys){d->Action=action;d->Keys=2;FlushKeys(d);}
    pressed&=0xffff;held&=0xffff;
    for(; (pressed|held) && !InterlockedCompareExchange(&d->Stopping,0,0);pressed>>=1,held>>=1) {
        if(pressed&1)Pulse(d,800);
        if(held&1)Pulse(d,1200);
    }
    ArmDeadline(d);
}
static ULONG ReadInput(PDEVICE_CONTEXT d) {
    ULONG pressed=0;
    NTSTATUS transfer=HspXfer(d->Spi,NULL,d->Reply,S3910_TOUCH_BYTES);
    if(NT_SUCCESS(transfer) && InterlockedCompareExchange(&d->Suppressed,0,0)) {
        RtlZeroMemory(&d->WakeTap,sizeof(d->WakeTap));
    } else if(NT_SUCCESS(transfer) && d->Reply[1]==0x11) {
        UCHAR count=d->Reply[2];
        if(count>=0x1f && (count-0x1f)%12==0) {
            count=(count-0x1f)/12;
            if(count<=S3910_CONTACTS) {
                TOUCH_REPORT report={0};report.Id=S3910_REPORT_ID;report.Count=count;
                for(ULONG i=0;i<count;i++) {
                    const UCHAR *point=d->Reply+35+12*i;
                    ULONG x=point[1]|((ULONG)point[2]<<8),y=point[3]|((ULONG)point[4]<<8);
                    x=min(x,d->PanelMaxX)*32767/d->PanelMaxX;y=min(y,d->PanelMaxY)*32767/d->PanelMaxY;
                    report.Points[i][0]=0x07;report.Points[i][1]=point[0]&0x0f;
                    report.Points[i][2]=(UCHAR)x;report.Points[i][3]=(UCHAR)(x>>8);
                    report.Points[i][4]=(UCHAR)y;report.Points[i][5]=(UCHAR)(y>>8);
                }
                if(count && !d->Tap.Active && !d->WakeTap.Touching)ReadDisplay(d);
                BOOLEAN displayOff=DisplayOff(d);
                ULONGLONG now=KeQueryInterruptTime();
                if(displayOff || d->WakeTap.Touching) {
                    if(d->Tap.Active) {
                        ResetInput(d);
                        d->WakeTap.Touching=d->WakeTap.Rejected=count!=0;
                    }
                    if(WakeTap(&d->WakeTap,now,count,report.Points) && displayOff) {
                        if(d->Aod){d->WakePending=TRUE;WdfWorkItemEnqueue(d->InputWork);}
                        else if(!d->Keys){d->Action=TAP_WAKE;d->Keys=2;FlushKeys(d);}
                    }
                    return 0;
                }
                d->WakeTap.Up=0;
                ULONG previous=d->Tap.Active;
                pressed=TapUpdate(&d->Tap,now,count,report.Points,d->PanelMaxX,d->PanelMaxY,d->Rotation);
                if(!previous && d->Tap.Edge && d->TouchPending!=TOUCH_REPLAY) {
                    d->TouchPending=TOUCH_DEFERRED;RtlCopyMemory(d->DeferredPoint,report.Points[0],sizeof(d->DeferredPoint));
                }
                if(!count)ReleaseTouch(d,previous);
                else {
                    for(UCHAR i=0;i<count;i++)if(d->Tap.Consumed&(1u<<report.Points[i][1]))report.Points[i][0]=0x06;
                    d->Touch=report;if(!d->TouchPending)d->TouchPending=TOUCH_READY;
                }
            }
        }
    } else if(!NT_SUCCESS(transfer)) {
        SetInterrupt(d,FALSE);ResetInput(d);d->Ready=FALSE;
        if(!InterlockedCompareExchange(&d->Stopping,0,0))WdfTimerStart(d->InitTimer,WDF_REL_TIMEOUT_IN_MS(1000));
        return 0;
    }
    return pressed;
}
static BOOLEAN TouchInterrupt(WDFINTERRUPT interrupt,ULONG message) {
    UNREFERENCED_PARAMETER(message);PDEVICE_CONTEXT d=GetDeviceContext(WdfInterruptGetDevice(interrupt));
    WdfWaitLockAcquire(d->InputLock,NULL);
    if(d->Ready && !InterlockedCompareExchange(&d->Stopping,0,0)) {
        FlushKeys(d);FlushTouch(d,0);ULONG pressed=ReadInput(d);
        if(d->Ready)ProcessInput(d,pressed);
    } else SetInterrupt(d,FALSE);
    WdfWaitLockRelease(d->InputLock);return TRUE;
}
static VOID InputWork(WDFWORKITEM work) {
    PDEVICE_CONTEXT d=GetDeviceContext(WdfWorkItemGetParentObject(work));
    WdfWaitLockAcquire(d->InputLock,NULL);
    if(d->Ready && !InterlockedCompareExchange(&d->Stopping,0,0)) {
        if(d->WakePending) {
            d->WakePending=FALSE;
            if(d->Aod && !ReadAcquire(&d->Suppressed))
                SendControl(d,L"\\Device\\QcomGpu",GPU_IOCTL_AOD_WAKE,NULL,FALSE);
            ReadDisplay(d);
        }
        FlushKeys(d);FlushTouch(d,0);ProcessInput(d,0);
    }
    WdfWaitLockRelease(d->InputLock);
}
static VOID ReportsReady(WDFQUEUE queue,WDFCONTEXT context) {
    UNREFERENCED_PARAMETER(queue);PDEVICE_CONTEXT d=context;
    if(!InterlockedCompareExchange(&d->Stopping,0,0))WdfWorkItemEnqueue(d->InputWork);
}
static VOID DeadlineTimer(WDFTIMER timer) {
    PDEVICE_CONTEXT d=GetDeviceContext(WdfTimerGetParentObject(timer));
    if(!InterlockedCompareExchange(&d->Stopping,0,0))WdfWorkItemEnqueue(d->InputWork);
}
static VOID Delay(LONGLONG milliseconds) {
    LARGE_INTEGER interval;interval.QuadPart=-milliseconds*10000;
    KeDelayExecutionThread(KernelMode,FALSE,&interval);
}
static NTSTATUS Receive(PDEVICE_CONTEXT d,UCHAR event,ULONG bytes) {
    for(ULONG i=0;i<30;i++) {
        NTSTATUS status=HspXfer(d->Spi,NULL,d->Reply,bytes);
        if(!NT_SUCCESS(status))return status;
        if(d->Reply[0]==0xa5 && d->Reply[1]==event)return STATUS_SUCCESS;
        Delay(10);
    }
    return STATUS_IO_TIMEOUT;
}
static NTSTATUS S3910BringUp(PDEVICE_CONTEXT d) {
    static const UCHAR reset[]={4},ack[]={7},application[]={0x20,0,0};
    if(d->Spi)return STATUS_INVALID_DEVICE_STATE;
    PHSP_CTX spi=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*spi),'PSh9');
    if(!spi)return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=HspInit(spi,d->Device,d->MappedBase[0],d->MappedBase[1],d->MappedBase[3]);
    if(!NT_SUCCESS(status)){ExFreePoolWithTag(spi,'PSh9');return status;}
    d->Spi=spi;
    status=HrpmhInit(&d->Rpmh,d->MappedBase[4],d->MappedBase[5]);if(!NT_SUCCESS(status))goto fail;
    status=HrpmhVoteLdo(&d->Rpmh,4,1800);if(!NT_SUCCESS(status))goto fail;
    status=HrpmhVoteLdo(&d->Rpmh,16,3104);if(!NT_SUCCESS(status))goto fail;
    status=HspClocksOn(spi);if(!NT_SUCCESS(status))goto fail;
    status=HspResetAndConfigurePins(d->MappedBase[2],d->MappedBase[6]);if(!NT_SUCCESS(status))goto fail;
    status=HspConfigureSmmu(spi);if(!NT_SUCCESS(status))goto fail;
    status=HspStartDma(spi);if(!NT_SUCCESS(status))goto fail;
    status=HspXfer(d->Spi,reset,NULL,sizeof(reset));if(!NT_SUCCESS(status))goto fail;Delay(20);
    status=HspXfer(d->Spi,ack,NULL,sizeof(ack));if(!NT_SUCCESS(status))goto fail;Delay(10);
    status=Receive(d,0x10,50);if(!NT_SUCCESS(status))goto fail;
    status=HspXfer(d->Spi,application,NULL,sizeof(application));if(!NT_SUCCESS(status))goto fail;Delay(10);
    status=Receive(d,1,60);if(!NT_SUCCESS(status))goto fail;
    ULONG length=d->Reply[2]|((ULONG)d->Reply[3]<<8);
    if(length<46 || length+3>60){status=STATUS_DEVICE_PROTOCOL_ERROR;goto fail;}
    ULONG x=d->Reply[36]|((ULONG)d->Reply[37]<<8),y=d->Reply[38]|((ULONG)d->Reply[39]<<8);
    if(!x || !y || x>32767 || y>32767){status=STATUS_DEVICE_PROTOCOL_ERROR;goto fail;}
    d->PanelMaxX=x;d->PanelMaxY=y;d->Ready=TRUE;return STATUS_SUCCESS;
fail:
    d->Ready=FALSE;
    ReleaseSpi(d);
    return status;
}
