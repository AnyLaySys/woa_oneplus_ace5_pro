#pragma once
#include "charge-api.h"
#include "vooc.h"
#define QCH_UFCS_CAP_COUNT 7u
enum {QchBypassExit=6,QchBypassReady,QchBypassSupply};
enum {ChargeNone,ChargeStop,ChargeAcquire,ChargeRelease,ChargeStart,ChargeNormal,ChargeKey,ChargeBypass,ChargeVooc,ChargeQc,ChargeLegacyVooc};
enum {ChargeVoocHandshakeTimeout=50,ChargeQcUnavailable};
enum {
    QchNormalStartMs=180,QchPrepareMs=500,QchUfcsHandshakeMs=600,QchUfcsPowerMs=600,
    QchVoocHandshakeMs=900,QchVoocPowerMs=1800,QchLegacyVoocPowerMs=1500,QchQcHandshakeMs=3600,QchQcPowerMs=500,
    QchControlMs=900,QchResetMs=2700,QchScanMs=12000
};

typedef struct {
    ULONG Attempts,Hold,Active,Normal;
    BOOLEAN VoocTried;
    ULONGLONG OfflineAt,RetryAt,PollAt;
} QCH_POLICY;
typedef struct {ULONGLONG Pdo[QCH_UFCS_CAP_COUNT];ULONG Count;} QCH_UFCS_CAPS;
typedef struct _QCH_LINK {
    QCH_POLICY Policy;
    QCH_VOOC Vooc;
    PVOID Device;
    ULONG VoocReady;
    ULONG UsbTemperature,UsbTemperatureValid;
    ULONGLONG UsbTemperatureAt;
    ULONG Command;
    BOOLEAN Closing;
    BOOLEAN Waiting;
    ULONG Query,ExpectedOp,ExpectedProp,ExpectedValue;
    ULONG UsbOnline,UsbVoltage;
    ULONG SourceEnabled,SourceRole,Moisture;
    ULONGLONG SourceAt,RoleAt,MoistureAt;
    ULONG ReplyOp,ReplyProp,ReplyValue,ReplyResult;
    ULONG Phase,OffMask;
    ULONG Bridge,OtgPhase,OtgFault;
    ULONG Temperature,PackVoltage,PackCurrent,Remaining;
    BOOLEAN Running,ReplyReady,GuardGood,BatteryValid,UfcsDerated;
    ULONGLONG OnlineAt,VoltageAt,GuardAt,Deadline;
    ULONGLONG Last,SampleTimeMs,ExitAt;
    QCH_UFCS_CAPS Caps;
    ULONG AdapterType;
    ULONGLONG AdapterAt;
    ULONG BypassMa;
    ULONGLONG BypassSampleTime;
    ULONG Normal,UsbLimitUa,BypassState;
    ULONGLONG InputAt,BypassDeadline;
    ULONG OffCheck,PdoRequests,VoocEnable;
    ULONG AuthVerified,AuthResult,AuthReplyValid;
    ULONG CpPrepared,CpActive,CpTouched,CpOffVerified;
    ULONG CellValid,Cell1Mv,Cell2Mv,BatteryStatus,GaugeCvMv,GaugeCcMa;
    ULONG LoadStopReason;
    ULONG LoadFvUv,LoadFvLimitMv,LoadReqMv,LoadReqMa,LoadMos,LoadReturn,LoadQuery,LoadBuckOff;
    ULONG LoadFccUa,LoadFccMaxUa;
    ULONGLONG LoadStartAt,LoadAt,LoadNextAt,LoadFvAt,LoadFccAt,LoadFccMaxAt;
    ULONG SessionValid,SessionDevHi,SessionRunning,SessionStatus;
    ULONG NotifyFlags,CapResponse,Fault,OffRetries,Soc;
    BOOLEAN NotifyAcked,UfcsStarted;
    ULONG PortOnline,PortVoltage,PortRole,PortMoisture,PeerRunning;
    ULONGLONG PortAt;
    ULONG Connection,Supported,Tested,Selection,Probe,Resume,ProbeRemaining,FullMah;
    ULONGLONG DisconnectAt,SwitchUntil,ProbeUntil;
} QCH_LINK;
static __inline ULONG QchProtocol(const QCH_LINK *C)
{
    return C->Normal==4?AlsChargeLegacyVooc:C->Normal==3?AlsChargeQc:C->Normal==2?AlsChargeVooc:C->Normal?AlsChargeNormal:AlsChargeUfcs;
}
static __inline BOOLEAN QchFastAdapter(const QCH_LINK *C)
{
    return C->AdapterType==2 || (C->AdapterType>=0x80 && C->AdapterType<=0x82);
}
static __inline ULONG QchActiveProtocol(const QCH_LINK *C)
{
    if(C->Selection==AlsChargeBypass && ((C->BypassState==QchBypassSupply && C->Running && C->LoadAt) ||
       (C->BypassState==QchBypassReady && !C->Running && !C->CpActive && !C->LoadMos && !C->UfcsStarted && !C->PeerRunning)))return AlsChargeBypass;
    return C->Running && ((C->Normal==1 || C->Normal==3)?C->Phase==120:C->LoadAt!=0)?QchProtocol(C):0;
}
static __inline ULONG QchTarget(const QCH_LINK *C)
{
    return C->Probe==AlsChargeDetect?C->Resume:C->Probe?C->Probe:C->Selection;
}
static __inline VOID QchProbeDone(QCH_LINK *C)
{
    C->ProbeRemaining&=~(C->Probe|C->Tested);
    C->Probe=C->ProbeRemaining?C->ProbeRemaining&(0u-C->ProbeRemaining):AlsChargeDetect;
    if(QchTarget(C)==AlsChargeVooc)C->Policy.VoocTried=0;
    C->Policy.Attempts=0;C->Policy.RetryAt=C->Policy.PollAt=0;
}
static __inline VOID QchSupported(QCH_LINK *C,ULONG Mode)
{
    if(C->Connection){C->Supported|=Mode;C->Tested|=Mode;if(C->Probe==Mode)QchProbeDone(C);}
}
static __inline BOOLEAN QchBatteryFresh(const QCH_LINK *C,ULONGLONG Now)
{
    return C->BatteryValid && C->CellValid && C->SampleTimeMs && C->SampleTimeMs<=Now && Now-C->SampleTimeMs<=6000;
}
static __inline BOOLEAN QchSupplySafe(const QCH_LINK *C,ULONGLONG Now)
{
    return QchBatteryFresh(C,Now) && C->PackVoltage<9200 && C->Cell1Mv<4600 && C->Cell2Mv<4600 && !(C->BatteryStatus&0x900f);
}
#define QCH_FAST_POLL(C) ((C)->Bridge==2 && ((C)->Running || (C)->OffMask || (C)->Phase==90 || (C)->Probe))
#ifdef __cplusplus
extern "C" {
#endif
BOOLEAN QchTakeAuth(UCHAR *Key);
BOOLEAN QchAuthAvailable(VOID);
BOOLEAN QchThermalHeld(VOID);
VOID QchDiscardAuth(VOID);
BOOLEAN QchLoadAuth(VOID);
VOID QchPublish(const QCH_LINK *C);
ULONG QchTakeProtocol(ULONG Connection);
BOOLEAN QchBatteryGuard(QCH_LINK *C);
VOID QchRemove(VOID);
NTSTATUS QchInit(PDRIVER_OBJECT Driver,PUNICODE_STRING RegistryPath);
#ifdef __cplusplus
}
#endif
