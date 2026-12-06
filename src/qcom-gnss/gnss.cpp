#include "nmea.h"
#include <wdf.h>
#include <ntstatus.h>
#include <cstring>
#include <algorithm>
#pragma warning(push)
#pragma warning(disable:4005)
#include <ntddser.h>
#pragma warning(pop)
#include <cmath>

static const GUID GnssInterface={0x3336e5e4,0x018a,0x4669,{0x84,0xc5,0xbd,0x05,0xf3,0xbd,0x36,0x8b}};
static const GUID SerialInterface={0x86e0d1e0,0x8089,0x11d0,{0x9c,0xe4,0x08,0x00,0x3e,0x30,0x1f,0x73}};

struct STREAM {
    WDFQUEUE ReadQueue,NmeaQueue,WaitQueue;
    SERIAL_TIMEOUTS Timeouts;
    SERIAL_BAUD_RATE Baud;
    SERIAL_LINE_CONTROL Line;
    SERIAL_HANDFLOW Flow;
    SERIAL_CHARS Chars;
    ULONG WaitMask,Events,Control,Errors;
    SERIALPERF_STATS Stats;
    BOOL Serial,Listening,Linked;
    UCHAR Bytes[16384];
    ULONG Head,Count,NmeaHead,NmeaCount;
    GNSS_NMEA_DATA Nmea[32];
};
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(STREAM,Stream);

struct READ_REQUEST {
    size_t Length,Received;
    ULONGLONG Start,Last;
    SERIAL_TIMEOUTS Timeouts;
};
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(READ_REQUEST,ReadContext);

struct GNSS {
    WDFWAITLOCK Lock;
    WDFQUEUE FixQueue;
    WDFFILEOBJECT Owner,SerialOwner;
    WDFCOLLECTION Files;
    HANDLE Modem,Stop,Wake,Thread;
    GNSS_FIXSESSION_PARAM Session;
    GNSS_FIXDATA Fix;
    GNSS_FIXDATA LastFix;
    GNSS_FIXDATA_SATELLITE Satellites;
    QCOM_MODEM_QRTR_RX_REP Packet;
    dm_u32 Node,Port;
    dm_u16 Transaction;
    UCHAR SessionId;
    BOOL Enabled,SessionValid,Acquiring,Registered,Unlocked,Ready,Final,Mapped;
    BOOL TimeRequested;
    ULONGLONG Deadline,SatelliteTime,LastFixTime,NextFix,NextNmea;
};
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(GNSS,Context);

static void PublishNmea(GNSS *g,const GNSS_NMEA_DATA &nmea);
static void ServiceSerial(GNSS *g);
static void CancelStreams(GNSS *g,NTSTATUS status);

static NTSTATUS WinError() {
    switch(GetLastError()) {
    case ERROR_ACCESS_DENIED:return STATUS_ACCESS_DENIED;
    case ERROR_FILE_NOT_FOUND:case ERROR_PATH_NOT_FOUND:case ERROR_NOT_READY:return STATUS_DEVICE_NOT_READY;
    case ERROR_OPERATION_ABORTED:return STATUS_CANCELLED;
    default:return STATUS_IO_DEVICE_ERROR;
    }
}

static NTSTATUS CompleteFix(WDFREQUEST request,const GNSS_FIXDATA &fix) {
    size_t size=FIELD_OFFSET(GNSS_EVENT,FixData)+sizeof(fix);GNSS_EVENT *event;
    NTSTATUS status=WdfRequestRetrieveOutputBuffer(request,size,reinterpret_cast<void **>(&event),nullptr);
    if(!NT_SUCCESS(status))return status;
    memset(event,0,size);event->Size=static_cast<ULONG>(size);event->Version=GNSS_DRIVER_VERSION_4;
    event->EventType=GNSS_Event_FixAvailable;event->EventDataSize=sizeof(fix);event->FixData=fix;
    WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,size);return STATUS_PENDING;
}

static void Publish(GNSS *g,GNSS_FIXDATA fix,NTSTATUS status) {
    fix.Size=sizeof(fix);fix.Version=GNSS_DRIVER_VERSION_4;fix.FixSessionID=g->Session.FixSessionID;
    fix.FixStatus=status;fix.IsFinalFix=g->Session.SessionType==GNSS_FixSession_SingleShot||!NT_SUCCESS(status);
    if(!NT_SUCCESS(status)){GetSystemTimeAsFileTime(&fix.FixTimeStamp);fix.FixLevelOfDetails=0;}
    g->Fix=fix;g->Ready=TRUE;g->Final=fix.IsFinalFix;
    WDFREQUEST request;
    while(NT_SUCCESS(WdfIoQueueRetrieveNextRequest(g->FixQueue,&request))) {
        NTSTATUS completion=CompleteFix(request,fix);
        if(completion!=STATUS_PENDING)WdfRequestComplete(request,completion);else g->Ready=FALSE;
    }
}

static void Observe(GNSS *g,const QCOM_QMI_MSG &message) {
    if(!g->Acquiring||message.Flags!=QCOM_QMI_INDICATION)return;
    if(message.MsgId==0x25) {
        GNSS_FIXDATA_SATELLITE satellites;
        if(NT_SUCCESS(QcomGnssSatellites(message,&satellites))){g->Satellites=satellites;g->SatelliteTime=GetTickCount64();}
        return;
    }
    if(message.MsgId==0x27){g->TimeRequested=TRUE;return;}
    if(message.MsgId!=0x24)return;
    GNSS_FIXDATA fix;NTSTATUS status=QcomGnssPosition(message,g->SessionId,&fix);
    if(status==STATUS_SUCCESS) {
        if(g->SatelliteTime&&GetTickCount64()-g->SatelliteTime<=5000) {
            auto satellites=g->Satellites;
            if(NT_SUCCESS(QcomGnssUsedSatellites(message,&satellites))) {
                g->Satellites=satellites;fix.SatelliteData=satellites;fix.FixLevelOfDetails|=GNSS_FIXDETAIL_SATELLITE;
            }
        }
        g->LastFix=fix;g->LastFixTime=GetTickCount64();
    }
    if(!g->SessionValid||g->Final||status==STATUS_PENDING||status==STATUS_DATA_ERROR)return;
    ULONGLONG now=GetTickCount64();
    if(status==STATUS_SUCCESS&&g->Session.SessionType==GNSS_FixSession_ContinuousTracking&&now<g->NextFix)return;
    Publish(g,fix,status);
    g->NextFix=now+static_cast<ULONGLONG>(g->Session.ContinuousParam.PreferredInterval)*1000;
}

static NTSTATUS ReadPacket(GNSS *g,ULONG timeout,QCOM_QMI_MSG *message) {
    QCOM_MODEM_RX_REQ input={timeout,QCOM_MODEM_PORT_GNSS};DWORD bytes=0;
    if(!DeviceIoControl(g->Modem,QCOM_MODEM_QRTR_RX_IOCTL,&input,sizeof(input),&g->Packet,sizeof(g->Packet),&bytes,nullptr))return WinError();
    if(bytes!=sizeof(g->Packet)||!g->Packet.Bytes)return STATUS_TIMEOUT;
    QCOM_QRTR_PACKET packet;
    if(g->Packet.Bytes>sizeof(g->Packet.Data)||!QcomQrtrUnpack(g->Packet.Data,g->Packet.Bytes,&packet)||
       packet.SrcNode!=g->Node||packet.SrcPort!=g->Port||packet.DstPort!=QCOM_MODEM_PORT_GNSS||
       !QcomQmiDecode(packet.Payload,packet.Size,message))return STATUS_DATA_ERROR;
    return STATUS_SUCCESS;
}

static NTSTATUS Transact(GNSS *g,UCHAR *qmi,dm_u32 length,bool indication=false) {
    if(!length)return STATUS_INVALID_PARAMETER;
    QCOM_QMI_MSG sent;if(!QcomQmiDecode(qmi,length,&sent))return STATUS_INVALID_PARAMETER;
    UCHAR packet[1024];DWORD bytes=0;
    dm_u32 count=QcomQrtrPackV1(packet,sizeof(packet),QCOM_QRTR_TYPE_DATA,QCOM_QRTR_LOCAL_NODE,
        QCOM_MODEM_PORT_GNSS,g->Node,g->Port,qmi,length);
    if(!count)return STATUS_INVALID_PARAMETER;
    if(!DeviceIoControl(g->Modem,QCOM_MODEM_QRTR_TX_IOCTL,packet,count,nullptr,0,&bytes,nullptr))return WinError();
    bool acknowledged=false,reported=!indication;NTSTATUS reportStatus=STATUS_SUCCESS;
    ULONGLONG end=GetTickCount64()+3000;
    while(GetTickCount64()<end) {
        QCOM_QMI_MSG received;NTSTATUS status=ReadPacket(g,250,&received);
        if(status==STATUS_TIMEOUT||status==STATUS_DATA_ERROR)continue;
        if(!NT_SUCCESS(status))return status;
        Observe(g,received);
        if(received.MsgId!=sent.MsgId)continue;
        dm_u32 cursor=0;QCOM_QMI_TLV tlv;
        if(received.Flags==QCOM_QMI_RESPONSE&&received.TxnId==sent.TxnId) {
            while(QcomQmiTlvNext(received.Tlvs,received.TlvLen,&cursor,&tlv))if(tlv.Type==2&&tlv.Len==4) {
                dm_u16 result,error;memcpy(&result,tlv.Val,2);memcpy(&error,tlv.Val+2,2);
                if(result)return error==0x30?STATUS_INVALID_PARAMETER:error==0x5e?STATUS_NOT_SUPPORTED:STATUS_UNSUCCESSFUL;
                acknowledged=true;
            }
        } else if(indication&&received.Flags==QCOM_QMI_INDICATION) {
            while(QcomQmiTlvNext(received.Tlvs,received.TlvLen,&cursor,&tlv))if(tlv.Type==1&&tlv.Len==4) {
                dm_u32 result;memcpy(&result,tlv.Val,4);reported=true;
                reportStatus=result==0?STATUS_SUCCESS:result==2?STATUS_NOT_SUPPORTED:STATUS_UNSUCCESSFUL;
            }
        }
        if(acknowledged&&reported)return reportStatus;
    }
    return STATUS_IO_TIMEOUT;
}

static dm_u32 Begin(GNSS *g,UCHAR *qmi,size_t cap,dm_u16 message) {
    if(!++g->Transaction)++g->Transaction;
    return QcomQmiBegin(qmi,static_cast<dm_u32>(cap),QCOM_QMI_REQUEST,g->Transaction,message);
}

static NTSTATUS Register(GNSS *g,ULONGLONG mask) {
    UCHAR qmi[96];dm_u32 size=Begin(g,qmi,sizeof(qmi),0x21);dm_u32 client=1;UCHAR notify=1;
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,1,&mask,sizeof(mask));
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x10,"WOAG",4);
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x11,&client,sizeof(client));
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x12,&notify,sizeof(notify));QcomQmiFinish(qmi,size);
    return Transact(g,qmi,size);
}

static NTSTATUS EngineLock(GNSS *g,dm_u32 value) {
    UCHAR qmi[32];dm_u32 size=Begin(g,qmi,sizeof(qmi),0x3a);
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,1,&value,sizeof(value));QcomQmiFinish(qmi,size);
    return Transact(g,qmi,size,true);
}

static void DeleteClient(GNSS *g) {
    dm_u32 control[5]={6,0,0,QCOM_QRTR_LOCAL_NODE,QCOM_MODEM_PORT_GNSS};UCHAR packet[64];DWORD bytes=0;
    dm_u32 size=QcomQrtrPackV1(packet,sizeof(packet),6,QCOM_QRTR_LOCAL_NODE,QCOM_QRTR_PORT_CTRL,
        g->Node,QCOM_QRTR_PORT_CTRL,reinterpret_cast<dm_u8 *>(control),sizeof(control));
    DeviceIoControl(g->Modem,QCOM_MODEM_QRTR_TX_IOCTL,packet,size,nullptr,0,&bytes,nullptr);
}

static void StopEngine(GNSS *g) {
    if(g->Modem==INVALID_HANDLE_VALUE)return;
    bool active=g->Acquiring;g->Acquiring=FALSE;
    if(active) {
        UCHAR qmi[32];dm_u32 size=Begin(g,qmi,sizeof(qmi),0x23);
        size=QcomQmiAddTlv(qmi,sizeof(qmi),size,1,&g->SessionId,1);QcomQmiFinish(qmi,size);
        Transact(g,qmi,size);
    }
    if(g->Unlocked&&NT_SUCCESS(EngineLock(g,4)))g->Unlocked=FALSE;
    if(g->Registered){Register(g,0);g->Registered=FALSE;}
    if(g->Port)DeleteClient(g);
    g->TimeRequested=FALSE;
    g->LastFix={};g->Satellites={};g->SatelliteTime=g->LastFixTime=g->NextNmea=0;
}

static void ClearSession(GNSS *g) {
    g->SessionValid=g->Ready=g->Final=FALSE;g->Owner=nullptr;
    if(!g->SerialOwner)StopEngine(g);
    WdfIoQueuePurgeSynchronously(g->FixQueue);
    WdfIoQueueStart(g->FixQueue);
}

static NTSTATUS OpenModem(GNSS *g) {
    if(g->Modem==INVALID_HANDLE_VALUE) {
        g->Modem=CreateFileW(L"\\\\.\\QcomModem",GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,0,nullptr);
        if(g->Modem==INVALID_HANDLE_VALUE)return WinError();
    }
    QCOM_MODEM_SNAPSHOT snapshot;DWORD bytes=0;
    if(!DeviceIoControl(g->Modem,QCOM_MODEM_SNAPSHOT_IOCTL,nullptr,0,&snapshot,sizeof(snapshot),&bytes,nullptr))return WinError();
    if(bytes!=sizeof(snapshot)||!snapshot.MpssAlive||!snapshot.IpcrtrOpen)return STATUS_DEVICE_NOT_READY;
    for(dm_u32 i=0;i<snapshot.ServerCount&&i<QCOM_MODEM_MAX_QRTR_SERVERS;i++)if(snapshot.Servers[i].Service==0x10&&snapshot.Servers[i].Node!=QCOM_QRTR_LOCAL_NODE) {
        g->Node=snapshot.Servers[i].Node;g->Port=snapshot.Servers[i].Port;return STATUS_SUCCESS;
    }
    return STATUS_DEVICE_NOT_READY;
}

struct OPEN_REQUEST { GNSS *Device;NTSTATUS Status; };

static void OpenAsCaller(WDFREQUEST,void *context) {
    auto open=static_cast<OPEN_REQUEST *>(context);open->Status=OpenModem(open->Device);
}

static NTSTATUS InjectTime(GNSS *g,const GNSS_AGNSS_INJECTTIME &time) {
    ULARGE_INTEGER utc;utc.LowPart=time.UtcTime.dwLowDateTime;utc.HighPart=time.UtcTime.dwHighDateTime;
    if(utc.QuadPart<116444736000000000ULL)return STATUS_INVALID_PARAMETER;
    ULONGLONG milliseconds=(utc.QuadPart-116444736000000000ULL)/10000;
    if(milliseconds<946684800000ULL||milliseconds>4102444800000ULL)return STATUS_INVALID_PARAMETER;
    UCHAR qmi[64];dm_u32 size=Begin(g,qmi,sizeof(qmi),0x38);
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,1,&milliseconds,sizeof(milliseconds));
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,2,&time.TimeUncertainty,sizeof(time.TimeUncertainty));QcomQmiFinish(qmi,size);
    return Transact(g,qmi,size,true);
}

static NTSTATUS EnsureEngine(GNSS *g,WDFREQUEST request) {
    if(!g->Enabled)return STATUS_ACCESS_DENIED;
    if(g->Acquiring)return STATUS_SUCCESS;
    NTSTATUS status=OpenModem(g);
    if(status==STATUS_ACCESS_DENIED) {
        OPEN_REQUEST open={g,status};status=WdfRequestImpersonate(request,SecurityImpersonation,OpenAsCaller,&open);
        if(NT_SUCCESS(status))status=open.Status;
    }
    if(!NT_SUCCESS(status))return status;
    status=Register(g,0x13);if(!NT_SUCCESS(status)){DeleteClient(g);return status;}
    g->Registered=TRUE;
    g->Unlocked=TRUE;status=EngineLock(g,1);if(!NT_SUCCESS(status)){StopEngine(g);return status;}
    UCHAR qmi[128];dm_u32 mode=4,size=Begin(g,qmi,sizeof(qmi),0x4a);
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,1,&mode,sizeof(mode));QcomQmiFinish(qmi,size);
    status=Transact(g,qmi,size,true);if(!NT_SUCCESS(status)){StopEngine(g);return status;}
    GNSS_AGNSS_INJECTTIME time={};time.Size=sizeof(time);time.Version=GNSS_DRIVER_VERSION_4;
    GetSystemTimeAsFileTime(&time.UtcTime);time.TimeUncertainty=60000;
    InjectTime(g,time);
    if(!++g->SessionId)++g->SessionId;
    dm_u32 recurrence=1,intermediate=1,interval=1000;
    size=Begin(g,qmi,sizeof(qmi),0x22);
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,1,&g->SessionId,1);
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x10,&recurrence,sizeof(recurrence));
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x12,&intermediate,sizeof(intermediate));
    size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x13,&interval,sizeof(interval));QcomQmiFinish(qmi,size);
    g->Acquiring=TRUE;
    status=Transact(g,qmi,size);if(!NT_SUCCESS(status)){StopEngine(g);return status;}
    SetEvent(g->Wake);return STATUS_SUCCESS;
}

static NTSTATUS StartEngine(GNSS *g,const GNSS_FIXSESSION_PARAM &session,WDFREQUEST request) {
    if(!g->Enabled)return STATUS_ACCESS_DENIED;
    if(session.SessionType!=GNSS_FixSession_SingleShot&&session.SessionType!=GNSS_FixSession_ContinuousTracking)return STATUS_NOT_SUPPORTED;
    if(session.HorizontalConfidence>100)return STATUS_INVALID_PARAMETER;
    ClearSession(g);NTSTATUS status=EnsureEngine(g,request);if(!NT_SUCCESS(status))return status;
    g->Session=session;g->Owner=WdfRequestGetFileObject(request);g->SessionValid=TRUE;g->NextFix=0;
    ULONG timeout=session.SingleShotParam.ResponseTime?std::min(session.SingleShotParam.ResponseTime,600ul):120;
    g->Deadline=GetTickCount64()+static_cast<ULONGLONG>(timeout)*1000;
    return STATUS_SUCCESS;
}

static DWORD WINAPI Receive(void *parameter) {
    GNSS *g=static_cast<GNSS *>(parameter);HANDLE events[]={g->Stop,g->Wake};
    for(;;) {
        if(WaitForSingleObject(g->Stop,0)==WAIT_OBJECT_0)break;
        WdfWaitLockAcquire(g->Lock,nullptr);
        bool active=g->Acquiring;
        if(active) {
            QCOM_QMI_MSG message;NTSTATUS status=ReadPacket(g,0,&message);
            if(status==STATUS_SUCCESS)Observe(g,message);
            else if(status!=STATUS_TIMEOUT&&status!=STATUS_DATA_ERROR) {
                if(g->SessionValid&&!g->Final)Publish(g,{},status);
                CancelStreams(g,status);StopEngine(g);
            }
            if(g->SessionValid&&!g->Final&&g->Session.SessionType==GNSS_FixSession_SingleShot&&GetTickCount64()>=g->Deadline)Publish(g,{},STATUS_IO_TIMEOUT);
            if(g->TimeRequested) {
                g->TimeRequested=FALSE;GNSS_AGNSS_INJECTTIME time={};time.Size=sizeof(time);time.Version=GNSS_DRIVER_VERSION_4;
                GetSystemTimeAsFileTime(&time.UtcTime);time.TimeUncertainty=60000;InjectTime(g,time);
            }
            ServiceSerial(g);
            ULONGLONG now=GetTickCount64();
            if(g->Acquiring&&now>=g->NextNmea) {
                GNSS_NMEA_DATA sentences[32];
                auto fix=g->LastFixTime&&now-g->LastFixTime<=5000?&g->LastFix:nullptr;
                auto satellites=g->SatelliteTime&&now-g->SatelliteTime<=5000?&g->Satellites:nullptr;
                size_t count=QcomGnssNmeaEncode(fix,satellites,sentences,ARRAYSIZE(sentences));
                for(size_t i=0;i<count;i++)PublishNmea(g,sentences[i]);
                g->NextNmea=now+1000;ServiceSerial(g);
            }
            if(g->Final&&!g->SerialOwner)StopEngine(g);
        }
        WdfWaitLockRelease(g->Lock);
        if(WaitForMultipleObjects(ARRAYSIZE(events),events,FALSE,active?50:INFINITE)==WAIT_OBJECT_0)break;
    }
    return 0;
}

#include "serial.inc"

static NTSTATUS Command(GNSS *g,GNSS_DRIVERCOMMAND_PARAM *command,size_t length) {
    size_t offset=FIELD_OFFSET(GNSS_DRIVERCOMMAND_PARAM,CommandData);
    if(length<offset||command->Size<offset||command->Size>length||command->CommandDataSize>command->Size-offset||command->Version<GNSS_DRIVER_VERSION_4)return STATUS_INVALID_PARAMETER;
    ULONG value=0;if(command->CommandDataSize>=sizeof(value))memcpy(&value,command->CommandData,sizeof(value));
    switch(command->CommandType) {
    case GNSS_SetLocationServiceEnabled:
        if(command->CommandDataSize!=sizeof(BOOL))return STATUS_INVALID_PARAMETER;
        g->Enabled=value!=0;if(!g->Enabled){ClearSession(g);CancelStreams(g,STATUS_ACCESS_DENIED);StopEngine(g);}return STATUS_SUCCESS;
    case GNSS_SetLocationNIRequestAllowed:
        return command->CommandDataSize==sizeof(BOOL)?STATUS_SUCCESS:STATUS_INVALID_PARAMETER;
    case GNSS_ForceSatelliteSystem:
        return command->CommandDataSize==sizeof(ULONG)&&value==GNSS_SATELLITE_ANY?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;
    case GNSS_ForceOperationMode:
        return command->CommandDataSize==sizeof(ULONG)&&(value==GNSS_OPERMODE_ANY||value==GNSS_OPERMODE_MSS)?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;
    case GNSS_ResetEngine:
        ClearSession(g);CancelStreams(g,STATUS_CANCELLED);StopEngine(g);return STATUS_SUCCESS;
    case GNSS_ClearAgnssData: {
        if(command->CommandDataSize)return STATUS_INVALID_PARAMETER;
        ClearSession(g);CancelStreams(g,STATUS_CANCELLED);StopEngine(g);
        NTSTATUS status=OpenModem(g);if(!NT_SUCCESS(status))return status;
        UCHAR qmi[32],all=1;dm_u32 size=Begin(g,qmi,sizeof(qmi),0x44);
        size=QcomQmiAddTlv(qmi,sizeof(qmi),size,1,&all,1);QcomQmiFinish(qmi,size);
        status=Transact(g,qmi,size,true);DeleteClient(g);return status;
    }
    default:return STATUS_NOT_SUPPORTED;
    }
}

static void Control(WDFQUEUE queue,WDFREQUEST request,size_t,size_t input,ULONG code) {
    GNSS *g=Context(WdfIoQueueGetDevice(queue));
    NTSTATUS status=STATUS_NOT_SUPPORTED;size_t information=0;void *buffer=nullptr;
    WdfWaitLockAcquire(g->Lock,nullptr);
    auto file=WdfRequestGetFileObject(request);STREAM *stream=file?Stream(file):nullptr;
    if(DEVICE_TYPE_FROM_CTL_CODE(code)==FILE_DEVICE_SERIAL_PORT) {
        status=SerialControl(g,request,code,&information);
        WdfWaitLockRelease(g->Lock);if(status!=STATUS_PENDING)WdfRequestCompleteWithInformation(request,status,information);return;
    }
    if(!stream||stream->Serial) {
        WdfWaitLockRelease(g->Lock);WdfRequestComplete(request,STATUS_ACCESS_DENIED);return;
    }
    switch(code) {
    case IOCTL_GNSS_GET_DEVICE_CAPABILITY: {
        GNSS_DEVICE_CAPABILITY *cap;
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*cap),reinterpret_cast<void **>(&cap),nullptr);
        if(NT_SUCCESS(status)){*cap={};cap->Size=sizeof(*cap);cap->Version=GNSS_DRIVER_VERSION_4;cap->SupportContinuousTracking=TRUE;information=sizeof(*cap);}break;
    }
    case IOCTL_GNSS_GET_CHIPSETINFO: {
        GNSS_CHIPSETINFO *chip;
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*chip),reinterpret_cast<void **>(&chip),nullptr);
        if(NT_SUCCESS(status)){*chip={};chip->Size=sizeof(*chip);chip->Version=GNSS_DRIVER_VERSION_4;
            wcscpy_s(chip->ManufacturerID,L"Qualcomm");wcscpy_s(chip->HardwareID,L"SM8750");information=sizeof(*chip);}break;
    }
    case IOCTL_GNSS_SEND_PLATFORM_CAPABILITY:
        status=WdfRequestRetrieveInputBuffer(request,sizeof(GNSS_PLATFORM_CAPABILITY),&buffer,nullptr);
        if(NT_SUCCESS(status)){auto cap=static_cast<GNSS_PLATFORM_CAPABILITY *>(buffer);if(cap->Size<sizeof(*cap)||cap->Size>input||cap->Version<GNSS_DRIVER_VERSION_4)status=STATUS_INVALID_PARAMETER;}break;
    case IOCTL_GNSS_SEND_DRIVERCOMMAND:
        status=WdfRequestRetrieveInputBuffer(request,FIELD_OFFSET(GNSS_DRIVERCOMMAND_PARAM,CommandData),&buffer,nullptr);
        if(NT_SUCCESS(status))status=Command(g,static_cast<GNSS_DRIVERCOMMAND_PARAM *>(buffer),input);break;
    case IOCTL_GNSS_START_FIXSESSION:
    case IOCTL_GNSS_MODIFY_FIXSESSION:
        status=WdfRequestRetrieveInputBuffer(request,sizeof(GNSS_FIXSESSION_PARAM),&buffer,nullptr);
        if(NT_SUCCESS(status)) {
            auto session=static_cast<GNSS_FIXSESSION_PARAM *>(buffer);
            if(session->Size<sizeof(*session)||session->Size>input)status=STATUS_INVALID_PARAMETER;
            else if(code==IOCTL_GNSS_START_FIXSESSION&&g->SessionValid)status=STATUS_DEVICE_BUSY;
            else if(code==IOCTL_GNSS_MODIFY_FIXSESSION&&(!g->SessionValid||session->FixSessionID!=g->Session.FixSessionID||g->Owner!=WdfRequestGetFileObject(request)))status=STATUS_INVALID_PARAMETER;
            else status=StartEngine(g,*session,request);
        }break;
    case IOCTL_GNSS_LISTEN_NMEA:
        if(!g->Enabled){status=STATUS_ACCESS_DENIED;break;}
        status=WdfRequestRetrieveOutputBuffer(request,FIELD_OFFSET(GNSS_EVENT,NmeaData)+sizeof(GNSS_NMEA_DATA),&buffer,nullptr);
        if(NT_SUCCESS(status)) {
            stream->Listening=TRUE;
            if(stream->NmeaCount) {
                status=CompleteNmea(request,stream->Nmea[stream->NmeaHead]);
                if(status==STATUS_PENDING){stream->NmeaHead=(stream->NmeaHead+1)%ARRAYSIZE(stream->Nmea);stream->NmeaCount--;}
            } else {status=WdfRequestForwardToIoQueue(request,stream->NmeaQueue);if(NT_SUCCESS(status))status=STATUS_PENDING;}
        }break;
    case IOCTL_GNSS_INJECT_AGNSS: {
        const size_t offset=FIELD_OFFSET(GNSS_AGNSS_INJECT,Time);
        status=WdfRequestRetrieveInputBuffer(request,offset,&buffer,nullptr);if(!NT_SUCCESS(status))break;
        auto injection=static_cast<GNSS_AGNSS_INJECT *>(buffer);
        if(injection->Size<offset||injection->Size>input||injection->Version<GNSS_DRIVER_VERSION_4||
           injection->InjectionDataSize>injection->Size-offset){status=STATUS_INVALID_PARAMETER;break;}
        if(!NT_SUCCESS(injection->InjectionStatus)){status=STATUS_SUCCESS;break;}
        if(!g->Enabled){status=STATUS_ACCESS_DENIED;break;}
        if(!g->Acquiring){status=STATUS_DEVICE_NOT_READY;break;}
        if(injection->InjectionType==GNSS_AGNSS_TimeInjection) {
            if(injection->InjectionDataSize!=sizeof(GNSS_AGNSS_INJECTTIME)||injection->Time.Size!=sizeof(GNSS_AGNSS_INJECTTIME))status=STATUS_INVALID_PARAMETER;
            else status=InjectTime(g,injection->Time);
        } else if(injection->InjectionType==GNSS_AGNSS_PositionInjection) {
            if(injection->InjectionDataSize!=sizeof(GNSS_AGNSS_INJECTPOSITION)||injection->Position.Size!=sizeof(GNSS_AGNSS_INJECTPOSITION)){status=STATUS_INVALID_PARAMETER;break;}
            auto &position=injection->Position;auto &basic=position.BasicData;auto &accuracy=position.AccuracyData;
            if(!std::isfinite(basic.Latitude)||basic.Latitude< -90||basic.Latitude>90||
               !std::isfinite(basic.Longitude)||basic.Longitude< -180||basic.Longitude>180||
               accuracy.HorizontalAccuracy==MAXDWORD||!accuracy.HorizontalConfidence||accuracy.HorizontalConfidence>100){status=STATUS_INVALID_PARAMETER;break;}
            UCHAR qmi[128],confidence=static_cast<UCHAR>(accuracy.HorizontalConfidence);float uncertainty=static_cast<float>(accuracy.HorizontalAccuracy);
            dm_u32 size=Begin(g,qmi,sizeof(qmi),0x39);
            size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x10,&basic.Latitude,sizeof(basic.Latitude));
            size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x11,&basic.Longitude,sizeof(basic.Longitude));
            size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x12,&uncertainty,sizeof(uncertainty));
            size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x13,&confidence,sizeof(confidence));
            size=QcomQmiAddTlv(qmi,sizeof(qmi),size,0x1c,&position.Age,sizeof(position.Age));QcomQmiFinish(qmi,size);
            status=Transact(g,qmi,size,true);
        } else status=STATUS_NOT_SUPPORTED;
        break;
    }
    case IOCTL_GNSS_STOP_FIXSESSION:
        status=WdfRequestRetrieveInputBuffer(request,sizeof(GNSS_STOPFIXSESSION_PARAM),&buffer,nullptr);
        if(NT_SUCCESS(status)) {
            auto session=static_cast<GNSS_STOPFIXSESSION_PARAM *>(buffer);
            if(session->Size<sizeof(*session)||session->Size>input||!g->SessionValid||session->FixSessionID!=g->Session.FixSessionID||g->Owner!=WdfRequestGetFileObject(request))status=STATUS_INVALID_PARAMETER;
            else ClearSession(g);
        }break;
    case IOCTL_GNSS_GET_FIXDATA:
        status=WdfRequestRetrieveInputBuffer(request,sizeof(ULONG),&buffer,nullptr);
        if(NT_SUCCESS(status)) {
            if(!g->SessionValid||*static_cast<ULONG *>(buffer)!=g->Session.FixSessionID||g->Owner!=WdfRequestGetFileObject(request))status=STATUS_INVALID_PARAMETER;
            else if(g->Ready){status=CompleteFix(request,g->Fix);if(status==STATUS_PENDING)g->Ready=FALSE;}
            else {status=WdfRequestForwardToIoQueue(request,g->FixQueue);if(NT_SUCCESS(status))status=STATUS_PENDING;}
        }break;
    }
    WdfWaitLockRelease(g->Lock);
    if(status!=STATUS_PENDING)WdfRequestCompleteWithInformation(request,status,information);
}

static void FileCleanup(WDFFILEOBJECT file) {
    GNSS *g=Context(WdfFileObjectGetDevice(file));WdfWaitLockAcquire(g->Lock,nullptr);
    STREAM *stream=Stream(file);
    if(g->SerialOwner==file){g->SerialOwner=nullptr;if(!g->SessionValid||g->Final)StopEngine(g);}
    if(g->Owner==file)ClearSession(g);
    if(stream->Linked)WdfCollectionRemove(g->Files,file);
    WDFQUEUE queues[]={stream->ReadQueue,stream->NmeaQueue,stream->WaitQueue};
    for(auto queue:queues)if(queue){WdfIoQueuePurgeSynchronously(queue);WdfObjectDelete(queue);}
    WdfWaitLockRelease(g->Lock);
}

static NTSTATUS Enter(WDFDEVICE device,WDF_POWER_DEVICE_STATE) {
    GNSS *g=Context(device);ResetEvent(g->Stop);ResetEvent(g->Wake);
    g->Thread=CreateThread(nullptr,0,Receive,g,0,nullptr);return g->Thread?STATUS_SUCCESS:WinError();
}

static NTSTATUS Exit(WDFDEVICE device,WDF_POWER_DEVICE_STATE) {
    GNSS *g=Context(device);SetEvent(g->Stop);
    if(g->Thread){WaitForSingleObject(g->Thread,INFINITE);CloseHandle(g->Thread);g->Thread=nullptr;}
    WdfWaitLockAcquire(g->Lock,nullptr);ClearSession(g);CancelStreams(g,STATUS_DEVICE_NOT_READY);StopEngine(g);
    if(g->Modem!=INVALID_HANDLE_VALUE){CloseHandle(g->Modem);g->Modem=INVALID_HANDLE_VALUE;}
    g->Node=g->Port=0;WdfWaitLockRelease(g->Lock);return STATUS_SUCCESS;
}

static void Cleanup(WDFOBJECT object) {
    GNSS *g=Context(object);
    if(g->Stop)CloseHandle(g->Stop);if(g->Wake)CloseHandle(g->Wake);
    if(g->Mapped) {
        DECLARE_CONST_UNICODE_STRING(map,L"SERIALCOMM");WDFKEY key;
        if(NT_SUCCESS(WdfDeviceOpenDevicemapKey(static_cast<WDFDEVICE>(object),&map,KEY_SET_VALUE,WDF_NO_OBJECT_ATTRIBUTES,&key))) {
            DECLARE_CONST_UNICODE_STRING(entry,L"\\Device\\QcomGnss");WdfRegistryRemoveValue(key,&entry);WdfRegistryClose(key);
        }
    }
}

static NTSTATUS Add(WDFDRIVER,PWDFDEVICE_INIT init) {
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);pnp.EvtDeviceD0Entry=Enter;pnp.EvtDeviceD0Exit=Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&pnp);
    WDF_FILEOBJECT_CONFIG files;WDF_FILEOBJECT_CONFIG_INIT(&files,FileCreate,WDF_NO_EVENT_CALLBACK,FileCleanup);
    WDF_OBJECT_ATTRIBUTES fileAttributes;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&fileAttributes,STREAM);
    WdfDeviceInitSetFileObjectConfig(init,&files,&fileAttributes);
    WDF_OBJECT_ATTRIBUTES requestAttributes;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&requestAttributes,READ_REQUEST);
    WdfDeviceInitSetRequestAttributes(init,&requestAttributes);
    WDF_OBJECT_ATTRIBUTES attributes;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes,GNSS);
    attributes.ExecutionLevel=WdfExecutionLevelPassive;attributes.SynchronizationScope=WdfSynchronizationScopeNone;attributes.EvtCleanupCallback=Cleanup;
    WDFDEVICE device;NTSTATUS status=WdfDeviceCreate(&init,&attributes,&device);if(!NT_SUCCESS(status))return status;
    GNSS *g=Context(device);g->Modem=INVALID_HANDLE_VALUE;g->Enabled=LocationEnabled();
    g->Stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);g->Wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!g->Stop||!g->Wake)return WinError();
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);attributes.ParentObject=device;
    status=WdfWaitLockCreate(&attributes,&g->Lock);if(!NT_SUCCESS(status))return status;
    status=WdfCollectionCreate(&attributes,&g->Files);if(!NT_SUCCESS(status))return status;
    WDF_IO_QUEUE_CONFIG config;WDF_IO_QUEUE_CONFIG_INIT(&config,WdfIoQueueDispatchManual);config.PowerManaged=WdfFalse;
    status=WdfIoQueueCreate(device,&config,WDF_NO_OBJECT_ATTRIBUTES,&g->FixQueue);if(!NT_SUCCESS(status))return status;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&config,WdfIoQueueDispatchParallel);config.EvtIoDeviceControl=Control;
    config.EvtIoRead=SerialRead;config.EvtIoWrite=SerialWrite;
    status=WdfIoQueueCreate(device,&config,WDF_NO_OBJECT_ATTRIBUTES,nullptr);if(!NT_SUCCESS(status))return status;
    DECLARE_CONST_UNICODE_STRING(native,L"GNSS");DECLARE_CONST_UNICODE_STRING(serial,L"NMEA");
    status=WdfDeviceCreateDeviceInterface(device,&GnssInterface,&native);if(!NT_SUCCESS(status))return status;
    status=WdfDeviceCreateDeviceInterface(device,&SerialInterface,&serial);if(!NT_SUCCESS(status))return status;
    return CreateSerialPort(device);
}

extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING registry) {
    WDF_DRIVER_CONFIG config;WDF_DRIVER_CONFIG_INIT(&config,Add);
    return WdfDriverCreate(object,registry,WDF_NO_OBJECT_ATTRIBUTES,&config,WDF_NO_HANDLE);
}
