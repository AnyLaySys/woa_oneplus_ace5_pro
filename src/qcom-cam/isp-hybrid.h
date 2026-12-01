#pragma once
#include "dma-address.h"
#include "rdi-frame.h"

static const ULONG CamHybridCsidOffsets[]={0x00,0x0c,0x10,0x14,0x48,0x4c,0x50,0x54,0x58,0x5c,0x60,0x64,0x68,0x6c,0x88,0x8c};
static const ULONG CamHybridWmOffsets[]={0x08,0x0c,0x10,0x14,0x18,0x28,0x30,0x34,0x38,0x3c,0x60,0x64,0x68,0x70,0x78,0x7c,0x00};

static NTSTATUS CamHybridConfigure(CAM *c) {
    if(!c->IspHybrid)return STATUS_SUCCESS;
    if(c->IspHybridSaveCount||c->Sensor||!c->IspRoute.domain||c->IspFd->Profile!=47||
       c->IspFd->BufferOffset!=QCAM_ISP_HYBRID_OFFSET||c->Info.Width!=4096||c->Info.Height!=3072)return STATUS_DEVICE_NOT_READY;
    PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    RtlZeroMemory(&c->IspHybridState,sizeof(c->IspHybridState));
    c->IspHybridState.Size=sizeof(c->IspHybridState);c->IspHybridState.Abi=QCAM_ABI;
    for(ULONG n=0;n<2;n++) {
        for(ULONG i=0;i<RTL_NUMBER_OF(CamHybridCsidOffsets);i++)c->IspHybridSaved[n][i]=CamRead(s,0xe00+n*0x200+CamHybridCsidOffsets[i]);
        for(ULONG i=0;i<RTL_NUMBER_OF(CamHybridWmOffsets);i++)c->IspHybridSaved[n][16+i]=CamRead(t,0x2400+n*0x100+CamHybridWmOffsets[i]);
    }
    c->IspHybridSaveCount=33;
    const ULONG path[]={0x802b2260,0,0x8011,0,0,1,1,0,4095u<<16,3071u<<16,0,0,0,0,3,(3072u<<16)|4096};
    const ULONG wm[]={0,(3072u<<16)|320,0,QCAM_STRIDE,0,0,0,1,0,1,1,MAXULONG,0,0,0,11u<<8,0};
    for(ULONG n=0;n<2;n++) {
        for(ULONG i=0;i<RTL_NUMBER_OF(CamHybridCsidOffsets);i++)CamWrite(s,0xe00+n*0x200+CamHybridCsidOffsets[i],path[i]);
        for(ULONG i=0;i<RTL_NUMBER_OF(CamHybridWmOffsets);i++)CamWrite(t,0x2400+n*0x100+CamHybridWmOffsets[i],wm[i]);
        CamWrite(s,0x118+n*0x10,0);CamWrite(s,0x11c+n*0x10,MAXULONG);
        CamWrite(s,0xe04+n*0x200,0);
    }
    CamWrite(s,0x1010,CamRead(s,0x1010)&~1u);CamWrite(s,0x14,1);
    for(ULONG n=0;n<2;n++) {
        CamWrite(t,0x2404+n*0x100,CamDmaImageAddress(c->FrameAddress.QuadPart+(n?QCAM_FRAME_BYTES*2+256:0)));
        CamWrite(t,0x2400+n*0x100,1);
    }
    CamCsidCommit(s,0x300);
    return STATUS_SUCCESS;
}

static VOID CamHybridResume(CAM *c) {
    if(!c->IspHybrid||!c->IspHybridSaveCount)return;
    PUCHAR s=c->Base[CamCsid];
    CamWrite(s,0xac,0x30000);CamWrite(s,0x11c,MAXULONG);CamWrite(s,0x12c,MAXULONG);CamWrite(s,0x14,1);
    CamWrite(s,0xe04,1);CamWrite(s,0x1004,1);CamCsidCommit(s,0x300);
}

static BOOLEAN CamHybridReady(CAM *c,ULONGLONG sof,ULONGLONG eof,NTSTATUS *status) {
    if(!c->IspHybrid)return TRUE;
    QCAM_ISP_HYBRID_STATE *h=&c->IspHybridState;PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    h->BusIrq=CamRead(s,0xa4);
    for(ULONG n=0;n<2;n++) {
        h->RdiIrq[n]=CamRead(s,0x114+n*0x10);h->Address[n]=CamRead(t,0x2490+n*0x100);
        h->Sof[n]=CamRead64(s,0xea0+n*0x200);h->Eof[n]=CamRead64(s,0xeb0+n*0x200);
        h->FrameId[n]=CamRead(s,0xf04+n*0x200);
        if(h->RdiIrq[n]&CAM_RDI_FATAL_IRQ){*status=STATUS_DATA_ERROR;return TRUE;}
    }
    if((h->BusIrq&0x30000)!=0x30000){*status=STATUS_PENDING;return FALSE;}
    if(!CamRdiPairReady(h->BusIrq,0x30000,h->Sof[0],h->Sof[1],h->Eof[0],h->Eof[1],0)||
       h->Sof[0]!=sof||h->Eof[0]!=eof||h->FrameId[0]!=h->FrameId[1]||
       h->Address[0]!=CamDmaImageAddress(c->FrameAddress.QuadPart)||
       h->Address[1]!=CamDmaImageAddress(c->FrameAddress.QuadPart+QCAM_FRAME_BYTES*2+256)) {
        *status=STATUS_DATA_ERROR;return TRUE;
    }
    h->Matched=1;*status=STATUS_SUCCESS;return TRUE;
}

static NTSTATUS CamHybridDisable(CAM *c) {
    if(!c->IspHybridSaveCount)return STATUS_SUCCESS;
    PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    for(ULONG n=0;n<2;n++) {
        CamWrite(s,0xe04+n*0x200,0);CamWrite(s,0xe00+n*0x200,CamRead(s,0xe00+n*0x200)&~0x80000000u);
        CamWrite(t,0x2400+n*0x100,0);
        NTSTATUS status=CamWait(t,0x2400+n*0x100,1,0,50000);if(!NT_SUCCESS(status))return status;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS CamHybridRestore(CAM *c) {
    if(!c->IspHybridSaveCount)return STATUS_SUCCESS;
    PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    if(c->IspHybridSaveCount!=33||!CamDmaResourcesIdle(s,t))return STATUS_DEVICE_BUSY;
    for(ULONG n=0;n<2;n++) {
        for(ULONG i=0;i<RTL_NUMBER_OF(CamHybridCsidOffsets);i++)CamWrite(s,0xe00+n*0x200+CamHybridCsidOffsets[i],c->IspHybridSaved[n][i]);
        for(ULONG i=0;i<RTL_NUMBER_OF(CamHybridWmOffsets);i++)CamWrite(t,0x2400+n*0x100+CamHybridWmOffsets[i],c->IspHybridSaved[n][16+i]);
    }
    CamCsidCommit(s,0x300);
    for(ULONG n=0;n<2;n++) {
        for(ULONG i=0;i<RTL_NUMBER_OF(CamHybridCsidOffsets);i++)if(CamRead(s,0xe00+n*0x200+CamHybridCsidOffsets[i])!=c->IspHybridSaved[n][i])return STATUS_IO_DEVICE_ERROR;
        for(ULONG i=0;i<RTL_NUMBER_OF(CamHybridWmOffsets);i++)if(CamRead(t,0x2400+n*0x100+CamHybridWmOffsets[i])!=c->IspHybridSaved[n][16+i])return STATUS_IO_DEVICE_ERROR;
    }
    c->IspHybridState.Restored=1;c->IspHybridSaveCount=0;return STATUS_SUCCESS;
}
