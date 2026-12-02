#pragma once

static BOOLEAN CamFdRouteProbeReady(const QCAM_ISP_FD_STATE *state,PUCHAR noc,PUCHAR hf,PUCHAR sf,PUCHAR tfe,
    BOOLEAN owned,BOOLEAN powered,BOOLEAN busOn) {
    return state&&(state->Profile==42||state->Profile==43)&&noc&&hf&&sf&&tfe&&owned&&powered&&busOn;
}

static VOID CamFdRouteProbeRead(QCAM_ISP_FD_STATE *state,PUCHAR noc,PUCHAR hf,PUCHAR sf,PUCHAR tfe,
    ULONG phase,BOOLEAN owned,BOOLEAN powered,BOOLEAN busOn) {
    if(phase>=4||!CamFdRouteProbeReady(state,noc,hf,sf,tfe,owned,powered,busOn)||
       (state->Route.PhaseMask&(1u<<phase)))return;
    const ULONG offsets[]={0x4630,0x4634,0x4638,0x4640,0x4648,
        0x4830,0x4834,0x4838,0x4840,0x4848,0x4a30,0x4a34,0x4a38,0x4a40,0x4a48,
        0x4c38,0x5230,0x5234,0x5238,0x5240,0x5248};
    for(ULONG i=0;i<21;i++)state->Route.Qos[phase][i]=CamRead(noc,offsets[i]);
    const PUCHAR bases[]={hf,sf};
    for(ULONG n=0;n<2;n++)for(ULONG port=0;port<2;port++) {
        state->Route.TbuStatus[phase][n][port]=CamRead(bases[n],0xc00+port*8);
        state->Route.Outstanding[phase][n][port]=CamRead64(bases[n],0xc10+port*0x10);
    }
    state->Route.Irq[phase][0]=CamRead(tfe,0x88);state->Route.Irq[phase][1]=CamRead(tfe,0x90);
    state->Route.NocValid[phase]=CamRead(noc,0x10);
    if(phase==2)state->Route.FaultPoll=state->NocPollCount;
    state->Route.PhaseMask|=1u<<phase;
}

static VOID CamFdRouteProbePoll(QCAM_ISP_FD_STATE *state,PUCHAR noc,PUCHAR hf,PUCHAR sf,PUCHAR tfe,
    BOOLEAN owned,BOOLEAN powered,BOOLEAN busOn,BOOLEAN active) {
    if(!active||!CamFdRouteProbeReady(state,noc,hf,sf,tfe,owned,powered,busOn))return;
    const PUCHAR bases[]={hf,sf};
    for(ULONG n=0;n<2;n++)for(ULONG port=0;port<2;port++) {
        ULONGLONG value=CamRead64(bases[n],0xc10+port*0x10);
        state->Route.Seen[n][port]|=value;
        if(value)state->Route.Nonzero[n][port]++;
    }
    state->Route.Samples++;
}
