#pragma once

static NTSTATUS CamTbuBootRead(PUCHAR hf,PUCHAR sf,QCAM_TBU_BOOT_STATE *state) {
    if(!hf||!sf||!state)return STATUS_INVALID_PARAMETER;
    const PUCHAR bases[]={hf,sf};
    for(ULONG n=0;n<2;n++) {
        PUCHAR base=bases[n];
        state->Id[n]=CamRead(base,0);
        if(!state->Id[n]||state->Id[n]==MAXULONG)return STATUS_DEVICE_NOT_READY;
        for(ULONG i=0;i<2;i++) {
            state->Outstanding[n][i]=CamRead64(base,0xc10+i*0x10);
            if(state->Outstanding[n][i])return STATUS_DEVICE_BUSY;
        }
        for(ULONG i=0;i<2;i++)state->First[n][i]=CamRead(base,0x18+i*8);
        for(ULONG i=0;i<2;i++) {
            state->Second[n][i]=CamRead(base,0x18+i*8);
            if(state->First[n][i]==MAXULONG||state->First[n][i]!=state->Second[n][i])return STATUS_IO_DEVICE_ERROR;
            state->Count++;
        }
        if(CamRead(base,0)!=state->Id[n]||CamRead64(base,0xc10)||CamRead64(base,0xc20))return STATUS_DEVICE_BUSY;
    }
    return STATUS_SUCCESS;
}
