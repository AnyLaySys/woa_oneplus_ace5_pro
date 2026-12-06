#include "ddrpwr.h"
#include "../platform/lock.h"

static const WCHAR RscLockName[]=L"\\Device\\AnyLaySys.AppsRsc.Drv2.Serialization.v1";

static USHORT Half(PUCHAR base,ULONG offset) {
    return (USHORT)(DdrRead(base,offset&~3u)>>((offset&3)*8));
}
static NTSTATUS Find(DDR_CONTEXT *c,PCSTR name,DDR_BCM *bcm) {
    ULONG key[2]={0};
    for(ULONG i=0;name[i] && i<8;i++)key[i/4]|=(ULONG)(UCHAR)name[i]<<((i&3)*8);
    if(DdrRead(c->Db,4)!=0x0c0330db)return STATUS_DEVICE_CONFIGURATION_ERROR;
    for(ULONG slave=0;slave<8;slave++) {
        ULONG s=8+slave*16;
        if(!Half(c->Db,s))break;
        ULONG entries=144+Half(c->Db,s+2),data=144+Half(c->Db,s+4),count=Half(c->Db,s+6);
        if((entries&3) || entries>0x20000 || count>(0x20000-entries)/24)continue;
        for(ULONG i=0;i<count;i++) {
            ULONG e=entries+i*24;
            if(DdrRead(c->Db,e)!=key[0] || DdrRead(c->Db,e+4)!=key[1])continue;
            ULONG aux=data+Half(c->Db,e+22),length=Half(c->Db,e+20);
            bcm->Address=DdrRead(c->Db,e+16);
            if(length!=8 || (aux&3) || aux>0x20000-8 || ((bcm->Address>>16)&15)!=5)
                return STATUS_DEVICE_CONFIGURATION_ERROR;
            bcm->Unit=DdrRead(c->Db,aux)/1000;
            bcm->Width=Half(c->Db,aux+4);
            return bcm->Unit && bcm->Width?STATUS_SUCCESS:STATUS_DEVICE_CONFIGURATION_ERROR;
        }
    }
    return STATUS_NOT_FOUND;
}
BOOLEAN DdrRscIsr(WDFINTERRUPT interrupt,ULONG message) {
    UNREFERENCED_PARAMETER(message);DDR_CONTEXT *c=DdrContext(WdfInterruptGetDevice(interrupt));
    ULONG bit=c->TcsMask;
    if(!bit || !(DdrRead(c->Rsc,0xd04)&bit))return FALSE;
    DdrWrite(c->Rsc,0xd00,DdrRead(c->Rsc,0xd00)&~bit);
    DdrWrite(c->Rsc,0xd08,bit);
    c->TcsMask=0;
    KeSetEvent(&c->Complete,IO_NO_INCREMENT,FALSE);return TRUE;
}
static NTSTATUS Transfer(DDR_CONTEXT *c,BOOLEAN write,ULONG values[2]) {
    if(c->Fault)return STATUS_DEVICE_HARDWARE_ERROR;
    ULONG slot=MAXULONG,irq=DdrRead(c->Rsc,0xd00),commands=(DdrRead(c->Rsc,0xc)>>27)&31;
    for(ULONG i=0;i<3;i++) {
        ULONG base=0xd00+i*0x2a0,enabled=DdrRead(c->Rsc,base+0x2c);
        for(ULONG j=0;j<commands;j++)if(enabled&(1u<<j)) {
            ULONG address=DdrRead(c->Rsc,base+0x38+j*24);
            if(address==c->Bcm[0].Address || address==c->Bcm[1].Address)return STATUS_DEVICE_BUSY;
        }
        ULONG state=DdrRead(c->Rsc,base+0x28);
        if(slot==MAXULONG && !enabled && !DdrRead(c->Rsc,base+0x24) &&
           !DdrRead(c->Rsc,base+0x20) && state!=MAXULONG && (state&1) &&
           !(DdrRead(c->Rsc,0xd04)&(1u<<i)))slot=i;
    }
    if(slot==MAXULONG)return STATUS_DEVICE_BUSY;
    ULONG base=0xd00+slot*0x2a0,bit=1u<<slot;
    DdrWrite(c->Rsc,0xd00,irq&~bit);
    for(ULONG i=0;i<2;i++) {
        ULONG command=base+0x34+i*24;
        DdrWrite(c->Rsc,command,0x108u|(write?0x10000u:0));
        DdrWrite(c->Rsc,command+4,c->Bcm[i].Address);
        DdrWrite(c->Rsc,command+8,write?values[i]:0);
    }
    DdrWrite(c->Rsc,base+0x20,3);DdrWrite(c->Rsc,base+0x2c,3);
    DdrWrite(c->Rsc,base+0x24,0x10000);
    if((DdrRead(c->Rsc,base+0x40)|DdrRead(c->Rsc,base+0x58))&0x10100)goto fault;
    WdfInterruptAcquireLock(c->RscInterrupt);
    c->TcsMask=bit;
    DdrWrite(c->Rsc,0xd00,irq|bit);
    DdrWrite(c->Rsc,base+0x24,0x1010000);
    WdfInterruptReleaseLock(c->RscInterrupt);
    KeWaitForSingleObject(&c->Complete,Executive,KernelMode,FALSE,NULL);
    ULONG first=DdrRead(c->Rsc,base+0x40),second=DdrRead(c->Rsc,base+0x58),state=DdrRead(c->Rsc,base+0x28);
    if(first==MAXULONG || second==MAXULONG || state==MAXULONG ||
       (first&0x10100)!=0x10100 || (second&0x10100)!=0x10100 || !(state&1))goto fault;
    if(!write)for(ULONG i=0;i<2;i++)values[i]=DdrRead(c->Rsc,base+0x44+i*24);
    DdrWrite(c->Rsc,base+0x24,0x10000);DdrWrite(c->Rsc,base+0x24,0);
    DdrWrite(c->Rsc,base+0x2c,0);DdrWrite(c->Rsc,base+0x20,0);
    DdrWrite(c->Rsc,0xd00,irq);
    return STATUS_SUCCESS;
fault:
    c->Fault=TRUE;return STATUS_IO_DEVICE_ERROR;
}
NTSTATUS DdrPowerInitialize(DDR_CONTEXT *c) {
    ULONG config=DdrRead(c->Rsc,0xc),commands=(config>>27)&31;
    if(((DdrRead(c->Rsc,0)>>16)&255)!=3 || ((config>>12)&63)<3 || commands<2 || commands>16)
        return STATUS_REVISION_MISMATCH;
    NTSTATUS status=Find(c,"MC4",&c->Bcm[0]);
    if(NT_SUCCESS(status))status=Find(c,"SH5",&c->Bcm[1]);
    if(!NT_SUCCESS(status))return status;
    PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquireNamed(&guard,RscLockName,0);
    if(status!=STATUS_SUCCESS)return status;
    ULONG values[2];status=Transfer(c,FALSE,values);
    if(NT_SUCCESS(status) && ((values[0]|values[1])&0x90000000u))status=STATUS_DEVICE_PROTOCOL_ERROR;
    if(NT_SUCCESS(status)) {
        for(ULONG i=0;i<2;i++)c->Bcm[i].Original=c->Bcm[i].Applied=values[i];
        c->Saved=TRUE;
    }
    NTSTATUS released=PlatformLockRelease(&guard);
    return NT_SUCCESS(status)?released:status;
}
static NTSTATUS Apply(DDR_CONTEXT *c,ULONG values[2]) {
    PLATFORM_LOCK_GUARD guard={0};NTSTATUS status=PlatformLockAcquireNamed(&guard,RscLockName,0);
    if(status!=STATUS_SUCCESS)return status;
    ULONG observed[2];status=Transfer(c,FALSE,observed);
    if(NT_SUCCESS(status))for(ULONG i=0;i<2;i++)
        if((observed[i]&0x2fffffff)!=(c->Bcm[i].Applied&0x2fffffff))status=STATUS_RESOURCE_NOT_OWNED;
    if(NT_SUCCESS(status))status=Transfer(c,TRUE,values);
    if(NT_SUCCESS(status))status=Transfer(c,FALSE,observed);
    if(NT_SUCCESS(status))for(ULONG i=0;i<2;i++) {
        c->Bcm[i].Applied=observed[i];
        if((observed[i]&0x2fffffff)!=(values[i]&0x2fffffff))status=STATUS_IO_DEVICE_ERROR;
    }
    NTSTATUS released=PlatformLockRelease(&guard);
    return NT_SUCCESS(status)?released:status;
}
NTSTATUS DdrPowerSet(DDR_CONTEXT *c,ULONG level) {
    ULONG values[2],frequencies[2]={DdrFrequencyKhz[level],DdrLlcKhz[level]};
    for(ULONG i=0;i<2;i++) {
        DDR_BCM *b=&c->Bcm[i];
        ULONGLONG vote=(ULONGLONG)frequencies[i]*b->Width/b->Unit;
        if(vote>0x3fff)return STATUS_NOT_SUPPORTED;
        values[i]=0x60000000u|(b->Original&0x0fffc000u)|max((ULONG)vote,b->Original&0x3fff);
    }
    NTSTATUS status=Apply(c,values);
    if(NT_SUCCESS(status))c->Level=level;
    return status;
}
NTSTATUS DdrPowerRestore(DDR_CONTEXT *c) {
    if(!c->Saved)return STATUS_SUCCESS;
    ULONG values[2]={c->Bcm[0].Original|0x40000000u,c->Bcm[1].Original|0x40000000u};
    NTSTATUS status=Apply(c,values);
    if(NT_SUCCESS(status))c->Saved=FALSE;
    return status;
}
