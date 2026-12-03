#pragma once

#include "isp-input.h"
#include "isp-pixel.h"
#include "isp-piano.h"
#include "isp-bus.h"
#include "isp-precision.h"
#include "isp-gtm-reference.h"
#include "dma-idle.h"
#include "csid-commit.h"

/* Only configuration registers are retained here. Image-address writes
   enqueue buffers and must not be used for standby checks or restoration. */
static BOOLEAN CamIspFdAdd(QCAM_ISP_FD_STATE *state,ULONG region,ULONG offset,ULONG value) {
    if(state->Count>=QCAM_ISP_FD_REG_COUNT)return FALSE;
    ULONG i=state->Count++;
    state->Region[i]=region;state->Offset[i]=offset;state->Expected[i]=value;
    return TRUE;
}

static BOOLEAN CamIspFdBuildMode(QCAM_ISP_FD_STATE *state,ULONG width,ULONG height,ULONGLONG address,ULONG capacity,ULONG profile) {
    CAM_ISP_RAW10_INPUT input;CAM_ISP_PIXEL_PLAN pixel;CAM_ISP_FD_PLAN bus;
    BOOLEAN half=profile==1,exact=profile==2;
    ULONG outWidth=profile==43?256:exact?1024:QCAM_ISP_FD_WIDTH,outHeight=profile==43?192:exact?768:QCAM_ISP_FD_HEIGHT;
    BOOLEAN cropInput=profile==36||profile==37;
    ULONG pixelWidth=cropInput?outWidth:width,pixelHeight=cropInput?outHeight:height;
    if(!state||!CamIspRaw10Input(&input,0,0,cropInput?(width-outWidth)/2:0,cropInput?(height-outHeight)/2:0,pixelWidth,pixelHeight)||
       profile>47||((exact||profile>=7)&&(width!=4096||height!=3072))||
       !(((profile>=17&&profile<=21)||profile==24||profile==25)?CamIspPixelLumaDiagnostic(&pixel,width,height,profile>=24?profile-19:profile-17):(profile==13||profile==16||profile==23)?CamIspPixelBds2Reference(&pixel):profile==6?CamIspPixelCstBiasDiagnostic(&pixel,width,height):profile==5?CamIspPixelChromaDiagnostic(&pixel,width,height):profile==4?CamIspPixelConstant(&pixel,width,height):half?CamIspPixelReference(&pixel,width>>1,height>>1):
           CamIspPixelReferenceOutput(&pixel,pixelWidth,pixelHeight,outWidth,outHeight,!exact&&!cropInput&&profile!=43))||
       !(profile==43?CamIspFdPlanPackedStride(&bus,outWidth,outHeight,address,capacity,3,TRUE):profile==3?CamIspFdPlanPacked(&bus,outWidth,outHeight,address,capacity,1):
           CamIspFdPlan(&bus,outWidth,outHeight,address,capacity)))return FALSE;
    if(profile>=42&&!CamIspPianoPixel(&pixel))return FALSE;
    if((profile==33||(profile>=38&&profile<=41)||cropInput)&&!CamIspPixelMainBlacklevelReference(&pixel))return FALSE;
    if(cropInput)for(ULONG i=0;i<CAM_ISP_INPUT_REGS;i++)
        if(input.Registers[i].Offset==0x694)input.Registers[i].Value=(height<<16)|width;
    if(profile==34||profile==35)for(ULONG i=0;i<pixel.Count;i++) {
        ULONG offset=pixel.Registers[i].Offset;
        if(profile==34&&(offset==0xda70||offset==0xda74))pixel.Registers[i].Value=0x40004000;
        if(profile==35&&offset==0x7760)pixel.Registers[i].Value&=~1u;
    }
    if(profile==37)for(ULONG i=0;i<pixel.Count;i++)
        if(pixel.Registers[i].Offset==0x6f60)pixel.Registers[i].Value&=~1u;
    if(profile==40)for(ULONG i=0;i<pixel.Count;i++)
        if(pixel.Registers[i].Offset==0xdbf4||pixel.Registers[i].Offset==0xe1f4||pixel.Registers[i].Offset==0x78f4)
            pixel.Registers[i].Value|=0x400;
    RtlZeroMemory(state,sizeof(*state));state->Size=sizeof(*state);state->Abi=QCAM_ABI;
    state->Width=outWidth;state->Height=outHeight;
    state->Stride=bus.Output.Stride;state->ImageBytes=bus.Output.Bytes;state->Address=address;
    state->ScalerWidth=pixelWidth>>(half||profile==13||profile==16||profile==23);state->ScalerHeight=pixelHeight>>(half||profile==13||profile==16||profile==23);
    if(!CamIspFdAdd(state,CamTfe,0x924,0)||!CamIspFdAdd(state,CamTfe,0x6260,0)||
       /* Original GTM disable emitter 0xea0e0 targets CONTROL at 0x6660.
          0x6658 is the LUT bank selector and cannot disable the module. */
       !CamIspFdAdd(state,CamTfe,0x6660,0)||!CamIspFdAdd(state,CamTfe,0x1ec,3)||
       !CamIspFdAdd(state,CamTfe,0xc1ec,3)||!CamIspFdAdd(state,CamTfe,0x858,0x1036))return FALSE;
    for(ULONG resource=1;resource<=2;resource++) {
        ULONG registers[4];
        if(!CamIspCompDecompDisabled(registers,resource,0,profile==40||profile>=42?0:1,0))return FALSE;
        for(ULONG i=0;i<4;i+=2)
            if(!CamIspFdAdd(state,CamTfe,registers[i],registers[i+1]))return FALSE;
    }
    for(ULONG i=0;i<CAM_ISP_INPUT_REGS;i++)
        if(!CamIspFdAdd(state,CamCsid,input.Registers[i].Offset,input.Registers[i].Value))return FALSE;
    for(ULONG i=0;i<pixel.Count;i++)
        if(!CamIspFdAdd(state,CamTfe,pixel.Registers[i].Offset,pixel.Registers[i].Value))return FALSE;
    /* Native CC/BLS/WB disable emitters change only control bit0 after
       selecting the retained context. These explicit diagnostics keep
       actual RAW and every other module unchanged. */
    ULONG bypassOffset=profile==9?0x6460:profile==10?0xda60:profile==11?0xe060:(profile==26||profile==28||profile==29)?0x6d60:0;
    if(bypassOffset)for(ULONG i=0;i<state->Count;i++)
        if(state->Region[i]==CamTfe&&state->Offset[i]==bypassOffset)state->Expected[i]&=~1u;
    /* Expose the unsigned native internal range through the hardware CRC.
       No CPU pixels or production-color interpretation in these probes. */
    if(profile==28||profile==29)for(ULONG i=0;i<state->Count;i++)
        if(state->Region[i]==CamTfe&&(state->Offset[i]==0x7374||state->Offset[i]==0x7574||state->Offset[i]==0x757c))
            state->Expected[i]=(profile==28?8u:6u)<<3;
    /* Keep the native matrix and real sensor input. A separately labelled
       diagnostic adds the verified native neutral bias512 to Y, so signed
       luma arithmetic can be observed before clamp. Not production color. */
    if(profile==12)for(ULONG i=0;i<state->Count;i++)
        if(state->Region[i]==CamTfe&&state->Offset[i]==0x6d78)state->Expected[i]=512;
    for(ULONG i=0;i<38;i++) {
        ULONG offset=bus.Registers[i].Offset;
        if((offset&255)==4)continue;
        if((profile==39||profile==43)&&(offset==0x1460||offset==0x1560))bus.Registers[i].Value=0;
        if(!CamIspFdAdd(state,CamTfe,offset,bus.Registers[i].Value))return FALSE;
    }
    if(state->Count!=QCAM_ISP_FD_BASE_REG_COUNT)return FALSE;
    if(profile==7||profile==22||profile==23) {
        ULONG words[49],offsets[49],first;
        if(!CamIspCompandRaw10Reference(words)||!CamIspCompDecompRegisters(offsets,17,&first)||first!=1)return FALSE;
        /* The FD resource has no shared context. Replace its retained
           disabled control and append the complete native curve packet. */
        BOOLEAN control=FALSE;
        for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe&&state->Offset[i]==offsets[1]) {
            state->Expected[i]=words[1];control=TRUE;
        }
        if(!control)return FALSE;
        for(ULONG i=2;i<49;i++)if(!CamIspFdAdd(state,CamTfe,offsets[i],words[i]))return FALSE;
    }
    if(profile>=14&&profile<42) {
        CAM_ISP_GTM gtm;
        if(!CamIspGtmNativeReference(&gtm,0))return FALSE;
        for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe&&state->Offset[i]==0x6660)state->Expected[i]=1;
        for(ULONG i=0;i<263;i++)if(i!=2)
            if(!CamIspFdAdd(state,CamTfe,0x6658+i*4,gtm.Registers[i]))return FALSE;
    }
    if(profile>=42) {
        if(!CamIspFdAdd(state,CamTfe,0x78e4,1)||!CamIspFdAdd(state,CamTfe,0x6ef4,0x400)||
           !CamIspFdAdd(state,CamTfe,0x6cf4,0x400))return FALSE;
        for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe&&
            (state->Offset[i]==0x147c||state->Offset[i]==0x157c))state->Expected[i]=0;
        const ULONG controls[]={0x7760,0x6d60,0x6b58};
        const ULONG selectors[]={0x78e4,0x6ef4,0x6cf4};
        for(ULONG n=0;n<3;n++) {
            ULONG destination=MAXULONG,source=MAXULONG;
            for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe) {
                if(state->Offset[i]==controls[n])destination=i;
                if(state->Offset[i]==selectors[n])source=i;
            }
            if(destination==MAXULONG||source<=destination||source==MAXULONG)return FALSE;
            ULONG value=state->Expected[source];
            for(ULONG i=source;i>destination;i--) {
                state->Region[i]=state->Region[i-1];state->Offset[i]=state->Offset[i-1];state->Expected[i]=state->Expected[i-1];
            }
            state->Region[destination]=CamTfe;state->Offset[destination]=selectors[n];state->Expected[destination]=value;
        }
    }
    if(profile==44||profile==46)
        if(!CamIspFdAdd(state,CamTfe,0x141c,0x21)||!CamIspFdAdd(state,CamTfe,0x151c,0x21))return FALSE;
    state->Profile=profile;state->Stage=1;
    return state->Count==QCAM_ISP_FD_PROFILE_REG_COUNT(profile);
}

static inline BOOLEAN CamIspFdBuildAndroidDma(QCAM_ISP_FD_STATE *state,ULONG width,ULONG height,ULONGLONG address,ULONG capacity) {
    static const CAM_ISP_PIXEL_REG geometry[]={
        {0x6f60,0x1},{0x6f64,0x600},{0x6f68,0xfff0bff},{0x6f6c,0xc0cccccd},
        {0x6f70,0x0},{0x6f74,0xc0cccccd},{0x6f78,0x0},{0x6f7c,0x0},
        {0x6f80,0x0},{0x6f84,0x0},{0x7160,0x1},{0x7164,0x600},
        {0x7168,0xfff0bff},{0x716c,0xc199999a},{0x7170,0x0},{0x7174,0xc199999a},
        {0x7178,0x0},{0x717c,0x0},{0x7180,0x0},{0x7184,0x0},
        {0x7360,0xe01},{0x7368,0x1df},{0x736c,0x27f},{0x7370,0x0},
        {0x7374,0x10},{0x7378,0x0},{0x737c,0x0},{0x7380,0x0},
        {0x7384,0x0},{0x7388,0xff},{0x738c,0x0},{0x7390,0x0},
        {0x7394,0x0},{0x7560,0x3e01},{0x7568,0xef},{0x756c,0x13f},
        {0x7570,0x0},{0x7574,0x10},{0x7578,0x0},{0x757c,0x10},
        {0x7580,0x0},{0x7584,0x0},{0x7588,0xff},{0x758c,0xff},
        {0x7590,0x0},{0x7594,0x0},
    };
    CAM_ISP_FD_PLAN bus;
    if(width!=4096||height!=3072||!CamIspFdBuildMode(state,width,height,address,capacity,42)||
       !CamIspFdPlan(&bus,640,480,address,capacity))return FALSE;
    ULONG replaced=0;
    for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe) {
        ULONG offset=state->Offset[i];
        for(ULONG j=0;j<RTL_NUMBER_OF(geometry);j++)if(offset==geometry[j].Offset){state->Expected[i]=geometry[j].Value;replaced++;}
        for(ULONG j=0;j<38;j++)if(offset==bus.Registers[j].Offset&&(offset&255)!=4)state->Expected[i]=bus.Registers[j].Value;
    }
    state->Width=640;state->Height=480;state->Stride=bus.Output.Stride;state->ImageBytes=bus.Output.Bytes;
    return replaced==RTL_NUMBER_OF(geometry);
}

static inline BOOLEAN CamIspFdValidPlan(const QCAM_ISP_FD_STATE *state) {
    return state&&state->Profile<=47&&state->Count==QCAM_ISP_FD_PROFILE_REG_COUNT(state->Profile);
}

static inline BOOLEAN CamIspFdBuildAssist(QCAM_ISP_FD_STATE *state,ULONG width,ULONG height,
    ULONG outWidth,ULONG outHeight,ULONGLONG address,ULONG capacity) {
    CAM_ISP_PIXEL_PLAN pixel;CAM_ISP_FD_PLAN bus;CAM_ISP_NV12_OUTPUT output;
    if(!CamIspFdBuildMode(state,width,height,address,QCAM_FRAME_BYTES,47)||
       !CamIspPixelAspectOutput(&pixel,width,height,outWidth,outHeight)||!CamIspPianoPixel(&pixel)||
       !CamIspNv12AssistOutput(&output,outWidth,outHeight,address,capacity)||
       !CamIspFdPlanOutput(&bus,&output,outHeight,3))return FALSE;
    for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe) {
        ULONG at=state->Offset[i];
        for(ULONG j=0;j<pixel.Count;j++)if(at==pixel.Registers[j].Offset)state->Expected[i]=pixel.Registers[j].Value;
        for(ULONG j=0;j<38;j++)if(at==bus.Registers[j].Offset&&(at&255)!=4) {
            state->Expected[i]=(at==0x147c||at==0x157c)?0:bus.Registers[j].Value;
        }
    }
    state->Width=outWidth;state->Height=outHeight;state->Stride=output.Stride;state->ImageBytes=output.Bytes;
    return TRUE;
}

/* Load only the bank inactive before FD configuration. Before[] retains
   the original selection until stop/drain restores it; the overwritten
   inactive LUT is never silently substituted for the original active one. */
static inline BOOLEAN CamIspFdGammaBank(const QCAM_ISP_FD_STATE *state,ULONG *bank) {
    if(!bank||!CamIspFdValidPlan(state)||(state->Profile!=8&&(state->Profile<15||state->Profile>47))||(state->Stage&3)!=3)return FALSE;
    ULONG before[3]={0},found=0;
    for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe&&state->Offset[i]>=0x6b58&&state->Offset[i]<=0x6b60) {
        ULONG n=(state->Offset[i]-0x6b58)/4;
        if(found&(1u<<n))return FALSE;
        before[n]=state->Before[i];found|=1u<<n;
    }
    if(found!=7||before[0]>1||before[1]!=before[0]||before[2]>1)return FALSE;
    *bank=before[0]^1u;return TRUE;
}

static inline BOOLEAN CamIspFdGammaConfigured(QCAM_ISP_FD_STATE *state) {
    ULONG bank;
    if(!CamIspFdGammaBank(state,&bank)||!state->GammaLoaded||state->GammaStatus||state->GammaBank!=bank)return FALSE;
    const ULONG expected[]={bank,bank,1};
    for(ULONG i=0;i<3;i++)if(state->GammaConfig[i]!=expected[i])return FALSE;
    for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe&&state->Offset[i]>=0x6b58&&state->Offset[i]<=0x6b60) {
        ULONG n=(state->Offset[i]-0x6b58)/4;
        state->Expected[i]=state->Configured[i]=expected[n];
    }
    return TRUE;
}

static BOOLEAN CamIspFdBuildProfile(QCAM_ISP_FD_STATE *state,ULONG width,ULONG height,ULONGLONG address,ULONG capacity,BOOLEAN half) {
    if(half!=TRUE&&half!=FALSE)return FALSE;
    return CamIspFdBuildMode(state,width,height,address,capacity,half?1:0);
}

static BOOLEAN CamIspFdBuild(QCAM_ISP_FD_STATE *state,ULONG width,ULONG height,ULONGLONG address,ULONG capacity) {
    return CamIspFdBuildProfile(state,width,height,address,capacity,FALSE);
}

static PUCHAR CamIspFdBase(PUCHAR csid,PUCHAR tfe,ULONG region) {
    return region==CamCsid?csid:tfe;
}

/* Read only after a fresh paired FD completion. Standby readback alone
   does not establish that the same controls survive receiver startup.
   IPP CFG0 gains its documented path-enable bit when streaming starts. */
static inline BOOLEAN CamIspFdFrameRegisters(PUCHAR csid,PUCHAR tfe,QCAM_ISP_FD_STATE *state) {
    if(!CamIspFdValidPlan(state)||(state->Stage&0x1f)!=0x1f||
       !state->FrameSof||state->FrameEof<=state->FrameSof)return FALSE;
    state->AtFrameCount=state->AtFrameMismatch=0;
    for(ULONG i=0;i<state->Count;i++) {
        ULONG expected=state->Expected[i];
        if(state->Region[i]==CamCsid&&state->Offset[i]==0x600)expected|=0x80000000u;
        state->AtFrame[i]=CamRead(CamIspFdBase(csid,tfe,state->Region[i]),state->Offset[i]);
        if(state->AtFrame[i]!=expected)state->AtFrameMismatch++;
        state->AtFrameCount++;
    }
    return TRUE;
}

static NTSTATUS CamIspFdApply(PUCHAR csid,PUCHAR tfe,QCAM_ISP_FD_STATE *state) {
    if(!CamIspFdValidPlan(state))return STATUS_INVALID_PARAMETER;
    if(CamRead(csid,0)!=0x30000006||CamRead(tfe,0)!=0x10000000)return STATUS_REVISION_MISMATCH;
    if(!CamDmaResourcesIdle(csid,tfe)||(CamRead(csid,0x3f0)&31)||CamRead(tfe,0x924))return STATUS_DEVICE_BUSY;
    const ULONG contexts[]={0xdbf4,0xe1f4,0x78f4,0x8ef4,0xe3f4};
    for(ULONG i=0;i<sizeof(contexts)/sizeof(contexts[0]);i++)
        if(CamRead(tfe,contexts[i])&0x41f)return STATUS_DEVICE_BUSY;
    for(ULONG i=0;i<state->Count;i++)
        state->Before[i]=CamRead(CamIspFdBase(csid,tfe,state->Region[i]),state->Offset[i]);
    /* Disable processing with the native bit0 update. Keep compression-mode
       and other control fields; zeroing the whole word changed reset mode1
       (live readback0x4) into mode0 even while the module was disabled. */
    for(ULONG i=0;i<state->Count;i++)
        if(state->Region[i]==CamTfe&&((state->Offset[i]==0x6260&&state->Profile!=7&&state->Profile!=22&&state->Profile!=23)||state->Offset[i]==0xe260||state->Offset[i]==0x8d60||(state->Offset[i]==0x6660&&(state->Profile<14||state->Profile>=42))||(state->Profile==9&&state->Offset[i]==0x6460)||(state->Profile==10&&state->Offset[i]==0xda60)||(state->Profile==11&&state->Offset[i]==0xe060)||(state->Profile==35&&state->Offset[i]==0x7760)||((state->Profile==26||state->Profile==28||state->Profile==29)&&state->Offset[i]==0x6d60)))
            state->Expected[i]=state->Before[i]&~1u;
        else if(state->Region[i]==CamTfe&&state->Offset[i]==0x858)
            /* Stock group1 FD startup ORs the sun LPDDR5(X) static value,
               including plain NV12/PLAIN8 outputs with no UBWC metadata. */
            state->Expected[i]=state->Profile>=42?state->Before[i]:(state->Before[i]|0x1036);
    if(state->Profile>=14&&state->Profile<42) {
        ULONG bank=MAXULONG,second=MAXULONG;
        for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe) {
            if(state->Offset[i]==0x6658)bank=state->Before[i];
            if(state->Offset[i]==0x665c)second=state->Before[i];
        }
        if(bank>1||second!=bank)return STATUS_NOT_SUPPORTED;
        state->GtmBank=bank^1u;
        for(ULONG i=0;i<state->Count;i++)if(state->Region[i]==CamTfe&&(state->Offset[i]==0x6658||state->Offset[i]==0x665c))
            state->Expected[i]=state->GtmBank;
    }
    state->Stage|=2;
    for(ULONG i=0;i<state->Count;i++)
        CamWrite(CamIspFdBase(csid,tfe,state->Region[i]),state->Offset[i],state->Expected[i]);
    CamCsidCommit(csid,1);
    NTSTATUS status=STATUS_SUCCESS;
    for(ULONG i=0;i<state->Count;i++) {
        state->Configured[i]=CamRead(CamIspFdBase(csid,tfe,state->Region[i]),state->Offset[i]);
        if(state->Configured[i]!=state->Expected[i])status=STATUS_IO_DEVICE_ERROR;
    }
    return status;
}

static NTSTATUS CamIspFdRestoreRegisters(PUCHAR csid,PUCHAR tfe,QCAM_ISP_FD_STATE *state) {
    if(!state||!(state->Stage&2))return STATUS_SUCCESS;
    if(!CamIspFdValidPlan(state))return STATUS_INVALID_PARAMETER;
    if(!CamDmaResourcesIdle(csid,tfe))return STATUS_DEVICE_BUSY;
    for(ULONG i=state->Count;i;i--)
        CamWrite(CamIspFdBase(csid,tfe,state->Region[i-1]),state->Offset[i-1],state->Before[i-1]);
    CamCsidCommit(csid,1);
    NTSTATUS status=STATUS_SUCCESS;
    for(ULONG i=0;i<state->Count;i++) {
        state->Restored[i]=CamRead(CamIspFdBase(csid,tfe,state->Region[i]),state->Offset[i]);
        if(state->Restored[i]!=state->Before[i])status=STATUS_IO_DEVICE_ERROR;
    }
    state->RestoreStatus=(ULONG)status;
    if(status==STATUS_SUCCESS)state->Stage|=32;
    return status;
}
