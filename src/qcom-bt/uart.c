#include "bluetooth.h"
static const ULONG UartOffsets[]={0x20,0x24,0x28,0x48,0x4c,0x7c,0x22c,0x254,0x258,0x25c,0x260,0x264,0x268,0x26c,0x280,0x284,0x288,0x28c,0x294,0x2a4,0x2a8,0x2ac,0x614,0x644,0x80c,0x810,0x814,0xe18,0xe1c,0xe30};
C_ASSERT(RTL_NUMBER_OF(UartOffsets)==30);
static BOOLEAN Poll(QBT*c,PUCHAR p,ULONG o,ULONG mask,ULONG expected,ULONG tries){
 for(ULONG i=0;i<tries;i++){if(c->BootDeadline&&KeQueryInterruptTime()>=c->BootDeadline)return FALSE;if((QbtRead(p,o)&mask)==expected)return TRUE;KeStallExecutionProcessor(10);}return FALSE;
}
VOID QbtDelay(ULONG ms){LARGE_INTEGER t;t.QuadPart=-(LONGLONG)ms*10000;KeDelayExecutionThread(KernelMode,FALSE,&t);}
static PUCHAR Map(ULONGLONG address,SIZE_T n){PHYSICAL_ADDRESS p;p.QuadPart=address;return MmMapIoSpaceEx(p,n,PAGE_READWRITE|PAGE_NOCACHE);}
static NTSTATUS Gpio(QBT*c,ULONG reg,UCHAR value){
 QbtWrite(c->Ch,0x10,value);
 QbtWrite(c->Ch,0,reg<<4);
 if(!Poll(c,c->Ch,8,1,1,100))return STATUS_IO_TIMEOUT;
 return (QbtRead(c->Ch,8)&0x0e)?STATUS_ACCESS_DENIED:STATUS_SUCCESS;
}
NTSTATUS QbtMap(QBT*c,WDFCMRESLIST resources){
 for(ULONG i=0;i<WdfCmResourceListGetCount(resources);i++){
  PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(resources,i);
  if(r->Type==CmResourceTypeMemory&&r->u.Memory.Start.QuadPart==0x898000&&r->u.Memory.Length>=0x4000)c->U=Map(r->u.Memory.Start.QuadPart,0x4000);
 }
 if(!c->U)return STATUS_DEVICE_CONFIGURATION_ERROR;
 c->G=Map(0x100000,0x60000);c->Wlan=Map(0xf110000,8);c->Pins=Map(0xf118000,0x4000);c->Core=Map(0xc400000,0x3000);c->Cfg=Map(0xc42d000,0x4000);
 if(!c->G||!c->Wlan||!c->Pins||!c->Core||!c->Cfg)return STATUS_INSUFFICIENT_RESOURCES;
 ULONG version=QbtRead(c->Core,0),count=QbtRead(c->Core,4)&0x7ff;
 if(version<0x70000000||version>=0x80000000||count>1024)return STATUS_NOT_SUPPORTED;
 for(ULONG i=0;i<count;i++)if(((QbtRead(c->Core,0x2000+4*i)>>8)&0xfff)==0x58a){
  if((QbtRead(c->Cfg,0x700+4*i)&7)!=0)return STATUS_ACCESS_DENIED;
  c->Ch=Map(0xc500000+0x1000*i,0x20);
  return c->Ch?STATUS_SUCCESS:STATUS_INSUFFICIENT_RESOURCES;
 }
 return STATUS_DEVICE_CONFIGURATION_ERROR;
}
VOID QbtUnmap(QBT*c){
#define UNMAP(p,n) if(c->p){MmUnmapIoSpace(c->p,n);c->p=NULL;}
 UNMAP(Ch,0x20);UNMAP(Cfg,0x4000);UNMAP(Core,0x3000);UNMAP(Wlan,8);UNMAP(Pins,0x4000);UNMAP(U,0x4000);UNMAP(G,0x60000);
#undef UNMAP
}
static VOID DiscardRx(QBT*c){
 ULONG words=QbtRead(c->U,0x804)&0x1ffffff;
 if(words<=48)while(words--)QbtRead(c->U,0x780);
 QbtWrite(c->U,0x648,QbtRead(c->U,0x640));QbtWrite(c->U,0x618,QbtRead(c->U,0x610));
}
static BOOLEAN BootWait(QBT*c,ULONGLONG deadline){
 LARGE_INTEGER wait;
 wait.QuadPart=(LONGLONG)KeQueryInterruptTime()-(LONGLONG)deadline;
 if(wait.QuadPart>=0)return FALSE;
 KeWaitForSingleObject(&c->BootEvent,Executive,KernelMode,FALSE,&wait);
 return TRUE;
}
NTSTATUS QbtBootByte(QBT*c,UCHAR*value,ULONGLONG deadline){
 deadline=min(c->BootDeadline,deadline);
 do {
  if(c->Fault)return c->Fault;
  if(QbtTake(c,value,1))return STATUS_SUCCESS;
 }while(BootWait(c,deadline));
 return STATUS_IO_TIMEOUT;
}
static VOID FillTx(QBT*c){
 while(c->TxAt<c->TxLength&&(QbtRead(c->U,0x800)&0xfffffff)<48){
  ULONG v=0;for(ULONG k=0;k<4&&c->TxAt<c->TxLength;k++)v|=(ULONG)c->TxBytes[c->TxAt++]<<(k*8);QbtWrite(c->U,0x700,v);
 }
 QbtWrite(c->U,0x614,0x3300003d|(c->TxAt<c->TxLength?0x40000000:0));
}
VOID QbtStartWire(QBT*c,const UCHAR*b,ULONG n){
 c->TxAt=0;c->TxLength=n;c->TxBytes=b;c->TxDone=FALSE;
 QbtWrite(c->U,0x618,0xffffffff);QbtWrite(c->U,0x270,n);QbtWrite(c->U,0x600,0x08000000);FillTx(c);
}
NTSTATUS QbtSend(QBT*c,const UCHAR*b,ULONG n){
 ULONGLONG now=KeQueryInterruptTime(),deadline=min(c->BootDeadline,now+20000000);
 if(now>=deadline)return STATUS_IO_TIMEOUT;
 WdfInterruptAcquireLock(c->Interrupt);
 if(QbtRead(c->U,0x40)&1){WdfInterruptReleaseLock(c->Interrupt);return STATUS_DEVICE_BUSY;}
 QbtStartWire(c,b,n);
 WdfInterruptReleaseLock(c->Interrupt);
 NTSTATUS status;
 for(;;){
  WdfInterruptAcquireLock(c->Interrupt);
  status=c->Fault?c->Fault:c->TxDone?STATUS_SUCCESS:STATUS_PENDING;
  if(status==STATUS_PENDING && KeQueryInterruptTime()>=deadline)status=STATUS_IO_TIMEOUT;
  if(status!=STATUS_PENDING){c->TxBytes=NULL;c->TxDone=FALSE;}
  WdfInterruptReleaseLock(c->Interrupt);
  if(status!=STATUS_PENDING)return status;
  BootWait(c,deadline);
 }
}
NTSTATUS QbtFastClock(QBT*c){
 QbtWrite(c->G,0x1e784,16);QbtWrite(c->G,0x1e788,0xffc4);QbtWrite(c->G,0x1e78c,0xffb4);QbtWrite(c->G,0x1e780,(QbtRead(c->G,0x1e780)&~0x371fu)|0x2101);QbtWrite(c->G,0x1e77c,QbtRead(c->G,0x1e77c)|1);
 if(!Poll(c,c->G,0x1e77c,1,0,1000))return STATUS_IO_TIMEOUT;
 /* Changing the clocks must not cancel the live receive sequencer. */
 QbtWrite(c->U,0x48,0x11);QbtWrite(c->U,0x4c,0x11);QbtWrite(c->U,0x7c,0);QbtWrite(c->U,0x2ac,0);return STATUS_SUCCESS;
}
NTSTATUS QbtHardwareStart(QBT*c){
 if(!(QbtRead(c->G,0x1e76c)&0x80000000))return STATUS_DEVICE_BUSY;
 c->BootDeadline=KeQueryInterruptTime()+200000000;
 static const ULONG clocks[]={0x232a0,0x232b4,0x23298,0x2329c};
 ULONG votes=QbtRead(c->G,0x52010);
 c->AddedVotes=0x40f&~votes;QbtWrite(c->G,0x52010,votes|0xf);c->Voted=TRUE;
 for(ULONG i=0;i<RTL_NUMBER_OF(clocks);i++){
  ULONG reg=clocks[i];
  if(i>=2&&(QbtRead(c->G,reg)&2))continue;
  if(!Poll(c,c->G,reg,0x80000000,0,1000))return STATUS_DEVICE_POWER_FAILURE;
 }
 QbtWrite(c->G,0x52010,QbtRead(c->G,0x52010)|0x400);
 if(!Poll(c,c->G,0x1e76c,0x80000000,0,1000))return STATUS_DEVICE_POWER_FAILURE;
 if(((QbtRead(c->U,0x68)>>8)&0xff)!=2||(QbtRead(c->U,0x40)&0x1001))return STATUS_DEVICE_BUSY;
 for(ULONG i=0;i<RTL_NUMBER_OF(UartOffsets);i++)c->OldUart[i]=QbtRead(c->U,UartOffsets[i]);
 for(ULONG i=0;i<4;i++)c->OldPins[i]=QbtRead(c->Pins,0x1000*i);
 for(ULONG i=0;i<4;i++)QbtWrite(c->Pins,0x1000*i,i<2?5:7);
 for(ULONG i=0;i<4;i++)c->OldRoot[i]=QbtRead(c->G,0x1e780+4*i);c->OldDfs=QbtRead(c->G,0x1e790);c->RegistersSaved=TRUE;
 QbtWrite(c->G,0x1e790,c->OldDfs&~1u);QbtWrite(c->G,0x1e784,384);QbtWrite(c->G,0x1e788,0xc476);QbtWrite(c->G,0x1e78c,0xc2f6);QbtWrite(c->G,0x1e780,(c->OldRoot[0]&~0x371fu)|0x2601);QbtWrite(c->G,0x1e77c,QbtRead(c->G,0x1e77c)|1);
 if(!Poll(c,c->G,0x1e77c,1,0,1000))return STATUS_IO_TIMEOUT;
 QbtIrqOff(c);QbtWrite(c->U,0xe18,0);QbtWrite(c->U,0x258,0);
 QbtWrite(c->U,0x28,QbtRead(c->U,0x28)|0x7f);QbtWrite(c->U,0xe30,QbtRead(c->U,0xe30)|0xf);QbtWrite(c->U,0x24,0x7f);QbtWrite(c->U,0x20,1);
 QbtWrite(c->U,0x48,0x41);QbtWrite(c->U,0x4c,0x41);QbtWrite(c->U,0x7c,0);QbtWrite(c->U,0x22c,0);QbtWrite(c->U,0x254,0);
 QbtWrite(c->U,0x25c,0);QbtWrite(c->U,0x280,0);QbtWrite(c->U,0x2a4,0);QbtWrite(c->U,0x2a8,0);QbtWrite(c->U,0x268,8);QbtWrite(c->U,0x28c,8);QbtWrite(c->U,0x26c,0);QbtWrite(c->U,0x294,160);QbtWrite(c->U,0x2ac,0);
 QbtWrite(c->U,0x260,0x4380e);QbtWrite(c->U,0x264,0xc3e0e);QbtWrite(c->U,0x284,0x4380e);QbtWrite(c->U,0x288,0xc3e0e);
 QbtWrite(c->U,0x80c,8);QbtWrite(c->U,0x810,16);QbtWrite(c->U,0x814,44);QbtWrite(c->U,0x618,0xffffffff);QbtWrite(c->U,0x648,0xffffffff);QbtWrite(c->U,0x630,0x08000000);
 static const UCHAR setup[][2]={{0x44,0},{0x41,1},{0x42,5},{0x40,1},{0x46,0x80}};
 for(ULONG i=0;i<RTL_NUMBER_OF(setup);i++){
  NTSTATUS status=Gpio(c,setup[i][0],setup[i][1]);
  if(!NT_SUCCESS(status))return status;
 }
 QbtDelay(50);
 if(!(QbtRead(c->Wlan,4)&2))QbtDelay(100);
 NTSTATUS status=Gpio(c,0x44,0x80);if(!NT_SUCCESS(status))return status;c->ResetReleased=TRUE;QbtDelay(50);
 DiscardRx(c);QbtDelay(2);DiscardRx(c);
 WdfInterruptAcquireLock(c->Interrupt);c->BootActive=TRUE;
 QbtWrite(c->U,0x644,0x0f00063c);QbtWrite(c->U,0xe1c,0x0c);WdfInterruptReleaseLock(c->Interrupt);
 return STATUS_SUCCESS;
}
VOID QbtStop(QBT*c){
 c->BootDeadline=0;
 if(c->ResetReleased){Gpio(c,0x44,0);QbtDelay(100);c->ResetReleased=FALSE;}
 if(c->RegistersSaved){
  QbtIrqOff(c);
  QbtWrite(c->U,0x634,4);Poll(c,c->U,0x640,16,16,1000);
  DiscardRx(c);
  if(QbtRead(c->U,0x40)&0x1000){QbtWrite(c->U,0x634,2);Poll(c,c->U,0x634,2,0,1000);QbtWrite(c->U,0x20,1);}
  if(QbtRead(c->U,0x40)&1){QbtWrite(c->U,0x604,2);Poll(c,c->U,0x604,2,0,1000);}
  QbtWrite(c->U,0x618,0xffffffff);QbtWrite(c->U,0x648,0xffffffff);
  for(ULONG i=0;i<RTL_NUMBER_OF(UartOffsets);i++)QbtWrite(c->U,UartOffsets[i],c->OldUart[i]);
  for(ULONG i=0;i<4;i++)QbtWrite(c->G,0x1e780+4*i,c->OldRoot[i]);QbtWrite(c->G,0x1e77c,QbtRead(c->G,0x1e77c)|1);Poll(c,c->G,0x1e77c,1,0,1000);QbtWrite(c->G,0x1e790,c->OldDfs);
  for(ULONG i=0;i<4;i++)QbtWrite(c->Pins,0x1000*i,c->OldPins[i]);
  c->RegistersSaved=FALSE;
 }
 if(c->Voted){QbtWrite(c->G,0x52010,QbtRead(c->G,0x52010)&~c->AddedVotes);c->Voted=FALSE;}
}
VOID QbtIrqOff(QBT*c){QbtWrite(c->U,0xe1c,0);QbtWrite(c->U,0x614,0);QbtWrite(c->U,0x644,0);}
static VOID DrainRx(QBT*c){
 ULONG status=QbtRead(c->U,0x804),words=status&0x1ffffff;
 if(words>48)InterlockedCompareExchange(&c->Fault,STATUS_DEVICE_DATA_ERROR,0);
 else for(ULONG i=0;i<words;i++){
  ULONG value=QbtRead(c->U,0x780),valid=4;
  if(i+1==words&&(status&0x80000000)){ULONG n=(status>>28)&7;if(n&&n<4)valid=n;}
  for(ULONG k=0;k<valid;k++){
   ULONG next=(c->RingWrite+1)&(QBT_RING_SIZE-1);
   if(next==c->RingRead){InterlockedCompareExchange(&c->Fault,STATUS_BUFFER_OVERFLOW,0);break;}
   c->Ring[c->RingWrite]=(UCHAR)(value>>(k*8));c->RingWrite=next;
  }
 }
 ULONG free=(c->RingRead-c->RingWrite-1)&(QBT_RING_SIZE-1);
 if(free<512&&!c->Paused){QbtWrite(c->U,0x2ac,0x80000002);c->Paused=TRUE;}
}
BOOLEAN QbtIsr(WDFINTERRUPT interrupt,ULONG message){
 UNREFERENCED_PARAMETER(message);QBT*c=QbtDevice(WdfInterruptGetDevice(interrupt));if(!c->Online&&!c->BootActive)return FALSE;
 ULONG rawM=QbtRead(c->U,0x610),rawS=QbtRead(c->U,0x640);if(!rawM&&!rawS)return FALSE;
 ULONG m=rawM&QbtRead(c->U,0x614),s=rawS&QbtRead(c->U,0x644);
 QbtWrite(c->U,0x618,rawM);QbtWrite(c->U,0x648,rawS);if(s&0x0c000000)DrainRx(c);
 if((s&0x0300060c)||(m&0x3300003c))InterlockedCompareExchange(&c->Fault,STATUS_DEVICE_DATA_ERROR,0);
 if(c->TxBytes){if(m&1){c->TxDone=TRUE;QbtWrite(c->U,0x614,0x3300003c);}else if(m&0x40000000)FillTx(c);}
 QbtWrite(c->U,0x618,rawM&0x40000000);
 if(c->Fault){QbtIrqOff(c);}
 WdfDpcEnqueue(c->Dpc);return TRUE;
}
