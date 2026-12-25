#pragma once
static ULONG KeyFeedback(KEYS *k,UCHAR state,ULONGLONG now) {
    KEY_FEEDBACK *f=&k->Feedback;
    ULONG action=0;UCHAR pressed=state&~f->State,volume=(state==2 || state==4)?state:0;
    if(pressed&1)f->PowerDone=f->PowerSent=FALSE;
    if((state&1) && state!=f->State)f->PowerAt=now;
    if(state==6 && pressed)action=1;
    if((state&1) && (state&6)){f->PowerDone=TRUE;if(pressed)action=1;}
    if((f->State&1) && !(state&1) && !f->PowerDone)action=1;
    if(state==1 && !f->PowerDone && now>=f->PowerAt && now-f->PowerAt>=24000000){f->PowerDone=TRUE;action=1;}
    if((state==1 || state==3) && !f->PowerSent && now>=f->PowerAt && now-f->PowerAt>=30000000){f->PowerSent=TRUE;action|=8;}
    BOOLEAN first=volume!=f->Volume;
    if(first)f->Limited=0;
    if(volume && !f->Limited && (first || now>=f->RepeatDue)) {
        ULONG limits=VolumeLimits(k);
        if((limits&QH_VOLUME_READY) && (limits&(volume==2?QH_VOLUME_MAX:QH_VOLUME_MIN)))f->Limited=1;
        else {
            f->RepeatDue=now+(first?2700000:650000);
            action=first || (limits&QH_VOLUME_READY)?5:4;
        }
    }
    if(f->Limited==1)action=2;
    f->Volume=volume;f->State=state;return action;
}
