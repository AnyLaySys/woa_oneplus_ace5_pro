#pragma once
#include "charge-api.h"
#include "vooc.h"
#define QCH_UFCS_CAP_COUNT 7u
enum {QchBypassExit=6,QchBypassReady,QchBypassSupply};
enum {ChargeNone,ChargeStop,ChargeAcquire,ChargeRelease,ChargeStart,ChargeNormal,ChargeKey,ChargeBypass,ChargeVooc};

typedef struct {
    ULONG Attempts,Hold,Active,Normal,VoocTried;
    ULONGLONG StableAt,OfflineAt,RetryAt,AcquireAt,PollAt;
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
} QCH_LINK;
static __inline BOOLEAN QchBatteryFresh(const QCH_LINK *C,ULONGLONG Now)
{
    return C->BatteryValid && C->CellValid && C->SampleTimeMs && C->SampleTimeMs<=Now && Now-C->SampleTimeMs<=6000;
}
static __inline BOOLEAN QchSupplySafe(const QCH_LINK *C,ULONGLONG Now)
{
    return QchBatteryFresh(C,Now) && C->PackVoltage<9200 && C->Cell1Mv<4600 && C->Cell2Mv<4600 && !(C->BatteryStatus&0x900f);
}
#define QCH_FAST_POLL(C) ((C)->Bridge==2 && ((C)->Running || (C)->OffMask || (C)->Phase==90))
#ifdef __cplusplus
extern "C" {
#endif
BOOLEAN QchTakeAuth(UCHAR *Key);
BOOLEAN QchAuthAvailable(VOID);
BOOLEAN QchThermalHeld(VOID);
VOID QchDiscardAuth(VOID);
BOOLEAN QchLoadAuth(VOID);
VOID QchPublish(const QCH_LINK *C);
BOOLEAN QchBatteryGuard(QCH_LINK *C);
VOID QchRemove(VOID);
NTSTATUS QchInit(PDRIVER_OBJECT Driver,PUNICODE_STRING RegistryPath);
#ifdef __cplusplus
}
#endif
