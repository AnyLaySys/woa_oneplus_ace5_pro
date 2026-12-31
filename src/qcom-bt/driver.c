#include "bluetooth.h"
#include "h4.h"
static EVT_WDF_DRIVER_DEVICE_ADD QbtAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE QbtPrepare;
static EVT_WDF_DEVICE_RELEASE_HARDWARE QbtRelease;
static EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED QbtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED QbtD0Exit;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL QbtIo, QbtChildIo;
static EVT_WDF_DPC QbtDpc;
static EVT_WDF_TIMER QbtWatchdog;
static NTSTATUS Queue(WDFDEVICE device,WDFQUEUE*q){
 WDF_IO_QUEUE_CONFIG config;WDF_IO_QUEUE_CONFIG_INIT(&config,WdfIoQueueDispatchManual);config.PowerManaged=WdfFalse;return WdfIoQueueCreate(device,&config,WDF_NO_OBJECT_ATTRIBUTES,q);
}
static VOID FreePackets(QBT*c){
 for(ULONG i=0;i<2;i++)while(!IsListEmpty(c->Packets+i)){PLIST_ENTRY e=RemoveHeadList(c->Packets+i);ExFreePoolWithTag(CONTAINING_RECORD(e,QBT_PACKET,Link),QBT_TAG);}
 c->PacketCount=0;
}
static VOID CompleteWrite(WDFREQUEST request,NTSTATUS status){
 ULONG_PTR info=0;if(NT_SUCCESS(status)){PULONG out;status=WdfRequestRetrieveOutputBuffer(request,sizeof(ULONG),(PVOID*)&out,NULL);if(NT_SUCCESS(status)){*out=QbtRequest(request)->Length-1;info=sizeof(ULONG);}}
 WdfRequestCompleteWithInformation(request,status,info);
}
ULONG QbtTake(QBT*c,UCHAR*data,ULONG wanted){
 WdfInterruptAcquireLock(c->Interrupt);ULONG count=0;
 while(count<wanted&&c->RingRead!=c->RingWrite){data[count++]=c->Ring[c->RingRead];c->RingRead=(c->RingRead+1)&(QBT_RING_SIZE-1);}
 if(c->Paused&&((c->RingRead-c->RingWrite-1)&(QBT_RING_SIZE-1))>=1024){QbtWrite(c->U,0x2ac,0);c->Paused=FALSE;}
 WdfInterruptReleaseLock(c->Interrupt);return count;
}
static VOID Deliver(QBT*c){
 for(ULONG type=0;type<2;type++)while(!IsListEmpty(c->Packets+type)){
  WDFREQUEST request;if(!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(c->Reads[type],&request)))break;
  QBT_PACKET*p=CONTAINING_RECORD(c->Packets[type].Flink,QBT_PACKET,Link);
  ULONG n=FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT,Data)+p->Length;
  PBTHX_HCI_READ_WRITE_CONTEXT out;NTSTATUS status=WdfRequestRetrieveOutputBuffer(request,n,(PVOID*)&out,NULL);
  if(NT_SUCCESS(status)){out->DataLen=p->Length;out->Type=type?HciPacketAclData:HciPacketEvent;RtlCopyMemory(out->Data,p->Data,p->Length);RemoveEntryList(&p->Link);c->PacketCount--;ExFreePoolWithTag(p,QBT_TAG);WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,n);}
  else WdfRequestComplete(request,status);
 }
}
enum { ResetIdle, PowerPending, PowerSent };
static VOID Parse(QBT*c){
 static const UCHAR reset[]={4,0x0e,4,1,3,0x0c,0};
 while(c->PacketCount<QBT_RX_LIMIT&&!c->Fault){
  ULONG need=QbtWireLength(c->Frame,c->FrameHave);
  if(!need){InterlockedCompareExchange(&c->Fault,STATUS_DEVICE_PROTOCOL_ERROR,0);break;}
  ULONG n=QbtTake(c,c->Frame+c->FrameHave,need-c->FrameHave);if(!n)break;c->FrameHave+=n;
  if(c->FrameHave!=QbtWireLength(c->Frame,c->FrameHave))continue;
  UCHAR type=c->Frame[0];
  if(type==0xfd)c->AckPending=TRUE;
  QbtIbsReceived(&c->Ibs,type,KeQueryInterruptTime());
  const UCHAR*frame=c->Frame;
  if(need==sizeof(reset)&&RtlEqualMemory(frame,reset,need)){
   c->ResetState=PowerPending;c->FrameHave=0;continue;
  }
  if(c->ResetState==PowerSent&&need==8&&type==4&&frame[1]==0x0e&&frame[4]==7&&frame[5]==0x20){
   frame=reset;need=sizeof(reset);c->ResetState=ResetIdle;
  }
  if(type==4||(type==2&&(frame[1]!=0xdc||frame[2]!=0x2e))){
    ULONG length=need-1;QBT_PACKET*p=ExAllocatePool2(POOL_FLAG_NON_PAGED,FIELD_OFFSET(QBT_PACKET,Data)+length,QBT_TAG);
    if(!p){InterlockedCompareExchange(&c->Fault,STATUS_INSUFFICIENT_RESOURCES,0);break;}
    p->Length=length;RtlCopyMemory(p->Data,frame+1,length);InsertTailList(c->Packets+(type==2),&p->Link);c->PacketCount++;
  }
  c->FrameHave=0;
 }
}
static VOID QbtDpc(WDFDPC dpc){
 QBT*c=QbtDevice(WdfDpcGetParentObject(dpc));WdfSpinLockAcquire(c->WorkLock);
 if(!c->Online){KeSetEvent(&c->BootEvent,IO_NO_INCREMENT,FALSE);WdfSpinLockRelease(c->WorkLock);return;}
 WDFREQUEST complete=NULL;WdfInterruptAcquireLock(c->Interrupt);
 if(c->TxDone){c->Ibs.ChangedAt=KeQueryInterruptTime();complete=c->TxRequest;c->TxRequest=NULL;c->TxBytes=NULL;c->TxDone=FALSE;}
 else if(c->TxBytes && KeQueryInterruptTime()>=c->TxDeadline)InterlockedCompareExchange(&c->Fault,STATUS_IO_TIMEOUT,0);
 WdfInterruptReleaseLock(c->Interrupt);if(complete)CompleteWrite(complete,c->Fault);
 if(!c->Fault){Deliver(c);Parse(c);Deliver(c);}
 if(c->Fault){
  InterlockedExchange(&c->Online,0);WdfInterruptAcquireLock(c->Interrupt);QbtIrqOff(c);if(c->TxBytes)QbtWrite(c->U,0x604,2);complete=c->TxRequest;c->TxRequest=NULL;c->TxBytes=NULL;WdfInterruptReleaseLock(c->Interrupt);
  if(complete)CompleteWrite(complete,c->Fault);
  if(c->PendingWrite){CompleteWrite(c->PendingWrite,c->Fault);c->PendingWrite=NULL;}
  WdfIoQueuePurge(c->Writes,NULL,NULL);WdfIoQueuePurge(c->Reads[0],NULL,NULL);WdfIoQueuePurge(c->Reads[1],NULL,NULL);
  WdfDeviceSetFailed(WdfDpcGetParentObject(dpc),WdfDeviceFailedNoRestart);
  WdfSpinLockRelease(c->WorkLock);return;
 }
 if(!c->TxBytes){
  if(!c->PendingWrite)WdfIoQueueRetrieveNextRequest(c->Writes,&c->PendingWrite);
  BOOLEAN pending=c->ResetState==PowerPending||c->PendingWrite!=NULL;
  UCHAR control=0;
  if(c->AckPending){c->AckPending=FALSE;control=0xfc;}
  else control=QbtIbsAction(&c->Ibs,KeQueryInterruptTime(),pending);
  if(control==0xff){InterlockedCompareExchange(&c->Fault,STATUS_IO_TIMEOUT,0);WdfDpcEnqueue(c->Dpc);}
  else if(control||pending&&c->Ibs.State==0){
   WdfInterruptAcquireLock(c->Interrupt);
   c->TxDeadline=KeQueryInterruptTime()+20000000;
   if(control){
    c->AckByte=control;QbtStartWire(c,&c->AckByte,1);
   }else if(c->ResetState==PowerPending){
    static const UCHAR readPower[]={1,7,0x20,0};
    c->ResetState=PowerSent;QbtStartWire(c,readPower,sizeof(readPower));
   }else{
    QBT_REQUEST*r=QbtRequest(c->PendingWrite);
    c->TxRequest=c->PendingWrite;c->PendingWrite=NULL;
    QbtStartWire(c,r->Bytes,r->Length);
   }
   WdfInterruptReleaseLock(c->Interrupt);
  }
 }
 ULONGLONG due=0;
 if(c->TxBytes)due=c->TxDeadline;
 else if(c->Ibs.State==0)due=c->Ibs.ChangedAt+QBT_IBS_IDLE_TICKS;
 else if(c->Ibs.State==2)due=min(c->Ibs.Deadline,c->Ibs.ChangedAt+QBT_IBS_RETRY_TICKS);
 if(due){LONGLONG remaining=(LONGLONG)due-(LONGLONG)KeQueryInterruptTime();WdfTimerStart(c->Timer,-max(1LL,remaining));}
 else WdfTimerStop(c->Timer,FALSE);
 WdfSpinLockRelease(c->WorkLock);
}
static VOID QbtWatchdog(WDFTIMER timer){
 QBT*c=QbtDevice(WdfTimerGetParentObject(timer));WdfDpcEnqueue(c->Dpc);
}
static VOID QbtIo(WDFQUEUE queue,WDFREQUEST request,size_t outLength,size_t inLength,ULONG code){
 QBT*c=QbtDevice(WdfIoQueueGetDevice(queue));PVOID in=NULL,out=NULL;NTSTATUS status=STATUS_INVALID_PARAMETER;size_t offset=FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT,Data);
 if(WdfRequestGetRequestorMode(request)!=KernelMode){WdfRequestComplete(request,STATUS_ACCESS_DENIED);return;}
 if(inLength){status=WdfRequestRetrieveInputBuffer(request,inLength,&in,NULL);if(!NT_SUCCESS(status))goto done;}
 if(outLength){status=WdfRequestRetrieveOutputBuffer(request,outLength,&out,NULL);if(!NT_SUCCESS(status))goto done;}
 if(code==IOCTL_BTHX_GET_VERSION){if(out&&outLength>=sizeof(BTHX_VERSION)){((PBTHX_VERSION)out)->Version=BTHX_DDI_VERSION_1;WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,sizeof(BTHX_VERSION));return;}goto invalid;}
 if(code==IOCTL_BTHX_SET_VERSION){status=in&&inLength>=sizeof(BTHX_VERSION)&&((PBTHX_VERSION)in)->Version==BTHX_DDI_VERSION_1?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;goto done;}
 if(code==IOCTL_BTHX_QUERY_CAPABILITIES){
  if(!out||outLength<sizeof(BTHX_CAPABILITIES))goto invalid;
  PBTHX_CAPABILITIES caps=out;RtlZeroMemory(caps,sizeof(*caps));caps->MaxAclTransferInSize=QBT_PACKET_MAX;caps->ScoSupport=ScoSupportHCIBypass;caps->MaxScoChannels=1;WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,sizeof(*caps));return;
 }
 if(!c->Online){status=STATUS_DEVICE_POWERED_OFF;goto done;}
 WDFQUEUE target;
 if(code==IOCTL_BTHX_READ_HCI){
  if(!in||inLength!=sizeof(BTHX_HCI_PACKET_TYPE)||!out||outLength<sizeof(BTHX_HCI_READ_WRITE_CONTEXT))goto invalid;
  BTHX_HCI_PACKET_TYPE type=*(BTHX_HCI_PACKET_TYPE*)in;if(type!=HciPacketEvent&&type!=HciPacketAclData)goto invalid;
  target=c->Reads[type==HciPacketAclData];
 }else if(code==IOCTL_BTHX_WRITE_HCI){
  if(!in||inLength<offset||!out||outLength!=sizeof(ULONG))goto invalid;
  PBTHX_HCI_READ_WRITE_CONTEXT h=in;ULONG n=h->DataLen;
  if(n>QBT_PACKET_MAX||n>inLength-offset)goto invalid;
  if(h->Type==HciPacketCommand){if(n<3||n!=(ULONG)h->Data[2]+3)goto invalid;}
  else if(h->Type==HciPacketAclData){if(n<4||n!=(ULONG)h->Data[2]+((ULONG)h->Data[3]<<8)+4)goto invalid;}
  else goto invalid;
  WDF_OBJECT_ATTRIBUTES attrs;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs,QBT_REQUEST);
  attrs.ContextSizeOverride=FIELD_OFFSET(QBT_REQUEST,Bytes)+n+1;
  QBT_REQUEST*r;status=WdfObjectAllocateContext(request,&attrs,(PVOID*)&r);if(!NT_SUCCESS(status))goto done;
  r->Length=n+1;r->Bytes[0]=h->Type;RtlCopyMemory(r->Bytes+1,h->Data,n);
  target=c->Writes;
 }else{status=STATUS_INVALID_DEVICE_REQUEST;goto done;}
 status=WdfRequestForwardToIoQueue(request,target);if(NT_SUCCESS(status)){WdfDpcEnqueue(c->Dpc);return;}goto done;
 invalid:status=STATUS_INVALID_PARAMETER;
 done:WdfRequestComplete(request,status);
}
static VOID QbtChildIo(WDFQUEUE queue,WDFREQUEST request,size_t outLength,size_t inLength,ULONG code){
 UNREFERENCED_PARAMETER(outLength);UNREFERENCED_PARAMETER(inLength);UNREFERENCED_PARAMETER(code);
 WDF_REQUEST_FORWARD_OPTIONS options;WDF_REQUEST_FORWARD_OPTIONS_INIT(&options);options.Flags=WDF_REQUEST_FORWARD_OPTION_SEND_AND_FORGET;
 WDFDEVICE parent=WdfPdoGetParent(WdfIoQueueGetDevice(queue));NTSTATUS status=WdfRequestForwardToParentDeviceIoQueue(request,WdfDeviceGetDefaultQueue(parent),&options);if(!NT_SUCCESS(status))WdfRequestComplete(request,status);
}
static NTSTATUS Child(WDFDEVICE parent){
 PWDFDEVICE_INIT init=WdfPdoInitAllocate(parent);if(!init)return STATUS_INSUFFICIENT_RESOURCES;
 DECLARE_CONST_UNICODE_STRING(id,L"AnyLaySys\\WCN7861_BLUETOOTH");DECLARE_CONST_UNICODE_STRING(compatible,L"MS_BTHX_BTHMINI");DECLARE_CONST_UNICODE_STRING(instance,L"0");DECLARE_CONST_UNICODE_STRING(text,L"Qualcomm WCN7861 Bluetooth");DECLARE_CONST_UNICODE_STRING(location,L"Qualcomm GENI UART");
 NTSTATUS status=WdfPdoInitAssignDeviceID(init,&id);if(!NT_SUCCESS(status))goto failed;
 status=WdfPdoInitAddHardwareID(init,&id);if(!NT_SUCCESS(status))goto failed;status=WdfPdoInitAddCompatibleID(init,&compatible);if(!NT_SUCCESS(status))goto failed;
 status=WdfPdoInitAssignInstanceID(init,&instance);if(!NT_SUCCESS(status))goto failed;status=WdfPdoInitAddDeviceText(init,&text,&location,0x409);if(!NT_SUCCESS(status))goto failed;
 WdfPdoInitSetDefaultLocale(init,0x409);WdfPdoInitAllowForwardingRequestToParent(init);WdfDeviceInitSetDeviceType(init,FILE_DEVICE_BLUETOOTH);
 WDFDEVICE child;status=WdfDeviceCreate(&init,WDF_NO_OBJECT_ATTRIBUTES,&child);if(!NT_SUCCESS(status))goto failed;
 WDF_DEVICE_PNP_CAPABILITIES pnp;WDF_DEVICE_PNP_CAPABILITIES_INIT(&pnp);pnp.Removable=WdfFalse;pnp.SurpriseRemovalOK=WdfFalse;pnp.UniqueID=WdfTrue;pnp.Address=0;pnp.UINumber=0;WdfDeviceSetPnpCapabilities(child,&pnp);
 WDF_DEVICE_POWER_CAPABILITIES power;WDF_DEVICE_POWER_CAPABILITIES_INIT(&power);power.DeviceD1=WdfFalse;power.DeviceD2=WdfFalse;power.DeviceState[PowerSystemWorking]=PowerDeviceD0;for(ULONG i=PowerSystemSleeping1;i<PowerSystemMaximum;i++)power.DeviceState[i]=PowerDeviceD3;WdfDeviceSetPowerCapabilities(child,&power);
 WDF_IO_QUEUE_CONFIG config;WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&config,WdfIoQueueDispatchParallel);config.PowerManaged=WdfFalse;config.EvtIoDeviceControl=QbtChildIo;config.EvtIoInternalDeviceControl=QbtChildIo;
 status=WdfIoQueueCreate(child,&config,WDF_NO_OBJECT_ATTRIBUTES,NULL);if(!NT_SUCCESS(status)){WdfObjectDelete(child);return status;}
 status=WdfFdoAddStaticChild(parent,child);if(!NT_SUCCESS(status))WdfObjectDelete(child);return status;
 failed:if(init)WdfDeviceInitFree(init);return status;
}
static NTSTATUS QbtPrepare(WDFDEVICE device,WDFCMRESLIST raw,WDFCMRESLIST translated){
 UNREFERENCED_PARAMETER(raw);QBT*c=QbtDevice(device);NTSTATUS status=QbtMap(c,translated);if(!NT_SUCCESS(status))QbtUnmap(c);return status;
}
static NTSTATUS QbtRelease(WDFDEVICE device,WDFCMRESLIST resources){UNREFERENCED_PARAMETER(resources);QbtUnmap(QbtDevice(device));return STATUS_SUCCESS;}
static NTSTATUS StartRadio(QBT*c){
 c->Fault=0;c->RingRead=c->RingWrite=0;c->FrameHave=0;c->Paused=FALSE;c->AckPending=FALSE;c->TxDone=FALSE;
 c->Ibs.State=0;c->ResetState=ResetIdle;
 WdfIoQueueStart(c->Writes);WdfIoQueueStart(c->Reads[0]);WdfIoQueueStart(c->Reads[1]);
 NTSTATUS status=QbtStart(c);
 WdfInterruptAcquireLock(c->Interrupt);
 c->BootActive=FALSE;
 if(NT_SUCCESS(status) && c->Fault)status=c->Fault;
 if(NT_SUCCESS(status)){c->Ibs.ChangedAt=KeQueryInterruptTime();InterlockedExchange(&c->Online,1);}
 else if(c->RegistersSaved)QbtIrqOff(c);
 WdfInterruptReleaseLock(c->Interrupt);
 if(NT_SUCCESS(status))WdfDpcEnqueue(c->Dpc);else QbtStop(c);
 return status;
}
static VOID BootRadio(WDFTIMER timer){
 WDFDEVICE device=(WDFDEVICE)WdfTimerGetParentObject(timer);
 QBT*c=QbtDevice(device);
 if(NT_SUCCESS(StartRadio(c))&&NT_SUCCESS(Child(device)))c->ChildReady=TRUE;
 else WdfDeviceSetFailed(device,WdfDeviceFailedNoRestart);
}
static NTSTATUS QbtD0Entry(WDFDEVICE device,WDF_POWER_DEVICE_STATE previous){
 UNREFERENCED_PARAMETER(previous);QBT*c=QbtDevice(device);
 if(c->ChildReady)return StartRadio(c);
 WdfTimerStart(c->Boot,min(-1LL,(LONGLONG)KeQueryInterruptTime()-180000000LL));
 return STATUS_SUCCESS;
}
static NTSTATUS QbtD0Exit(WDFDEVICE device,WDF_POWER_DEVICE_STATE target){
 UNREFERENCED_PARAMETER(target);QBT*c=QbtDevice(device);WdfTimerStop(c->Boot,TRUE);WdfSpinLockAcquire(c->WorkLock);WdfInterruptAcquireLock(c->Interrupt);InterlockedExchange(&c->Online,0);if(c->RegistersSaved)QbtIrqOff(c);WdfInterruptReleaseLock(c->Interrupt);WdfSpinLockRelease(c->WorkLock);WdfTimerStop(c->Timer,TRUE);WdfDpcCancel(c->Dpc,TRUE);
 if(c->TxRequest){CompleteWrite(c->TxRequest,STATUS_DEVICE_POWERED_OFF);c->TxRequest=NULL;}c->TxBytes=NULL;if(c->PendingWrite){CompleteWrite(c->PendingWrite,STATUS_DEVICE_POWERED_OFF);c->PendingWrite=NULL;}
 WdfIoQueuePurgeSynchronously(c->Writes);WdfIoQueuePurgeSynchronously(c->Reads[0]);WdfIoQueuePurgeSynchronously(c->Reads[1]);FreePackets(c);QbtStop(c);return STATUS_SUCCESS;
}
static NTSTATUS QbtAdd(WDFDRIVER driver,PWDFDEVICE_INIT init){
 UNREFERENCED_PARAMETER(driver);WdfDeviceInitSetDeviceType(init,FILE_DEVICE_BUS_EXTENDER);
 WDF_PNPPOWER_EVENT_CALLBACKS pnp;WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);pnp.EvtDevicePrepareHardware=QbtPrepare;pnp.EvtDeviceReleaseHardware=QbtRelease;pnp.EvtDeviceD0EntryPostInterruptsEnabled=QbtD0Entry;pnp.EvtDeviceD0ExitPreInterruptsDisabled=QbtD0Exit;WdfDeviceInitSetPnpPowerEventCallbacks(init,&pnp);
 WDF_OBJECT_ATTRIBUTES attrs;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs,QBT);WDFDEVICE device;NTSTATUS status=WdfDeviceCreate(&init,&attrs,&device);if(!NT_SUCCESS(status))return status;
 QBT*c=QbtDevice(device);InitializeListHead(c->Packets);InitializeListHead(c->Packets+1);
 WDF_OBJECT_ATTRIBUTES_INIT(&attrs);attrs.ParentObject=device;status=WdfSpinLockCreate(&attrs,&c->WorkLock);if(!NT_SUCCESS(status))return status;
 WDF_IO_QUEUE_CONFIG queue;WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue,WdfIoQueueDispatchParallel);queue.PowerManaged=WdfFalse;queue.EvtIoDeviceControl=QbtIo;queue.EvtIoInternalDeviceControl=QbtIo;status=WdfIoQueueCreate(device,&queue,WDF_NO_OBJECT_ATTRIBUTES,NULL);if(!NT_SUCCESS(status))return status;
 status=Queue(device,&c->Writes);if(!NT_SUCCESS(status))return status;for(ULONG i=0;i<2;i++){status=Queue(device,c->Reads+i);if(!NT_SUCCESS(status))return status;}
 WDF_DPC_CONFIG dpc;WDF_DPC_CONFIG_INIT(&dpc,QbtDpc);dpc.AutomaticSerialization=FALSE;status=WdfDpcCreate(&dpc,&attrs,&c->Dpc);if(!NT_SUCCESS(status))return status;
 WDF_TIMER_CONFIG timer;WDF_TIMER_CONFIG_INIT(&timer,QbtWatchdog);timer.AutomaticSerialization=FALSE;status=WdfTimerCreate(&timer,&attrs,&c->Timer);if(!NT_SUCCESS(status))return status;
 KeInitializeEvent(&c->BootEvent,SynchronizationEvent,FALSE);
 WDF_INTERRUPT_CONFIG interrupt;WDF_INTERRUPT_CONFIG_INIT(&interrupt,QbtIsr,NULL);status=WdfInterruptCreate(device,&interrupt,WDF_NO_OBJECT_ATTRIBUTES,&c->Interrupt);if(!NT_SUCCESS(status))return status;
 WDF_TIMER_CONFIG_INIT(&timer,BootRadio);timer.AutomaticSerialization=FALSE;attrs.ExecutionLevel=WdfExecutionLevelPassive;return WdfTimerCreate(&timer,&attrs,&c->Boot);
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING registry){WDF_DRIVER_CONFIG config;WDF_DRIVER_CONFIG_INIT(&config,QbtAdd);return WdfDriverCreate(object,registry,WDF_NO_OBJECT_ATTRIBUTES,&config,WDF_NO_HANDLE);}
