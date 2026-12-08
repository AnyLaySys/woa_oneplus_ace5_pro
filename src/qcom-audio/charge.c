#include <ntifs.h>
#include <wdmsec.h>
#include "sia9177.h"
#include "..\ti-batt\power.h"
static HANDLE ThermalKey;
static BOOLEAN ThermalHeld;
static UNICODE_STRING ThermalName=RTL_CONSTANT_STRING(L"ThermalHeld");
BOOLEAN QchThermalHeld(VOID){return ThermalHeld;}
static KSPIN_LOCK Lock;
static PDEVICE_OBJECT Control,SensorControl,RecordControl,AppControl;
static BOOLEAN ControlDeleted;
static PDRIVER_DISPATCH Prev[IRP_MJ_MAXIMUM_FUNCTION+1];
static PDRIVER_UNLOAD PrevUnload;
static UNICODE_STRING CredentialPath;
static QCH_LINK Snapshot;
static ALS_CHARGE_REQUEST ProtocolRequest;
static UCHAR AuthKey[16];
static BOOLEAN AuthReady;
static ULONG Age(ULONGLONG Now,ULONGLONG At){return At&&At<=Now?(ULONG)min(Now-At,0xffffffffull):0xffffffffu;}
static LIST_ENTRY AppListeners;
typedef struct {LIST_ENTRY Link;PKEVENT Event;} QCH_APP_LISTENER;
static ALS_CHARGE_APP_DATA AppData={{ALS_CHARGE_CONTROL_ABI}};
static BOOLEAN ChargeOnline(const QCH_LINK *C,ULONGLONG Now)
{
    return C->Connection && C->UsbOnline && C->OnlineAt && Now-C->OnlineAt<=3000;
}
static ALS_CHARGE_CONTROL_DATA ChargeState(const QCH_LINK *C,ULONGLONG Now)
{
    BOOLEAN Online=ChargeOnline(C,Now);
    BOOLEAN Visible=Online || (C->Connection && Now<C->SwitchUntil);
    ULONG Busy=Visible?(C->Probe || ProtocolRequest.Action==AlsChargeDetect?1u:ProtocolRequest.Action || Now<C->SwitchUntil?2u:0u):0;
    ALS_CHARGE_CONTROL_DATA State={ALS_CHARGE_CONTROL_ABI,Visible?C->Connection:0,Visible?C->Supported:0,Visible?C->Tested:0,
        Online?QchActiveProtocol(C):0,Visible?C->Selection:0,Busy};
    return State;
}
static VOID ChargeSignal(VOID)
{
    for(PLIST_ENTRY E=AppListeners.Flink;E!=&AppListeners;E=E->Flink)
        KeSetEvent(CONTAINING_RECORD(E,QCH_APP_LISTENER,Link)->Event,IO_NO_INCREMENT,FALSE);
}
static VOID ChargePublishApp(ULONGLONG Now)
{
    const QCH_LINK *C=&Snapshot;
    ALS_CHARGE_APP_DATA State={0};
    State.Control=ChargeState(C,Now);
    if(C->BatteryValid && Age(Now,C->SampleTimeMs)<=QCB_POWER_MAX_AGE_MS){
        State.Valid=1;State.Soc=C->Soc;State.Temperature=C->Temperature;State.PackMv=C->PackVoltage;State.SampleTimeMs=C->SampleTimeMs;
        State.PackMa=((LONG)C->PackCurrent/20)*20;State.Remaining=C->Remaining;State.FullMah=C->FullMah;
        if(C->CellValid){State.Cell1=C->Cell1Mv;State.Cell2=C->Cell2Mv;}
    }
    if(State.Control.Connection){
        if(Age(Now,C->VoltageAt)<=QCB_SOURCE_MAX_AGE_MS){State.UsbMv=(C->UsbVoltage/10000)*10;State.UsbSampleTimeMs=C->VoltageAt;}
        State.Hold=ThermalHeld?3u:C->Policy.Hold;
    }
    ULONG Size=FIELD_OFFSET(ALS_CHARGE_APP_DATA,UsbSampleTimeMs);
    BOOLEAN Changed=RtlCompareMemory(&State,&AppData,Size)!=Size;
    AppData=State;if(Changed)ChargeSignal();
}
BOOLEAN QchAuthAvailable(VOID) {KIRQL I;KeAcquireSpinLock(&Lock,&I);BOOLEAN R=AuthReady;KeReleaseSpinLock(&Lock,I);return R;}
VOID QchDiscardAuth(VOID) {KIRQL I;KeAcquireSpinLock(&Lock,&I);RtlSecureZeroMemory(AuthKey,sizeof(AuthKey));AuthReady=FALSE;KeReleaseSpinLock(&Lock,I);}
BOOLEAN QchTakeAuth(UCHAR *Key) {
    KIRQL I;KeAcquireSpinLock(&Lock,&I);BOOLEAN R=AuthReady;
    if(R){RtlCopyMemory(Key,AuthKey,sizeof(AuthKey));RtlSecureZeroMemory(AuthKey,sizeof(AuthKey));AuthReady=FALSE;}
    KeReleaseSpinLock(&Lock,I);return R;
}
VOID QchPublish(const QCH_LINK *C)
{
    KIRQL I;KeAcquireSpinLock(&Lock,&I);
    Snapshot=*C;ChargePublishApp(KeQueryInterruptTime()/10000);
    KeReleaseSpinLock(&Lock,I);
}
ULONG QchTakeProtocol(ULONG Connection)
{
    KIRQL I;KeAcquireSpinLock(&Lock,&I);
    ULONG Action=Connection==ProtocolRequest.Connection?ProtocolRequest.Action:0;
    ProtocolRequest.Action=0;
    KeReleaseSpinLock(&Lock,I);return Action;
}
static const GUID BatteryGuid={0x72631e54,0x78a4,0x11d0,{0xbc,0xf7,0x00,0xaa,0x00,0xb7,0xb3,0x2a}};
static NTSTATUS BatteryIo(PDEVICE_OBJECT Device,ULONG Code,VOID *In,ULONG InSize,VOID *Out,ULONG OutSize)
{
    KEVENT Event;IO_STATUS_BLOCK Io;LARGE_INTEGER Timeout;
    KeInitializeEvent(&Event,NotificationEvent,FALSE);
    PIRP Irp=IoBuildDeviceIoControlRequest(Code,Device,In,InSize,Out,OutSize,TRUE,&Event,&Io);
    if(!Irp) return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS Status=IoCallDriver(Device,Irp);
    if(Status==STATUS_PENDING) {
        Timeout.QuadPart=-9000000LL;
        Status=KeWaitForSingleObject(&Event,Executive,KernelMode,FALSE,&Timeout);
        if(Status==STATUS_TIMEOUT) { IoCancelIrp(Irp);KeWaitForSingleObject(&Event,Executive,KernelMode,FALSE,NULL);return STATUS_IO_TIMEOUT; }
        Status=Io.Status;
    }
    return Status;
}
BOOLEAN QchBatteryGuard(QCH_LINK *C)
{
    PWSTR Names=NULL;PFILE_OBJECT File=NULL;PDEVICE_OBJECT Device=NULL;UNICODE_STRING Name;
    QCB_SOURCE Source={C->OnlineAt,1,C->UsbOnline};QCB_POWER P={0};
    ULONGLONG Now=KeQueryInterruptTime()/10000;
    Source.Valid=C->OnlineAt<=Now && Now-C->OnlineAt<=QCB_SOURCE_MAX_AGE_MS;
    NTSTATUS Status=IoGetDeviceInterfaces(&BatteryGuid,NULL,0,&Names);
    if(NT_SUCCESS(Status)) {
        if(!Names[0]) Status=STATUS_DEVICE_NOT_READY;
        else {
            RtlInitUnicodeString(&Name,Names);
            Status=IoGetDeviceObjectPointer(&Name,FILE_READ_DATA,&File,&Device);
            if(NT_SUCCESS(Status)) {
                Status=BatteryIo(Device,QCB_POWER_EXCHANGE,&Source,sizeof(Source),&P,sizeof(P));

                ObDereferenceObject(File);
            }
        }
        ExFreePool(Names);
    }
    C->CellValid=P.CellValid==1 && P.Cell1Mv>=2500 && P.Cell1Mv<=5000 && P.Cell2Mv>=2500 && P.Cell2Mv<=5000 &&
        P.Cell1Mv+P.Cell2Mv+100>=P.VoltageMv && P.Cell1Mv+P.Cell2Mv<=P.VoltageMv+100;C->Cell1Mv=P.Cell1Mv;C->Cell2Mv=P.Cell2Mv;
    C->BatteryStatus=P.BatteryStatus;C->GaugeCvMv=P.ChargingVoltageMv;C->GaugeCcMa=P.ChargingCurrentMa;
    // The exchange can return a gauge sample produced while the IO is in flight.
    Now=KeQueryInterruptTime()/10000;
    C->GuardAt=Now;
    if(NT_SUCCESS(Status)) {
        C->SampleTimeMs=P.SampleTimeMs;C->Temperature=P.TemperatureDeciK;C->PackVoltage=P.VoltageMv;
        C->PackCurrent=(ULONG)P.CurrentMa;C->Remaining=P.RemainingMah;C->Soc=P.Soc;C->FullMah=P.FullMah;
    }
    C->BatteryValid=NT_SUCCESS(Status) && P.Valid && P.SampleTimeMs && P.SampleTimeMs<=Now && Now-P.SampleTimeMs<=QCB_POWER_MAX_AGE_MS;
    if(C->BatteryValid){
        BOOLEAN Held=P.TemperatureDeciK>=ALS_CHARGE_TEMP_LIMIT_DK ||
            (ThermalHeld && P.TemperatureDeciK>ALS_CHARGE_TEMP_RESUME_DK);
        if(Held!=ThermalHeld){
            ULONG Value=Held;
            if(NT_SUCCESS(ZwSetValueKey(ThermalKey,&ThermalName,0,REG_DWORD,&Value,sizeof(Value))))ThermalHeld=Held;
        }
    }
    C->GuardGood=C->BatteryValid &&
        P.TemperatureDeciK<ALS_CHARGE_TEMP_LIMIT_DK && C->CellValid && P.VoltageMv<=9200 && P.Soc<=100;
    return C->GuardGood;
}

static NTSTATUS SensorRead(PIO_STACK_LOCATION S,PIRP Irp,ULONG *Bytes) {
    if(S->Parameters.DeviceIoControl.InputBufferLength!=sizeof(ULONG))return STATUS_INVALID_PARAMETER;
    if(S->Parameters.DeviceIoControl.OutputBufferLength<sizeof(QCOM_ROTATION))return STATUS_BUFFER_TOO_SMALL;
    ULONG sensor=*(ULONG*)Irp->AssociatedIrp.SystemBuffer;NTSTATUS Status=QcomSensorQuery(sensor,Irp->AssociatedIrp.SystemBuffer);
    if(NT_SUCCESS(Status))*Bytes=sizeof(QCOM_ROTATION);return Status;
}
static NTSTATUS ChargeControl(PIO_STACK_LOCATION S,PIRP Irp,ULONG *Bytes)
{
    if(S->Parameters.DeviceIoControl.InputBufferLength!=sizeof(ALS_CHARGE_REQUEST))return STATUS_INVALID_PARAMETER;
    if(S->Parameters.DeviceIoControl.OutputBufferLength<sizeof(ALS_CHARGE_CONTROL_DATA))return STATUS_BUFFER_TOO_SMALL;
    ALS_CHARGE_REQUEST Request=*(ALS_CHARGE_REQUEST*)Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS Status=STATUS_SUCCESS;KIRQL I;KeAcquireSpinLock(&Lock,&I);
    const QCH_LINK *C=&Snapshot;
    ULONGLONG Now=KeQueryInterruptTime()/10000;
    if(ControlDeleted)Status=STATUS_DEVICE_REMOVED;
    else if(Request.Action){
        if(!ChargeOnline(C,Now) || Request.Connection!=C->Connection)Status=STATUS_DEVICE_NOT_CONNECTED;
        else if(Request.Action==AlsChargeDetect && (!QchActiveProtocol(C) || !C->GuardGood || !(ALS_CHARGE_FAST_MODES&~C->Tested)))Status=STATUS_DEVICE_NOT_READY;
        else if(Request.Action!=AlsChargeDetect &&
                ((Request.Action!=AlsChargeNormal && Request.Action!=AlsChargeVooc && Request.Action!=AlsChargeUfcs &&
                  Request.Action!=AlsChargeQc && Request.Action!=AlsChargeLegacyVooc && Request.Action!=AlsChargeBypass) || !(C->Supported&Request.Action)))Status=STATUS_NOT_SUPPORTED;
        else if(C->Probe || ProtocolRequest.Action || C->Closing || C->Phase==92 || Now<C->SwitchUntil)Status=STATUS_DEVICE_BUSY;
        else {ProtocolRequest=Request;ChargePublishApp(Now);}
    }
    ALS_CHARGE_CONTROL_DATA State=ChargeState(C,Now);
    KeReleaseSpinLock(&Lock,I);
    if(NT_SUCCESS(Status)){*(ALS_CHARGE_CONTROL_DATA*)Irp->AssociatedIrp.SystemBuffer=State;*Bytes=sizeof(State);}
    return Status;
}
static NTSTATUS ChargeListen(PIO_STACK_LOCATION S,PIRP Irp)
{
    if(Irp->RequestorMode!=UserMode || S->Parameters.DeviceIoControl.InputBufferLength!=sizeof(HANDLE))
        return STATUS_INVALID_PARAMETER;
    PKEVENT Event;
    NTSTATUS Status=ObReferenceObjectByHandle(*(HANDLE*)Irp->AssociatedIrp.SystemBuffer,EVENT_MODIFY_STATE,
        *ExEventObjectType,UserMode,(PVOID*)&Event,NULL);
    if(!NT_SUCCESS(Status))return Status;
    QCH_APP_LISTENER *Listener=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*Listener),'aChQ');
    if(!Listener){ObDereferenceObject(Event);return STATUS_INSUFFICIENT_RESOURCES;}
    Listener->Event=Event;
    KIRQL I;KeAcquireSpinLock(&Lock,&I);
    if(ControlDeleted)Status=STATUS_DEVICE_REMOVED;
    else if(S->FileObject->FsContext)Status=STATUS_DEVICE_BUSY;
    else {S->FileObject->FsContext=Listener;InsertTailList(&AppListeners,&Listener->Link);}
    KeReleaseSpinLock(&Lock,I);
    if(!NT_SUCCESS(Status)){ObDereferenceObject(Event);ExFreePoolWithTag(Listener,'aChQ');}
    return Status;
}
static NTSTATUS ChargeAppDispatch(PIO_STACK_LOCATION S,PIRP Irp,ULONG *Bytes)
{
    KIRQL I;
    switch(S->MajorFunction){
    case IRP_MJ_CREATE:
    case IRP_MJ_CLOSE:
        return STATUS_SUCCESS;
    case IRP_MJ_CLEANUP: {
        KeAcquireSpinLock(&Lock,&I);
        QCH_APP_LISTENER *Listener=S->FileObject->FsContext;
        if(Listener){S->FileObject->FsContext=NULL;RemoveEntryList(&Listener->Link);}
        KeReleaseSpinLock(&Lock,I);
        if(Listener){ObDereferenceObject(Listener->Event);ExFreePoolWithTag(Listener,'aChQ');}
        return STATUS_SUCCESS;
    }
    case IRP_MJ_DEVICE_CONTROL:
        switch(S->Parameters.DeviceIoControl.IoControlCode){
        case ALS_CHARGE_CONTROL: return ChargeControl(S,Irp,Bytes);
        case ALS_CHARGE_APP_LISTEN: return ChargeListen(S,Irp);
        case ALS_CHARGE_APP_READ:
            if(S->Parameters.DeviceIoControl.InputBufferLength)return STATUS_INVALID_PARAMETER;
            ULONG Size=S->Parameters.DeviceIoControl.OutputBufferLength>=sizeof(AppData)?sizeof(AppData):FIELD_OFFSET(ALS_CHARGE_APP_DATA,SampleTimeMs);
            if(S->Parameters.DeviceIoControl.OutputBufferLength<Size)Size=FIELD_OFFSET(ALS_CHARGE_APP_DATA,FullMah);
            if(S->Parameters.DeviceIoControl.OutputBufferLength<Size)return STATUS_BUFFER_TOO_SMALL;
            KeAcquireSpinLock(&Lock,&I);
            BOOLEAN Removed=ControlDeleted;
            if(!Removed){RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer,&AppData,Size);*Bytes=Size;}
            KeReleaseSpinLock(&Lock,I);
            return Removed?STATUS_DEVICE_REMOVED:STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}
static NTSTATUS Dispatch(PDEVICE_OBJECT Device,PIRP Irp)
{
    PIO_STACK_LOCATION S=IoGetCurrentIrpStackLocation(Irp);
    if(Device==AppControl) {
        ULONG Bytes=0;NTSTATUS Status=ChargeAppDispatch(S,Irp,&Bytes);
        Irp->IoStatus.Status=Status;Irp->IoStatus.Information=Bytes;IoCompleteRequest(Irp,IO_NO_INCREMENT);return Status;
    }
    if(Device==RecordControl) {
        NTSTATUS Status=STATUS_INVALID_DEVICE_REQUEST;ULONG Bytes=0;
        if(S->MajorFunction==IRP_MJ_CLEANUP)SiaRecordDetach(S->FileObject);
        if(S->MajorFunction==IRP_MJ_CREATE || S->MajorFunction==IRP_MJ_CLOSE || S->MajorFunction==IRP_MJ_CLEANUP)Status=STATUS_SUCCESS;
        else if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL &&
            (S->Parameters.DeviceIoControl.IoControlCode==SIA_RECORD_CONTROL_IOCTL || S->Parameters.DeviceIoControl.IoControlCode==SIA_RECORD_READ_IOCTL))Status=SiaRecordControl(Irp,&Bytes);
        Irp->IoStatus.Status=Status;Irp->IoStatus.Information=Bytes;IoCompleteRequest(Irp,IO_NO_INCREMENT);return Status;
    }
    if(Device==SensorControl) {
        NTSTATUS Status=STATUS_INVALID_DEVICE_REQUEST;ULONG Bytes=0;
        if(S->MajorFunction==IRP_MJ_CREATE || S->MajorFunction==IRP_MJ_CLOSE || S->MajorFunction==IRP_MJ_CLEANUP)Status=STATUS_SUCCESS;
        else if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && S->Parameters.DeviceIoControl.IoControlCode==QCOM_SENSOR_READ)Status=SensorRead(S,Irp,&Bytes);
        Irp->IoStatus.Status=Status;Irp->IoStatus.Information=Bytes;IoCompleteRequest(Irp,IO_NO_INCREMENT);return Status;
    }
    if(Device!=Control)return Prev[S->MajorFunction](Device,Irp);
    if(S->MajorFunction==IRP_MJ_CLEANUP){QcomRpcDetach(S->FileObject);SiaRecordDetach(S->FileObject);}
    NTSTATUS Status=STATUS_INVALID_DEVICE_REQUEST;ULONG Bytes=0;
    if(S->MajorFunction==IRP_MJ_CREATE||S->MajorFunction==IRP_MJ_CLOSE||S->MajorFunction==IRP_MJ_CLEANUP)Status=STATUS_SUCCESS;
    if(S->MajorFunction==IRP_MJ_CREATE)Status=QcomRpcOpen(S->FileObject);
    if(S->MajorFunction==IRP_MJ_CLOSE)QcomRpcClose(S->FileObject);
    else if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && S->Parameters.DeviceIoControl.IoControlCode==ALS_CHARGE_STATUS){
        if(S->Parameters.DeviceIoControl.InputBufferLength)Status=STATUS_INVALID_PARAMETER;
        else if(S->Parameters.DeviceIoControl.OutputBufferLength<ALS_CHARGE_STATUS_BASE_SIZE)Status=STATUS_BUFFER_TOO_SMALL;
        else{
            KIRQL I;KeAcquireSpinLock(&Lock,&I);QCH_LINK C=Snapshot;BOOLEAN Ready=AuthReady;KeReleaseSpinLock(&Lock,I);
            ULONGLONG Now=KeQueryInterruptTime()/10000;
            ALS_CHARGE_STATUS_DATA V={ALS_CHARGE_ABI,26,C.Bridge,C.Phase,C.Running && C.BypassState!=QchBypassSupply,C.Fault,C.Command||C.Bridge==1||C.Waiting||(C.BypassState&&C.BypassState!=QchBypassReady&&C.BypassState!=QchBypassSupply),Ready,C.AuthVerified,C.UsbOnline,C.UsbVoltage/1000,C.SourceEnabled,C.SourceRole,C.Moisture,C.AdapterType,Age(Now,C.OnlineAt),Age(Now,C.VoltageAt),Age(Now,C.SourceAt),Age(Now,C.RoleAt),Age(Now,C.MoistureAt),Age(Now,C.SampleTimeMs),C.GuardGood,C.CellValid,C.Temperature,C.PackVoltage,C.PackCurrent,C.Soc,C.Remaining,C.Cell1Mv,C.Cell2Mv,C.BatteryStatus,C.LoadMos,C.CpActive,C.CpOffVerified,C.CpTouched,0,0,C.LoadStopReason,C.LoadFvLimitMv,C.LoadReqMv,C.LoadReqMa,C.PortOnline,C.PortVoltage/1000,C.PortRole,C.PortMoisture,Age(Now,C.PortAt),C.OtgPhase,C.OtgFault,C.UfcsStarted,C.PeerRunning,{0,MAXULONG},C.BypassState,{0},C.UsbLimitUa,Age(Now,C.InputAt),{0,MAXULONG},C.Normal==4?5u:C.Normal==3?4u:C.Normal==2?2u:C.Normal?1u:3u,C.Vooc.Model};
            Bytes=min(S->Parameters.DeviceIoControl.OutputBufferLength,sizeof(V))&~3u;
            RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer,&V,Bytes);Status=STATUS_SUCCESS;
        }
    }
    if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && S->Parameters.DeviceIoControl.IoControlCode==QH_VOLUME) {
        if(S->Parameters.DeviceIoControl.InputBufferLength)Status=STATUS_INVALID_PARAMETER;
        else if(S->Parameters.DeviceIoControl.OutputBufferLength<sizeof(ULONG))Status=STATUS_BUFFER_TOO_SMALL;
        else {*(ULONG*)Irp->AssociatedIrp.SystemBuffer=SiaVolumeLimits();Bytes=sizeof(ULONG);Status=STATUS_SUCCESS;}
    }
    if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && S->Parameters.DeviceIoControl.IoControlCode==ALS_CHARGE_CONTROL)Status=ChargeControl(S,Irp,&Bytes);
    if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && S->Parameters.DeviceIoControl.IoControlCode==QCOM_RPC_INVOKE)Status=QcomRpcInvoke(Irp,&Bytes);
    if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && !S->Parameters.DeviceIoControl.InputBufferLength && !S->Parameters.DeviceIoControl.OutputBufferLength) {
        if(S->Parameters.DeviceIoControl.IoControlCode==QCOM_RPC_READY)Status=QcomRpcReady(S->FileObject);
        if(S->Parameters.DeviceIoControl.IoControlCode==QCOM_RPC_CANCEL){QcomRpcDetach(S->FileObject);Status=STATUS_SUCCESS;}
    }
    if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && S->Parameters.DeviceIoControl.IoControlCode==SIA_VOICE_IOCTL)Status=SiaVoiceControl(Irp,&Bytes);
    if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && S->Parameters.DeviceIoControl.IoControlCode==0x002260dcu)Status=SiaDspDiagnostics(Irp,&Bytes);
    if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && S->Parameters.DeviceIoControl.IoControlCode==SIA_RECORD_DIAGNOSTICS_IOCTL)Status=SiaRecordDiagnostics(Irp,&Bytes);
    if(S->MajorFunction==IRP_MJ_DEVICE_CONTROL && (S->Parameters.DeviceIoControl.IoControlCode==SIA_RECORD_CONTROL_IOCTL || S->Parameters.DeviceIoControl.IoControlCode==SIA_RECORD_READ_IOCTL))Status=SiaRecordControl(Irp,&Bytes);
    Irp->IoStatus.Status=Status;Irp->IoStatus.Information=Bytes;IoCompleteRequest(Irp,IO_NO_INCREMENT);return Status;
}
VOID QchRemove(VOID)
{
    QchDiscardAuth();
    KIRQL I;KeAcquireSpinLock(&Lock,&I);
    BOOLEAN Remove=Control && !ControlDeleted;
    if(Remove){ControlDeleted=TRUE;ChargeSignal();}
    KeReleaseSpinLock(&Lock,I);
    if(Remove) {
        UNICODE_STRING Link=RTL_CONSTANT_STRING(L"\\DosDevices\\AlsCharge");
        IoDeleteSymbolicLink(&Link);IoDeleteDevice(Control);
        UNICODE_STRING SensorLink=RTL_CONSTANT_STRING(L"\\DosDevices\\QcomSensorData");IoDeleteSymbolicLink(&SensorLink);
        if(SensorControl)IoDeleteDevice(SensorControl);
        UNICODE_STRING RecordLink=RTL_CONSTANT_STRING(L"\\DosDevices\\QcomCallRecording");IoDeleteSymbolicLink(&RecordLink);
        if(RecordControl)IoDeleteDevice(RecordControl);
        UNICODE_STRING AppLink=RTL_CONSTANT_STRING(L"\\DosDevices\\AlsChargeApp");IoDeleteSymbolicLink(&AppLink);
        if(AppControl)IoDeleteDevice(AppControl);
    }
}
static VOID Unload(PDRIVER_OBJECT Driver)
{
    QchRemove();Control=SensorControl=RecordControl=AppControl=NULL;
    if(ThermalKey){ZwClose(ThermalKey);ThermalKey=NULL;}
    if(CredentialPath.Buffer){ExFreePoolWithTag(CredentialPath.Buffer,'aChQ');RtlZeroMemory(&CredentialPath,sizeof(CredentialPath));}
    if(PrevUnload) PrevUnload(Driver);
}
BOOLEAN QchLoadAuth(VOID)
{
    if(!CredentialPath.Buffer || KeGetCurrentIrql()!=PASSIVE_LEVEL)return FALSE;
    OBJECT_ATTRIBUTES Attributes;IO_STATUS_BLOCK Io;HANDLE File;UCHAR Key[16]={0};FILE_STANDARD_INFORMATION Info;
    InitializeObjectAttributes(&Attributes,&CredentialPath,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,NULL,NULL);
    NTSTATUS Status=ZwCreateFile(&File,FILE_READ_DATA|SYNCHRONIZE,&Attributes,&Io,NULL,FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ,FILE_OPEN,FILE_SYNCHRONOUS_IO_NONALERT|FILE_NON_DIRECTORY_FILE,NULL,0);
    if(!NT_SUCCESS(Status))return FALSE;
    Status=ZwQueryInformationFile(File,&Io,&Info,sizeof(Info),FileStandardInformation);
    if(NT_SUCCESS(Status) && Info.EndOfFile.QuadPart==sizeof(Key)){
        LARGE_INTEGER Offset;Offset.QuadPart=0;
        Status=ZwReadFile(File,NULL,NULL,NULL,&Io,Key,sizeof(Key),&Offset,NULL);
        if(NT_SUCCESS(Status) && Io.Information!=sizeof(Key))Status=STATUS_INFO_LENGTH_MISMATCH;
    }else Status=STATUS_INFO_LENGTH_MISMATCH;
    ZwClose(File);
    if(NT_SUCCESS(Status)){
        KIRQL I;KeAcquireSpinLock(&Lock,&I);RtlCopyMemory(AuthKey,Key,sizeof(AuthKey));AuthReady=TRUE;KeReleaseSpinLock(&Lock,I);
    }
    RtlSecureZeroMemory(Key,sizeof(Key));return NT_SUCCESS(Status);
}
NTSTATUS QchInit(PDRIVER_OBJECT Driver,PUNICODE_STRING RegistryPath)
{
    static const GUID Guid={0x61bf8950,0x44ec,0x4b25,{0xa2,0x4c,0x99,0xa5,0xf1,0x3c,0xe2,0x72}};
    UNICODE_STRING Name=RTL_CONSTANT_STRING(L"\\Device\\AlsCharge");
    UNICODE_STRING Link=RTL_CONSTANT_STRING(L"\\DosDevices\\AlsCharge");
    UNICODE_STRING Sddl=RTL_CONSTANT_STRING(L"D:P(A;;GR;;;SY)(A;;GR;;;BA)");
    OBJECT_ATTRIBUTES Attributes;InitializeObjectAttributes(&Attributes,RegistryPath,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,NULL,NULL);
    NTSTATUS Status=ZwOpenKey(&ThermalKey,KEY_QUERY_VALUE|KEY_SET_VALUE,&Attributes);
    if(!NT_SUCCESS(Status))return Status;
    UCHAR ValueBuffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION)+sizeof(ULONG)];ULONG ValueBytes;
    if(NT_SUCCESS(ZwQueryValueKey(ThermalKey,&ThermalName,KeyValuePartialInformation,ValueBuffer,sizeof(ValueBuffer),&ValueBytes))){
        PKEY_VALUE_PARTIAL_INFORMATION V=(PKEY_VALUE_PARTIAL_INFORMATION)ValueBuffer;
        ThermalHeld=V->Type==REG_DWORD && V->DataLength==sizeof(ULONG) && *(ULONG*)V->Data==1;
    }
    KeInitializeSpinLock(&Lock);
    InitializeListHead(&AppListeners);
    UNICODE_STRING Image;
    Status=IoQueryFullDriverPath(Driver,&Image);
    if(!NT_SUCCESS(Status))goto Failed;
    USHORT Length=Image.Length;
    while(Length && Image.Buffer[Length/sizeof(WCHAR)-1]!=L'\\')Length-=sizeof(WCHAR);
    SIZE_T Size=(SIZE_T)Length+sizeof(L"credential.bin");
    if(!Length || Size>MAXUSHORT){ExFreePool(Image.Buffer);Status=STATUS_NAME_TOO_LONG;goto Failed;}
    CredentialPath.Buffer=ExAllocatePool2(POOL_FLAG_PAGED,Size,'aChQ');
    if(CredentialPath.Buffer){
        RtlCopyMemory(CredentialPath.Buffer,Image.Buffer,Length);
        RtlCopyMemory((PUCHAR)CredentialPath.Buffer+Length,L"credential.bin",sizeof(L"credential.bin"));
        CredentialPath.Length=(USHORT)(Size-sizeof(WCHAR));CredentialPath.MaximumLength=(USHORT)Size;
    }
    ExFreePool(Image.Buffer);
    if(!CredentialPath.Buffer){Status=STATUS_INSUFFICIENT_RESOURCES;goto Failed;}
    Status=IoCreateDeviceSecure(Driver,0,&Name,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,FALSE,&Sddl,&Guid,&Control);
    if(!NT_SUCCESS(Status))goto Failed;
    Status=IoCreateSymbolicLink(&Link,&Name);
    if(!NT_SUCCESS(Status)){IoDeleteDevice(Control);Control=NULL;goto Failed;}
    UNICODE_STRING SensorName=RTL_CONSTANT_STRING(L"\\Device\\QcomSensorData"),SensorLink=RTL_CONSTANT_STRING(L"\\DosDevices\\QcomSensorData");
    UNICODE_STRING SensorSddl=RTL_CONSTANT_STRING(L"D:P(A;;GR;;;SY)(A;;GR;;;BA)(A;;GR;;;UD)");
    static const GUID SensorGuid={0x9a123600,0x2026,0x1119,{0xa1,0x61,0x53,0x45,0x4e,0x53,0x4f,0x52}};
    Status=IoCreateDeviceSecure(Driver,0,&SensorName,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,FALSE,&SensorSddl,&SensorGuid,&SensorControl);
    if(NT_SUCCESS(Status))Status=IoCreateSymbolicLink(&SensorLink,&SensorName);
    if(!NT_SUCCESS(Status)){if(SensorControl){IoDeleteDevice(SensorControl);SensorControl=NULL;}IoDeleteSymbolicLink(&Link);IoDeleteDevice(Control);Control=NULL;goto Failed;}
    UNICODE_STRING RecordName=RTL_CONSTANT_STRING(L"\\Device\\QcomCallRecording"),RecordLink=RTL_CONSTANT_STRING(L"\\DosDevices\\QcomCallRecording");
    UNICODE_STRING RecordSddl=RTL_CONSTANT_STRING(L"D:P(A;;GR;;;SY)(A;;GR;;;BA)(A;;GR;;;IU)");
    static const GUID RecordGuid={0x6b7ba457,0x69e5,0x4d5a,{0xa0,0x97,0x26,0x12,0x01,0x11,0x30,0x01}};
    Status=IoCreateDeviceSecure(Driver,0,&RecordName,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,FALSE,&RecordSddl,&RecordGuid,&RecordControl);
    if(NT_SUCCESS(Status))Status=IoCreateSymbolicLink(&RecordLink,&RecordName);
    if(!NT_SUCCESS(Status)){
        if(RecordControl){IoDeleteDevice(RecordControl);RecordControl=NULL;}
        IoDeleteSymbolicLink(&SensorLink);IoDeleteDevice(SensorControl);SensorControl=NULL;
        IoDeleteSymbolicLink(&Link);IoDeleteDevice(Control);Control=NULL;goto Failed;
    }
    UNICODE_STRING AppName=RTL_CONSTANT_STRING(L"\\Device\\AlsChargeApp"),AppLink=RTL_CONSTANT_STRING(L"\\DosDevices\\AlsChargeApp");
    static const GUID AppGuid={0x979b1839,0x3c83,0x4e87,{0xa8,0xa0,0xd1,0xc2,0x11,0xf9,0x4d,0x63}};
    Status=IoCreateDeviceSecure(Driver,0,&AppName,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,FALSE,&RecordSddl,&AppGuid,&AppControl);
    if(NT_SUCCESS(Status))Status=IoCreateSymbolicLink(&AppLink,&AppName);
    if(!NT_SUCCESS(Status)){
        if(AppControl){IoDeleteDevice(AppControl);AppControl=NULL;}
        IoDeleteSymbolicLink(&RecordLink);IoDeleteDevice(RecordControl);RecordControl=NULL;
        IoDeleteSymbolicLink(&SensorLink);IoDeleteDevice(SensorControl);SensorControl=NULL;
        IoDeleteSymbolicLink(&Link);IoDeleteDevice(Control);Control=NULL;goto Failed;
    }
    for(ULONG I=0;I<=IRP_MJ_MAXIMUM_FUNCTION;I++){Prev[I]=Driver->MajorFunction[I];Driver->MajorFunction[I]=Dispatch;}
    PrevUnload=Driver->DriverUnload;Driver->DriverUnload=Unload;
    ControlDeleted=FALSE;Control->Flags&=~DO_DEVICE_INITIALIZING;SensorControl->Flags&=~DO_DEVICE_INITIALIZING;
    RecordControl->Flags&=~DO_DEVICE_INITIALIZING;AppControl->Flags&=~DO_DEVICE_INITIALIZING;return STATUS_SUCCESS;
Failed:
    if(CredentialPath.Buffer){ExFreePoolWithTag(CredentialPath.Buffer,'aChQ');RtlZeroMemory(&CredentialPath,sizeof(CredentialPath));}
    ZwClose(ThermalKey);ThermalKey=NULL;return Status;
}
