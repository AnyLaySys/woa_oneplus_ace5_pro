#pragma once

static VOID CamDmaFaultBankRead(PUCHAR mmu,ULONG bank,QCAM_ISP_ANDROID_DMA_FAULT_BANK *sample,BOOLEAN owned) {
    ULONG context=0x80000+bank*4096;
    sample->FsrBefore=CamRead(mmu,context+0x58);
    if(owned||CamSmmuFault(sample->FsrBefore)) {
        sample->DetailMeasured=1;
        sample->FarLow=CamRead(mmu,context+0x60);sample->FarHigh=CamRead(mmu,context+0x64);
        sample->Fsynr0=CamRead(mmu,context+0x68);sample->Fsynr1=CamRead(mmu,context+0x6c);
        sample->Cbfrsynra=CamRead(mmu,0x1400+bank*4);sample->Sctlr=CamRead(mmu,context);
    }
    sample->FsrAfter=CamRead(mmu,context+0x58);
}

static VOID CamDmaFaultRead(PUCHAR mmu,PUCHAR noc,QCAM_ISP_ANDROID_DMA_FAULT_STATE *state,
    ULONG bank,ULONG slot,ULONG poll,ULONG location,ULONG discard) {
    if(!mmu||!noc||!state||state->Captured)return;
    state->Size=sizeof(*state);state->Abi=QCAM_ABI;state->Captured=1;
    ULONGLONG qpc;
    state->Status=(ULONG)STATUS_NOT_SUPPORTED;state->StartTime=KeQueryInterruptTimePrecise(&qpc);
    state->OwnedBank=bank;state->RouteSlot=slot;state->Poll=poll;state->Location=location;state->DiscardSofs=discard;
    if(CamRead(mmu,0x20)!=0x4c017e84||CamRead(mmu,0x24)!=0x60000053||bank>=83||slot>=128) {
        state->EndTime=KeQueryInterruptTimePrecise(&qpc);return;
    }
    const ULONG globalOffsets[]={0x48,0x50,0x54,0x58};
    CamDmaFaultBankRead(mmu,bank,&state->Banks[bank],TRUE);
    for(ULONG i=0;i<4;i++)state->GlobalBefore[i]=CamRead(mmu,globalOffsets[i]);
    state->RouteSmr=CamRead(mmu,0x800+slot*4);state->RouteControl=CamRead(mmu,0xc00+slot*4);
    state->Noc[0]=CamRead(noc,0x10);
    if(state->Noc[0]==1)for(ULONG i=1;i<9;i++)state->Noc[i]=CamRead(noc,0x1c+i*4);
    for(ULONG i=0;i<83;i++) {
        if(i!=bank)CamDmaFaultBankRead(mmu,i,&state->Banks[i],FALSE);
        if(CamSmmuFault(state->Banks[i].FsrBefore|state->Banks[i].FsrAfter))state->FaultCount++;
        state->BankCount++;
    }
    for(ULONG i=0;i<132;i++) {
        state->Smr[i]=CamRead(mmu,0x800+i*4);state->S2cr[i]=CamRead(mmu,0xc00+i*4);state->SlotCount++;
    }
    for(ULONG i=0;i<4;i++)state->GlobalAfter[i]=CamRead(mmu,globalOffsets[i]);
    state->RouteSmrAfter=CamRead(mmu,0x800+slot*4);state->RouteControlAfter=CamRead(mmu,0xc00+slot*4);
    state->Status=state->RouteSmr==0x80001c00u&&state->RouteSmrAfter==state->RouteSmr&&
        state->RouteControl==(bank|0x300u)&&state->RouteControlAfter==state->RouteControl&&state->Noc[0]==1?
        STATUS_SUCCESS:(ULONG)STATUS_DEVICE_BUSY;
    state->EndTime=KeQueryInterruptTimePrecise(&qpc);
}
