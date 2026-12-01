#pragma once
#include "smmu-fault.h"

static inline BOOLEAN CamIspFdSparseReady(const QCAM_ISP_FD_STATE *s,ULONG offset) {
    if(!s||s->Profile!=47||s->Status!=0xc000003eu||s->StopStatus!=0xc000003eu||
       s->Stage!=0x7f||s->Count!=301||s->AtFrameCount!=301||s->AtFrameMismatch||
       s->Width!=1280||s->Height!=720||s->Stride!=1280||s->ImageBytes!=1382400||s->BufferOffset!=offset||
       s->WarmupFrames||s->CompletedFrames!=1||s->DiscardFrames!=3||s->DiscardSofCount!=3||s->DiscardStatus||s->GuardChanged||s->DrainStatus||s->RestoreStatus||
       s->NocStatus!=0xc000003eu||s->NocRestoreStatus||s->NocLoggerOwned||s->NocAfterCount!=9||
       s->NocAfter[0]!=1||s->NocAfter[1]!=0x114||s->NocAfter[3]!=0x11||
       s->GammaReadCount!=192||s->GammaReadMismatch||s->LutReadStatus||s->LutReadRestoreStatus||
       s->WriterEnable[0]!=1||s->WriterEnable[1]!=1||s->SignalMinimum[0]>=s->SignalMaximum[0]||
       !s->FrameSof||s->FrameEof<=s->FrameSof)
        return FALSE;
    for(ULONG i=0;i<8;i++)if(s->ContextSampleMask&(1u<<i))
        if(s->ContextSampleStatus[i]||CamSmmuFault(s->ContextSample[i][5]|s->ContextSample[i][10])||s->ContextSample[i][12])return FALSE;
    return (s->ContextSampleMask&0xe3)==0xe3;
}

static inline BOOLEAN CamIspFdPairReady(const QCAM_ISP_FD_STATE *s) {
    return CamIspFdSparseReady(s,0)&&s->PairCaptureCount==2&&s->PairSourceSof&&
        s->PairSourceEof>s->PairSourceSof&&s->FrameSof>s->PairSourceEof&&
        s->FrameSof-s->PairSourceSof<=QCAM_SENSOR_CLOCK*5ULL;
}

static inline BOOLEAN CamIspPairCoverage(const UCHAR *even,const UCHAR *odd,ULONG bytes) {
    if(!even||!odd||bytes!=1382400)return FALSE;
    for(ULONG offset=0;offset<bytes;offset+=256) {
        ULONG changed=0;BOOLEAN second=(offset&256)!=0;
        for(ULONG i=0;i<256;i+=8) {
            ULONGLONG valid=0,missing=0;
            RtlCopyMemory(&valid,(second?odd:even)+offset+i,sizeof(valid));
            RtlCopyMemory(&missing,(second?even:odd)+offset+i,sizeof(missing));
            if(missing!=0xa5a5a5a5a5a5a5a5ULL)return FALSE;
            if(valid!=0xa5a5a5a5a5a5a5a5ULL)changed++;
        }
        if(!changed)return FALSE;
    }
    return TRUE;
}
