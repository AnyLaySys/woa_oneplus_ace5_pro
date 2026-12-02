#pragma once

static inline BOOLEAN CamIspNocSparseFault(PUCHAR noc) {
    if(!noc||CamRead(noc,0x10)!=1)return FALSE;
    const ULONG expected[]={1,0x114,0,0x11,0,0,0,0,0};
    for(ULONG i=1;i<9;i++)if(CamRead(noc,0x1c+i*4)!=expected[i])return FALSE;
    return TRUE;
}

static inline NTSTATUS CamIspNocClearMatched(PUCHAR noc,const QCAM_NOC_CLEAR_OPTIONS *options) {
    if(!noc||!options||options->Size!=sizeof(*options)||options->Abi!=QCAM_ABI||
       options->Control>1||options->Words[0]!=1)return STATUS_INVALID_PARAMETER;
    if(CamRead(noc,8)!=options->Control)return STATUS_DEVICE_BUSY;
    ULONG valid=CamRead(noc,0x10);
    if(!valid)return STATUS_SUCCESS;
    if(valid!=options->Words[0])return STATUS_DEVICE_BUSY;
    for(ULONG i=1;i<9;i++)if(CamRead(noc,0x1c+i*4)!=options->Words[i])return STATUS_DEVICE_BUSY;
    if(CamRead(noc,8)!=options->Control||CamRead(noc,0x10)!=valid)return STATUS_DEVICE_BUSY;
    CamWrite(noc,0x18,1);
    return CamRead(noc,0x10)==0?STATUS_SUCCESS:STATUS_IO_DEVICE_ERROR;
}

static inline NTSTATUS CamIspNocBegin(PUCHAR noc,QCAM_ISP_FD_STATE *state) {
    if(!noc||!state||(state->Profile<38||state->Profile>47)||
       (state->Stage&31)!=7||state->NocLoggerOwned)return STATUS_DEVICE_NOT_READY;
    state->NocLoggerBefore=CamRead(noc,8);
    state->NocBeforeValid=CamRead(noc,0x10);
    state->NocStatus=STATUS_SUCCESS;state->NocRestoreStatus=STATUS_SUCCESS;
    if((state->NocLoggerBefore&~1u)||(state->NocBeforeValid&~1u)) {
        state->NocStatus=(ULONG)STATUS_NOT_SUPPORTED;return STATUS_NOT_SUPPORTED;
    }
    if(state->NocBeforeValid) {
        state->NocAfter[0]=state->NocBeforeValid;state->NocAfterCount=1;
        for(ULONG i=1;i<9;i++){state->NocAfter[i]=CamRead(noc,0x1c+i*4);state->NocAfterCount++;}
        state->NocStatus=(ULONG)STATUS_DATA_ERROR;return STATUS_DATA_ERROR;
    }
    state->NocLoggerOwned=1;state->NocRestoreStatus=(ULONG)STATUS_PENDING;
    CamWrite(noc,8,state->NocLoggerBefore|1u);
    state->NocLoggerAtStart=CamRead(noc,8);
    if(state->NocLoggerAtStart!=(state->NocLoggerBefore|1u)) {
        state->NocStatus=(ULONG)STATUS_IO_DEVICE_ERROR;return STATUS_IO_DEVICE_ERROR;
    }
    return STATUS_SUCCESS;
}

static inline NTSTATUS CamIspNocFinish(PUCHAR noc,QCAM_ISP_FD_STATE *state) {
    if(!noc||!state)return STATUS_INVALID_PARAMETER;
    if(!state->NocLoggerOwned)return STATUS_SUCCESS;
    state->NocAfterCount=1;state->NocAfter[0]=CamRead(noc,0x10);
    if(state->NocAfter[0]&~1u)state->NocStatus=(ULONG)STATUS_IO_DEVICE_ERROR;
    else if(state->NocAfter[0]) {
        for(ULONG i=1;i<9;i++){state->NocAfter[i]=CamRead(noc,0x1c+i*4);state->NocAfterCount++;}
        state->NocStatus=(ULONG)STATUS_DATA_ERROR;
    }
    if(CamRead(noc,8)!=(state->NocLoggerBefore|1u))state->NocStatus=(ULONG)STATUS_IO_DEVICE_ERROR;
    CamWrite(noc,8,state->NocLoggerBefore);
    state->NocLoggerRestored=CamRead(noc,8);
    state->NocRestoreStatus=state->NocLoggerRestored==state->NocLoggerBefore?STATUS_SUCCESS:(ULONG)STATUS_IO_DEVICE_ERROR;
    if(!state->NocRestoreStatus)state->NocLoggerOwned=0;
    return (NTSTATUS)state->NocRestoreStatus;
}
