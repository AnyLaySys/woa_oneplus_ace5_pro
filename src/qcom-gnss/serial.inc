template<class T> static NTSTATUS ReadInput(WDFREQUEST request,T *value) {
    void *buffer;NTSTATUS status=WdfRequestRetrieveInputBuffer(request,sizeof(T),&buffer,nullptr);
    if(NT_SUCCESS(status))memcpy(value,buffer,sizeof(T));return status;
}

template<class T> static NTSTATUS WriteOutput(WDFREQUEST request,const T &value,size_t *information) {
    void *buffer;NTSTATUS status=WdfRequestRetrieveOutputBuffer(request,sizeof(T),&buffer,nullptr);
    if(NT_SUCCESS(status)){memcpy(buffer,&value,sizeof(T));*information=sizeof(T);}return status;
}

static void Drain(WDFQUEUE queue,NTSTATUS status) {
    if(!queue)return;WDFREQUEST request;
    while(NT_SUCCESS(WdfIoQueueRetrieveNextRequest(queue,&request)))WdfRequestComplete(request,status);
}

static NTSTATUS CompleteNmea(WDFREQUEST request,const GNSS_NMEA_DATA &nmea) {
    size_t size=FIELD_OFFSET(GNSS_EVENT,NmeaData)+sizeof(nmea);GNSS_EVENT *event;
    NTSTATUS status=WdfRequestRetrieveOutputBuffer(request,size,reinterpret_cast<void **>(&event),nullptr);
    if(!NT_SUCCESS(status))return status;
    memset(event,0,size);event->Size=static_cast<ULONG>(size);event->Version=GNSS_DRIVER_VERSION_4;
    event->EventType=GNSS_Event_NmeaData;event->EventDataSize=sizeof(nmea);event->NmeaData=nmea;
    WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,size);return STATUS_PENDING;
}

static void ServiceWait(STREAM *s,bool changed=false) {
    WDFREQUEST request;ULONG events=s->Events&s->WaitMask;
    if(!changed&&s->WaitMask&&!events)return;
    while(NT_SUCCESS(WdfIoQueueRetrieveNextRequest(s->WaitQueue,&request))) {
        size_t information=0;NTSTATUS status=WriteOutput(request,events,&information);
        WdfRequestCompleteWithInformation(request,status,information);events=0;
    }
    s->Events=0;
}

static void PublishNmea(GNSS *g,const GNSS_NMEA_DATA &nmea) {
    for(ULONG i=0;i<WdfCollectionGetCount(g->Files);i++) {
        auto file=static_cast<WDFFILEOBJECT>(WdfCollectionGetItem(g->Files,i));STREAM *s=Stream(file);
        if(s->Serial) {
            size_t length=strnlen_s(nmea.NmeaSentences,sizeof(nmea.NmeaSentences));
            for(size_t j=0;j<length;j++) {
                if(s->Count==sizeof(s->Bytes)) {
                    s->Head=(s->Head+1)%sizeof(s->Bytes);s->Count--;
                    s->Errors|=SERIAL_ERROR_QUEUEOVERRUN;s->Events|=SERIAL_EV_ERR;s->Stats.BufferOverrunErrorCount++;
                }
                UCHAR value=static_cast<UCHAR>(nmea.NmeaSentences[j]);
                s->Bytes[(s->Head+s->Count)%sizeof(s->Bytes)]=value;s->Count++;s->Stats.ReceivedCount++;
                if(value==s->Chars.EventChar)s->Events|=SERIAL_EV_RXFLAG;
            }
            s->Events|=SERIAL_EV_RXCHAR;
            if(s->Count>=sizeof(s->Bytes)*4/5)s->Events|=SERIAL_EV_RX80FULL;
            ServiceWait(s);
        }
        if(s->Listening) {
            if(s->NmeaCount==ARRAYSIZE(s->Nmea)){s->NmeaHead=(s->NmeaHead+1)%ARRAYSIZE(s->Nmea);s->NmeaCount--;}
            s->Nmea[(s->NmeaHead+s->NmeaCount)%ARRAYSIZE(s->Nmea)]=nmea;s->NmeaCount++;
            WDFREQUEST request;
            while(s->NmeaCount&&NT_SUCCESS(WdfIoQueueRetrieveNextRequest(s->NmeaQueue,&request))) {
                NTSTATUS status=CompleteNmea(request,s->Nmea[s->NmeaHead]);
                if(status==STATUS_PENDING){s->NmeaHead=(s->NmeaHead+1)%ARRAYSIZE(s->Nmea);s->NmeaCount--;}
                else WdfRequestComplete(request,status);
            }
        }
    }
}

static void ServiceSerial(GNSS *g) {
    if(!g->SerialOwner)return;STREAM *s=Stream(g->SerialOwner);WDFREQUEST request;
    if(!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(s->ReadQueue,&request)))return;
    auto read=ReadContext(request);UCHAR *output=nullptr;
    NTSTATUS status=WdfRequestRetrieveOutputBuffer(request,read->Length,reinterpret_cast<void **>(&output),nullptr);
    if(!NT_SUCCESS(status)){WdfRequestComplete(request,status);return;}
    ULONGLONG now=GetTickCount64();
    while(s->Count&&read->Received<read->Length) {
        output[read->Received++]=s->Bytes[s->Head];s->Head=(s->Head+1)%sizeof(s->Bytes);s->Count--;read->Last=now;
    }
    const auto &timeouts=read->Timeouts;
    bool immediate=timeouts.ReadIntervalTimeout==MAXDWORD&&!timeouts.ReadTotalTimeoutMultiplier&&!timeouts.ReadTotalTimeoutConstant;
    bool first=timeouts.ReadIntervalTimeout==MAXDWORD&&timeouts.ReadTotalTimeoutMultiplier==MAXDWORD&&
        timeouts.ReadTotalTimeoutConstant&&timeouts.ReadTotalTimeoutConstant!=MAXDWORD;
    ULONGLONG total=first?timeouts.ReadTotalTimeoutConstant:
        static_cast<ULONGLONG>(timeouts.ReadTotalTimeoutMultiplier)*read->Length+timeouts.ReadTotalTimeoutConstant;
    bool expired=(total&&now-read->Start>=total)||(read->Received&&timeouts.ReadIntervalTimeout&&
        timeouts.ReadIntervalTimeout!=MAXDWORD&&now-read->Last>=timeouts.ReadIntervalTimeout);
    if(read->Received==read->Length||immediate||(first&&read->Received)||expired)
        WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,read->Received);
    else {
        status=WdfRequestForwardToIoQueue(request,s->ReadQueue);if(!NT_SUCCESS(status))WdfRequestComplete(request,status);
    }
}

static void CancelStreams(GNSS *g,NTSTATUS status) {
    for(ULONG i=0;i<WdfCollectionGetCount(g->Files);i++) {
        STREAM *s=Stream(static_cast<WDFFILEOBJECT>(WdfCollectionGetItem(g->Files,i)));
        s->Head=s->Count=s->NmeaHead=s->NmeaCount=s->Events=0;
        Drain(s->ReadQueue,status);Drain(s->NmeaQueue,status);Drain(s->WaitQueue,status);
    }
}

static NTSTATUS SerialControl(GNSS *g,WDFREQUEST request,ULONG code,size_t *information) {
    auto file=WdfRequestGetFileObject(request);if(!file||g->SerialOwner!=file)return STATUS_ACCESS_DENIED;
    STREAM *s=Stream(file);NTSTATUS status=STATUS_SUCCESS;ULONG value=0;
    switch(code) {
    case IOCTL_SERIAL_GET_BAUD_RATE:return WriteOutput(request,s->Baud,information);
    case IOCTL_SERIAL_SET_BAUD_RATE: {
        SERIAL_BAUD_RATE baud;status=ReadInput(request,&baud);
        if(NT_SUCCESS(status)){if(!baud.BaudRate)status=STATUS_INVALID_PARAMETER;else s->Baud=baud;}break;
    }
    case IOCTL_SERIAL_GET_LINE_CONTROL:return WriteOutput(request,s->Line,information);
    case IOCTL_SERIAL_SET_LINE_CONTROL: {
        SERIAL_LINE_CONTROL line;status=ReadInput(request,&line);
        if(NT_SUCCESS(status)) {
            if(line.WordLength<5||line.WordLength>8||line.Parity>SPACE_PARITY||line.StopBits>STOP_BITS_2)status=STATUS_INVALID_PARAMETER;
            else s->Line=line;
        }break;
    }
    case IOCTL_SERIAL_GET_TIMEOUTS:return WriteOutput(request,s->Timeouts,information);
    case IOCTL_SERIAL_SET_TIMEOUTS: {
        SERIAL_TIMEOUTS timeouts;status=ReadInput(request,&timeouts);
        if(NT_SUCCESS(status)) {
            if(timeouts.ReadIntervalTimeout==MAXDWORD&&timeouts.ReadTotalTimeoutMultiplier==MAXDWORD&&
               timeouts.ReadTotalTimeoutConstant==MAXDWORD)status=STATUS_INVALID_PARAMETER;
            else s->Timeouts=timeouts;
        }break;
    }
    case IOCTL_SERIAL_GET_HANDFLOW:return WriteOutput(request,s->Flow,information);
    case IOCTL_SERIAL_SET_HANDFLOW: {
        SERIAL_HANDFLOW flow;status=ReadInput(request,&flow);
        if(NT_SUCCESS(status)) {
            if((flow.ControlHandShake&SERIAL_CONTROL_INVALID)||(flow.FlowReplace&SERIAL_FLOW_INVALID)||
               flow.XonLimit<0||flow.XoffLimit<0)status=STATUS_INVALID_PARAMETER;
            else s->Flow=flow;
        }break;
    }
    case IOCTL_SERIAL_GET_CHARS:return WriteOutput(request,s->Chars,information);
    case IOCTL_SERIAL_SET_CHARS:status=ReadInput(request,&s->Chars);break;
    case IOCTL_SERIAL_GET_WAIT_MASK:return WriteOutput(request,s->WaitMask,information);
    case IOCTL_SERIAL_SET_WAIT_MASK:
        status=ReadInput(request,&value);
        if(NT_SUCCESS(status)) {
            if(value&~0x1fffUL)status=STATUS_INVALID_PARAMETER;
            else {s->WaitMask=value;s->Events=0;ServiceWait(s,true);}
        }break;
    case IOCTL_SERIAL_WAIT_ON_MASK: {
        void *output;status=WdfRequestRetrieveOutputBuffer(request,sizeof(ULONG),&output,nullptr);if(!NT_SUCCESS(status))break;
        ULONG queued=0;WdfIoQueueGetState(s->WaitQueue,&queued,nullptr);if(queued)return STATUS_INVALID_PARAMETER;
        status=EnsureEngine(g,request);if(!NT_SUCCESS(status))break;
        status=WdfRequestForwardToIoQueue(request,s->WaitQueue);
        if(NT_SUCCESS(status)){ServiceWait(s);return STATUS_PENDING;}break;
    }
    case IOCTL_SERIAL_GET_COMMSTATUS: {
        SERIAL_STATUS state={};state.Errors=s->Errors;state.AmountInInQueue=s->Count;
        status=WriteOutput(request,state,information);if(NT_SUCCESS(status))s->Errors=0;break;
    }
    case IOCTL_SERIAL_GET_MODEMSTATUS:
        value=SERIAL_CTS_STATE|SERIAL_DSR_STATE|SERIAL_DCD_STATE;return WriteOutput(request,value,information);
    case IOCTL_SERIAL_GET_DTRRTS:return WriteOutput(request,s->Control,information);
    case IOCTL_SERIAL_SET_DTR:s->Control|=SERIAL_DTR_STATE;break;
    case IOCTL_SERIAL_CLR_DTR:s->Control&=~SERIAL_DTR_STATE;break;
    case IOCTL_SERIAL_SET_RTS:s->Control|=SERIAL_RTS_STATE;break;
    case IOCTL_SERIAL_CLR_RTS:s->Control&=~SERIAL_RTS_STATE;break;
    case IOCTL_SERIAL_GET_STATS:return WriteOutput(request,s->Stats,information);
    case IOCTL_SERIAL_CLEAR_STATS:s->Stats={};break;
    case IOCTL_SERIAL_PURGE:
        status=ReadInput(request,&value);
        if(NT_SUCCESS(status)) {
            if(value&~15UL)status=STATUS_INVALID_PARAMETER;
            else {
                if(value&SERIAL_PURGE_RXABORT){WdfIoQueuePurgeSynchronously(s->ReadQueue);WdfIoQueueStart(s->ReadQueue);}
                if(value&SERIAL_PURGE_RXCLEAR)s->Head=s->Count=0;
            }
        }break;
    case IOCTL_SERIAL_SET_QUEUE_SIZE: {
        SERIAL_QUEUE_SIZE size;status=ReadInput(request,&size);
        if(NT_SUCCESS(status)&&size.InSize>sizeof(s->Bytes))status=STATUS_INVALID_PARAMETER;break;
    }
    case IOCTL_SERIAL_GET_PROPERTIES: {
        SERIAL_COMMPROP properties={};properties.PacketLength=sizeof(properties);properties.PacketVersion=2;
        properties.ServiceMask=SERIAL_SP_SERIALCOMM;properties.ProvSubType=SERIAL_SP_RS232;
        properties.MaxRxQueue=properties.CurrentRxQueue=sizeof(s->Bytes);properties.MaxBaud=SERIAL_BAUD_USER;
        properties.ProvCapabilities=SERIAL_PCF_TOTALTIMEOUTS|SERIAL_PCF_INTTIMEOUTS;
        properties.SettableParams=SERIAL_SP_BAUD|SERIAL_SP_DATABITS|SERIAL_SP_PARITY|SERIAL_SP_STOPBITS;
        properties.SettableBaud=SERIAL_BAUD_USER|SERIAL_BAUD_4800|SERIAL_BAUD_9600|SERIAL_BAUD_19200|SERIAL_BAUD_38400|SERIAL_BAUD_57600|SERIAL_BAUD_115200;
        properties.SettableData=SERIAL_DATABITS_5|SERIAL_DATABITS_6|SERIAL_DATABITS_7|SERIAL_DATABITS_8;
        properties.SettableStopParity=SERIAL_STOPBITS_10|SERIAL_STOPBITS_15|SERIAL_STOPBITS_20|
            SERIAL_PARITY_NONE|SERIAL_PARITY_ODD|SERIAL_PARITY_EVEN|SERIAL_PARITY_MARK|SERIAL_PARITY_SPACE;
        return WriteOutput(request,properties,information);
    }
    case IOCTL_SERIAL_CONFIG_SIZE:return WriteOutput(request,value,information);
    case IOCTL_SERIAL_LSRMST_INSERT: {
        UCHAR escape;status=ReadInput(request,&escape);if(NT_SUCCESS(status)&&escape)status=STATUS_NOT_SUPPORTED;break;
    }
    case IOCTL_SERIAL_SET_BREAK_ON:
    case IOCTL_SERIAL_SET_BREAK_OFF:
    case IOCTL_SERIAL_SET_XON:
    case IOCTL_SERIAL_SET_XOFF:break;
    default:status=STATUS_NOT_SUPPORTED;break;
    }
    return status;
}

static void SerialRead(WDFQUEUE queue,WDFREQUEST request,size_t length) {
    GNSS *g=Context(WdfIoQueueGetDevice(queue));WdfWaitLockAcquire(g->Lock,nullptr);
    NTSTATUS status=STATUS_ACCESS_DENIED;auto file=WdfRequestGetFileObject(request);
    if(file&&g->SerialOwner==file) {
        STREAM *s=Stream(file);status=EnsureEngine(g,request);
        if(NT_SUCCESS(status)) {
            auto read=ReadContext(request);*read={};read->Length=length;read->Start=GetTickCount64();read->Timeouts=s->Timeouts;
            status=WdfRequestForwardToIoQueue(request,s->ReadQueue);
            if(NT_SUCCESS(status)){ServiceSerial(g);SetEvent(g->Wake);status=STATUS_PENDING;}
        }
    }
    WdfWaitLockRelease(g->Lock);if(status!=STATUS_PENDING)WdfRequestComplete(request,status);
}

static void SerialWrite(WDFQUEUE queue,WDFREQUEST request,size_t length) {
    UNREFERENCED_PARAMETER(queue);UNREFERENCED_PARAMETER(length);WdfRequestComplete(request,STATUS_NOT_SUPPORTED);
}

static NTSTATUS CreateStreamQueue(WDFDEVICE device,WDFQUEUE *queue) {
    WDF_IO_QUEUE_CONFIG config;WDF_IO_QUEUE_CONFIG_INIT(&config,WdfIoQueueDispatchManual);config.PowerManaged=WdfFalse;
    return WdfIoQueueCreate(device,&config,WDF_NO_OBJECT_ATTRIBUTES,queue);
}

static void FileCreate(WDFDEVICE device,WDFREQUEST request,WDFFILEOBJECT file) {
    GNSS *g=Context(device);STREAM *s=Stream(file);auto name=WdfFileObjectGetFileName(file);
    bool native=name&&name->Length==5*sizeof(WCHAR)&&_wcsnicmp(name->Buffer,L"\\GNSS",5)==0;
    bool serial=!name||!name->Length||(name->Length==5*sizeof(WCHAR)&&_wcsnicmp(name->Buffer,L"\\NMEA",5)==0);
    if(!native&&!serial){WdfRequestComplete(request,STATUS_OBJECT_NAME_NOT_FOUND);return;}
    WdfWaitLockAcquire(g->Lock,nullptr);NTSTATUS status=STATUS_SUCCESS;
    if(serial&&g->SerialOwner)status=STATUS_SHARING_VIOLATION;
    if(NT_SUCCESS(status))status=CreateStreamQueue(device,&s->ReadQueue);
    if(NT_SUCCESS(status))status=CreateStreamQueue(device,&s->NmeaQueue);
    if(NT_SUCCESS(status))status=CreateStreamQueue(device,&s->WaitQueue);
    if(NT_SUCCESS(status))status=WdfCollectionAdd(g->Files,file);
    if(NT_SUCCESS(status)) {
        s->Linked=TRUE;s->Serial=serial;s->Baud.BaudRate=115200;s->Line.WordLength=8;
        s->Chars.XonChar=17;s->Chars.XoffChar=19;
        if(serial) {
            g->SerialOwner=file;
            if(g->Enabled){status=EnsureEngine(g,request);if(!NT_SUCCESS(status))g->SerialOwner=nullptr;}
        }
    }
    WdfWaitLockRelease(g->Lock);WdfRequestComplete(request,status);
}

static BOOL LocationEnabled() {
    DWORD disabled=0,bytes=sizeof(disabled);
    if(RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Policies\\Microsoft\\Windows\\LocationAndSensors",
       L"DisableLocation",RRF_RT_REG_DWORD,nullptr,&disabled,&bytes)==ERROR_SUCCESS&&disabled)return FALSE;
    WCHAR consent[32]={};bytes=sizeof(consent);
    return RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\location",
        L"Value",RRF_RT_REG_SZ,nullptr,consent,&bytes)==ERROR_SUCCESS&&_wcsicmp(consent,L"Allow")==0;
}

static NTSTATUS CreateSerialPort(WDFDEVICE device) {
    WDFKEY key;NTSTATUS status=WdfDeviceOpenRegistryKey(device,PLUGPLAY_REGKEY_DEVICE,KEY_QUERY_VALUE,WDF_NO_OBJECT_ATTRIBUTES,&key);
    if(!NT_SUCCESS(status))return status;
    DECLARE_CONST_UNICODE_STRING(value,L"PortName");WCHAR portBuffer[32]={};
    UNICODE_STRING port={0,sizeof(portBuffer),portBuffer};
    status=WdfRegistryQueryUnicodeString(key,&value,nullptr,&port);WdfRegistryClose(key);if(!NT_SUCCESS(status))return status;
    WCHAR linkBuffer[64]={};
    if(swprintf_s(linkBuffer,L"\\DosDevices\\Global\\%.*s",static_cast<int>(port.Length/sizeof(WCHAR)),port.Buffer)<0)return STATUS_INVALID_PARAMETER;
    UNICODE_STRING link={static_cast<USHORT>(wcslen(linkBuffer)*sizeof(WCHAR)),sizeof(linkBuffer),linkBuffer};
    status=WdfDeviceCreateSymbolicLink(device,&link);if(!NT_SUCCESS(status))return status;
    DECLARE_CONST_UNICODE_STRING(map,L"SERIALCOMM");
    status=WdfDeviceOpenDevicemapKey(device,&map,KEY_SET_VALUE,WDF_NO_OBJECT_ATTRIBUTES,&key);if(!NT_SUCCESS(status))return status;
    DECLARE_CONST_UNICODE_STRING(entry,L"\\Device\\QcomGnss");
    status=WdfRegistryAssignUnicodeString(key,&entry,&port);WdfRegistryClose(key);
    if(NT_SUCCESS(status))Context(device)->Mapped=TRUE;return status;
}
