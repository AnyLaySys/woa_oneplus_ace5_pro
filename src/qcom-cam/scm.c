#include "cam.h"

VOID CamScmSlow(ULONGLONG *registers);

static NTSTATUS Complete(CAM *c,ULONGLONG *registers,BOOLEAN fastWaitq) {
    ULONGLONG deadline=KeQueryInterruptTime()+20000000;
    for(ULONG resumed=0;resumed<64;resumed++) {
        if(registers[0]!=1&&registers[0]!=2&&registers[0]!=3) {
            c->ScmPending=FALSE;
            return registers[0]?STATUS_IO_DEVICE_ERROR:STATUS_SUCCESS;
        }
        c->ScmPending=TRUE;
        if(registers[0]==1)return STATUS_DEVICE_BUSY;
        ULONG waitq=(ULONG)registers[1],context=(ULONG)registers[2];
        if(registers[0]==2) {
            BOOLEAN wake=FALSE;
            do {
                ULONGLONG query[8]={fastWaitq?0xc2002403:0x42002403};
                CamScmSlow(query);
                if(query[0])return STATUS_DEVICE_BUSY;
                if((ULONG)query[1]==waitq&&((ULONG)query[2]&3)){wake=TRUE;break;}
                if(query[2]&&query[1]!=waitq)return STATUS_DEVICE_BUSY;
                CamDelay(1000);
            }while(KeQueryInterruptTime()<deadline);
            if(!wake)return STATUS_IO_TIMEOUT;
            RtlZeroMemory(registers,8*sizeof(*registers));registers[0]=0x42002402;
        } else {
            RtlZeroMemory(registers,8*sizeof(*registers));registers[0]=0x42002401;
        }
        registers[1]=1;registers[2]=context;CamScmSlow(registers);
    }

    return STATUS_DEVICE_BUSY;
}

static NTSTATUS ScmAvailable(CAM *c) {
    if(c->ScmPending)return STATUS_DEVICE_BUSY;
    ULONGLONG registers[8]={0x42000601,1,0x0200180a};

    CamScmSlow(registers);

    NTSTATUS status;
    if(registers[0]==1)status=STATUS_DEVICE_BUSY;
    else if((LONG)registers[0]<0)status=STATUS_NOT_SUPPORTED;
    else if(registers[0]||registers[1]!=1)status=STATUS_NOT_SUPPORTED;
    else status=STATUS_SUCCESS;
    c->ScmAvailable=NT_SUCCESS(status);return status;
}

static NTSTATUS WaitqAvailable(CAM *c) {
    if(c->ScmPending||c->CrmPending)return STATUS_DEVICE_BUSY;
    ULONGLONG registers[8]={0xc2002404};

    CamScmSlow(registers);

    if(registers[0]==1){c->ScmPending=TRUE;return STATUS_DEVICE_BUSY;}
    if(registers[0]==2||registers[0]==3){c->ScmPending=TRUE;return STATUS_DEVICE_BUSY;}
    c->ScmWaitqKnown=TRUE;c->ScmFastWaitq=registers[0]==0;
    NTSTATUS status=c->ScmFastWaitq?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;
    return status;
}

NTSTATUS CamEnsureStaticQos(CAM *c) {
    if(!c->Powered)return STATUS_DEVICE_NOT_READY;
    if(c->DmaActive||c->RxActive)return STATUS_DEVICE_BUSY;
    if(c->ScmPending||c->CrmPending||c->TbuPending)return STATUS_DEVICE_BUSY;
    if(c->StaticQosReady)return STATUS_SUCCESS;
    ULONG rt=CamRead(c->Base[CamCpas],0xf0),nrt=CamRead(c->Base[CamCpas],0xf8);
    if(!(rt&1)||!(nrt&1)) {
        return STATUS_DEVICE_NOT_READY;
    }
    NTSTATUS status=STATUS_SUCCESS;
    if(!c->ScmAvailable)status=ScmAvailable(c);
    if(!NT_SUCCESS(status))return status;
    if(!c->ScmWaitqKnown) {
        status=WaitqAvailable(c);
        if(!NT_SUCCESS(status)&&status!=STATUS_NOT_SUPPORTED)return status;
    }
    ULONGLONG registers[8]={0x4200180a,0x83,0,0,0};

    c->StaticQosReady=FALSE;c->ScmPending=TRUE;
    CamScmSlow(registers);status=Complete(c,registers,c->ScmFastWaitq);

    c->StaticQosReady=NT_SUCCESS(status);
    return status;
}
