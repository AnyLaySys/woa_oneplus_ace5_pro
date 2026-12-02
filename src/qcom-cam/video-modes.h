#pragma once

/* Shared by the capture IOCTLs and AVStream format negotiation. */
static const ULONG QcamVideoDimensions[][2]={
    {160,120},{320,240},{640,360},{640,480},{800,600},{960,540},{1024,768},
    {1280,720},{1280,960},{1600,900},{1600,1200},{1920,1080},{1920,1440},
    {2048,1536},{2304,1728},{2560,1440},{2560,1920},{3264,2448},
    {3840,2160},{4096,2304},{4096,3072}
};

static inline BOOLEAN CamVideoDimensionsSupported(ULONG width,ULONG height) {
    for(ULONG i=0;i<sizeof(QcamVideoDimensions)/sizeof(QcamVideoDimensions[0]);i++)
        if(width==QcamVideoDimensions[i][0]&&height==QcamVideoDimensions[i][1])return TRUE;
    return FALSE;
}
