#pragma once

static NTSTATUS CamIspContextRead(PUCHAR mmu,ULONG sample[16]) {
    if(!mmu||!sample)return STATUS_INVALID_PARAMETER;
    if(CamRead(mmu,0x20)!=0x4c017e84||CamRead(mmu,0x24)!=0x60000053)return STATUS_NOT_SUPPORTED;
    ULONG slot=MAXULONG,control=0;
    ULONG slots=CamRead(mmu,0x20)&255;
    for(ULONG i=0;i<slots;i++)if(CamRead(mmu,0x800+i*4)==0x80001c00) {
        if(slot!=MAXULONG)return STATUS_DEVICE_BUSY;
        slot=i;control=CamRead(mmu,0xc00+i*4);
    }
    if((control&0x30000)||(control&255)>=0x53||!CamSmmuExactRoute(mmu,0x1c00,slot,control))return STATUS_DEVICE_BUSY;
    ULONG bank=control&255,context=0x80000+bank*4096;
    sample[0]=slot;sample[1]=CamRead(mmu,0x800+slot*4);sample[2]=control;sample[3]=bank;
    sample[4]=CamRead(mmu,context);sample[5]=CamRead(mmu,context+0x58);
    const ULONG offsets[]={0x60,0x64,0x68,0x6c};
    for(ULONG i=0;i<4;i++)sample[6+i]=CamRead(mmu,context+offsets[i]);
    sample[10]=CamRead(mmu,context+0x58);sample[11]=CamRead(mmu,0x1000+bank*4);
    sample[12]=CamRead(mmu,0x48);sample[13]=CamRead(mmu,0x50);
    if(!CamSmmuExactRoute(mmu,0x1c00,slot,control)||CamRead(mmu,context)!=sample[4])return STATUS_DEVICE_BUSY;
    return STATUS_SUCCESS;
}
