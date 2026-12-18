#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <string.h>
#endif
#include "core.h"

static uint32_t Read(QS_CORE *c,uint32_t offset) { return c->read(c->cookie,offset); }
static void Write(QS_CORE *c,uint32_t offset,uint32_t value) { c->write(c->cookie,offset,value); }
static int Set(QS_CORE *c,uint32_t offset,uint32_t value,uint32_t mask) {
    Write(c,offset,value);return ((Read(c,offset)^value)&mask)?QS_IO:QS_OK;
}
static int Overlap(uint32_t a,uint32_t b) { return !((a^b)&~((a|b)>>16)&0x7fff); }
static int Sync(QS_CORE *c,uint32_t bank) {
    uint32_t context=0x80000+bank*4096;
    Write(c,context+0x610,c->domains[bank].asid);Write(c,context+0x7f0,0);
    for(uint32_t i=0;i<10000;i++) { if(!(Read(c,context+0x7f4)&1))return QS_OK;c->tick(c->cookie); }
    c->domains[bank].failed=1;return QS_TIMEOUT;
}
static void Offsets(uint32_t bank,uint32_t offsets[12]) {
    uint32_t context=0x80000+bank*4096;
    const uint32_t relative[]={4,0x10,0x30,0x20,0x24,0x28,0x2c,0x34,0x38,0x3c};
    offsets[0]=0x1000+bank*4;offsets[1]=0x1800+bank*4;
    for(uint32_t i=0;i<10;i++)offsets[i+2]=context+relative[i];
}
static uint32_t FreeBank(QS_CORE *c) {
    uint8_t used[256]={0};
    for(uint32_t i=0;i<(c->id0&255);i++) {
        uint32_t smr=Read(c,0x800+i*4),control=Read(c,0xc00+i*4);
        if((smr&0x80000000u)&&!(control&0x30000))used[control&255]=1;
    }
    for(uint32_t bank=0;bank<QCOM_SMMU_BANKS&&bank<(c->id1&255);bank++) {
        if(used[bank]||c->domains[bank].owned)continue;
        uint32_t cbar=Read(c,0x1000+bank*4),context=0x80000+bank*4096;
        if((!cbar||(cbar&0x300ff)==0x10000||(cbar&0x300ff)==0x100ff)&&
           !(Read(c,context)&1)&&!(Read(c,context+0x58)&0xc00001ffu))return bank;
    }
    return UINT32_MAX;
}
static uint32_t Control(QS_DOMAIN *d,uint32_t bank) { return bank|(d->policy?0x300u:0); }
static uint32_t Sctlr(QS_DOMAIN *d) { return d->policy?0x0a5f0067u:0x127u; }
static int BankStart(QS_CORE *c,uint32_t bank,uint64_t table,uint32_t tag,uint32_t policy) {
    QS_DOMAIN *d=c->domains+bank;uint32_t offsets[12],context=0x80000+bank*4096;
    uint8_t used[256]={0};
    for(uint32_t i=0;i<(c->id1&255);i++) {
        uint32_t base=0x80000+i*4096;
        if(Read(c,base)&1) {
            used[(Read(c,base+0x24)>>16)&255]=1;
            used[(Read(c,base+0x2c)>>16)&255]=1;
            used[Read(c,base+0x34)&255]=1;
        }
        if(i<QCOM_SMMU_BANKS&&c->domains[i].owned)used[c->domains[i].asid]=1;
    }
    uint32_t asid;
    for(asid=1;asid<256&&used[asid];asid++);
    if(asid==256)return QS_FULL;
    const uint32_t values[]={0x1f300,1,1,policy?0x38071u:0x38010|((c->id2>>4)&15),policy?0x80351cu:0x803020u,
        (uint32_t)table,(uint32_t)(table>>32)|(asid<<16),0,asid<<16,0,policy?0xf404ff44u:0xff44u,policy?UINT32_MAX:0};
    Offsets(bank,offsets);memset(d,0,sizeof(*d));
    for(uint32_t i=0;i<12;i++)d->saved[i]=Read(c,offsets[i]);
    d->sctlr=Read(c,context);d->owned=1;d->tag=tag;d->asid=asid;d->policy=policy;
    d->token=(++c->generation<<8)|bank;
    for(uint32_t i=0;i<12;i++) {
        uint32_t mask=i==3?(policy?0x3807fu:0x3801fu):i==4?0x00c0ff3f:UINT32_MAX;
        if(Set(c,offsets[i],values[i],mask)) { d->failed=1;return QS_IO; }
    }
    if(Set(c,context,Sctlr(d),policy?UINT32_MAX:0x1e7u)) { d->failed=1;return QS_IO; }
    return Sync(c,bank);
}
static int BankStop(QS_CORE *c,uint32_t bank) {
    QS_DOMAIN *d=c->domains+bank;uint32_t offsets[12],context=0x80000+bank*4096;
    for(uint32_t i=0;i<(c->id0&255);i++)if((Read(c,0x800+i*4)&0x80000000u)&&
        (Read(c,0xc00+i*4)&0x300ff)==bank)return QS_CONFLICT;
    if(Set(c,context,0,1))return QS_IO;
    int rc=Sync(c,bank);if(rc)return rc;
    Offsets(bank,offsets);
    if(!d->policy&&d->saved[0]) {
        for(uint32_t i=12;i;i--)if(Set(c,offsets[i-1],d->saved[i-1],UINT32_MAX))return QS_IO;
        if(Set(c,context,d->sctlr,UINT32_MAX))return QS_IO;
    } else for(uint32_t i=5;i<=8;i++)if(Set(c,offsets[i],0,UINT32_MAX))return QS_IO;
    memset(d,0,sizeof(*d));return QS_OK;
}
static int Identity(QS_CORE *c,uint32_t control) {
    uint32_t type=(control>>16)&3,bank=control&255;
    if(type==1)return 1;
    if(type||bank>=(c->id1&255))return 0;
    if(bank==c->identity)return !c->domains[bank].failed;
    return ((Read(c,0x1000+bank*4)>>16)&3)==1&&!(Read(c,0x80000+bank*4096)&1);
}
static int Reserved(uint32_t smr) {
    if(Overlap(smr,0x60))return 1;
    for(uint32_t id=0x800;id<=0x804;id++)if(Overlap(smr,id))return 1;
    return 0;
}
static int FindRoute(QS_CORE *c,uint32_t wanted,QS_DOMAIN *plan,uint32_t index) {
    uint32_t slot=UINT32_MAX,control=0;
    for(uint32_t i=0;i<(c->id0&255);i++) {
        uint32_t smr=Read(c,0x800+i*4);
        if(!(smr&0x80000000u)||!Overlap(smr,wanted))continue;
        if(i>=128||smr!=wanted||slot!=UINT32_MAX)return QS_CONFLICT;
        control=Read(c,0xc00+i*4);
        if(plan ? !Identity(c,control) : control!=index)return QS_CONFLICT;
        slot=i;
    }
    if(!plan)return slot==UINT32_MAX?QS_UNSUPPORTED:QS_OK;
    plan->smrs[index]=wanted;plan->slots[index]=slot;
    if(slot!=UINT32_MAX){plan->before[index]=wanted;plan->controls[index]=control;}
    return QS_OK;
}
static int Plan(QS_CORE *c,const QCOM_SMMU_REQUEST *r,QS_DOMAIN *plan) {
    if(!r->count||r->count>QCOM_SMMU_STREAMS)return QS_INVALID;
    memset(plan,0,sizeof(*plan));plan->count=r->count;plan->policy=r->flags;
    for(uint32_t j=0;j<r->count;j++) {
        if((r->streams[j].id|r->streams[j].mask)&~0x7fffu)return QS_INVALID;
        uint32_t wanted=0x80000000u|(r->streams[j].mask<<16)|r->streams[j].id;
        if(Reserved(wanted))return QS_CONFLICT;
        for(uint32_t k=0;k<j;k++)if(Overlap(wanted,plan->smrs[k]))return QS_CONFLICT;
        int rc=FindRoute(c,wanted,plan,j);if(rc)return rc;
    }
    uint32_t next=128;
    for(uint32_t j=0;j<r->count;j++)if(plan->slots[j]==UINT32_MAX) {
        uint32_t smr;
        do {
            if(!next)return QS_FULL;
            smr=Read(c,0x800+4*(--next));
        }while(smr&0x80000000u);
        plan->slots[j]=next;plan->before[j]=smr;plan->controls[j]=Read(c,0xc00+4*next);
    }
    return QS_OK;
}
static int SetRoute(QS_CORE *c,uint32_t slot,uint32_t smr,uint32_t control) {
    return Set(c,0x800+slot*4,0,UINT32_MAX) ||
        ((smr&0x80000000u) && Set(c,0xc00+slot*4,control,UINT32_MAX)) ||
        Set(c,0x800+slot*4,smr,UINT32_MAX);
}
static int RestoreRoutes(QS_CORE *c,QS_DOMAIN *d,uint32_t control,uint32_t count) {
    int result=QS_OK;
    for(uint32_t j=count;j;j--) {
        uint32_t k=j-1,slot=d->slots[k],smr=Read(c,0x800+slot*4),current=Read(c,0xc00+slot*4);
        if(d->before[k]==d->smrs[k]&&d->controls[k]==control)continue;
        if(smr!=d->before[k]&&smr!=d->smrs[k]&&smr!=0) { result=QS_CONFLICT;continue; }
        if(smr==d->smrs[k]&&current!=control&&current!=d->controls[k]) { result=QS_CONFLICT;continue; }
        if(SetRoute(c,slot,d->before[k],d->controls[k]))result=QS_IO;
    }
    return result;
}
static int Bind(QS_CORE *c,QS_DOMAIN *plan,uint32_t bank) {
    uint32_t control=Control(plan,bank);
    for(uint32_t j=0;j<plan->count;j++) {
        uint32_t slot=plan->slots[j];
        if(Read(c,0x800+slot*4)!=plan->before[j]||Read(c,0xc00+slot*4)!=plan->controls[j])return QS_CONFLICT;
    }
    for(uint32_t j=0;j<plan->count;j++) {
        uint32_t slot=plan->slots[j];
        if(plan->before[j]==plan->smrs[j]&&plan->controls[j]==control)continue;
        if(SetRoute(c,slot,plan->smrs[j],control)) {
            int rc=RestoreRoutes(c,plan,control,j+1);return rc?rc:QS_IO;
        }
    }
    return QS_OK;
}
int QsInitialize(QS_CORE *c,uint64_t table) {
    c->identity=UINT32_MAX;c->id0=Read(c,0x20);c->id1=Read(c,0x24);c->id2=Read(c,0x28);
    if(c->id0!=0x4c017e84||c->id1!=0x60000053||!(c->id2&0x1000)||(Read(c,0)&1)||!table||(table&4095))return QS_UNSUPPORTED;
    uint32_t bank=FreeBank(c);if(bank==UINT32_MAX)return QS_FULL;
    int rc=BankStart(c,bank,table,0x4944454e,0);if(rc)return rc;
    c->identity=bank;return QS_OK;
}
int QsExecute(QS_CORE *c,const QCOM_SMMU_REQUEST *r,QCOM_SMMU_REPLY *reply) {
    memset(reply,0,sizeof(*reply));reply->size=sizeof(*reply);reply->version=QCOM_SMMU_VERSION;
    if(r->size!=sizeof(*r)||r->version!=QCOM_SMMU_VERSION||r->reserved||!r->tag)return QS_INVALID;

    if(r->operation==QCOM_SMMU_CHECK_QUP1) {
        if(r->domain||r->flags||r->table||r->count)return QS_INVALID;
        uint32_t bank=c->identity;
        if(bank>=QCOM_SMMU_BANKS||!c->domains[bank].owned||c->domains[bank].failed||
           c->domains[bank].policy||(Read(c,0)&1))return QS_UNSUPPORTED;
        if((Read(c,0x80000+bank*4096)&0x1e7u)!=Sctlr(&c->domains[bank]))return QS_IO;
        int rc=FindRoute(c,0x800000b6u,NULL,bank);
        if(!rc)rc=FindRoute(c,0x800000a3u,NULL,bank);
        if(!rc)reply->count=2;
        return rc;
    }
    if(r->operation==QCOM_SMMU_ROUTE||r->operation==QCOM_SMMU_CREATE) {
        if(c->identity>=QCOM_SMMU_BANKS||c->domains[c->identity].failed||r->domain||
           (r->flags&&r->flags!=QCOM_SMMU_CAMERA_NATIVE))return QS_INVALID;
        if(r->flags&&(r->operation!=QCOM_SMMU_CREATE||r->tag!=QCOM_SMMU_CAMERA_NATIVE_TAG||
           r->count!=1||r->streams[0].id!=0x1c00||r->streams[0].mask||(r->table>>36)))return QS_INVALID;
        if(r->flags&&((c->id2>>4)&15)<1)return QS_UNSUPPORTED;
        if(r->operation==QCOM_SMMU_CREATE&&(!r->table||(r->table&4095)||(r->table>>40)))return QS_INVALID;
        QS_DOMAIN plan;int rc=Plan(c,r,&plan);if(rc)return rc;
        uint32_t bank=c->identity;
        if(r->operation==QCOM_SMMU_CREATE) {
            bank=FreeBank(c);if(bank==UINT32_MAX)return QS_FULL;
            rc=BankStart(c,bank,r->table,r->tag,r->flags);if(rc) { reply->domain=c->domains[bank].token;reply->bank=bank;return rc; }
        }
        if(bank!=c->identity) {
            QS_DOMAIN *d=c->domains+bank;d->count=plan.count;
            for(uint32_t j=0;j<plan.count;j++) { d->slots[j]=plan.slots[j];d->smrs[j]=plan.smrs[j];d->before[j]=plan.before[j];d->controls[j]=plan.controls[j]; }
        }
        rc=Bind(c,&plan,bank);
        if(rc) {
            if(bank!=c->identity) { int stopped=BankStop(c,bank);if(stopped) { reply->domain=c->domains[bank].token;reply->bank=bank; } }
            return rc;
        }
        reply->domain=bank==c->identity?0:c->domains[bank].token;reply->bank=bank;reply->control=Control(&plan,bank);reply->count=plan.count;
        for(uint32_t j=0;j<plan.count;j++)reply->slots[j]=plan.slots[j];
        return QS_OK;
    }
    uint32_t bank=r->domain&255;
    if(bank>=QCOM_SMMU_BANKS||bank==c->identity||!c->domains[bank].owned||c->domains[bank].token!=r->domain||c->domains[bank].tag!=r->tag)return QS_INVALID;
    QS_DOMAIN *d=c->domains+bank;reply->domain=d->token;reply->bank=bank;reply->control=Control(d,bank);
    if(r->operation==QCOM_SMMU_RELEASE) {
        int rc=RestoreRoutes(c,d,reply->control,d->count);if(rc)return rc;
        rc=BankStop(c,bank);if(!rc)reply->domain=0;return rc;
    }
    if(d->failed)return QS_IO;
    if(r->operation==QCOM_SMMU_SYNC)return Sync(c,bank);
    if(r->operation==QCOM_SMMU_CONTROL&&!(r->flags&~3u)) {
        uint32_t context=0x80000+bank*4096;
        if(r->flags&QCOM_SMMU_CLEAR_FAULT) {
            uint32_t fsr=Read(c,context+0x58);Write(c,context+0x58,fsr);
            if(fsr&0x40000000u)Write(c,context+8,1);
        }
        return Set(c,context,Sctlr(d)|((r->flags&QCOM_SMMU_STALL)?0x80u:0),d->policy?UINT32_MAX:0x1e7u);
    }
    return QS_INVALID;
}
