#include "vooc-curves.h"
static const UCHAR VoocRegisters[]={0x20,0x21,0x24,0x29,6};
static UCHAR VoocSaved[ARRAYSIZE(VoocRegisters)];
static UCHAR VoocSavedMode;
static BOOLEAN VoocTouched;
static const UCHAR VoocChargeModeReg=0x15,VoocChargeModeMask=3;
static const ULONG VoocTemps[]={120,160,210,350,440};

static BOOLEAN QchVoocStop(PSIA_LINK L)
{
    SiaVoocMask(L->Charge.Device,FALSE);
    if(!VoocTouched)return QchWcdStop();
    if(!ScBegin())return FALSE;
    BOOLEAN Ok=ScWriteWire(0x24,0) && ScWriteWire(0x29,0x7f);
    for(ULONG I=0;Ok && I<ARRAYSIZE(VoocRegisters);I++)Ok=ScWriteWire(VoocRegisters[I],VoocSaved[I]);
    ULONG Control;if(Ok)Ok=ScWriteWire(VoocChargeModeReg,VoocSavedMode) &&
        ScReadWire(VoocChargeModeReg,&Control) && Control==VoocSavedMode &&
        ScReadWire(0x24,&Control) && Control==VoocSaved[2] &&
        ScReadWire(6,&Control) && Control==VoocSaved[4];
    BOOLEAN Restored=ScEnd();
    if(Ok && Restored){VoocTouched=FALSE;ScInterval=10;return QchWcdStop();}
    return FALSE;
}

static BOOLEAN QchVoocPrepare(PSIA_LINK L)
{
    if(VoocTouched || !QchScPrepare(L) || !ScBegin())return FALSE;
    BOOLEAN Ok=TRUE;ULONG Value,Mode=0;
    for(ULONG I=0;Ok && I<ARRAYSIZE(VoocRegisters);I++){
        Ok=ScReadWire(VoocRegisters[I],&Value);if(Ok)VoocSaved[I]=(UCHAR)Value;
    }
    if(Ok)Ok=!(VoocSaved[2]&0x81) && ScReadWire(VoocChargeModeReg,&Mode) &&
        (!(Mode&VoocChargeModeMask) || (Mode&VoocChargeModeMask)==VoocChargeModeMask);
    if(Ok){
        VoocSavedMode=(UCHAR)Mode;
        VoocTouched=TRUE;ScInterval=1;
        ULONG AutoMode=Mode|VoocChargeModeMask;
        Ok=(Mode==AutoMode || ScWriteWire(VoocChargeModeReg,(UCHAR)AutoMode)) &&
            ScReadWire(VoocChargeModeReg,&Mode) && Mode==AutoMode;
    }
    if(Ok)Ok=ScWriteWire(6,VoocSaved[4]|4u) && ScReadWire(6,&Value) &&
        Value==(VoocSaved[4]|4u) && ScWriteWire(0x24,2) && ScWriteWord(0x2a,0);
    BOOLEAN Restored=ScEnd();return Ok && Restored && QchWcdStart();
}

static BOOLEAN QchVoocSafe(const QCH_LINK *C,ULONGLONG Now)
{
    ULONG Limit=QchLoadFvLimit(C);
    return QchSupplySafe(C,Now) && C->GuardGood &&
        C->Temperature>=2782 && C->Temperature<ALS_CHARGE_TEMP_LIMIT_DK && C->Soc<95 &&
        Limit && C->PackVoltage<Limit && max(C->Cell1Mv,C->Cell2Mv)*2<Limit &&
        C->UsbOnline && C->UsbVoltage>=4500000 && C->UsbVoltage<=11200000 &&
        !C->SourceEnabled && !C->SourceRole && !C->Moisture && !C->UfcsStarted && !C->PeerRunning &&
        C->OnlineAt && Now-C->OnlineAt<=3000 && C->VoltageAt && Now-C->VoltageAt<=3000 &&
        C->SourceAt && Now-C->SourceAt<=3000 && C->RoleAt && Now-C->RoleAt<=3000 &&
        C->MoistureAt && Now-C->MoistureAt<=3000 &&
        C->UsbTemperatureValid && Now-C->UsbTemperatureAt<=3000 && C->UsbTemperature<4500 &&
        QchLoadCurrent(C) && C->LoadFvAt && Now-C->LoadFvAt<=3000 &&
        C->LoadFccAt && Now-C->LoadFccAt<=3000 && C->LoadFccMaxAt && Now-C->LoadFccMaxAt<=3000;
}

static ULONG QchVoocTempBand(ULONG Temp)
{
    ULONG Index;
    for(Index=0;Index<ARRAYSIZE(VoocTemps) && Temp>=VoocTemps[Index];Index++);
    return Index;
}

static ULONG QchVoocCurveFor(ULONG Soc,ULONG Band)
{
    static const ULONG Socs[]={20,35,55,75,85};
    ULONG Index;
    for(Index=0;Index<ARRAYSIZE(Socs) && Soc>Socs[Index];Index++);
    return QchVoocCurveMap[Index][Band];
}

static ULONG QchVoocCurrent(QCH_LINK *C,ULONGLONG Now)
{
    QCH_VOOC *V=&C->Vooc;ULONG Temp=C->Temperature-2732,Index=QchVoocTempBand(Temp);
    if(Index!=V->Temperature){
        ULONG Curve=QchVoocCurveFor(C->Soc,Index);
        if(Curve==255)return 0;
        V->Temperature=Index;V->CurveId=Curve;V->Step=0;V->StepAt=0;
        V->Limit=min(V->Limit,QchVoocCurves[Curve].Steps[0].Current);
    }
    const QCH_VOOC_STEP *Step=&QchVoocCurves[V->CurveId].Steps[V->Step];
    if(C->CpActive && !V->StepAt && (LONG)C->PackCurrent>=(LONG)V->Target*100-500)V->StepAt=Now;
    if(max(C->Cell1Mv,C->Cell2Mv)>=Step->Mv || (Step->Seconds && V->StepAt && Now-V->StepAt>=Step->Seconds*1000ull)){
        if(Step->Exit || V->Step+1>=QchVoocCurves[V->CurveId].Count)return 0;
        V->Step++;V->StepAt=0;Step++;
    }
    V->Limit=min(V->Limit,Step->Current);
    ULONG Limit=min(V->Limit,QchLoadCurrent(C)/100);
    if(Temp>=420)Limit=min(Limit,40u);else if(Temp>=400)Limit=min(Limit,50u);else if(Temp>=380)Limit=min(Limit,70u);
    ULONG Cell=max(C->Cell1Mv,C->Cell2Mv),Fv=QchLoadFvLimit(C);
    if(!Limit || Fv<7500)return 0;
    ULONG Floor=min(Limit,5u),Ceiling=Fv/2;
    if(!C->CpActive){
        if((V->Model==0x69 || V->Model==0x6a) && Cell+300<=Ceiling && C->PackVoltage+600<=Fv)
            V->Regulated=40;
        else if(Cell+100<=Ceiling && C->PackVoltage+200<=Fv)V->Regulated=15;
        else V->Regulated=Floor;
        V->PreviousCell=Cell;V->RecoveryLimit=0;
        V->SampleAt=C->SampleTimeMs;
    }
    else if(C->SampleTimeMs!=V->SampleAt){
        ULONG Rise=Cell>V->PreviousCell?Cell-V->PreviousCell:0;
        ULONG Delta=Rise?Rise:V->PreviousCell-Cell;
        ULONGLONG Interval=C->SampleTimeMs-V->SampleAt;
        V->SampleAt=C->SampleTimeMs;V->PreviousCell=Cell;
        ULONG Predicted=Cell+2*Rise;
        LONG Ma=(LONG)C->PackCurrent;
        if(Predicted>=Ceiling){
            V->RecoveryLimit=V->Regulated;
            ULONG Drop=Ma>0?((ULONG)Ma+99)/100:1;
            V->Regulated=V->Regulated>Floor+Drop?V->Regulated-Drop:Floor;
        }else if(Cell+25>=Ceiling || Predicted+10>=Ceiling){
            V->RecoveryLimit=0;
            if(Rise && V->Regulated>Floor && (Predicted+10>=Ceiling || (Rise>=3 && Cell+20>=Ceiling)))
                V->Regulated--;
        }else if(V->Current==V->Target && V->Regulated<Limit){
            LONG Error=Ma-(LONG)V->Current*100,Room=(LONG)Limit*100-Ma;
            ULONG Increment=1;
            if(V->Regulated+2<=V->RecoveryLimit && Predicted+120<Ceiling && Rise<=5 &&
               Ma>0 && Error<=500 && Room>=200){
                Increment=Delta<=5 && Predicted+135<Ceiling && Interval>=2500 && Interval<=4000 &&
                    V->Regulated+3<=min(V->RecoveryLimit,Limit) && Room>=300 &&
                    Error>=-300 && Error<=300?3u:2u;
            }
            V->Regulated+=Increment;
            if(V->Regulated>=V->RecoveryLimit)V->RecoveryLimit=0;
        }
    }
    V->Regulated=min(max(V->Regulated,Floor),Limit);
    return V->Regulated;
}

static VOID QchVoocDrainIrq(PSIA_DEVICE D)
{
    if(SiaRead32(D->VoocGpio,4)&1)return;
    SiaVoocMask(D,FALSE);
    InterlockedExchange(&D->VoocPending,1);KeSetEvent(&D->WorkEvent,IO_NO_INCREMENT,FALSE);
}

static BOOLEAN QchVoocHandshakeExpired(const QCH_LINK *C,ULONGLONG Now)
{
    return !C->LoadAt && Now-C->LoadStartAt>=QchVoocHandshakeMs && (!C->AuthVerified || !C->Vooc.Model || C->Vooc.State==0xf2);
}

static VOID QchVoocIrq(PSIA_DEVICE D)
{
    if(!InterlockedExchange(&D->VoocPending,0))return;
    PSIA_LINK L=D->Link;if(!L)return;
    QCH_LINK *C=&L->Charge;QCH_VOOC *V=&C->Vooc;ULONGLONG Now=KeQueryInterruptTime()/10000;
    if(!C->Running || C->Normal!=2 || C->Phase!=220 || C->Closing || QchVoocHandshakeExpired(C,Now))return;
    BOOLEAN Safe=QchVoocSafe(C,Now);
    if(!ScBegin()){C->Fault=40;QchOff(L);return;}
    UCHAR Data[2],Faults[6];ULONG Range=0,Word=0,Command=0,Control;
    BOOLEAN Replied=FALSE;
    BOOLEAN Ok=ScReadBlock(0x27,Data,2);
    if(Ok && (Data[1]&2) && !(Data[1]&0x58)){
        if(!V->Seen && ++V->InitialFrames<=6 && Data[0]!=0xa8)goto check;
        Command=V->State?0:((Data[0]>>5)==4?(Data[0]>>1)&15:Data[0]&15);
        if(Command==2){Ok=ScReadWire(0x0b,&Range);Range=(Range>>6)&3;}
        if(Ok)Ok=QchVoocReply(V,Data[0],(ULONG)KeQueryPerformanceCounter(NULL).QuadPart,Safe,
            V->Target,max(C->Cell1Mv,C->Cell2Mv),Range,&Word);
        if(Ok)Ok=Replied=ScWriteWord(0x25,Word);
    }
check:
    Ok=Ok && ScReadBlock(9,Faults,6) && ScReadWire(2,&Control) &&
        QchVoocCpSafe(Faults,Control,C->CpActive!=0);
    if(Ok && Replied){
        if(V->Curve && Command==4 && V->Allowed)Ok=ScWriteWord(0x2a,0x2002);
        if(Ok && V->Allowed)Ok=ScWriteWire(4,0x36);
        if(Ok && Command==1 && V->Allowed)Ok=ScWriteWord(0x2a,Word);
        if(Ok && Command==2 && V->Allowed && !Range){
            Ok=Safe && !(Faults[2]&0xc0) && ScWriteWire(2,0x7a) && ScWriteWire(2,0x7b);
            if(Ok){C->CpActive=1;C->CpOffVerified=0;if(!C->LoadAt)C->LoadAt=Now;}
        }
        if(Ok){V->Last=Now;C->AuthVerified=V->Verified;C->LoadReqMv=C->UsbVoltage/1000;}
    }
    BOOLEAN Restored=ScEnd();
    if(!Ok || !Restored){C->Fault=41;QchOff(L);return;}
    if(C->CpActive && C->AuthVerified)QchSupported(C,AlsChargeVooc);
    SiaVoocMask(D,TRUE);
    QchVoocDrainIrq(D);
}

static VOID QchVoocPoll(PSIA_LINK L,ULONGLONG Now)
{
    static const ULONG Start[][3]={{0x31,24,0},{0x31,34,0},{0x30,24,0},{0x30,34,0},
        {0x32,16,0},{0x32,39,0},{0x30,56,0},{0x30,8,0},{0x30,10,0},{0x30,11,0},{0x32,10,0},{0x33,5,0}};
    static const ULONG Poll[][2]={{0x32,0},{0x32,1},{0x32,24},{0x32,22},{0x32,9},{0x32,10},{0x30,8},{0x30,10},{0x30,11},{0x32,39},{0x32,5}};
    QCH_LINK *C=&L->Charge;QCH_VOOC *V=&C->Vooc;
    C->LoadFvLimitMv=QchLoadFvLimit(C);
    if(C->Phase==219){
        if(Now<C->LoadNextAt)return;
        if(!ScBegin()){C->Fault=45;QchOff(L);return;}
        BOOLEAN Ok=ScWriteWire(0x20,0x21) && ScWriteWire(0x21,0x80) && ScWriteWire(0x29,0x25);
        if(Ok){SiaVoocMask(C->Device,TRUE);Ok=ScWriteWire(0x24,0x81);}
        BOOLEAN Restored=ScEnd();if(!Ok || !Restored){C->Fault=45;QchOff(L);return;}
        C->Phase=220;C->LoadStartAt=Now;C->Deadline=Now+14887800;
        QchVoocDrainIrq(C->Device);
        return;
    }
    if(C->Phase<220){
        if(Now>=C->Deadline){C->Fault=42;QchOff(L);return;}
        if(C->Waiting)return;
        if(C->Phase==196){if(QchRequest(L,0x32,16,0))C->Phase=197;return;}
        if(C->Phase>=197 && C->Phase<=199){
            ULONG Op=C->Phase==198?0x33:0x32;
            if(!C->ReplyReady || C->ReplyResult || C->ReplyOp!=Op || C->ReplyProp!=16){C->Fault=43;QchOff(L);return;}
            if(C->Phase==197){
                if(!C->VoocEnable){C->Phase=200;return;}
                if(QchRequest(L,0x33,16,0))C->Phase=198;
            }else if(C->Phase==198){
                if(QchRequest(L,0x32,16,0))C->Phase=199;
            }else{
                if(C->VoocEnable){C->Fault=43;QchOff(L);return;}
                C->Phase=200;C->LoadNextAt=Now+300;
            }
            return;
        }
        if(Now<C->LoadNextAt)return;
        ULONG Step=C->Phase-200;
        if(Step && (!C->ReplyReady || C->ReplyResult || C->ReplyOp!=Start[Step-1][0] ||
           C->ReplyProp!=Start[Step-1][1] || (Step>=3 && Step<=7 && C->ReplyValue))){C->Fault=43;QchOff(L);return;}
        if(Step<ARRAYSIZE(Start)){if(QchRequest(L,Start[Step][0],Start[Step][1],Start[Step][2]))C->Phase++;return;}
        if(!QchVoocSafe(C,Now)){C->Fault=44;QchOff(L);return;}
        V->Temperature=QchVoocTempBand(C->Temperature-2732);
        V->CurveId=QchVoocCurveFor(C->Soc,V->Temperature);
        if(V->CurveId==255 || !QchVoocPrepare(L)){C->Fault=45;QchOff(L);return;}
        V->Limit=QchVoocCurves[V->CurveId].Steps[0].Current;V->Target=QchVoocCurrent(C,Now);
        C->Phase=219;C->LoadNextAt=Now+1;return;
    }
    BOOLEAN Safe=QchVoocSafe(C,Now);
    if(Safe)V->Target=QchVoocCurrent(C,Now);
    BOOLEAN Overcurrent=C->CpActive && (LONG)C->PackCurrent>(LONG)QchLoadCurrent(C)+500;
    BOOLEAN HandshakeTimeout=QchVoocHandshakeExpired(C,Now);
    BOOLEAN PowerTimeout=!C->LoadAt && Now-C->LoadStartAt>QchVoocPowerMs;
    BOOLEAN FrameTimeout=V->Allowed && Now-V->Last>200;
    BOOLEAN Expired=Now>=C->Deadline;
    if(!Safe || !V->Target || Overcurrent || HandshakeTimeout || PowerTimeout || FrameTimeout || Expired){
        BOOLEAN Full=QchBatteryFresh(C,Now) && C->LoadFvLimitMv &&
            (C->PackVoltage>=C->LoadFvLimitMv || max(C->Cell1Mv,C->Cell2Mv)*2>=C->LoadFvLimitMv);
        C->LoadStopReason=C->Temperature>=ALS_CHARGE_TEMP_LIMIT_DK?ALS_CHARGE_STOP_TEMPERATURE:Full?1:2;
        C->Fault=C->LoadStopReason==1?0:HandshakeTimeout && Safe?ChargeVoocHandshakeTimeout:46;QchOff(L);return;
    }
    if(!V->Seen && !C->CpActive && (!V->PhyCheckAt || Now-V->PhyCheckAt>=500)){
        V->PhyCheckAt=Now;
        QchVoocDrainIrq(C->Device);
    }
    if(C->Waiting){if(Now-C->Last>900){C->Fault=47;QchOff(L);}return;}
    if(C->ReplyReady && C->ReplyResult){C->Fault=48;QchOff(L);return;}
    if(C->LoadMos){C->Fault=30;QchOff(L);return;}
    if(Now-C->Last>=30){ULONG I=C->LoadQuery%ARRAYSIZE(Poll);if(QchRequest(L,Poll[I][0],Poll[I][1],0))C->LoadQuery++;}
}
