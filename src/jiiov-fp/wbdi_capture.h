#pragma once
#include "wbdi_frame.h"

static BOOLEAN SessionReleased(const JFP_NATIVE *n){
    return !n->ClockPending && !n->Provider.State && !n->Provider.Buffer;
}

static BOOLEAN ReaderReady(JFP_NATIVE *n) {
    return n->Prepared && !n->PulseAttempted &&
        !n->Cycle.Stage && SessionReleased(n);
}

static NTSTATUS CaptureVendor(WDFREQUEST request,JFP_NATIVE *n,const WINBIO_CAPTURE_PARAMETERS *params,SIZE_T output){
    WINBIO_CAPTURE_DATA error={0};
    error.PayloadSize=sizeof(error);
    error.WinBioHresult=WINBIO_E_SENSOR_UNAVAILABLE;
    error.SensorStatus=WINBIO_SENSOR_STATUS_UNKNOWN;
    BOOLEAN panel=RtlEqualMemory(&params->VendorFormat,&JfpPanelFormat,sizeof(GUID));
    if(!ReaderReady(n) || params->Format.Owner || params->Format.Type ||
       params->Flags!=WINBIO_DATA_FLAG_RAW ||
       !panel ||
       (params->Purpose!=WINBIO_PURPOSE_VERIFY && params->Purpose!=WINBIO_PURPOSE_IDENTIFY &&
        params->Purpose!=WINBIO_PURPOSE_ENROLL && params->Purpose!=WINBIO_PURPOSE_ENROLL_FOR_VERIFICATION &&
        params->Purpose!=WINBIO_PURPOSE_ENROLL_FOR_IDENTIFICATION))
        return Output(request,&error,sizeof(error));
    WINBIO_BIR_PURPOSE purpose=params->Purpose;
    WINBIO_CAPTURE_DATA *out=NULL;
    NTSTATUS status=WdfRequestRetrieveOutputBuffer(request,sizeof(ULONG),(PVOID*)&out,NULL);
    if(!NT_SUCCESS(status))return status;
    if(output<JFP_CAPTURE_SIZE){
        out->PayloadSize=(ULONG)JFP_CAPTURE_SIZE;
        WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,sizeof(ULONG));
        return STATUS_PENDING;
    }
    ULONG generation=0,held=0;
    status=JfpWaitForContact(request,n->Provider.Device,&generation);
    if(status!=STATUS_SUCCESS){if(status!=STATUS_PENDING)JfpGuide(0);return status;}
    JFP_VENDOR_BIR *b=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*b),'BpfJ');
    if(!b){JfpGuide(0);return STATUS_INSUFFICIENT_RESOURCES;}
    JFP_LIGHT *light=NULL;
    status=JfpRunLight(request,n->Provider.Device,&light);
    if(status!=STATUS_SUCCESS){
        JfpGuide(0);
        ExFreePool(b);
        return status;
    }
    JFP_PAD_RESULT state={0};
    JFP_PAD_RESULT *r=&state;
    FP_CONTEXT *deviceContext=FpContext(n->Provider.Device);
    BOOLEAN identify=purpose==WINBIO_PURPOSE_IDENTIFY;
    ULONG exposure=identify?deviceContext->IdentifyExposure:2048u;
    if(exposure!=4096 && exposure!=8192)exposure=2048;
    n->PulseAttempted=TRUE;
    r->Power.Status=(ULONG)CheckPads(n,r,exposure,b->Frame.Samples,&light->Done);
    b->Frame.Exposure=r->Scan.Exposure;
    status=JfpFinishLight(light,&held);
    JfpGuide(0);
    BOOLEAN released=SessionReleased(n);
    BOOLEAN valid=released && CaptureReleased(r) && !r->Power.Status &&
        r->Scan.Lines==JV_HEIGHT && r->Power.Stage==6 && r->Scan.Step==5;
    BOOLEAN timeout=released && status==STATUS_SUCCESS &&
        r->Power.Status==(ULONG)STATUS_DEVICE_NOT_READY && r->Power.Stage==5 &&
        r->Scan.Step==3 && !r->Scan.Lines && !(r->Scan.Ready&1) &&
        r->Scan.Polls==JvPollLimit(exposure) && CaptureReleased(r);
    if(valid || timeout){
        RtlZeroMemory(&n->Cycle,sizeof(n->Cycle));
        n->PulseAttempted=FALSE;
    }
    if(timeout){
        if(identify)deviceContext->IdentifyExposure=exposure==8192?4096:2048;
        error.WinBioHresult=WINBIO_E_BAD_CAPTURE;
        error.SensorStatus=WINBIO_SENSOR_REJECT;
    }
    if(status!=STATUS_SUCCESS || !valid || (WdfRequestIsCanceled(request) || !held || held!=generation)){
        RtlSecureZeroMemory(b,sizeof(*b));
        ExFreePool(b);
        return status==STATUS_SUCCESS && valid?STATUS_CANCELLED:Output(request,&error,sizeof(error));
    }
    if(identify){
        ULONG sum=0,clipped=0;
        for(ULONG y=24;y<144;y++)for(ULONG x=24;x<144;x++){
            USHORT value=b->Frame.Samples[y*JV_WIDTH+x];
            sum+=value;
            if(value>=4070)clipped++;
        }
        ULONG mean=sum/14400;
        ULONG signal=mean>256?(mean-256)*2048/exposure:0;
        deviceContext->IdentifyExposure=(clipped>144 || signal>=550)?2048u:signal>=275?4096u:8192u;
    }
    b->Bir.HeaderBlock.Offset=FIELD_OFFSET(JFP_VENDOR_BIR,Header);
    b->Bir.HeaderBlock.Size=sizeof(b->Header);
    b->Bir.VendorDataBlock.Offset=FIELD_OFFSET(JFP_VENDOR_BIR,Format);
    b->Bir.VendorDataBlock.Size=sizeof(*b)-b->Bir.VendorDataBlock.Offset;
    b->Format=JfpVendorFormat;
    b->Header.ValidFields=WINBIO_BIR_FIELD_CBEFF_HEADER_VERSION|WINBIO_BIR_FIELD_PATRON_HEADER_VERSION|
        WINBIO_BIR_FIELD_BIOMETRIC_TYPE|WINBIO_BIR_FIELD_BIOMETRIC_PURPOSE;
    b->Header.HeaderVersion=WINBIO_CBEFF_HEADER_VERSION;
    b->Header.PatronHeaderVersion=WINBIO_PATRON_HEADER_VERSION;
    b->Header.Type=WINBIO_TYPE_FINGERPRINT;
    b->Header.Purpose=purpose;
    b->Header.DataFlags=WINBIO_DATA_FLAG_RAW;
    RtlZeroMemory(out,JFP_CAPTURE_SIZE);
    out->PayloadSize=(ULONG)JFP_CAPTURE_SIZE;
    out->SensorStatus=WINBIO_SENSOR_ACCEPT;
    out->CaptureData.Size=sizeof(*b);
    RtlCopyMemory(out->CaptureData.Data,b,sizeof(*b));
    RtlSecureZeroMemory(b,sizeof(*b));
    ExFreePool(b);
    WdfRequestCompleteWithInformation(request,STATUS_SUCCESS,JFP_CAPTURE_SIZE);
    return STATUS_PENDING;
}
