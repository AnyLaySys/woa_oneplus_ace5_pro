#include "charge-policy.h"
static BOOLEAN QchSharedPoll(PSIA_LINK L,ULONGLONG Now)
{
    QCH_LINK *C=&L->Charge;SIA_USB *U=&L->Usb;
    C->PortOnline=U->Otg.Live[1];C->PortVoltage=U->Otg.Live[2];C->PortRole=U->Otg.Live[0];C->PortMoisture=U->Otg.Live[3];C->PortAt=U->OnlineAt;
    if(C->Bridge==0){C->UsbOnline=C->PortOnline;C->UsbVoltage=C->PortVoltage;C->OnlineAt=U->OnlineAt;}
    if(Now-C->GuardAt>=300){
        QchBatteryGuard(C);
        Now=KeQueryInterruptTime()/10000;
    }
    C->OtgPhase=U->Otg.Phase;C->OtgFault=U->Otg.Fault;
    QchProtocolUpdate(C,Now);
    ULONG Action=QchPolicyNext(C,Now);
    if(Action==ChargeKey && !QchLoadAuth()){
        if(QchTarget(C)==AlsChargeUfcs)QchProtocolFailed(C,AlsChargeUfcs,FALSE);
        C->Policy.Normal=1;C->Policy.Attempts=QchTarget(C)==AlsChargeBypass?1u:0u;C->Policy.RetryAt=0;
    }
    if(Action==ChargeStop || Action==ChargeStart || Action==ChargeNormal || Action==ChargeBypass || Action==ChargeVooc || Action==ChargeQc || Action==ChargeLegacyVooc)C->Command=Action;
    if((Action==ChargeAcquire && C->Bridge==0) || (C->Bridge==3 && !C->Closing && Now>=C->Deadline+QchControlMs)){
        C->Bridge=1;C->Deadline=Now+QchControlMs;OtgShutdown(&U->Otg,Now);
    }
    if(Action==ChargeRelease && C->Bridge==2 && !C->Running && !C->OffMask && !C->UfcsStarted && C->Phase!=92 && !C->Waiting && !C->BypassState){
        QchDiscardAuth();RtlZeroMemory(&U->Otg,sizeof(U->Otg));RtlZeroMemory(&C->Policy,sizeof(C->Policy));C->Bridge=0;
    }
    if(C->Bridge==1){
        if(!U->Otg.Touched&&!U->Otg.Pending&&U->Otg.Phase==OtgDone){C->Bridge=2;C->Waiting=FALSE;C->Last=0;C->Query=0;C->SourceAt=C->RoleAt=C->MoistureAt=C->OnlineAt=C->VoltageAt=0;C->AdapterType=0xffffffffu;}
        else if(Now>=C->Deadline){C->Bridge=3;}
    }
    C->OtgPhase=U->Otg.Phase;C->OtgFault=U->Otg.Fault;
    if(C->Bridge==2)QchPoll(L);
    QchPublish(C);
    return C->Bridge>=2;
}
