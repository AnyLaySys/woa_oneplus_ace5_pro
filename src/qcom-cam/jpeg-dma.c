#include "cam.h"
#include "jpeg-dma-plan.h"
#include "isp-pair.h"
#include "dma-idle.h"
#include "smmu-route-check.h"
#include "tbu-translate.h"
#include "frame-map-table.h"
#include "smmu-fault.h"
#include "isp-dma-fault.h"
#include "../platform/lock.h"

static NTSTATUS JpegRoute(CAM *c,BOOLEAN pair) {
    QCAM_JPEG_DMA_PACK_STATE *s=&c->JpegPack;
    const QCOM_SMMU_STREAM streams[]={{0x18a0,0}};QCOM_SMMU_REPLY reply;
    NTSTATUS status=CamSmmuRoute(c,'GEPJ',1,streams,&reply);
    if(!NT_SUCCESS(status))return status;
    s->RouteSlot=reply.slots[0];s->RouteControl=reply.control;
    PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquire(&guard,TRUE);
    if(status!=STATUS_SUCCESS)return status;
    if(!CamSmmuExactRoute(c->Base[CamSmmu],0x18a0,reply.slots[0],reply.control)) {
        status=STATUS_IO_DEVICE_ERROR;goto done;
    }
    s->Stage|=4;
    const ULONG offsets[]={0,pair?QCAM_FRAME_BYTES*3+512:147456-256,QCAM_FRAME_BYTES,QCAM_FRAME_BYTES+s->ImageBytes-256};
    for(ULONG i=0;i<4;i++) {
        c->TbuPending=TRUE;
        status=CamTbuTranslateExpected(c->Base[CamSfTbu],0x18a0,c->FrameAddress.QuadPart+offsets[i],
            MmGetPhysicalAddress((PUCHAR)c->Frame+offsets[i]).QuadPart,i<2?0x408:0x409,s->Translation[i]);
        if(status!=STATUS_DEVICE_BUSY)c->TbuPending=FALSE;
        if(!NT_SUCCESS(status))goto done;
    }
    s->Stage|=8;
done:
    NTSTATUS released=PlatformLockRelease(&guard);return NT_SUCCESS(status)?released:status;
}

static NTSTATUS JpegNocBegin(CAM *c) {
    QCAM_JPEG_DMA_PACK_STATE *s=&c->JpegPack;PUCHAR noc=c->Base[CamNocNrt];
    s->NocControlBefore=CamRead(noc,8);s->NocBefore=CamRead(noc,0x10);
    if(s->NocControlBefore>1||s->NocBefore)return STATUS_DEVICE_BUSY;
    s->NocOwned=1;CamWrite(noc,8,s->NocControlBefore|1u);
    return CamRead(noc,8)==(s->NocControlBefore|1u)?STATUS_SUCCESS:STATUS_IO_DEVICE_ERROR;
}

NTSTATUS CamJpegDmaStop(CAM *c) {
    if(!c->JpegOwned&&!c->JpegPending)return STATUS_SUCCESS;
    QCAM_JPEG_DMA_PACK_STATE *s=&c->JpegPack;PUCHAR jpeg=c->Base[CamJpeg];NTSTATUS status=STATUS_SUCCESS;
    if(c->JpegPending) {
        CamWrite(jpeg,0xc,0);CamWrite(jpeg,0x14,MAXULONG);CamWrite(jpeg,0x1c,4);
        status=CamWait(jpeg,0x10,0x200,0x200,100000);s->HaltStatus=(ULONG)status;s->Irq[3]=CamRead(jpeg,0x10);
        if(NT_SUCCESS(status)) {
            CamWrite(jpeg,0x14,MAXULONG);CamWrite(jpeg,8,0x32083);
            status=CamWait(jpeg,0x10,0x400,0x400,100000);
        }
        if(!NT_SUCCESS(status)){c->Faulted=TRUE;return status;}
        ULONGLONG deadline=KeQueryInterruptTime()+1000000;
        do {
            for(ULONG i=0;i<2;i++)s->SfAfter[i]=CamRead64(c->Base[CamSfTbu],0xc10+i*0x10);
            if(!(s->SfAfter[0]|s->SfAfter[1]))break;
            CamDelay(10);
        }while(KeQueryInterruptTime()<deadline);
        s->DrainStatus=(s->SfAfter[0]|s->SfAfter[1])?(ULONG)STATUS_DEVICE_BUSY:0;
        if(s->DrainStatus){c->Faulted=TRUE;return (NTSTATUS)s->DrainStatus;}
        c->JpegPending=FALSE;
    }
    if(s->NocOwned) {
        PUCHAR noc=c->Base[CamNocNrt];s->NocCount=1;s->NocWords[0]=CamRead(noc,0x10);
        if(s->NocWords[0])for(ULONG i=1;i<9;i++){s->NocWords[i]=CamRead(noc,0x1c+i*4);s->NocCount++;}
        CamWrite(noc,8,s->NocControlBefore);
        s->NocRestoreStatus=CamRead(noc,8)==s->NocControlBefore?0:(ULONG)STATUS_IO_DEVICE_ERROR;
        if(!s->NocRestoreStatus)s->NocOwned=0;
        else status=(NTSTATUS)s->NocRestoreStatus;
    }
    if(c->JpegOwned) {
        for(ULONG i=0;i<s->ConfigCount;i++)CamWrite(jpeg,s->Offset[i],s->Before[i]);
        CamWrite(jpeg,0x14,MAXULONG);CamWrite(jpeg,0xc,s->MaskBefore);
        for(ULONG i=0;i<s->ConfigCount;i++)if(CamRead(jpeg,s->Offset[i])!=s->Before[i])status=STATUS_IO_DEVICE_ERROR;
        if(CamRead(jpeg,0xc)!=s->MaskBefore)status=STATUS_IO_DEVICE_ERROR;
        s->RestoreStatus=(ULONG)status;
        if(NT_SUCCESS(status)){c->JpegOwned=FALSE;s->Stage|=64;}
        else c->Faulted=TRUE;
    }
    return status;
}

NTSTATUS CamJpegDmaPack(CAM *c,BOOLEAN pair) {
    QCAM_JPEG_DMA_PACK_STATE *s=&c->JpegPack;
    if(c->JpegPending||c->JpegOwned||(c->Powered&&(!c->IspStreamFile||!c->Configured||!c->IspRoute.domain))||c->BusOn||c->DmaActive||c->RxActive||c->StreamFile||
       c->IspFdOwned||c->CdmPending||c->ScmPending||c->TbuPending||c->CrmPending)return STATUS_DEVICE_BUSY;
    RtlZeroMemory(s,sizeof(*s));s->Size=sizeof(*s);s->Abi=QCAM_ABI;
    QCAM_ISP_FD_STATE *input=c->IspFd;
    if(!input||!c->Frame||!c->FrameBuffer||!c->FrameLow||c->FrameMapped||
       input->Address!=(ULONGLONG)c->FrameAddress.QuadPart||!input->FrameSof||input->FrameEof<=input->FrameSof)return STATUS_DEVICE_NOT_READY;
    if(pair) {
        if(!CamIspFdPairReady(input))return STATUS_DEVICE_NOT_READY;
        if(!CamIspPairCoverage(c->Frame,(PUCHAR)c->Frame+QCAM_FRAME_BYTES*3+256,QCAM_ISP_FD_BYTES))return STATUS_DATA_ERROR;
    } else if(input->Status||input->Profile!=43||(input->Stage&0x7f)!=0x7f||input->NocStatus||
       input->GuardChanged||input->Width!=256||input->Height!=192||input->Stride!=512||input->ImageBytes!=147456)return STATUS_DEVICE_NOT_READY;
    CAM_JPEG_PACK_PLAN plans[2];ULONG jobs=pair?2:1,outputBytes=pair?QCAM_ISP_FD_BYTES:CAM_JPEG_PACK_BYTES;
    for(ULONG job=0;job<jobs;job++)
        if(!CamJpegCopyPlan(&plans[job],c->FrameAddress.QuadPart+(job?QCAM_FRAME_BYTES*3+512:0),
           c->FrameAddress.QuadPart+QCAM_FRAME_BYTES+job*256,outputBytes,pair))return STATUS_INVALID_PARAMETER;
    s->Width=pair?1280:256;s->Height=pair?720:192;s->Stride=s->Width;s->ImageBytes=outputBytes;
    s->SourceAddress=c->FrameAddress.QuadPart;s->OutputAddress=s->SourceAddress+QCAM_FRAME_BYTES;
    s->SourceSof=input->FrameSof;s->SourceEof=input->FrameEof;s->Stage=1;
    PUCHAR destination=(PUCHAR)c->Frame+QCAM_FRAME_BYTES;
    RtlFillMemory(destination-4096,outputBytes+8192,0xa5);
    KeFlushIoBuffers(c->FrameMdl[0],FALSE,TRUE);KeFlushIoBuffers(c->FrameMdl[1],FALSE,TRUE);KeMemoryBarrier();
    c->ProbeLimit=0;c->PipelineLimit=0;
    NTSTATUS status=CamPowerOn(c);
    if(NT_SUCCESS(status))status=CamBusOn(c);
    QCAM_JPEG_DMA_STATE clocks={0};
    if(NT_SUCCESS(status))status=CamJpegClocksOn(c,&clocks);
    if(NT_SUCCESS(status))status=CamEnsureStaticQos(c);
    if(!NT_SUCCESS(status))return status;
    s->Stage|=2;
    if(!CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe]))return STATUS_DEVICE_BUSY;
    status=JpegRoute(c,pair);if(!NT_SUCCESS(status))return status;
    PUCHAR jpeg=c->Base[CamJpeg];
    if(CamRead(jpeg,0)!=0x40020000||CamRead(jpeg,4)!=3)return STATUS_REVISION_MISMATCH;
    s->CoreBefore=CamRead(jpeg,0x18);s->MaskBefore=CamRead(jpeg,0xc);s->Irq[0]=CamRead(jpeg,0x10);
    if(s->CoreBefore||CamRead(jpeg,0x1c)||CamRead(jpeg,0x34)||CamRead(jpeg,0xbc))return STATUS_DEVICE_BUSY;
    for(ULONG i=0;i<CAM_JPEG_PACK_REGS;i++) {
        s->Offset[i]=plans[0].Registers[i].Offset;s->Expected[i]=plans[0].Registers[i].Value;
        s->Before[i]=CamRead(jpeg,s->Offset[i]);s->ConfigCount++;
    }
    c->JpegOwned=TRUE;
    status=JpegNocBegin(c);if(!NT_SUCCESS(status))return status;
    c->JpegPending=TRUE;CamWrite(jpeg,0xc,0);CamWrite(jpeg,0x14,MAXULONG);CamWrite(jpeg,8,0x32083);
    status=CamWait(jpeg,0x10,0x400,0x400,100000);s->ResetStatus=(ULONG)status;s->Irq[1]=CamRead(jpeg,0x10);
    if(!NT_SUCCESS(status))return status;
    for(ULONG job=0;job<jobs;job++) {
        CamWrite(jpeg,0x14,MAXULONG);CamWrite(jpeg,0x1c,0x330);
        for(ULONG i=0;i<s->ConfigCount;i++) {
            s->Expected[i]=plans[job].Registers[i].Value;CamWrite(jpeg,s->Offset[i],s->Expected[i]);
        }
        for(ULONG i=0;i<s->ConfigCount;i++) {
            s->Observed[i]=CamRead(jpeg,s->Offset[i]);if(s->Observed[i]!=s->Expected[i])s->ConfigMismatch++;
        }
        if(s->ConfigMismatch)return STATUS_IO_DEVICE_ERROR;
        s->Stage|=16;
        CamWrite(jpeg,0x34,(ULONG)s->SourceAddress+(job?QCAM_FRAME_BYTES*3+512:0));
        CamWrite(jpeg,0xbc,(ULONG)s->OutputAddress+job*256);CamWrite(jpeg,0x1c,1);
        status=CamWait(jpeg,0x10,1,1,100000);s->Irq[2]=CamRead(jpeg,0x10);
        if(!NT_SUCCESS(status))return status;
        if(CamRead(c->Base[CamNocNrt],0x10))return STATUS_DATA_ERROR;
    }
    s->Stage|=32;
    status=CamJpegDmaStop(c);if(!NT_SUCCESS(status))return status;
    if(s->NocWords[0])return STATUS_DATA_ERROR;
    KeFlushIoBuffers(c->FrameMdl[1],TRUE,TRUE);KeMemoryBarrier();
    ULONG blankBlocks=0,blockChanged=0;
    for(ULONG i=0;i<outputBytes;i+=8) {
        ULONGLONG value=*(volatile const ULONGLONG *)(destination+i);
        ULONG sourceOffset=pair?((i&256)?QCAM_FRAME_BYTES*3+256:0)+i:i/256*512+i%256;
        ULONGLONG expected=*(volatile const ULONGLONG *)((PUCHAR)c->Frame+sourceOffset);
        s->Compared+=8;
        if(value!=expected)for(ULONG byte=0;byte<8;byte++)
            if(((value>>(byte*8))&255)!=((expected>>(byte*8))&255))s->Mismatch++;
        for(ULONG byte=0;byte<8;byte++)if(((value>>(byte*8))&255)!=0xa5) {
            s->Changed[(s->OutputAddress+i)>>8&1]++;blockChanged++;
        }
        if((i&255)==248){if(!blockChanged)blankBlocks++;blockChanged=0;}
    }
    for(ULONG i=0;i<4096;i++)if(destination[-4096+(LONG)i]!=0xa5||destination[outputBytes+i]!=0xa5)s->GuardChanged++;
    if(s->Mismatch||s->Compared!=outputBytes||blankBlocks||s->GuardChanged)return STATUS_DATA_ERROR;
    s->Stage|=128;return STATUS_SUCCESS;
}

NTSTATUS CamJpegDmaControl(CAM *c,QCAM_JPEG_DMA_CONTROL_STATE *state) {
    if(!state||c->Powered||c->BusOn||c->DmaActive||c->RxActive||c->StreamFile||c->IspStreamFile||
       c->IspFdOwned||c->JpegPending||c->JpegOwned||c->CdmPending||c->ScmPending||c->TbuPending||
       c->CrmPending||c->FrameDomain||c->FrameMapped||c->FrameContextOwned||c->FrameRouteOwned||
       c->IspRoute.domain||c->Faulted)return STATUS_DEVICE_BUSY;
    if(!c->IspFdNativeDma||!c->Frame||!c->FrameTables||!c->FrameTablesNative||!c->FrameContiguous||
       c->FrameBuffer||c->FrameUncached||c->FrameLow||c->AndroidDma.Mask!=7||
       c->AndroidDma.Physical!=(ULONGLONG)MmGetPhysicalAddress(c->Frame).QuadPart||
       c->AndroidDma.Physical<=MAXULONG)return STATUS_DEVICE_NOT_READY;
    state->NativeIova=c->AndroidDma.Iova;state->Physical=c->AndroidDma.Physical;
    state->TablePhysical=c->FrameTableAddress.QuadPart;state->Stage=1;
    QCAM_JPEG_DMA_PACK_STATE *s=&c->JpegPack;
    RtlZeroMemory(s,sizeof(*s));s->Size=sizeof(*s);s->Abi=QCAM_ABI;
    s->SourceAddress=CAM_FRAME_MAP_IOVA+4096+QCAM_FRAME_BYTES;
    s->OutputAddress=CAM_FRAME_MAP_IOVA+4096;
    s->Width=s->Stride=256;s->Height=288;s->ImageBytes=CAM_JPEG_PACK_BYTES;
    CAM_JPEG_PACK_PLAN plan;
    if(!CamJpegPackPlan(&plan,s->SourceAddress,s->OutputAddress,s->ImageBytes))return STATUS_INVALID_PARAMETER;
    PUCHAR source=(PUCHAR)c->Frame+QCAM_FRAME_BYTES,destination=c->Frame;
    for(ULONG i=0;i<plan.SourceBytes;i++) {
        UCHAR value=(UCHAR)((i*37)^(i>>8)^(i>>16));source[i]=value==0xa5?0xa4:value;
    }
    RtlFillMemory(destination-4096,s->ImageBytes+8192,0xa5);
    KeFlushIoBuffers(c->FrameMdl[0],FALSE,TRUE);KeFlushIoBuffers(c->FrameMdl[1],FALSE,TRUE);
    c->ProbeLimit=c->PipelineLimit=0;
    NTSTATUS status=CamPowerOn(c);
    if(NT_SUCCESS(status))status=CamBusOn(c);
    QCAM_JPEG_DMA_STATE clocks={0};
    if(NT_SUCCESS(status))status=CamJpegClocksOn(c,&clocks);
    if(NT_SUCCESS(status))status=CamEnsureStaticQos(c);
    if(!NT_SUCCESS(status))return status;
    state->Stage|=2;s->Stage=3;
    if(!CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe]))return STATUS_DEVICE_BUSY;
    if(!CamFrameMapTablePolicy(c->FrameTables,c->FrameTableAddress.QuadPart,
       MmGetPhysicalAddress(c->FrameAllocation).QuadPart,QCAM_ARENA_BYTES,TRUE))return STATUS_DEVICE_CONFIGURATION_ERROR;
    c->FrameTablesNative=FALSE;
    PMDL tableMdl=IoAllocateMdl(c->FrameTables,CAM_FRAME_MAP_TABLE_BYTES,FALSE,FALSE,NULL);
    if(!tableMdl)return STATUS_INSUFFICIENT_RESOURCES;
    MmBuildMdlForNonPagedPool(tableMdl);KeFlushIoBuffers(tableMdl,FALSE,TRUE);IoFreeMdl(tableMdl);KeMemoryBarrier();
    const QCOM_SMMU_STREAM streams[]={{0x18a0,0}};QCOM_SMMU_REPLY reply;
    status=QcomSmmuCreate('FMAC',c->FrameTableAddress.QuadPart,1,streams,&reply);
    state->MapStatus=(ULONG)status;c->FrameDomain=reply.domain;c->FrameContextOwned=reply.domain!=0;
    if(!NT_SUCCESS(status))return status;
    if(!reply.domain||reply.count!=1||reply.bank>=16||reply.slots[0]>=128||reply.control!=reply.bank)return STATUS_DEVICE_PROTOCOL_ERROR;
    c->FrameMapped=c->FrameRouteOwned=TRUE;c->FrameMapBank=reply.bank;
    c->FrameAddress.QuadPart=s->OutputAddress;
    state->Bank=reply.bank;state->Slot=s->RouteSlot=reply.slots[0];state->Control=s->RouteControl=reply.control;
    state->Stage|=4;s->Stage|=4;
    PLATFORM_LOCK_GUARD guard={0};status=PlatformLockAcquire(&guard,TRUE);
    if(status!=STATUS_SUCCESS)return status;
    if(!CamSmmuExactRoute(c->Base[CamSmmu],0x18a0,reply.slots[0],reply.control))status=STATUS_DEVICE_BUSY;
    const ULONG contextOffsets[]={0,4,0x10,0x20,0x24,0x28,0x2c,0x30,0x34,0x38,0x3c,0x58};
    for(ULONG i=0;NT_SUCCESS(status)&&i<12;i++)state->Context[i]=CamRead(c->Base[CamSmmu],0x80000+reply.bank*4096+contextOffsets[i]);
    if(NT_SUCCESS(status))state->Context[12]=CamRead(c->Base[CamSmmu],0x1000+reply.bank*4);
    const ULONG offsets[]={0,256,CAM_JPEG_PACK_BYTES-512,CAM_JPEG_PACK_BYTES-256};
    for(ULONG i=0;NT_SUCCESS(status)&&i<4;i++) {
        c->TbuPending=TRUE;
        status=CamTbuTranslateExpected(c->Base[CamSfTbu],0x18a0,s->OutputAddress+offsets[i],
            state->Physical+offsets[i],0x409,s->Translation[i]);
        if(status!=STATUS_DEVICE_BUSY)c->TbuPending=FALSE;
    }
    for(ULONG i=0;NT_SUCCESS(status)&&i<2;i++) {
        ULONG offset=i?plan.SourceBytes-512+255:0;c->TbuPending=TRUE;
        status=CamTbuTranslateExpected(c->Base[CamSfTbu],0x18a0,s->SourceAddress+offset,
            MmGetPhysicalAddress(source+offset).QuadPart,0x408,state->SourceTranslation[i]);
        if(status!=STATUS_DEVICE_BUSY)c->TbuPending=FALSE;
    }
    NTSTATUS unlocked=PlatformLockRelease(&guard);if(NT_SUCCESS(status))status=unlocked;
    if(!NT_SUCCESS(status))return status;
    state->Stage|=8;s->Stage|=8;
    PUCHAR jpeg=c->Base[CamJpeg];
    if(CamRead(jpeg,0)!=0x40020000||CamRead(jpeg,4)!=3)return STATUS_REVISION_MISMATCH;
    s->CoreBefore=CamRead(jpeg,0x18);s->MaskBefore=CamRead(jpeg,0xc);s->Irq[0]=CamRead(jpeg,0x10);
    if(s->CoreBefore||CamRead(jpeg,0x1c)||CamRead(jpeg,0x34)||CamRead(jpeg,0xbc))return STATUS_DEVICE_BUSY;
    for(ULONG i=0;i<CAM_JPEG_PACK_REGS;i++) {
        s->Offset[i]=plan.Registers[i].Offset;s->Expected[i]=plan.Registers[i].Value;
        s->Before[i]=CamRead(jpeg,s->Offset[i]);s->ConfigCount++;
    }
    c->JpegOwned=TRUE;
    status=JpegNocBegin(c);if(!NT_SUCCESS(status))return status;
    c->JpegPending=TRUE;CamWrite(jpeg,0xc,0);CamWrite(jpeg,0x14,MAXULONG);CamWrite(jpeg,8,0x32083);
    status=CamWait(jpeg,0x10,0x400,0x400,100000);s->ResetStatus=(ULONG)status;s->Irq[1]=CamRead(jpeg,0x10);
    if(!NT_SUCCESS(status))return status;
    CamWrite(jpeg,0x14,MAXULONG);CamWrite(jpeg,0x1c,0x330);
    for(ULONG i=0;i<s->ConfigCount;i++)CamWrite(jpeg,s->Offset[i],s->Expected[i]);
    for(ULONG i=0;i<s->ConfigCount;i++) {
        s->Observed[i]=CamRead(jpeg,s->Offset[i]);if(s->Observed[i]!=s->Expected[i])s->ConfigMismatch++;
    }
    if(s->ConfigMismatch)return STATUS_IO_DEVICE_ERROR;
    s->Stage|=16;state->Stage|=16;
    CamWrite(jpeg,0x34,(ULONG)s->SourceAddress);CamWrite(jpeg,0xbc,(ULONG)s->OutputAddress);CamWrite(jpeg,0x1c,1);
    status=CamWait(jpeg,0x10,1,1,100000);s->Irq[2]=CamRead(jpeg,0x10);
    NTSTATUS jobStatus=status;
    const ULONG globalOffsets[]={0x48,0x50,0x54,0x58};
    for(ULONG i=0;i<4;i++)state->GlobalFault[i]=CamRead(c->Base[CamSmmu],globalOffsets[i]);
    CamDmaFaultBankRead(c->Base[CamSmmu],state->Bank,&state->OwnedFault,TRUE);
    for(ULONG i=0;i<83;i++) {
        state->FaultBanks[i]=CamRead(c->Base[CamSmmu],0x80000+i*4096+0x58);
        if(CamSmmuFault(state->FaultBanks[i]))state->FaultSids[i]=CamRead(c->Base[CamSmmu],0x1400+i*4);
    }
    state->NocAtCompletion[0]=CamRead(c->Base[CamNocNrt],0x10);
    if(state->NocAtCompletion[0])for(ULONG i=1;i<9;i++)state->NocAtCompletion[i]=CamRead(c->Base[CamNocNrt],0x1c+i*4);
    const ULONG writerOffsets[]={0x10,0x18,0x1c,0x34,0x44,0xbc,0xc4,0xc8};
    for(ULONG i=0;i<8;i++)state->WriterAtCompletion[i]=CamRead(jpeg,writerOffsets[i]);
    if(NT_SUCCESS(jobStatus)){s->Stage|=32;state->Stage|=32;}
    status=CamJpegDmaStop(c);if(!NT_SUCCESS(status))return status;
    KeFlushIoBuffers(c->FrameMdl[0],TRUE,TRUE);KeFlushIoBuffers(c->FrameMdl[1],TRUE,TRUE);KeMemoryBarrier();
    for(ULONG i=0;i<s->ImageBytes;i++) {
        ULONG at=i/256*512+i%256;
        UCHAR value=(UCHAR)((at*37)^(at>>8)^(at>>16));if(value==0xa5)value=0xa4;
        s->Compared++;if(destination[i]!=value||source[at]!=value)s->Mismatch++;
        if(destination[i]!=0xa5)s->Changed[(state->Physical+i)>>8&1]++;
    }
    for(ULONG i=0;i<4096;i++)if(destination[-4096+(LONG)i]!=0xa5||destination[s->ImageBytes+i]!=0xa5)s->GuardChanged++;
    if(!NT_SUCCESS(jobStatus))return jobStatus;
    if(s->NocWords[0]||s->Mismatch||s->Compared!=CAM_JPEG_PACK_BYTES||s->Changed[0]!=CAM_JPEG_PACK_BYTES/2||
       s->Changed[1]!=CAM_JPEG_PACK_BYTES/2||s->GuardChanged)return STATUS_DATA_ERROR;
    s->Stage|=128;state->Stage|=64;return STATUS_SUCCESS;
}
