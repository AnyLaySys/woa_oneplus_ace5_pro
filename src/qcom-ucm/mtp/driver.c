#include "mtp.h"
#include <usbfnbase.h>
#include <GenericUsbFnIoctl.h>

static const GUID MtpInterface={0x3d75bd4a,0xd44b,0x4aea,{0x9c,0x65,0xca,0x08,0x07,0xf9,0xb0,0x75}};
static KEVENT Stop;
static HANDLE Worker;
static PDEVICE_OBJECT ShutdownDevice;

typedef struct {
    KEVENT done;
    PIRP irp;
    ULONG pipe;
    MDL mdl;
    PFN_NUMBER pages[BYTES_TO_PAGES(MTP_CHUNK)+1];
} REQUEST;

struct _PORT {
    UCHAR buffer[MTP_WINDOW];
    PFILE_OBJECT file;
    PDEVICE_OBJECT device;
    REQUEST bus,bulk,control;
    ULONG in,out;
    BOOLEAN ready,reset,cancel,dead;
    USBFN_NOTIFICATION notification;
    USBFN_CLASS_INFORMATION_PACKET info;
    UCHAR setup[6];
};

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
    if(!r->irp){
        r->irp=IoAllocateIrp(p->device->StackSize,FALSE);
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
    sp->MajorFunction=IRP_MJ_DEVICE_CONTROL;
    sp->FileObject=p->file;
    sp->Parameters.DeviceIoControl.IoControlCode=code;
    sp->Parameters.DeviceIoControl.OutputBufferLength=size;
    if(pipe){
        r->pipe=*pipe;
        irp->AssociatedIrp.SystemBuffer=&r->pipe;
        sp->Parameters.DeviceIoControl.InputBufferLength=sizeof(r->pipe);
    }
    irp->Tail.Overlay.Thread=PsGetCurrentThread();
    irp->Tail.Overlay.OriginalFileObject=p->file;
    irp->UserBuffer=data;
    IoSetCompletionRoutine(irp,Complete,&r->done,TRUE,TRUE,TRUE);
    IoCallDriver(p->device,irp);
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
    case UsbfnEventUnConfigured:
    case UsbfnEventDetach:p->ready=FALSE;p->reset=TRUE;break;
    case UsbfnEventBusTearDown:p->dead=TRUE;return;
    case UsbfnEventSetupPacket:{
        USB_DEFAULT_PIPE_SETUP_PACKET q=p->notification.u.SetupPacket;
        ULONG pipe=0;
        BOOLEAN read=(q.bmRequestType.B&128)!=0;
        UCHAR status[]={4,0,1,0x20,0,0};
        RtlCopyMemory(p->setup,status,sizeof(status));
        if(q.wLength&&!Control(p,read?IOCTL_GENERICUSBFN_TRANSFER_IN:IOCTL_GENERICUSBFN_TRANSFER_OUT,
                &pipe,p->setup,min((ULONG)q.wLength,read?4u:6u))){p->dead=TRUE;return;}
        if(q.bRequest==0x66)p->reset=TRUE;
        if(q.bRequest==0x64)p->cancel=TRUE;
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
        if(end&&(timeout.QuadPart=(LONGLONG)KeQueryInterruptTime()-end)>=0){p->dead=TRUE;break;}
        NTSTATUS st=KeWaitForMultipleObjects(3,wait,WaitAny,Executive,KernelMode,FALSE,
                                             end?&timeout:NULL,NULL);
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

static void Serve(PORT *p)
{
    if(!Control(p,IOCTL_GENERICUSBFN_GET_CLASS_INFO,NULL,&p->info,sizeof(p->info)))return;
    USBFN_CLASS_INTERFACE *iface=&p->info.HighSpeedClassInterface;
    for(ULONG i=0;i<iface->PipeCount&&i<RTL_NUMBER_OF(iface->PipeArr);i++){
        USBFN_PIPE_INFORMATION *pipe=&iface->PipeArr[i];
        if(pipe->EpDesc.bmAttributes!=2)continue;
        if(pipe->EpDesc.bEndpointAddress&128)p->in=pipe->PipeId;
        else p->out=pipe->PipeId;
    }
    if(!p->in||!p->out||!Control(p,IOCTL_GENERICUSBFN_ACTIVATE_USB_BUS,NULL,NULL,0)||!Listen(p))return;
    SESSION *s=NULL;
    while(!p->dead&&!KeReadStateEvent(&Stop)){
        if(p->reset){FreeSession(s);s=NULL;p->reset=FALSE;}
        p->cancel=FALSE;
        if(!p->ready){
            PVOID wait[]={&Stop,&p->bus.done};
            if(KeWaitForMultipleObjects(2,wait,WaitAny,Executive,KernelMode,FALSE,NULL,NULL)!=STATUS_WAIT_1)break;
            Event(p);
            continue;
        }
        if(!s)s=NewSession(p,p->buffer);
        if(!s)break;
        LONG n=Transfer(p,p->buffer,512,RxCommand);
        if(n<0){if(p->reset||p->cancel)continue;break;}
        ULONG bytes=Command(s,(ULONG)n);
        if(bytes&&Transfer(p,p->buffer,bytes,Tx)<0&&!p->cancel&&!p->reset)break;
    }
    Cancel(p,&p->bus);
    FreeSession(s);
}

static BOOLEAN Release(PORT *p,BOOLEAN drain)
{
    REQUEST *requests[]={&p->bus,&p->bulk,&p->control};
    for(ULONG i=0;i<RTL_NUMBER_OF(requests);i++){
        REQUEST *r=requests[i];
        if(!r->irp)continue;
        if(!KeReadStateEvent(&r->done)){
            if(!drain)return FALSE;
            KeWaitForSingleObject(&r->done,Executive,KernelMode,FALSE,NULL);
        }
        r->irp->MdlAddress=NULL;
        IoFreeIrp(r->irp);
        r->irp=NULL;
    }
    if(p->file)ObDereferenceObject(p->file);
    ExFreePool(p);
    return TRUE;
}

static void Run(PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    LARGE_INTEGER delay;
    delay.QuadPart=-10000000;
    PORT *pending[2]={0};
    do{
        ULONG slot=RTL_NUMBER_OF(pending);
        for(ULONG i=0;i<RTL_NUMBER_OF(pending);i++){
            if(pending[i]&&Release(pending[i],FALSE))pending[i]=NULL;
            if(!pending[i])slot=i;
        }
        PWSTR links=NULL;
        if(slot==RTL_NUMBER_OF(pending)||!NT_SUCCESS(IoGetDeviceInterfaces(&MtpInterface,NULL,0,&links)))continue;
        if(*links){
            PORT *p=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(PORT),MTP_TAG);
            if(p){
                UNICODE_STRING path;
                RtlInitUnicodeString(&path,links);
                if(NT_SUCCESS(IoGetDeviceObjectPointer(&path,FILE_READ_DATA|FILE_WRITE_DATA,&p->file,&p->device)))
                    Serve(p);
                if(!Release(p,FALSE))pending[slot]=p;
            }
        }
        ExFreePool(links);
    }while(KeWaitForSingleObject(&Stop,Executive,KernelMode,FALSE,&delay)==STATUS_TIMEOUT);
    for(ULONG i=0;i<RTL_NUMBER_OF(pending);i++)if(pending[i])Release(pending[i],TRUE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}
static NTSTATUS Shutdown(PDEVICE_OBJECT device,PIRP irp)
{
    UNREFERENCED_PARAMETER(device);
    KeSetEvent(&Stop,IO_NO_INCREMENT,FALSE);
    irp->IoStatus.Status=STATUS_SUCCESS;
    irp->IoStatus.Information=0;
    IoCompleteRequest(irp,IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static void Unload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
    KeSetEvent(&Stop,IO_NO_INCREMENT,FALSE);
    ZwWaitForSingleObject(Worker,FALSE,NULL);
    ZwClose(Worker);
    IoUnregisterShutdownNotification(ShutdownDevice);
    IoDeleteDevice(ShutdownDevice);
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING registry)
{
    UNREFERENCED_PARAMETER(registry);
    KeInitializeEvent(&Stop,NotificationEvent,FALSE);
    driver->MajorFunction[IRP_MJ_SHUTDOWN]=Shutdown;
    NTSTATUS st=IoCreateDevice(driver,0,NULL,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,FALSE,&ShutdownDevice);
    if(!NT_SUCCESS(st))return st;
    st=IoRegisterShutdownNotification(ShutdownDevice);
    if(NT_SUCCESS(st)){
        st=PsCreateSystemThread(&Worker,SYNCHRONIZE,NULL,NULL,NULL,Run,NULL);
        if(NT_SUCCESS(st)){
            driver->DriverUnload=Unload;
            ShutdownDevice->Flags&=~DO_DEVICE_INITIALIZING;
            return STATUS_SUCCESS;
        }
        IoUnregisterShutdownNotification(ShutdownDevice);
    }
    IoDeleteDevice(ShutdownDevice);
    return st;
}
