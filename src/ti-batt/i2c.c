#include "battery.h"

#define M_DONE      (1u<<0)
#define M_NACK      (1u<<10)
#define M_ERRORS    ((1u<<1)|(1u<<2)|(1u<<3)|(1u<<4)|(1u<<5)|M_NACK|(1u<<12)|(1u<<13))
#define M_RX        ((1u<<26)|(1u<<27))
#define M_MASK      (M_DONE|M_ERRORS|M_RX)

typedef struct {PBAT_DEVICE Dev;UCHAR *Data;ULONG Length,Tx,Opcode;BOOLEAN Stop;} BAT_TRANSFER;
static ULONG BatRd(PUCHAR base,ULONG offset){return READ_REGISTER_ULONG((PULONG)(base+offset));}
static VOID BatWr(PUCHAR base,ULONG offset,ULONG value){WRITE_REGISTER_ULONG((PULONG)(base+offset),value);}

static VOID BatDpc(PKDPC dpc,PVOID context,PVOID arg1,PVOID arg2)
{
    UNREFERENCED_PARAMETER(dpc);UNREFERENCED_PARAMETER(arg1);UNREFERENCED_PARAMETER(arg2);
    PBAT_DEVICE dev=(PBAT_DEVICE)context;KeSetEvent(&dev->TransferDone,IO_NO_INCREMENT,FALSE);
}

static BOOLEAN BatIsr(PKINTERRUPT interrupt,PVOID context)
{
    UNREFERENCED_PARAMETER(interrupt);
    PBAT_DEVICE dev=(PBAT_DEVICE)context;ULONG irq=BatRd(dev->Se,0x610)&M_MASK;
    if(!irq)return FALSE;
    if(dev->TransferStatus==STATUS_PENDING) {
        if(!(irq&M_ERRORS) && (irq&M_RX)) {
            ULONG words=BatRd(dev->Se,0x804)&0x1ffffff;
            while(words--) {
                ULONG word=BatRd(dev->Se,0x780);
                for(ULONG i=0;i<4 && dev->RxRead<dev->RxLength;i++){dev->Rx[dev->RxRead++]=(UCHAR)word;word>>=8;}
            }
        }
        if(irq&(M_DONE|M_ERRORS)) {
            dev->TransferStatus=irq&M_ERRORS?(irq&M_NACK?STATUS_NO_SUCH_DEVICE:STATUS_IO_DEVICE_ERROR):
                dev->RxRead!=dev->RxLength?STATUS_DATA_ERROR:STATUS_SUCCESS;
            KeInsertQueueDpc(&dev->Dpc,NULL,NULL);
        }
    }
    BatWr(dev->Se,0x618,irq);return TRUE;
}

static BOOLEAN BatBegin(PVOID context)
{
    BAT_TRANSFER *io=(BAT_TRANSFER*)context;PBAT_DEVICE dev=io->Dev;
    if(dev->Stopping || !dev->I2cReady)return FALSE;
    dev->TransferStatus=STATUS_PENDING;
    dev->Rx=io->Data;dev->RxLength=io->Data?io->Length:0;dev->RxRead=0;
    BatWr(dev->Se,0x618,MAXULONG);
    BatWr(dev->Se,io->Opcode==2?0x270:0x26c,io->Length);
    BatWr(dev->Se,0x600,(io->Opcode<<27)|(BAT_GAUGE_ADDRESS<<9)|(io->Stop?0:4));
    if(io->Opcode==1)BatWr(dev->Se,0x700,io->Tx);
    return TRUE;
}

static BOOLEAN BatCancel(PVOID context)
{
    PBAT_DEVICE dev=(PBAT_DEVICE)context;
    dev->I2cReady=FALSE;dev->Rx=NULL;dev->RxLength=0;dev->TransferStatus=STATUS_CANCELLED;
    BatWr(dev->Se,0x614,0);BatWr(dev->Se,0x604,2);BatWr(dev->Se,0x618,MAXULONG);
    return TRUE;
}

NTSTATUS BatI2cTransfer(PBAT_DEVICE dev,ULONG opcode,ULONG tx,UCHAR *data,ULONG length,BOOLEAN stop)
{
    BAT_TRANSFER io={dev,data,length,tx,opcode,stop};PVOID events[]={&dev->TransferDone,&dev->StopEvent};
    LARGE_INTEGER timeout;timeout.QuadPart=-10000000;
    KeClearEvent(&dev->TransferDone);
    if(!KeSynchronizeExecution(dev->Interrupt,BatBegin,&io))return STATUS_DEVICE_NOT_READY;
    NTSTATUS status=KeWaitForMultipleObjects(2,events,WaitAny,Executive,KernelMode,FALSE,&timeout,NULL);
    status=status==STATUS_WAIT_0?dev->TransferStatus:status==STATUS_TIMEOUT?STATUS_IO_TIMEOUT:STATUS_CANCELLED;
    if(!NT_SUCCESS(status))KeSynchronizeExecution(dev->Interrupt,BatCancel,dev);
    return status;
}

NTSTATUS BatI2cInit(PBAT_DEVICE dev)
{
    if((BatRd(dev->Clock,4)&1) || (BatRd(dev->Clock,0)&0x80000000))return STATUS_DEVICE_NOT_READY;
    if(((BatRd(dev->Se,0x68)>>8)&255)!=3)return STATUS_DEVICE_CONFIGURATION_ERROR;
    for(ULONG i=0;i<2;i++)BatWr(dev->Tlmm,i*BAT_TLMM_STRIDE,7);
    BatWr(dev->Se,0x614,0);BatWr(dev->Se,0xe18,0);BatWr(dev->Se,0xe1c,4);
    BatWr(dev->Se,0x618,MAXULONG);BatWr(dev->Se,0x648,MAXULONG);
    BatWr(dev->Se,0xc44,MAXULONG);BatWr(dev->Se,0xd44,MAXULONG);
    BatWr(dev->Se,0x28,BatRd(dev->Se,0x28)|0x7f);BatWr(dev->Se,0xe30,BatRd(dev->Se,0xe30)|15);
    BatWr(dev->Se,0x24,0x7f);BatWr(dev->Se,0x20,1);BatWr(dev->Se,0x258,0);
    BatWr(dev->Se,0x260,0x7f8fe);BatWr(dev->Se,0x264,0xffefe);
    BatWr(dev->Se,0x284,0x7f8fe);BatWr(dev->Se,0x288,0xffefe);BatWr(dev->Se,0x254,0);
    BatWr(dev->Se,0x80c,0);BatWr(dev->Se,0x810,15);BatWr(dev->Se,0x814,16);
    BatWr(dev->Se,0x7c,0);BatWr(dev->Se,0x48,(7u<<4)|1);
    BatWr(dev->Se,0x278,(10u<<20)|(12u<<10)|26);
    KeInitializeDpc(&dev->Dpc,BatDpc,dev);KeInitializeEvent(&dev->TransferDone,NotificationEvent,FALSE);
    dev->TransferStatus=STATUS_DEVICE_NOT_READY;
    NTSTATUS status=IoConnectInterrupt(&dev->Interrupt,BatIsr,dev,NULL,dev->Irq.u.Interrupt.Vector,
        (KIRQL)dev->Irq.u.Interrupt.Level,(KIRQL)dev->Irq.u.Interrupt.Level,
        dev->Irq.Flags&CM_RESOURCE_INTERRUPT_LATCHED?Latched:LevelSensitive,
        dev->Irq.ShareDisposition==CmResourceShareShared,dev->Irq.u.Interrupt.Affinity,FALSE);
    if(NT_SUCCESS(status)){dev->I2cReady=TRUE;BatWr(dev->Se,0x614,M_MASK);}
    return status;
}

VOID BatI2cStop(PBAT_DEVICE dev)
{
    if(!dev->Interrupt)return;
    KeSynchronizeExecution(dev->Interrupt,BatCancel,dev);
    IoDisconnectInterrupt(dev->Interrupt);dev->Interrupt=NULL;KeFlushQueuedDpcs();
}
