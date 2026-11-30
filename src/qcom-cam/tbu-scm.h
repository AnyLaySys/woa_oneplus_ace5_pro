#pragma once

static NTSTATUS CamTbuScmQuery(QCAM_TBU_SCM_STATE *state,BOOLEAN *pending) {
    if(*pending)return STATUS_DEVICE_BUSY;
    if(state->Direct.Status||state->Direct.Count!=4||
       state->Direct.Id[0]!=0x003546eb||state->Direct.Id[1]!=0x0035e224)return STATUS_DEVICE_NOT_READY;
    for(ULONG n=0;n<2;n++)for(ULONG i=0;i<2;i++)if(state->Direct.Outstanding[n][i])return STATUS_DEVICE_BUSY;
    if(state->Count||state->SuccessMask)return STATUS_INVALID_DEVICE_STATE;
    const ULONG addresses[]={0x17d2000,0x17d2018,0x17d2020,0x17d1000,0x17d1018,0x17d1020};
    RtlCopyMemory(state->Address,addresses,sizeof(addresses));
    ULONGLONG registers[8]={0x42000601,1,0x02000501};
    *pending=TRUE;CamScmSlow(registers);
    RtlCopyMemory(state->Capability,registers,sizeof(registers));
    *pending=registers[0]==1||registers[0]==2||registers[0]==3;
    if(*pending)return STATUS_DEVICE_BUSY;
    if(registers[0]||registers[1]!=1)return STATUS_NOT_SUPPORTED;
    for(ULONG i=0;i<RTL_NUMBER_OF(addresses);i++) {
        RtlZeroMemory(registers,sizeof(registers));registers[0]=0xc2000501;registers[1]=1;registers[2]=addresses[i];
        *pending=TRUE;CamScmSlow(registers);
        RtlCopyMemory(state->Return[i],registers,sizeof(registers));state->Count++;
        *pending=registers[0]==1||registers[0]==2||registers[0]==3;
        if(*pending)return STATUS_DEVICE_BUSY;
        if(!registers[0])state->SuccessMask|=1u<<i;
    }
    return STATUS_SUCCESS;
}
