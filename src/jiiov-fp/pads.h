#pragma once
typedef struct {
    JFP_SE2_SESSION *Session;
    JFP_PAD_RESULT *Result;
    PUCHAR Pads;
    PUCHAR Engine;
    ULONG Exposure;
    PKEVENT ExposureDone;
} JFP_PAD_CONTEXT;

#define JV_EXPOSED(c) do {if((c)->ExposureDone)KeSetEvent((c)->ExposureDone,IO_NO_INCREMENT,FALSE);}while(0)
#include "scan.h"

static NTSTATUS PadExchange(PVOID opaque,const UCHAR tx[4],UCHAR rx[4]) {
    JFP_PAD_CONTEXT *c=opaque;
    JFP_PAD_RESULT *r=c->Result;
    JFP_SE2_SESSION *s=c->Session;
    GPI_SPI_CONFIG cfg={(3u<<24)|(3u<<12)|4u,0,16,HSP_SPI_CMD_DUPLEX};
    if (r->Count>=6) return STATUS_INVALID_PARAMETER;
    NTSTATUS status=GpiSpiTransfer(&s->Transfer.Window,&s->Rings,&cfg,tx,rx,4,20);
    if (status!=STATUS_SUCCESS) return status;
    ++r->Count;
    return STATUS_SUCCESS;
}

static NTSTATUS PadTransfer(PVOID opaque, PULONG reset) {
    JFP_PAD_CONTEXT *c = opaque;
    JFP_PAD_RESULT *r = c->Result;
    PULONG pins[4];
    ULONG changed = 0;
    NTSTATUS status = STATUS_DEVICE_BUSY;
    for (ULONG i=0; i<4; ++i) {
        pins[i] = (PULONG)(c->Pads+i*0x1000);
        r->Before[i] = READ_REGISTER_ULONG(pins[i]);
        r->Io[i] = READ_REGISTER_ULONG(pins[i]+1);
    }
    if (r->Before[3]!=0x203 || r->Io[3]!=0) return STATUS_DEVICE_BUSY;
    for (ULONG i=0; i<3; ++i)
        if (r->Before[i]!=1) return STATUS_DEVICE_BUSY;

    if (READ_REGISTER_ULONG(pins[3])!=0x203 || READ_REGISTER_ULONG(pins[3]+1))
        return STATUS_DEVICE_BUSY;
    WRITE_REGISTER_ULONG(pins[3]+1,2);
    KeStallExecutionProcessor(10);
    r->Io[3]=READ_REGISTER_ULONG(pins[3]+1);
    if (r->Io[3]!=3) goto restore;

    for (ULONG i=0; i<4; ++i) {
        if (READ_REGISTER_ULONG(pins[i])!=r->Before[i]) goto restore;
        if (i==3 && READ_REGISTER_ULONG(pins[i]+1)!=3) goto restore;
        WRITE_REGISTER_ULONG(pins[i],0x84);
        ++changed;
        if (READ_REGISTER_ULONG(pins[i])!=0x84) goto restore;
    }
    {
        KeStallExecutionProcessor(10);

        ULONG idle=READ_REGISTER_ULONG((PULONG)(c->Engine+0x230));
        ULONG clk=READ_REGISTER_ULONG(pins[2]+1);
        if ((idle!=0 && idle!=4) || clk==MAXULONG || (clk&1)!=(idle>>2) ||
            READ_REGISTER_ULONG(pins[3]+1)!=3 ||
            READ_REGISTER_ULONG(reset)!=0x200 || READ_REGISTER_ULONG(reset+1)) goto restore;
        WRITE_REGISTER_ULONG(reset+1,2);
        LARGE_INTEGER delay;
        delay.QuadPart=-100000;
        KeDelayExecutionThread(KernelMode,FALSE,&delay);
        if (READ_REGISTER_ULONG(reset+1)!=3) goto restore;
        ULONG id=0;
        status=ReadIdentity(c,PadExchange,&id);
        r->IdentityStatus=(ULONG)status;
        if(status==STATUS_SUCCESS)status=JvScan(c);
        r->Phase=READ_REGISTER_ULONG((PULONG)(c->Engine+0x224));
        r->Loopback=READ_REGISTER_ULONG((PULONG)(c->Engine+0x22c));
        r->Polarity=READ_REGISTER_ULONG((PULONG)(c->Engine+0x230));
        r->Invert=READ_REGISTER_ULONG((PULONG)(c->Engine+0x24c));
        r->Cs=READ_REGISTER_ULONG((PULONG)(c->Engine+0x250));
    }
restore:
    if (READ_REGISTER_ULONG(reset)==0x200) {
        WRITE_REGISTER_ULONG(reset+1,0);
        LARGE_INTEGER delay;
        delay.QuadPart=-30000;
        KeDelayExecutionThread(KernelMode,FALSE,&delay);
        if (READ_REGISTER_ULONG(reset+1)) status=STATUS_IO_DEVICE_ERROR;
    }
    while (changed) {
        ULONG j=--changed;
        if (READ_REGISTER_ULONG(pins[j])==0x84) WRITE_REGISTER_ULONG(pins[j],r->Before[j]);
        if (READ_REGISTER_ULONG(pins[j])!=r->Before[j] ||
            (j==3 && READ_REGISTER_ULONG(pins[j]+1)!=3)) status=STATUS_IO_DEVICE_ERROR;
        else r->Restored |= 1u<<j;
    }
    if (READ_REGISTER_ULONG(pins[3])==0x203) {
        WRITE_REGISTER_ULONG(pins[3]+1,0);
        KeStallExecutionProcessor(10);
        if (READ_REGISTER_ULONG(pins[3]+1)!=0) status=STATUS_IO_DEVICE_ERROR;
    } else status=STATUS_IO_DEVICE_ERROR;
    return status;
}

static NTSTATUS CheckPads(JFP_NATIVE *n, JFP_PAD_RESULT *r, ULONG exposure, USHORT *pixels,PKEVENT exposureDone) {
    JFP_SE2_SESSION s;
    JFP_SE2_PROVIDER *p=&n->Provider;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart=0xf128000;
    JFP_PAD_CONTEXT c={&s,r,NULL,n->Engine,exposure,exposureDone};
    c.Pads=MmMapIoSpaceEx(pa,0x4000,PAGE_READWRITE|PAGE_NOCACHE);
    if (!c.Pads) return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=JfpSe2Create(&p->Api,p->Connection,&s);
    if (status==STATUS_SUCCESS) {
        if (n->Cycle.Stage==6 && !n->Cycle.Pins && n->Cycle.Dma==1 && n->Cycle.Gsi==15)
            status=JfpPowerPulse(&r->Power,PadTransfer,&c);
        else status=STATUS_DEVICE_NOT_READY;

        if (status==STATUS_SUCCESS && r->Scan.Step==5)
            status=JvUnpack(s.Rings.RxData,JV_PACKET,&r->Scan,pixels);
        NTSTATUS release=s.Transfer.Finish(s.Transfer.Context);
        if (release!=STATUS_SUCCESS) status=release;
    }
    MmUnmapIoSpace(c.Pads,0x4000);
    r->Cycle=n->Cycle;
    return status;
}
