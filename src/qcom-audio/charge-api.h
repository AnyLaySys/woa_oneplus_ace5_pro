#pragma once
#define ALS_CHARGE_STATUS 0x222040u
#define ALS_CHARGE_CONTROL 0x226044u
#define ALS_CHARGE_APP_READ 0x226048u
#define ALS_CHARGE_APP_LISTEN 0x22604cu
#define ALS_CHARGE_CONTROL_ABI 2u
#define ALS_CHARGE_ABI 1u
#define ALS_CHARGE_STATUS_BASE_SIZE 208u
#define ALS_CHARGE_TEMP_LIMIT_DK 3182u
#define ALS_CHARGE_TEMP_RESUME_DK 3163u
#define ALS_CHARGE_UFCS_DERATE_DK 3173u
#define ALS_CHARGE_STOP_TEMPERATURE 4u
typedef struct _ALS_CHARGE_STATUS_DATA {
    ULONG Abi,Revision,Bridge,Phase,Running,Fault;
    ULONG Pending,AuthReady,AuthVerified,Online,UsbMv,SourceEnabled;
    ULONG SourceRole,Moisture,Adapter,OnlineAge,VoltageAge,SourceAge;
    ULONG RoleAge,MoistureAge,BatteryAge,Guard,CellValid,Temperature;
    ULONG PackMv,PackMa,Soc,Remaining,Cell1,Cell2;
    ULONG BatteryStatus,Mos,CpActive,CpOff,CpTouched,ReservedCp;
    ULONG Cv,StopReason,FvMv,RequestedMv,RequestedMa,PortOnline;
    ULONG PortMv,PortRole,PortMoisture,PortAge,OtgPhase,OtgFault;
    ULONG UfcsStarted,PeerRunning,ReservedSource[2];
    ULONG BypassState,ReservedBypass[2],InputLimitUa,InputAge,ReservedCable[2];
    ULONG Protocol,AdapterModel;
} ALS_CHARGE_STATUS_DATA;

enum {AlsChargeNormal=1,AlsChargeVooc=2,AlsChargeUfcs=4,AlsChargeDetect=8,AlsChargeQc=16,AlsChargeLegacyVooc=32,AlsChargeBypass=64};
#define ALS_CHARGE_FAST_MODES (AlsChargeVooc|AlsChargeUfcs|AlsChargeQc|AlsChargeLegacyVooc)
typedef struct {ULONG Connection,Action;} ALS_CHARGE_REQUEST;
typedef struct {ULONG Abi,Connection,Supported,Tested,Active,Target,Busy;} ALS_CHARGE_CONTROL_DATA;
typedef struct {
    ALS_CHARGE_CONTROL_DATA Control;
    ULONG Valid,Soc,Temperature,PackMv;
    LONG PackMa;
    ULONG Remaining,Cell1,Cell2,UsbMv,Hold,FullMah;
    ULONGLONG SampleTimeMs,UsbSampleTimeMs;
} ALS_CHARGE_APP_DATA;
