#include "ddrpwr.h"

static VOID Clear(PUCHAR m) {
    DdrWrite(m,0x3a4,1);KeMemoryBarrier();
    DdrWrite(m,0x208,0xf0);KeMemoryBarrier();
    DdrWrite(m,0x108,1);KeMemoryBarrier();
}
static VOID Arm(DDR_CONTEXT *c,ULONG index) {
    PUCHAR m=c->Monitor[index];ULONG level=DdrLevel(c->Demand[index]);
    DdrWrite(m,0x3ac,DdrThreshold(level,70));
    DdrWrite(m,0x3b0,DdrThreshold(level,45));DdrWrite(m,0x3b4,0);
    DdrWrite(m,0x20c,level?0xa0u:0x80u);
    DdrWrite(m,0x3a0,1);
}
static VOID Disable(DDR_CONTEXT *c) {
    for(ULONG i=0;i<2;i++) {
        DdrWrite(c->Monitor[i],0x3a0,0);KeMemoryBarrier();
        DdrWrite(c->Monitor[i],0x20c,0);
        DdrWrite(c->Monitor[i],0x10c,DdrRead(c->Monitor[i],0x10c)&~1u);
        Clear(c->Monitor[i]);
    }
}
static VOID Worker(PVOID context) {
    DDR_CONTEXT *c=context;
    for(;;) {
        KeWaitForSingleObject(&c->Wake,Executive,KernelMode,FALSE,NULL);
        WdfInterruptAcquireLock(c->Interrupt);
        ULONG pending=c->Pending;c->Pending=0;
        if(c->Stopping){WdfInterruptReleaseLock(c->Interrupt);break;}
        if(!pending){WdfInterruptReleaseLock(c->Interrupt);continue;}
        for(ULONG i=0;i<2;i++)if(pending&(1u<<i))c->Demand[i]=DdrDemand(c->Bytes[i]);
        ULONG level=DdrLevel((ULONGLONG)c->Demand[0]+c->Demand[1]);
        WdfInterruptReleaseLock(c->Interrupt);
        NTSTATUS status=level==c->Level?STATUS_SUCCESS:DdrPowerSet(c,level);
        WdfInterruptAcquireLock(c->Interrupt);
        if(!NT_SUCCESS(status)){c->Stopping=1;Disable(c);}
        else if(!c->Stopping)for(ULONG i=0;i<2;i++)if(pending&(1u<<i))Arm(c,i);
        WdfInterruptReleaseLock(c->Interrupt);
        if(!NT_SUCCESS(status))break;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}
EVT_WDF_INTERRUPT_ISR DdrIsr;
BOOLEAN DdrIsr(WDFINTERRUPT interrupt,ULONG message) {
    UNREFERENCED_PARAMETER(message);
    DDR_CONTEXT *c=DdrContext(WdfInterruptGetDevice(interrupt));BOOLEAN claimed=FALSE;
    for(ULONG i=0;i<2;i++) {
        PUCHAR m=c->Monitor[i];ULONG status=DdrRead(m,0x200)&0xf0;
        if(!status)continue;
        claimed=TRUE;DdrWrite(m,0x3a0,0);KeMemoryBarrier();DdrWrite(m,0x20c,0);
        ULONG zones=DdrRead(m,0x3d8),count=0;
        for(ULONG zone=0;zone<4;zone++)if(zones&(0xffu<<(zone*8)))
            count=max(count,DdrRead(m,0x3e0+zone*4)+1);
        c->Bytes[i]=min(count,0xffffu)<<16;
        Clear(m);c->Pending|=1u<<i;
    }
    if(claimed)WdfInterruptQueueDpcForIsr(interrupt);
    return claimed;
}
EVT_WDF_INTERRUPT_DPC DdrDpc;
VOID DdrDpc(WDFINTERRUPT interrupt,WDFOBJECT object) {
    UNREFERENCED_PARAMETER(object);
    KeSetEvent(&DdrContext(WdfInterruptGetDevice(interrupt))->Wake,IO_NO_INCREMENT,FALSE);
}
EVT_WDF_INTERRUPT_ENABLE DdrInterruptEnable;
NTSTATUS DdrInterruptEnable(WDFINTERRUPT interrupt,WDFDEVICE device) {
    UNREFERENCED_PARAMETER(interrupt);DDR_CONTEXT *c=DdrContext(device);
    Disable(c);
    for(ULONG i=0;i<2;i++) {
        PUCHAR m=c->Monitor[i];
        DdrWrite(m,0x3a8,19200*DDR_WINDOW_MS);
        DdrWrite(m,0x3b8,0x95250901);DdrWrite(m,0x3bc,0x01ff10ff);
        DdrWrite(m,0x10c,DdrRead(m,0x10c)|1u);
    }
    return STATUS_SUCCESS;
}
EVT_WDF_INTERRUPT_DISABLE DdrInterruptDisable;
NTSTATUS DdrInterruptDisable(WDFINTERRUPT interrupt,WDFDEVICE device) {
    UNREFERENCED_PARAMETER(interrupt);Disable(DdrContext(device));return STATUS_SUCCESS;
}
EVT_WDF_DEVICE_PREPARE_HARDWARE DdrPrepare;
NTSTATUS DdrPrepare(WDFDEVICE device,WDFCMRESLIST raw,WDFCMRESLIST translated) {
    DDR_CONTEXT *c=DdrContext(device);ULONG count=0,irqs=0;
    for(ULONG i=0;i<WdfCmResourceListGetCount(translated);i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(translated,i);
        if(r->Type==CmResourceTypeInterrupt) {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR u=WdfCmResourceListGetDescriptor(raw,i);
            if(irqs>=2 || !u || u->Type!=CmResourceTypeInterrupt ||
               u->u.Interrupt.Vector!=(irqs?37u:613u))return STATUS_DEVICE_CONFIGURATION_ERROR;
            irqs++;continue;
        }
        if(r->Type!=CmResourceTypeMemory)continue;
        if(count>=2 || r->u.Memory.Length!=0x400 ||
           r->u.Memory.Start.QuadPart!=(count?0x240b7300:0x240b3300))return STATUS_DEVICE_CONFIGURATION_ERROR;
        c->Monitor[count]=MmMapIoSpaceEx(r->u.Memory.Start,0x400,PAGE_READWRITE|PAGE_NOCACHE);
        if(!c->Monitor[count++])return STATUS_INSUFFICIENT_RESOURCES;
    }
    if(count!=2 || irqs!=2)return STATUS_DEVICE_CONFIGURATION_ERROR;
    PHYSICAL_ADDRESS address;address.QuadPart=0x16520000;
    c->Rsc=MmMapIoSpaceEx(address,0x10000,PAGE_READWRITE|PAGE_NOCACHE);
    address.QuadPart=0x81c60000;c->Db=MmMapIoSpaceEx(address,0x20000,PAGE_READONLY|PAGE_NOCACHE);
    return c->Rsc && c->Db?STATUS_SUCCESS:STATUS_INSUFFICIENT_RESOURCES;
}
EVT_WDF_DEVICE_RELEASE_HARDWARE DdrRelease;
NTSTATUS DdrRelease(WDFDEVICE device,WDFCMRESLIST translated) {
    UNREFERENCED_PARAMETER(translated);DDR_CONTEXT *c=DdrContext(device);
    for(ULONG i=0;i<2;i++)if(c->Monitor[i]){MmUnmapIoSpace(c->Monitor[i],0x400);c->Monitor[i]=NULL;}
    if(c->Rsc){MmUnmapIoSpace(c->Rsc,0x10000);c->Rsc=NULL;}
    if(c->Db){MmUnmapIoSpace(c->Db,0x20000);c->Db=NULL;}
    return STATUS_SUCCESS;
}
EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED DdrStart;
NTSTATUS DdrStart(WDFDEVICE device,WDF_POWER_DEVICE_STATE previous) {
    UNREFERENCED_PARAMETER(previous);DDR_CONTEXT *c=DdrContext(device);
    c->Stopping=0;c->Pending=0;c->Fault=FALSE;c->Level=MAXULONG;
    RtlZeroMemory(c->Demand,sizeof(c->Demand));KeClearEvent(&c->Wake);
    NTSTATUS status=DdrPowerInitialize(c);
    if(NT_SUCCESS(status))status=DdrPowerSet(c,0);
    if(!NT_SUCCESS(status)){DdrPowerRestore(c);return status;}
    status=PsCreateSystemThread(&c->Thread,SYNCHRONIZE,NULL,NULL,NULL,Worker,c);
    if(!NT_SUCCESS(status)){DdrPowerRestore(c);return status;}
    WdfInterruptAcquireLock(c->Interrupt);
    for(ULONG i=0;i<2;i++)Arm(c,i);
    WdfInterruptReleaseLock(c->Interrupt);
    return STATUS_SUCCESS;
}
EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED DdrStop;
NTSTATUS DdrStop(WDFDEVICE device,WDF_POWER_DEVICE_STATE target) {
    UNREFERENCED_PARAMETER(target);DDR_CONTEXT *c=DdrContext(device);
    WdfInterruptAcquireLock(c->Interrupt);c->Stopping=1;Disable(c);WdfInterruptReleaseLock(c->Interrupt);
    KeSetEvent(&c->Wake,IO_NO_INCREMENT,FALSE);
    if(c->Thread) {
        ZwWaitForSingleObject(c->Thread,FALSE,NULL);
        ZwClose(c->Thread);c->Thread=NULL;
    }
    return DdrPowerRestore(c);
}
EVT_WDF_DRIVER_DEVICE_ADD DdrAdd;
NTSTATUS DdrAdd(WDFDRIVER driver,PWDFDEVICE_INIT init) {
    UNREFERENCED_PARAMETER(driver);
    WDF_PNPPOWER_EVENT_CALLBACKS power;WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&power);
    power.EvtDevicePrepareHardware=DdrPrepare;power.EvtDeviceReleaseHardware=DdrRelease;
    power.EvtDeviceD0EntryPostInterruptsEnabled=DdrStart;power.EvtDeviceD0ExitPreInterruptsDisabled=DdrStop;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&power);
    WDF_OBJECT_ATTRIBUTES attributes;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes,DDR_CONTEXT);
    attributes.ExecutionLevel=WdfExecutionLevelPassive;
    WDFDEVICE device;NTSTATUS status=WdfDeviceCreate(&init,&attributes,&device);if(!NT_SUCCESS(status))return status;
    DDR_CONTEXT *c=DdrContext(device);KeInitializeEvent(&c->Wake,SynchronizationEvent,FALSE);
    KeInitializeEvent(&c->Complete,SynchronizationEvent,FALSE);
    WDF_INTERRUPT_CONFIG irq;WDF_INTERRUPT_CONFIG_INIT(&irq,DdrIsr,DdrDpc);
    irq.EvtInterruptEnable=DdrInterruptEnable;irq.EvtInterruptDisable=DdrInterruptDisable;
    irq.AutomaticSerialization=FALSE;
    status=WdfInterruptCreate(device,&irq,WDF_NO_OBJECT_ATTRIBUTES,&c->Interrupt);if(!NT_SUCCESS(status))return status;
    WDF_INTERRUPT_CONFIG_INIT(&irq,DdrRscIsr,NULL);irq.AutomaticSerialization=FALSE;irq.PassiveHandling=TRUE;
    return WdfInterruptCreate(device,&irq,WDF_NO_OBJECT_ATTRIBUTES,&c->RscInterrupt);
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING path) {
    WDF_DRIVER_CONFIG config;WDF_DRIVER_CONFIG_INIT(&config,DdrAdd);
    return WdfDriverCreate(driver,path,WDF_NO_OBJECT_ATTRIBUTES,&config,WDF_NO_HANDLE);
}
