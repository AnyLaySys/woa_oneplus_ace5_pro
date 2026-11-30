#pragma once

static inline NTSTATUS CamRawNocSample(PUCHAR noc,QCAM_RAW_NOC_STATE *state,ULONG phase) {
    if(!noc||!state||phase>=4||(phase&&!state->Owned))return STATUS_INVALID_PARAMETER;
    if(state->SampleMask&(1u<<phase))return STATUS_DEVICE_BUSY;
    ULONG valid=CamRead(noc,0x10);
    if(valid&~1u){state->Status=(ULONG)STATUS_IO_DEVICE_ERROR;return STATUS_IO_DEVICE_ERROR;}
    state->Words[phase][0]=valid;state->Count[phase]=1;
    if(valid)for(ULONG i=1;i<9;i++) {
        state->Words[phase][i]=CamRead(noc,0x1c+i*4);state->Count[phase]++;
    }
    if(CamRead(noc,0x10)!=valid||(phase&&CamRead(noc,8)!=state->ControlAtStart)) {
        state->Status=(ULONG)STATUS_IO_DEVICE_ERROR;return STATUS_IO_DEVICE_ERROR;
    }
    state->SampleMask|=1u<<phase;
    if(valid)state->Status=(ULONG)STATUS_DATA_ERROR;
    return STATUS_SUCCESS;
}

static inline NTSTATUS CamRawNocBegin(PUCHAR noc,QCAM_RAW_NOC_STATE *state) {
    if(!noc||!state)return STATUS_INVALID_PARAMETER;
    if(state->Owned)return STATUS_DEVICE_BUSY;
    RtlZeroMemory(state,sizeof(*state));
    state->ControlBefore=CamRead(noc,8);
    if(state->ControlBefore&~1u){state->Status=(ULONG)STATUS_NOT_SUPPORTED;return STATUS_NOT_SUPPORTED;}
    NTSTATUS status=CamRawNocSample(noc,state,0);
    if(!NT_SUCCESS(status))return status;
    if(state->Words[0][0])return STATUS_DATA_ERROR;
    if(CamRead(noc,8)!=state->ControlBefore||CamRead(noc,0x10)) {
        state->Status=(ULONG)STATUS_DEVICE_BUSY;return STATUS_DEVICE_BUSY;
    }
    state->ControlAtStart=state->ControlBefore|1u;
    state->Owned=1;state->RestoreStatus=(ULONG)STATUS_PENDING;
    CamWrite(noc,8,state->ControlAtStart);
    if(CamRead(noc,8)!=state->ControlAtStart) {
        state->Status=(ULONG)STATUS_IO_DEVICE_ERROR;return STATUS_IO_DEVICE_ERROR;
    }
    return STATUS_SUCCESS;
}

static inline NTSTATUS CamRawNocFinish(PUCHAR noc,QCAM_RAW_NOC_STATE *state) {
    if(!noc||!state)return STATUS_INVALID_PARAMETER;
    if(!state->Owned)return STATUS_SUCCESS;
    if(!(state->SampleMask&8u)) {
        NTSTATUS sampled=CamRawNocSample(noc,state,3);
        if(!NT_SUCCESS(sampled))state->Status=(ULONG)sampled;
    }
    CamWrite(noc,8,state->ControlBefore);
    state->ControlRestored=CamRead(noc,8);
    state->RestoreStatus=state->ControlRestored==state->ControlBefore?STATUS_SUCCESS:(ULONG)STATUS_IO_DEVICE_ERROR;
    if(!state->RestoreStatus)state->Owned=0;
    return (NTSTATUS)state->RestoreStatus;
}
