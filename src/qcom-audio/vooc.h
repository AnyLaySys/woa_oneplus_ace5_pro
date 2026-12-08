#pragma once
typedef struct {
    ULONG State,Remaining,Model,Verified,Curve,Allowed,Current,Legacy,LegacySeen;
    ULONG Local,Remote,Next,Seen;
    ULONG CurveId,Step,Limit,Temperature,Target;
    ULONG Probe,InitialFrames;
    ULONG Regulated,PreviousCell;
    ULONGLONG SampleAt;
    ULONGLONG Last,StepAt,PhyCheckAt;
} QCH_VOOC;

static __inline BOOLEAN QchVoocCpSafe(const UCHAR *Faults,ULONG Control,BOOLEAN Active)
{
    return !(Faults[3]&0xf9) && !(Faults[5]&(Active?0xd3:0x93)) &&
        (!Active || (Faults[1]&1)) && ((Control&1)!=0)==(Active!=0);
}

static __inline ULONG QchVoocReverse(ULONG Value,ULONG Bits)
{
    ULONG Result=0;
    while(Bits--){Result=(Result<<1)|(Value&1);Value>>=1;}
    return Result;
}

static __inline BOOLEAN QchVoocReply(QCH_VOOC *V,ULONG Rx,ULONG Random,BOOLEAN Safe,
    ULONG Current,ULONG Cell,ULONG Range,ULONG *Word)
{
    static const UCHAR Curve[]={0x6d,0x1d,0x14,0x77,0x18,0x77};
    static const UCHAR LegacyCurve[]={0x5a,0x40,0x14,0x77,0x28,0x77};
    ULONG Head=(Rx>>5)&7,Move=(Rx>>4)&7,Data=0,Command;
    if(!V->Seen){if(Rx!=0xa8)return FALSE;V->Seen=1;}
    if(Head==5 && Move==3)Move=0;
    if((Head==5 || Move==5) && (Head==5?((Rx>>1)&15):(Rx&15))==4 && (V->Legacy || V->Probe<3)){
        V->Probe++;
        if(Head==5){Head=V->Legacy?3:4;Move=0;}else{Head=0;Move=V->Legacy?3:4;}
    }
    if(Head==5 || Move==5){
        Command=Head==5?(Rx>>1)&15:Rx&15;
        if(Command!=4 && Command!=6)return FALSE;
        Data=Command==4?4:1;
        Head=5;Move=Move==5;
    }else{
        ULONG Frame=V->Legacy?3:4;
        if(Head!=Frame && Move!=Frame)return FALSE;
        if(V->Legacy && ((Rx>>5)==3 || ((Rx>>4)&7)==3))V->LegacySeen=1;
        Command=Head==Frame?(Rx>>1)&15:Rx&15;Move=Head!=Frame;Head=V->Legacy?6:1;
        if(V->Allowed && !V->State && (Command==12 || Command==5 || Command==13))return FALSE;
        if(V->State==0xf1){
            if(V->Remaining==5)Data=V->Next;
            else{
                V->Remote=(V->Remote<<4)|Command;Data=4;
                if(V->Remaining==1){
                    if((V->Remote&0xfefe)!=V->Local)return FALSE;
                    V->Verified=1;V->State=0;
                }
            }
            V->Remaining--;
        }else if(V->State==0xf2){
            V->Model=(V->Model<<4)|Command;Data=4;
            if(!--V->Remaining){
                V->Model&=0x7f;
                if(!V->Model || (!V->Legacy && V->Model!=0x69 && V->Model!=0x6a))return FALSE;
                V->State=0;
            }
        }else if(V->State==0xf3){
            if(Command!=1+(6-V->Remaining)/2)return FALSE;
            Data=(V->Legacy?LegacyCurve:Curve)[V->Remaining-1];
            if(!--V->Remaining){V->Curve=1;V->State=0;}
        }else switch(Command){
        case 4:
            V->Allowed=Safe && V->Verified && V->Model && V->Curve && (!V->Legacy || V->LegacySeen);
            Data=(V->Legacy?12u:0x58u)|V->Allowed;break;
        case 12:{
            ULONG Lo=Random&127,Hi=(Random>>8)&127;
            V->Allowed=0;
            V->Verified=0;V->Remote=0;V->Local=(Hi<<9)|(Lo<<1);
            Data=((Lo>>6)&1)|(((Lo>>4)&1)<<1)|(((Hi>>6)&1)<<2)|((Lo&1)<<3)|((Hi&1)<<4)|
                (((Hi>>4)&1)<<5)|(((Lo>>2)&1)<<6);
            V->Next=((Lo>>3)&1)|(((Hi>>5)&1)<<1)|(((Lo>>5)&1)<<2)|(((Hi>>1)&1)<<3)|
                (((Hi>>2)&1)<<4)|(((Lo>>1)&1)<<5)|(((Hi>>3)&1)<<6);
            V->State=0xf1;V->Remaining=5;break;
        }
        case 5:V->Allowed=0;V->Model=0;V->State=0xf2;V->Remaining=2;Data=10;break;
        case 13:
            if(!V->Verified || !V->Model)return FALSE;
            V->Allowed=0;V->Curve=0;V->State=0xf3;V->Remaining=6;Data=12;break;
        case 2:
            if(!Safe || !V->Allowed || Range>3)return FALSE;
            Data=Range==1?4:Range?2:6;break;
        case 3:
            if(!Safe || !V->Allowed || !Current || Current>91)return FALSE;
            V->Current=Current;Data=QchVoocReverse(Current,7);break;
        case 1:
            if(!Safe || !V->Allowed)return FALSE;
            if(Current!=V->Current)Data=127;
            else Data=QchVoocReverse((min(max(Cell,3404u),4654u)-3404)/10,7);
            break;
        case 10:break;
        default:return FALSE;
        }
    }
    ULONG Bits=QchVoocReverse(Head|(Data<<3),10)>>Move;
    *Word=((Bits&255)<<8)|(Bits>>8);return TRUE;
}
