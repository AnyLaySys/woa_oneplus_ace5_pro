#pragma once

#define CAM_JPEG_PACK_BYTES 73728u
#define CAM_JPEG_PACK_REGS 17u

typedef struct { ULONG Offset,Value; } CAM_JPEG_PACK_REG;
typedef struct { ULONG SourceBytes,OutputBytes; CAM_JPEG_PACK_REG Registers[CAM_JPEG_PACK_REGS]; } CAM_JPEG_PACK_PLAN;

static BOOLEAN CamJpegCopyPlan(CAM_JPEG_PACK_PLAN *plan,ULONGLONG source,ULONGLONG output,ULONG capacity,BOOLEAN pair) {
    ULONG rows=pair?2700:288,stride=pair?512:256,sourceBytes=rows*512,outputBytes=pair?1382400:CAM_JPEG_PACK_BYTES;
    ULONG sourceSpan=(rows-1)*512+256,outputSpan=(rows-1)*stride+256;
    if(!plan||(pair!=TRUE&&pair!=FALSE)||!source||!output||((source|output)&255)||capacity<outputBytes||
       source>0x100000000ULL-sourceSpan||output>0x100000000ULL-outputSpan||
       (source<output+outputSpan&&output<source+sourceSpan))return FALSE;
    const ULONG offsets[]={0x2c,0x44,0x48,0x4c,0x50,0x58,0xb8,0xc4,0xc8,0xcc,0xd0,0xd4,0xd8,0x188,0x194,0x19c,0x18};
    const ULONG values[]={0x0220004f,((rows-1)<<16)|255,512,0,0,0,0x18f,(rows<<16)|256,stride,rows-1,0x00ff00ff,0,0,0,0x200000,0x200000,0x80005};
    plan->SourceBytes=sourceBytes;plan->OutputBytes=outputBytes;
    for(ULONG i=0;i<CAM_JPEG_PACK_REGS;i++){plan->Registers[i].Offset=offsets[i];plan->Registers[i].Value=values[i];}
    return TRUE;
}

static BOOLEAN CamJpegPackPlan(CAM_JPEG_PACK_PLAN *plan,ULONGLONG source,ULONGLONG output,ULONG capacity) {
    return CamJpegCopyPlan(plan,source,output,capacity,FALSE);
}
