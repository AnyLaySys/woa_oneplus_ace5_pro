#include "adapter.h"
#include "../regs.h"
#include "../../ti-batt/power.h"

static BOOLEAN Barrier(PVOID context){UNREFERENCED_PARAMETER(context);return TRUE;}
static VOID Synchronize(PVOID context) {
    A830_ADAPTER *a=context;BOOLEAN result;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,Barrier,a,0,&result);
    if(!NT_SUCCESS(status))A830SetFailure(a,status);
}
static VOID DisplayWake(PKDPC dpc,PVOID context,PVOID first,PVOID second) {
    UNREFERENCED_PARAMETER(dpc);UNREFERENCED_PARAMETER(first);UNREFERENCED_PARAMETER(second);
    A830_ADAPTER *a=context;KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
}
static VOID RegisterHardwareInfo(PDEVICE_OBJECT device) {
    HANDLE key;
    if(!NT_SUCCESS(IoOpenDeviceRegistryKey(device,PLUGPLAY_REGKEY_DRIVER,KEY_SET_VALUE,&key)))return;
    static const struct {PCWSTR Name,Value;} strings[]={
        {L"HardwareInformation.AdapterString",L"Qualcomm Adreno 830"},
        {L"HardwareInformation.ChipType",L"Qualcomm Adreno 830"},
        {L"HardwareInformation.DacType",L"Internal"},
        {L"HardwareInformation.BiosString",L"UEFI"}
    };
    UNICODE_STRING name,value;
    for(ULONG i=0;i<RTL_NUMBER_OF(strings);i++) {
        RtlInitUnicodeString(&name,strings[i].Name);RtlInitUnicodeString(&value,strings[i].Value);
        ZwSetValueKey(key,&name,0,REG_SZ,value.Buffer,value.Length+sizeof(WCHAR));
    }
    ULONG bytes=A830_SEGMENT_BYTES;ULONGLONG wideBytes=bytes;
    RtlInitUnicodeString(&name,L"HardwareInformation.MemorySize");
    ZwSetValueKey(key,&name,0,REG_DWORD,&bytes,sizeof(bytes));
    RtlInitUnicodeString(&name,L"HardwareInformation.qwMemorySize");
    ZwSetValueKey(key,&name,0,REG_QWORD,&wideBytes,sizeof(wideBytes));
    ZwClose(key);
}
static NTSTATUS AodEnergyChanged(LPCGUID guid,PVOID value,ULONG bytes,PVOID context) {
    UNREFERENCED_PARAMETER(guid);
    A830_ADAPTER *a=context;
    if(bytes==sizeof(ULONG)) {
        ULONG state=*(const ULONG *)value;
        InterlockedExchange(&a->AodEnergySaver,state==1 || state==2);
    }
    return STATUS_SUCCESS;
}
static VOID AodBatteryChanged(PVOID context,PVOID value,PVOID sample) {
    A830_ADAPTER *a=context;
    InterlockedExchange64(&a->BatterySample,(LONG64)sample);
    LONG state=(LONG)(ULONG_PTR)value;
    if(InterlockedExchange(&a->AodBatteryState,state)!=state &&
       ReadAcquire8((volatile CHAR *)&a->AodActive))A830WakeDisplay(a);
}
static NTSTATUS Add(PDEVICE_OBJECT device,PVOID *context) {
    A830_ADAPTER *a=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*a),GPU_TAG);
    if(!a)return STATUS_INSUFFICIENT_RESOURCES;
    a->BrightnessWork=IoAllocateWorkItem(device);
    if(!a->BrightnessWork){ExFreePoolWithTag(a,GPU_TAG);return STATUS_INSUFFICIENT_RESOURCES;}
    KeInitializeEvent(&a->BrightnessIdle,NotificationEvent,TRUE);
    RegisterHardwareInfo(device);

    a->Hardware.Synchronize=Synchronize;a->Hardware.Host=a;
    KeInitializeSpinLock(&a->Hardware.WaitLock);
    InitializeListHead(&a->Hardware.FenceWaits);
    InitializeListHead(&a->Hardware.DirectWaits);
    KeInitializeEvent(&a->Hardware.HfiReply,SynchronizationEvent,FALSE);
    KeInitializeSpinLock(&a->Hardware.RingLock);
    KeInitializeMutex(&a->Hardware.MappingLock,0);KeInitializeMutex(&a->Hardware.PowerLock,0);
    KeInitializeSpinLock(&a->QueueLock);KeInitializeMutex(&a->DisplayPowerLock,0);KeInitializeMutex(&a->PagingLock,0);
    KeInitializeEvent(&a->Wake,SynchronizationEvent,FALSE);InitializeListHead(&a->Pending);InitializeListHead(&a->Free);InitializeListHead(&a->Inflight);InitializeListHead(&a->Contexts);KeInitializeSpinLock(&a->ContextLock);
    KeInitializeDpc(&a->DisplayWake,DisplayWake,a);
    KeInitializeSpinLock(&a->CompletionNotifyLock);
    for(ULONG i=0;i<A830_QUEUE_DEPTH;i++)InsertTailList(&a->Free,&a->Jobs[i].Entry);
    static const GUID energySaver={0x550e8400,0xe29b,0x41d4,{0xa7,0x16,0x44,0x66,0x55,0x44,0x00,0x00}};
    if(!NT_SUCCESS(PoRegisterPowerSettingCallback(NULL,&energySaver,AodEnergyChanged,a,&a->AodEnergyRegistration)))
        a->AodEnergyRegistration=NULL;
    if(NT_SUCCESS(QcbDisplayChannel(&a->AodBatteryChannel)))
        a->AodBatteryRegistration=ExRegisterCallback(a->AodBatteryChannel,AodBatteryChanged,a);
    a->Brightness=47;a->PanelBrightness=A830BacklightLevel(a->Brightness);*context=a;return STATUS_SUCCESS;
}
static NTSTATUS StopWorker(A830_ADAPTER *a,BOOLEAN reset) {
    InterlockedExchange(&a->Stopping,1);
    NTSTATUS status=reset?STATUS_SUCCESS:A830BridgeCloseVideo();
    InterlockedIncrement(&a->Generation);A830SetFailure(a,STATUS_DEVICE_NOT_READY);
    A830BrightnessStop(a);
    KIRQL old;KeAcquireSpinLock(&a->ContextLock,&old);
    for(PLIST_ENTRY e=a->Contexts.Flink;e!=&a->Contexts;e=e->Flink) {
        A830_CONTEXT *c=CONTAINING_RECORD(e,A830_CONTEXT,Entry);A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
        InterlockedExchange((volatile LONG *)&page->Status,STATUS_DEVICE_REMOVED);InterlockedIncrement((volatile LONG *)&page->Generation);
        KeSetEvent(c->Completion,IO_NO_INCREMENT,FALSE);
    }
    KeReleaseSpinLock(&a->ContextLock,old);KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    if(a->Thread){ZwWaitForSingleObject(a->Thread,FALSE,NULL);ZwClose(a->Thread);a->Thread=NULL;}
    KeAcquireSpinLock(&a->QueueLock,&old);
    PEX_TIMER timer=a->FenceTimer;a->FenceTimer=NULL;a->FenceArmed=FALSE;
    KeReleaseSpinLock(&a->QueueLock,old);
    if(timer)ExDeleteTimer(timer,TRUE,TRUE,NULL);
    if(!reset)GpuDetachThermal(&a->Hardware);
    if(!NT_SUCCESS(status))return status;
    if(a->BridgeAttached)A830BridgeStopHardware(a);
    else if(a->Hardware.Online)GpuStop(&a->Hardware);
    KeAcquireSpinLock(&a->QueueLock,&old);
    A830DrainCompletionNotifications(a,TRUE);
    KeReleaseSpinLock(&a->QueueLock,old);
    A830Retire(a);
    PLIST_ENTRY entry;
    while((entry=ExInterlockedRemoveHeadList(&a->Pending,&a->QueueLock))) {
        A830FinishJob(CONTAINING_RECORD(entry,A830_JOB,Entry),TRUE);
        A830RecycleJob(a,CONTAINING_RECORD(entry,A830_JOB,Entry));
    }
    return STATUS_SUCCESS;
}
static VOID CheckFence(PEX_TIMER timer,PVOID context) {
    A830_ADAPTER *a=context;
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    if(a->FenceTimer==timer){
        a->FenceArmed=FALSE;
        if(!a->Stopping && !a->Failed && a->IrqRead!=a->IrqWrite){
            BOOLEAN result=FALSE;
            NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830InterruptComplete,a,0,&result);
            if(!NT_SUCCESS(status))KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
        }
    }
    KeReleaseSpinLock(&a->QueueLock,old);
}
static NTSTATUS StartWorker(A830_ADAPTER *a) {
    OBJECT_ATTRIBUTES attributes;InitializeObjectAttributes(&attributes,NULL,OBJ_KERNEL_HANDLE,NULL,NULL);
    InterlockedExchange(&a->Stopping,0);
    NTSTATUS status=PsCreateSystemThread(&a->Thread,SYNCHRONIZE,&attributes,NULL,NULL,A830Worker,a);
    if(NT_SUCCESS(status)){
        PEX_TIMER timer=ExAllocateTimer(CheckFence,a,EX_TIMER_HIGH_RESOLUTION);
        KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
        a->FenceTimer=timer;
        KeReleaseSpinLock(&a->QueueLock,old);
    }
    return status;
}
NTSTATUS A830AdapterStop(PVOID context) {
    A830_ADAPTER *a=context;
    NTSTATUS status=StopWorker(a,FALSE);
    if(NT_SUCCESS(status))status=A830DisplayRelease(a);
    if(NT_SUCCESS(status))status=A830DpuStop(a);
    if(NT_SUCCESS(status))status=QcomGpuScanoutStop(a);
    if(!NT_SUCCESS(status))return status;
    A830BridgeDetach(a);
    GpuStop(&a->Hardware);A830MemoryStop(a);
    NTSTATUS rails=GpuMultimediaPower(&a->Hardware,GPU_MULTIMEDIA_DISPLAY,FALSE);
    if(!NT_SUCCESS(rails))return rails;
    GpuUnbind(&a->Hardware);A830DisplayStop(a);return STATUS_SUCCESS;
}
static NTSTATUS Start(PVOID context,PDXGK_START_INFO start,PDXGKRNL_INTERFACE dxgk,PULONG sources,PULONG children) {
    UNREFERENCED_PARAMETER(start);
    A830_ADAPTER *a=context;a->Dxgk=*dxgk;*sources=0;*children=0;
    A830SetFailure(a,0);

    NTSTATUS displayStatus=A830DisplayStart(a);

    if(!NT_SUCCESS(displayStatus))return displayStatus;
    *sources=1;*children=1;
    DXGK_DEVICE_INFO info={0};NTSTATUS status=dxgk->DxgkCbGetDeviceInformation(dxgk->DeviceHandle,&info);
    if(!NT_SUCCESS(status)){A830DisplayStop(a);return status;}
    PHYSICAL_ADDRESS registers={0};ULONG length=0;
    for(ULONG list=0;list<info.TranslatedResourceList->Count;list++) {
        PCM_PARTIAL_RESOURCE_LIST resources=&info.TranslatedResourceList->List[list].PartialResourceList;
        for(ULONG i=0;i<resources->Count;i++) {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR r=resources->PartialDescriptors+i;
            if(r->Type==CmResourceTypeMemory && r->u.Memory.Start.QuadPart==0x03D00000){registers=r->u.Memory.Start;length=r->u.Memory.Length;}
        }
    }

    a->GpuRegisters=registers;a->GpuRegisterSize=length;

    status=GpuBind(&a->Hardware,registers,length);

    if(NT_SUCCESS(status))status=GpuMultimediaPower(&a->Hardware,GPU_MULTIMEDIA_DISPLAY,TRUE);

    if(NT_SUCCESS(status))status=GpuStart(&a->Hardware);

    if(NT_SUCCESS(status))status=A830MemoryStart(a);
    if(NT_SUCCESS(status)) {
        status=QcomGpuScanoutStart(a);
        if(NT_SUCCESS(status))A830DpuInitialize(a);
    }
    if(NT_SUCCESS(status))status=StartWorker(a);

    if(NT_SUCCESS(status))A830BridgeAttach(a);
    if(!NT_SUCCESS(status))A830AdapterStop(a);

    return status;
}
static NTSTATUS Remove(PVOID context){
    A830_ADAPTER *a=context;
    if(a->Thread)StopWorker(a,FALSE);
    else if(a->Hardware.Tsens || a->Hardware.ThermalEvents)GpuDetachThermal(&a->Hardware);
    if(a->AodBatteryRegistration)ExUnregisterCallback(a->AodBatteryRegistration);
    if(a->AodBatteryChannel)ObDereferenceObject(a->AodBatteryChannel);
    if(a->AodEnergyRegistration)PoUnregisterPowerSettingCallback(a->AodEnergyRegistration);
    KeRemoveQueueDpc(&a->DisplayWake);KeFlushQueuedDpcs();
    A830BridgeRemove();
    IoFreeWorkItem(a->BrightnessWork);
    if(a->AodFont)ExFreePoolWithTag(a->AodFont,GPU_TAG);
    ExFreePoolWithTag(a,GPU_TAG);return STATUS_SUCCESS;
}
static BOOLEAN Interrupt(PVOID context,ULONG message) {
    UNREFERENCED_PARAMETER(message);A830_ADAPTER *a=context;
    BOOLEAN awake=ReadAcquire8(&a->Hardware.GxAwake);
    if(!awake && A830DpuInterrupt(a))return TRUE;
    BOOLEAN handled=GpuInterrupt(&a->Hardware,0);
    if(awake && !handled && A830DpuInterrupt(a))return TRUE;
    if(!handled) {
        for(ULONG i=1;i<4+RTL_NUMBER_OF(a->Hardware.Vm);i++)if(GpuInterrupt(&a->Hardware,i))handled=TRUE;
    }
    if(handled && a->Hardware.Fault && !A830CompareFailure(a,(LONG)a->Hardware.Fault,0)) {
        KeMemoryBarrier();
        if(a->IrqRead!=a->IrqWrite) {
            ULONG slot=a->IrqRead%RTL_NUMBER_OF(a->IrqRecords);
            InterlockedExchange64(&a->FaultFence,((LONG64)a->IrqRecords[slot].Node<<32)|a->IrqRecords[slot].Fence);
        }
    }
    if(handled && !A830InterruptComplete(a) &&
       (a->Hardware.Fault || ReadNoFence(&a->Hardware.DpcSignals) ||
        ReadNoFence(&a->Hardware.Waiters) || GpuDirectWaiterArmed(&a->Hardware) ||
        (a->GpuScanout && !a->Dpu)))
        a->Dxgk.DxgkCbQueueDpc(a->Dxgk.DeviceHandle);
    return handled;
}
static VOID Dpc(PVOID context) {
    A830_ADAPTER *a=context;GpuDpc(&a->Hardware);
    A830DrainCompletionNotifications(a,FALSE);
    LONG failed=ReadAcquire(&a->Failed);
    if(failed) {
        KIRQL old;KeAcquireSpinLock(&a->ContextLock,&old);
        for(PLIST_ENTRY e=a->Contexts.Flink;e!=&a->Contexts;e=e->Flink) {
            A830_CONTEXT *c=CONTAINING_RECORD(e,A830_CONTEXT,Entry);
            A830_COMPLETION *page=(PVOID)c->CompletionBuffer.Cpu;
            if(!InterlockedCompareExchange((volatile LONG *)&page->Status,failed,0))
                InterlockedIncrement((volatile LONG *)&page->Generation);
            if(c->Completion)KeSetEvent(c->Completion,IO_NO_INCREMENT,FALSE);
        }
        KeReleaseSpinLock(&a->ContextLock,old);
    }
    A830SchedulerDpc(a);
    if(InterlockedExchange(&a->SchedulerDpcPending,0))a->Dxgk.DxgkCbNotifyDpc(a->Dxgk.DeviceHandle);
}
static NTSTATUS Dispatch(PVOID context,ULONG source,PVIDEO_REQUEST_PACKET packet) {
    UNREFERENCED_PARAMETER(context);UNREFERENCED_PARAMETER(source);packet->StatusBlock->Status=1;return STATUS_NOT_SUPPORTED;
}
static NTSTATUS Children(PVOID context,PDXGK_CHILD_DESCRIPTOR descriptors,ULONG bytes) {
    UNREFERENCED_PARAMETER(context);
    if(bytes<2*sizeof(*descriptors))return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(descriptors,bytes);descriptors[0].ChildDeviceType=TypeVideoOutput;
    descriptors[0].ChildCapabilities.HpdAwareness=HpdAwarenessAlwaysConnected;
    descriptors[0].ChildCapabilities.Type.VideoOutput.InterfaceTechnology=D3DKMDT_VOT_INTERNAL;
    return STATUS_SUCCESS;
}
static NTSTATUS ChildStatus(PVOID context,PDXGK_CHILD_STATUS status,BOOLEAN nonDestructive) {
    UNREFERENCED_PARAMETER(context);UNREFERENCED_PARAMETER(nonDestructive);
    if(status->ChildUid)return STATUS_INVALID_PARAMETER;
    if(status->Type!=StatusConnection)return STATUS_NOT_SUPPORTED;
    status->HotPlug.Connected=TRUE;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY MonitorLink(HANDLE adapter,DXGKARG_UPDATEMONITORLINKINFO *p) {
    if(p->VideoPresentTargetId)return STATUS_INVALID_PARAMETER;
    p->MonitorLinkInfo.Capabilities.Value=0;p->MonitorLinkInfo.DitheringSupport.Value=0;
    if(A830DpuEnabled(adapter)) {
        p->MonitorLinkInfo.Capabilities.WideColorSpace=p->MonitorLinkInfo.Capabilities.HighColorSpace=1;
        p->MonitorLinkInfo.Capabilities.DynamicColorSpace=1;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS Descriptor(PVOID context,ULONG child,PDXGK_DEVICE_DESCRIPTOR descriptor) {
    if(child || !descriptor || !descriptor->DescriptorBuffer)return STATUS_INVALID_PARAMETER;
    UCHAR edid[256];ULONG size=A830Edid(context,edid);
    if(descriptor->DescriptorOffset>=size)return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    ULONG bytes=min(descriptor->DescriptorLength,size-descriptor->DescriptorOffset);
    RtlCopyMemory(descriptor->DescriptorBuffer,edid+descriptor->DescriptorOffset,bytes);return STATUS_SUCCESS;
}
static NTSTATUS Power(PVOID context,ULONG uid,DEVICE_POWER_STATE state,POWER_ACTION action) {
    UNREFERENCED_PARAMETER(action);
    if(state<PowerDeviceD0 || state>PowerDeviceD3)return STATUS_INVALID_PARAMETER;
    return A830DisplayPower(context,uid,state==PowerDeviceD0);
}
static VOID FeatureReference(PVOID context){UNREFERENCED_PARAMETER(context);}
static NTSTATUS APIENTRY QueryFeatureSupport(HANDLE adapter,DXGKARG_QUERYFEATURESUPPORT *p) {
    UNREFERENCED_PARAMETER(adapter);
    if(!p)return STATUS_INVALID_PARAMETER;
    p->MinSupportedVersion=0;p->MaxSupportedVersion=0;
    p->SupportedByDriver=FALSE;p->SupportedOnCurrentConfig=FALSE;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY QueryFeatureInterface(HANDLE adapter,DXGKARG_QUERYFEATUREINTERFACE *p) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(p);
    return STATUS_NOT_SUPPORTED;
}
static NTSTATUS APIENTRY Collect(HANDLE adapter,const DXGKARG_COLLECTDBGINFO *p) {
    UNREFERENCED_PARAMETER(adapter);
    return p?STATUS_UNSUCCESSFUL:STATUS_INVALID_PARAMETER;
}
static NTSTATUS APIENTRY NotifyContextPriority(HANDLE adapter,const DXGKARG_NOTIFYCONTEXTPRIORITYCHANGE *p) {
    if(!p || !p->hContext)return STATUS_INVALID_PARAMETER;
    return ((A830_CONTEXT *)p->hContext)->Adapter==adapter?STATUS_SUCCESS:STATUS_INVALID_HANDLE;
}
static NTSTATUS APIENTRY StopCapture(HANDLE adapter,const DXGKARG_STOPCAPTURE *p) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(p);return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY StablePower(HANDLE adapter,const DXGKARG_SETSTABLEPOWERSTATE *p) {
    GPU *g=&((A830_ADAPTER *)adapter)->Hardware;
    if(!g->Online || g->Fault)return STATUS_DEVICE_NOT_READY;
    InterlockedExchange(&g->StablePower,!!p->Enabled);
    GpuWakeGovernor(g);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Calibrate(HANDLE adapter,UINT32 node,UINT32 engine,DXGKARG_CALIBRATEGPUCLOCK *p) {
    A830_ADAPTER *a=adapter;if(node || engine)return STATUS_INVALID_PARAMETER;
    ULONGLONG counter;LARGE_INTEGER before=KeQueryPerformanceCounter(NULL);
    NTSTATUS status=a->BridgeAttached?A830BridgeTimestamp(&counter):GpuTimestamp(&a->Hardware,&counter);
    if(!NT_SUCCESS(status))return status;
    LARGE_INTEGER after=KeQueryPerformanceCounter(NULL);RtlZeroMemory(p,sizeof(*p));
    p->GpuFrequency=19200000;p->GpuClockCounter=counter;
    p->CpuClockCounter=(ULONGLONG)before.QuadPart+((ULONGLONG)(after.QuadPart-before.QuadPart)/2);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Present(HANDLE context,DXGKARG_PRESENT *p) {
    return A830Present(context,p);
}
static NTSTATUS APIENTRY ControlInterrupt(HANDLE adapter,DXGK_INTERRUPT_TYPE type,BOOLEAN enabled) {
    A830_ADAPTER *a=adapter;
    if(type==DXGK_INTERRUPT_CRTC_VSYNC || type==DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY ||
       type==DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2) {
        LONG bit=1L<<type;
        LONG mask=enabled?(InterlockedOr(&a->VsyncMask,bit)|bit):(InterlockedAnd(&a->VsyncMask,~bit)&~bit);
        if(mask) {
            DXGK_INTERRUPT_TYPE notification=(mask&(1L<<DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2))?
                DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2:(mask&(1L<<DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY))?
                DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY:DXGK_INTERRUPT_CRTC_VSYNC;
            InterlockedExchange(&a->VsyncNotificationType,notification);
        }
        BOOLEAN active=mask!=0;
        InterlockedExchange(&a->VsyncEnabled,active);A830DpuEnableVsync(a,active);A830WakeDisplay(a);
        return STATUS_SUCCESS;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY ControlInterrupt2(HANDLE adapter,const DXGKARG_CONTROLINTERRUPT2 p) {
    return ControlInterrupt(adapter,p.InterruptType,p.InterruptState==DXGK_INTERRUPT_ENABLE);
}
static NTSTATUS APIENTRY Cancel(HANDLE adapter,const DXGKARG_CANCELCOMMAND *p) {
    UNREFERENCED_PARAMETER(adapter);
    if(p->DmaBufferPrivateDataSize>=sizeof(A830_DMA)) {
        A830_DMA *dma=p->pDmaBufferPrivateData;
        A830CancelRendered(adapter,dma);
    }
    return STATUS_SUCCESS;
}
static VOID ResetDevice(PVOID context) {
    A830_ADAPTER *a=context;A830SetFailure(a,STATUS_DEVICE_HARDWARE_ERROR);
    A830DpuRestoreRegisters(a);
    if(a->Hardware.Powered && a->Hardware.Stage>=6 &&
       (!a->Hardware.Ifpc || (!Gr(&a->Hardware,REG_A6XX_GMU_AO_AHB_FENCE_CTRL) && !(Gr(&a->Hardware,REG_A8XX_GMU_PWR_CLK_STATUS)&3)))) {
        Gw(&a->Hardware,REG_A8XX_CP_SQE_CNTL,3);Gw(&a->Hardware,REG_A8XX_RBBM_INT_0_MASK,0);
    }
}
static NTSTATUS Interface(PVOID context,PQUERY_INTERFACE query) {
    static const GUID featureGuid={0x94bb3993,0xc6c3,0x4da7,{0x89,0x49,0xa1,0x13,0x82,0x32,0xe7,0x59}};
    if(query && query->InterfaceType && RtlEqualMemory(query->InterfaceType,&featureGuid,sizeof(featureGuid))) {
        if(query->Version!=DXGK_FEATURE_INTERFACE_VERSION_1)return STATUS_NOT_SUPPORTED;
        if(query->Size<sizeof(DXGKDDI_FEATURE_INTERFACE) || !query->Interface)return STATUS_INVALID_PARAMETER;
        DXGKDDI_FEATURE_INTERFACE value={sizeof(value),DXGK_FEATURE_INTERFACE_VERSION_1,context,
            FeatureReference,FeatureReference,QueryFeatureSupport,QueryFeatureInterface};
        *(DXGKDDI_FEATURE_INTERFACE *)query->Interface=value;
        return STATUS_SUCCESS;
    }
    return A830BrightnessInterface(context,query);
}
static NTSTATUS APIENTRY CreateDevice(HANDLE adapter,DXGKARG_CREATEDEVICE *p) {
    A830_DEVICE *d=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*d),GPU_TAG);if(!d)return STATUS_INSUFFICIENT_RESOURCES;
    d->Adapter=adapter;d->Process=p->hKmdProcess;p->hDevice=d;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY CreateProcess(HANDLE adapter,DXGKARG_CREATEPROCESS *p) {
    A830_ADAPTER *a=adapter;
    if(p->Flags.VirtualMachineProcess || p->Flags.VirtualMachineWorkerProcess)return STATUS_NOT_SUPPORTED;
    A830_PROCESS *process=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*process),GPU_TAG);if(!process)return STATUS_INSUFFICIENT_RESOURCES;
    process->Owner=PsGetCurrentProcess();ObReferenceObject(process->Owner);KeInitializeMutex(&process->Lock,0);
    process->System=p->Flags.SystemProcess!=0;
    if(!process->System && a->Dxgk.DxgkCbReserveGpuVirtualAddressRange) {
        process->Reserved=TRUE;
        for(ULONG i=0;i<2 && process->Reserved;i++) {
            DXGKARGCB_RESERVEGPUVIRTUALADDRESSRANGE range={0};range.hDxgkProcess=p->hDxgkProcess;
            range.BaseAddress=i?A830_SHARED_BASE:0x40000000;
            range.SizeInBytes=i?GPU_VA_END-range.BaseAddress:GPU_CLIENT_VA_BASE-range.BaseAddress;range.Alignment=0x200000;
            NTSTATUS status=a->Dxgk.DxgkCbReserveGpuVirtualAddressRange(a->Dxgk.DeviceHandle,&range);
            process->Reserved=NT_SUCCESS(status) && range.StartVirtualAddress==range.BaseAddress;
        }
    }
    p->hKmdProcess=process;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY DestroyProcess(HANDLE adapter,HANDLE handle) {
    UNREFERENCED_PARAMETER(adapter);A830_PROCESS *process=handle;
    ObDereferenceObject(process->Owner);ExFreePoolWithTag(process,GPU_TAG);return STATUS_SUCCESS;
}
static SIZE_T APIENTRY RootSize(HANDLE adapter,DXGKARG_GETROOTPAGETABLESIZE *p) {
    UNREFERENCED_PARAMETER(adapter);if(p->PhysicalAdapterIndex || p->NumberOfPte>512)return 0;
    p->NumberOfPte=512;return PAGE_SIZE;
}
static VOID APIENTRY SetRoot(HANDLE adapter,const DXGKARG_SETROOTPAGETABLE *p) {
    A830_ADAPTER *a=adapter;A830_CONTEXT *c=p->hContext;NTSTATUS status=STATUS_INVALID_PARAMETER;ULONGLONG physical;
    if(!c || c->Adapter!=a){status=STATUS_INVALID_HANDLE;goto fail;}
    if(p->NumEntries!=512){status=STATUS_INVALID_BUFFER_SIZE;goto fail;}
    status=A830PhysicalAddress(a,p->Address.SegmentId,p->Address.SegmentOffset,&physical);
    if(!NT_SUCCESS(status))goto fail;
    if(!physical || (physical&4095) || physical>>44){status=STATUS_INVALID_ADDRESS;goto fail;}
    if(c->System){InterlockedExchange64((volatile LONG64 *)&c->PagingRoot,physical);return;}
    if(!c->Virtual || !c->AddressSpace){status=STATUS_INVALID_DEVICE_STATE;goto fail;}
    A830_PROCESS *process=c->AddressSpace;
    KeWaitForSingleObject(&process->Lock,Executive,KernelMode,FALSE,NULL);
    status=A830SyncKernelMappings(a,process,physical,TRUE);if(NT_SUCCESS(status))process->Root=physical;
    KeReleaseMutex(&process->Lock,FALSE);
    if(NT_SUCCESS(status))return;
fail:
    A830SetFailure(a,status);KeSetEvent(&a->Wake,0,FALSE);
}
static NTSTATUS APIENTRY DestroyDevice(HANDLE device){ExFreePoolWithTag(device,GPU_TAG);return STATUS_SUCCESS;}
static NTSTATUS APIENTRY CreateContext(HANDLE device,DXGKARG_CREATECONTEXT *p) {

    A830_DEVICE *d=device;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineAffinity>1 ||
        (p->NodeOrdinal==1 && !p->Flags.VirtualAddressing) ||
        (p->Flags.VirtualAddressing && !p->Flags.SystemContext && (!d->Process || !d->Process->Reserved || p->PrivateDriverDataSize!=sizeof(A830_CONTEXT_DATA))))return STATUS_NOT_SUPPORTED;
    A830_CONTEXT *c=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*c),GPU_TAG);if(!c)return STATUS_INSUFFICIENT_RESOURCES;
    c->Adapter=d->Adapter;c->Process=PsGetCurrentProcess();c->AddressSpace=d->Process;c->Virtual=p->Flags.VirtualAddressing!=0;c->System=p->Flags.SystemContext!=0;c->Node=p->NodeOrdinal;
    ObReferenceObject(c->Process);ExInitializeRundownProtection(&c->Jobs);KeInitializeSpinLock(&c->TokenLock);InitializeListHead(&c->Rendered);
    if(p->PrivateDriverDataSize) {
        if(p->PrivateDriverDataSize!=sizeof(A830_CONTEXT_DATA) || !p->pPrivateDriverData) {

            ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return STATUS_INVALID_PARAMETER;
        }
        A830_CONTEXT_DATA data;
        __try {RtlCopyMemory(&data,p->pPrivateDriverData,sizeof(data));}
        __except(EXCEPTION_EXECUTE_HANDLER){ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return GetExceptionCode();}
        if(data.Version!=A830_ABI_VERSION || data.Reserved || !data.CompletionEvent){ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return STATUS_INVALID_PARAMETER;}
        NTSTATUS status=ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)data.CompletionEvent,EVENT_MODIFY_STATE,*ExEventObjectType,
            UserMode,(PVOID *)&c->Completion,NULL);
        if(!NT_SUCCESS(status)){ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return status;}
        status=A830ContextStart(c,&data);
        if(!NT_SUCCESS(status)){ObDereferenceObject(c->Completion);ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return status;}
        __try {RtlCopyMemory(p->pPrivateDriverData,&data,sizeof(data));}
        __except(EXCEPTION_EXECUTE_HANDLER){A830ContextStop(c);ObDereferenceObject(c->Completion);ObDereferenceObject(c->Process);ExFreePoolWithTag(c,GPU_TAG);return GetExceptionCode();}

    }
    p->hContext=c;RtlZeroMemory(&p->ContextInfo,sizeof(p->ContextInfo));
    p->ContextInfo.DmaBufferSize=A830_DMA_BYTES;p->ContextInfo.DmaBufferPrivateDataSize=sizeof(A830_PRESENT_DMA);
    p->ContextInfo.Caps.NoPatchingRequired=c->Virtual || c->System || (!c->Node && c->Completion);
    p->ContextInfo.AllocationListSize=128;p->ContextInfo.PatchLocationListSize=128;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY DestroyContext(HANDLE context){A830_CONTEXT *c=context;A830ContextStop(c);if(c->Completion)ObDereferenceObject(c->Completion);ObDereferenceObject(c->Process);ExFreePoolWithTag(context,GPU_TAG);return STATUS_SUCCESS;}
static NTSTATUS APIENTRY Open(HANDLE device,const DXGKARG_OPENALLOCATION *p) {
    A830_DEVICE *d=device;

    for(ULONG i=0;i<p->NumAllocations;i++) {
        DXGKARGCB_GETHANDLEDATA data={0};data.hObject=p->pOpenAllocation[i].hAllocation;data.Type=DXGK_HANDLE_ALLOCATION;
        PVOID allocation=NULL;
        if(d->Adapter->Dxgk.DxgkCbAcquireHandleData && d->Adapter->Dxgk.DxgkCbReleaseHandleData) {
            DXGKARG_RELEASE_HANDLE release=NULL;
            allocation=d->Adapter->Dxgk.DxgkCbAcquireHandleData(&data,&release);
            if(release){DXGKARGCB_RELEASEHANDLEDATA args={release,DXGK_HANDLE_ALLOCATION};d->Adapter->Dxgk.DxgkCbReleaseHandleData(args);}
        } else allocation=d->Adapter->Dxgk.DxgkCbGetHandleData(&data);
        if(!allocation)return STATUS_INVALID_HANDLE;
        p->pOpenAllocation[i].hDeviceSpecificAllocation=allocation;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Close(HANDLE device,const DXGKARG_CLOSEALLOCATION *p) {
    UNREFERENCED_PARAMETER(device);UNREFERENCED_PARAMETER(p);return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Describe(HANDLE adapter,DXGKARG_DESCRIBEALLOCATION *p) {
    A830_ALLOCATION *a=p->hAllocation;
    p->Width=a->Resource.Width;p->Height=a->Resource.Height;p->Format=a->Resource.Format;
    p->MultisampleMethod.NumSamples=1;p->MultisampleMethod.NumQualityLevels=1;
    p->RefreshRate=a->RefreshRate;
    if(!p->RefreshRate.Numerator || !p->RefreshRate.Denominator)
        p->RefreshRate=(a->Resource.Flags&A830_RESOURCE_PRIMARY)?A830Signal(adapter).VSyncFreq:(D3DDDI_RATIONAL){0};
    if(!p->Flags.CheckDisplayMode)
        p->Rotation=a->Resource.Rotation?(D3DDDI_ROTATION)a->Resource.Rotation:D3DDDI_ROTATION_IDENTITY;
    p->PrivateDriverFormatAttribute=0;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Fence(HANDLE adapter,DXGKARG_QUERYCURRENTFENCE *p) {
    A830_ADAPTER *a=adapter;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    p->CurrentFence=a->Completed[p->NodeOrdinal];return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Preempt(HANDLE adapter,const DXGKARG_PREEMPTCOMMAND *p) {
    A830_ADAPTER *a=adapter;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    a->Preemption[p->NodeOrdinal]=p->PreemptionFenceId;InterlockedOr(&a->PreemptPending,1L<<p->NodeOrdinal);KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Metadata(HANDLE adapter,UINT node,DXGKARG_GETNODEMETADATA *p) {
    UNREFERENCED_PARAMETER(adapter);if(node>=A830_NODE_COUNT)return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(p,sizeof(*p));p->EngineType=DXGK_ENGINE_TYPE_3D;
    p->GpuMmuSupported=node==1;
    return RtlStringCchCopyW(p->FriendlyName,RTL_NUMBER_OF(p->FriendlyName),L"Qualcomm Adreno 830");
}
static NTSTATUS ResetToFence(A830_ADAPTER *a,ULONG aborted[A830_NODE_COUNT]) {
    ULONG boundary[A830_NODE_COUNT];A830FreezeFences(a,boundary);StopWorker(a,TRUE);
    NTSTATUS status;
    if(a->BridgeAttached)status=A830BridgeReset();
    else {GpuStop(&a->Hardware);status=GpuStart(&a->Hardware);}
    if(NT_SUCCESS(status))status=A830Map(a,&a->Memory.Segment,A830_SEGMENT_ADDRESS);
    if(NT_SUCCESS(status))status=A830Map(a,&a->Memory.Commands,A830_COMMAND_ADDRESS);
    if(NT_SUCCESS(status))status=A830SharedRestore(a);
    if(NT_SUCCESS(status))status=QcomGpuScanoutAfterReset(a);
    if(NT_SUCCESS(status)) {
        for(ULONG node=0;node<A830_NODE_COUNT;node++)a->Completed[node]=aborted[node]=boundary[node];
    }
    A830SetFailure(a,NT_SUCCESS(status)?0:status);InterlockedExchange(&a->PreemptPending,0);
    return status;
}
static NTSTATUS APIENTRY Reset(HANDLE adapter) {
    ULONG aborted[A830_NODE_COUNT]={0};return ResetToFence(adapter,aborted);
}
static NTSTATUS APIENTRY Restart(HANDLE adapter) {
    A830_ADAPTER *a=adapter;if(a->Failed)return (NTSTATUS)a->Failed;
    BOOLEAN result=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,A830DpuRestart,a,0,&result);
    return NT_SUCCESS(status)?StartWorker(a):status;
}
static NTSTATUS APIENTRY EngineGroup(HANDLE adapter,DXGKARG_QUERYDEPENDENTENGINEGROUP *p) {
    UNREFERENCED_PARAMETER(adapter);if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    p->DependentNodeOrdinalMask=(1u<<A830_NODE_COUNT)-1;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY EngineStatus(HANDLE adapter,DXGKARG_QUERYENGINESTATUS *p) {
    A830_ADAPTER *a=adapter;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    p->EngineStatus.Value=0;p->EngineStatus.Responsive=!a->Failed;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY ResetEngine(HANDLE adapter,DXGKARG_RESETENGINE *p) {
    A830_ADAPTER *a=adapter;if(p->NodeOrdinal>=A830_NODE_COUNT || p->EngineOrdinal)return STATUS_INVALID_PARAMETER;
    ULONG aborted[A830_NODE_COUNT]={0};NTSTATUS status=ResetToFence(a,aborted);
    if(NT_SUCCESS(status))p->LastAbortedFenceId=aborted[p->NodeOrdinal];
    return NT_SUCCESS(status)?Restart(a):status;
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING path) {

    DRIVER_INITIALIZATION_DATA d={0};d.Version=DXGKDDI_INTERFACE_VERSION;
    d.DxgkDdiAddDevice=Add;d.DxgkDdiStartDevice=Start;d.DxgkDdiStopDevice=A830AdapterStop;d.DxgkDdiRemoveDevice=Remove;
    d.DxgkDdiInterruptRoutine=Interrupt;d.DxgkDdiDpcRoutine=Dpc;d.DxgkDdiDispatchIoRequest=Dispatch;
    d.DxgkDdiQueryChildRelations=Children;d.DxgkDdiQueryChildStatus=ChildStatus;d.DxgkDdiQueryDeviceDescriptor=Descriptor;
    d.DxgkDdiUpdateMonitorLinkInfo=MonitorLink;
    d.DxgkDdiSetPowerState=Power;d.DxgkDdiResetDevice=ResetDevice;d.DxgkDdiUnload=A830BridgeDestroy;d.DxgkDdiQueryInterface=Interface;
    d.DxgkDdiCollectDbgInfo=Collect;
    d.DxgkDdiNotifyContextPriorityChange=NotifyContextPriority;
    d.DxgkDdiStopCapture=StopCapture;d.DxgkDdiSetStablePowerState=StablePower;
    d.DxgkDdiCalibrateGpuClock=Calibrate;
    d.DxgkDdiPresent=Present;d.DxgkDdiControlInterrupt=ControlInterrupt;d.DxgkDdiCancelCommand=Cancel;
    d.DxgkDdiControlInterrupt2=ControlInterrupt2;
    d.DxgkDdiQueryAdapterInfo=A830Query;d.DxgkDdiCreateDevice=CreateDevice;d.DxgkDdiDestroyDevice=DestroyDevice;
    d.DxgkDdiCreateAllocation=A830CreateAllocation;d.DxgkDdiDestroyAllocation=A830DestroyAllocation;
    d.DxgkDdiOpenAllocation=Open;d.DxgkDdiCloseAllocation=Close;d.DxgkDdiDescribeAllocation=Describe;
    d.DxgkDdiGetStandardAllocationDriverData=A830StandardAllocation;
    d.DxgkDdiCreateContext=CreateContext;d.DxgkDdiDestroyContext=DestroyContext;
    d.DxgkDdiCreateProcess=CreateProcess;d.DxgkDdiDestroyProcess=DestroyProcess;
    d.DxgkDdiGetRootPageTableSize=RootSize;d.DxgkDdiSetRootPageTable=SetRoot;
    d.DxgkDdiSubmitCommandVirtual=A830SubmitVirtual;
    d.DxgkDdiRender=A830Render;d.DxgkDdiRenderKm=A830Render;d.DxgkDdiPatch=A830Patch;d.DxgkDdiSubmitCommand=A830Submit;
    d.DxgkDdiEscape=A830Escape;
    d.DxgkDdiBuildPagingBuffer=A830Paging;d.DxgkDdiPreemptCommand=Preempt;d.DxgkDdiQueryCurrentFence=Fence;
    d.DxgkDdiGetNodeMetadata=Metadata;d.DxgkDdiResetFromTimeout=Reset;d.DxgkDdiRestartFromTimeout=Restart;
    d.DxgkDdiQueryDependentEngineGroup=EngineGroup;d.DxgkDdiQueryEngineStatus=EngineStatus;d.DxgkDdiResetEngine=ResetEngine;
    A830DisplayDdi(&d);

    NTSTATUS status=DxgkInitialize(object,path,&d);
    if(NT_SUCCESS(status))status=A830BridgeInitialize(object);
    return status;
}
