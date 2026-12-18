#pragma once
#include "../platform/jfp_contact.h"
typedef struct {
    KEVENT Ready,Done,Finished;
    NTSTATUS Status;
    PIO_WORKITEM Item;
    ULONG AtExposure;
} JFP_LIGHT;

static NTSTATUS JfpInternal(PCWSTR path,ULONG code,PVOID in,ULONG size,PULONG value){
    UNICODE_STRING name;
    RtlInitUnicodeString(&name,path);
    PFILE_OBJECT file;
    PDEVICE_OBJECT device;
    NTSTATUS status=IoGetDeviceObjectPointer(&name,FILE_READ_DATA,&file,&device);
    if(!NT_SUCCESS(status))return status;
    IO_STATUS_BLOCK io={0};KEVENT event;
    KeInitializeEvent(&event,NotificationEvent,FALSE);
    PIRP irp=IoBuildDeviceIoControlRequest(code,device,in,size,value,value?sizeof(ULONG):0,TRUE,&event,&io);
    if(!irp)status=STATUS_INSUFFICIENT_RESOURCES;
    else {
        IoGetNextIrpStackLocation(irp)->FileObject=file;
        status=IoCallDriver(device,irp);
        if(status==STATUS_PENDING){
            KeWaitForSingleObject(&event,Executive,KernelMode,FALSE,NULL);
            status=io.Status;
        }
        if(status==STATUS_SUCCESS && value && io.Information!=sizeof(ULONG))status=STATUS_DEVICE_DATA_ERROR;
    }
    ObDereferenceObject(file);
    return status;
}
static VOID JfpGuide(ULONG ms){
    (void)JfpInternal(L"\\Device\\QcomGpu",JFP_GUIDE,&ms,sizeof(ms),NULL);
}
static NTSTATUS JfpTouch(PULONG generation){
    *generation=0;
    return JfpInternal(L"\\Device\\SynaTouchGuard",JFP_QUERY_CONTACT,NULL,0,generation);
}
static VOID JfpPulseWorker(PDEVICE_OBJECT device,PVOID context){
    UNREFERENCED_PARAMETER(device);
    JFP_LIGHT *light=context;
    JFP_LIGHT_EVENTS e={&light->Ready,&light->Done};
    light->Status=JfpInternal(L"\\Device\\QcomGpu",JFP_BRIGHTNESS_PULSE,&e,sizeof(e),NULL);

    if(light->Status==STATUS_SUCCESS && KeReadStateEvent(&light->Done)){
        ULONG held=0;
        if(JfpTouch(&held)==STATUS_SUCCESS)light->AtExposure=held;
    }
    IoFreeWorkItem(light->Item);
    KeSetEvent(&light->Finished,IO_NO_INCREMENT,FALSE);
}
static NTSTATUS JfpFinishLight(JFP_LIGHT *light,PULONG held){
    KeSetEvent(&light->Done,IO_NO_INCREMENT,FALSE);
    KeWaitForSingleObject(&light->Finished,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=light->Status;
    if(held)*held=light->AtExposure;
    ExFreePool(light);
    return status;
}
static NTSTATUS JfpRunLight(WDFREQUEST request,WDFDEVICE device,JFP_LIGHT **out){
    JFP_LIGHT *light=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(JFP_LIGHT),'LpfJ');
    if(!light)return STATUS_INSUFFICIENT_RESOURCES;
    light->Item=IoAllocateWorkItem(WdfDeviceWdmGetDeviceObject(device));
    if(!light->Item){ExFreePool(light);return STATUS_INSUFFICIENT_RESOURCES;}
    KeInitializeEvent(&light->Ready,NotificationEvent,FALSE);
    KeInitializeEvent(&light->Done,NotificationEvent,FALSE);
    KeInitializeEvent(&light->Finished,NotificationEvent,FALSE);
    PVOID events[]={&light->Ready,&light->Finished};
    LARGE_INTEGER timeout={.QuadPart=-8000000};
    IoQueueWorkItem(light->Item,JfpPulseWorker,DelayedWorkQueue,light);
    NTSTATUS ready=KeWaitForMultipleObjects(2,events,WaitAny,Executive,KernelMode,FALSE,&timeout,NULL);
    if(ready!=STATUS_WAIT_0 || WdfRequestIsCanceled(request)){
        NTSTATUS finish=JfpFinishLight(light,NULL);
        return finish==STATUS_SUCCESS?STATUS_IO_TIMEOUT:finish;
    }
    *out=light;
    return STATUS_SUCCESS;
}

static EVT_WDF_TIMER JfpContactTimer;
static VOID JfpContactTimer(WDFTIMER timer){
    WDFDEVICE device=(WDFDEVICE)WdfTimerGetParentObject(timer);
    FP_CONTEXT *ctx=FpContext(device);
    WDFREQUEST request=NULL;
    NTSTATUS status=WdfIoQueueRetrieveNextRequest(ctx->Waiting,&request);
    if(status==STATUS_WDF_PAUSED){
        WdfTimerStart(timer,WDF_REL_TIMEOUT_IN_MS(250));
        return;
    }
    if(!NT_SUCCESS(status)){JfpGuide(0);return;}
    status=WdfRequestForwardToIoQueue(request,WdfDeviceGetDefaultQueue(device));
    if(!NT_SUCCESS(status))WdfRequestComplete(request,status);
    ULONG remaining=0;
    WdfIoQueueGetState(ctx->Waiting,&remaining,NULL);
    if(remaining)WdfTimerStart(timer,WDF_REL_TIMEOUT_IN_MS(20));
}

static NTSTATUS JfpWaitForContact(WDFREQUEST request,WDFDEVICE device,ULONG *generation){
    FP_CONTEXT *ctx=FpContext(device);
    if(WdfRequestIsCanceled(request))return STATUS_CANCELLED;
    JfpGuide(350);
    NTSTATUS status=JfpTouch(generation);
    if(status!=STATUS_SUCCESS)return status;
    if(*generation && *generation!=ctx->FingerGeneration){

        LARGE_INTEGER delay={.QuadPart=-250000};
        KeDelayExecutionThread(KernelMode,FALSE,&delay);
        ULONG confirmed=0;
        status=JfpTouch(&confirmed);
        if(status!=STATUS_SUCCESS)return status;
        if(WdfRequestIsCanceled(request))return STATUS_CANCELLED;
        if(confirmed==*generation){
            ctx->FingerGeneration=confirmed;
            JfpGuide(2500);
            return STATUS_SUCCESS;
        }
    }
    status=WdfRequestForwardToIoQueue(request,ctx->Waiting);
    if(!NT_SUCCESS(status))return status;
    WdfTimerStart(ctx->ContactTimer,WDF_REL_TIMEOUT_IN_MS(20));
    return STATUS_PENDING;
}
