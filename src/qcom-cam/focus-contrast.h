#pragma once

typedef struct {
    ULONG Stage,Target,Initial,BestPosition,End,Hold,Losses,Step;
    LONG Direction;
    ULONGLONG BestScore,MinScore,Baseline,InitialScore,UpperScore;
    BOOLEAN Failed;
} CAM_CONTRAST_FOCUS;

static __inline VOID CamContrastStart(CAM_CONTRAST_FOCUS *f,ULONG position) {
    RtlZeroMemory(f,sizeof(*f));
    f->Stage=6;f->Target=f->Initial=position;
    f->BestPosition=position;f->MinScore=MAXULONGLONG;
}

static __inline VOID CamContrastRefine(CAM_CONTRAST_FOCUS *f,ULONG radius,ULONG step) {
    f->Stage=2;f->Step=step;f->End=min(f->BestPosition+radius,QCAM_FOCUS_MAX);
    f->Target=max((LONG)QCAM_FOCUS_MIN,(LONG)f->BestPosition-(LONG)radius);
}

/* Called only after the lens has reached Target and settled. */
static __inline VOID CamContrastSample(CAM_CONTRAST_FOCUS *f,ULONGLONG score,BOOLEAN continuous) {
    /* Probe near the current focus first. A repeated tap on an already sharp
       subject must not send the lens to the far end of its travel. */
    if(f->Stage>=6) {
        if(score>f->BestScore){f->BestScore=score;f->BestPosition=f->Target;}
        if(score<f->MinScore)f->MinScore=score;
        if(f->Stage==6) {
            f->InitialScore=score;f->Stage=7;f->Target=min(f->Initial+16,QCAM_FOCUS_MAX);return;
        }
        if(f->Stage==7) {
            f->UpperScore=score;f->Stage=8;f->Target=max((LONG)QCAM_FOCUS_MIN,(LONG)f->Initial-16);return;
        }
        if(f->Stage==8) {
            ULONGLONG margin=max(8,f->InitialScore/32);
            if(f->BestScore>=64&&f->BestScore>f->InitialScore+margin) {
                f->Direction=f->BestPosition>f->Initial?32:-32;f->Stage=9;
                f->Target=(ULONG)max((LONG)QCAM_FOCUS_MIN,min((LONG)f->BestPosition+f->Direction,(LONG)QCAM_FOCUS_MAX));
                if(f->Target==f->BestPosition)CamContrastRefine(f,32,8);
                return;
            }
            /* An interior maximum, or a maximum at the travel limit, can be
               refined locally. Flat/uncertain probes need the coarse scan. */
            if(f->InitialScore>=64&&
               (f->Initial==QCAM_FOCUS_MAX||f->InitialScore>f->UpperScore+margin)&&
               (f->Initial==QCAM_FOCUS_MIN||f->InitialScore>score+margin)) {
                CamContrastRefine(f,16,8);return;
            }
            f->Stage=1;f->Target=QCAM_FOCUS_MIN;
            f->BestScore=0;f->MinScore=MAXULONGLONG;return;
        }
        if(f->BestPosition==f->Target) {
            ULONG next=(ULONG)max((LONG)QCAM_FOCUS_MIN,min((LONG)f->Target+f->Direction,(LONG)QCAM_FOCUS_MAX));
            if(next!=f->Target){f->Target=next;return;}
        }
        CamContrastRefine(f,32,8);return;
    }
    if(f->Stage==1||f->Stage==2) {
        if(score>f->BestScore){f->BestScore=score;f->BestPosition=f->Target;}
        if(score<f->MinScore)f->MinScore=score;
        ULONG end=f->Stage==1?QCAM_FOCUS_MAX:f->End;
        if(f->Target<end){f->Target=min(f->Target+(f->Stage==1?112:f->Step),end);return;}
        if(f->Stage==1) {
            f->Failed=f->BestScore<64||f->BestScore-f->MinScore<max(8,f->MinScore/16);
            if(!f->Failed) {
                CamContrastRefine(f,112,16);return;
            }
        }
        f->Stage=3;f->Target=f->Failed?f->Initial:f->BestPosition;return;
    }
    if(f->Stage==3){f->Stage=f->Failed?5:4;f->Baseline=score;f->Hold=30;return;}
    if(!continuous)return;
    if(f->Hold){f->Hold--;return;}
    if(score<f->Baseline*3/4||score>f->Baseline*3/2+64) {
        if(++f->Losses>=6)CamContrastStart(f,f->Target);
    } else f->Losses=0;
}

/* NV12 luma only. Two-pixel differences avoid interpolated-row bias. */
static __inline ULONGLONG CamContrastScore(const UCHAR *luma,ULONG width,ULONG height,ULONG cx,ULONG cy) {
    if(!luma||width<8||height<8)return 0;
    ULONG left=cx>96?cx-96:2,top=cy>96?cy-96:2;
    ULONG right=min(cx+96,width-2),bottom=min(cy+96,height-2),count=0;
    ULONGLONG energy=0,light=0;
    for(ULONG y=top;y<bottom;y+=4)for(ULONG x=left;x<right;x+=4) {
        const UCHAR *p=luma+y*width+x;
        LONG h=(LONG)p[-2]+p[2]-2*p[0];
        LONG v=(LONG)p[-(LONG)(2*width)]+p[2*width]-2*p[0];
        energy+=(ULONGLONG)(h*h+v*v);light+=p[0];count++;
    }
    if(!count)return 0;
    ULONGLONG mean=light/count+16;
    return energy*65536/(count*mean*mean);
}
