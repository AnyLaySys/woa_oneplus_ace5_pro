#pragma once
#include <ntddk.h>
#include <wdf.h>
#include "uapi.h"
#include "../qcom-smmu/client.h"
#include "pdaf.h"

enum { CamGcc,CamCc,CamMclk,CamCci,CamPhy,CamCsid,CamTfe,CamCpas,CamNoc,CamSmmu,CamTlmm,CamSpmi,CamOwners,CamObserve,CamChannels,CamRsc,CamDb,CamCrm,CamHfTbu,CamSfTbu,CamMnoc,CamCci1,CamPhy1,CamPhy3,CamPhy4,CamRegionCount };
typedef struct { ULONG Address,Value,Delay; } CAM_REG;
typedef struct { USHORT Address; UCHAR Value; } SENSOR_REG;
typedef struct { PUCHAR Base; ULONG Offset,Original,Config; BOOLEAN Rcg; } CAM_SAVE;
typedef struct {
    ULONG Sensor;
    PUCHAR Base[CamRegionCount];
    WDFWAITLOCK Lock;
    QCAM_INFO Info;
    ULONG FrameRouteSlot,FramePollCount;
    NTSTATUS DrainStatus;
    BOOLEAN ReceiverOnly;
    CAM_SAVE Saved[128];
    ULONG SavedCount;
    ULONG CrmOriginal;
    ULONG CrmPerfOriginal[3],CrmPerfMask,CrmPendingIrq;
    ULONG CrmBwStates[2],CrmPerfStates[3][2];
    BOOLEAN CrmOwned,CrmPending;
    BOOLEAN ScmPending;
    BOOLEAN StaticQosReady;
    BOOLEAN TbuPending;
    BOOLEAN ScmWaitqKnown,ScmFastWaitq;
    BOOLEAN ReceiverVerified;
    WDFFILEOBJECT StreamFile;
    BOOLEAN LensReady;
    ULONG FocusPosition,FocusTarget,FocusFlags,FocusWait;
    LONG FocusStatus;
    ULONG FocusWidth,FocusHeight;
    BOOLEAN FocusVerified;
    CAM_PDAF_CAL FocusCalibration,MainFocusCalibration;
    UCHAR MainQsc[3072];
    BOOLEAN MainQscValid;
    LONG FocusWorkspace[2520];
    ULONG VideoGains[3],VideoZoom;
    ULONG FocusSequence,FocusStable,FocusMisses,FocusSamples,FocusLosses;
    BOOLEAN FocusComplete,FocusWindowValid;
    ULONG FocusWindow;
    QCAM_ROI_OPTIONS FocusRoi;
    ULONG FocusRoiX,FocusRoiY;
    BOOLEAN FlashAvailable,FlashOwned;
    ULONG FlashMode,FlashPower,FlashTimeout;
    ULONGLONG FlashDeadline;
    ULONGLONG FlashSof;
    WDFFILEOBJECT FlashFile;
    UCHAR FlashSaved[10];
    ULONG FrameStamp;
    QCAM_FRAME_TIME FrameTime;
    BOOLEAN PdafEnabled;
    ULONG PdafCompletedSlot;
    ULONGLONG PdafStamp;
    BOOLEAN PdafPending;
    PVOID PdafAllocation,Pdaf,PdafLatest;
    PHYSICAL_ADDRESS PdafAddress;
    PMDL PdafMdl[4];
    struct { ULONG Sequence,FrameBytes; } PdafInfo;
    PUCHAR PdafSource;
    BOOLEAN PdafFocusCopied;
    PUCHAR ResetRead,ResetWrite;
    UCHAR ResetSaved[7];
    ULONG MclkPllSaved[11];
    BOOLEAN MclkPllOwned;
    BOOLEAN ResetOwned,Powered,Configured,DmaActive,RxActive,Faulted,BusOn,PhyOn,ScmAvailable;
    BOOLEAN RawGpuStream,RawGpuLeased,RawGpuStopPending,RawGpuMapped;
    WDFFILEOBJECT RawGpuOwner;
    volatile LONG Online;
    BOOLEAN FrameMapped;
    ULONG FrameDomain;
    ULONG FrameMapBank;
    PVOID FrameTables;
    PHYSICAL_ADDRESS FrameTableAddress;
    PVOID Frame;
    PVOID FrameAllocation;
    PMDL FrameMdl[4];
    PHYSICAL_ADDRESS FrameAddress;
    PVOID PowerState;
} CAM;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CAM,CamContext);

static __forceinline ULONG CamRead(PUCHAR base,ULONG offset) { return READ_REGISTER_ULONG((PULONG)(base+offset)); }
static __forceinline VOID CamWrite(PUCHAR base,ULONG offset,ULONG value) { WRITE_REGISTER_ULONG((PULONG)(base+offset),value); }
static __forceinline ULONGLONG CamRead64(PUCHAR base,ULONG offset) { return READ_REGISTER_ULONG64((PULONG64)(base+offset)); }
static __forceinline VOID CamWrite64(PUCHAR base,ULONG offset,ULONGLONG value) { WRITE_REGISTER_ULONG64((PULONG64)(base+offset),value); }
VOID CamDelay(ULONG us);
NTSTATUS CamWait(PUCHAR base,ULONG offset,ULONG mask,ULONG value,ULONG us);
NTSTATUS CamSave(CAM *c,PUCHAR base,ULONG offset,ULONG value);
NTSTATUS CamPowerOn(CAM *c);
NTSTATUS CamPowerOff(CAM *c);
NTSTATUS CamReset(CAM *c,BOOLEAN high);
NTSTATUS CamPmic(CAM *c,ULONG ppid,UCHAR reg,UCHAR *value,BOOLEAN write);
NTSTATUS CamFlashSet(CAM *c,const QCAM_FLASH_OPTIONS *options);
NTSTATUS CamFlashQuery(CAM *c,QCAM_FLASH_OPTIONS *options);
NTSTATUS CamFlashStop(CAM *c);
VOID CamFlashFrame(CAM *c);
NTSTATUS CamCciInit(CAM *c);
NTSTATUS CamCciRead(CAM *c,UCHAR slave,USHORT address,PUCHAR buffer,ULONG bytes);
NTSTATUS CamCciWrite(CAM *c,UCHAR slave,USHORT address,const UCHAR *buffer,ULONG bytes);
NTSTATUS CamOtherSensorInit(CAM *c);
NTSTATUS CamOtherSensorStream(CAM *c,BOOLEAN on);
NTSTATUS CamOtherSensorExposure(CAM *c,ULONG lines,ULONG gain);
NTSTATUS CamSensorInit(CAM *c);
NTSTATUS CamSensorStream(CAM *c,BOOLEAN on);
NTSTATUS CamSensorExposure(CAM *c,ULONG lines,ULONG gain);
NTSTATUS CamCaptureStart(CAM *c);
NTSTATUS CamCaptureStop(CAM *c);
BOOLEAN CamCapturePoll(CAM *c,NTSTATUS *status);
VOID CamSnapshot(CAM *c);
VOID CamDmaFree(CAM *c);
NTSTATUS CamBusOn(CAM *c);
NTSTATUS CamBusOff(CAM *c);
NTSTATUS CamCrmOff(CAM *c);
NTSTATUS CamCrmOn(CAM *c);
NTSTATUS CamEnsureStaticQos(CAM *c);

NTSTATUS CamCciReadByte(CAM *c,UCHAR slave,UCHAR address,PUCHAR buffer,ULONG bytes);
NTSTATUS CamCciWriteByte(CAM *c,UCHAR slave,UCHAR address,const UCHAR *buffer,ULONG bytes);

NTSTATUS CamFocusInit(CAM *c);
NTSTATUS CamFocusStop(CAM *c);
NTSTATUS CamFocusSet(CAM *c,const QCAM_FOCUS_OPTIONS *options);
VOID CamFocusFrame(CAM *c);
ULONG CamFocusState(CAM *c);
NTSTATUS CamPdafFrame(CAM *c);
NTSTATUS CamPdafPrepare(CAM *c);
VOID CamDmaInvalidate(PVOID base,ULONG span,ULONG step,ULONG count,ULONG offset);

static __forceinline PUCHAR CamCciBase(CAM *c) {return c->Base[c->Sensor==2?CamCci1:CamCci];}
static __forceinline PUCHAR CamPhyBase(CAM *c) {return c->Base[c->Sensor==1?CamPhy1:c->Sensor==2?CamPhy3:c->Sensor==3?CamPhy4:CamPhy];}
static __forceinline ULONG CamCciMaster(CAM *c) {return c->Sensor?0:1;}
