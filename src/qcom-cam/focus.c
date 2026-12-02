#include "cam.h"

static NTSTATUS Position(CAM *c,ULONG position) {
    UCHAR data[]={(UCHAR)(position>>2),(UCHAR)(position<<6)};
    NTSTATUS status=CamCciWriteByte(c,0x0c,0,data,sizeof(data));
    if(NT_SUCCESS(status))c->FocusPosition=position;
    c->FocusStatus=status;c->FocusSequence=c->PdafInfo.Sequence;return status;
}

NTSTATUS CamFocusMove(CAM *c,ULONG position,ULONG *observed) {
    if(!observed||position<QCAM_FOCUS_MIN||position>QCAM_FOCUS_MAX)return STATUS_INVALID_PARAMETER;
    if(!c->LensReady||c->DmaActive||c->RxActive)return STATUS_DEVICE_NOT_READY;
    NTSTATUS status=STATUS_SUCCESS;
    for(ULONG step=0;step<32&&c->FocusPosition!=position&&NT_SUCCESS(status);step++) {
        LONG delta=(LONG)position-(LONG)c->FocusPosition;
        status=Position(c,(ULONG)((LONG)c->FocusPosition+max(-32,min(delta,32))));
        if(NT_SUCCESS(status))CamDelay(7000);
    }
    if(NT_SUCCESS(status)&&c->FocusPosition!=position)status=STATUS_IO_TIMEOUT;
    if(NT_SUCCESS(status)) {
        UCHAR data[2];
        status=CamCciReadByte(c,0x0c,0,data,1);
        if(NT_SUCCESS(status))status=CamCciReadByte(c,0x0c,1,data+1,1);
        if(NT_SUCCESS(status)) {
            *observed=((ULONG)data[0]<<2)|(data[1]>>6);
            if(*observed!=position)status=STATUS_IO_DEVICE_ERROR;
        }
    }
    if(NT_SUCCESS(status)){c->FocusTarget=position;c->FocusFlags=QCAM_FOCUS_MANUAL;c->FocusWait=0;}
    c->FocusStatus=status;return status;
}

NTSTATUS CamFocusInit(CAM *c) {
    UCHAR id,state=0,data[2];
    NTSTATUS status=CamCciReadByte(c,0x0c,3,&id,1);
    if(NT_SUCCESS(status)&&id!=0x13)status=STATUS_NO_SUCH_DEVICE;
    if(NT_SUCCESS(status))status=CamCciReadByte(c,0x0c,0,data,1);
    if(NT_SUCCESS(status))status=CamCciReadByte(c,0x0c,1,data+1,1);
    if(NT_SUCCESS(status))status=CamCciWriteByte(c,0x0c,2,&state,1);
    if(NT_SUCCESS(status))CamDelay(10000);
    if(NT_SUCCESS(status)) {
        c->LensReady=TRUE;c->FocusPosition=((ULONG)data[0]<<2)|(data[1]>>6);
        while(c->FocusPosition<QCAM_FOCUS_MIN&&NT_SUCCESS(status)){status=Position(c,min(c->FocusPosition+32,QCAM_FOCUS_MIN));CamDelay(7000);}
        if(!c->MainFocusCalibration.Valid) {
            UCHAR calibration[1024];NTSTATUS calibrated=STATUS_SUCCESS;
            for(ULONG offset=0;offset<sizeof(calibration)&&NT_SUCCESS(calibrated);offset+=32)
                calibrated=CamCciRead(c,0x50,(USHORT)(0x530+offset),calibration+offset,32);
            if(NT_SUCCESS(calibrated))CamPdafCalibration(&c->MainFocusCalibration,calibration,sizeof(calibration));
        }
        c->FocusCalibration=c->MainFocusCalibration;
        c->FocusFlags=c->FocusCalibration.Valid?QCAM_FOCUS_AUTO|QCAM_FOCUS_CONTINUOUS:QCAM_FOCUS_MANUAL;
        c->FocusTarget=min(c->FocusPosition,QCAM_FOCUS_MAX);c->FocusWait=2;c->FocusStable=c->FocusMisses=c->FocusSamples=c->FocusSequence=0;c->FocusComplete=FALSE;c->FocusWindowValid=FALSE;RtlZeroMemory(&c->FocusResult,sizeof(c->FocusResult));
    }
    c->FocusStatus=status;return status;
}

NTSTATUS CamFocusStop(CAM *c) {
    NTSTATUS status=STATUS_SUCCESS;
    while(c->FocusPosition&&NT_SUCCESS(status)) {
        status=Position(c,c->FocusPosition>32?c->FocusPosition-32:0);CamDelay(7000);
    }
    UCHAR state=0x20;NTSTATUS standby=CamCciWriteByte(c,0x0c,2,&state,1);
    c->LensReady=FALSE;c->FocusWait=0;
    return NT_SUCCESS(status)?standby:status;
}

NTSTATUS CamFocusSet(CAM *c,const QCAM_FOCUS_OPTIONS *options) {
    if(!c->LensReady)return STATUS_DEVICE_NOT_READY;
    BOOLEAN automatic=options->Flags==QCAM_FOCUS_AUTO||options->Flags==(QCAM_FOCUS_AUTO|QCAM_FOCUS_CONTINUOUS)||options->Flags==(QCAM_FOCUS_AUTO|QCAM_FOCUS_LOCK);
    if(!automatic&&options->Flags!=QCAM_FOCUS_MANUAL&&options->Flags!=QCAM_FOCUS_LOCK)return STATUS_NOT_SUPPORTED;
    if(automatic&&!c->FocusCalibration.Valid)return STATUS_NOT_SUPPORTED;
    if(options->Flags==QCAM_FOCUS_MANUAL&&(options->Position<QCAM_FOCUS_MIN||options->Position>QCAM_FOCUS_MAX))return STATUS_INVALID_PARAMETER;
    c->FocusFlags=options->Flags;c->FocusStatus=STATUS_SUCCESS;
    c->FocusTarget=automatic||options->Flags==QCAM_FOCUS_LOCK?c->FocusPosition:options->Position;
    c->FocusStable=c->FocusMisses=c->FocusSamples=0;c->FocusComplete=FALSE;c->FocusWindowValid=FALSE;RtlZeroMemory(&c->FocusResult,sizeof(c->FocusResult));c->FocusSequence=c->PdafInfo.Sequence;
    c->FocusWait=automatic?2:c->FocusWait;
    return STATUS_SUCCESS;
}

VOID CamFocusFrame(CAM *c) {
    if(!c->LensReady)return;
    if(c->FocusPosition!=c->FocusTarget) {
        LONG delta=(LONG)c->FocusTarget-(LONG)c->FocusPosition;
        ULONG position=(ULONG)((LONG)c->FocusPosition+(delta>32?32:delta<-32?-32:delta));
        if(!NT_SUCCESS(Position(c,position)))return;
        c->FocusWait=2;return;
    }
    if(c->FocusWait){c->FocusWait--;return;}
    if(!(c->FocusFlags&QCAM_FOCUS_AUTO)||(!((c->FocusFlags&QCAM_FOCUS_CONTINUOUS))&&c->FocusComplete))return;
    if(!c->PdafInfo.FrameBytes||c->PdafInfo.Sequence==c->FocusSequence)return;
    if(++c->FocusSamples<2)return;
    c->FocusSamples=0;c->FocusSequence=c->PdafInfo.Sequence;
    if(c->FocusRoi.Flags)CamPdafRoiOrigin(&c->FocusRoi,c->VideoZoom?c->VideoZoom:QCAM_ZOOM_MIN,&c->FocusRoiX,&c->FocusRoiY);
    else if(c->VideoZoom>QCAM_ZOOM_MIN){c->FocusWindow=4;c->FocusWindowValid=TRUE;}
    else if(c->FocusWindowValid&&c->FocusWindow!=4&&(c->PdafInfo.Sequence&15)<2)c->FocusWindowValid=FALSE;
    if(!NT_SUCCESS(CamPdafPrepare(c)))return;
    CAM_PDAF_RESULT phase=c->FocusRoi.Flags?CamPdafRegion(c->PdafLatest,&c->FocusCalibration,c->FocusRoiX,c->FocusRoiY,9,c->FocusWorkspace):c->FocusWindowValid?
        CamPdafWindow(c->PdafLatest,&c->FocusCalibration,c->FocusWindow,c->FocusWorkspace):
        CamPdafEstimate(c->PdafLatest,c->PdafInfo.FrameBytes,&c->FocusCalibration,c->FocusWorkspace);
    c->FocusResult=phase;
    if(phase.Confidence){c->FocusWindow=phase.Window;c->FocusWindowValid=TRUE;}
    if(!phase.Confidence){c->FocusStable=0;c->FocusMisses++;c->FocusComplete=FALSE;c->FocusWindowValid=FALSE;return;}
    c->FocusMisses=0;
    LONG magnitude=phase.Phase<0?-phase.Phase:phase.Phase;
    if(magnitude<=32) {
        if(++c->FocusStable>=3)c->FocusComplete=TRUE;
        return;
    }
    if(c->FocusComplete&&magnitude<64)return;
    c->FocusStable=0;c->FocusComplete=FALSE;
    LONG delta=max(-128,min(phase.Defocus,128));
    if(!delta)delta=phase.Phase>0?-1:1;
    LONG target=max((LONG)QCAM_FOCUS_MIN,min((LONG)c->FocusPosition+delta,(LONG)QCAM_FOCUS_MAX));
    if(target==(LONG)c->FocusPosition){c->FocusMisses=30;return;}
    c->FocusTarget=(ULONG)target;
}

ULONG CamFocusState(CAM *c) {
    if(!c->LensReady)return 0;
    if(!NT_SUCCESS(c->FocusStatus)||c->FocusMisses>=30)return 4;
    if(c->FocusWait||c->FocusPosition!=c->FocusTarget)return 2;
    if(c->FocusFlags&QCAM_FOCUS_AUTO)return c->FocusComplete?3:2;
    return 3;
}

NTSTATUS CamIspFocusSet(CAM *c,const QCAM_FOCUS_OPTIONS *options) {
    BOOLEAN automatic=options->Flags==QCAM_FOCUS_AUTO||options->Flags==(QCAM_FOCUS_AUTO|QCAM_FOCUS_CONTINUOUS)||options->Flags==(QCAM_FOCUS_AUTO|QCAM_FOCUS_LOCK);
    if(!automatic&&options->Flags!=QCAM_FOCUS_MANUAL&&options->Flags!=QCAM_FOCUS_LOCK)return STATUS_NOT_SUPPORTED;
    if(options->Flags==QCAM_FOCUS_MANUAL&&(options->Position<QCAM_FOCUS_MIN||options->Position>QCAM_FOCUS_MAX))return STATUS_INVALID_PARAMETER;
    c->IspFocusFlags=options->Flags;c->IspFocusVerified=FALSE;c->FocusWait=0;c->FocusStatus=STATUS_SUCCESS;
    RtlZeroMemory(&c->IspFocus,sizeof(c->IspFocus));
    if(options->Flags==QCAM_FOCUS_MANUAL)c->IspTuning.FocusPosition=options->Position;
    else if(options->Flags==QCAM_FOCUS_LOCK&&c->LensReady)c->IspTuning.FocusPosition=c->FocusPosition;
    c->IspTuning.ApplyStatus=(ULONG)STATUS_PENDING;
    return STATUS_SUCCESS;
}

VOID CamIspFocusFrame(CAM *c,const UCHAR *luma,ULONG width,ULONG height) {
    if(!c->LensReady||!NT_SUCCESS(c->FocusStatus))return;
    BOOLEAN automatic=(c->IspFocusFlags&QCAM_FOCUS_AUTO)!=0;
    CAM_CONTRAST_FOCUS *f=&c->IspFocus;
    if(automatic&&!f->Stage)CamContrastStart(f,c->FocusPosition);
    ULONG target=automatic?f->Target:c->IspTuning.FocusPosition;
    if(target!=c->FocusPosition) {
        LONG delta=(LONG)target-(LONG)c->FocusPosition;
        NTSTATUS status=Position(c,(ULONG)((LONG)c->FocusPosition+max(-32,min(delta,32))));
        c->IspTuning.ApplyStatus=(ULONG)status;c->IspFocusVerified=FALSE;
        if(NT_SUCCESS(status)){c->IspTuning.AppliedPosition=c->FocusPosition;c->IspTuning.ApplyCount++;c->FocusWait=2;}
        return;
    }
    if(c->FocusWait){c->FocusWait--;return;}
    if(!c->IspFocusVerified) {
        UCHAR data[2];NTSTATUS status=CamCciReadByte(c,0x0c,0,data,1);
        if(NT_SUCCESS(status))status=CamCciReadByte(c,0x0c,1,data+1,1);
        if(NT_SUCCESS(status)) {
            ULONG observed=((ULONG)data[0]<<2)|(data[1]>>6);
            c->IspTuning.AppliedPosition=observed;
            if(observed!=target)status=STATUS_IO_DEVICE_ERROR;
        }
        c->FocusStatus=status;c->IspTuning.ApplyStatus=(ULONG)status;
        if(!NT_SUCCESS(status))return;
        c->IspFocusVerified=TRUE;
    }
    if(automatic) {
        ULONG cx=width/2,cy=height/2;
        if(c->FocusRoi.Flags){cx=(ULONG)((ULONGLONG)(c->FocusRoi.Left+c->FocusRoi.Right)*width/131072);cy=(ULONG)((ULONGLONG)(c->FocusRoi.Top+c->FocusRoi.Bottom)*height/131072);}
        ULONG previous=f->Target;
        CamContrastSample(f,CamContrastScore(luma,width,height,cx,cy),(c->IspFocusFlags&QCAM_FOCUS_CONTINUOUS)!=0);
        if(f->Target!=previous)c->IspFocusVerified=FALSE;
        c->IspTuning.FocusPosition=f->Target;
    }
}

ULONG CamIspFocusState(CAM *c) {
    if(!NT_SUCCESS(c->FocusStatus))return 4;
    if(!c->LensReady||!c->IspFocusVerified||c->FocusWait)return 2;
    if(c->IspFocusFlags&QCAM_FOCUS_AUTO)return c->IspFocus.Stage==5?4:c->IspFocus.Stage==4?3:2;
    return 3;
}
