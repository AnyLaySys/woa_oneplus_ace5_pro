#pragma once

static NTSTATUS JvIo(JFP_PAD_CONTEXT *c,UCHAR op,UCHAR addr,UCHAR data,ULONG *out) {
    JFP_SE2_SESSION *s=c->Session;
    GPI_SPI_CONFIG cfg={(3u<<24)|(3u<<12)|4u,0,16,HSP_SPI_CMD_DUPLEX};
    UCHAR tx[4]={op,addr,data,0},rx[4]={0};
    NTSTATUS status=GpiSpiTransfer(&s->Transfer.Window,&s->Rings,&cfg,tx,rx,4,20);
    if (status==STATUS_SUCCESS && out) *out=rx[3];
    return status;
}
static void JvWait(ULONG ms) {
    LARGE_INTEGER d;
    d.QuadPart=-10000LL*ms;
    KeDelayExecutionThread(KernelMode,FALSE,&d);
}
#define JV_TRY(x) do { NTSTATUS st=(x); if (st!=STATUS_SUCCESS) return st; } while(0)
#define JV_WR(a,v) JV_TRY(JvIo(c,0x13,(a),(v),NULL))
#define JV_RD(a,v) JV_TRY(JvIo(c,0x15,(a),0,&(v)))
#include "jv_profile.inc"
static NTSTATUS JvConfigure(JFP_PAD_CONTEXT *c) {
    static const UCHAR *const page[]={JvPage0,JvPage1,JvPage2};
    static const ULONG bytes[]={sizeof(JvPage0),sizeof(JvPage1),sizeof(JvPage2)};
    JFP_SE2_SESSION *s=c->Session;
    GPI_SPI_CONFIG cfg={(3u<<24)|(3u<<12)|4u,0,16,HSP_SPI_CMD_DUPLEX};
    for (UCHAR i=0;i<3;++i) {
        JV_WR(0xfd,i);
        JV_TRY(GpiSpiTransfer(&s->Transfer.Window,&s->Rings,&cfg,page[i],NULL,bytes[i],20));
        if (i==1) JV_WR(1,2);
    }
    JV_WR(0xfd,1);
    JV_WR(0x22,4);
    JV_WR(0xfd,0);
    JV_WR(0x40,0);
    return STATUS_SUCCESS;
}
static ULONG JvPollLimit(ULONG exposure){
    return exposure==8192?44u:exposure==4096?32u:20u;
}
static NTSTATUS JvScan(JFP_PAD_CONTEXT *c) {
    JV_FRAME_STATS *r=&c->Result->Scan;
    JFP_SE2_SESSION *s=c->Session;
    static const UCHAR readFrame[JV_PACKET]={0x10};
    C_ASSERT(JV_PACKET<=HSP_DATA_BYTES);
    ULONG hi=0,lo=0;
    r->Step=1;
    JV_TRY(JvConfigure(c));
    JV_WR(0xfd,2);
    JV_WR(0x86,0);
    JV_WR(0xfd,1);
    JV_WR(0x03,(UCHAR)(c->Exposure>>8));
    JV_WR(0x04,(UCHAR)c->Exposure);
    JV_WR(0x01,2);
    JV_RD(0x03,hi);
    JV_RD(0x04,lo);
    r->Exposure=(hi<<8)|lo;

    r->Step=2;
    JV_WR(0xfd,0);
    JV_WR(0x40,1);
    JvWait(1);
    JV_WR(0xfd,1);
    JV_WR(0x22,0xa4);
    JvWait(1);
    JV_WR(0xfd,0);
    JV_RD(0x40,r->Work);
    if (r->Work!=1) return STATUS_DEVICE_NOT_READY;
    r->Step=3;
    JV_WR(0xfd,2);
    ULONG pollLimit=JvPollLimit(c->Exposure);
    for (ULONG i=0;i<pollLimit;++i) {
        JvWait(5);
        JV_RD(0x66,r->Ready);
        ++r->Polls;
        if (r->Ready&1) break;
    }
    if (!(r->Ready&1) || r->Ready==255) return STATUS_DEVICE_NOT_READY;
    JV_WR(0xfd,1);
    JV_RD(0x03,hi);
    JV_RD(0x04,lo);
    r->Exposure=(hi<<8)|lo;
    if (r->Exposure!=c->Exposure) return STATUS_DEVICE_PROTOCOL_ERROR;

#ifdef JV_EXPOSED
    JV_EXPOSED(c);
#endif
    r->Step=4;

    GPI_SPI_CONFIG cfg={(3u<<24)|(3u<<12)|4u,0,4,HSP_SPI_CMD_DUPLEX};
    JV_TRY(GpiSpiTransfer(&s->Transfer.Window,&s->Rings,&cfg,readFrame,NULL,JV_PACKET,500));
    r->Step=5;
    return STATUS_SUCCESS;
}
#undef JV_TRY
#undef JV_RD
#undef JV_WR
