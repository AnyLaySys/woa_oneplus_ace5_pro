#pragma once

static inline BOOLEAN CamIspPianoPixel(CAM_ISP_PIXEL_PLAN *plan) {
    static const CAM_ISP_PIXEL_REG values[]={
        {0xd060,1},{0xdbf4,0x400},{0xda60,0},{0xe1f4,0x400},
        {0xe068,68},{0xe06c,68},{0xe070,68},{0xe074,1024},
        {0xe078,1024},{0xe07c,1024},{0xe080,0},{0xe084,0},{0xe088,0},
        {0x78f4,0x400},{0x6460,0},
        {0x6d68,601|(117u<<16)},{0x6d6c,306},{0x6d70,0},{0x6d74,0},{0x6d78,0},{0x6d7c,1023},
        {0x6d80,((-339)&0x1fff)|(512u<<16)},{0x6d84,(-173)&0x1fff},{0x6d88,512},{0x6d8c,0},{0x6d90,0},{0x6d94,1023},
        {0x6d98,((-429)&0x1fff)|(((-83)&0x1fffu)<<16)},{0x6d9c,512},{0x6da0,512},{0x6da4,0},{0x6da8,0},{0x6dac,1023}
    };
    if(!plan||plan->Count!=CAM_ISP_PIXEL_REGS)return FALSE;
    for(ULONG i=0;i<RTL_NUMBER_OF(values);i++) {
        ULONG found=0;
        for(ULONG j=0;j<plan->Count;j++)if(plan->Registers[j].Offset==values[i].Offset) {
            plan->Registers[j].Value=values[i].Value;found++;
        }
        if(found!=1)return FALSE;
    }
    return TRUE;
}
