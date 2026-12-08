#pragma once
#define ALS_CHARGE_CONTROL 0x226044u
#define ALS_CHARGE_APP_READ 0x226048u
#define ALS_CHARGE_APP_LISTEN 0x22604cu
#define ALS_CHARGE_CONTROL_ABI 2u
#define ALS_CHARGE_TEMP_LIMIT_DK 3182u
#define ALS_CHARGE_TEMP_RESUME_DK 3163u
#define ALS_CHARGE_UFCS_DERATE_DK 3173u
#define ALS_CHARGE_STOP_TEMPERATURE 4u
enum {AlsChargeNormal=1,AlsChargeVooc=2,AlsChargeUfcs=4,AlsChargeDetect=8,AlsChargeBypass=64};
#define ALS_CHARGE_FAST_MODES (AlsChargeVooc|AlsChargeUfcs)
typedef struct {ULONG Connection,Action;} ALS_CHARGE_REQUEST;
typedef struct {ULONG Abi,Connection,Supported,Tested,Active,Target,Busy;} ALS_CHARGE_CONTROL_DATA;
typedef struct {
    ALS_CHARGE_CONTROL_DATA Control;
    ULONG Valid,Soc,Temperature,PackMv;
    LONG PackMa;
    ULONG Remaining,Cell1,Cell2,UsbMv,Hold,FullMah;
    ULONGLONG SampleTimeMs,UsbSampleTimeMs;
} ALS_CHARGE_APP_DATA;
