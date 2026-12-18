#include "../../platform/jfp_contact.h"
#define SYNA_TOUCH_GUARD CTL_CODE(FILE_DEVICE_UNKNOWN,0x830,METHOD_BUFFERED,FILE_READ_DATA)
typedef struct { WDFDEVICE Parent; } GUARD_DEVICE;
typedef struct { LONG Suppressed; } GUARD_FILE;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(GUARD_DEVICE,GuardDevice);
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(GUARD_FILE,GuardFile);
static VOID GuardRelease(WDFFILEOBJECT file) {
    WDFDEVICE device=WdfFileObjectGetDevice(file);WdfObjectAcquireLock(device);
    WDFDEVICE parent=GuardDevice(device)->Parent;
    if(parent && InterlockedExchange(&GuardFile(file)->Suppressed,0))InterlockedDecrement(&GetDeviceContext(parent)->Suppressed);
    WdfObjectReleaseLock(device);
}

static VOID FingerReport(PDEVICE_CONTEXT d,const TOUCH_REPORT *r,ULONGLONG now,BOOLEAN off) {
    const UCHAR *p=r->Points[0];
    LONG x=(p[2]+256*p[3])*JFP_PANEL_WIDTH/32767-JFP_CONTACT_X;
    LONG y=(p[4]+256*p[5])*JFP_PANEL_HEIGHT/32767-JFP_CONTACT_Y;
    if(off || r->Count!=1 || x*x+y*y>JFP_CONTACT_RADIUS*JFP_CONTACT_RADIUS) {
        d->FingerActive=0;
    } else if(!d->FingerActive || d->FingerId!=p[1]) {
        if(!++d->FingerGeneration)++d->FingerGeneration;
        d->FingerActive=d->FingerGeneration;
        d->FingerId=p[1];d->FingerSince=now;
    }
}
static VOID GuardControl(WDFQUEUE queue,WDFREQUEST request,size_t output,size_t input,ULONG code) {
    WDFDEVICE device=WdfIoQueueGetDevice(queue);WdfObjectAcquireLock(device);
    WDFDEVICE parent=GuardDevice(device)->Parent;
    PDEVICE_CONTEXT d=parent?GetDeviceContext(parent):NULL;
    NTSTATUS status=parent?STATUS_INVALID_DEVICE_REQUEST:STATUS_DEVICE_NOT_CONNECTED;
    if(d && code==JFP_QUERY_CONTACT && WdfRequestGetRequestorMode(request)==KernelMode &&
       !input && output==sizeof(ULONG)) {
        ULONG *generation;
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(ULONG),(PVOID*)&generation,NULL);
        if(NT_SUCCESS(status)){
            LockInput(d);
            ULONGLONG age=KeQueryInterruptTime()-d->FingerSince;
            *generation=(d->Ready && !d->Stopping && !d->Suppressed &&
                age>=400000 && age<30000000)?d->FingerActive:0;

            if(*generation && d->FingerId<16){
                ULONG bit=1u<<d->FingerId;
                if(d->Tap.Active==bit && (d->Tap.Pending&bit)){
                    d->Tap.Pending&=~bit;
                    ArmDeadline(d);
                }
            }
            UnlockInput(d);
            WdfRequestSetInformation(request,sizeof(ULONG));
        }
    } else if(d && code==SYNA_TOUCH_GUARD && input==sizeof(ULONG) && !output) {
        ULONG *value;status=WdfRequestRetrieveInputBuffer(request,sizeof(*value),(PVOID*)&value,NULL);
        if(NT_SUCCESS(status) && *value>1)status=STATUS_INVALID_PARAMETER;
        if(NT_SUCCESS(status)) {
            LONG old=InterlockedExchange(&GuardFile(WdfRequestGetFileObject(request))->Suppressed,(LONG)*value);
            if(old!=(LONG)*value) {
                LONG previous=InterlockedExchangeAdd(&d->Suppressed,(LONG)*value-old);
                if(!previous && *value) {
                    LockInput(d);ResetInput(d);ArmDeadline(d);
                    UnlockInput(d);
                }
            }
        }
    }
    WdfObjectReleaseLock(device);WdfRequestComplete(request,status);
}
static VOID TouchGuardCleanup(WDFOBJECT object) {
    PDEVICE_CONTEXT d=GetDeviceContext(object);
    if(d->Guard) {
        WDFQUEUE queue=WdfDeviceGetDefaultQueue(d->Guard);if(queue)WdfIoQueuePurgeSynchronously(queue);
        WdfObjectAcquireLock(d->Guard);GuardDevice(d->Guard)->Parent=NULL;WdfObjectReleaseLock(d->Guard);
        WdfObjectDelete(d->Guard);
    }
}
static NTSTATUS CreateTouchGuard(WDFDEVICE parent) {
    PDEVICE_CONTEXT d=GetDeviceContext(parent);
    UNICODE_STRING sddl=RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;IU)"),name=RTL_CONSTANT_STRING(L"\\Device\\SynaTouchGuard"),link=RTL_CONSTANT_STRING(L"\\DosDevices\\SynaTouchGuard");
    PWDFDEVICE_INIT init=WdfControlDeviceInitAllocate(WdfDeviceGetDriver(parent),&sddl);
    if(!init)return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=WdfDeviceInitAssignName(init,&name);
    if(!NT_SUCCESS(status)){WdfDeviceInitFree(init);return status;}
    WDF_FILEOBJECT_CONFIG f;WDF_FILEOBJECT_CONFIG_INIT(&f,NULL,NULL,GuardRelease);
    WDF_OBJECT_ATTRIBUTES a;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,GUARD_FILE);
    WdfDeviceInitSetFileObjectConfig(init,&f,&a);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,GUARD_DEVICE);a.ExecutionLevel=WdfExecutionLevelPassive;
    status=WdfDeviceCreate(&init,&a,&d->Guard);
    if(!NT_SUCCESS(status)){if(init)WdfDeviceInitFree(init);return status;}
    GuardDevice(d->Guard)->Parent=parent;
    WDF_IO_QUEUE_CONFIG q;WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q,WdfIoQueueDispatchSequential);q.EvtIoDeviceControl=GuardControl;q.EvtIoInternalDeviceControl=GuardControl;
    status=WdfIoQueueCreate(d->Guard,&q,WDF_NO_OBJECT_ATTRIBUTES,WDF_NO_HANDLE);
    if(NT_SUCCESS(status))status=WdfDeviceCreateSymbolicLink(d->Guard,&link);
    if(NT_SUCCESS(status))WdfControlFinishInitializing(d->Guard);
    return status;
}
