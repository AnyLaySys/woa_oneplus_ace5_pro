#pragma once
#define TAP_SCREENSHOT (1u<<16)
#define TAP_HOME (2u<<16)
#define TAP_OVERVIEW (3u<<16)
#define TAP_OVERVIEW_DELAY 90000
#define TAP_PREVIOUS (4u<<16)
#define TAP_NEXT (5u<<16)
#define TAP_WAKE 6u
typedef struct { ULONGLONG Started;ULONG X,Y; } TAP_POINT;
typedef struct {
    TAP_POINT Points[16];
    ULONG Active,Pending,Triple,Consumed,Edge,AnchorX,AnchorY,Width,Height;
    ULONGLONG Moved;
    BOOLEAN Rejected,Up;
} TAP;
static ULONG TapDistance(ULONG a,ULONG b) {return a>b?a-b:b-a;}
typedef struct {
    ULONGLONG Down,Up;
    ULONG X,Y;
    BOOLEAN Touching,Rejected;
} WAKE_TAP;
static BOOLEAN WakeTap(WAKE_TAP *tap,ULONGLONG now,UCHAR count,const UCHAR points[][6]) {
    if(count) {
        ULONG x=points[0][2]|((ULONG)points[0][3]<<8),y=points[0][4]|((ULONG)points[0][5]<<8);
        if(!tap->Touching) {
            tap->Touching=TRUE;tap->Down=now;tap->Rejected=FALSE;
            if(!tap->Up || now-tap->Up>3000000 ||
               TapDistance(x,tap->X)>1800 || TapDistance(y,tap->Y)>1800)tap->Up=0;
            tap->X=x;tap->Y=y;
        }
        if(count!=1 || TapDistance(x,tap->X)>900 || TapDistance(y,tap->Y)>900)tap->Rejected=TRUE;
        return FALSE;
    }
    if(!tap->Touching)return FALSE;
    tap->Touching=FALSE;
    if(tap->Rejected || now-tap->Down>1800000){tap->Up=0;return FALSE;}
    if(tap->Up){tap->Up=0;return TRUE;}
    tap->Up=now;return FALSE;
}
static VOID TapRotate(ULONG *x,ULONG *y,UCHAR rotation) {
    ULONG a=*x,b=*y;
    switch(rotation) {
    case 1:*x=32767-b;*y=a;break;
    case 2:*x=32767-a;*y=32767-b;break;
    case 3:*x=b;*y=32767-a;break;
    }
}
static ULONG TapUpdate(TAP *tap,ULONGLONG now,UCHAR count,const UCHAR points[][6],ULONG width,ULONG height,UCHAR rotation) {
    if(!tap->Active) {
        ULONG unit=min(width,height);
        tap->Width=32767*(rotation&1?height:width)/unit;tap->Height=32767*(rotation&1?width:height)/unit;
    }
    ULONG active=0,down=0,action=0;ULONGLONG first=now,last=0;
    for(UCHAR i=0;i<count;i++) {
        UCHAR id=points[i][1]&15;ULONG bit=1u<<id,x=points[i][2]|((ULONG)points[i][3]<<8),y=points[i][4]|((ULONG)points[i][5]<<8);
        TapRotate(&x,&y,rotation);x=(ULONG)((ULONGLONG)x*tap->Width/32767);y=(ULONG)((ULONGLONG)y*tap->Height/32767);
        TAP_POINT *p=&tap->Points[id];if(active&bit)tap->Rejected=TRUE;active|=bit;
        if(!(tap->Active&bit)){
            *p=(TAP_POINT){now,x,y};tap->Pending|=bit;
            if(!tap->Active && count==1 && y+2048>=tap->Height){tap->Edge=bit;tap->Up=FALSE;}
        }
        ULONG dx=TapDistance(x,p->X),dy=TapDistance(y,p->Y);
        if(dx>512 || dy>512)tap->Pending&=~bit;
        if(tap->Edge==bit) {
            if(!tap->Up){tap->AnchorX=x;tap->AnchorY=y;}
            if(count!=1 || y>p->Y+512 || (!tap->Up && now-p->Started>9000000))tap->Edge=0;
            else if(!tap->Up) {
                if(y+1800<=p->Y && dx<=900) {
                    tap->Up=TRUE;tap->Moved=now;
                } else if(dx>=4096 && dy<=2048) {
                    tap->Consumed|=bit;tap->Edge=0;action=x>p->X?TAP_PREVIOUS:TAP_NEXT;
                } else if(dx>900 && dy>=1800)tap->Edge=0;
            } else {
                if(y+1024>=p->Y)tap->Edge=0;
                if(TapDistance(x,tap->AnchorX)>512 || TapDistance(y,tap->AnchorY)>512) {
                    tap->AnchorX=x;tap->AnchorY=y;tap->Moved=now;
                }
            }
        }
        if(count==3) {
            first=min(first,p->Started);last=max(last,p->Started);
            if(dx>1800 || y+1024<p->Y)tap->Rejected=TRUE;
            if(y>=p->Y+4096)down|=bit;
        }
    }
    if(tap->Edge && !(active&tap->Edge)) {
        if(tap->Up && !active)action=TAP_HOME;
        tap->Edge=0;
    }
    ULONG pressed=active&~tap->Active;tap->Active=active;tap->Consumed&=active;
    if(!active){tap->Triple=0;tap->Rejected=FALSE;}
    else if(count>=3) {
        if(count!=3 || (tap->Triple && tap->Triple!=active) || last-first>1800000 || now-first>9000000)tap->Rejected=TRUE;
        tap->Triple=active;
        if(!tap->Rejected && down==active){tap->Rejected=TRUE;tap->Consumed|=active;action=TAP_SCREENSHOT;}
    } else if(tap->Triple)tap->Rejected=TRUE;
    tap->Pending&=active&~tap->Consumed;return (pressed&~tap->Consumed)|action;
}
static ULONG TapHold(TAP *tap,ULONGLONG now) {
    ULONG held=0;
    if(tap->Edge && tap->Up && tap->Active==tap->Edge && now-tap->Moved>=TAP_OVERVIEW_DELAY) {
        tap->Consumed|=tap->Edge;tap->Pending&=~tap->Edge;tap->Edge=0;held=TAP_OVERVIEW;
    }
    for(UCHAR i=0;i<16;i++) {
        TAP_POINT *p=&tap->Points[i];ULONG bit=1u<<i;
        if(tap->Edge==bit && !tap->Up && now-p->Started>=1800000 &&
            TapDistance(tap->AnchorX,p->X)<=512 && TapDistance(tap->AnchorY,p->Y)<=512)tap->Edge=0;
        if((tap->Pending&bit) && now>=p->Started && now-p->Started>4950000)held|=bit;
    }
    tap->Pending&=~held;return held;
}
