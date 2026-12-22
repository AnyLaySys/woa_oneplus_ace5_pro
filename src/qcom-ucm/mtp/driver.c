#include "mtp.h"
#include <wdmsec.h>
#include <usbfnbase.h>
#include <GenericUsbFnIoctl.h>

static const GUID MtpInterface={0x3d75bd4a,0xd44b,0x4aea,{0x9c,0x65,0xca,0x08,0x07,0xf9,0xb0,0x75}};
static KEVENT Stop;
static const GUID Generic={0xfc8dadc9,0xf12a,0x427b,{0xa3,0x14,0x08,0x91,0x05,0xad,0x56,0x84}};
static const GUID Controller={0x1b0444ed,0x41e4,0x4900,{0x81,0x36,0x72,0xaf,0x43,0x10,0x9a,0x37}};
static const GUID ControlClass={0x7076184e,0x0568,0x439a,{0xa3,0x37,0x60,0x9d,0xc9,0x80,0x8b,0x1e}};
static UNICODE_STRING Link=RTL_CONSTANT_STRING(L"\\DosDevices\\Global\\UsbFunctionControl");
static HANDLE Worker[2];
static KMUTEX Lock;
static KEVENT Interrupt,Wake;
static BOOLEAN Mtp=TRUE,Active,Online;
static ULONG Input,Head,Tail,Generation;
#define VIDEO_MODE 6
static PORT *Stream;
static UCHAR Queue[64][13];
static ULONGLONG Last;

static void Enter(void){KeWaitForSingleObject(&Lock,Executive,KernelMode,FALSE,NULL);}
static void Leave(void){KeReleaseMutex(&Lock,FALSE);}
static PDEVICE_OBJECT ShutdownDevice;

typedef struct {
    KEVENT done;
    PIRP irp;
    ULONG pipe;
    MDL mdl;
    PFN_NUMBER pages[BYTES_TO_PAGES(MTP_CHUNK)+1];
} REQUEST;

#define NCM_SIZE 16384
#define NCM_FRAMES 16

struct _PORT {
    union {
        UCHAR buffer[MTP_WINDOW];
        struct {
            UCHAR ntb[NCM_SIZE],send[NCM_FRAMES][1514],input[NCM_SIZE],frame[NCM_FRAMES][1536];
        } net;
    } data;
    PFILE_OBJECT file;
    PDEVICE_OBJECT device;
    REQUEST bus,bulk,control,write,frames[NCM_FRAMES],reads[NCM_FRAMES];
    ULONG in,out;
    BOOLEAN disk,ready,reset,cancel,dead;
    USBFN_NOTIFICATION notification;
    USBFN_CLASS_INFORMATION_PACKET info;
    USBFN_CLASS_INFORMATION_PACKET_EX extended;
    UCHAR setup[28];
    HANDLE handle;
    PFILE_OBJECT tap;
    PDEVICE_OBJECT adapter;
    ULONG notify,ntbSize;
    BOOLEAN negotiated;
    BOOLEAN serial,dtr;
    ULONG rx,tx;
};

static BOOLEAN Connected(void)
{
    PWSTR links;
    if(!NT_SUCCESS(IoGetDeviceInterfaces(&Controller,NULL,0,&links)))return TRUE;
    BOOLEAN connected=*links!=0;
    ExFreePool(links);
    return connected;
}

static NTSTATUS Complete(PDEVICE_OBJECT device,PIRP irp,PVOID context)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(irp);
    KeSetEvent(context,IO_NO_INCREMENT,FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static BOOLEAN Submit(PORT *p,REQUEST *r,ULONG code,ULONG *pipe,PVOID data,ULONG size)
{
    if(p->dead||KeReadStateEvent(&Stop)||size>MTP_CHUNK)return FALSE;
    BOOLEAN frame=code==IRP_MJ_READ||code==IRP_MJ_WRITE;
    PDEVICE_OBJECT device=frame?p->adapter:p->device;
    if(!r->irp){
        r->irp=IoAllocateIrp(p->adapter?max(p->adapter->StackSize,p->device->StackSize):device->StackSize,FALSE);
        if(!r->irp)return FALSE;
        KeInitializeEvent(&r->done,NotificationEvent,FALSE);
    }else{
        r->irp->MdlAddress=NULL;
        KeClearEvent(&r->done);
        IoReuseIrp(r->irp,STATUS_NOT_SUPPORTED);
    }
    PIRP irp=r->irp;
    if(size){
        if(MmGetMdlByteCount(&r->mdl)!=size||MmGetMdlVirtualAddress(&r->mdl)!=data){
            MmInitializeMdl(&r->mdl,data,size);
            MmBuildMdlForNonPagedPool(&r->mdl);
        }
        irp->MdlAddress=&r->mdl;
    }
    PIO_STACK_LOCATION sp=IoGetNextIrpStackLocation(irp);
    if(frame){
        sp->MajorFunction=(UCHAR)code;
        sp->FileObject=p->tap;
        sp->Parameters.Read.Length=size;
    }else{
        sp->MajorFunction=IRP_MJ_DEVICE_CONTROL;
        sp->FileObject=p->file;
        sp->Parameters.DeviceIoControl.IoControlCode=code;
        sp->Parameters.DeviceIoControl.OutputBufferLength=size;
        if(code==IOCTL_GENERICUSBFN_REGISTER_USB_STRING){
            static USBFN_USB_STRING mac={4,L"0222D9875301"};
            irp->AssociatedIrp.SystemBuffer=&mac;
            sp->Parameters.DeviceIoControl.InputBufferLength=sizeof(mac);
        }else if(pipe){
            r->pipe=*pipe;
            irp->AssociatedIrp.SystemBuffer=&r->pipe;
            sp->Parameters.DeviceIoControl.InputBufferLength=sizeof(r->pipe);
        }
    }
    irp->Tail.Overlay.Thread=PsGetCurrentThread();
    irp->Tail.Overlay.OriginalFileObject=sp->FileObject;
    irp->UserBuffer=data;
    IoSetCompletionRoutine(irp,Complete,&r->done,TRUE,TRUE,TRUE);
    IoCallDriver(device,irp);
    return TRUE;
}

static void Cancel(PORT *p,REQUEST *r)
{
    if(!r->irp||KeReadStateEvent(&r->done))return;
    IoCancelIrp(r->irp);
    LARGE_INTEGER limit;
    limit.QuadPart=-2500000;
    if(KeWaitForSingleObject(&r->done,Executive,KernelMode,FALSE,&limit)!=STATUS_SUCCESS)p->dead=TRUE;
}

static BOOLEAN Control(PORT *p,ULONG code,ULONG *pipe,PVOID data,ULONG size)
{
    REQUEST *r=&p->control;
    if(!Submit(p,r,code,pipe,data,size))return FALSE;
    LARGE_INTEGER limit;
    limit.QuadPart=-20000000;
    PVOID wait[]={&r->done,&Stop};
    if(KeWaitForMultipleObjects(2,wait,WaitAny,Executive,KernelMode,FALSE,&limit,NULL)==STATUS_WAIT_0)
        return NT_SUCCESS(r->irp->IoStatus.Status);
    Cancel(p,r);
    return FALSE;
}

static BOOLEAN Listen(PORT *p)
{
    return Submit(p,&p->bus,IOCTL_GENERICUSBFN_BUS_EVENT_NOTIFICATION,NULL,
                  &p->notification,sizeof(p->notification));
}

static void Event(PORT *p)
{
    if(!NT_SUCCESS(p->bus.irp->IoStatus.Status)){p->dead=TRUE;return;}
    switch(p->notification.Event){
    case UsbfnEventConfigured:p->ready=TRUE;break;
    case UsbfnEventReset:
    case UsbfnEventUnConfigured:p->ready=FALSE;p->reset=TRUE;break;
    case UsbfnEventDetach:
    case UsbfnEventBusTearDown:p->dead=TRUE;return;
    case UsbfnEventSetInterface:
        if(p->tap&&p->notification.u.AlternateInterface.InterfaceNumber==1)
            p->dtr=p->notification.u.AlternateInterface.AlternateInterfaceNumber==1;
        break;
    case UsbfnEventSetupPacket:{
        USB_DEFAULT_PIPE_SETUP_PACKET q=p->notification.u.SetupPacket;
        ULONG pipe=0;
        BOOLEAN read=(q.bmRequestType.B&128)!=0;
        ULONG size;
        if(p->tap){
            static const USHORT params[]={28,1,NCM_SIZE,0,4,0,4,0,NCM_SIZE,0,4,0,4,NCM_FRAMES};
            RtlZeroMemory(p->setup,sizeof(p->setup));
            size=2;
            switch(q.bRequest){
            case 0x80:
                size=sizeof(params);
                RtlCopyMemory(p->setup,params,size);
                p->negotiated=TRUE;
                break;
            case 0x85:RtlCopyMemory(p->setup,&p->ntbSize,4);size=4;break;
            case 0x86:size=4;break;
            }
        }else if(p->serial){
            if(q.bRequest==0x22)p->dtr=(q.wValue.W&1)!=0;
            size=7;
        }else{
            UCHAR status[]={4,0,1,0x20,0,0};
            RtlCopyMemory(p->setup,status,sizeof(status));
            if(p->disk)p->setup[0]=(UCHAR)(UnitCount-1);
            size=p->disk?1u:read?4u:6u;
            if(q.bRequest==(p->disk?0xff:0x66))p->reset=TRUE;
            if(!p->disk&&q.bRequest==0x64)p->cancel=TRUE;
        }
        if(q.wLength&&!Control(p,read?IOCTL_GENERICUSBFN_TRANSFER_IN:IOCTL_GENERICUSBFN_TRANSFER_OUT,
                &pipe,p->setup,min((ULONG)q.wLength,size))){p->dead=TRUE;return;}
        if(p->tap&&!read&&q.bRequest==0x86&&q.wLength==4){
            RtlCopyMemory(&size,p->setup,4);
            if(size>=2048&&size<=NCM_SIZE)p->ntbSize=size;
        }
        if(!Control(p,read?IOCTL_GENERICUSBFN_CONTROL_STATUS_HANDSHAKE_OUT:
                IOCTL_GENERICUSBFN_CONTROL_STATUS_HANDSHAKE_IN,NULL,NULL,0)){p->dead=TRUE;return;}
        break;
    }
    default:break;
    }
    if(!Listen(p))p->dead=TRUE;
}

BOOLEAN Aborted(PORT *p)
{
    if(!p->dead&&KeReadStateEvent(&p->bus.done))Event(p);
    return p->dead||p->reset||p->cancel||KeReadStateEvent(&Stop);
}

LONG Transfer(PORT *p,PUCHAR data,ULONG length,PHASE phase)
{
    REQUEST *r=&p->bulk;
    BOOLEAN send=phase>=Tx;
    ULONG code=!send?IOCTL_GENERICUSBFN_TRANSFER_OUT:phase==TxEnd&&length%512==0?
        IOCTL_GENERICUSBFN_TRANSFER_IN_APPEND_ZERO_PKT:IOCTL_GENERICUSBFN_TRANSFER_IN;
    if(Aborted(p)||!Submit(p,r,code,send?&p->in:&p->out,data,length))return -1;
    PVOID wait[]={&Stop,&p->bus.done,&r->done};
    LONGLONG end=phase==RxCommand?0:(LONGLONG)KeQueryInterruptTime()+100000000;
    while(!Aborted(p)){
        LARGE_INTEGER timeout;
        timeout.QuadPart=-5000000;
        if(end&&(timeout.QuadPart=(LONGLONG)KeQueryInterruptTime()-end)>=0){p->dead=TRUE;break;}
        NTSTATUS st=KeWaitForMultipleObjects(3,wait,WaitAny,Executive,KernelMode,FALSE,&timeout,NULL);
        if(st==STATUS_TIMEOUT&&!end&&Connected())continue;
        if(st==STATUS_WAIT_2){
            IO_STATUS_BLOCK io=r->irp->IoStatus;
            if(NT_SUCCESS(io.Status)&&io.Information<=length&&(!send||io.Information==length))
                return (LONG)io.Information;
            p->dead=TRUE;
            return -1;
        }
        if(st!=STATUS_WAIT_1){p->dead=TRUE;break;}
    }
    Cancel(p,r);
    return -1;
}

static void SendInput(PORT *p,ULONG mode)
{
    REQUEST *r=&p->bulk;
    PVOID wait[]={&Stop,&Interrupt,&r->done};
    LARGE_INTEGER delay;
    delay.QuadPart=-4000000;
    ULONG length=mode==5?15:8;
    p->data.buffer[0]=0x55;p->data.buffer[1]=1;
    if(mode==5)p->data.buffer[2]=4;
    for(;;){
        Enter();
        if(Input!=mode||KeReadStateEvent(&Interrupt)){Leave();break;}
        if(mode==4)RtlZeroMemory(p->data.buffer+2,6);
        if(Head!=Tail){
            RtlCopyMemory(p->data.buffer+2,Queue[Head],length-2);
            Head=(Head+1)%RTL_NUMBER_OF(Queue);
        }
        if(Head==Tail)KeClearEvent(&Wake);
        Leave();
        if(!Submit(p,r,IOCTL_GENERICUSBFN_TRANSFER_IN,&p->in,p->data.buffer,length))break;
        wait[2]=&r->done;
        if(KeWaitForMultipleObjects(3,wait,WaitAny,Executive,KernelMode,FALSE,NULL,NULL)!=STATUS_WAIT_2){
            Cancel(p,r);break;
        }
        if(!NT_SUCCESS(r->irp->IoStatus.Status)||r->irp->IoStatus.Information!=length)break;
        Enter();
        Last=KeQueryInterruptTime();
        Leave();
        wait[2]=&Wake;
        NTSTATUS st=KeWaitForMultipleObjects(3,wait,WaitAny,Executive,KernelMode,FALSE,&delay,NULL);
        if(st!=STATUS_TIMEOUT&&st!=STATUS_WAIT_2)break;
    }
}

static void StreamLoop(PORT *p)
{
    ULONG capacity=p->serial?512:MTP_CHUNK;
    BOOLEAN reading=FALSE,writing=FALSE;
    RtlCopyMemory(p->setup,"\x00\xc2\x01\x00\x00\x00\x08",7);
    while(!p->dead){
        PVOID wait[]={&Stop,&Interrupt,&p->bus.done,&Wake,NULL,NULL};
        KWAIT_BLOCK blocks[RTL_NUMBER_OF(wait)];
        ULONG count=4;
        Enter();
        BOOLEAN open=!p->serial||(p->ready&&p->dtr);
        if(open!=(Stream!=NULL)){
            Stream=open?p:NULL;
            Online=open;
            Generation++;
            p->rx=p->tx=0;
        }
        if(p->reset){p->reset=p->dtr=FALSE;}
        BOOLEAN receive=open&&!reading&&!p->rx;
        ULONG send=open&&!writing?p->tx:0;
        KeClearEvent(&Wake);
        Leave();
        if(!open){
            Cancel(p,&p->bulk);
            Cancel(p,&p->write);
            reading=writing=FALSE;
            if(p->dead)break;
        }
        if(receive){
            if(!Submit(p,&p->bulk,IOCTL_GENERICUSBFN_TRANSFER_OUT,&p->out,p->data.buffer,capacity))break;
            reading=TRUE;
        }
        if(send){
            if(!Submit(p,&p->write,send%512?IOCTL_GENERICUSBFN_TRANSFER_IN:
                IOCTL_GENERICUSBFN_TRANSFER_IN_APPEND_ZERO_PKT,&p->in,p->data.buffer+MTP_CHUNK,send))break;
            writing=TRUE;
        }
        if(reading)wait[count++]=&p->bulk.done;
        if(writing)wait[count++]=&p->write.done;
        LARGE_INTEGER delay;
        delay.QuadPart=-5000000;
        NTSTATUS st=KeWaitForMultipleObjects(count,wait,WaitAny,Executive,KernelMode,FALSE,&delay,blocks);
        if(st==STATUS_TIMEOUT&&Connected())continue;
        if(st<2||(ULONG)st>=count)break;
        if(st==2){Event(p);continue;}
        if(st==3)continue;
        BOOLEAN read=wait[st]==&p->bulk.done;
        IO_STATUS_BLOCK io=(read?p->bulk.irp:p->write.irp)->IoStatus;
        if(!NT_SUCCESS(io.Status)||(read?io.Information>capacity:io.Information!=p->tx))break;
        Enter();
        if(read){reading=FALSE;p->rx=(ULONG)io.Information;}
        else{writing=FALSE;p->tx=0;}
        Leave();
    }
    Enter();
    Stream=NULL;
    Online=FALSE;
    Leave();
}

static BOOLEAN Pipes(PORT *p)
{
    USBFN_PIPE_INFORMATION *pipes;
    ULONG count;
    if(p->serial||p->tap){
        if(!Control(p,IOCTL_GENERICUSBFN_GET_CLASS_INFO_EX,NULL,&p->extended,sizeof(p->extended)))return FALSE;
        pipes=p->extended.HighSpeedClassInterfaceEx.PipeArr;
        count=p->extended.HighSpeedClassInterfaceEx.PipeCount;
    }else{
        if(!Control(p,IOCTL_GENERICUSBFN_GET_CLASS_INFO,NULL,&p->info,sizeof(p->info)))return FALSE;
        pipes=p->info.HighSpeedClassInterface.PipeArr;
        count=p->info.HighSpeedClassInterface.PipeCount;
    }
    p->in=p->out=0;
    for(ULONG i=0;i<count&&i<MAX_NUM_USBFN_PIPES;i++){
        USBFN_PIPE_INFORMATION *pipe=&pipes[i];
        if(pipe->EpDesc.bmAttributes==3)p->notify=pipe->PipeId;
        if(pipe->EpDesc.bmAttributes!=2)continue;
        if(pipe->EpDesc.bEndpointAddress&128)p->in=pipe->PipeId;
        else p->out=pipe->PipeId;
    }
    return p->tap?p->notify!=0:p->in&&p->out;
}

static BOOLEAN ReadUsb(PORT *p)
{
    return Submit(p,&p->bulk,IOCTL_GENERICUSBFN_TRANSFER_OUT,&p->out,
        p->data.net.input,NCM_SIZE);
}

static void Receive(PORT *p,ULONG bytes)
{
    PUCHAR data=p->data.net.input;
    USHORT *h=(PVOID)data;
    if(bytes<28||bytes>NCM_SIZE||h[0]!=0x434e||h[1]!=0x484d||h[2]!=12||h[4]>bytes)return;
    ULONG index=h[5],limit=h[4]?h[4]:bytes;
    if(index<12||(index&3)||index+16>limit)return;
    USHORT *d=(PVOID)(data+index);
    ULONG end=index+d[2];
    if(d[0]!=0x434e||d[1]!=0x304d||end>limit||d[3])return;
    for(ULONG i=4;i+4<=d[2]/2u;i+=2){
        ULONG start=d[i],length=d[i+1];
        if(start<12||length<14||length>1514||start+length>limit||(start<end&&start+length>index))return;
        for(ULONG j=0;j<RTL_NUMBER_OF(p->frames);j++){
            REQUEST *r=&p->frames[j];
            if(r->irp&&!KeReadStateEvent(&r->done))continue;
            PUCHAR frame=p->data.net.frame[j]+2;
            RtlCopyMemory(frame,data+start,length);
            Submit(p,r,IRP_MJ_WRITE,NULL,frame,length);
            break;
        }
    }
}

static void CancelNetwork(PORT *p)
{
    for(ULONG i=0;i<NCM_FRAMES;i++){
        Cancel(p,&p->frames[i]);
        Cancel(p,&p->reads[i]);
    }
}

static BOOLEAN ReadTap(PORT *p,ULONG i)
{
    return Submit(p,&p->reads[i],IRP_MJ_READ,NULL,p->data.net.send[i],1514);
}

static BOOLEAN SendNtb(PORT *p,ULONG *head,USHORT sequence)
{
    PUCHAR data=p->data.net.ntb;
    USHORT *h=(PVOID)data;
    ULONG length=26+4*NCM_FRAMES,count=0;
    RtlZeroMemory(data,length);
    while(count<NCM_FRAMES){
        ULONG i=*head;
        REQUEST *r=&p->reads[i];
        if(!KeReadStateEvent(&r->done))break;
        IO_STATUS_BLOCK io=r->irp->IoStatus;
        if(!NT_SUCCESS(io.Status)||io.Information<14||io.Information>1514)return FALSE;
        ULONG n=(ULONG)io.Information,start=length+((2-length)&3);
        if(start+n>p->ntbSize)break;
        RtlZeroMemory(data+length,start-length);
        RtlCopyMemory(data+start,p->data.net.send[i],n);
        h[10+2*count]=(USHORT)start;
        h[11+2*count]=(USHORT)n;
        length=start+n;
        count++;
        *head=(i+1)%NCM_FRAMES;
        if(!ReadTap(p,i))return FALSE;
    }
    if(length%512==0&&length<p->ntbSize)data[length++]=0;
    USHORT header[]={0x434e,0x484d,12,sequence,(USHORT)length,12,0x434e,0x304d,(USHORT)(12+4*count),0};
    RtlCopyMemory(h,header,sizeof(header));
    return Submit(p,&p->write,IOCTL_GENERICUSBFN_TRANSFER_IN,&p->in,data,length);
}

static void NcmLoop(PORT *p)
{
    ULONG head=0,failures=0;
    p->ntbSize=NCM_SIZE;
    static const UCHAR link[]={0xa1,0,1,0,0,0,0,0};
    LONGLONG rx=0,tx=0;
    USHORT sequence=0;
    IO_STATUS_BLOCK status;
    PVOID wait[]={&Stop,&Interrupt,&p->bus.done,&p->write.done,&p->bulk.done};
    KWAIT_BLOCK blocks[RTL_NUMBER_OF(wait)];
    while(!p->dead){
        if(p->reset){p->reset=p->dtr=p->negotiated=FALSE;p->ntbSize=NCM_SIZE;}
        BOOLEAN open=p->ready&&p->dtr&&p->negotiated;
        if(open!=Online){
            ULONG media=open;
            if(open){
                if(!Pipes(p)||!p->in||!p->out)break;
                RtlCopyMemory(p->setup,link,sizeof(link));
                if(!Control(p,IOCTL_GENERICUSBFN_TRANSFER_IN,&p->notify,p->setup,sizeof(link)))break;
            }else{
                Cancel(p,&p->bulk);
                CancelNetwork(p);
                Cancel(p,&p->write);
            }
            if(!NT_SUCCESS(ZwDeviceIoControlFile(p->handle,NULL,NULL,NULL,&status,
                CTL_CODE(FILE_DEVICE_UNKNOWN,6,METHOD_BUFFERED,FILE_ANY_ACCESS),&media,4,&media,4)))break;
            Enter();Online=open;Leave();
            rx=tx=0;
            if(open){
                head=failures=0;
                if(!ReadUsb(p))break;
                for(ULONG i=0;i<NCM_FRAMES;i++)if(!ReadTap(p,i))return;
            }
        }
        wait[3]=tx?&p->write.done:&p->reads[head].done;
        LONGLONG deadline=tx&&(!rx||tx<rx)?tx:rx;
        LARGE_INTEGER timeout;
        timeout.QuadPart=deadline?(LONGLONG)KeQueryInterruptTime()-deadline:0;
        if(timeout.QuadPart>0)timeout.QuadPart=0;
        NTSTATUS st=KeWaitForMultipleObjects(open?5:3,wait,WaitAny,Executive,KernelMode,FALSE,deadline?&timeout:NULL,blocks);
        if(st==STATUS_TIMEOUT){
            st=deadline==tx?3:4;
            Cancel(p,st==3?&p->write:&p->bulk);
            if(p->dead)break;
        }
        if(st==2){Event(p);continue;}
        if(st!=3&&st!=4)break;
        if(st==4){
            IO_STATUS_BLOCK io=p->bulk.irp->IoStatus;
            if(!NT_SUCCESS(io.Status)&&io.Status!=STATUS_CANCELLED&&io.Status!=STATUS_BUFFER_OVERFLOW&&io.Status!=STATUS_DATA_ERROR)break;
            ULONG n=NT_SUCCESS(io.Status)?(ULONG)io.Information:0;
            Receive(p,n);
            if(!ReadUsb(p))break;
            rx=n?(LONGLONG)KeQueryInterruptTime()+5000000:0;
        }else if(tx){
            IO_STATUS_BLOCK io=p->write.irp->IoStatus;
            tx=0;
            if(NT_SUCCESS(io.Status)&&io.Information==MmGetMdlByteCount(&p->write.mdl))failures=0;
            else if(++failures==3){
                Control(p,IOCTL_GENERICUSBFN_DEACTIVATE_USB_BUS,NULL,NULL,0);
                break;
            }
        }else{
            if(!SendNtb(p,&head,sequence++))break;
            tx=(LONGLONG)KeQueryInterruptTime()+5000000;
        }
    }
}

static void Serve(PORT *p,ULONG mode)
{
    p->serial=mode==SERIAL;
    if(mode==NCM){
        if(!Control(p,IOCTL_GENERICUSBFN_REGISTER_USB_STRING,NULL,NULL,0))return;
        if(!NT_SUCCESS(OpenTap(&p->handle,&p->tap)))return;
        p->adapter=IoGetRelatedDeviceObject(p->tap);
    }
    if(!Pipes(p)||!Control(p,IOCTL_GENERICUSBFN_ACTIVATE_USB_BUS,NULL,NULL,0))return;
    if(p->tap||p->serial||mode==VIDEO_MODE){
        if(!Listen(p))return;
        if(p->tap){NcmLoop(p);CancelNetwork(p);}
        else StreamLoop(p);
        Cancel(p,&p->bus);
        Cancel(p,&p->bulk);
        Cancel(p,&p->write);
        return;
    }
    if(mode==4||mode==5){SendInput(p,mode);return;}
    p->disk=mode>=IMAGE;
    if(!Listen(p))return;
    SESSION *s=NULL;
    while(!p->dead&&!KeReadStateEvent(&Stop)){
        if(p->reset){FreeSession(s);s=NULL;p->reset=FALSE;}
        p->cancel=FALSE;
        if(!p->ready){
            PVOID wait[]={&Stop,&p->bus.done};
            LARGE_INTEGER delay;
            delay.QuadPart=-5000000;
            NTSTATUS st=KeWaitForMultipleObjects(2,wait,WaitAny,Executive,KernelMode,FALSE,&delay,NULL);
            if(st==STATUS_TIMEOUT&&Connected())continue;
            if(st!=STATUS_WAIT_1)break;
            Event(p);
            continue;
        }
        if(p->disk){
            if(!Storage(p,p->data.buffer)){if(p->reset)continue;break;}
            if(!Online){Enter();Online=TRUE;Leave();}
            continue;
        }
        if(!s)s=NewSession(p,p->data.buffer);
        if(!s)break;
        LONG n=Transfer(p,p->data.buffer,512,RxCommand);
        if(n<0){if(p->reset||p->cancel)continue;break;}
        ULONG bytes=Command(s,(ULONG)n);
        if(bytes&&Transfer(p,p->data.buffer,bytes,Tx)<0&&!p->cancel&&!p->reset)break;
    }
    Cancel(p,&p->bus);
    FreeSession(s);
}

static BOOLEAN FreeRequest(REQUEST *r,BOOLEAN drain)
{
    if(!r->irp)return TRUE;
    if(!KeReadStateEvent(&r->done)){
        if(!drain)return FALSE;
        KeWaitForSingleObject(&r->done,Executive,KernelMode,FALSE,NULL);
    }
    r->irp->MdlAddress=NULL;
    IoFreeIrp(r->irp);
    r->irp=NULL;
    return TRUE;
}

static BOOLEAN Release(PORT *p,BOOLEAN drain)
{
    if(!FreeRequest(&p->bus,drain)||!FreeRequest(&p->bulk,drain)||
       !FreeRequest(&p->control,drain)||!FreeRequest(&p->write,drain))return FALSE;
    for(ULONG i=0;i<NCM_FRAMES;i++)
        if(!FreeRequest(&p->frames[i],drain)||!FreeRequest(&p->reads[i],drain))return FALSE;
    if(p->handle)ZwClose(p->handle);
    if(p->tap)ObDereferenceObject(p->tap);
    if(p->file)ObDereferenceObject(p->file);
    ExFreePool(p);
    return TRUE;
}

static void Run(PVOID context)
{
    BOOLEAN generic=context!=NULL;
    LARGE_INTEGER delay;
    delay.QuadPart=-2500000;
    PORT *pending[2]={0};
    do{
        ULONG slot=RTL_NUMBER_OF(pending);
        for(ULONG i=0;i<RTL_NUMBER_OF(pending);i++){
            if(pending[i]&&Release(pending[i],FALSE))pending[i]=NULL;
            if(!pending[i])slot=i;
        }
        Enter();
        ULONG mode=generic?(UnitCount?Settings.mode:Input):Mtp;
        Leave();
        PWSTR links=NULL;
        if(!mode||slot==RTL_NUMBER_OF(pending)||
           !NT_SUCCESS(IoGetDeviceInterfaces(generic?&Generic:&MtpInterface,NULL,0,&links)))continue;
        if(*links&&Connected()){
            PORT *p=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(PORT),MTP_TAG);
            if(p){
                UNICODE_STRING path;
                RtlInitUnicodeString(&path,links);
                if(NT_SUCCESS(IoGetDeviceObjectPointer(&path,FILE_READ_DATA|FILE_WRITE_DATA,&p->file,&p->device))){
                    Enter();
                    BOOLEAN run=generic?mode==(UnitCount?Settings.mode:Input):Mtp;
                    if(run&&generic){
                        Active=TRUE;
                        KeClearEvent(&Interrupt);
                        ResetUnits();
                    }
                    Leave();
                    if(run)Serve(p,mode);
                    if(generic){
                        Enter();
                        Active=Online=FALSE;
                        Last=Head=Tail=0;
                        Leave();
                    }
                }
                if(!Release(p,FALSE))pending[slot]=p;
            }
        }
        ExFreePool(links);
    }while(KeWaitForSingleObject(&Stop,Executive,KernelMode,FALSE,&delay)==STATUS_TIMEOUT);
    for(ULONG i=0;i<RTL_NUMBER_OF(pending);i++)if(pending[i])Release(pending[i],TRUE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void SelectInput(ULONG mode)
{
    if(Input==mode)return;
    if(Input>=SERIAL)PortMode(0);
    Input=mode;
    Last=Head=Tail=0;
    KeSetEvent(&Interrupt,IO_NO_INCREMENT,FALSE);
}

static NTSTATUS Request(PIRP irp,PIO_STACK_LOCATION sp)
{
    ULONG in=sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out=sp->Parameters.DeviceIoControl.OutputBufferLength;
    PUCHAR buf=irp->AssociatedIrp.SystemBuffer;
    if(sp->Parameters.DeviceIoControl.IoControlCode!=CTL_CODE(FILE_DEVICE_UNKNOWN,0x800,METHOD_BUFFERED,FILE_READ_DATA|FILE_WRITE_DATA)
        ||in<4)return STATUS_INVALID_PARAMETER;
    ULONG op=*(ULONG *)buf;
    if(op==0){
        if(out<sizeof(SETTINGS))return STATUS_BUFFER_TOO_SMALL;
        SETTINGS *result=(PVOID)buf;
        *result=Settings;
        if(Input>=SERIAL)result->flags|=1u<<(Input==NCM?19:18);
        if(Mtp)result->flags|=1u<<16;
        if(Online||(Last&&KeQueryInterruptTime()-Last<15000000))result->flags|=1u<<17;
        irp->IoStatus.Information=sizeof(SETTINGS);
    }else if(op==13){
        if((Input!=SERIAL&&Input!=VIDEO_MODE)||out<516||(Stream&&out-4<Stream->rx))return STATUS_INVALID_PARAMETER;
        *(ULONG *)buf=Stream?Generation:0;
        irp->IoStatus.Information=4;
        if(Stream&&Stream->rx){
            RtlCopyMemory(buf+4,Stream->data.buffer,Stream->rx);
            irp->IoStatus.Information+=Stream->rx;
            Stream->rx=0;
            KeSetEvent(&Wake,IO_NO_INCREMENT,FALSE);
        }
    }else if(op==14){
        if((Input!=SERIAL&&Input!=VIDEO_MODE)||in<=8||in>8+MTP_CHUNK||out<4)return STATUS_INVALID_PARAMETER;
        if(!Stream||((ULONG *)buf)[1]!=Generation)return STATUS_PORT_DISCONNECTED;
        if(!Stream->tx){
            Stream->tx=in-8;
            RtlCopyMemory(Stream->data.buffer+MTP_CHUNK,buf+8,Stream->tx);
            irp->IoStatus.Information=4;
            KeSetEvent(&Wake,IO_NO_INCREMENT,FALSE);
        }
    }else if(op==11){
        if(Input>=VIDEO_MODE)return STATUS_INVALID_PARAMETER;
        if(!Input||in<6||in>(Input==5?17u:10u)||(Input==5&&(in!=17||buf[4]!=4)))return STATUS_INVALID_PARAMETER;
        ULONG next=(Tail+1)%RTL_NUMBER_OF(Queue);
        if(next==Head){SelectInput(0);return STATUS_DEVICE_BUSY;}
        RtlZeroMemory(Queue[Tail],sizeof(Queue[Tail]));
        RtlCopyMemory(Queue[Tail],buf+4,in-4);
        Tail=next;
        KeSetEvent(&Wake,IO_NO_INCREMENT,FALSE);
    }else if((op>=3&&op<=5)||op==16){
        if((Input>=SERIAL||UnitCount)&&op!=3)return STATUS_DEVICE_BUSY;
        SelectInput(op==3?0:op==16?VIDEO_MODE:op);
    }else{
        if(Connected())return STATUS_DEVICE_BUSY;
        if(Active)return STATUS_DEVICE_NOT_READY;
        if(Input>=SERIAL)return STATUS_DEVICE_BUSY;
        if(op==SERIAL||op==NCM){
            if(UnitCount||Input)return STATUS_DEVICE_BUSY;
            NTSTATUS st=PortMode(op);
            if(!NT_SUCCESS(st))return st;
            SelectInput(op);
        }else if(op<=2)Mtp=op==2;
        else if(op==6){
            NTSTATUS st=Configure(FALSE);
            if(!NT_SUCCESS(st))return st;
            Unmount();
        }else{
            if(op>VOLUMES||in!=sizeof(SETTINGS)||UnitCount||Input)return STATUS_INVALID_PARAMETER;
            SETTINGS *args=(PVOID)buf;
            args->path[RTL_NUMBER_OF(args->path)-1]=0;
            NTSTATUS st=Mount(op,args->flags,args->path);
            if(!NT_SUCCESS(st))return st;
            Settings.mode=op;
            RtlCopyMemory(Settings.path,args->path,sizeof(Settings.path));
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS Dispatch(PDEVICE_OBJECT device,PIRP irp)
{
    UNREFERENCED_PARAMETER(device);
    PIO_STACK_LOCATION sp=IoGetCurrentIrpStackLocation(irp);
    NTSTATUS st=STATUS_SUCCESS;
    irp->IoStatus.Information=0;
    if(sp->MajorFunction==IRP_MJ_SHUTDOWN){
        KeSetEvent(&Stop,IO_NO_INCREMENT,FALSE);
        if(Input>=SERIAL)PortMode(0);
        if(UnitCount)Configure(FALSE);
    }
    else if(sp->MajorFunction==IRP_MJ_DEVICE_CONTROL||sp->MajorFunction==IRP_MJ_CLEANUP){
        Enter();
        if(sp->MajorFunction==IRP_MJ_CLEANUP)SelectInput(0);
        else st=Request(irp,sp);
        Leave();
    }
    irp->IoStatus.Status=st;
    IoCompleteRequest(irp,IO_NO_INCREMENT);
    return st;
}

static void Unload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
    KeSetEvent(&Stop,IO_NO_INCREMENT,FALSE);
    for(ULONG i=0;i<RTL_NUMBER_OF(Worker);i++)if(Worker[i]){
        ZwWaitForSingleObject(Worker[i],FALSE,NULL);
        ZwClose(Worker[i]);
    }
    if(UnitCount){Configure(FALSE);Unmount();}
    IoDeleteSymbolicLink(&Link);
    IoUnregisterShutdownNotification(ShutdownDevice);
    IoDeleteDevice(ShutdownDevice);
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING registry)
{
    UNREFERENCED_PARAMETER(registry);
    KeInitializeEvent(&Stop,NotificationEvent,FALSE);
    KeInitializeEvent(&Interrupt,NotificationEvent,FALSE);
    KeInitializeEvent(&Wake,NotificationEvent,FALSE);
    KeInitializeMutex(&Lock,0);
    driver->MajorFunction[IRP_MJ_CREATE]=driver->MajorFunction[IRP_MJ_CLOSE]=
    driver->MajorFunction[IRP_MJ_CLEANUP]=driver->MajorFunction[IRP_MJ_DEVICE_CONTROL]=
    driver->MajorFunction[IRP_MJ_SHUTDOWN]=Dispatch;
    UNICODE_STRING name=RTL_CONSTANT_STRING(L"\\Device\\UsbFunctionControl");
    UNICODE_STRING acl=RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    NTSTATUS st=IoCreateDeviceSecure(driver,0,&name,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,TRUE,&acl,&ControlClass,&ShutdownDevice);
    if(!NT_SUCCESS(st))return st;
    st=IoRegisterShutdownNotification(ShutdownDevice);
    if(!NT_SUCCESS(st)){IoDeleteDevice(ShutdownDevice);return st;}
    st=PortMode(0);
    if(NT_SUCCESS(st))st=Configure(FALSE);
    if(NT_SUCCESS(st))st=IoCreateSymbolicLink(&Link,&name);
    if(NT_SUCCESS(st))st=PsCreateSystemThread(&Worker[0],SYNCHRONIZE,NULL,NULL,NULL,Run,NULL);
    if(NT_SUCCESS(st))st=PsCreateSystemThread(&Worker[1],SYNCHRONIZE,NULL,NULL,NULL,Run,driver);
    if(!NT_SUCCESS(st)){Unload(driver);return st;}
    driver->DriverUnload=Unload;
    ShutdownDevice->Flags&=~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
