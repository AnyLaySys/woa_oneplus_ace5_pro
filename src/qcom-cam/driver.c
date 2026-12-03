#include <ntifs.h>
#include "cam.h"
#include "isp-noc.h"
#include "raw-noc.h"
#include "smmu-route-check.h"
#include "isp-context-read.h"
#include "tbu-boot.h"
#include "dma-idle.h"
#include "isp-registers.h"
#include "../platform/lock.h"
#include "jpeg-dma-read.h"
#include "isp-pair.h"
#include "isp-bus.h"
#include "isp-assist-copy.h"
#include <acpiioct.h>
#include "trace-regs.h"
#include "csid-commit.h"
#include "dma-address.h"
#include "video/nv12.h"

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD AddDevice;
static EVT_WDF_DEVICE_PREPARE_HARDWARE Prepare;
static EVT_WDF_DEVICE_RELEASE_HARDWARE Release;
static EVT_WDF_DEVICE_D0_ENTRY Start;
static EVT_WDF_DEVICE_D0_EXIT Stop;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL Control;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP Cleanup;
static EVT_WDF_FILE_CLEANUP FileCleanup;

static const ULONG Bases[]={0x00100000,0x0ade0000,0x01760000,0x0ac7b000,0x0adb3000,0x0ad27000,0x0ac86000,0x0ac04000,0x0ad90000,
    0x15000000,0x0f100000,0x0c400000,0x0c42d000,0x0c440000,0x0c500000,0x16520000,0x81c60000,0x0adcb000,0x0ac7f000,0x017d2000,0x017d1000,0x01780000,0x0bbf0000,0x0ac7c000,0x0adab000,0x0adaf000,0x0adb1000,0x0ac26000,0x0ac62000};
static const ULONG Sizes[]={0x100000,0x20000,0x6000,0x1000,0x2000,0x3000,0x10000,0x1000,0x9000,
    0x100000,0x100000,0x3000,0x4000,0x80000,0x400000,0x10000,0x20000,0x5000,0x1000,0x1000,0x1000,0x5b800,0x1f00,0x1000,0x2000,0x2000,0x2000,0x1000,0x7000};
C_ASSERT(RTL_NUMBER_OF(Bases)==CamRegionCount);

static VOID VideoWorker(PVOID context) {
    CAM_VIDEO_WORKER *w=context;CAM *c=w->Owner;
    GROUP_AFFINITY affinity={0},previous={0};affinity.Mask=(KAFFINITY)1<<(w->Index==0?7:w->Index==1?5:4);
    KeSetSystemGroupAffinityThread(&affinity,&previous);KeSetPriorityThread(KeGetCurrentThread(),15);
    for(;;) {
        KeWaitForSingleObject(&w->Ready,Executive,KernelMode,FALSE,NULL);if(c->VideoStopping)break;
        if(c->VideoCached)CamNv12RowsCachedGains(c->VideoSource,QCAM_FRAME_BYTES*2+256,c->VideoOutput,c->VideoColors,c->VideoWidth==1024?c->VideoLinearGains:NULL,w->Workspace,w->First,w->End,c->VideoDense,c->VideoColumns,c->VideoRows,c->Sensor==3,c->VideoWidth,c->VideoHeight,c->Info.Width/2);
        else CamNv12RowsGeometryGains(c->VideoSource,QCAM_FRAME_BYTES*2+256,c->VideoOutput,c->VideoColors,c->VideoWidth==1024?c->VideoLinearGains:NULL,w->Workspace,w->First,w->End,c->VideoBlocks,c->VideoRows,c->Sensor==3,c->VideoWidth,c->VideoHeight);
        KeSetEvent(&w->Done,IO_NO_INCREMENT,FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID VideoStop(CAM *c) {
    c->VideoStopping=TRUE;
    for(ULONG i=0;i<RTL_NUMBER_OF(c->VideoWorkers);i++)if(c->VideoWorkers[i].Thread)KeSetEvent(&c->VideoWorkers[i].Ready,IO_NO_INCREMENT,FALSE);
    for(ULONG i=0;i<RTL_NUMBER_OF(c->VideoWorkers);i++)if(c->VideoWorkers[i].Thread) {
        ZwWaitForSingleObject(c->VideoWorkers[i].Thread,FALSE,NULL);ZwClose(c->VideoWorkers[i].Thread);c->VideoWorkers[i].Thread=NULL;
    }
}

static VOID VideoMap(CAM *c) {
    if(!c->VideoWidth){c->VideoWidth=QCAM_VIDEO_WIDTH;c->VideoHeight=QCAM_VIDEO_HEIGHT;c->VideoBytes=QCAM_VIDEO_BYTES;}
    CamRawMapGeometry(c->VideoZoom?c->VideoZoom:QCAM_ZOOM_MIN,c->Info.Width,c->Info.Height,c->VideoWidth,c->VideoHeight,c->VideoBlocks,c->VideoRows);
    CamRawColumns(c->VideoBlocks,c->VideoWidth,c->VideoColumns);
    ULONG rows[2];CamRawMapGeometry(QCAM_ZOOM_MIN,c->Info.Width,2,c->Info.Width/2,1,c->VideoDense,rows);
    c->VideoCached=c->VideoWidth>=c->Info.Width/2&&c->VideoWidth*c->VideoHeight>=c->Info.Width*c->Info.Height/4;
}

static NTSTATUS VideoFormat(CAM *c,const QCAM_VIDEO_FORMAT_OPTIONS *o) {
    if(o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||!CamVideoDimensionsSupported(o->Width,o->Height))return STATUS_INVALID_PARAMETER;
    if(c->VideoWidth!=o->Width||c->VideoHeight!=o->Height) {
        c->VideoWidth=o->Width;c->VideoHeight=o->Height;c->VideoBytes=o->Width*o->Height*3/2;VideoMap(c);
    }
    return STATUS_SUCCESS;
}

static VOID VideoConvert(CAM *c,const UCHAR *raw,PUCHAR output) {
    ULONG desired=1,count=0;
    if(KeQueryActiveProcessorCountEx(0)>=8)for(ULONG i=0;i<desired;i++) {
        CAM_VIDEO_WORKER *w=c->VideoWorkers+i;
        if(!w->Thread) {
            w->Owner=c;w->Index=i;KeInitializeEvent(&w->Ready,SynchronizationEvent,FALSE);KeInitializeEvent(&w->Done,SynchronizationEvent,FALSE);c->VideoStopping=FALSE;
            OBJECT_ATTRIBUTES attributes;InitializeObjectAttributes(&attributes,NULL,OBJ_KERNEL_HANDLE,NULL,NULL);
            NTSTATUS status=PsCreateSystemThread(&w->Thread,SYNCHRONIZE,&attributes,NULL,NULL,VideoWorker,w);if(!NT_SUCCESS(status)){w->Thread=NULL;break;}
        }
        count++;
    }
    if(!c->VideoGains[0])c->VideoGains[0]=c->VideoGains[1]=c->VideoGains[2]=256;
    ULONG gains[3];RtlCopyMemory(gains,c->VideoGains,sizeof(gains));CamWhiteBalanceBayer(raw,QCAM_FRAME_BYTES*2+256,c->Info.Width,c->Info.Height,c->Sensor==3,gains);
    for(ULONG i=0;i<3;i++)c->VideoGains[i]=(c->VideoGains[i]*3+gains[i]+2)/4;
    for(ULONG i=0;i<3;i++) {
        ULONG gain=c->VideoGains[c->Sensor==3&&i!=1?2-i:i];c->VideoLinearGains[i]=gain;
        for(ULONG value=0;value<1024;value++)c->VideoColors[i][value]=(UCHAR)CamColor(value<=64?value:64+((value-64)*gain+128)/256);
    }
    c->VideoSource=raw;c->VideoOutput=output;
    for(ULONG i=0;i<count;i++) {
        CAM_VIDEO_WORKER *w=c->VideoWorkers+i;w->First=(c->VideoHeight*(i+1)/(count+1))&~1u;w->End=(c->VideoHeight*(i+2)/(count+1))&~1u;
        KeSetEvent(&w->Ready,IO_NO_INCREMENT,FALSE);
    }
    if(c->VideoCached)CamNv12RowsCachedGains(raw,QCAM_FRAME_BYTES*2+256,output,c->VideoColors,c->VideoWidth==1024?c->VideoLinearGains:NULL,c->VideoWorkspace,0,(c->VideoHeight/(count+1))&~1u,c->VideoDense,c->VideoColumns,c->VideoRows,c->Sensor==3,c->VideoWidth,c->VideoHeight,c->Info.Width/2);
    else CamNv12RowsGeometryGains(raw,QCAM_FRAME_BYTES*2+256,output,c->VideoColors,c->VideoWidth==1024?c->VideoLinearGains:NULL,c->VideoWorkspace,0,(c->VideoHeight/(count+1))&~1u,c->VideoBlocks,c->VideoRows,c->Sensor==3,c->VideoWidth,c->VideoHeight);
    for(ULONG i=0;i<count;i++)KeWaitForSingleObject(&c->VideoWorkers[i].Done,Executive,KernelMode,FALSE,NULL);
    c->VideoSource=NULL;c->VideoOutput=NULL;
}

static BOOLEAN Dedicated(ULONG region) {return region>=CamCc&&region<=CamNoc;}

static VOID FirmwareStatus(CAM *c) {
    ACPI_EVAL_INPUT_BUFFER input={0};
    union { ULONGLONG Alignment; UCHAR Bytes[256]; } output={0};
    input.Signature=ACPI_EVAL_INPUT_BUFFER_SIGNATURE;RtlCopyMemory(input.MethodName,"QSST",4);
    WDF_MEMORY_DESCRIPTOR in,out;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in,&input,sizeof(input));WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out,output.Bytes,sizeof(output.Bytes));
    WDF_REQUEST_SEND_OPTIONS options;
    WDF_REQUEST_SEND_OPTIONS_INIT(&options,WDF_REQUEST_SEND_OPTION_TIMEOUT);WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&options,WDF_REL_TIMEOUT_IN_SEC(2));
    ULONG_PTR bytes=0;c->Trace.FirmwareQos=MAXULONG;
    NTSTATUS status=WdfIoTargetSendIoctlSynchronously(WdfDeviceGetIoTarget(c->Device),NULL,IOCTL_ACPI_EVAL_METHOD,&in,&out,&options,&bytes);
    ACPI_EVAL_OUTPUT_BUFFER *result=(ACPI_EVAL_OUTPUT_BUFFER *)output.Bytes;
    if(NT_SUCCESS(status)&&bytes>=sizeof(*result)&&result->Signature==ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE&&result->Count==1&&
       result->Argument[0].Type==ACPI_METHOD_ARGUMENT_INTEGER)c->Trace.FirmwareQos=result->Argument[0].Argument;
}

static NTSTATUS Prepare(WDFDEVICE device,WDFCMRESLIST raw,WDFCMRESLIST resources) {
    UNREFERENCED_PARAMETER(raw);CAM *c=CamContext(device);ULONG count=0;
    for(ULONG i=0;i<WdfCmResourceListGetCount(resources);i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(resources,i);
        if(r->Type!=CmResourceTypeMemory)continue;
        ULONG n;
        for(n=0;n<CamRegionCount;n++)if(Dedicated(n)&&r->u.Memory.Start.QuadPart==Bases[n]&&r->u.Memory.Length==Sizes[n])break;
        if(n==CamRegionCount||c->Base[n])return STATUS_DEVICE_CONFIGURATION_ERROR;
        c->Base[n]=MmMapIoSpaceEx(r->u.Memory.Start,Sizes[n],PAGE_READWRITE|PAGE_NOCACHE);
        if(!c->Base[n])return STATUS_INSUFFICIENT_RESOURCES;
        count++;
    }
    if(count!=CamNoc-CamCc+1)return STATUS_DEVICE_CONFIGURATION_ERROR;
    for(ULONG n=0;n<CamRegionCount;n++)if(!Dedicated(n)) {
        PHYSICAL_ADDRESS address;address.QuadPart=Bases[n];
        c->Base[n]=MmMapIoSpaceEx(address,Sizes[n],(n==CamDb||n==CamRpmh||n==CamSmmu?PAGE_READONLY:PAGE_READWRITE)|PAGE_NOCACHE);
        if(!c->Base[n])return STATUS_INSUFFICIENT_RESOURCES;
    }

    const ULONG selectedRegions[]={CamCsid,CamTfe,CamCdm};
    const ULONG selectedBases[]={0x0ad2d000,0x0aca6000,0x0ac81000};
    for(ULONG i=0;i<RTL_NUMBER_OF(selectedRegions);i++) {
        ULONG region=selectedRegions[i];
        MmUnmapIoSpace(c->Base[region],Sizes[region]);c->Base[region]=NULL;
        PHYSICAL_ADDRESS selected;selected.QuadPart=selectedBases[i];
        c->Base[region]=MmMapIoSpaceEx(selected,Sizes[region],PAGE_READWRITE|PAGE_NOCACHE);
        if(!c->Base[region])return STATUS_INSUFFICIENT_RESOURCES;
    }
    FirmwareStatus(c);
    return STATUS_SUCCESS;
}

static NTSTATUS Release(WDFDEVICE device,WDFCMRESLIST resources) {
    UNREFERENCED_PARAMETER(resources);CAM *c=CamContext(device);
    InterlockedExchange(&c->Online,0);WdfWaitLockAcquire(c->Lock,NULL);
    VideoStop(c);
    NTSTATUS status=CamCaptureStop(c);
    if(NT_SUCCESS(status))status=CamPowerOff(c);
    if(NT_SUCCESS(status))status=CamIspRouteStop(c);
    CamDmaFree(c);
    if(NT_SUCCESS(status)&&!c->DmaActive&&!c->CdmPending&&!c->ScmPending&&!c->CrmPending&&!c->TbuPending&&!c->JpegPending&&!c->JpegOwned&&!c->FrameContextOwned)
        for(ULONG i=0;i<CamRegionCount;i++)if(c->Base[i]){MmUnmapIoSpace(c->Base[i],Sizes[i]);c->Base[i]=NULL;}
    WdfWaitLockRelease(c->Lock);return status;
}

static NTSTATUS Start(WDFDEVICE device,WDF_POWER_DEVICE_STATE previous) {
    UNREFERENCED_PARAMETER(previous);CAM *c=CamContext(device);
    if(c->Faulted||c->DmaActive||c->CdmPending||c->TbuPending||c->FrameContextOwned)return STATUS_DEVICE_HARDWARE_ERROR;
    InterlockedExchange(&c->Online,1);return STATUS_SUCCESS;
}

static NTSTATUS Stop(WDFDEVICE device,WDF_POWER_DEVICE_STATE next) {
    UNREFERENCED_PARAMETER(next);CAM *c=CamContext(device);
    InterlockedExchange(&c->Online,0);WdfWaitLockAcquire(c->Lock,NULL);
    NTSTATUS status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);
    WdfWaitLockRelease(c->Lock);return status;
}

static VOID Cleanup(WDFOBJECT object) {
    CAM *c=CamContext(object);VideoStop(c);CamDmaFree(c);
    if(!c->DmaActive&&!c->CdmPending&&!c->TbuPending&&!c->JpegPending&&!c->JpegOwned&&!c->FrameContextOwned&&c->PowerState){ExFreePoolWithTag(c->PowerState,'pCcQ');c->PowerState=NULL;}
}

static VOID FileCleanup(WDFFILEOBJECT file) {
    CAM *c=CamContext(WdfFileObjectGetDevice(file));WdfWaitLockAcquire(c->Lock,NULL);
    if(c->FlashFile==file) {
        NTSTATUS status=CamFlashStop(c);c->Info.Status=status;
        if(!NT_SUCCESS(status))c->Faulted=TRUE;
    }
    if(c->StreamFile==file||c->IspStreamFile==file) {
        NTSTATUS status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);
        if(NT_SUCCESS(status))status=CamIspRouteStop(c);
        if(!NT_SUCCESS(status)&&c->IspRoute.domain)c->Faulted=TRUE;
        c->StreamFile=NULL;c->IspStreamFile=NULL;c->Info.Status=status;
    }
    WdfWaitLockRelease(c->Lock);
}

static VOID WakeFrame(PEX_TIMER timer,PVOID context) {
    UNREFERENCED_PARAMETER(timer);KeSetEvent(context,IO_NO_INCREMENT,FALSE);
}

static NTSTATUS WaitFrame(CAM *c,WDFREQUEST request,ULONG timeout) {
    KEVENT event;KeInitializeEvent(&event,SynchronizationEvent,FALSE);
    PEX_TIMER timer=ExAllocateTimer(WakeFrame,&event,EX_TIMER_HIGH_RESOLUTION);
    if(!timer)return STATUS_INSUFFICIENT_RESOURCES;
    ULONGLONG deadline=KeQueryInterruptTime()+(ULONGLONG)timeout*10000;NTSTATUS status;
    for(;;) {
        if(!c->Online||WdfRequestIsCanceled(request)){status=STATUS_CANCELLED;break;}
        if(CamCapturePoll(c,&status))break;
        if(KeQueryInterruptTime()>=deadline){status=STATUS_IO_TIMEOUT;break;}
        ULONGLONG qpc,now=KeQueryInterruptTimePrecise(&qpc),period=c->Sensor==1||c->Sensor==2?333333:166667;
        if(c->IspAssist&&c->FrameTime.Sequence&&now-c->FrameTime.Captured+c->IspAssistState.CopyTime>=period-20000||c->StreamFile&&((c->Sensor==1||c->Sensor==2)||c->FrameTime.Sequence&&now-c->FrameTime.Captured>=period-10000))KeStallExecutionProcessor(8);
        else {ExSetTimer(timer,-5000,0,NULL);KeWaitForSingleObject(&event,Executive,KernelMode,FALSE,NULL);}
    }
    ExDeleteTimer(timer,TRUE,TRUE,NULL);return status;
}

static VOID IspFdOptions(CAM *c,ULONG code) {
    BOOLEAN pair=code==QCAM_ISP_FD_CAPTURE_PIANO_PAIR,hybrid=code==QCAM_ISP_HYBRID_CAPTURE,lutProbe=code==QCAM_ISP_FD_LUT_PROBE;
    c->IspFdNativeDma=code==QCAM_ISP_FD_CAPTURE_ANDROID_DMA;
    if(c->IspFdNativeDma){
        RtlZeroMemory(&c->AndroidDma,sizeof(c->AndroidDma));c->AndroidDma.Size=sizeof(c->AndroidDma);c->AndroidDma.Abi=QCAM_ABI;
        RtlZeroMemory(&c->AndroidDmaPost,sizeof(c->AndroidDmaPost));c->AndroidDmaPost.Size=sizeof(c->AndroidDmaPost);c->AndroidDmaPost.Abi=QCAM_ABI;
        c->AndroidDmaPost.Status=(ULONG)STATUS_PENDING;c->AndroidDmaPost.BeforeRoute[0]=MAXULONG;
        RtlZeroMemory(&c->AndroidDmaFault,sizeof(c->AndroidDmaFault));c->AndroidDmaFault.Size=sizeof(c->AndroidDmaFault);c->AndroidDmaFault.Abi=QCAM_ABI;
        c->AndroidDmaFault.Status=(ULONG)STATUS_DEVICE_NOT_READY;
    }
    c->IspFdHalf=code==QCAM_ISP_FD_CAPTURE_HALF;
    c->IspFdExact=code==QCAM_ISP_FD_CAPTURE_EXACT;
    c->IspFdByte=code==QCAM_ISP_FD_CAPTURE_BYTE;
    c->IspFdOffset=code==QCAM_ISP_FD_CAPTURE_OFFSET||code==QCAM_ISP_FD_CAPTURE_OFFSET128;
    c->IspFdAddressOffset=code==QCAM_ISP_FD_CAPTURE_OFFSET128?128:c->IspFdOffset?256:0;
    c->IspFdConstant=code==QCAM_ISP_FD_CAPTURE_CONSTANT;
    c->IspFdChroma=code==QCAM_ISP_FD_CAPTURE_CHROMA;
    c->IspFdCstBias=code==QCAM_ISP_FD_CAPTURE_CST_BIAS;
    c->IspFdCompand=code==QCAM_ISP_FD_CAPTURE_COMPAND;
    c->IspFdCoherent=c->IspFdNativeDma||code==QCAM_ISP_FD_CAPTURE_COHERENT;
    c->IspFdDmi64=code==QCAM_ISP_FD_CAPTURE_NATIVE_DMI64;
    c->IspFdSettled=code==QCAM_ISP_FD_CAPTURE_NATIVE_SETTLED;
    c->IspFdDiscard=c->IspFdNativeDma||hybrid||pair||code==QCAM_ISP_FD_CAPTURE_PIANO_LIMITED||code==QCAM_ISP_FD_CAPTURE_PIANO_AXI||code==QCAM_ISP_FD_CAPTURE_PIANO_AXI_LIMITED||code==QCAM_ISP_FD_CAPTURE_PIANO_PADDED||code==QCAM_ISP_FD_CAPTURE_PIANO||code==QCAM_ISP_FD_CAPTURE_NATIVE_VIRTUAL||code==QCAM_ISP_FD_CAPTURE_NATIVE_CONTEXT||code==QCAM_ISP_FD_CAPTURE_NATIVE_NOC||code==QCAM_ISP_FD_CAPTURE_NATIVE_NO_PREFETCH||code==QCAM_ISP_FD_CAPTURE_NATIVE_ROI||code==QCAM_ISP_FD_CAPTURE_NATIVE_ROI_Y_BYPASS||code==QCAM_ISP_FD_CAPTURE_NATIVE_DISCARD||code==QCAM_ISP_FD_CAPTURE_GAIN16||code==QCAM_ISP_FD_CAPTURE_DEMOSAIC_BYPASS;
    c->IspFdCommonBuffer32=!c->IspFdNativeDma&&(c->IspFdDiscard||c->IspFdSettled||code==QCAM_ISP_FD_CAPTURE_COMMON_BUFFER32||code==QCAM_ISP_FD_CAPTURE_NATIVE_BLACKLEVEL);
    c->IspFdCommonBuffer=c->IspFdCommonBuffer32||lutProbe||c->IspFdDmi64||code==QCAM_ISP_FD_CAPTURE_COMMON_BUFFER||code==QCAM_ISP_FD_CAPTURE_OFFSET128;
    c->IspFdPrecisionChain=code==QCAM_ISP_FD_CAPTURE_PRECISION_CHAIN||code==QCAM_ISP_FD_CAPTURE_PRECISION_CHAIN_BDS2;
    c->IspFdLumaProfile=c->IspFdNativeDma?42:(pair||hybrid)?47:code==QCAM_ISP_FD_CAPTURE_PIANO_LIMITED?44:code==QCAM_ISP_FD_CAPTURE_PIANO_AXI?45:code==QCAM_ISP_FD_CAPTURE_PIANO_AXI_LIMITED?46:code==QCAM_ISP_FD_CAPTURE_PIANO_PADDED?43:code==QCAM_ISP_FD_CAPTURE_PIANO?42:code==QCAM_ISP_FD_CAPTURE_NATIVE_VIRTUAL?41:code==QCAM_ISP_FD_CAPTURE_NATIVE_CONTEXT?40:code==QCAM_ISP_FD_CAPTURE_NATIVE_NOC?38:code==QCAM_ISP_FD_CAPTURE_NATIVE_NO_PREFETCH?39:code==QCAM_ISP_FD_CAPTURE_NATIVE_ROI?36:code==QCAM_ISP_FD_CAPTURE_NATIVE_ROI_Y_BYPASS?37:code==QCAM_ISP_FD_CAPTURE_GAIN16?34:code==QCAM_ISP_FD_CAPTURE_DEMOSAIC_BYPASS?35:(c->IspFdDiscard||c->IspFdSettled||code==QCAM_ISP_FD_CAPTURE_NATIVE_BLACKLEVEL)?33:code==QCAM_ISP_FD_CAPTURE_OFFSET128?32:c->IspFdDmi64?31:c->IspFdCommonBuffer?30:code==QCAM_ISP_FD_CAPTURE_COHERENT?27:code==QCAM_ISP_FD_CAPTURE_CST_16BIT?28:code==QCAM_ISP_FD_CAPTURE_CST_14BIT?29:code==QCAM_ISP_FD_CAPTURE_CST_BYPASS?26:code==QCAM_ISP_FD_CAPTURE_LUMA_CLAMP?24:code==QCAM_ISP_FD_CAPTURE_ZERO_CLAMP?25:code==QCAM_ISP_FD_CAPTURE_NATIVE_LUMA_BIAS?19:code==QCAM_ISP_FD_CAPTURE_POSITIVE_GREEN?20:code==QCAM_ISP_FD_CAPTURE_NEGATIVE_GREEN?21:0;
    c->IspFdCbLuma=code==QCAM_ISP_FD_CAPTURE_CB_LUMA;
    c->IspFdInverseLuma=code==QCAM_ISP_FD_CAPTURE_INVERSE_LUMA;
    c->IspFdGamma=c->IspFdPrecisionChain||c->IspFdLumaProfile||c->IspFdCbLuma||c->IspFdInverseLuma||code==QCAM_ISP_FD_CAPTURE_GAMMA||code==QCAM_ISP_FD_CAPTURE_GTM_GAMMA||code==QCAM_ISP_FD_CAPTURE_GTM_GAMMA_BDS2;
    c->IspFdCcBypass=code==QCAM_ISP_FD_CAPTURE_CC_BYPASS;
    c->IspFdBlsBypass=code==QCAM_ISP_FD_CAPTURE_BLS_BYPASS;
    c->IspFdWbBypass=code==QCAM_ISP_FD_CAPTURE_WB_BYPASS;
    c->IspFdLumaBias=code==QCAM_ISP_FD_CAPTURE_LUMA_BIAS;
    c->IspFdBds2=code==QCAM_ISP_FD_CAPTURE_PRECISION_CHAIN_BDS2||code==QCAM_ISP_FD_CAPTURE_BDS2||code==QCAM_ISP_FD_CAPTURE_GTM_GAMMA_BDS2;
    c->IspFdGtm=!c->IspFdNativeDma&&!hybrid&&!pair&&code!=QCAM_ISP_FD_CAPTURE_PIANO_LIMITED&&code!=QCAM_ISP_FD_CAPTURE_PIANO_AXI&&code!=QCAM_ISP_FD_CAPTURE_PIANO_AXI_LIMITED&&code!=QCAM_ISP_FD_CAPTURE_PIANO_PADDED&&code!=QCAM_ISP_FD_CAPTURE_PIANO&&(c->IspFdPrecisionChain||c->IspFdLumaProfile||c->IspFdCbLuma||c->IspFdInverseLuma||code==QCAM_ISP_FD_CAPTURE_GTM||code==QCAM_ISP_FD_CAPTURE_GTM_GAMMA||code==QCAM_ISP_FD_CAPTURE_GTM_GAMMA_BDS2);
    c->IspFdUncached=!c->IspFdCoherent&&(code==QCAM_ISP_FD_CAPTURE_UNCACHED||c->IspFdOffset||c->IspFdConstant||c->IspFdChroma||c->IspFdCstBias||c->IspFdCompand||c->IspFdGamma||c->IspFdCcBypass||c->IspFdBlsBypass||c->IspFdWbBypass||c->IspFdLumaBias||c->IspFdBds2||c->IspFdGtm);
    c->IspFdLow=code==QCAM_ISP_FD_CAPTURE_LOW;
    if(hybrid)c->IspFdAddressOffset=QCAM_ISP_HYBRID_OFFSET;
}

static NTSTATUS IspPreviewReceiver(CAM *c);

static NTSTATUS IspFdCapture(CAM *c,WDFREQUEST request,ULONG code,QCAM_ISP_FD_STATE *state,BOOLEAN exportFrames,ULONG_PTR *returned,ULONGLONG *captured) {
    NTSTATUS status=STATUS_SUCCESS;ULONG_PTR bytes=sizeof(*state);
    BOOLEAN pair=code==QCAM_ISP_FD_CAPTURE_PIANO_PAIR;
    BOOLEAN lutProbe=code==QCAM_ISP_FD_LUT_PROBE;
    BOOLEAN capture=code!=QCAM_ISP_FD_PROBE&&!lutProbe;
    RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
    if(c->IspFd&&!c->IspFdOwned)RtlZeroMemory(c->IspFd,sizeof(*c->IspFd));
    IspFdOptions(c,code);
    if(c->IspFdNativeDma&&!c->ReceiverVerified) {
        c->AndroidDmaPost.ReceiverAttempted=1;
        status=IspPreviewReceiver(c);c->AndroidDmaPost.ReceiverStatus=(ULONG)status;
        c->IspFdCommonBuffer=c->IspFdCommonBuffer32=FALSE;
        if(!NT_SUCCESS(status)){state->Status=(ULONG)status;*returned=sizeof(*state);return status;}
    }
    ULONGLONG pairSof=0,pairEof=0,pairAddress=0;
    for(ULONG part=0;part<(pair?2u:1u);part++) {
        if(pair){c->IspFdAddressOffset=part?0:QCAM_FRAME_BYTES*3+256;c->IspPairPreserve=part==1;}
        c->ProbeLimit=0;c->PipelineLimit=capture?14:15;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status)&&!capture)status=CamIspFdConfigure(c,NULL);
        if(NT_SUCCESS(status)&&capture)status=WaitFrame(c,request,options.TimeoutMs);
        if(captured&&part==1){ULONGLONG qpc;*captured=KeQueryInterruptTimePrecise(&qpc);}
        QCAM_DIAG diag=c->Diag;
        NTSTATUS stopped=CamCaptureStop(c);
        if(!NT_SUCCESS(status))c->Diag=diag;
        if(NT_SUCCESS(status))status=stopped;
        if(c->IspFd&&c->IspFd->Size==sizeof(*state))RtlCopyMemory(state,c->IspFd,sizeof(*state));
        state->Status=(ULONG)status;bytes=sizeof(*state);
        if(NT_SUCCESS(status)&&capture&&exportFrames) {
            if(!(state->Stage&16)||state->GuardChanged||!state->ImageChanged)status=STATUS_DATA_ERROR;
            else if(!state->ImageBytes||state->ImageBytes>QCAM_ISP_FD_BYTES)status=STATUS_INVALID_BUFFER_SIZE;
            else {RtlCopyMemory(state+1,(PUCHAR)c->Frame+state->BufferOffset,state->ImageBytes);bytes+=state->ImageBytes;}
        }
        diag=c->Diag;
        if(pair&&(!part||!exportFrames)&&(NT_SUCCESS(stopped)||stopped==STATUS_DATA_ERROR)&&
           !c->Faulted&&!c->DmaActive&&!c->RxActive&&!c->IspFdOwned&&CamIspFdSparseReady(state,c->IspFdAddressOffset)) {
            QCAM_NOC_CLEAR_OPTIONS clear={0};clear.Size=sizeof(clear);clear.Abi=QCAM_ABI;
            clear.Control=state->NocLoggerRestored;RtlCopyMemory(clear.Words,state->NocAfter,sizeof(clear.Words));
            NTSTATUS cleared=CamBusOn(c);
            if(NT_SUCCESS(cleared))cleared=CamIspNocClearMatched(c->Base[CamNoc],&clear);
            NTSTATUS busOff=CamBusOff(c);if(NT_SUCCESS(cleared))cleared=busOff;
            if(!NT_SUCCESS(cleared))status=cleared;
        }
        BOOLEAN retainSensor=pair&&!exportFrames&&c->IspStreamFile&&c->IspRoute.domain&&c->Configured&&!c->Faulted&&
            !c->DmaActive&&!c->RxActive&&!c->IspFdOwned&&CamIspFdSparseReady(state,c->IspFdAddressOffset);
        NTSTATUS off=retainSensor?STATUS_SUCCESS:CamPowerOff(c);
        if(!NT_SUCCESS(status))c->Diag=diag;
        if(NT_SUCCESS(status))status=off;
        if(!exportFrames&&!NT_SUCCESS(off))status=off;
        state->Status=(ULONG)status;if(!NT_SUCCESS(status))bytes=sizeof(*state);
        if(!pair)break;
        if((!NT_SUCCESS(stopped)&&stopped!=STATUS_DATA_ERROR)||!NT_SUCCESS(off)||c->Faulted||c->DmaActive||c->RxActive||c->IspFdOwned||
           !CamIspFdSparseReady(state,c->IspFdAddressOffset))break;
        if(!part) {
            pairSof=state->FrameSof;pairEof=state->FrameEof;pairAddress=state->Address;
        } else if(pairAddress==state->Address+QCAM_FRAME_BYTES*3+256) {
            state->PairSourceSof=pairSof;state->PairSourceEof=pairEof;state->PairCaptureCount=2;
            if(c->IspFd){c->IspFd->PairSourceSof=pairSof;c->IspFd->PairSourceEof=pairEof;c->IspFd->PairCaptureCount=2;}
            if(exportFrames&&CamIspFdPairReady(state)&&CamIspPairCoverage(c->Frame,(PUCHAR)c->Frame+QCAM_FRAME_BYTES*3+256,QCAM_ISP_FD_BYTES)) {
                RtlCopyMemory(state+1,c->Frame,QCAM_ISP_FD_BYTES);
                RtlCopyMemory((PUCHAR)(state+1)+QCAM_ISP_FD_BYTES,(PUCHAR)c->Frame+QCAM_FRAME_BYTES*3+256,QCAM_ISP_FD_BYTES);
                bytes+=QCAM_ISP_FD_BYTES*2;
            }
        }
    }
    if(pair){c->IspPairPreserve=FALSE;c->IspFdAddressOffset=0;}
    c->Info.Status=status;c->Diag.Status=status;c->PipelineLimit=0;
    *returned=bytes;return status;
}

static NTSTATUS IspPreviewReceiver(CAM *c) {
    c->ProbeLimit=0;c->PipelineLimit=3;c->ReceiverVerified=FALSE;
    c->IspFdCommonBuffer=c->IspFdCommonBuffer32=TRUE;
    QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
    NTSTATUS status=CamCaptureStart(c,&options);
    if(NT_SUCCESS(status)) {
        CamDelay(100000);CamSnapshot(c);
        if(!c->Info.Packets)status=STATUS_IO_TIMEOUT;
        else if(c->Info.CsidRxIrq&0x25fff000u)status=STATUS_DATA_ERROR;
    }
    NTSTATUS stopped=CamCaptureStop(c);
    if(NT_SUCCESS(status))status=stopped;
    NTSTATUS off=NT_SUCCESS(stopped)?CamPowerOff(c):STATUS_DEVICE_BUSY;
    if(NT_SUCCESS(status))status=off;
    c->ReceiverVerified=NT_SUCCESS(status);
    c->PipelineLimit=0;return status;
}

static NTSTATUS IspAssistQueue(CAM *c) {
    QCAM_ISP_FD_STATE *s=c->IspFd;
    if(!c->IspAssist||!s||s->Stage!=31||s->CompletedFrames!=1||!s->FrameSof||s->FrameEof<=s->FrameSof||
       !c->DmaActive||!c->RxActive||!c->IspFdOwned||c->Faulted||s->AtFrameMismatch||
       s->BufferOffset!=0&&s->BufferOffset!=c->IspSlotBytes)return STATUS_DEVICE_NOT_READY;
    if(!c->IspAssistQueued)return STATUS_DEVICE_NOT_READY;
    ULONG offset=s->BufferOffset?0:c->IspSlotBytes;
    s->StartSof=s->FrameSof;s->StartEof=s->FrameEof;s->FrameSof=s->FrameEof=0;s->Stage&=~16u;s->CompletedFrames=0;
    s->BufferOffset=offset;s->Address=c->FrameAddress.QuadPart+offset;s->PhysicalAddress=MmGetPhysicalAddress((PUCHAR)c->Frame+offset).QuadPart;
    c->IspAssistQueued=FALSE;
    return STATUS_SUCCESS;
}

static NTSTATUS IspAssistFrame(CAM *c,WDFREQUEST request,PVOID output) {
    NTSTATUS status=STATUS_SUCCESS;
    if(!c->IspAssist) {
        if(c->Powered||c->DmaActive||c->RxActive||c->IspFdOwned)return STATUS_DEVICE_BUSY;
        status=c->ReceiverVerified?STATUS_SUCCESS:IspPreviewReceiver(c);if(!NT_SUCCESS(status))return status;
        IspFdOptions(c,QCAM_ISP_FD_CAPTURE_PIANO_PAIR);c->IspFdAddressOffset=0;c->IspPairPreserve=FALSE;
        c->PipelineLimit=14;c->IspAssist=TRUE;c->IspAssistQueued=FALSE;
        RtlZeroMemory(&c->IspAssistState,sizeof(c->IspAssistState));
        c->IspAssistState.Size=sizeof(c->IspAssistState);c->IspAssistState.Abi=QCAM_ABI;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
    }
    QCAM_ISP_ASSIST_STATE *result=&c->IspAssistState;
    ULONGLONG start=KeQueryInterruptTime();
    BOOLEAN pumped=c->IspPump!=NULL;
    if(NT_SUCCESS(status))status=pumped?CamIspPumpAcquire(c,request,result):WaitFrame(c,request,1000);
    result->WaitTime=KeQueryInterruptTime()-start;
    if(NT_SUCCESS(status)&&!pumped&&(!c->IspFd||c->IspFd->FrameSof<=c->FrameTime.Sof))status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)) {
        if(!pumped) {
            QCAM_ISP_FD_STATE *s=c->IspFd;
            result->Sof=s->FrameSof;result->Eof=s->FrameEof;result->BufferOffset=s->BufferOffset;
            start=KeQueryInterruptTime();status=IspAssistQueue(c);
            if(NT_SUCCESS(status))status=CamIspPumpStart(c);
            result->QueueTime=KeQueryInterruptTime()-start;
        }
        start=KeQueryInterruptTime();
        if(NT_SUCCESS(status)&&!c->IspCopy) {
            c->IspCopy=ExAllocatePool2(POOL_FLAG_NON_PAGED,c->IspFd->ImageBytes,'cIcQ');
            if(!c->IspCopy)status=STATUS_INSUFFICIENT_RESOURCES;
        }
        if(NT_SUCCESS(status)) {
            KeMemoryBarrier();RtlCopyMemory(c->IspCopy,(PUCHAR)c->Frame+result->BufferOffset,c->IspFd->ImageBytes);KeMemoryBarrier();
        }
        if(NT_SUCCESS(status)&&!CamIspAssistCopyGeometry(c->IspCopy,output,c->IspWidth,c->IspHeight,c->IspFd->Stride,
            &result->CopiedBytes,&result->InterpolatedBytes,&result->MissingChanged))status=STATUS_DATA_ERROR;
        result->CopyTime=KeQueryInterruptTime()-start;
        CamIspPumpRelease(c);
    }
    if(NT_SUCCESS(status)){CamIspFocusFrame(c,output,c->IspWidth,c->IspHeight);CamFlashFrame(c);}
    if(NT_SUCCESS(status)&&WdfRequestIsCanceled(request))status=STATUS_CANCELLED;
    if(NT_SUCCESS(status)) {
        result->Sequence++;
        c->FrameTime.Size=sizeof(c->FrameTime);c->FrameTime.Abi=QCAM_ABI;c->FrameTime.ClockHz=QCAM_SENSOR_CLOCK;
        if(c->FrameTime.Sequence&&result->Sof>c->FrameTime.Sof) {
            ULONGLONG elapsed=result->Sof-c->FrameTime.Sof,period=CamSensorFramePeriod(c);
            if(elapsed>period*3/2)c->FrameTime.Dropped+=(ULONG)((elapsed+period/2)/period-1);
        }
        c->FrameTime.Sequence++;c->FrameTime.Sof=result->Sof;c->FrameTime.Eof=result->Eof;
        ULONGLONG qpc;c->FrameTime.Captured=KeQueryInterruptTimePrecise(&qpc);
        c->Info.Flags|=QCAM_FRAME_VALID;c->Info.Frames++;c->Info.Stage=10;
    }
    if(!NT_SUCCESS(status)) {
        CamIspFdFaultSnapshot(c);
        PIO_ERROR_LOG_PACKET log=IoAllocateErrorLogEntry(WdfDeviceWdmGetDeviceObject(c->Device),sizeof(IO_ERROR_LOG_PACKET)+25*sizeof(ULONG));
        if(log) {
            log->ErrorCode=0xc0040007;log->FinalStatus=status;log->UniqueErrorValue=380;log->MajorFunctionCode=IRP_MJ_DEVICE_CONTROL;
            log->DumpDataSize=25*sizeof(ULONG);ULONG *d=log->DumpData;
            d[0]=result->Sequence;d[1]=c->Diag.Step;d[2]=c->Diag.Offset;d[3]=c->Diag.Observed;
            d[4]=result->CopiedBytes;d[5]=result->InterpolatedBytes;d[6]=result->MissingChanged;d[7]=result->BufferOffset;
            d[8]=(ULONG)result->WaitTime;d[9]=(ULONG)result->CopyTime;d[24]=(ULONG)result->QueueTime;
            QCAM_ISP_FD_STATE *f=c->IspFd;
            if(f){d[10]=f->Stage;d[11]=f->Status;d[12]=f->IppIrq;d[13]=f->BusIrq;d[14]=f->TopIrq;d[15]=f->PixelViolation;d[16]=f->Overflow;d[17]=f->SizeViolation;d[18]=f->AtFrameMismatch;d[19]=f->CompletedFrames;d[20]=f->YAddress;d[21]=f->CAddress;d[22]=(ULONG)f->FrameSof;d[23]=(ULONG)f->FrameEof;}
            IoWriteErrorLogEntry(log);
        }
    }
    result->Status=(ULONG)status;c->Info.Status=status;c->Diag.Status=status;
    return status;
}

static NTSTATUS IspAssistFrameChecked(CAM *c,WDFREQUEST request,PVOID output) {
    NTSTATUS status=IspAssistFrame(c,request,output);
    /* A cold start can leave the native bypass violation latched on its
       first frame. Restart once, then require the ordinary frame checks. */
    if(status==STATUS_DATA_ERROR&&!c->FrameTime.Sequence&&!c->Faulted&&
       c->IspFd&&c->IspFd->PixelViolation==0x1d&&!WdfRequestIsCanceled(request)) {
        status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);
        if(NT_SUCCESS(status)) {
            c->ReceiverVerified=FALSE;c->IspFocus.Stage=0;c->IspFocusVerified=FALSE;
            status=IspAssistFrame(c,request,output);
        }
    }
    return status;
}

static NTSTATUS IspPreviewFrame(CAM *c,WDFREQUEST request,PVOID output) {
    QCAM_ISP_FD_STATE *state=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*state),'rCcQ');
    if(!state)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG exposure=c->Info.Exposure,gain=c->Info.Gain;
    NTSTATUS status=c->ReceiverVerified?STATUS_SUCCESS:IspPreviewReceiver(c);ULONG_PTR returned=0;ULONGLONG captured=0;
    if(NT_SUCCESS(status))status=IspFdCapture(c,request,QCAM_ISP_FD_CAPTURE_PIANO_PAIR,state,FALSE,&returned,&captured);
    if(status==STATUS_DATA_ERROR&&CamIspFdPairReady(state)&&!c->Faulted&&(!c->Powered||(c->Configured&&c->IspRoute.domain))&&!c->DmaActive&&!c->RxActive&&!c->IspFdOwned)status=STATUS_SUCCESS;
    if(NT_SUCCESS(status)&&!CamIspFdPairReady(state))status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)) {
        status=CamJpegDmaPack(c,TRUE);
        NTSTATUS stopped=CamCaptureStop(c);c->JpegPack.StopStatus=(ULONG)stopped;
        NTSTATUS off=NT_SUCCESS(stopped)?STATUS_SUCCESS:STATUS_DEVICE_BUSY;
        if(NT_SUCCESS(off)&&(!c->IspStreamFile||!NT_SUCCESS(status)))off=CamPowerOff(c);
        c->JpegPack.PowerStatus=(ULONG)off;
        if(NT_SUCCESS(status))status=stopped;
        if(NT_SUCCESS(status))status=off;
        c->JpegPack.Status=(ULONG)status;
        QCAM_JPEG_DMA_PACK_STATE *packed=&c->JpegPack;
        if(NT_SUCCESS(status)&&(packed->Stage!=255||packed->Compared!=QCAM_ISP_FD_BYTES||packed->Mismatch||packed->GuardChanged||
           packed->ConfigMismatch||packed->HaltStatus||packed->DrainStatus||packed->RestoreStatus||packed->NocRestoreStatus||packed->NocWords[0]||
           packed->SourceSof!=state->FrameSof||packed->SourceEof!=state->FrameEof))status=STATUS_DATA_ERROR;
    }
    if(NT_SUCCESS(status)&&WdfRequestIsCanceled(request))status=STATUS_CANCELLED;
    if(NT_SUCCESS(status)&&c->FrameTime.Sequence&&state->FrameSof<=c->FrameTime.Sof)status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)) {
        RtlCopyMemory(output,(PUCHAR)c->Frame+QCAM_FRAME_BYTES,QCAM_ISP_FD_BYTES);
        c->FrameTime.Size=sizeof(c->FrameTime);c->FrameTime.Abi=QCAM_ABI;c->FrameTime.ClockHz=QCAM_SENSOR_CLOCK;
        c->FrameTime.Sequence++;c->FrameTime.Sof=state->FrameSof;c->FrameTime.Eof=state->FrameEof;
        c->FrameTime.Captured=captured;
        c->Info.Flags|=QCAM_FRAME_VALID;c->Info.Frames++;c->Info.Stage=10;
    }
    if(!c->Powered){c->Info.Exposure=exposure;c->Info.Gain=gain;}
    if(!NT_SUCCESS(status))c->ReceiverVerified=FALSE;
    c->Info.Status=status;c->Diag.Status=status;
    ExFreePoolWithTag(state,'rCcQ');return status;
}

static VOID Merge(PUCHAR raw,ULONG count,ULONG companion) {
    for(ULONG offset=256;offset<count;offset+=512)RtlCopyMemory(raw+offset,raw+companion+offset,256);
}

static VOID Exposure(CAM *c,const UCHAR *raw,ULONG companion) {
    if(!c->StreamFile||c->Info.FrameLength<=48||(c->Info.Frames&3))return;
    ULONGLONG current=(ULONGLONG)c->Info.Exposure*16384/(16384-c->Info.Gain);
    ULONG gains[3]={c->VideoGains[c->Sensor==3?2:0],c->VideoGains[1],c->VideoGains[c->Sensor==3?0:2]};
    ULONGLONG target=CamExposureTargetGeometry(raw,companion,c->Info.Width,c->Info.Height,gains,c->VideoZoom?c->VideoZoom:QCAM_ZOOM_MIN,current);
    ULONG lines=(ULONG)min(target,(ULONGLONG)c->Info.FrameLength-48);
    ULONG gain=target>lines?(ULONG)(16384-16384ULL*lines/target):0;gain=min(gain,0x3f00u);
    if(lines!=c->Info.Exposure||gain!=c->Info.Gain)CamSensorExposure(c,lines,gain);
}

static VOID Control(WDFQUEUE queue,WDFREQUEST request,size_t output,size_t input,ULONG code) {
    CAM *c=CamContext(WdfIoQueueGetDevice(queue));NTSTATUS status=STATUS_INVALID_DEVICE_REQUEST;ULONG_PTR bytes=0;
    GROUP_AFFINITY previousAffinity={0};BOOLEAN bound=FALSE;KPRIORITY previousPriority=0;
    WdfWaitLockAcquire(c->Lock,NULL);
    if(!c->Online){status=STATUS_DEVICE_NOT_READY;goto done;}
    if((c->StreamFile&&c->StreamFile!=WdfRequestGetFileObject(request)||c->IspStreamFile&&c->IspStreamFile!=WdfRequestGetFileObject(request))&&code!=QCAM_QUERY&&code!=QCAM_DIAGNOSTICS&&code!=QCAM_TRACE_QUERY&&!(input==0&&(code==QCAM_FOCUS||code==QCAM_ISP_TUNING))){status=STATUS_DEVICE_BUSY;goto done;}
    if(c->IspStreamFile&&code!=QCAM_ISP_PREVIEW_START&&code!=QCAM_ISP_PREVIEW_FRAME&&code!=QCAM_ISP_PREVIEW_FRAME_LEGACY&&code!=QCAM_ISP_FD_CAPTURE_PIANO&&code!=QCAM_ISP_FD_STATE_QUERY&&code!=QCAM_ISP_HYBRID_CAPTURE&&code!=QCAM_ISP_ASSIST_FRAME&&code!=QCAM_ISP_ASSIST_QUERY&&code!=QCAM_STREAM_STOP&&code!=QCAM_FRAME_TIME_QUERY&&code!=QCAM_FOCUS&&code!=QCAM_QUERY&&code!=QCAM_DIAGNOSTICS&&code!=QCAM_TRACE_QUERY&&code!=QCAM_ZOOM&&code!=QCAM_FOCUS_ROI&&code!=QCAM_FLASH&&code!=QCAM_FLASH_FRAME_QUERY&&!(code==QCAM_ISP_TUNING&&!input)){status=STATUS_DEVICE_BUSY;goto done;}
    if(code==QCAM_CAMERA) {
        QCAM_CAMERA_OPTIONS *o;
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;
        if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||o->Index>3||o->Probe>1||c->StreamFile){status=STATUS_INVALID_PARAMETER;goto done;}
        status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);if(!NT_SUCCESS(status))goto done;
        c->Sensor=o->Index;c->Info.SensorId=0;c->Info.Flags=0;c->Info.Status=STATUS_SUCCESS;c->Info.Exposure=1000;c->Info.Gain=0x1334;c->FocusCalibration.Valid=FALSE;c->VideoZoom=QCAM_ZOOM_MIN;
        RtlZeroMemory(c->VideoGains,sizeof(c->VideoGains));
        c->Info.Width=c->Sensor==1?3264:c->Sensor==2?1600:c->Sensor==3?2304:QCAM_WIDTH;
        c->Info.Height=c->Sensor==1?2448:c->Sensor==2?1200:c->Sensor==3?1728:QCAM_HEIGHT;
        VideoMap(c);
        if(o->Probe) {
            c->ProbeLimit=0;status=CamPowerOn(c);QCAM_DIAG saved=c->Diag;NTSTATUS off=CamPowerOff(c);c->Diag=saved;if(NT_SUCCESS(status))status=off;
        }
        goto done;
    }
    if(code==QCAM_VIDEO_FORMAT) {
        QCAM_VIDEO_FORMAT_OPTIONS *o;
        if(input) {
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(NT_SUCCESS(status))status=input!=sizeof(*o)||output?STATUS_INVALID_PARAMETER:VideoFormat(c,o);
        } else {
            status=WdfRequestRetrieveOutputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(NT_SUCCESS(status)){o->Size=sizeof(*o);o->Abi=QCAM_ABI;o->Width=c->VideoWidth?c->VideoWidth:QCAM_VIDEO_WIDTH;o->Height=c->VideoHeight?c->VideoHeight:QCAM_VIDEO_HEIGHT;bytes=sizeof(*o);}
        }
        goto done;
    }
    if(code==QCAM_FOCUS_ROI) {
        QCAM_ROI_OPTIONS *o;
        if(input) {
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;
            if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||o->Flags>QCAM_ROI_FOCUS||
                (o->Flags&&(o->Left>=o->Right||o->Top>=o->Bottom||o->Right>65536||o->Bottom>65536))){status=STATUS_INVALID_PARAMETER;goto done;}
            c->FocusRoi=*o;c->FocusWindowValid=FALSE;c->FocusComplete=FALSE;c->FocusStable=c->FocusSamples=c->FocusMisses=0;c->PdafFocusCopied=FALSE;if(c->IspStreamFile&&(c->IspFocusFlags&QCAM_FOCUS_AUTO))c->IspFocus.Stage=0;status=STATUS_SUCCESS;
        } else {
            status=WdfRequestRetrieveOutputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(NT_SUCCESS(status)){*o=c->FocusRoi;o->Size=sizeof(*o);o->Abi=QCAM_ABI;bytes=sizeof(*o);}
        }
        goto done;
    }
    if(code==QCAM_FLASH) {
        QCAM_FLASH_OPTIONS *o;
        if(input) {
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;
            if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||o->Available||o->Fault){status=STATUS_INVALID_PARAMETER;goto done;}
            if(c->FlashFile&&c->FlashFile!=WdfRequestGetFileObject(request)){status=STATUS_DEVICE_BUSY;goto done;}
            status=CamFlashSet(c,o);
            if(c->FlashOwned)c->FlashFile=WdfRequestGetFileObject(request);
        } else {
            status=WdfRequestRetrieveOutputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(NT_SUCCESS(status)){status=CamFlashQuery(c,o);if(NT_SUCCESS(status))bytes=sizeof(*o);}
        }
        goto done;
    }
    if(code==QCAM_FLASH_FRAME_QUERY) {
        QCAM_FLASH_FRAME *frame;
        if(input||output!=sizeof(*frame)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*frame),(PVOID *)&frame,NULL);
        if(NT_SUCCESS(status)){frame->Size=sizeof(*frame);frame->Abi=QCAM_ABI;frame->ClockHz=QCAM_SENSOR_CLOCK;frame->Mode=c->FlashMode;frame->Sof=c->FlashSof;bytes=sizeof(*frame);}
        goto done;
    }
    if(code==QCAM_ZOOM) {
        QCAM_ZOOM_OPTIONS *o;
        if(input) {
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;
            if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||o->Reserved||o->Ratio<QCAM_ZOOM_MIN||o->Ratio>QCAM_ZOOM_MAX){status=STATUS_INVALID_PARAMETER;goto done;}
            if(c->VideoZoom!=o->Ratio) {
                c->VideoZoom=o->Ratio;VideoMap(c);
                c->FocusWindowValid=FALSE;c->FocusComplete=FALSE;c->FocusStable=c->FocusSamples=c->FocusMisses=0;
            }
            status=STATUS_SUCCESS;
        } else {
            status=WdfRequestRetrieveOutputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(NT_SUCCESS(status)){o->Size=sizeof(*o);o->Abi=QCAM_ABI;o->Ratio=c->VideoZoom?c->VideoZoom:QCAM_ZOOM_MIN;o->Reserved=0;bytes=sizeof(*o);}
        }
        goto done;
    }
    if(code==QCAM_CALIBRATION) {
        PUCHAR buffer;
        if(input||c->StreamFile){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,32768,(PVOID *)&buffer,NULL);if(!NT_SUCCESS(status))goto done;
        status=CamPowerOn(c);
        for(ULONG offset=0;offset<32768&&NT_SUCCESS(status);offset+=32)status=CamCciRead(c,0x50,(USHORT)offset,buffer+offset,32);
        NTSTATUS off=CamPowerOff(c);if(NT_SUCCESS(status))status=off;
        if(NT_SUCCESS(status))bytes=32768;goto done;
    }
    if(code==QCAM_FOCUS) {
        QCAM_FOCUS_OPTIONS *o;
        if(input) {
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;
            if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI){status=STATUS_INVALID_PARAMETER;goto done;}
            status=c->IspStreamFile?CamIspFocusSet(c,o):CamFocusSet(c,o);
        } else {
            status=WdfRequestRetrieveOutputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(NT_SUCCESS(status)){o->Size=sizeof(*o);o->Abi=QCAM_ABI;o->Position=c->IspStreamFile?c->IspTuning.FocusPosition:c->FocusPosition;o->Flags=c->IspStreamFile?c->IspFocusFlags:c->FocusFlags;o->State=c->IspStreamFile?CamIspFocusState(c):CamFocusState(c);bytes=sizeof(*o);}
        }
        goto done;
    }
    if(code==QCAM_ISP_PREVIEW_START) {
        if(input||output||c->Sensor){status=STATUS_INVALID_PARAMETER;goto done;}
        if(c->IspStreamFile){status=STATUS_SUCCESS;goto done;}
        if(c->StreamFile||c->Powered||c->DmaActive||c->RxActive||c->IspFdOwned||c->JpegPending||c->JpegOwned||c->Faulted){status=STATUS_DEVICE_BUSY;goto done;}
        QCAM_ISP_TUNING_OPTIONS tuning={sizeof(tuning),QCAM_ABI,1184,544,1280,656,MAXULONG,(ULONG)STATUS_PENDING,0};
        status=CamIspRouteStart(c);if(!NT_SUCCESS(status))goto done;
        c->IspTuning=tuning;c->IspFocusFlags=QCAM_FOCUS_MANUAL;c->IspFocusVerified=FALSE;RtlZeroMemory(&c->IspFocus,sizeof(c->IspFocus));c->Info.Exposure=3612;c->Info.Gain=12000;
        c->IspWidth=1280;c->IspHeight=720;c->IspSlotBytes=QCAM_ISP_HYBRID_OFFSET;
        RtlZeroMemory(&c->FrameTime,sizeof(c->FrameTime));c->ReceiverVerified=FALSE;
        c->IspStreamFile=WdfRequestGetFileObject(request);status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_ISP_HYBRID_CAPTURE) {
        ULONG capacity=sizeof(QCAM_ISP_FD_STATE)+sizeof(QCAM_ISP_HYBRID_STATE)+QCAM_ISP_FD_BYTES+2*QCAM_FRAME_BYTES;
        QCAM_ISP_FD_STATE *state;
        if(input||output!=capacity||!c->IspStreamFile||c->IspHybridSaveCount||c->DmaActive||c->RxActive){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,capacity,(PVOID *)&state,NULL);if(!NT_SUCCESS(status))goto done;
        status=c->ReceiverVerified?STATUS_SUCCESS:IspPreviewReceiver(c);if(!NT_SUCCESS(status))goto done;
        c->IspHybrid=TRUE;
        ULONG_PTR ignored=0;
        NTSTATUS captured=IspFdCapture(c,request,code,state,FALSE,&ignored,NULL);
        c->IspHybridState.Status=(ULONG)captured;
        RtlCopyMemory(state+1,&c->IspHybridState,sizeof(c->IspHybridState));
        bytes=sizeof(*state)+sizeof(c->IspHybridState);
        if(!c->DmaActive&&!c->RxActive&&!c->IspFdOwned&&!c->IspHybridSaveCount&&state->DrainStatus==0) {
            PUCHAR pixels=(PUCHAR)state+bytes;
            RtlCopyMemory(pixels,(PUCHAR)c->Frame+QCAM_ISP_HYBRID_OFFSET,QCAM_ISP_FD_BYTES);
            RtlCopyMemory(pixels+QCAM_ISP_FD_BYTES,c->Frame,QCAM_FRAME_BYTES);
            RtlCopyMemory(pixels+QCAM_ISP_FD_BYTES+QCAM_FRAME_BYTES,(PUCHAR)c->Frame+QCAM_FRAME_BYTES*2+256,QCAM_FRAME_BYTES);
            bytes=capacity;
        }
        c->IspHybrid=FALSE;status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_ISP_ASSIST_QUERY) {
        QCAM_ISP_ASSIST_STATE *state;
        if(input||output!=sizeof(*state)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(NT_SUCCESS(status)){RtlCopyMemory(state,&c->IspAssistState,sizeof(*state));bytes=sizeof(*state);}goto done;
    }
    if(code==QCAM_ISP_ASSIST_FRAME) {
        PVOID buffer;
        if(input||output!=QCAM_ISP_FD_BYTES||!c->IspStreamFile||c->IspWidth!=1280||c->IspHeight!=720){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,QCAM_ISP_FD_BYTES,&buffer,NULL);if(!NT_SUCCESS(status))goto done;
        if(KeQueryActiveProcessorCountEx(0)>=8) {
            GROUP_AFFINITY affinity={0};affinity.Mask=0x40;KeSetSystemGroupAffinityThread(&affinity,&previousAffinity);bound=TRUE;
            previousPriority=KeSetPriorityThread(KeGetCurrentThread(),15);
        }
        status=IspAssistFrameChecked(c,request,buffer);if(NT_SUCCESS(status))bytes=QCAM_ISP_FD_BYTES;goto done;
    }
    if(code==QCAM_ISP_FD_STATE_QUERY) {
        QCAM_ISP_FD_STATE *state;
        if(input||output!=sizeof(*state)||!c->IspFd){status=STATUS_INVALID_PARAMETER;goto done;}
        if(c->IspFd->Status==(ULONG)STATUS_DATA_ERROR)CamIspFdFaultSnapshot(c);
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(NT_SUCCESS(status)){RtlCopyMemory(state,c->IspFd,sizeof(*state));bytes=sizeof(*state);}goto done;
    }
    if(code==QCAM_ISP_PREVIEW_FRAME||code==QCAM_ISP_PREVIEW_FRAME_LEGACY) {
        QCAM_VIDEO_FORMAT_OPTIONS *format;PVOID buffer;
        if(!c->IspStreamFile||input!=sizeof(*format)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*format),(PVOID *)&format,NULL);if(!NT_SUCCESS(status))goto done;
        if(format->Size!=sizeof(*format)||format->Abi!=QCAM_ABI||!CamVideoDimensionsSupported(format->Width,format->Height)||
           output!=format->Width*format->Height*3/2||code==QCAM_ISP_PREVIEW_FRAME_LEGACY&&(format->Width!=1280||format->Height!=720)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,output,&buffer,NULL);if(!NT_SUCCESS(status))goto done;
        if(code==QCAM_ISP_PREVIEW_FRAME&&(c->IspWidth!=format->Width||c->IspHeight!=format->Height)) {
            ULONG arena=QCAM_ARENA_BYTES;
            CAM_ISP_NV12_OUTPUT layout;
            if(!CamIspNv12AssistOutput(&layout,format->Width,format->Height,0x100000,arena-8192)) {status=STATUS_INVALID_PARAMETER;goto done;}
            ULONG slotBytes=CamIspAssistSlotBytes(layout.Bytes);
            if(slotBytes>(arena-8192)/3){status=STATUS_INVALID_BUFFER_SIZE;goto done;}
            if(c->IspAssist) {
                status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);if(!NT_SUCCESS(status))goto done;
                c->ReceiverVerified=FALSE;c->IspFocus.Stage=0;c->IspFocusVerified=FALSE;
            }
            c->IspWidth=format->Width;c->IspHeight=format->Height;c->IspSlotBytes=slotBytes;
        }
        if(code==QCAM_ISP_PREVIEW_FRAME&&KeQueryActiveProcessorCountEx(0)>=8) {
            GROUP_AFFINITY affinity={0};affinity.Mask=0x40;KeSetSystemGroupAffinityThread(&affinity,&previousAffinity);bound=TRUE;
            previousPriority=KeSetPriorityThread(KeGetCurrentThread(),15);
        }
        status=code==QCAM_ISP_PREVIEW_FRAME?IspAssistFrameChecked(c,request,buffer):IspPreviewFrame(c,request,buffer);
        if(NT_SUCCESS(status))bytes=output;goto done;
    }
    if(code==QCAM_STREAM_STOP) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        status=CamFlashStop(c);if(NT_SUCCESS(status))status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);
        if(NT_SUCCESS(status))status=CamIspRouteStop(c);
        if(NT_SUCCESS(status)){c->StreamFile=NULL;c->IspStreamFile=NULL;c->IspAssist=FALSE;}goto done;
    }
    if(code==QCAM_STREAM_START||code==QCAM_STREAM_START_PDAF) {
        QCAM_CAPTURE_OPTIONS *o;status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
        if(!NT_SUCCESS(status))goto done;
        if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||o->TimeoutMs<100||o->TimeoutMs>30000||o->SettleCount>255||o->DataRate<182400000||o->DataRate>13680000000ULL){status=STATUS_INVALID_PARAMETER;goto done;}
        if(c->StreamFile){status=STATUS_SUCCESS;goto done;}
        c->ProbeLimit=c->PipelineLimit=c->FrameSlot=c->FrameStamp=0;
        RtlZeroMemory(&c->FrameTime,sizeof(c->FrameTime));
        RtlZeroMemory(c->Trace.FrameTimings,sizeof(c->Trace.FrameTimings));c->Trace.FrameTimingCount=0;c->Trace.FramePollCount=c->Trace.PairWaitCount=0;c->Trace.PairEofGap=c->Trace.PairEofGapMax=0;
        if(code==QCAM_STREAM_START_PDAF)c->PipelineLimit=13;
        status=CamCaptureStart(c,o);
        if(NT_SUCCESS(status))c->StreamFile=WdfRequestGetFileObject(request);
        else {CamCaptureStop(c);CamPowerOff(c);}
        c->Info.Status=status;goto done;
    }
    if(code==QCAM_STREAM_PDAF) {
        PUCHAR buffer;
        if(input||!c->StreamFile||!c->PdafEnabled){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        status=CamPdafCopy(c);if(!NT_SUCCESS(status))goto done;
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(c->PdafInfo)+QCAM_PDAF_BYTES,(PVOID *)&buffer,NULL);
        if(NT_SUCCESS(status)) {
            RtlCopyMemory(buffer,&c->PdafInfo,sizeof(c->PdafInfo));
            RtlCopyMemory(buffer+sizeof(c->PdafInfo),c->PdafLatest,QCAM_PDAF_BYTES);bytes=sizeof(c->PdafInfo)+QCAM_PDAF_BYTES;
        }
        goto done;
    }
    if(code==QCAM_STREAM_FRAME||code==QCAM_STREAM_NV12) {
        PVOID buffer;if(!c->StreamFile||input&&(code!=QCAM_STREAM_NV12||input!=sizeof(QCAM_VIDEO_FORMAT_OPTIONS))){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        if(code==QCAM_STREAM_NV12) {
            if(input) {QCAM_VIDEO_FORMAT_OPTIONS *o;status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;status=VideoFormat(c,o);if(!NT_SUCCESS(status))goto done;}
            else if(!c->VideoWidth)VideoMap(c);
        }
        if(code==QCAM_STREAM_NV12&&c->PipelineLimit==13){status=STATUS_INVALID_DEVICE_REQUEST;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,code==QCAM_STREAM_NV12?c->VideoBytes:QCAM_FRAME_BYTES,&buffer,NULL);if(!NT_SUCCESS(status))goto done;
        if(code==QCAM_STREAM_NV12&&KeQueryActiveProcessorCountEx(0)>=8) {
            GROUP_AFFINITY affinity={0};affinity.Mask=0x40;KeSetSystemGroupAffinityThread(&affinity,&previousAffinity);bound=TRUE;
            previousPriority=KeSetPriorityThread(KeGetCurrentThread(),15);
        }
        LARGE_INTEGER timingFrequency;ULONGLONG timings[7];timings[0]=KeQueryPerformanceCounter(&timingFrequency).QuadPart;
        PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
        status=WaitFrame(c,request,2000);
        if(!NT_SUCCESS(status)&&c->PdafPending)CamPdafFrame(c);
        if(NT_SUCCESS(status)) {
            timings[1]=KeQueryPerformanceCounter(NULL).QuadPart;
            ULONG address=CamRead(t,0x2490);
            if(address==CamDmaImageAddress(c->FrameAddress.QuadPart))c->FrameSlot=0;
            else if(address==CamDmaImageAddress(c->FrameAddress.QuadPart+QCAM_FRAME_BYTES))c->FrameSlot=1;
            else {status=STATUS_DATA_ERROR;c->Info.Status=status;goto done;}
            if(CamRead(t,0x2590)!=CamDmaImageAddress(c->FrameAddress.QuadPart+(c->FrameSlot+2)*QCAM_FRAME_BYTES+256)){status=STATUS_DATA_ERROR;c->Info.Status=status;goto done;}
            PUCHAR source=(PUCHAR)c->Frame+c->FrameSlot*QCAM_FRAME_BYTES;
            CamWrite(s,0x11c,8);CamWrite(s,0x12c,8);CamWrite(s,0xac,0x30000);CamWrite(s,0x14,1);c->Info.TfeBusIrq&=~0x30000u;
            c->FrameSlot^=1;CamWrite(t,0x2404,CamDmaImageAddress(c->FrameAddress.QuadPart+c->FrameSlot*QCAM_FRAME_BYTES));
            CamWrite(t,0x2504,CamDmaImageAddress(c->FrameAddress.QuadPart+(c->FrameSlot+2)*QCAM_FRAME_BYTES+256));
            CamCsidCommit(s,0x300);
            timings[2]=KeQueryPerformanceCounter(NULL).QuadPart;
            status=CamPdafFrame(c);if(!NT_SUCCESS(status)){c->Info.Status=status;goto done;}
            timings[3]=KeQueryPerformanceCounter(NULL).QuadPart;
            if(code==QCAM_STREAM_NV12) {
                ULONG previous=MAXULONG;
                for(ULONG y=0;y<c->VideoHeight;y++)if(c->VideoRows[y]!=previous) {
                    previous=c->VideoRows[y];PUCHAR row=source+previous;
                    CamDmaInvalidate(row,QCAM_STRIDE*2,QCAM_STRIDE*2,1,0);
                    CamDmaInvalidate(row+QCAM_FRAME_BYTES*2+256,QCAM_STRIDE*2,QCAM_STRIDE*2,1,256);
                }
                ULONG samples=(c->Info.Height+63)/64;
                CamDmaInvalidate(source,QCAM_STRIDE*2,QCAM_STRIDE*64,samples,0);
                CamDmaInvalidate(source+QCAM_FRAME_BYTES*2+256,QCAM_STRIDE*2,QCAM_STRIDE*64,samples,256);
            } else {
                KeFlushIoBuffers(c->FrameMdl[c->FrameSlot^1],TRUE,TRUE);KeFlushIoBuffers(c->FrameMdl[(c->FrameSlot^1)+2],TRUE,TRUE);
            }
            KeMemoryBarrier();
            timings[4]=KeQueryPerformanceCounter(NULL).QuadPart;
            if(code==QCAM_STREAM_NV12){VideoConvert(c,source,buffer);bytes=c->VideoBytes;Exposure(c,source,QCAM_FRAME_BYTES*2+256);}
            else {Merge(source,c->PipelineLimit==13?QCAM_PDAF_BYTES:QCAM_FRAME_BYTES,QCAM_FRAME_BYTES*2+256);RtlCopyMemory(buffer,source,QCAM_FRAME_BYTES);bytes=QCAM_FRAME_BYTES;}
            timings[5]=KeQueryPerformanceCounter(NULL).QuadPart;
            CamFocusFrame(c);CamFlashFrame(c);timings[6]=KeQueryPerformanceCounter(NULL).QuadPart;
            for(ULONG i=0;i<6;i++)c->Trace.FrameTimings[i]+=(timings[i+1]-timings[i])*1000000/(ULONGLONG)timingFrequency.QuadPart;c->Trace.FrameTimingCount++;
            c->Info.Flags|=QCAM_FRAME_VALID;c->Info.Frames++;c->Info.Stage=10;
        }
        c->Info.Status=status;goto done;
    }
    if(code==QCAM_FRAME_TIME_QUERY) {
        QCAM_FRAME_TIME *frame;
        if(input||(!c->StreamFile&&!c->IspStreamFile)||!c->FrameTime.Sequence){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*frame),(PVOID *)&frame,NULL);
        if(NT_SUCCESS(status)){*frame=c->FrameTime;bytes=sizeof(*frame);}goto done;
    }
    if(code==QCAM_QUERY) {
        QCAM_INFO *info;status=WdfRequestRetrieveOutputBuffer(request,sizeof(*info),(PVOID *)&info,NULL);
        if(NT_SUCCESS(status)){*info=c->Info;bytes=sizeof(*info);}goto done;
    }
    if(code==QCAM_ISP_ANDROID_DMA_QUERY) {
        QCAM_ISP_ANDROID_DMA_STATE *state;
        if(input||output!=sizeof(*state)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(NT_SUCCESS(status)){*state=c->AndroidDma;state->Size=sizeof(*state);state->Abi=QCAM_ABI;bytes=sizeof(*state);}goto done;
    }
    if(code==QCAM_ISP_ANDROID_DMA_POST_QUERY) {
        QCAM_ISP_ANDROID_DMA_POST_STATE *state;
        if(input||output!=sizeof(*state)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(NT_SUCCESS(status)){*state=c->AndroidDmaPost;state->Size=sizeof(*state);state->Abi=QCAM_ABI;bytes=sizeof(*state);}goto done;
    }
    if(code==QCAM_ISP_ANDROID_DMA_FAULT_QUERY) {
        QCAM_ISP_ANDROID_DMA_FAULT_STATE *state;
        if(input||output!=sizeof(*state)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(NT_SUCCESS(status)){*state=c->AndroidDmaFault;state->Size=sizeof(*state);state->Abi=QCAM_ABI;bytes=sizeof(*state);}goto done;
    }
    if(code==QCAM_DIAGNOSTICS) {
        QCAM_DIAG *diag;status=WdfRequestRetrieveOutputBuffer(request,sizeof(*diag),(PVOID *)&diag,NULL);
        if(NT_SUCCESS(status)){CamDiagnostics(c,diag);bytes=sizeof(*diag);}goto done;
    }
    if(code==QCAM_TRACE_QUERY) {
        c->Trace.FocusPhase=c->FocusResult.Phase;c->Trace.FocusDefocus=c->FocusResult.Defocus;c->Trace.FocusConfidence=c->FocusResult.Confidence;c->Trace.FocusWindow=c->FocusResult.Window;
        c->Trace.PdafInfo=c->PdafInfo;c->Trace.PdafAddress=c->PdafAddress.QuadPart;
        if(c->Powered&&c->PdafEnabled)for(ULONG n=0;n<2;n++) {
            const ULONG offsets[]={0,4,0x10,0x94,0xa0,0xa4,0xb0,0xb4};
            for(ULONG i=0;i<RTL_NUMBER_OF(offsets);i++)c->Trace.PdafCsid[n][i]=CamRead(c->Base[CamCsid],0x1200+n*0x200+offsets[i]);
            c->Trace.PdafWriter[n][0]=CamRead(c->Base[CamTfe],0x2600+n*0x100);
            c->Trace.PdafWriter[n][1]=CamRead(c->Base[CamTfe],0x260c+n*0x100);
            c->Trace.PdafWriter[n][2]=CamRead(c->Base[CamTfe],0x2690+n*0x100);
            c->Trace.PdafWriter[n][3]=CamRead(c->Base[CamCsid],0x134+n*0x10);
        }
        QCAM_TRACE *trace;status=WdfRequestRetrieveOutputBuffer(request,sizeof(*trace),(PVOID *)&trace,NULL);
        if(NT_SUCCESS(status)){*trace=c->Trace;trace->Size=sizeof(*trace);trace->Abi=QCAM_ABI;bytes=sizeof(*trace);}goto done;
    }
    if(code==QCAM_CAMERA_CONTEXT_QUERY) {
        QCAM_CAMERA_CONTEXT_STATE *state;
        if(input||output!=sizeof(*state)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
        PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquire(&guard,TRUE);
        if(status!=STATUS_SUCCESS)goto done;
        PUCHAR base=c->Base[CamSmmu];
        if(CamRead(base,0x20)!=0x4c017e84||CamRead(base,0x24)!=0x60000053)status=STATUS_NOT_SUPPORTED;
        else {
            state->Slots=CamRead(base,0x20)&255;
            for(ULONG i=0;i<4;i++) {
                state->TailSmr[i]=CamRead(base,0x800+(128+i)*4);
                state->TailControl[i]=CamRead(base,0xc00+(128+i)*4);
            }
            status=CamIspContextRead(base,state->Sample);
        }
        NTSTATUS released=PlatformLockRelease(&guard);
        if(NT_SUCCESS(status))status=released;
        state->Status=(ULONG)status;bytes=sizeof(*state);status=STATUS_SUCCESS;
        goto done;
    }
    if(code==QCAM_CONTEXT_READ) {
        QCAM_CONTEXT_REGISTER *reg;ULONG *value;
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*reg),(PVOID *)&reg,NULL);
        if(!NT_SUCCESS(status))goto done;
        ULONG bank=reg->Bank,offset=reg->Offset;
        if(input!=sizeof(*reg)||output!=sizeof(*value)||bank>=4||
           (offset&&offset!=0x58&&offset!=0x60&&offset!=0x64&&offset!=0x68)) {
            status=STATUS_INVALID_PARAMETER;goto done;
        }
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*value),(PVOID *)&value,NULL);
        if(!NT_SUCCESS(status))goto done;
        PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquire(&guard,TRUE);
        if(status!=STATUS_SUCCESS)goto done;
        BOOLEAN active=FALSE;PUCHAR base=c->Base[CamSmmu];
        if(CamRead(base,0x20)==0x4c017e84&&CamRead(base,0x24)==0x60000053) {
            for(ULONG i=0;i<128;i++)if((CamRead(base,0x800+i*4)&0x80000000u)&&
               (CamRead(base,0xc00+i*4)&0x300ff)==bank){active=TRUE;break;}
        }
        status=active?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;
        if(active) {
            c->Diag.Step=170;c->Diag.Region=CamSmmu;c->Diag.Offset=0x80000+bank*4096+offset;
            *value=CamRead(base,c->Diag.Offset);c->Diag.Observed=*value;bytes=sizeof(*value);
        }
        NTSTATUS released=PlatformLockRelease(&guard);if(NT_SUCCESS(status))status=released;
        goto done;
    }
    if(code==QCAM_FRAME_DIAGNOSTIC||code==QCAM_ARENA_DIAGNOSTIC) {
        if(input||c->ScmPending||c->CdmPending||c->CrmPending||c->TbuPending){status=STATUS_DEVICE_BUSY;goto done;}
        if(c->DmaActive||c->RxActive) {
            if(!c->Powered||c->BusOn||c->PhyOn||
               ((CamRead(c->Base[CamTfe],0x2400)|CamRead(c->Base[CamTfe],0x2500)|CamRead(c->Base[CamTfe],0x2600)|CamRead(c->Base[CamTfe],0x2700))&1)||CamRead(c->Base[CamCsid],0xe04)||CamRead(c->Base[CamCsid],0x1004)||CamRead(c->Base[CamCsid],0x1204)||CamRead(c->Base[CamCsid],0x1404)||
               ((CamRead(c->Base[CamCpas],0xf0)|CamRead(c->Base[CamCpas],0xf8))&1)) {
                status=STATUS_DEVICE_BUSY;goto done;
            }
            const ULONG tbus[]={CamHfTbu,CamSfTbu};
            for(ULONG i=0;i<RTL_NUMBER_OF(tbus);i++)
                if(CamRead64(c->Base[tbus[i]],0xc10)||CamRead64(c->Base[tbus[i]],0xc20)) {
                    status=STATUS_DEVICE_BUSY;goto done;
                }
        }
        if(!c->Frame||!c->FrameMdl[0]){status=STATUS_DEVICE_NOT_READY;goto done;}
        ULONG count=code==QCAM_ARENA_DIAGNOSTIC?QCAM_ARENA_BYTES:QCAM_FRAME_BYTES;
        PVOID source=code==QCAM_ARENA_DIAGNOSTIC?c->FrameAllocation:c->Frame;
        if(!source){status=STATUS_DEVICE_NOT_READY;goto done;}
        PVOID buffer;status=WdfRequestRetrieveOutputBuffer(request,count,&buffer,NULL);
        if(NT_SUCCESS(status)) {
            KeMemoryBarrier();
            for(ULONG offset=0;offset<count;offset+=sizeof(ULONG))
                *(ULONG *)((PUCHAR)buffer+offset)=*(volatile ULONG *)((PUCHAR)source+offset);
            bytes=count;
        }
        goto done;
    }
    if(code==QCAM_ISP_FD_CAPTURE_ANDROID_DMA||code==QCAM_ISP_FD_CAPTURE_PIANO_PAIR||code==QCAM_ISP_FD_CAPTURE_PIANO_LIMITED||code==QCAM_ISP_FD_CAPTURE_PIANO_AXI||code==QCAM_ISP_FD_CAPTURE_PIANO_AXI_LIMITED||code==QCAM_ISP_FD_CAPTURE_PIANO_PADDED||code==QCAM_ISP_FD_CAPTURE_PIANO||code==QCAM_ISP_FD_CAPTURE_NATIVE_VIRTUAL||code==QCAM_ISP_FD_CAPTURE_NATIVE_CONTEXT||code==QCAM_ISP_FD_CAPTURE_NATIVE_NOC||code==QCAM_ISP_FD_CAPTURE_NATIVE_NO_PREFETCH||code==QCAM_ISP_FD_CAPTURE_NATIVE_ROI||code==QCAM_ISP_FD_CAPTURE_NATIVE_ROI_Y_BYPASS||code==QCAM_ISP_FD_CAPTURE_GAIN16||code==QCAM_ISP_FD_CAPTURE_DEMOSAIC_BYPASS||code==QCAM_ISP_FD_CAPTURE_NATIVE_DISCARD||code==QCAM_ISP_FD_CAPTURE_NATIVE_SETTLED||code==QCAM_ISP_FD_CAPTURE_NATIVE_BLACKLEVEL||code==QCAM_ISP_FD_CAPTURE_COMMON_BUFFER32||code==QCAM_ISP_FD_LUT_PROBE||code==QCAM_ISP_FD_PROBE||code==QCAM_ISP_FD_CAPTURE||code==QCAM_ISP_FD_CAPTURE_HALF||code==QCAM_ISP_FD_CAPTURE_EXACT||code==QCAM_ISP_FD_CAPTURE_BYTE||code==QCAM_ISP_FD_CAPTURE_UNCACHED||code==QCAM_ISP_FD_CAPTURE_LOW||code==QCAM_ISP_FD_CAPTURE_OFFSET||code==QCAM_ISP_FD_CAPTURE_CONSTANT||code==QCAM_ISP_FD_CAPTURE_CHROMA||code==QCAM_ISP_FD_CAPTURE_CST_BIAS||code==QCAM_ISP_FD_CAPTURE_COMPAND||code==QCAM_ISP_FD_CAPTURE_GAMMA||code==QCAM_ISP_FD_CAPTURE_CC_BYPASS||code==QCAM_ISP_FD_CAPTURE_BLS_BYPASS||code==QCAM_ISP_FD_CAPTURE_WB_BYPASS||code==QCAM_ISP_FD_CAPTURE_LUMA_BIAS||code==QCAM_ISP_FD_CAPTURE_BDS2||code==QCAM_ISP_FD_CAPTURE_GTM||code==QCAM_ISP_FD_CAPTURE_GTM_GAMMA||code==QCAM_ISP_FD_CAPTURE_GTM_GAMMA_BDS2||code==QCAM_ISP_FD_CAPTURE_CB_LUMA||code==QCAM_ISP_FD_CAPTURE_INVERSE_LUMA||code==QCAM_ISP_FD_CAPTURE_NATIVE_LUMA_BIAS||code==QCAM_ISP_FD_CAPTURE_POSITIVE_GREEN||code==QCAM_ISP_FD_CAPTURE_NEGATIVE_GREEN||code==QCAM_ISP_FD_CAPTURE_PRECISION_CHAIN||code==QCAM_ISP_FD_CAPTURE_PRECISION_CHAIN_BDS2||code==QCAM_ISP_FD_CAPTURE_LUMA_CLAMP||code==QCAM_ISP_FD_CAPTURE_ZERO_CLAMP||code==QCAM_ISP_FD_CAPTURE_CST_BYPASS||code==QCAM_ISP_FD_CAPTURE_COHERENT||code==QCAM_ISP_FD_CAPTURE_CST_16BIT||code==QCAM_ISP_FD_CAPTURE_CST_14BIT||code==QCAM_ISP_FD_CAPTURE_COMMON_BUFFER||code==QCAM_ISP_FD_CAPTURE_NATIVE_DMI64||code==QCAM_ISP_FD_CAPTURE_OFFSET128) {
        QCAM_ISP_FD_STATE *state;
        if(code==QCAM_ISP_FD_CAPTURE_ANDROID_DMA&&(c->Sensor||c->StreamFile||c->IspStreamFile||c->IspAssist||c->IspRoute.domain)){status=STATUS_DEVICE_BUSY;goto done;}
        BOOLEAN lutProbe=code==QCAM_ISP_FD_LUT_PROBE;
        BOOLEAN pair=code==QCAM_ISP_FD_CAPTURE_PIANO_PAIR;
        BOOLEAN capture=code!=QCAM_ISP_FD_PROBE&&!lutProbe;
        ULONG capacity=sizeof(*state)+(capture?QCAM_ISP_FD_BYTES*(pair?2u:1u):0);
        if(input){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,capacity,(PVOID *)&state,NULL);if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
        if(code!=QCAM_ISP_FD_CAPTURE_ANDROID_DMA&&c->IspStreamFile&&!c->ReceiverVerified) {
            status=IspPreviewReceiver(c);
            if(!NT_SUCCESS(status))goto done;
        }
        IspFdCapture(c,request,code,state,TRUE,&bytes,NULL);

        status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_ISP_GAMMA_PROBE) {
        QCAM_ISP_GAMMA_STATE *state;
        if(input||output!=sizeof(*state)||c->StreamFile){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status))status=CamCdmGamma(c,state);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=c->CdmPending?STATUS_DEVICE_BUSY:CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;
        c->Diag.Status=status;
        if(state->Size==sizeof(*state)){state->Status=(ULONG)status;bytes=sizeof(*state);status=STATUS_SUCCESS;}
        goto done;
    }
    if(code==QCAM_ISP_PIXEL_PROBE) {
        QCAM_ISP_PIXEL_STATE *state;
        if(input||output!=sizeof(*state)||c->StreamFile){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));
        c->ProbeLimit=0;c->PipelineLimit=1;
        status=CamPowerOn(c);
        if(NT_SUCCESS(status))status=CamBusOn(c);
        if(NT_SUCCESS(status))status=CamIspPixelCheck(c,state);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;
        c->Diag.Status=status;
        if(state->Size==sizeof(*state)){state->Status=(ULONG)status;bytes=sizeof(*state);status=STATUS_SUCCESS;}
        goto done;
    }
    if(code==QCAM_ISP_INPUT_PROBE) {
        QCAM_ISP_INPUT_STATE *state;
        if(input||output!=sizeof(*state)||c->StreamFile){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));
        c->ProbeLimit=0;c->PipelineLimit=1;
        status=CamPowerOn(c);
        if(NT_SUCCESS(status))status=CamBusOn(c);
        if(NT_SUCCESS(status))status=CamIspInputCheck(c,state);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;
        c->Diag.Status=status;
        if(state->Size==sizeof(*state)){state->Status=(ULONG)status;bytes=sizeof(*state);status=STATUS_SUCCESS;}
        goto done;
    }
    if(code==QCAM_ISP_PROBE) {
        QCAM_ISP_STATE *state;
        if(input||output!=sizeof(*state)||c->StreamFile){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);if(!NT_SUCCESS(status))goto done;
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status)) {
            RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
            for(ULONG i=0;i<RTL_NUMBER_OF(CamIspCsidRegs);i++)state->Csid[i]=CamRead(c->Base[CamCsid],CamIspCsidRegs[i]);
            for(ULONG i=0;i<RTL_NUMBER_OF(CamIspTfeRegs);i++)state->Tfe[i]=CamRead(c->Base[CamTfe],CamIspTfeRegs[i]);
        }
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;
        if(NT_SUCCESS(status))bytes=sizeof(*state);
        c->Diag.Status=status;goto done;
    }
    if(code==CTL_CODE(FILE_DEVICE_UNKNOWN,0x995,METHOD_BUFFERED,FILE_READ_ACCESS|FILE_WRITE_ACCESS)) {
        ULONG *out;
        if(input||output!=64*sizeof(ULONG)||c->StreamFile||c->Powered||c->DmaActive||c->RxActive||c->IspFdOwned||
           c->ScmPending||c->CdmPending||c->TbuPending||c->CrmPending){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,64*sizeof(ULONG),(PVOID *)&out,NULL);
        if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(out,64*sizeof(ULONG));
        c->ProbeLimit=0;c->PipelineLimit=1;
        status=CamPowerOn(c);
        if(NT_SUCCESS(status))status=CamBusOn(c);
        if(NT_SUCCESS(status))status=CamEnsureStaticQos(c);
        if(NT_SUCCESS(status)) {
            const ULONG nocOff[]={
                0x4008,0x4020,0x4024,0x4e08,
                0x4088,0x40a0,0x40a4,0x4e88,
                0x4108,0x4120,0x4124,0x4f08,
                0x4188,0x41a0,0x41a4,0x4f88,
                0x5408,0x240,0x248,0x280,0x288,0x290,0x4790,0x4798,0x47a0
            };
            for(ULONG i=0;i<RTL_NUMBER_OF(nocOff);i++)out[i]=CamRead(c->Base[CamNoc],nocOff[i]);
            out[25]=CamRead(c->Base[CamCpas],0x1c);
            out[26]=CamRead(c->Base[CamCpas],0xdc);
            PHYSICAL_ADDRESS pa;pa.QuadPart=0x017d0000ULL;
            PUCHAR mdp=MmMapIoSpaceEx(pa,0x1000,PAGE_READWRITE|PAGE_NOCACHE);
            if(mdp){out[27]=CamRead(mdp,0);out[28]=CamRead(mdp,0xc00);out[29]=CamRead(mdp,0xc08);MmUnmapIoSpace(mdp,0x1000);}
        }
        out[61]=(ULONG)status;
        NTSTATUS stopped=CamCaptureStop(c);out[62]=(ULONG)stopped;
        NTSTATUS off=NT_SUCCESS(stopped)?CamPowerOff(c):STATUS_DEVICE_BUSY;out[63]=(ULONG)off;
        c->PipelineLimit=0;bytes=64*sizeof(ULONG);status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_JPEG_DMA_CONTROL) {
        QCAM_JPEG_DMA_CONTROL_STATE *state;
        if(c->Powered||c->BusOn||c->StreamFile||c->IspStreamFile||c->DmaActive||c->RxActive||c->IspFdOwned||
           c->CdmPending||c->ScmPending||c->CrmPending||c->TbuPending||c->JpegPending||c->JpegOwned||
           c->FrameContextOwned||c->FrameRouteOwned||c->FrameDomain||c->IspRoute.domain||c->Faulted){status=STATUS_DEVICE_BUSY;goto done;}
        if(input||output!=sizeof(*state)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
        status=CamJpegDmaControl(c,state);QCAM_DIAG diag=c->Diag;
        state->StopStatus=(ULONG)CamCaptureStop(c);
        state->PowerStatus=NT_SUCCESS((NTSTATUS)state->StopStatus)?(ULONG)CamPowerOff(c):(ULONG)STATUS_DEVICE_BUSY;
        if(NT_SUCCESS(status))status=(NTSTATUS)state->StopStatus;
        if(NT_SUCCESS(status))status=(NTSTATUS)state->PowerStatus;
        c->JpegPack.StopStatus=state->StopStatus;c->JpegPack.PowerStatus=state->PowerStatus;c->JpegPack.Status=(ULONG)status;
        state->Status=(ULONG)status;state->Jpeg=c->JpegPack;
        c->Diag=diag;c->Diag.Status=status;bytes=sizeof(*state);status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_JPEG_DMA_PACK||code==QCAM_JPEG_DMA_PAIR_PACK) {
        QCAM_JPEG_DMA_PACK_STATE *state;
        if(c->Powered||c->BusOn||c->StreamFile||c->DmaActive||c->RxActive||c->IspFdOwned||c->CdmPending||
           c->ScmPending||c->CrmPending||c->TbuPending||c->JpegPending||c->JpegOwned||c->FrameContextOwned){status=STATUS_DEVICE_BUSY;goto done;}
        if(input){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state)+(code==QCAM_JPEG_DMA_PAIR_PACK?QCAM_ISP_FD_BYTES:73728),(PVOID *)&state,NULL);
        if(!NT_SUCCESS(status))goto done;
        status=CamJpegDmaPack(c,code==QCAM_JPEG_DMA_PAIR_PACK);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        c->JpegPack.StopStatus=(ULONG)stopped;
        NTSTATUS off=NT_SUCCESS(stopped)?CamPowerOff(c):STATUS_DEVICE_BUSY;
        c->JpegPack.PowerStatus=(ULONG)off;
        if(NT_SUCCESS(status))status=stopped;
        if(NT_SUCCESS(status))status=off;
        c->JpegPack.Status=(ULONG)status;RtlCopyMemory(state,&c->JpegPack,sizeof(*state));bytes=sizeof(*state);
        if(NT_SUCCESS(status)){RtlCopyMemory(state+1,(PUCHAR)c->Frame+QCAM_FRAME_BYTES,state->ImageBytes);bytes+=state->ImageBytes;}
        c->Diag=diag;c->Diag.Status=status;status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_JPEG_DMA_QUERY) {
        QCAM_JPEG_DMA_STATE *state;
        if(input||c->StreamFile||c->DmaActive||c->RxActive||c->IspFdOwned||c->CdmPending||
           c->ScmPending||c->CrmPending||c->TbuPending||c->FrameContextOwned){status=STATUS_DEVICE_BUSY;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
        c->ProbeLimit=0;c->PipelineLimit=0;
        status=CamPowerOn(c);
        if(NT_SUCCESS(status)){state->Stage|=1;status=CamBusOn(c);}
        if(NT_SUCCESS(status)){state->Stage|=2;status=CamJpegClocksOn(c,state);}
        if(NT_SUCCESS(status)){state->Stage|=4;status=CamJpegDmaRead(c,state);}
        if(NT_SUCCESS(status))state->Stage|=8;
        QCAM_DIAG diag=c->Diag;state->Status=(ULONG)status;
        state->StopStatus=(ULONG)CamCaptureStop(c);
        if(NT_SUCCESS((NTSTATUS)state->StopStatus))state->PowerStatus=(ULONG)CamPowerOff(c);
        else state->PowerStatus=(ULONG)STATUS_DEVICE_BUSY;
        c->Diag=diag;c->Diag.Status=status;c->PipelineLimit=0;
        bytes=sizeof(*state);status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_HAL_INPUT_MAPPINGS) {
        QCAM_HAL_INPUT_STATE *state;
        if(input||output!=sizeof(*state)||c->StreamFile||c->Powered||c->DmaActive||c->RxActive||c->IspFdOwned||
           c->ScmPending||c->CdmPending||c->TbuPending||c->CrmPending){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
        state->QueryStatus=(ULONG)STATUS_NOT_SUPPORTED;
        DMA_IOMMU_INTERFACE iface={0};INPUT_MAPPING_ELEMENT mappings[64]={0};
        status=IoGetIommuInterface(DMA_IOMMU_INTERFACE_VERSION_1,&iface);
        state->InterfaceStatus=(ULONG)status;state->InterfaceVersion=iface.Version;
        if(NT_SUCCESS(status)) {
            status=STATUS_NOT_SUPPORTED;
            if(iface.Version==DMA_IOMMU_INTERFACE_VERSION_1&&iface.QueryInputMappings) {
                status=iface.QueryInputMappings(WdfDeviceWdmGetPhysicalDevice(c->Device),mappings,sizeof(mappings),&state->RequiredBytes);
                state->QueryStatus=(ULONG)status;
                if(NT_SUCCESS(status)) {
                    if(!state->RequiredBytes||state->RequiredBytes>sizeof(mappings)||state->RequiredBytes%sizeof(mappings[0]))status=STATUS_DATA_ERROR;
                    else {
                        state->Count=state->RequiredBytes/sizeof(mappings[0]);
                        for(ULONG i=0;i<state->Count;i++)state->InputId[i]=mappings[i].InputMappingId;
                    }
                }
            }
        }
        state->Status=(ULONG)status;c->Diag.Status=status;
        bytes=sizeof(*state);status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_TBU_SCM_QUERY) {
        QCAM_TBU_SCM_STATE *state;
        if(input||output!=sizeof(*state)||c->StreamFile||c->Powered||c->DmaActive||c->RxActive||c->IspFdOwned||
           c->ScmPending||c->CdmPending||c->TbuPending||c->CrmPending){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
        state->Direct.Size=sizeof(state->Direct);state->Direct.Abi=QCAM_ABI;
        state->Direct.Status=state->StopStatus=state->PowerStatus=(ULONG)STATUS_DEVICE_NOT_READY;
        c->ProbeLimit=0;c->PipelineLimit=1;
        status=CamPowerOn(c);
        if(NT_SUCCESS(status)&&!CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe]))status=STATUS_DEVICE_BUSY;
        if(NT_SUCCESS(status))status=CamBusOn(c);
        if(NT_SUCCESS(status)) {
            PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquire(&guard,TRUE);
            if(status==STATUS_SUCCESS) {
                status=CamTbuBootRead(c->Base[CamHfTbu],c->Base[CamSfTbu],&state->Direct);
                NTSTATUS released=PlatformLockRelease(&guard);
                if(NT_SUCCESS(status))status=released;
            }
            state->Direct.Status=(ULONG)status;
        }
        if(NT_SUCCESS(status))status=CamScmTbuRead(c,state);
        QCAM_DIAG diag=c->Diag;state->Status=(ULONG)status;
        state->StopStatus=(ULONG)CamCaptureStop(c);
        if(NT_SUCCESS((NTSTATUS)state->StopStatus))state->PowerStatus=(ULONG)CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=(NTSTATUS)state->StopStatus;
        if(NT_SUCCESS(status))status=(NTSTATUS)state->PowerStatus;
        c->Diag.Status=status;bytes=sizeof(*state);status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_TBU_BOOT_QUERY) {
        QCAM_TBU_BOOT_STATE *state;
        if(input||output!=sizeof(*state)||c->StreamFile||c->Powered||c->DmaActive||c->RxActive||c->IspFdOwned||
           c->ScmPending||c->CdmPending||c->TbuPending||c->CrmPending){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(!NT_SUCCESS(status))goto done;
        RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
        state->StopStatus=state->PowerStatus=(ULONG)STATUS_DEVICE_NOT_READY;
        c->ProbeLimit=0;c->PipelineLimit=1;
        status=CamPowerOn(c);
        if(NT_SUCCESS(status)&&!CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe]))status=STATUS_DEVICE_BUSY;
        if(NT_SUCCESS(status))status=CamBusOn(c);
        if(NT_SUCCESS(status)) {
            PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquire(&guard,TRUE);
            if(status==STATUS_SUCCESS) {
                status=CamTbuBootRead(c->Base[CamHfTbu],c->Base[CamSfTbu],state);
                NTSTATUS released=PlatformLockRelease(&guard);
                if(NT_SUCCESS(status))status=released;
            }
        }
        QCAM_DIAG diag=c->Diag;state->Status=(ULONG)status;
        state->StopStatus=(ULONG)CamCaptureStop(c);
        if(NT_SUCCESS((NTSTATUS)state->StopStatus))state->PowerStatus=(ULONG)CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=(NTSTATUS)state->StopStatus;
        if(NT_SUCCESS(status))status=(NTSTATUS)state->PowerStatus;
        c->Diag.Status=status;bytes=sizeof(*state);status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_TBU_PROBE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status)) {
            const ULONG regions[]={CamHfTbu,CamSfTbu};
            for(ULONG n=0;n<2;n++) {
                PUCHAR base=c->Base[regions[n]];
                for(ULONG i=0;i<RTL_NUMBER_OF(CamTbuTraceRegs);i++)
                    c->Trace.Tbu[n][i]=i?CamRead64(base,CamTbuTraceRegs[i]):CamRead(base,0);
            }
            c->Diag.Step=167;c->Diag.Region=CamHfTbu;c->Diag.Offset=0;
            c->Diag.Mask=MAXULONG;c->Diag.Observed=(ULONG)c->Trace.Tbu[0][0];
        }
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_CLOCK_MEASURE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status))status=CamMeasureClocks(c);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_ISP_NOC_CLEAR_MATCHED) {
        QCAM_NOC_CLEAR_OPTIONS *source;
        if(input!=sizeof(*source)||output||c->StreamFile||c->DmaActive||c->RxActive||
           c->IspFdOwned||c->ScmPending||c->CdmPending||c->TbuPending||c->CrmPending){status=STATUS_DEVICE_BUSY;goto done;}
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*source),(PVOID *)&source,NULL);
        if(!NT_SUCCESS(status))goto done;
        QCAM_NOC_CLEAR_OPTIONS options=*source;
        if(options.Size!=sizeof(options)||options.Abi!=QCAM_ABI||options.Control>1||options.Words[0]!=1){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS capture={sizeof(capture),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&capture);
        if(NT_SUCCESS(status))status=CamIspNocClearMatched(c->Base[CamNoc],&options);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        if(!NT_SUCCESS(status))c->Diag=diag;
        if(NT_SUCCESS(status))status=stopped;
        c->PipelineLimit=0;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_PREPARE_RELEASE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);
        if(NT_SUCCESS(status))c->PipelineLimit=0;goto done;
    }
    if(code==QCAM_NOC_REGISTERS) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        if(c->Powered){status=CamNocRegisters(c);c->Diag.Status=status;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status))status=CamNocRegisters(c);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_SCM_NOC_FAULTS||code==QCAM_SCM_NOC_FAULTS32||code==QCAM_CAMERA_BUS_PROBE||code==QCAM_FRAME_ROUTE_PROBE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status))status=code==QCAM_FRAME_ROUTE_PROBE?CamFrameRoutePrepare(c):code==QCAM_CAMERA_BUS_PROBE?CamCameraBusProbe(c):
            code==QCAM_SCM_NOC_FAULTS32?CamScmNocFaults32(c):CamScmNocFaults(c);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_BUS_SNAPSHOT) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        if(!c->Powered||!c->BusOn){status=STATUS_DEVICE_NOT_READY;goto done;}
        if(c->ScmPending||c->CdmPending||c->TbuPending||c->CrmPending||c->RxActive||c->DmaActive){status=STATUS_DEVICE_BUSY;goto done;}
        CamBusSnapshot(c);status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_SCM_QOS_SMART||code==QCAM_SCM_QOS_RDI||code==QCAM_SCM_QOS_CDM) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status)){status=code==QCAM_SCM_QOS_CDM?CamScmQosCdm(c):code==QCAM_SCM_QOS_RDI?CamScmQosRdi(c):CamScmQosSmart(c);c->Diag.Status=status;goto done;}
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_MNOC_PROBE||code==QCAM_MNOC_QOS_HOLD) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status))status=CamMnocQos(c,code==QCAM_MNOC_QOS_HOLD);
        if(code==QCAM_MNOC_QOS_HOLD&&NT_SUCCESS(status)){c->Diag.Status=status;goto done;}
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_TBU_TRANSLATE||code==QCAM_FRAME_TRANSLATE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status))status=code==QCAM_FRAME_TRANSLATE?CamFrameTranslate(c):CamCdmTranslate(c);
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_CDM_CONFIG||code==QCAM_CDM_FETCH||code==QCAM_CDM_PREPARE||code==QCAM_CDM_PREPARE_HOLD) {
        ULONG limit=4;
        if(output||(input&&((code!=QCAM_CDM_PREPARE&&code!=QCAM_CDM_PREPARE_HOLD)||input!=sizeof(ULONG)))){status=STATUS_INVALID_PARAMETER;goto done;}
        if(input) {
            ULONG *p;status=WdfRequestRetrieveInputBuffer(request,sizeof(*p),(PVOID *)&p,NULL);
            if(!NT_SUCCESS(status))goto done;
            limit=*p;if(limit<1||limit>4){status=STATUS_INVALID_PARAMETER;goto done;}
        }
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status))status=code==QCAM_CDM_CONFIG?CamCdmConfigure(c):code==QCAM_CDM_FETCH?CamCdmFetch(c):CamCdmPrepare(c,limit);
        if(code==QCAM_CDM_PREPARE_HOLD&&NT_SUCCESS(status)){c->Diag.Status=status;goto done;}
        QCAM_DIAG diag=c->Diag;NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;c->PipelineLimit=0;
        if(NT_SUCCESS(status))status=stopped;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_CDM_PROBE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;status=CamPowerOn(c);
        if(NT_SUCCESS(status)) {
            for(ULONG i=0;i<RTL_NUMBER_OF(CamCdmTraceRegs);i++)c->Trace.Cdm[i]=CamRead(c->Base[CamCdm],CamCdmTraceRegs[i]);
            c->Diag.Step=160;c->Diag.Region=CamCdm;c->Diag.Offset=0;c->Diag.Observed=c->Trace.Cdm[0];
            if(!c->Trace.Cdm[0]||c->Trace.Cdm[0]==MAXULONG)status=STATUS_REVISION_MISMATCH;
        }
        QCAM_DIAG diag=c->Diag;NTSTATUS off=CamPowerOff(c);c->Diag=diag;
        if(NT_SUCCESS(status))status=off;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_SCM_WAITQ_PROBE||code==QCAM_SCM_WAITQ_CONTEXT) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        status=code==QCAM_SCM_WAITQ_PROBE?CamScmWaitqProbe(c):CamScmWaitqContext(c);goto done;
    }
    if(code==QCAM_SCM_CONTINUE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        status=CamScmContinue(c);goto done;
    }
    if(code==QCAM_SCM_PROBE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        status=CamScmProbe(c);goto done;
    }
    if(code==QCAM_SCM_IO_PROBE) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;status=CamPowerOn(c);
        if(NT_SUCCESS(status))status=CamScmIoProbe(c);
        QCAM_DIAG diag=c->Diag;NTSTATUS off=CamPowerOff(c);c->Diag=diag;
        if(NT_SUCCESS(status))status=off;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_SCM_QOS_PROBE||code==QCAM_SCM_QOS_DIAGNOSTIC||code==QCAM_SCM_QOS_RAW) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        if(c->ScmPending||c->CdmPending||c->TbuPending||c->CrmPending||c->DmaActive||c->RxActive||c->FrameRouteOwned){status=STATUS_DEVICE_BUSY;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=1;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,1000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status))status=code==QCAM_SCM_QOS_RAW?CamScmQosRaw(c):
            code==QCAM_SCM_QOS_DIAGNOSTIC?CamScmQosDiagnostic(c):CamScmQos(c);
        if(code==QCAM_SCM_QOS_RAW){c->Diag.Status=status;goto done;}
        if(c->Powered&&!c->ScmPending)CamBusSnapshot(c);
        QCAM_DIAG diag=c->Diag;
        NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);
        c->Diag=diag;
        if(NT_SUCCESS(status))status=stopped;c->PipelineLimit=0;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_DMA_ROUTES) {
        QCAM_DMA_ROUTE_INFO *routes;
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*routes),(PVOID *)&routes,NULL);
        if(NT_SUCCESS(status)) {
            RtlZeroMemory(routes,sizeof(*routes));routes->Size=sizeof(*routes);routes->Abi=QCAM_ABI;
            PUCHAR b=c->Base[CamSmmu];routes->Id0=CamRead(b,0x20);routes->Id1=CamRead(b,0x24);routes->Global=CamRead(b,0);
            routes->FaultStatus=CamRead(b,0x48);
            for(ULONG i=0;i<3;i++)routes->FaultSyndrome[i]=CamRead(b,0x50+i*4);
            if(!(routes->Id0&(1u<<27))||(routes->Id0&0x100))status=STATUS_NOT_SUPPORTED;
            else {
                routes->Count=min(routes->Id0&255,RTL_NUMBER_OF(routes->Smr));
                for(ULONG i=0;i<routes->Count;i++) {
                    routes->Smr[i]=CamRead(b,0x800+4*i);routes->S2cr[i]=CamRead(b,0xc00+4*i);
                    ULONG bank=routes->S2cr[i]&255;
                    if((routes->Smr[i]&0x80000000u)&&!(routes->S2cr[i]&0x30000)&&
                       bank<(routes->Id1&255)&&!(routes->Id1&0x80000000u)) {
                        ULONG context=1u<<(((routes->Id1>>28)&7)+1);
                        if(context*4096+bank*4096<Sizes[CamSmmu]) {
                            routes->Cbar[i]=CamRead(b,0x1000+4*bank);
                            routes->Sctlr[i]=CamRead(b,context*4096+bank*4096);
                        }
                    }
                }
                bytes=sizeof(*routes);
            }
        }
        goto done;
    }
    if(code==QCAM_ISP_TUNING) {
        QCAM_ISP_TUNING_OPTIONS *o;
        if(input) {
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(!NT_SUCCESS(status))goto done;
            if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||
               o->Red<16||o->Red>2048||o->Green<16||o->Green>2048||o->Blue<16||o->Blue>2048||
               o->FocusPosition<QCAM_FOCUS_MIN||o->FocusPosition>QCAM_FOCUS_MAX) {status=STATUS_INVALID_PARAMETER;goto done;}
            if(c->Sensor||c->StreamFile||c->DmaActive||c->RxActive||c->IspFdOwned||c->JpegOwned||c->JpegPending) {status=STATUS_DEVICE_BUSY;goto done;}
            c->IspTuning=*o;c->IspTuning.AppliedPosition=MAXULONG;
            c->IspTuning.ApplyStatus=(ULONG)STATUS_PENDING;c->IspTuning.ApplyCount=0;status=STATUS_SUCCESS;
        } else {
            status=WdfRequestRetrieveOutputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(!NT_SUCCESS(status))goto done;
            *o=c->IspTuning;o->Size=sizeof(*o);o->Abi=QCAM_ABI;bytes=sizeof(*o);
        }
        goto done;
    }
    if(code==QCAM_EXPOSURE) {
        QCAM_EXPOSURE_OPTIONS *source;
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*source),(PVOID *)&source,NULL);
        if(!NT_SUCCESS(status))goto done;
        QCAM_EXPOSURE_OPTIONS o=*source;
        if(input!=sizeof(o)||o.Size!=sizeof(o)||o.Abi!=QCAM_ABI||!o.Lines||o.Lines>0x1d68-48||o.Gain>0x3fff){status=STATUS_INVALID_PARAMETER;goto done;}
        c->Info.Exposure=o.Lines;c->Info.Gain=o.Gain;status=STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_PROBE||code==QCAM_PLATFORM_PROBE) {
        c->ProbeLimit=0;
        if(code==QCAM_PROBE&&input){status=STATUS_INVALID_PARAMETER;goto done;}
        if(code==QCAM_PLATFORM_PROBE) {
            QCAM_PROBE_OPTIONS *o;
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(!NT_SUCCESS(status))goto done;
            if(input!=sizeof(*o)||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||!o->Limit||o->Limit>10){status=STATUS_INVALID_PARAMETER;goto done;}
            c->ProbeLimit=o->Limit;
        }
        status=CamPowerOn(c);QCAM_DIAG diag=c->Diag;NTSTATUS off=CamPowerOff(c);
        if(!NT_SUCCESS(status)||NT_SUCCESS(off))c->Diag=diag;c->ProbeLimit=0;
        if(NT_SUCCESS(status))status=off;c->Info.Status=status;c->Diag.Status=status;goto done;
    }
    if(code==QCAM_CAPTURE_RAW_NOC||code==QCAM_CAPTURE||code==QCAM_CAPTURE_PDAF||code==QCAM_CAPTURE_DIAGNOSTIC||code==QCAM_CAPTURE_FRAME_DIAGNOSTIC||code==QCAM_CAPTURE_AUTO_DIAGNOSTIC||code==QCAM_CAPTURE_PREFETCH_DIAGNOSTIC||code==QCAM_CAPTURE_PRIMED_DIAGNOSTIC||code==QCAM_CAPTURE_CONTEXT_DIAGNOSTIC||code==QCAM_CAPTURE_PACKED_DIAGNOSTIC) {
        if(c->Trace.RawNoc.Owned){status=STATUS_DEVICE_BUSY;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=code==QCAM_CAPTURE_PDAF?13:code==QCAM_CAPTURE_PACKED_DIAGNOSTIC||code==QCAM_CAPTURE_RAW_NOC?12:code==QCAM_CAPTURE_CONTEXT_DIAGNOSTIC?11:code==QCAM_CAPTURE_PRIMED_DIAGNOSTIC?10:code==QCAM_CAPTURE_PREFETCH_DIAGNOSTIC?9:code==QCAM_CAPTURE_AUTO_DIAGNOSTIC?8:code==QCAM_CAPTURE_FRAME_DIAGNOSTIC?7:code==QCAM_CAPTURE_DIAGNOSTIC?6:0;
        QCAM_CAPTURE_OPTIONS *source;PVOID buffer;
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*source),(PVOID *)&source,NULL);
        if(!NT_SUCCESS(status))goto done;
        QCAM_CAPTURE_OPTIONS o=*source;
        if(input!=sizeof(o)||o.Size!=sizeof(o)||o.Abi!=QCAM_ABI||o.TimeoutMs<100||o.TimeoutMs>30000||o.SettleCount>255||o.DataRate<182400000||o.DataRate>13680000000ULL){status=STATUS_INVALID_PARAMETER;goto done;}
        if(code!=QCAM_CAPTURE&&o.TimeoutMs>1000){status=STATUS_INVALID_PARAMETER;goto done;}
        if(output<QCAM_FRAME_BYTES){status=STATUS_BUFFER_TOO_SMALL;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,QCAM_FRAME_BYTES,&buffer,NULL);
        if(!NT_SUCCESS(status))goto done;
        c->RawNocDiagnostic=code==QCAM_CAPTURE_RAW_NOC;
        status=CamCaptureStart(c,&o);
        if(NT_SUCCESS(status)) {
            status=WaitFrame(c,request,o.TimeoutMs);
            if(NT_SUCCESS(status)&&c->RawNocDiagnostic)status=CamRawNocSample(c->Base[CamNoc],&c->Trace.RawNoc,2);
        }
        QCAM_DIAG failed=c->Diag;
        NTSTATUS stopped=CamCaptureStop(c);
        if(!NT_SUCCESS(status))c->Diag=failed;
        if(NT_SUCCESS(status))status=stopped;
        if(NT_SUCCESS(status)) {
            KeMemoryBarrier();
            if(code==QCAM_CAPTURE||code==QCAM_CAPTURE_PDAF)Merge(c->Frame,code==QCAM_CAPTURE_PDAF?QCAM_PDAF_BYTES:QCAM_FRAME_BYTES,QCAM_FRAME_BYTES*2+256);
            bytes=code==QCAM_CAPTURE_PDAF?QCAM_PDAF_BYTES:QCAM_FRAME_BYTES;RtlCopyMemory(buffer,c->Frame,bytes);
            c->Info.Flags|=QCAM_FRAME_VALID;c->Info.Frames++;c->Info.Stage=10;
        }
        QCAM_DIAG diag=c->Diag;
        if(code!=QCAM_CAPTURE&&NT_SUCCESS(stopped)&&c->Powered&&c->ScmNocReadable)CamScmNocFaults(c);
        c->Diag=diag;NTSTATUS off=CamPowerOff(c);
        if(!NT_SUCCESS(status))c->Diag=diag;
        if(NT_SUCCESS(status)&&!NT_SUCCESS(off)){status=off;bytes=0;}
        c->Info.Status=status;
        c->Diag.Status=status;
        c->PipelineLimit=0;c->RawNocDiagnostic=FALSE;
    }
    if(code==QCAM_PIPELINE_PROBE) {
        QCAM_PROBE_OPTIONS *o;
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
        if(!NT_SUCCESS(status))goto done;
        if(input!=sizeof(*o)||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||!o->Limit||o->Limit>5){status=STATUS_INVALID_PARAMETER;goto done;}
        c->ProbeLimit=0;c->PipelineLimit=o->Limit;
        if(c->PipelineLimit==3)c->ReceiverVerified=FALSE;
        QCAM_CAPTURE_OPTIONS options={sizeof(options),QCAM_ABI,5000,0,4980000000ULL};
        status=CamCaptureStart(c,&options);
        if(NT_SUCCESS(status)&&c->PipelineLimit==3) {
            CamDelay(100000);CamSnapshot(c);
            if(!c->Info.Packets)status=STATUS_IO_TIMEOUT;
            else if(c->Info.CsidRxIrq&0x25fff000u)status=STATUS_DATA_ERROR;
            c->ReceiverVerified=NT_SUCCESS(status);
        }
        NTSTATUS stopped=CamCaptureStop(c);
        if(NT_SUCCESS(status))status=stopped;
        QCAM_DIAG diag=c->Diag;NTSTATUS off=CamPowerOff(c);
        if(!NT_SUCCESS(status)||NT_SUCCESS(off))c->Diag=diag;
        if(NT_SUCCESS(status))status=off;c->PipelineLimit=0;c->Info.Status=status;c->Diag.Status=status;
    }
done:
    if(bound){KeSetPriorityThread(KeGetCurrentThread(),previousPriority);KeRevertToUserGroupAffinityThread(&previousAffinity);}
    WdfWaitLockRelease(c->Lock);WdfRequestCompleteWithInformation(request,status,bytes);
}

static NTSTATUS AddDevice(WDFDRIVER driver,PWDFDEVICE_INIT init) {
    UNREFERENCED_PARAMETER(driver);
    WdfDeviceInitSetDeviceType(init,FILE_DEVICE_UNKNOWN);WdfDeviceInitSetExclusive(init,TRUE);
    WdfDeviceInitSetCharacteristics(init,FILE_DEVICE_SECURE_OPEN,FALSE);
    WDF_FILEOBJECT_CONFIG files;WDF_FILEOBJECT_CONFIG_INIT(&files,NULL,NULL,FileCleanup);
    WdfDeviceInitSetFileObjectConfig(init,&files,WDF_NO_OBJECT_ATTRIBUTES);
    UNICODE_STRING deviceName=RTL_CONSTANT_STRING(L"\\Device\\QcomCam");
    NTSTATUS status=WdfDeviceInitAssignName(init,&deviceName);if(!NT_SUCCESS(status))return status;
    UNICODE_STRING security=RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    status=WdfDeviceInitAssignSDDLString(init,&security);if(!NT_SUCCESS(status))return status;
    WDF_PNPPOWER_EVENT_CALLBACKS p;WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&p);
    p.EvtDevicePrepareHardware=Prepare;p.EvtDeviceReleaseHardware=Release;p.EvtDeviceD0Entry=Start;p.EvtDeviceD0Exit=Stop;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&p);
    WDF_OBJECT_ATTRIBUTES a;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,CAM);
    a.ExecutionLevel=WdfExecutionLevelPassive;a.SynchronizationScope=WdfSynchronizationScopeNone;a.EvtCleanupCallback=Cleanup;
    WDFDEVICE device;status=WdfDeviceCreate(&init,&a,&device);if(!NT_SUCCESS(status))return status;
    CAM *c=CamContext(device);c->Device=device;
    c->Info.Size=sizeof(QCAM_INFO);c->Info.Abi=QCAM_ABI;c->Info.Width=QCAM_WIDTH;c->Info.Height=QCAM_HEIGHT;
    c->Info.Stride=QCAM_STRIDE;c->Info.FrameBytes=QCAM_FRAME_BYTES;c->Info.Exposure=1000;c->Info.Gain=0x1334;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);a.ParentObject=device;
    status=WdfWaitLockCreate(&a,&c->Lock);if(!NT_SUCCESS(status))return status;
    UNICODE_STRING name=RTL_CONSTANT_STRING(L"\\DosDevices\\qcom-cam");
    status=WdfDeviceCreateSymbolicLink(device,&name);if(!NT_SUCCESS(status))return status;
    static const GUID bus={0x83e80906,0x5a57,0x4e38,{0xa9,0x00,0x87,0x50,0x09,0x06,0x00,0x02}};
    PNP_BUS_INFORMATION information={bus,PNPBus,0};WdfDeviceSetBusInformationForChildren(device,&information);
    static const PCWSTR ids[]={L"QCOM\\IMX906",L"QCOM\\IMX355",L"QCOM\\OV02B10",L"QCOM\\IMX471"};
    static const PCWSTR descriptions[]={L"Sony IMX906 Main Camera",L"Sony IMX355 Ultrawide Camera",L"OmniVision OV02B10 Macro Camera",L"Sony IMX471 Front Camera"};
    for(ULONG index=0;index<RTL_NUMBER_OF(ids);index++) {
        PWDFDEVICE_INIT childInit=WdfPdoInitAllocate(device);if(!childInit)return STATUS_INSUFFICIENT_RESOURCES;
        UNICODE_STRING id,instance=RTL_CONSTANT_STRING(L"0"),description,location=RTL_CONSTANT_STRING(L"OnePlus Ace 5 Pro");
        RtlInitUnicodeString(&id,ids[index]);RtlInitUnicodeString(&description,descriptions[index]);
        status=WdfPdoInitAssignDeviceID(childInit,&id);
        if(NT_SUCCESS(status))status=WdfPdoInitAddHardwareID(childInit,&id);
        if(NT_SUCCESS(status))status=WdfPdoInitAssignInstanceID(childInit,&instance);
        if(NT_SUCCESS(status))status=WdfPdoInitAddDeviceText(childInit,&description,&location,0x409);
        if(!NT_SUCCESS(status)){WdfDeviceInitFree(childInit);return status;}
        WdfPdoInitSetDefaultLocale(childInit,0x409);
        WDFDEVICE child;status=WdfDeviceCreate(&childInit,WDF_NO_OBJECT_ATTRIBUTES,&child);
        if(!NT_SUCCESS(status)){if(childInit)WdfDeviceInitFree(childInit);return status;}
        status=WdfFdoAddStaticChild(device,child);if(!NT_SUCCESS(status)){WdfObjectDelete(child);return status;}
    }
    WDF_IO_QUEUE_CONFIG q;WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q,WdfIoQueueDispatchSequential);q.EvtIoDeviceControl=Control;
    return WdfIoQueueCreate(device,&q,WDF_NO_OBJECT_ATTRIBUTES,NULL);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING registry) {
    WDF_DRIVER_CONFIG config;WDF_DRIVER_CONFIG_INIT(&config,AddDevice);
    return WdfDriverCreate(object,registry,WDF_NO_OBJECT_ATTRIBUTES,&config,WDF_NO_HANDLE);
}
