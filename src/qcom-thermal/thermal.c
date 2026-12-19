#include <ntifs.h>
#include <wdf.h>
#include <oprghdlr.h>
#include <acpiioct.h>
#include "../platform/tsens.h"
#include "../ti-batt/power.h"
#include <initguid.h>
#include <poclass.h>
#include "adc.inc"
#include "tsens.inc"

static const PCWSTR Sensors[]={
    L"aoss-0",L"cpu-0-0-0",L"cpu-0-0-1",L"cpu-0-1-0",L"cpu-0-1-1",L"cpu-0-2-0",
    L"cpu-0-2-1",L"cpu-0-3-0",L"cpu-0-3-1",L"cpu-0-4-0",L"cpu-0-4-1",L"cpu-0-5-0",
    L"cpu-0-5-1",L"cpuss-0-0",L"cpuss-0-1",L"aoss-1",L"cpu-1-0-0",L"cpu-1-0-1",
    L"cpu-1-1-0",L"cpu-1-1-1",L"cpuss-1-0",L"cpuss-1-1",L"aoss-2",L"gpuss-0",
    L"gpuss-1",L"gpuss-2",L"gpuss-3",L"gpuss-4",L"gpuss-5",L"gpuss-6",
    L"gpuss-7",L"mdmss-0",L"mdmss-1",L"mdmss-2",L"mdmss-3",L"camera-0",
    L"camera-1",L"video",L"aoss-3",L"nsphvx-0",L"nsphvx-1",L"nsphvx-2",
    L"nsphmx-0",L"nsphmx-1",L"nsphmx-2",L"nsphmx-3",L"ddr",L"battery",
    L"skin",L"cam-flash",L"wlan",L"pa-1",L"rear-tof",L"pa-2",
    L"gpio04",L"xo",L"batt-con",L"usb-con",L"svooc-mos-btb",L"subboard",
    L"usb-left",L"usb-right",L"pmk8550",L"pm8550",L"pm8550ve-d",L"pm8550-f",
    L"pm8550ve-g",L"pmih010x",L"pm8550ve-i",L"pm8550vs-j",L"pmih010x-lite",L"pmih010x-chg"
};
enum { Battery=47, Board=48 };
C_ASSERT(Board+RTL_NUMBER_OF(AdcChannels)==RTL_NUMBER_OF(Sensors));

typedef struct { ULONG Index; } SENSOR_FILE;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SENSOR_FILE,SensorFile)
typedef struct { ULONGLONG Deadline; } READ_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(READ_CONTEXT,ReadContext)

enum { Cpu=1,Gpu=2,Npu=4,Ddr=8,Skin=16,Usb=32,Adc=64,Power=128,GpuIrq=256,AllZones=63 };
enum { CpuWait,GpuWait,NpuWait,BatteryWait,AdcWait,TimedWait };
static const ULONG Sources[]={Cpu,Gpu,Npu|Ddr,Power,Adc,0};

typedef struct {
    WDFWAITLOCK Lock;
    PVOID Region,Registration,Subscription;
    PCALLBACK_OBJECT Tsens,Battery,Events;
    volatile LONG64 Sample;
    TSENS_BANK Banks[2];
    ADC_PORT Ports[2];
    BOOLEAN Lite;
    volatile BOOLEAN Online;
    ULONG Changes;
    KSPIN_LOCK Schedule;
    ULONGLONG Due;
    WDFQUEUE Pending[RTL_NUMBER_OF(Sources)];
    ULONGLONG Deadline[RTL_NUMBER_OF(Sources)];
    WDFTIMER Timer;
    LONG Values[RTL_NUMBER_OF(Sensors)];
    LONG Zones[6];
    ULONGLONG BoardTime[RTL_NUMBER_OF(AdcChannels)];
} THERMAL;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(THERMAL,Thermal)

static VOID Schedule(THERMAL *t,LONG changes,ULONGLONG due) {
    KIRQL old;
    KeAcquireSpinLock(&t->Schedule,&old);
    if(t->Online) {
        t->Changes|=changes;
        if(!t->Due||due<t->Due) {
            t->Due=due;
            ULONGLONG now=KeQueryInterruptTime()/10000;
            WdfTimerStart(t->Timer,WDF_REL_TIMEOUT_IN_MS(due>now?due-now:1));
        }
    }
    KeReleaseSpinLock(&t->Schedule,old);
}

static VOID BatterySample(PVOID context,PVOID state,PVOID sample) {
    THERMAL *t=context;
    LONG64 next=((ULONG_PTR)state&QCB_DISPLAY_VALID)?(LONG64)sample:0;
    if((USHORT)InterlockedExchange64(&t->Sample,next)!=(USHORT)next)
        Schedule(t,Power,KeQueryInterruptTime()/10000);
}

static VOID Signal(PVOID context,PVOID event,PVOID data) {
    UNREFERENCED_PARAMETER(data);
    ULONG kind=(ULONG)(ULONG_PTR)event;
    if(kind==CpuChanged||kind==GpuReady)
        Schedule(context,kind==CpuChanged?Cpu:Gpu,KeQueryInterruptTime()/10000+100);
}

static VOID ReadSoc(THERMAL *t,ULONG groups) {
    LONG *v=t->Values;
    if(groups&(Cpu|Gpu)) {
        for(ULONG i=0;i<38;i++)v[i]=MINLONG;
        TSENS_PEAKS peaks=TsensQuery(t->Tsens,v);
        t->Zones[0]=min(peaks.Cpu[0],peaks.Cpu[1])==MINLONG?MINLONG:max(peaks.Cpu[0],peaks.Cpu[1])*100;
        t->Zones[1]=peaks.Gpu==MINLONG?MINLONG:peaks.Gpu*100;
    }
    if(groups&(Npu|Ddr)) {
        LONG peak=TsensScan((PUCHAR)t->Banks[1].Base,8,7,v+38,NULL);
        t->Zones[2]=peak==MINLONG?MINLONG:peak*100;
        t->Zones[3]=v[46];
    }
}

static LONG ReadBoard(THERMAL *t,ULONG i) {
    ULONGLONG now=KeQueryInterruptTime()/10000;
    if(!t->BoardTime[i]||now-t->BoardTime[i]>=1000) {
        t->Values[Board+i]=i==22&&!t->Lite?MINLONG:AdcRead(t->Ports,i);
        t->BoardTime[i]=now;
    }
    return t->Values[Board+i];
}

static VOID ReadZones(THERMAL *t,ULONG mask) {
    ReadSoc(t,mask);
    if(mask&Skin)t->Zones[4]=ReadBoard(t,0);
    if(mask&Usb) {
        LONG left=ReadBoard(t,12),right=ReadBoard(t,13),connector=ReadBoard(t,9);
        t->Zones[5]=max(connector,max(left,right));
    }
}

static ACPI_OP_REGION_HANDLER Zone;
static NTSTATUS Zone(ULONG access,PVOID region,ULONG offset,ULONG size,PULONG data,ULONG_PTR context,
                     PACPI_OP_REGION_CALLBACK completion,PVOID argument) {
    UNREFERENCED_PARAMETER(region);
    UNREFERENCED_PARAMETER(completion);
    UNREFERENCED_PARAMETER(argument);
    if(access!=ACPI_OPREGION_READ||size!=4||offset%4||offset>=24)return STATUS_INVALID_PARAMETER;
    THERMAL *t=(THERMAL*)context;
    WdfWaitLockAcquire(t->Lock,NULL);
    LONG value=t->Online?t->Zones[offset/4]:MINLONG;
    WdfWaitLockRelease(t->Lock);
    if(value==MINLONG)return STATUS_DEVICE_NOT_READY;
    *data=(ULONG)(value+273200)/100;
    return STATUS_SUCCESS;
}

static VOID Notify(WDFDEVICE device,ULONG mask) {
    ACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER input={0};
    ACPI_EVAL_OUTPUT_BUFFER result={0};
    input.Signature=ACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER_SIGNATURE;
    RtlCopyMemory(input.MethodName,"TUPD",4);
    input.IntegerArgument=mask;
    WDF_MEMORY_DESCRIPTOR in,out;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in,&input,sizeof(input));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out,&result,sizeof(result));
    WdfIoTargetSendIoctlSynchronously(WdfDeviceGetIoTarget(device),NULL,IOCTL_ACPI_EVAL_METHOD,&in,&out,NULL,NULL);
}

static ULONG Source(THERMAL *t,ULONG index) {
    if(index==Battery)return BatteryWait;
    if(index==0||index==15)return TimedWait;
    if(index<Board)return index<22?CpuWait:index<38?GpuWait:NpuWait;
    for(ULONG i=0;i<RTL_NUMBER_OF(Monitor);i++)if(index-Board==Monitor[i]) {
        ADC_PORT *p=t->Ports+i/7;
        return p->Enabled&&(p->Owned&(2u<<(i%7)))?AdcWait:TimedWait;
    }
    return TimedWait;
}

static EVT_WDF_DEVICE_FILE_CREATE OpenSensor;
static VOID OpenSensor(WDFDEVICE device,WDFREQUEST request,WDFFILEOBJECT file) {
    UNREFERENCED_PARAMETER(device);
    UNICODE_STRING name=*WdfFileObjectGetFileName(file);
    if(name.Length&&name.Buffer[0]==L'\\') {
        name.Buffer++;
        name.Length-=sizeof(WCHAR);
        name.MaximumLength=name.Length;
    }
    ULONG index=0;
    for(;index<RTL_NUMBER_OF(Sensors);index++) {
        UNICODE_STRING sensor;
        RtlInitUnicodeString(&sensor,Sensors[index]);
        if(RtlEqualUnicodeString(&name,&sensor,TRUE))break;
    }
    SensorFile(file)->Index=index;
    WdfRequestComplete(request,index<RTL_NUMBER_OF(Sensors)||!name.Length?STATUS_SUCCESS:STATUS_OBJECT_NAME_NOT_FOUND);
}

static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL Control;
static VOID Control(WDFQUEUE queue,WDFREQUEST request,size_t out,size_t in,ULONG code) {
    if(code!=IOCTL_THERMAL_READ_TEMPERATURE){WdfRequestComplete(request,STATUS_INVALID_DEVICE_REQUEST);return;}
    if(in!=sizeof(THERMAL_WAIT_READ)||out<sizeof(ULONG)){WdfRequestComplete(request,STATUS_INVALID_PARAMETER);return;}
    THERMAL *t=Thermal(WdfIoQueueGetDevice(queue));
    PTHERMAL_WAIT_READ wait;
    PULONG result=NULL;
    NTSTATUS status=WdfRequestRetrieveInputBuffer(request,sizeof(*wait),(PVOID*)&wait,NULL);
    if(NT_SUCCESS(status))status=WdfRequestRetrieveOutputBuffer(request,sizeof(*result),(PVOID*)&result,NULL);
    if(!NT_SUCCESS(status)){WdfRequestComplete(request,status);return;}
    READ_CONTEXT *r=ReadContext(request);
    WDFFILEOBJECT file=WdfRequestGetFileObject(request);
    if(!file||SensorFile(file)->Index>=RTL_NUMBER_OF(Sensors)){WdfRequestComplete(request,STATUS_INVALID_HANDLE);return;}
    if(!r->Deadline)r->Deadline=wait->Timeout==THERMAL_WAIT_READ_TIMEOUT_NONE?MAXULONGLONG:KeQueryInterruptTime()/10000+wait->Timeout;
    ULONG index=SensorFile(file)->Index;
    WdfWaitLockAcquire(t->Lock,NULL);
    LONG value;
    if(index==Battery) {
        ULONGLONG sample=ReadAcquire64(&t->Sample);
        value=sample&&KeQueryInterruptTime()/10000-(sample>>16)<=QCB_POWER_MAX_AGE_MS?(LONG)(USHORT)sample*100-273150:MINLONG;
    } else if(index>=Board)value=ReadBoard(t,index-Board);
    else {
        ReadSoc(t,index<38?Cpu|Gpu:Npu|Ddr);
        value=t->Values[index];
    }
    WdfWaitLockRelease(t->Lock);
    if(value==MINLONG){WdfRequestComplete(request,STATUS_DEVICE_NOT_READY);return;}
    ULONG temperature=(ULONG)(value+273200)/100;
    ULONGLONG now=KeQueryInterruptTime()/10000;
    if(now>=r->Deadline||temperature<wait->LowTemperature||temperature>wait->HighTemperature) {
        *result=temperature;
        WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,sizeof(*result));
        return;
    }
    ULONG source=Source(t,index);
    ULONGLONG due=source==TimedWait?min(r->Deadline,now+1000):r->Deadline;
    status=WdfRequestForwardToIoQueue(request,t->Pending[source]);
    if(!NT_SUCCESS(status)){WdfRequestComplete(request,status);return;}
    if(due<t->Deadline[source]) {
        t->Deadline[source]=due;
        Schedule(t,0,due);
    }
}

static EVT_WDF_TIMER Dispatch;
static VOID Dispatch(WDFTIMER timer) {
    WDFDEVICE device=WdfTimerGetParentObject(timer);
    THERMAL *t=Thermal(device);
    KIRQL old;
    KeAcquireSpinLock(&t->Schedule,&old);
    ULONG changes=t->Changes;
    t->Changes=0;
    t->Due=0;
    BOOLEAN online=t->Online;
    KeReleaseSpinLock(&t->Schedule,old);
    if(!online)return;
    ULONG mask=changes&AllZones;
    WdfWaitLockAcquire(t->Lock,NULL);
    if(changes&Adc) {
        ULONG changed=AdcChanged(t->Ports,t->Values+Board);
        for(ULONG i=0;i<RTL_NUMBER_OF(Monitor);i++)
            if(changed&(1u<<i))t->BoardTime[i]=KeQueryInterruptTime()/10000;
        if(changed&1)mask|=Skin;
        if(changed&0x3200)mask|=Usb;
    }
    ReadZones(t,mask);
    if(mask&Gpu)ArmTrips(t->Banks,t->Values+22);
    if(mask&(Npu|Ddr))ArmTrips(t->Banks+1,t->Values+38);
    for(ULONG i=0;i<RTL_NUMBER_OF(t->Zones);i++)if(t->Zones[i]==MINLONG)mask&=~(1u<<i);
    WdfWaitLockRelease(t->Lock);
    if(changes&GpuIrq)TsensSignal(t->Events,(mask&Gpu)?GpuChanged:GpuOffline);
    if(mask)Notify(device,mask);
    ULONGLONG now=KeQueryInterruptTime()/10000,next=MAXULONGLONG;
    for(ULONG i=0;i<RTL_NUMBER_OF(Sources);i++) {
        if(!(changes&Sources[i])&&now<t->Deadline[i]) {
            next=min(next,t->Deadline[i]);
            continue;
        }
        t->Deadline[i]=MAXULONGLONG;
        WDFREQUEST request;
        while(NT_SUCCESS(WdfIoQueueRetrieveNextRequest(t->Pending[i],&request))) {
            NTSTATUS status=WdfRequestForwardToIoQueue(request,WdfDeviceGetDefaultQueue(device));
            if(!NT_SUCCESS(status))WdfRequestComplete(request,status);
        }
    }
    if(next!=MAXULONGLONG)Schedule(t,0,next);
}

static EVT_WDF_INTERRUPT_ISR Interrupt;
static BOOLEAN Interrupt(WDFINTERRUPT irq,ULONG message) {
    UNREFERENCED_PARAMETER(message);
    THERMAL *t=Thermal(WdfInterruptGetDevice(irq));
    if(!t->Online)return FALSE;
    ULONGLONG now=KeQueryInterruptTime()/10000;
    for(ULONG i=0;i<2;i++)if(t->Banks[i].Interrupt==irq) {
        if(!TripInterrupt(t->Banks+i))return FALSE;
        Schedule(t,i?Npu|Ddr:Gpu|GpuIrq,now+20);
        return TRUE;
    }
    BOOLEAN changed=FALSE;
    BOOLEAN handled=AdcInterrupt(t->Ports,&changed);
    if(AdcInterrupt(t->Ports+1,&changed))handled=TRUE;
    if(changed)Schedule(t,Adc,now);
    return handled;
}

static EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED Start;
static NTSTATUS Start(WDFDEVICE device,WDF_POWER_DEVICE_STATE previous) {
    UNREFERENCED_PARAMETER(previous);
    THERMAL *t=Thermal(device);
    WdfWaitLockAcquire(t->Lock,NULL);
    RtlZeroMemory(t->Deadline,sizeof(t->Deadline));
    for(ULONG i=0;i<RTL_NUMBER_OF(t->Values);i++)t->Values[i]=MINLONG;
    for(ULONG i=0;i<RTL_NUMBER_OF(t->Zones);i++)t->Zones[i]=MINLONG;
    RtlZeroMemory(t->BoardTime,sizeof(t->BoardTime));
    for(ULONG i=0;i<2;i++)SaveTrips(t->Banks+i);
    t->Online=TRUE;
    AdcStart(t->Ports,t->Values+Board);
    for(ULONG i=0;i<RTL_NUMBER_OF(Monitor);i++)
        if(t->Values[Board+i]!=MINLONG)t->BoardTime[i]=KeQueryInterruptTime()/10000;
    ReadZones(t,AllZones);
    WdfWaitLockRelease(t->Lock);
    Schedule(t,AllZones,KeQueryInterruptTime()/10000+100);
    return STATUS_SUCCESS;
}

static EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED Stop;
static NTSTATUS Stop(WDFDEVICE device,WDF_POWER_DEVICE_STATE next) {
    UNREFERENCED_PARAMETER(next);
    THERMAL *t=Thermal(device);
    KIRQL old;
    KeAcquireSpinLock(&t->Schedule,&old);
    t->Online=FALSE;
    t->Changes=0;
    t->Due=0;
    KeReleaseSpinLock(&t->Schedule,old);
    WdfTimerStop(t->Timer,TRUE);
    WdfWaitLockAcquire(t->Lock,NULL);
    for(ULONG i=0;i<2;i++) {
        TSENS_BANK *b=t->Banks+i;
        WdfInterruptAcquireLock(b->Interrupt);
        RestoreTrips(b);
        WdfInterruptReleaseLock(b->Interrupt);
        AdcDisable(t->Ports+i);
    }
    WdfWaitLockRelease(t->Lock);
    TsensSignal(t->Events,GpuOffline);
    return STATUS_SUCCESS;
}

static EVT_WDF_DEVICE_PREPARE_HARDWARE Prepare;
static NTSTATUS Prepare(WDFDEVICE device,WDFCMRESLIST raw,WDFCMRESLIST translated) {
    THERMAL *t=Thermal(device);
    NTSTATUS status;
    for(ULONG i=0;i<WdfCmResourceListGetCount(translated);i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(translated,i);
        if(r->Type==CmResourceTypeMemory&&r->u.Memory.Length==PAGE_SIZE) {
            LONGLONG addr=r->u.Memory.Start.QuadPart;
            if(addr!=0x0c22a000&&addr!=0x0c22b000)continue;
            TSENS_BANK *b=t->Banks+(addr==0x0c22b000);
            b->Base=MmMapIoSpaceEx(r->u.Memory.Start,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
            b->Count=b==t->Banks?16:9;
            if(!b->Base)return STATUS_INSUFFICIENT_RESOURCES;
        }
        if(r->Type!=CmResourceTypeInterrupt)continue;
        WDF_INTERRUPT_CONFIG cfg;
        WDF_INTERRUPT_CONFIG_INIT(&cfg,Interrupt,NULL);
        cfg.PassiveHandling=TRUE;
        cfg.InterruptRaw=WdfCmResourceListGetDescriptor(raw,i);
        cfg.InterruptTranslated=r;
        ULONG vector=cfg.InterruptRaw->u.Interrupt.Vector;
        if(vector!=778&&vector!=805&&vector!=806)return STATUS_DEVICE_CONFIGURATION_ERROR;
        WDFINTERRUPT irq;
        status=WdfInterruptCreate(device,&cfg,WDF_NO_OBJECT_ATTRIBUTES,&irq);
        if(!NT_SUCCESS(status))return status;
        if(vector==778)t->Ports[0].Interrupt=t->Ports[1].Interrupt=irq;
        else t->Banks[vector-805].Interrupt=irq;
    }
    if(!t->Banks[0].Base||!t->Banks[1].Base||!t->Banks[0].Interrupt||!t->Banks[1].Interrupt||!t->Ports[0].Interrupt)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    PULONG bus=ThermalMap(0x0c400000,0x30000,PAGE_READONLY);
    if(!bus)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG count=READ_REGISTER_ULONG(bus+1)&0x7ff;
    if(READ_REGISTER_ULONG(bus)>>28==7&&count<=1024&&AdcOpen(t->Ports,bus,count,0x90)) {
        AdcOpen(t->Ports+1,bus,count,0x91);
        ADC_PORT lite={0};
        if(AdcOpen(&lite,bus,count,0x70c)) {
            UCHAR type[2],ctrl;
            if(AdcTransfer(&lite,4,type,2,FALSE)&&type[0]==9&&type[1]==0xc0&&AdcTransfer(&lite,0x46,&ctrl,1,FALSE))
                t->Lite=(ctrl&0x80)||AdcWrite(&lite,0x46,ctrl|0x80);
            AdcClose(&lite);
        }
    }
    MmUnmapIoSpace(bus,0x30000);
    if(!t->Ports[0].Write)return STATUS_DEVICE_CONFIGURATION_ERROR;
    status=TsensChannel(&t->Tsens);
    if(!NT_SUCCESS(status))return status;
    status=TsensEvents(&t->Events);
    if(!NT_SUCCESS(status))return status;
    t->Subscription=ExRegisterCallback(t->Events,Signal,t);
    if(!t->Subscription)return STATUS_INSUFFICIENT_RESOURCES;
    status=QcbDisplayChannel(&t->Battery);
    if(!NT_SUCCESS(status))return status;
    t->Registration=ExRegisterCallback(t->Battery,BatterySample,t);
    if(!t->Registration)return STATUS_INSUFFICIENT_RESOURCES;
    return RegisterOpRegionHandler(WdfDeviceWdmGetPhysicalDevice(device),ACPI_OPREGION_ACCESS_AS_COOKED,
                                   0x80,Zone,t,0,&t->Region);
}

static EVT_WDF_DEVICE_RELEASE_HARDWARE Release;
static NTSTATUS Release(WDFDEVICE device,WDFCMRESLIST translated) {
    UNREFERENCED_PARAMETER(translated);
    THERMAL *t=Thermal(device);
    if(t->Region)DeRegisterOpRegionHandler(WdfDeviceWdmGetPhysicalDevice(device),t->Region);
    if(t->Registration)ExUnregisterCallback(t->Registration);
    if(t->Subscription)ExUnregisterCallback(t->Subscription);
    if(t->Battery)ObDereferenceObject(t->Battery);
    if(t->Events)ObDereferenceObject(t->Events);
    if(t->Tsens)ObDereferenceObject(t->Tsens);
    for(ULONG i=0;i<2;i++) {
        if(t->Banks[i].Base)MmUnmapIoSpace(t->Banks[i].Base,PAGE_SIZE);
        AdcClose(t->Ports+i);
    }
    RtlZeroMemory(t->Banks,sizeof(t->Banks));
    t->Subscription=t->Registration=t->Region=NULL;
    t->Events=t->Tsens=t->Battery=NULL;
    t->Lite=FALSE;
    t->Sample=0;
    return STATUS_SUCCESS;
}

static EVT_WDF_DRIVER_DEVICE_ADD Add;
static NTSTATUS Add(WDFDRIVER driver,PWDFDEVICE_INIT init) {
    UNREFERENCED_PARAMETER(driver);
    WDF_PNPPOWER_EVENT_CALLBACKS callbacks;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&callbacks);
    callbacks.EvtDeviceD0EntryPostInterruptsEnabled=Start;
    callbacks.EvtDeviceD0ExitPreInterruptsDisabled=Stop;
    callbacks.EvtDevicePrepareHardware=Prepare;
    callbacks.EvtDeviceReleaseHardware=Release;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&callbacks);
    WDF_OBJECT_ATTRIBUTES a;
    WDF_FILEOBJECT_CONFIG files;
    WDF_FILEOBJECT_CONFIG_INIT(&files,OpenSensor,WDF_NO_EVENT_CALLBACK,WDF_NO_EVENT_CALLBACK);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,SENSOR_FILE);
    WdfDeviceInitSetFileObjectConfig(init,&files,&a);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,READ_CONTEXT);
    WdfDeviceInitSetRequestAttributes(init,&a);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,THERMAL);
    a.ExecutionLevel=WdfExecutionLevelPassive;
    a.SynchronizationScope=WdfSynchronizationScopeDevice;
    WDFDEVICE device;
    NTSTATUS status=WdfDeviceCreate(&init,&a,&device);
    if(!NT_SUCCESS(status))return status;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject=device;
    status=WdfWaitLockCreate(&a,&Thermal(device)->Lock);
    if(!NT_SUCCESS(status))return status;
    for(ULONG i=0;i<RTL_NUMBER_OF(Sensors);i++) {
        UNICODE_STRING name;
        RtlInitUnicodeString(&name,Sensors[i]);
        status=WdfDeviceCreateDeviceInterface(device,&GUID_DEVINTERFACE_TEMPERATURE_SENSOR,&name);
        if(!NT_SUCCESS(status))return status;
    }
    WDF_TIMER_CONFIG timer;
    KeInitializeSpinLock(&Thermal(device)->Schedule);
    WDF_TIMER_CONFIG_INIT(&timer,Dispatch);
    a.ExecutionLevel=WdfExecutionLevelPassive;
    status=WdfTimerCreate(&timer,&a,&Thermal(device)->Timer);
    if(!NT_SUCCESS(status))return status;
    WDF_IO_QUEUE_CONFIG q;
    WDF_IO_QUEUE_CONFIG_INIT(&q,WdfIoQueueDispatchManual);
    THERMAL *t=Thermal(device);
    for(ULONG i=0;i<RTL_NUMBER_OF(t->Pending);i++) {
        status=WdfIoQueueCreate(device,&q,WDF_NO_OBJECT_ATTRIBUTES,&t->Pending[i]);
        if(!NT_SUCCESS(status))return status;
    }
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q,WdfIoQueueDispatchSequential);
    q.EvtIoDeviceControl=Control;
    return WdfIoQueueCreate(device,&q,WDF_NO_OBJECT_ATTRIBUTES,NULL);
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING path) {
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config,Add);
    return WdfDriverCreate(driver,path,WDF_NO_OBJECT_ATTRIBUTES,&config,WDF_NO_HANDLE);
}
