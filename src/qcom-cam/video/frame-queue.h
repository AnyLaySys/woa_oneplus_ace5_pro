static ULONG CamVideoFreeFrame(const VIDEO_FRAME *frames,ULONG count) {
    for(ULONG i=0;i<count;i++)if(!frames[i].State)return i;
    return count;
}

static ULONG CamVideoReadyFrame(const VIDEO_FRAME *frames,ULONG count) {
    ULONG slot=count;
    for(ULONG i=0;i<count;i++)if(frames[i].State==2&&(slot==count||frames[i].Time.Sof<frames[slot].Time.Sof))slot=i;
    return slot;
}

static VOID CamVideoPublishFrame(VIDEO_FRAME *frames,ULONG count,ULONG slot,BOOLEAN latest) {
    if(latest)for(ULONG i=0;i<count;i++)if(frames[i].State==2)frames[i].State=0;
    frames[slot].State=2;
}
