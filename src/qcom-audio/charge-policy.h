#pragma once
#include "usb.h"
#include "charge.h"

static VOID QchProtocolFailed(QCH_LINK *C,ULONG Mode,BOOLEAN Tested)
{
    if(Tested)C->Tested|=Mode;
    if(C->Probe==Mode)QchProbeDone(C);
    else if(C->Probe==AlsChargeDetect && C->Resume==Mode)C->Probe=C->ProbeRemaining=0;
    if(C->Selection==Mode)C->Selection=0;
}

static VOID QchProtocolUpdate(QCH_LINK *C,ULONGLONG Now)
{
    if(C->OnlineAt && Now-C->OnlineAt<=3000){
        if(C->UsbOnline){
            C->DisconnectAt=0;
            if(!C->Connection && !C->PortRole && !C->SourceRole && !C->SourceEnabled){
                C->Connection=(ULONG)Now;if(!C->Connection)C->Connection=1;
                QchSupported(C,AlsChargeNormal|AlsChargeBypass);
            }
        }else if(C->VoltageAt && Now-C->VoltageAt<=3000 && C->UsbVoltage<1000000){
            if(!C->DisconnectAt)C->DisconnectAt=Now;
            if(Now-C->DisconnectAt>=900 && Now>=C->SwitchUntil){
                C->Connection=C->Supported=C->Tested=C->Selection=C->Probe=C->ProbeRemaining=0;
            }
        }
    }
    ULONG Action=QchTakeProtocol(C->Connection);
    ULONG Active=QchActiveProtocol(C);
    if(C->Probe && C->Probe!=AlsChargeDetect && Now>=C->ProbeUntil){
        C->ProbeRemaining=0;C->Probe=AlsChargeDetect;C->Policy.RetryAt=0;
    }
    if(C->Probe==AlsChargeDetect && Active==C->Resume)C->Probe=0;
    if(!C->Probe && Active && (!C->Selection || Active==C->Selection))C->SwitchUntil=0;
    if(C->AdapterAt && Now-C->AdapterAt<=3000){
        if((C->AdapterType==1 || C->AdapterType==3) && C->Phase==120 && Now-C->LoadAt>=1800)C->Tested|=ALS_CHARGE_FAST_MODES;
        else if(!C->VoocReady)C->Tested|=AlsChargeVooc|AlsChargeLegacyVooc;
    }
    if(Action && C->Connection && C->UsbOnline && !C->Probe){
        ULONG Missing=ALS_CHARGE_FAST_MODES&~C->Tested;
        if(Action==AlsChargeDetect && Active && Missing && C->GuardGood){
            C->Probe=Missing&(0u-Missing);
            C->ProbeRemaining=Missing;C->Resume=Active;C->ProbeUntil=Now+QchScanMs;
        }else if(Action!=AlsChargeDetect && (C->Supported&Action))C->Selection=Action;
        else return;
        if(QchTarget(C)==AlsChargeVooc)C->Policy.VoocTried=0;
        C->Policy.Attempts=0;C->Policy.PollAt=0;
        if(!C->Running && C->Phase!=90){C->Policy.RetryAt=0;}
    }
}

static ULONG QchPolicyNext(QCH_LINK *C,ULONGLONG Now)
{
    QCH_POLICY *P=&C->Policy;
    ULONG Target=QchTarget(C);
    if(C->Closing || Now<P->PollAt)return ChargeNone;
    P->PollAt=Now+((C->Probe || (Target && Target!=QchActiveProtocol(C)) || (C->PortOnline && !C->Running))?0u:300u);
    if(C->Bridge==3 || C->Phase==92)return ChargeNone;
    if(C->Bridge==2 && C->OnlineAt && Now-C->OnlineAt<=3000){
        if(!C->UsbOnline && C->VoltageAt && Now-C->VoltageAt<=3000 && C->UsbVoltage<1000000){
            if(!P->OfflineAt)P->OfflineAt=Now;
            if(Now-P->OfflineAt<900 || Now<C->SwitchUntil)return ChargeNone;
            P->VoocTried=FALSE;P->Normal=P->Attempts=0;P->RetryAt=0;
            return ChargeRelease;
        }
        P->OfflineAt=0;
    }
    if(C->Running || C->Phase==90){
        P->Active=1;
        if(C->Running && (!C->BypassState || C->BypassState==QchBypassSupply) && Target &&
           (Target==AlsChargeBypass?C->BypassState!=QchBypassSupply:QchProtocol(C)!=Target || C->BypassState==QchBypassSupply) &&
           (Target==AlsChargeBypass?QchSupplySafe(C,Now):C->GuardGood && QchBatteryFresh(C,Now)) &&
           (Target==AlsChargeNormal || Target==AlsChargeBypass || QchFastAdapter(C))){C->SwitchUntil=Now+QchResetMs;P->Attempts=0;return ChargeStop;}
        // Initial USB classification can settle after ordinary charging starts.
        // Leave that path through its verified shutdown before trying fast charge.
        if(!Target && C->Running && C->Normal==1 && C->Phase==120 && !P->Normal && !P->VoocTried &&
           C->VoocReady && C->AdapterType==2 && C->AdapterAt && Now-C->AdapterAt<=3000 &&
           C->UsbOnline && C->UsbVoltage>=4500000 && C->UsbVoltage<=5500000 && C->GuardGood &&
           QchSupplySafe(C,Now) && !C->SourceEnabled && !C->SourceRole && !C->Moisture)
            return ChargeStop;
        return ChargeNone;
    }
    if(C->Command || C->Waiting || (C->BypassState && C->BypassState!=QchBypassReady) || C->Bridge==1)return ChargeNone;
    if(C->Bridge==2 && QchThermalHeld())P->Hold=3;
    if(QchBatteryFresh(C,Now)){
        if((P->Hold==2 && C->Soc<=96 && !(C->BatteryStatus&0x20) && C->Cell1Mv<4350 && C->Cell2Mv<4350) ||
           (P->Hold==3 && C->Temperature<=ALS_CHARGE_TEMP_RESUME_DK)){P->Hold=0;}
    }
    if(C->Bridge==2){
        if(P->Active && (C->Phase==91 || C->Phase==99)){
            P->Active=0;
            ULONG Mode=QchProtocol(C);
            BOOLEAN Reliable=(C->UsbOnline || Now<C->SwitchUntil) && C->GuardGood && QchBatteryFresh(C,Now);
            if(C->Fault && (Mode==AlsChargeVooc || Reliable)){
                BOOLEAN Tested=Mode==AlsChargeVooc?
                    C->Fault==ChargeVoocHandshakeTimeout || (C->Vooc.State==0xf2 && !C->Vooc.Remaining):
                    Mode==AlsChargeLegacyVooc?C->Fault==ChargeVoocHandshakeTimeout:
                    Mode==AlsChargeQc?C->Fault==ChargeQcUnavailable:
                    Mode==AlsChargeUfcs && (C->Fault==2 || C->Fault==18 || C->Fault==21 || C->Fault==25 || C->Fault==26);
                QchProtocolFailed(C,Mode,Tested && Reliable);
            }
            if(C->LoadStopReason==1){P->Hold=2;P->Attempts=0;}
            else if(C->LoadStopReason==ALS_CHARGE_STOP_TEMPERATURE){P->Hold=3;P->Attempts=0;P->RetryAt=0;}
            else if(!C->Fault && !C->LoadStopReason && (C->Probe || C->Selection))P->RetryAt=0;
            else if(C->Probe)P->RetryAt=0;
            else if(Mode==AlsChargeUfcs && C->Fault==18 && !C->LoadAt && P->Attempts<3)P->RetryAt=0;
            else if(Mode==AlsChargeVooc && C->Fault && C->Phase==91)P->RetryAt=0;
            else if((Mode==AlsChargeQc || Mode==AlsChargeLegacyVooc) && C->Fault){P->RetryAt=0;if(!C->Probe)P->Normal=1;}
            else if(C->Normal==1 && !C->Fault && !C->LoadStopReason &&
                    C->AdapterType==2 && !P->Normal && !P->VoocTried)P->RetryAt=0;
            else if(!C->BypassMa)P->RetryAt=Now+QchControlMs;
            if(!P->Normal && !C->AuthVerified && !C->LoadReqMv &&
               ((C->Fault>=2 && C->Fault<=5) || C->Fault==18 || C->Fault==21 || (C->Fault>=23 && C->Fault<=26))){
                P->Normal=1;P->Attempts=0;P->RetryAt=0;
            }
            if(Target==AlsChargeBypass && C->Fault)P->Attempts=1;
            return ChargeNone;
        }
        BOOLEAN Manual=Target==AlsChargeBypass;
        if(Manual || P->Hold || Now<P->RetryAt){
            if(Manual){if(P->Attempts || ((C->Tested&AlsChargeUfcs) && !(C->Supported&AlsChargeUfcs)))return ChargeNone;}
            else if(!P->Hold || (C->Selection && C->Selection!=AlsChargeUfcs))return ChargeNone;
            if(C->BypassState!=QchBypassReady || (Manual?!QchFastAdapter(C):C->AdapterType!=2) || !QchSupplySafe(C,Now) || C->Moisture || C->SourceRole || C->SourceEnabled ||
               !C->InputAt || Now-C->InputAt>3000 || (LONG)C->UsbLimitUa<500000)return ChargeNone;
            if(!QchAuthAvailable())return ChargeKey;
            if(Manual){P->Attempts=1;C->SwitchUntil=Now+QchResetMs;}
            P->Active=1;return ChargeBypass;
        }
        if(P->Attempts>=3){if(!P->RetryAt){P->RetryAt=Now+QchControlMs;return ChargeNone;}P->Attempts=0;}
        P->RetryAt=0;
        if(!C->GuardGood || !QchBatteryFresh(C,Now)){
            if(C->Temperature>=ALS_CHARGE_TEMP_LIMIT_DK){P->Hold=3;P->Attempts=0;P->RetryAt=0;}
            return ChargeNone;
        }
        if(C->Soc>=99 && (C->BatteryStatus&0x20)){P->Hold=2;return ChargeNone;}
        if(!C->OnlineAt || Now-C->OnlineAt>3000 || !C->VoltageAt || Now-C->VoltageAt>3000 ||
           !C->SourceAt || Now-C->SourceAt>3000 || !C->RoleAt || Now-C->RoleAt>3000 ||
           !C->MoistureAt || Now-C->MoistureAt>3000)return ChargeNone;
        if(!C->UsbOnline || C->UsbVoltage<4500000 || C->UsbVoltage>5500000 || C->SourceEnabled || C->SourceRole || C->Moisture)return ChargeNone;
        if(!QchFastAdapter(C) && C->AdapterType!=1 && C->AdapterType!=3)return ChargeNone;
        if(C->LoadMos || C->PeerRunning)return ChargeStop;
        if(Target==AlsChargeQc || (!Target && !P->Normal && C->AdapterType>=0x80 && C->AdapterType<=0x82)){
            P->Attempts++;P->Active=1;return ChargeQc;
        }
        if(Target==AlsChargeLegacyVooc && C->VoocReady && QchFastAdapter(C)){
            P->Attempts++;P->Active=1;return ChargeLegacyVooc;
        }
        if(C->VoocReady && QchFastAdapter(C) && !P->VoocTried && (Target==AlsChargeVooc || (!Target && !P->Normal))){
            P->VoocTried=TRUE;P->Active=1;return ChargeVooc;
        }
        if(Target==AlsChargeVooc && QchFastAdapter(C))return ChargeNone;
        if(Target==AlsChargeNormal || (!Target && P->Normal) || !QchFastAdapter(C)){P->Attempts++;P->Active=1;return ChargeNormal;}
        if(!QchAuthAvailable())return ChargeKey;
        P->Attempts++;P->Active=1;return ChargeStart;
    }
    if(!C->PortAt || Now-C->PortAt>3000)return ChargeNone;
    if(!C->PortOnline){
        if(!P->OfflineAt)P->OfflineAt=Now;
        if(Now-P->OfflineAt>=900){P->VoocTried=FALSE;P->Hold=P->Attempts=P->Active=P->Normal=0;P->RetryAt=0;}
        return ChargeNone;
    }
    P->OfflineAt=0;
    if(P->Hold || P->Attempts>=3 || Now<P->RetryAt || !QchBatteryFresh(C,Now) ||
       (!C->GuardGood && C->Temperature<ALS_CHARGE_TEMP_LIMIT_DK) || C->PortRole || C->PortMoisture ||
       C->PortVoltage<4500000 || C->PortVoltage>5500000 || C->OtgPhase!=OtgWatch)return ChargeNone;
    return ChargeAcquire;
}
