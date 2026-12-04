#include <ntifs.h>
#include "cam.h"
#include "csid-commit.h"
#include "dma-address.h"
#include "raw-stats.h"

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
    0x15000000,0x0f100000,0x0c400000,0x0c42d000,0x0c440000,0x0c500000,0x16520000,0x81c60000,0x0adcb000,0x017d2000,0x017d1000,0x01780000,0x0ac7c000,0x0adab000,0x0adaf000,0x0adb1000};
static const ULONG Sizes[]={0x100000,0x20000,0x6000,0x1000,0x2000,0x3000,0x10000,0x1000,0x9000,
    0x100000,0x100000,0x3000,0x4000,0x80000,0x400000,0x10000,0x20000,0x5000,0x1000,0x1000,0x5b800,0x1000,0x2000,0x2000,0x2000};
C_ASSERT(RTL_NUMBER_OF(Bases)==CamRegionCount);
C_ASSERT(RTL_NUMBER_OF(Sizes)==CamRegionCount);

static BOOLEAN Dedicated(ULONG region) {return region>=CamCc&&region<=CamNoc;}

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
        c->Base[n]=MmMapIoSpaceEx(address,Sizes[n],(n==CamDb||n==CamSmmu?PAGE_READONLY:PAGE_READWRITE)|PAGE_NOCACHE);
        if(!c->Base[n])return STATUS_INSUFFICIENT_RESOURCES;
    }

    const ULONG selectedRegions[]={CamCsid,CamTfe};
    const ULONG selectedBases[]={0x0ad2d000,0x0aca6000};
    for(ULONG i=0;i<RTL_NUMBER_OF(selectedRegions);i++) {
        ULONG region=selectedRegions[i];
        MmUnmapIoSpace(c->Base[region],Sizes[region]);c->Base[region]=NULL;
        PHYSICAL_ADDRESS selected;selected.QuadPart=selectedBases[i];
        c->Base[region]=MmMapIoSpaceEx(selected,Sizes[region],PAGE_READWRITE|PAGE_NOCACHE);
        if(!c->Base[region])return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS StopRawGpu(CAM *c) {
    if(c->RawGpuLeased||c->RawGpuMapped){c->RawGpuStopPending=TRUE;return STATUS_DEVICE_BUSY;}
    WDFFILEOBJECT owner=c->RawGpuOwner;
    NTSTATUS status=CamFlashStop(c);if(NT_SUCCESS(status))status=CamCaptureStop(c);
    if(NT_SUCCESS(status))status=CamPowerOff(c);
    c->Info.Status=status;
    if(NT_SUCCESS(status)) {
        c->StreamFile=NULL;c->RawGpuOwner=NULL;c->RawGpuStopPending=FALSE;
        c->RawGpuStream=FALSE;
        if(owner)WdfObjectDereference(owner);
    } else {c->StreamFile=owner;c->RawGpuStopPending=TRUE;c->Faulted=TRUE;}
    return status;
}

static NTSTATUS Release(WDFDEVICE device,WDFCMRESLIST resources) {
    UNREFERENCED_PARAMETER(resources);CAM *c=CamContext(device);
    InterlockedExchange(&c->Online,0);WdfWaitLockAcquire(c->Lock,NULL);
    NTSTATUS status=c->RawGpuOwner?StopRawGpu(c):CamCaptureStop(c);
    if(NT_SUCCESS(status))status=CamPowerOff(c);
    CamDmaFree(c);
    if(NT_SUCCESS(status)&&!c->DmaActive&&!c->ScmPending&&!c->CrmPending&&!c->TbuPending&&!c->FrameDomain)
        for(ULONG i=0;i<CamRegionCount;i++)if(c->Base[i]){MmUnmapIoSpace(c->Base[i],Sizes[i]);c->Base[i]=NULL;}
    WdfWaitLockRelease(c->Lock);return status;
}

static NTSTATUS Start(WDFDEVICE device,WDF_POWER_DEVICE_STATE previous) {
    UNREFERENCED_PARAMETER(previous);CAM *c=CamContext(device);
    if(c->Faulted||c->DmaActive||c->TbuPending||c->FrameDomain)return STATUS_DEVICE_HARDWARE_ERROR;
    InterlockedExchange(&c->Online,1);return STATUS_SUCCESS;
}

static NTSTATUS Stop(WDFDEVICE device,WDF_POWER_DEVICE_STATE next) {
    UNREFERENCED_PARAMETER(next);CAM *c=CamContext(device);
    InterlockedExchange(&c->Online,0);WdfWaitLockAcquire(c->Lock,NULL);
    NTSTATUS status=c->RawGpuOwner?StopRawGpu(c):CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);
    WdfWaitLockRelease(c->Lock);return status;
}

static VOID Cleanup(WDFOBJECT object) {
    CAM *c=CamContext(object);CamDmaFree(c);
    if(!c->DmaActive&&!c->TbuPending&&!c->FrameDomain&&c->PowerState){ExFreePoolWithTag(c->PowerState,'pCcQ');c->PowerState=NULL;}
}

static VOID FileCleanup(WDFFILEOBJECT file) {
    CAM *c=CamContext(WdfFileObjectGetDevice(file));WdfWaitLockAcquire(c->Lock,NULL);
    if(c->FlashFile==file) {
        NTSTATUS status=CamFlashStop(c);c->Info.Status=status;
        if(!NT_SUCCESS(status))c->Faulted=TRUE;
    }
    if(c->StreamFile==file) {
        if(c->RawGpuOwner==file){StopRawGpu(c);WdfWaitLockRelease(c->Lock);return;}
        NTSTATUS status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);
        c->StreamFile=NULL;c->Info.Status=status;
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
        ExSetTimer(timer,-5000,0,NULL);KeWaitForSingleObject(&event,Executive,KernelMode,FALSE,NULL);
    }
    ExDeleteTimer(timer,TRUE,TRUE,NULL);return status;
}

static NTSTATUS VerifyReceiver(CAM *c) {
    c->ReceiverOnly=TRUE;c->ReceiverVerified=FALSE;
    NTSTATUS status=CamCaptureStart(c);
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
    c->ReceiverOnly=FALSE;return status;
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
    if(code==QCAM_GPU_STATE) {
        QCAM_GPU_STATE_DATA *state;
        if(input||output!=sizeof(*state)){status=STATUS_INVALID_PARAMETER;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*state),(PVOID *)&state,NULL);
        if(NT_SUCCESS(status)){QCAM_GPU_STATE_DATA value={sizeof(value),QCAM_ABI,QCAM_REVISION,c->Powered,c->DmaActive,c->RxActive,c->RawGpuLeased,c->RawGpuMapped,c->RawGpuStopPending,c->RawGpuOwner!=NULL,c->Faulted,c->Info.Frames,c->FrameTime.Sequence,(ULONG)c->Info.Status,(ULONG)c->DrainStatus};*state=value;bytes=sizeof(value);}goto done;
    }
    if(!c->Online&&code!=QCAM_GPU_RELEASE&&code!=QCAM_GPU_UNPIN){status=STATUS_DEVICE_NOT_READY;goto done;}
    if(c->RawGpuLeased&&code!=QCAM_GPU_RELEASE&&code!=QCAM_GPU_PIN&&code!=QCAM_GPU_UNPIN&&code!=QCAM_STREAM_STOP&&code!=QCAM_QUERY&&code!=QCAM_FOCUS&&code!=QCAM_FOCUS_ROI&&code!=QCAM_ZOOM&&code!=QCAM_FLASH&&code!=QCAM_FLASH_FRAME_QUERY){status=STATUS_DEVICE_BUSY;goto done;}
    if((c->StreamFile&&c->StreamFile!=WdfRequestGetFileObject(request))&&code!=QCAM_QUERY&&!(input==0&&code==QCAM_FOCUS)){status=STATUS_DEVICE_BUSY;goto done;}
    if(code==QCAM_CAMERA) {
        QCAM_CAMERA_OPTIONS *o;
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;
        if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||o->Index>3||o->Reserved||c->StreamFile){status=STATUS_INVALID_PARAMETER;goto done;}
        status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);if(!NT_SUCCESS(status))goto done;
        c->Sensor=o->Index;c->Info.SensorId=0;c->Info.Flags=0;c->Info.Status=STATUS_SUCCESS;c->Info.Exposure=1000;c->Info.Gain=0x1334;c->FocusCalibration.Valid=FALSE;c->VideoZoom=QCAM_ZOOM_MIN;
        RtlZeroMemory(c->VideoGains,sizeof(c->VideoGains));
        c->Info.Width=c->Sensor==1?3264:c->Sensor==2?1600:c->Sensor==3?2304:QCAM_WIDTH;
        c->Info.Height=c->Sensor==1?2448:c->Sensor==2?1200:c->Sensor==3?1728:QCAM_HEIGHT;

        goto done;
    }
    if(code==QCAM_FOCUS_ROI) {
        QCAM_ROI_OPTIONS *o;
        if(input) {
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;
            if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI||o->Flags>QCAM_ROI_FOCUS||
                (o->Flags&&(o->Left>=o->Right||o->Top>=o->Bottom||o->Right>65536||o->Bottom>65536))){status=STATUS_INVALID_PARAMETER;goto done;}
            c->FocusRoi=*o;c->FocusWindowValid=FALSE;c->FocusComplete=FALSE;c->FocusStable=c->FocusSamples=c->FocusMisses=c->FocusLosses=0;c->PdafFocusCopied=FALSE;status=STATUS_SUCCESS;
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
                c->VideoZoom=o->Ratio;
                c->FocusWindowValid=FALSE;c->FocusComplete=FALSE;c->FocusStable=c->FocusSamples=c->FocusMisses=c->FocusLosses=0;c->PdafFocusCopied=FALSE;
            }
            status=STATUS_SUCCESS;
        } else {
            status=WdfRequestRetrieveOutputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(NT_SUCCESS(status)){o->Size=sizeof(*o);o->Abi=QCAM_ABI;o->Ratio=c->VideoZoom?c->VideoZoom:QCAM_ZOOM_MIN;o->Reserved=0;bytes=sizeof(*o);}
        }
        goto done;
    }

    if(code==QCAM_FOCUS) {
        QCAM_FOCUS_OPTIONS *o;
        if(input) {
            status=WdfRequestRetrieveInputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);if(!NT_SUCCESS(status))goto done;
            if(input!=sizeof(*o)||output||o->Size!=sizeof(*o)||o->Abi!=QCAM_ABI){status=STATUS_INVALID_PARAMETER;goto done;}
            status=CamFocusSet(c,o);
        } else {
            status=WdfRequestRetrieveOutputBuffer(request,sizeof(*o),(PVOID *)&o,NULL);
            if(NT_SUCCESS(status)){o->Size=sizeof(*o);o->Abi=QCAM_ABI;o->Position=c->FocusPosition;o->Flags=c->FocusFlags;o->State=CamFocusState(c);bytes=sizeof(*o);}
        }
        goto done;
    }

    if(code==QCAM_STREAM_STOP) {
        if(input||output){status=STATUS_INVALID_PARAMETER;goto done;}
        if(c->RawGpuOwner){status=StopRawGpu(c);goto done;}
        status=CamFlashStop(c);if(NT_SUCCESS(status))status=CamCaptureStop(c);if(NT_SUCCESS(status))status=CamPowerOff(c);
        if(NT_SUCCESS(status)){c->StreamFile=NULL;}goto done;
    }
    if(code==QCAM_GPU_START) {
        if(WdfRequestGetRequestorMode(request)!=KernelMode){status=STATUS_ACCESS_DENIED;goto done;}
        if(input||output||c->StreamFile||c->RawGpuLeased||c->Faulted){status=STATUS_DEVICE_BUSY;goto done;}
        status=VerifyReceiver(c);if(!NT_SUCCESS(status))goto done;
        c->RawGpuStream=TRUE;
        c->FrameStamp=0;RtlZeroMemory(&c->FrameTime,sizeof(c->FrameTime));
        c->FocusVerified=FALSE;c->FocusWidth=QCAM_VIDEO_WIDTH;c->FocusHeight=QCAM_VIDEO_HEIGHT;
        if(!c->Sensor){c->Info.Exposure=3500;c->Info.Gain=12000;}
        status=CamCaptureStart(c);
        if(NT_SUCCESS(status)){c->StreamFile=WdfRequestGetFileObject(request);c->RawGpuOwner=c->StreamFile;WdfObjectReference(c->RawGpuOwner);c->RawGpuStopPending=FALSE;}
        else {NTSTATUS stopped=CamCaptureStop(c);if(NT_SUCCESS(stopped))stopped=CamPowerOff(c);if(NT_SUCCESS(stopped))c->RawGpuStream=FALSE;}
        goto done;
    }
    if(code==QCAM_GPU_FRAME) {
        QCAM_GPU_RAW *frame;
        if(WdfRequestGetRequestorMode(request)!=KernelMode){status=STATUS_ACCESS_DENIED;goto done;}
        if(input||output!=sizeof(*frame)||!c->RawGpuStream||!c->StreamFile||c->RawGpuLeased){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        status=WdfRequestRetrieveOutputBuffer(request,sizeof(*frame),(PVOID *)&frame,NULL);if(!NT_SUCCESS(status))goto done;
        if(KeQueryActiveProcessorCountEx(0)>=8) {
            GROUP_AFFINITY affinity={0};affinity.Mask=0x40;KeSetSystemGroupAffinityThread(&affinity,&previousAffinity);bound=TRUE;
            previousPriority=KeSetPriorityThread(KeGetCurrentThread(),15);
        }
        status=WaitFrame(c,request,2000);if(!NT_SUCCESS(status))goto done;
        PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];ULONG slot;
        ULONG address=CamRead(t,0x2490);
        if(address==CamDmaImageAddress(c->FrameAddress.QuadPart))slot=0;
        else if(address==CamDmaImageAddress(c->FrameAddress.QuadPart+QCAM_FRAME_BYTES))slot=1;
        else {status=STATUS_DATA_ERROR;goto done;}
        if(CamRead(t,0x2590)!=CamDmaImageAddress(c->FrameAddress.QuadPart+(slot+2)*QCAM_FRAME_BYTES+256)){status=STATUS_DATA_ERROR;goto done;}
        ULONG next=slot^1;
        CamWrite(s,0x11c,8);CamWrite(s,0x12c,8);CamWrite(s,0xac,0x30000);CamWrite(s,0x14,1);c->Info.TfeBusIrq&=~0x30000u;
        CamWrite(t,0x2404,CamDmaImageAddress(c->FrameAddress.QuadPart+next*QCAM_FRAME_BYTES));
        CamWrite(t,0x2504,CamDmaImageAddress(c->FrameAddress.QuadPart+(next+2)*QCAM_FRAME_BYTES+256));CamCsidCommit(s,0x300);
        status=CamPdafFrame(c);if(!NT_SUCCESS(status))goto done;
        CamFocusFrame(c);
        PUCHAR completed=(PUCHAR)c->Frame+slot*QCAM_FRAME_BYTES;
        ULONG span=c->Info.Height*QCAM_STRIDE;
        CamDmaInvalidate(completed,span,span,1,0);
        CamDmaInvalidate(completed+QCAM_FRAME_BYTES*2+256,span,span,1,256);KeMemoryBarrier();
        RtlZeroMemory(frame,sizeof(*frame));frame->Size=sizeof(*frame);frame->Abi=QCAM_ABI;
        frame->Width=c->Info.Width;frame->Height=c->Info.Height;frame->Stride=QCAM_STRIDE;frame->Bytes=QCAM_FRAME_BYTES;frame->Bayer=c->Sensor==3;
        frame->Raw[0]=(ULONGLONG)(ULONG_PTR)((PUCHAR)c->Frame+slot*QCAM_FRAME_BYTES);
        frame->Raw[1]=frame->Raw[0]+QCAM_FRAME_BYTES*2+256;frame->Time=c->FrameTime;frame->Zoom=c->VideoZoom;
        PUCHAR raw=(PUCHAR)(ULONG_PTR)frame->Raw[0];
        if(!c->VideoGains[0])c->VideoGains[0]=c->VideoGains[1]=c->VideoGains[2]=256;
        if(!(c->Info.Frames&3)) {
            ULONG gains[3];RtlCopyMemory(gains,c->VideoGains,sizeof(gains));CamWhiteBalanceBayer(raw,QCAM_FRAME_BYTES*2+256,c->Info.Width,c->Info.Height,c->Sensor==3,gains);
            for(ULONG i=0;i<3;i++)c->VideoGains[i]=(c->VideoGains[i]*3+gains[i]+2)/4;
            Exposure(c,raw,QCAM_FRAME_BYTES*2+256);
        }
        RtlCopyMemory(frame->Gains,c->VideoGains,sizeof(frame->Gains));
        c->RawGpuLeased=TRUE;bytes=sizeof(*frame);goto done;
    }
    if(code==QCAM_GPU_PIN||code==QCAM_GPU_UNPIN) {
        if(WdfRequestGetRequestorMode(request)!=KernelMode){status=STATUS_ACCESS_DENIED;goto done;}
        if(input||output||!c->RawGpuOwner){status=STATUS_INVALID_DEVICE_STATE;goto done;}
        if(code==QCAM_GPU_PIN){if(!c->RawGpuLeased||c->RawGpuMapped){status=STATUS_DEVICE_BUSY;goto done;}c->RawGpuMapped=TRUE;status=STATUS_SUCCESS;}
        else {c->RawGpuMapped=FALSE;status=c->RawGpuStopPending&&!c->RawGpuLeased?StopRawGpu(c):STATUS_SUCCESS;}
        goto done;
    }
    if(code==QCAM_GPU_RELEASE) {
        QCAM_GPU_FEEDBACK *feedback;
        if(WdfRequestGetRequestorMode(request)!=KernelMode){status=STATUS_ACCESS_DENIED;goto done;}
        status=WdfRequestRetrieveInputBuffer(request,sizeof(*feedback),(PVOID *)&feedback,NULL);if(!NT_SUCCESS(status))goto done;
        if(input!=sizeof(*feedback)||output||feedback->Size!=sizeof(*feedback)||feedback->Abi!=QCAM_ABI||feedback->Reserved||!c->RawGpuLeased||feedback->Sequence!=c->FrameTime.Sequence||
           feedback->Valid&&!CamVideoDimensionsSupported(feedback->Width,feedback->Height)){status=STATUS_INVALID_PARAMETER;goto done;}
        if(feedback->Valid&&c->Online&&c->Powered) {
            if(c->FocusWidth!=feedback->Width||c->FocusHeight!=feedback->Height)c->PdafFocusCopied=FALSE;
            c->FocusWidth=feedback->Width;c->FocusHeight=feedback->Height;
        }
        if(c->Online&&c->Powered)CamFlashFrame(c);
        c->RawGpuLeased=FALSE;c->Info.Flags|=QCAM_FRAME_VALID;c->Info.Frames++;
        status=c->RawGpuStopPending?StopRawGpu(c):STATUS_SUCCESS;goto done;
    }
    if(code==QCAM_QUERY) {
        QCAM_INFO *info;status=WdfRequestRetrieveOutputBuffer(request,sizeof(*info),(PVOID *)&info,NULL);
        if(NT_SUCCESS(status)){*info=c->Info;bytes=sizeof(*info);}goto done;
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
    CAM *c=CamContext(device);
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
