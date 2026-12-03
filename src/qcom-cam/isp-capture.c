#include "cam.h"
#include "isp-fd-check.h"
#include "dma-ready.h"
#include "tbu-translate.h"
#include "smmu-route-check.h"
#include "isp-context-read.h"
#include "smmu-fault.h"
#include "isp-dma-fault.h"
#include "frame-map-table.h"
#include "isp-stop.h"
#include "isp-lut-read.h"
#include "isp-gamma-reference.h"
#include "isp-settle.h"
#include "isp-discard.h"
#include "isp-noc.h"
#include "isp-hybrid.h"
#include "isp-pair.h"
#include "isp-route-probe.h"
#include "../platform/lock.h"

static NTSTATUS FdAndroidBus(CAM *c) {
    if(!c->IspFdNativeDma)return STATUS_SUCCESS;
    if(!c->Powered||!c->BusOn||!c->CrmOwned||!c->StaticQosReady||c->DmaActive||c->RxActive||
       c->IspFdOwned||c->CdmPending||c->ScmPending||c->TbuPending||c->CrmPending)return STATUS_DEVICE_BUSY;
    if(!(CamRead(c->Base[CamCpas],0xf0)&1)||!CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe]))return STATUS_DEVICE_NOT_READY;
    NTSTATUS status=CamScmAndroidQos(c,FALSE);
    if(NT_SUCCESS(status)) {
        PUCHAR base=c->Base[CamTfe];ULONG value=CamRead(base,0x858)|0x1036u;
        status=CamSave(c,base,0x858,value);
        if(NT_SUCCESS(status)&&CamRead(base,0x858)!=value)status=STATUS_IO_DEVICE_ERROR;
    }
    return status;
}

static NTSTATUS FdContextRead(CAM *c,ULONG phase) {
    QCAM_ISP_FD_STATE *state=c->IspFd;
    if(!state||(state->Profile<38||state->Profile>47))return STATUS_SUCCESS;
    if(phase>=8)return STATUS_INVALID_PARAMETER;
    PLATFORM_LOCK_GUARD guard={0};NTSTATUS status=PlatformLockAcquire(&guard,TRUE);
    state->ContextSampleStatus[phase]=(ULONG)status;
    if(status!=STATUS_SUCCESS)return status;
    ULONG *sample=state->ContextSample[phase];
    sample[14]=CamRead(c->Base[CamNoc],0x10);
    if(c->IspAssist&&(phase==5||phase==6)&&(state->ContextSampleMask&1)&&c->IspRoute.domain) {
        PUCHAR mmu=c->Base[CamSmmu];ULONG bank=c->IspRoute.bank,context=0x80000+bank*4096;
        RtlCopyMemory(sample,state->ContextSample[0],14*sizeof(ULONG));
        const ULONG ids[]={0x1c00,0x1860,0x18a0};
        if(bank>=16||c->IspRoute.count!=3)status=STATUS_DEVICE_NOT_READY;
        else {
            for(ULONG i=0;i<3;i++)if(c->IspRoute.slots[i]>=128||
                CamRead(mmu,0x800+c->IspRoute.slots[i]*4)!=(0x80000000u|ids[i])||
                CamRead(mmu,0xc00+c->IspRoute.slots[i]*4)!=c->IspRoute.control)status=STATUS_DEVICE_BUSY;
            sample[4]=CamRead(mmu,context);sample[5]=CamRead(mmu,context+0x58);
            sample[10]=CamRead(mmu,context+0x58);sample[11]=CamRead(mmu,0x1000+bank*4);sample[12]=CamRead(mmu,0x48);sample[13]=CamRead(mmu,0x50);
            if(sample[4]!=state->ContextSample[0][4])status=STATUS_DEVICE_BUSY;
        }
    } else status=CamIspContextRead(c->Base[CamSmmu],sample);
    sample[15]=CamRead(c->Base[CamNoc],0x10);
    if(c->IspAssist&&NT_SUCCESS(status)&&(CamSmmuFault(sample[5]|sample[10])||sample[12]))status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)&&phase&&(state->ContextSampleMask&1)) {
        for(ULONG i=0;i<5;i++) {
            ULONG expected=state->ContextSample[0][i];
            if(c->IspFdNativeDma&&i==4) {
                if(expected!=0x0a5f00e7u)status=STATUS_DEVICE_BUSY;
                expected=0x0a5f0067u;
            }
            if(sample[i]!=expected)status=STATUS_DEVICE_BUSY;
        }
        if(sample[11]!=state->ContextSample[0][11])status=STATUS_DEVICE_BUSY;
    }
    NTSTATUS released=PlatformLockRelease(&guard);
    if(NT_SUCCESS(status))status=released;
    state->ContextSampleStatus[phase]=(ULONG)status;
    state->ContextSampleMask|=1u<<phase;
    return status;
}

static NTSTATUS FdLutRead(CAM *c) {
    QCAM_ISP_FD_STATE *s=c->IspFd;
    if(!s||!c->IspFdOwned||!c->Powered||!c->BusOn||c->DmaActive||c->RxActive||
       c->CdmPending||c->ScmPending||c->CrmPending||c->TbuPending||
       !CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe]))return STATUS_DEVICE_BUSY;
    PLATFORM_LOCK_GUARD guard={0};NTSTATUS status=PlatformLockAcquire(&guard,FALSE);
    if(status!=STATUS_SUCCESS)return status;
    PUCHAR t=c->Base[CamTfe];
    /* The bounded read restores these access registers before releasing
       this lock. Never put TFE DMI access in CamSave: CamPowerOff retires
       CRM performance votes before replaying that generic stack. */
    s->LutReadRestoreStatus=0;
    if(NT_SUCCESS(status)&&s->GammaLoaded) {
        CAM_ISP_GAMMA gamma;ULONG points[65];
        for(ULONG i=0;i<65;i++)points[i]=min(i*16,1023u);
        if(!(s->Profile>=42?CamIspGammaPianoReference(&gamma,s->GammaBank):s->Profile>=15?CamIspGammaNativeReference(&gamma,s->GammaBank):
             CamIspGammaBuild(&gamma,points,s->GammaBank)))status=STATUS_INVALID_PARAMETER;
        if(NT_SUCCESS(status))for(ULONG channel=0;channel<3;channel++) {
            ULONG count=0,mismatch=0;NTSTATUS restored;
            NTSTATUS read=CamIspLutRead(t,FALSE,channel+1,s->GammaBank,gamma.Table,
                s->GammaRead[channel],&count,&mismatch,&restored);
            s->GammaReadCount+=count;s->GammaReadMismatch+=mismatch;
            if(!NT_SUCCESS(restored)){s->LutReadRestoreStatus=(ULONG)restored;status=restored;break;}
            if(!NT_SUCCESS(read))status=read;
            if(read!=STATUS_SUCCESS&&read!=STATUS_DATA_ERROR)break;
        }
    }
    if((NT_SUCCESS(status)||status==STATUS_DATA_ERROR)&&s->GtmLoaded) {
        CAM_ISP_GTM gtm;ULONG expected[512];
        if(!CamIspGtmNativeReference(&gtm,s->GtmBank))status=STATUS_INVALID_PARAMETER;
        else {
            for(ULONG i=0;i<256;i++){expected[i*2]=(ULONG)gtm.Table[i];expected[i*2+1]=(ULONG)(gtm.Table[i]>>32);}
            NTSTATUS restored;
            NTSTATUS read=CamIspLutRead(t,TRUE,1,s->GtmBank,expected,s->GtmRead,
                &s->GtmReadCount,&s->GtmReadMismatch,&restored);
            if(!NT_SUCCESS(restored)){s->LutReadRestoreStatus=(ULONG)restored;status=restored;}
            else if(!NT_SUCCESS(read))status=read;
        }
    }
    if(s->LutReadRestoreStatus)c->Faulted=TRUE;
    s->LutReadStatus=(ULONG)status;
    NTSTATUS released=PlatformLockRelease(&guard);
    if(NT_SUCCESS(status))status=released;
    return status;
}

static VOID FdFailure(CAM *c,NTSTATUS status) {
    QCAM_ISP_FD_STATE *state=c->IspFd;
    if(!state)return;
    state->Status=(ULONG)status;
    for(ULONG i=0;i<state->Count;i++)if(state->Configured[i]!=state->Expected[i]) {
        c->Diag.Step=191;c->Diag.Region=state->Region[i];c->Diag.Offset=state->Offset[i];
        c->Diag.Expected=state->Expected[i];c->Diag.Observed=state->Configured[i];c->Diag.Mask=MAXULONG;
        c->Diag.Address=(state->Region[i]==CamCsid?0x0ad2d000ULL:0x0aca6000ULL)+state->Offset[i];
        c->Diag.Count=i;c->Diag.Status=status;RtlCopyMemory(c->Diag.Resource,"isp-fd",7);break;
    }
}

static NTSTATUS FdTranslate(CAM *c) {
    QCAM_ISP_FD_STATE *state=c->IspFd;
    PLATFORM_LOCK_GUARD guard={0};NTSTATUS status=PlatformLockAcquire(&guard,TRUE);
    if(status!=STATUS_SUCCESS)return status;
    PUCHAR base=c->Base[CamSmmu];ULONG slot=MAXULONG,control=0;
    for(ULONG i=0;i<128;i++)if(CamRead(base,0x800+i*4)==0x80001c00) {
        if(slot!=MAXULONG){status=STATUS_DEVICE_BUSY;goto done;}
        slot=i;control=CamRead(base,0xc00+i*4);
    }
    if(!CamSmmuExactRoute(base,0x1c00,slot,control)){status=STATUS_DEVICE_BUSY;goto done;}
    /* No SMMU route is altered. Verify both ends of both planes through
       the HF TBU before a writer can own the allocation. */
    for(ULONG frame=0;frame<=state->WarmupFrames;frame++) {
        CAM_ISP_NV12_OUTPUT layout;ULONG displacement;
        if(!CamIspFdFrameLayout(&layout,state,frame,&displacement)){status=STATUS_INVALID_PARAMETER;goto done;}
        ULONG luma=state->Stride*state->Height;
        const ULONG offsets[]={0,luma-256,luma,state->ImageBytes-256};
        for(ULONG i=0;i<4;i++) {
            ULONGLONG address=c->FrameAddress.QuadPart+displacement+offsets[i];
            ULONGLONG *translation=frame<state->WarmupFrames?state->WarmupTranslation[frame][i]:state->Translation[i];
            c->Diag.Step=192;c->Diag.Region=CamHfTbu;c->Diag.Address=(ULONG)address;c->Diag.Count=frame*4+i;
            c->TbuPending=TRUE;
            status=CamTbuTranslateExpected(c->Base[CamHfTbu],0x1c00,address,
                MmGetPhysicalAddress((PUCHAR)c->Frame+displacement+offsets[i]).QuadPart,0x409,translation);
            if(status!=STATUS_DEVICE_BUSY)c->TbuPending=FALSE;
            if(!NT_SUCCESS(status))goto done;
            if(!CamSmmuExactRoute(base,0x1c00,slot,control)){status=STATUS_DEVICE_BUSY;goto done;}
        }
    }
    state->Stage|=4;
done:
    c->Diag.Status=status;
    NTSTATUS released=PlatformLockRelease(&guard);return NT_SUCCESS(status)?released:status;
}

NTSTATUS CamIspFdConfigure(CAM *c,QCAM_ISP_FD_STATE *output) {
    if(!c->Powered||!c->BusOn||!c->Frame||c->IspFdOwned||c->DmaActive||c->RxActive||
       c->StreamFile||c->CdmPending||c->ScmPending||c->TbuPending)return STATUS_DEVICE_BUSY;
    if(!c->IspFd)c->IspFd=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*c->IspFd),'fIcQ');
    if(!c->IspFd)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG bufferOffset=c->IspFdAddressOffset;
    if(bufferOffset!=0&&bufferOffset!=128&&bufferOffset!=256&&
       !(c->IspFdLumaProfile==47&&!c->IspFdSettled&&(bufferOffset==QCAM_FRAME_BYTES*3+256||bufferOffset==QCAM_ISP_HYBRID_OFFSET)))return STATUS_INVALID_PARAMETER;
    ULONGLONG address=c->FrameAddress.QuadPart+bufferOffset;
    ULONG capacity=c->IspAssist?c->IspSlotBytes-4096:bufferOffset>256?QCAM_FRAME_BYTES:QCAM_FRAME_BYTES-bufferOffset;
    BOOLEAN built=c->IspFdNativeDma?
        CamIspFdBuildAndroidDma(c->IspFd,c->Info.Width,c->Info.Height,address,capacity):c->IspAssist?
        CamIspFdBuildAssist(c->IspFd,c->Info.Width,c->Info.Height,c->IspWidth,c->IspHeight,address,capacity):c->IspFdPrecisionChain?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,c->IspFdBds2?23:22):c->IspFdLumaProfile?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,c->IspFdLumaProfile):c->IspFdCbLuma?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,17):c->IspFdInverseLuma?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,18):(c->IspFdGtm&&c->IspFdGamma)?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,c->IspFdBds2?16:15):c->IspFdGtm?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,14):c->IspFdBds2?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,13):c->IspFdLumaBias?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,12):c->IspFdBlsBypass?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,10):c->IspFdWbBypass?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,11):c->IspFdCcBypass?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,9):c->IspFdGamma?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,8):c->IspFdCompand?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,7):c->IspFdCstBias?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,6):c->IspFdChroma?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,5):c->IspFdConstant?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,4):c->IspFdByte?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,3):c->IspFdExact?
        CamIspFdBuildMode(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,2):c->IspFdHalf?
        CamIspFdBuildProfile(c->IspFd,c->Info.Width,c->Info.Height,address,capacity,TRUE):
        CamIspFdBuild(c->IspFd,c->Info.Width,c->Info.Height,address,capacity);
    if(!built)
        return STATUS_INVALID_PARAMETER;
    if(c->IspFd->Profile>=42&&c->IspTuning.Size) {
        ULONG found=0;
        for(ULONG i=0;i<c->IspFd->Count;i++)if(c->IspFd->Region[i]==CamTfe) {
            ULONG offset=c->IspFd->Offset[i];
            if(offset==0xe068){c->IspFd->Expected[i]=c->IspTuning.Green;found++;}
            else if(offset==0xe06c){c->IspFd->Expected[i]=c->IspTuning.Blue;found++;}
            else if(offset==0xe070){c->IspFd->Expected[i]=c->IspTuning.Red;found++;}
        }
        if(found!=3)return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    c->IspFd->WarmupFrames=c->IspFdSettled?3u:0u;
    c->IspFd->DiscardFrames=c->IspFdDiscard?3u:0u;
    c->IspFd->DiscardStatus=c->IspFdDiscard?(ULONG)STATUS_PENDING:0;
    c->IspFd->MemoryCached=!c->FrameUncached;
    c->IspFd->LowPhysical=c->FrameLow;
    c->IspFd->BufferOffset=bufferOffset;
    c->IspFd->PhysicalAddress=MmGetPhysicalAddress((PUCHAR)c->Frame+bufferOffset).QuadPart;
    c->IspFd->CpuMemoryAttribute=(ULONG)(c->Trace.FrameCpuPar>>56);
    if(c->IspFdCommonBuffer) {
        if(!c->FrameBuffer||c->FrameMapped||c->FrameContextOwned)return STATUS_DEVICE_NOT_READY;
        /* Framework-owned PTEs/MAIR are not read or rewritten. Zero fields
           mean unmeasured, not a claim about the adapter's mapping attributes. */
        c->IspFd->MappingLeafFlags=c->IspFd->MappingMair=c->IspFd->DeviceMemoryAttribute=0;
    } else {
        if(!c->FrameMapped||!c->FrameTables||c->FrameMapBank>=16)return STATUS_DEVICE_NOT_READY;
        c->IspFd->MappingLeafFlags=(ULONG)((PULONGLONG)c->FrameTables)[1025]&0xfff;
        c->IspFd->MappingMair=CamRead(c->Base[CamSmmu],0x80038+c->FrameMapBank*4096);
        ULONG memoryIndex=(c->IspFd->MappingLeafFlags>>2)&7;
        if(memoryIndex>1)return STATUS_DEVICE_CONFIGURATION_ERROR;
        c->IspFd->DeviceMemoryAttribute=(c->IspFd->MappingMair>>(memoryIndex*8))&255;
        if(c->IspFdCoherent&&!(c->IspFdNativeDma?
           CamFrameMapNativeReady(c->IspFd->MappingLeafFlags,c->IspFd->MappingMair,c->IspFd->CpuMemoryAttribute):
           CamFrameMapCoherentReady(c->IspFd->MappingLeafFlags,c->IspFd->MappingMair,c->IspFd->CpuMemoryAttribute)))return STATUS_DEVICE_NOT_READY;
    }
    NTSTATUS status=CamIspPixelClocksOn(c);
    if(NT_SUCCESS(status))status=FdAndroidBus(c);
    if(!NT_SUCCESS(status)) {
        c->IspFd->Status=(ULONG)status;
        if(output)RtlCopyMemory(output,c->IspFd,sizeof(*output));
        return status;
    }
    status=CamIspFdApply(c->Base[CamCsid],c->Base[CamTfe],c->IspFd);
    c->IspFdOwned=(c->IspFd->Stage&2)!=0;
    if(NT_SUCCESS(status)&&!CamControlDmaReady(c))status=STATUS_DEVICE_NOT_READY;
    if(NT_SUCCESS(status))status=FdTranslate(c);
    if(NT_SUCCESS(status)&&c->IspFdGamma) {
        ULONG bank;
        status=CamIspFdGammaBank(c->IspFd,&bank)?CamCdmGammaLoad(c,bank):STATUS_NOT_SUPPORTED;
        if(NT_SUCCESS(status)&&!CamIspFdGammaConfigured(c->IspFd))status=STATUS_IO_DEVICE_ERROR;
    }
    if(NT_SUCCESS(status)&&c->IspFdGtm) {
        status=CamCdmGtmLoad(c,c->IspFd->GtmBank);
    }
    if(NT_SUCCESS(status)&&(c->IspFdGamma||c->IspFdGtm))status=FdLutRead(c);
    if(NT_SUCCESS(status)&&c->IspFd->Profile>=38)status=CamIspNocBegin(c->Base[CamNoc],c->IspFd);
    if(NT_SUCCESS(status))status=FdContextRead(c,0);
    if(NT_SUCCESS(status))CamFdRouteProbeRead(c->IspFd,c->Base[CamNoc],c->Base[CamHfTbu],c->Base[CamSfTbu],c->Base[CamTfe],0,c->IspFdOwned,c->Powered,c->BusOn);
    if(!NT_SUCCESS(status))FdFailure(c,status);
    if(output)RtlCopyMemory(output,c->IspFd,sizeof(*output));
    return status;
}

NTSTATUS CamIspFdRestore(CAM *c) {
    if(!c->IspFdOwned)return STATUS_SUCCESS;
    if(c->DmaActive||c->RxActive||c->CdmPending||c->ScmPending||c->TbuPending)return STATUS_DEVICE_BUSY;
    /* Retain ISP ownership and its clocks if immediate DMI restoration
       failed. Teardown cannot repair access state after dropping votes. */
    if(c->IspFd->LutReadRestoreStatus)return (NTSTATUS)c->IspFd->LutReadRestoreStatus;
    NTSTATUS status=CamIspNocFinish(c->Base[CamNoc],c->IspFd);
    if(!NT_SUCCESS(status)){c->Faulted=TRUE;return status;}
    status=CamIspFdRestoreRegisters(c->Base[CamCsid],c->Base[CamTfe],c->IspFd);
    if(NT_SUCCESS(status))c->IspFdOwned=FALSE;
    else c->Faulted=TRUE;
    return status;
}

NTSTATUS CamIspFdStart(CAM *c) {
    QCAM_ISP_FD_STATE *state=c->IspFd;
    if(!c->IspFdOwned||!state||(state->Stage&7)!=7||!c->ReceiverVerified||
       !CamIspPixelDmaReady(c)||!CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe]))return STATUS_DEVICE_NOT_READY;
    if((c->IspFdGamma&&(state->GammaReadCount!=192||state->GammaReadMismatch))||
       (c->IspFdGtm&&(state->GtmReadCount!=512||state->GtmReadMismatch))||
       ((c->IspFdGamma||c->IspFdGtm)&&(state->LutReadStatus||state->LutReadRestoreStatus)))return STATUS_DEVICE_NOT_READY;
    if(c->IspFdNativeDma) {
        if(!c->FrameContextOwned||!c->FrameDomain)return STATUS_DEVICE_NOT_READY;
        NTSTATUS status=QcomSmmuDomain('FMAC',c->FrameDomain,QCOM_SMMU_CONTROL,0);
        if(NT_SUCCESS(status))status=CamAndroidDmaSnapshot(c,1);
        if(!NT_SUCCESS(status))return status;
    }
    PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    /* Native source errors and FD composite completion are separate from
       RDI completion. Keep interrupts masked; bounded WaitFrame polls them. */
    CamWrite(s,0xd8,0);CamWrite(s,0xdc,MAXULONG);CamWrite(s,0x14,1);
    CamWrite(t,0x80,0);CamWrite(t,0x818,0);CamWrite(t,0x81c,0);
    CamWrite(t,0x84,MAXULONG);CamWrite(t,0x7c,1);
    CamWrite(t,0x820,MAXULONG);CamWrite(t,0x824,MAXULONG);CamWrite(t,0x830,1);
    /* TFE980 routes buffer-done through CSID, not its local bus-error IRQ.
       Keep top IRQs masked while polling the native FD composite bit3. */
    CamWrite(s,0xac,MAXULONG);CamWrite(s,0x14,1);CamWrite(s,0xa8,CAM_ISP_FD_DONE);
    CamWrite(t,0x808,0x7ffffff);
    CAM_ISP_NV12_OUTPUT layout;ULONG displacement;
    if(!CamIspFdFrameLayout(&layout,state,0,&displacement))return STATUS_INVALID_PARAMETER;
    if(c->IspFdNativeDma&&c->FrameTables&&c->FrameDomain) {
        CamWrite(t,0x140c,(480u<<16)|256u);CamWrite(t,0x1414,512u);CamWrite(t,0x1408,(512u*480u)>>8);
        CamWrite(t,0x150c,(240u<<16)|256u);CamWrite(t,0x1514,512u);CamWrite(t,0x1508,(512u*240u)>>8);
        layout.ImageAddress[0]=CamDmaImageAddress(c->FrameAddress.QuadPart);
        layout.ImageAddress[1]=CamDmaImageAddress(c->FrameAddress.QuadPart+512u*480u);
        for(ULONG p=0;p<QCAM_ARENA_BYTES/4096;p++)((PULONGLONG)c->FrameTables)[(p/512+2)*512+(p&511)]=0;
        PMDL tm=IoAllocateMdl(c->FrameTables,CAM_FRAME_MAP_TABLE_BYTES,FALSE,FALSE,NULL);
        if(!tm)return STATUS_INSUFFICIENT_RESOURCES;
        MmBuildMdlForNonPagedPool(tm);KeFlushIoBuffers(tm,FALSE,TRUE);IoFreeMdl(tm);KeMemoryBarrier();
        NTSTATUS synced=QcomSmmuDomain('FMAC',c->FrameDomain,QCOM_SMMU_SYNC,0);
        if(!NT_SUCCESS(synced))return synced;
    }
    c->DmaActive=TRUE;state->Stage|=8;
    state->StartSof=CamRead64(s,0x6a8);state->StartEof=CamRead64(s,0x6b8);
    state->DrainStatus=state->RestoreStatus=state->StopStatus=state->ResetStatus=(ULONG)STATUS_PENDING;
    NTSTATUS armed=CamIspFdWritersArm(t,&layout,state->Profile,state->WriterEnable);
    if(!NT_SUCCESS(armed))return armed;
    armed=CamHybridConfigure(c);if(!NT_SUCCESS(armed))return armed;
    NTSTATUS contextStatus=FdContextRead(c,1);
    if(!NT_SUCCESS(contextStatus))return contextStatus;
    CamFdRouteProbeRead(state,c->Base[CamNoc],c->Base[CamHfTbu],c->Base[CamSfTbu],t,1,c->IspFdOwned,c->Powered,c->BusOn);
    if(state->NocLoggerOwned) {
        state->NocAfterArmValid=CamRead(c->Base[CamNoc],0x10);
        if(state->NocAfterArmValid&&!(c->IspAssist&&CamIspNocSparseFault(c->Base[CamNoc]))) {
            state->NocStatus=(ULONG)STATUS_DATA_ERROR;return STATUS_DATA_ERROR;
        }
    }
    CamWrite(s,0x600,CamRead(s,0x600)|0x80000000u);CamWrite(s,0x28,0x11);
    CamWrite(s,0x604,state->DiscardFrames?0u:1u);CamCsidCommit(s,1);c->RxActive=TRUE;
    c->Info.Stage=8;NTSTATUS status=CamSensorStream(c,TRUE);
    if(NT_SUCCESS(status))c->Info.Stage=9;
    return status;
}

static VOID FdSnapshot(CAM *c) {
    QCAM_ISP_FD_STATE *state=c->IspFd;PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    if(c->IspFdNativeDma&&(state->Stage&8)&&!(c->AndroidDma.Mask&4))CamAndroidDmaSnapshot(c,2);
    /* Original Apollo980 PDPC/ABF/LSC/FCG module emitters provide these
       read-only control/context addresses. No access to their DMI ports. */
    static const ULONG nativeModules[]={0xd458,0xd45c,0xd460,0xd858,0xd85c,0xd860,
        0xdc58,0xdc5c,0xdc60,0xde58,0xde5c,0xde60,0xd5f4,0xd9f4,0xddf4,0xdff4};
    for(ULONG i=0;i<RTL_NUMBER_OF(nativeModules);i++)state->NativeModuleControls[i]=CamRead(t,nativeModules[i]);
    state->BusIrq=CamRead(s,0xa4);state->BusErrorIrq=CamRead(t,0x828);
    state->IppIrq=CamRead(s,0xd4);state->TopIrq=CamRead(t,0x88);
    state->RxIrq=CamRead(s,0xb4);state->YAddress=CamRead(t,0x1490);state->CAddress=CamRead(t,0x1590);
    state->Overflow=CamRead(t,0x868);state->SizeViolation=CamRead(t,0x870);
    state->PixelViolation=CamRead(t,0x90);state->BayerViolation=CamRead(t,0xc024);
    state->Sof=CamRead64(s,0x6a8);state->Eof=CamRead64(s,0x6b8);
    state->PreviousSof=CamRead64(s,0x6b0);state->PreviousEof=CamRead64(s,0x6c0);
    const ULONG registers[]={0x600,0x604,0x638,0x648,0x64c,0x650,0x654,0x690,0x694,0x69c,0x6a0,0x714};
    for(ULONG i=0;i<12;i++)state->Snapshot[i]=CamRead(s,registers[i]);
    for(ULONG i=0;i<17;i++)state->Snapshot[12+i]=CamRead(t,0x190+i*4);
    state->Snapshot[29]=CamRead(t,0xa0);state->Snapshot[30]=CamRead(t,0x1480);state->Snapshot[31]=CamRead(t,0x1580);
    state->WmConstraints[0]=CamRead(t,0x1484);state->WmConstraints[1]=CamRead(t,0x1584);
    for(ULONG i=0;i<4;i++)state->Idle[i]=CamRead(t,0x1d4+i*4);
    for(ULONG plane=0;plane<2;plane++)for(ULONG i=0;i<4;i++)
        state->WriterAddressStatus[plane][i]=CamRead(t,0x1490+plane*0x100+i*4);
    if(c->FrameMapped&&c->FrameMapBank<16) {
        PUCHAR mmu=c->Base[CamSmmu];ULONG context=0x80000+c->FrameMapBank*4096;
        const ULONG offsets[]={0x58,0x60,0x64,0x68,0x6c};
        for(ULONG i=0;i<5;i++)state->SmmuFault[i]=CamRead(mmu,context+offsets[i]);
        state->SmmuFault[5]=CamRead(mmu,0xc00+c->Trace.SmmuState[3]*4);
        state->SmmuFault[6]=CamRead(mmu,0x800+c->Trace.SmmuState[3]*4);
        state->SmmuFault[7]=c->FrameMapBank;
    }
}

VOID CamIspFdFaultSnapshot(CAM *c) {
    if(!c->IspFdOwned||!c->DmaActive||!c->IspFd)return;
    FdSnapshot(c);
    QCAM_ISP_FD_STATE *state=c->IspFd;
    /* Read the retained configuration while the fault is still latched.
       These addresses exclude DMA enqueue and DMI data ports. */
    for(ULONG i=0;i<state->Count;i++)
        state->AtFrame[i]=CamRead(CamIspFdBase(c->Base[CamCsid],c->Base[CamTfe],state->Region[i]),state->Offset[i]);
}

static VOID FdPollNoc(CAM *c,ULONG location) {
    QCAM_ISP_FD_STATE *state=c->IspFd;
    if(!state->NocLoggerOwned||state->NocFirstFaultLocation)return;
    if(CamRead(c->Base[CamNoc],0x10)||
       (c->IspFdNativeDma&&c->FrameMapBank<16&&CamSmmuFault(CamRead(c->Base[CamSmmu],0x80000+c->FrameMapBank*4096+0x58)))) {
        if(c->IspFdNativeDma&&c->FrameMapped&&c->FrameContextOwned&&c->FrameDomain&&c->IspFdOwned&&c->DmaActive&&c->Powered&&c->BusOn)
            CamDmaFaultRead(c->Base[CamSmmu],c->Base[CamNoc],&c->AndroidDmaFault,c->FrameMapBank,c->Trace.SmmuState[3],state->NocPollCount,location,state->DiscardSofCount);
        state->NocFirstFaultPoll=state->NocPollCount;
        state->NocFirstFaultLocation=location;
        state->NocFirstFaultDiscard=state->DiscardSofCount;
        CamFdRouteProbeRead(state,c->Base[CamNoc],c->Base[CamHfTbu],c->Base[CamSfTbu],c->Base[CamTfe],2,c->IspFdOwned,c->Powered,c->BusOn);
    }
}

static VOID FdMinimalSnapshot(CAM *c) {
    QCAM_ISP_FD_STATE *state=c->IspFd;PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    state->BusIrq=CamRead(s,0xa4);state->IppIrq=CamRead(s,0xd4);state->RxIrq=CamRead(s,0xb4);
    state->TopIrq=CamRead(t,0x88);state->Overflow=CamRead(t,0x868);state->SizeViolation=CamRead(t,0x870);
    state->PixelViolation=CamRead(t,0x90);state->YAddress=CamRead(t,0x1490);state->CAddress=CamRead(t,0x1590);
    state->Sof=CamRead64(s,0x6a8);state->Eof=CamRead64(s,0x6b8);
    state->PreviousSof=CamRead64(s,0x6b0);state->PreviousEof=CamRead64(s,0x6c0);
}

static BOOLEAN FdAssistRegisters(CAM *c) {
    QCAM_ISP_FD_STATE *s=c->IspFd;PUCHAR csid=c->Base[CamCsid],tfe=c->Base[CamTfe];
    s->AtFrameCount=s->AtFrameMismatch=0;
    for(ULONG i=0;i<s->Count;i++) {
        ULONG offset=s->Offset[i];
        BOOLEAN selected=s->Region[i]==CamCsid?(offset==0x600||offset==0x638):
            offset==0x140c||offset==0x150c||offset==0x1414||offset==0x1514||offset==0x1418||offset==0x1518||offset==0x1470||offset==0x1570;
        if(!selected)continue;
        ULONG expected=s->Expected[i];if(s->Region[i]==CamCsid&&offset==0x600)expected|=0x80000000u;
        s->AtFrame[i]=CamRead(s->Region[i]==CamCsid?csid:tfe,offset);
        s->AtFrameCount++;if(s->AtFrame[i]!=expected)s->AtFrameMismatch++;
    }
    for(ULONG n=0;n<2;n++){s->AtFrameCount++;if(CamRead(tfe,0x1400+n*0x100)!=1)s->AtFrameMismatch++;}
    return s->AtFrameCount==12&&!s->AtFrameMismatch;
}

BOOLEAN CamIspFdPoll(CAM *c,NTSTATUS *status) {
    QCAM_ISP_FD_STATE *state=c->IspFd;
    if(!state||!c->DmaActive){*status=STATUS_DEVICE_NOT_READY;return TRUE;}
    CamFdRouteProbePoll(state,c->Base[CamNoc],c->Base[CamHfTbu],c->Base[CamSfTbu],c->Base[CamTfe],c->IspFdOwned,c->Powered,c->BusOn,c->DmaActive);
    if(state->NocLoggerOwned) {
        state->NocPollCount++;FdPollNoc(c,1);
        FdMinimalSnapshot(c);FdPollNoc(c,2);
    } else FdSnapshot(c);
    if((state->IppIrq&CAM_ISP_IPP_FATAL)||(state->RxIrq&0x25fff000u)||
       (state->TopIrq&0xf000004)||state->Overflow||state->SizeViolation) {
        c->Diag.Step=193;c->Diag.Region=state->IppIrq&CAM_ISP_IPP_FATAL?CamCsid:CamTfe;
        c->Diag.Offset=c->Diag.Region==CamCsid?0xd4:state->SizeViolation?0x870:state->Overflow?0x868:0x90;
        c->Diag.Observed=CamRead(c->Base[c->Diag.Region],c->Diag.Offset);c->Diag.Expected=0;c->Diag.Mask=MAXULONG;
        c->Diag.Address=(c->Diag.Region==CamCsid?0x0ad2d000u:0x0aca6000u)+c->Diag.Offset;
        c->Diag.Count=state->PixelViolation;RtlCopyMemory(c->Diag.Resource,"isp-fd",7);
        *status=STATUS_DATA_ERROR;state->Status=(ULONG)*status;return TRUE;
    }
    if(state->DiscardFrames&&state->DiscardSofCount<state->DiscardFrames) {
        if(!c->IspFdOwned||!c->RxActive||c->CdmPending||c->ScmPending||c->TbuPending||c->CrmPending) {
            *status=STATUS_DEVICE_NOT_READY;state->Status=(ULONG)*status;return TRUE;
        }
        ULONG previousDiscard=state->DiscardSofCount;
        NTSTATUS discarded=CamIspFdDiscardPoll(c->Base[CamCsid],c->Base[CamTfe],state,KeQueryInterruptTime());
        state->DiscardStatus=(ULONG)discarded;
        if(state->DiscardSofCount>previousDiscard&&state->DiscardSofCount<=3) {
            NTSTATUS contextStatus=FdContextRead(c,1+state->DiscardSofCount);
            if(!NT_SUCCESS(contextStatus)){*status=contextStatus;state->Status=(ULONG)*status;return TRUE;}
        }
        if(state->NocLoggerOwned&&state->DiscardSofCount&&state->DiscardSofCount<=3) {
            ULONG valid=CamRead(c->Base[CamNoc],0x10);
            state->NocInputSofValid[state->DiscardSofCount-1]=valid;
            if(valid&&!(c->IspAssist&&state->DiscardSofCount==state->DiscardFrames&&
               discarded==STATUS_SUCCESS&&CamIspNocSparseFault(c->Base[CamNoc]))) {
                state->NocStatus=(ULONG)STATUS_DATA_ERROR;*status=STATUS_DATA_ERROR;state->Status=(ULONG)*status;return TRUE;
            }
        }
        if(!NT_SUCCESS(discarded)){*status=discarded;state->Status=(ULONG)*status;return TRUE;}
        if(discarded==STATUS_SUCCESS) {
            CamHybridResume(c);
            state->StartSof=CamRead64(c->Base[CamCsid],0x6a8);
            state->StartEof=CamRead64(c->Base[CamCsid],0x6b8);
        }
        return FALSE;
    }
    CAM_ISP_NV12_OUTPUT layout;ULONG displacement;
    if(!CamIspFdFrameLayout(&layout,state,state->CompletedFrames,&displacement)) {
        *status=STATUS_INVALID_PARAMETER;return TRUE;
    }
    ULONGLONG sof=CamIspFdFrameSof(state->Sof,state->PreviousSof,state->Eof,state->StartSof,state->StartEof);
    if(!CamIspFdFrameReady(state->BusIrq,state->IppIrq,sof,state->Eof,state->StartEof,state->YAddress,state->CAddress,&layout))return FALSE;
    NTSTATUS hybrid=STATUS_SUCCESS;
    if(!CamHybridReady(c,sof,state->Eof,&hybrid))return FALSE;
    if(!NT_SUCCESS(hybrid)){*status=hybrid;state->Status=(ULONG)hybrid;return TRUE;}
    if(c->IspAssist) {
        if(c->IspAssistQueued){*status=STATUS_DEVICE_BUSY;return TRUE;}
        CAM_ISP_NV12_OUTPUT next;ULONG offset=state->BufferOffset?0:c->IspSlotBytes;
        if(!CamIspNv12AssistOutput(&next,c->IspWidth,c->IspHeight,c->FrameAddress.QuadPart+offset,c->IspSlotBytes-4096)){
            *status=STATUS_INVALID_PARAMETER;return TRUE;
        }
        CamWrite(c->Base[CamCsid],0xac,CAM_ISP_FD_DONE);CamWrite(c->Base[CamCsid],0x14,1);
        if(CamRead(c->Base[CamCsid],0xa4)&CAM_ISP_FD_DONE){*status=STATUS_IO_DEVICE_ERROR;return TRUE;}
        CamWrite(c->Base[CamTfe],0x1404,next.ImageAddress[0]);CamWrite(c->Base[CamTfe],0x1504,next.ImageAddress[1]);
        CamCsidCommit(c->Base[CamCsid],1);c->IspAssistQueued=TRUE;
    }
    state->FrameSof=sof;state->FrameEof=state->Eof;
    state->Stage|=16;
    NTSTATUS contextStatus=FdContextRead(c,5);
    if(!NT_SUCCESS(contextStatus)){*status=contextStatus;state->Status=(ULONG)*status;return TRUE;}
    if(!(c->IspAssist?FdAssistRegisters(c):CamIspFdFrameRegisters(c->Base[CamCsid],c->Base[CamTfe],state))||state->AtFrameMismatch) {
        *status=STATUS_DATA_ERROR;state->Status=(ULONG)*status;return TRUE;
    }
    contextStatus=FdContextRead(c,6);
    if(!NT_SUCCESS(contextStatus)){*status=contextStatus;state->Status=(ULONG)*status;return TRUE;}
    if(state->CompletedFrames<state->WarmupFrames) {
        /* Requeue only after fresh paired completion/EOF and exact live
           controls. No CPU access to any active or discarded pixel buffer. */
        if(!c->IspFdOwned||!c->RxActive||c->CdmPending||c->ScmPending||c->TbuPending||c->CrmPending) {
            *status=STATUS_DEVICE_NOT_READY;state->Status=(ULONG)*status;return TRUE;
        }
        NTSTATUS queued=CamIspFdRequeueWarmup(c->Base[CamCsid],c->Base[CamTfe],state);
        if(!NT_SUCCESS(queued)) {
            *status=queued;state->Status=(ULONG)*status;return TRUE;
        }
        return FALSE;
    }
    state->CompletedFrames++;
    if(c->IspAssist) {
        if(!CamIspNocSparseFault(c->Base[CamNoc])){*status=STATUS_DATA_ERROR;return TRUE;}
        *status=STATUS_SUCCESS;return TRUE;
    }
    if(state->NocLoggerOwned) {
        state->NocAtFrameValid=CamRead(c->Base[CamNoc],0x10);
        if(state->NocAtFrameValid){state->NocStatus=(ULONG)STATUS_DATA_ERROR;*status=STATUS_DATA_ERROR;state->Status=(ULONG)*status;return TRUE;}
    }
    /* Bounded raw observations before sensor/bus shutdown. Only the
       explicitly uncached diagnostic allocation has this visibility claim;
       the production path gains no CPU pixel processing or cache operation. */
    if(c->FrameUncached) {
        KeMemoryBarrier();
        for(ULONG plane=0;plane<2;plane++)for(ULONG block=0;block<2;block++) {
            volatile ULONG *sample=(volatile ULONG *)((PUCHAR)c->Frame+state->BufferOffset+
                (plane?state->Stride*state->Height:0)+block*256);
            for(ULONG i=0;i<8;i++){state->AtFrameSamples[plane][block][i]=sample[i];state->AtFrameSampleCount++;}
        }
    }
    *status=STATUS_SUCCESS;return TRUE;
}

static NTSTATUS FdTranslateStopped(CAM *c) {
    QCAM_ISP_ANDROID_DMA_POST_STATE *post=&c->AndroidDmaPost;
    QCAM_ISP_FD_STATE *state=c->IspFd;
    if(!c->IspFdNativeDma||!state||!(state->Stage&8)||!c->FrameMapped||!c->FrameContextOwned||
       !c->FrameDomain||c->FrameMapBank>=16||c->Trace.SmmuState[3]>=128||!c->Powered||!c->BusOn||c->CdmPending||c->ScmPending||
       c->TbuPending||!CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe])||
       CamRead64(c->Base[CamHfTbu],0xc10)||CamRead64(c->Base[CamHfTbu],0xc20)||
       CamRead64(c->Base[CamSfTbu],0xc10)||CamRead64(c->Base[CamSfTbu],0xc20)) {
        post->Status=(ULONG)STATUS_DEVICE_NOT_READY;return STATUS_DEVICE_NOT_READY;
    }
    PLATFORM_LOCK_GUARD guard={0};NTSTATUS status=PlatformLockAcquire(&guard,TRUE);
    post->Status=(ULONG)status;if(status!=STATUS_SUCCESS)return status;
    PUCHAR mmu=c->Base[CamSmmu],noc=c->Base[CamNoc];
    ULONG slot=c->Trace.SmmuState[3],control=c->FrameMapBank|0x300u,context=0x80000+c->FrameMapBank*4096;
    post->RouteSlot=slot;post->RouteControl=CamRead(mmu,0xc00+slot*4);
    const ULONG faultOffsets[]={0x58,0x60,0x64,0x68,0x6c};
    for(ULONG i=0;i<5;i++)post->FaultBefore[i]=CamRead(mmu,context+faultOffsets[i]);
    post->NocBefore[0]=CamRead(noc,0x10);
    for(ULONG i=1;i<9;i++)post->NocBefore[i]=CamRead(noc,0x1c+i*4);
    if(!CamSmmuExactRoute(mmu,0x1c00,slot,control))status=STATUS_DEVICE_BUSY;
    else if(!state->Stride||state->Height>MAXULONG/state->Stride||
            state->ImageBytes>QCAM_ISP_FD_BYTES||state->BufferOffset>QCAM_FRAME_BYTES-state->ImageBytes)
        status=STATUS_INVALID_PARAMETER;
    else {
        ULONG luma=state->Stride*state->Height;
        if(luma<512||luma>state->ImageBytes||state->ImageBytes-luma<512)status=STATUS_INVALID_PARAMETER;
        else {
            const ULONG offsets[]={0,256,luma-512,luma-256,luma,luma+256,state->ImageBytes-512,state->ImageBytes-256};
            for(ULONG i=0;i<8;i++) {
                post->Iova[i]=c->FrameAddress.QuadPart+state->BufferOffset+offsets[i];
                post->Physical[i]=MmGetPhysicalAddress((PUCHAR)c->Frame+state->BufferOffset+offsets[i]).QuadPart;
                c->TbuPending=TRUE;
                status=CamTbuTranslateExpected(c->Base[CamHfTbu],0x1c00,post->Iova[i],post->Physical[i],0x409,post->Translation[i]);
                if(status!=STATUS_DEVICE_BUSY)c->TbuPending=FALSE;
                post->SampleStatus[i]=(ULONG)status;post->Mask|=1u<<i;
                if(!NT_SUCCESS(status))break;
                if(!CamSmmuExactRoute(mmu,0x1c00,slot,control)){status=STATUS_DEVICE_BUSY;break;}
            }
        }
    }
    for(ULONG i=0;i<5;i++)post->FaultAfter[i]=CamRead(mmu,context+faultOffsets[i]);
    post->NocAfter[0]=CamRead(noc,0x10);
    for(ULONG i=1;i<9;i++)post->NocAfter[i]=CamRead(noc,0x1c+i*4);
    NTSTATUS released=PlatformLockRelease(&guard);if(NT_SUCCESS(status))status=released;
    post->Status=(ULONG)status;return status;
}

static NTSTATUS FdStop(CAM *c) {
    QCAM_ISP_FD_STATE *state=c->IspFd;
    if(!state||!c->IspFdOwned)return STATUS_DEVICE_NOT_READY;
    PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    if(!(state->Stage&16))FdSnapshot(c);
    CamWrite(s,0xa8,0);
    BOOLEAN retainSensor=c->IspStreamFile&&state->Profile==47&&c->Configured&&c->IspRoute.domain;
    NTSTATUS sensor=CamSensorStream(c,FALSE),reset=NT_SUCCESS(sensor)&&retainSensor?STATUS_SUCCESS:CamReset(c,FALSE);
    if(!NT_SUCCESS(sensor))retainSensor=FALSE;
    if(!NT_SUCCESS(sensor)&&!NT_SUCCESS(reset))return sensor;
    CamDelay(1000);CamWrite(s,0x604,0);CamWrite(s,0x600,CamRead(s,0x600)&~0x80000000u);
    NTSTATUS rawDisabled=CamHybridDisable(c);
    if(!NT_SUCCESS(rawDisabled)){c->Faulted=TRUE;return rawDisabled;}
    CamWrite(t,0x1400,0);CamWrite(t,0x1500,0);
    NTSTATUS status=CamWait(t,0x1400,1,0,50000);
    if(NT_SUCCESS(status))status=CamWait(t,0x1500,1,0,50000);
    if(!NT_SUCCESS(status)){c->Faulted=TRUE;return status;}
    CamWrite(CamPhyBase(c),0x1014,0);c->PhyOn=FALSE;
    status=CamIspFdHalt(s,t,&state->ResetStatus);
    if(!NT_SUCCESS(status)){c->Faulted=TRUE;return status;}
    NTSTATUS contextStatus=FdContextRead(c,7);
    if(state->NocLoggerOwned){FdSnapshot(c);FdPollNoc(c,3);}
    if(c->IspFdNativeDma&&(state->Stage&8)&&!c->AndroidDmaPost.Mask) {
        NTSTATUS translated=FdTranslateStopped(c);
        if(c->TbuPending)return STATUS_DEVICE_BUSY;
        if(NT_SUCCESS(contextStatus))contextStatus=translated;
    }
    status=CamIspNocFinish(c->Base[CamNoc],state);
    if(!NT_SUCCESS(status)){c->Faulted=TRUE;return status;}
    CamFdRouteProbeRead(state,c->Base[CamNoc],c->Base[CamHfTbu],c->Base[CamSfTbu],t,3,c->IspFdOwned,c->Powered,c->BusOn);
    status=CamBusOff(c);if(!NT_SUCCESS(status))return status;
    state->DrainStatus=(ULONG)CamDmaDrain(c->Base[CamCpas],s,t,c->Base[CamHfTbu],c->Base[CamSfTbu],50000);
    if(!NT_SUCCESS((NTSTATUS)state->DrainStatus)){c->Faulted=TRUE;return (NTSTATUS)state->DrainStatus;}
    state->Stage|=64;
    status=CamHybridRestore(c);if(!NT_SUCCESS(status)){c->Faulted=TRUE;return status;}
    KeFlushIoBuffers(c->FrameGuardMdl,TRUE,TRUE);
    for(ULONG i=0;i<RTL_NUMBER_OF(c->FrameMdl);i++)KeFlushIoBuffers(c->FrameMdl[i],TRUE,TRUE);
    KeMemoryBarrier();
    state->GuardChanged=state->ImageChanged=0;
    for(ULONG i=0;i<4096;i++)if(((PUCHAR)c->FrameAllocation)[i]!=0xa5)state->GuardChanged++;
    CAM_ISP_NV12_COVERAGE coverage;
    if(!CamIspNv12CoverageWidth(&coverage,(PUCHAR)c->Frame+state->BufferOffset,state->ImageBytes,state->Stride,state->Width,state->Height))return STATUS_INVALID_PARAMETER;
    state->ImageChanged=coverage.Changed[0]+coverage.Changed[1];
    state->GuardChanged+=coverage.PaddingChanged;
    RtlCopyMemory(state->SignalMinimum,coverage.WrittenMinimum,sizeof(coverage.WrittenMinimum));
    RtlCopyMemory(state->SignalMaximum,coverage.WrittenMaximum,sizeof(coverage.WrittenMaximum));
    RtlCopyMemory(state->PlaneChanged,coverage.Changed,sizeof(coverage.Changed));
    RtlCopyMemory(state->FirstChangedRow,coverage.FirstRow,sizeof(coverage.FirstRow));
    RtlCopyMemory(state->LastChangedRow,coverage.LastRow,sizeof(coverage.LastRow));
    RtlCopyMemory(state->ChangedBands,coverage.Bands,sizeof(coverage.Bands));
    RtlCopyMemory(state->ChangedBlockParity,coverage.BlockParity,sizeof(coverage.BlockParity));
    ULONG guardStart=c->IspStreamFile&&state->BufferOffset>4096?state->BufferOffset-4096:0;
    for(ULONG i=guardStart;i<state->BufferOffset;i++)
        if(((PUCHAR)c->Frame)[i]!=0xa5)state->GuardChanged++;
    for(ULONG i=0;i<4096;i++)if(((PUCHAR)c->Frame)[state->BufferOffset+state->ImageBytes+i]!=0xa5)state->GuardChanged++;
    if(c->IspAssist)for(ULONG slot=0;slot<3;slot++) {
        ULONG offset=slot*c->IspSlotBytes;
        if(offset==state->BufferOffset)continue;
        for(ULONG i=0;i<4096;i++) {
            if(((PUCHAR)c->Frame+offset-4096)[i]!=0xa5)state->GuardChanged++;
            if(((PUCHAR)c->Frame)[offset+state->ImageBytes+i]!=0xa5)state->GuardChanged++;
        }
    }
    for(ULONG frame=0;frame<state->WarmupFrames;frame++) {
        CAM_ISP_NV12_OUTPUT layout;ULONG displacement;
        if(!CamIspFdFrameLayout(&layout,state,frame,&displacement))return STATUS_INVALID_PARAMETER;
        for(ULONG i=0;i<4096;i++) {
            if(((PUCHAR)c->Frame)[displacement-4096+i]!=0xa5)state->GuardChanged++;
            if(((PUCHAR)c->Frame)[displacement+state->ImageBytes+i]!=0xa5)state->GuardChanged++;
        }
    }
    c->DmaActive=FALSE;c->RxActive=FALSE;c->Configured=retainSensor;
    status=CamIspFdRestore(c);
    if(NT_SUCCESS(status)&&!NT_SUCCESS(contextStatus))status=contextStatus;
    if(NT_SUCCESS(status))for(ULONG i=0;i<8;i++)if(state->ContextSampleMask&(1u<<i)) {
        if(state->ContextSampleStatus[i]){status=(NTSTATUS)state->ContextSampleStatus[i];break;}
        if(CamSmmuFault(state->ContextSample[i][5]|state->ContextSample[i][10])||state->ContextSample[i][12]){status=STATUS_DATA_ERROR;break;}
    }
    if(NT_SUCCESS(status)&&state->NocStatus)status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)&&state->GuardChanged)status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)&&(state->Stage&16)&&!state->ImageChanged)status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)&&(state->Stage&16)&&state->CompletedFrames!=state->WarmupFrames+1)status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)&&(state->Stage&16)&&state->DiscardFrames&&
       (state->DiscardSofCount!=state->DiscardFrames||state->DiscardStatus))status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)&&(state->Stage&16)&&!CamIspNv12CoverageValid(&coverage))status=STATUS_DATA_ERROR;
    if(NT_SUCCESS(status)&&(state->Stage&16)) {
        if(state->Profile==43) {
            if(!CamIspNv12PaddedCoverageValid(&coverage,state->Width,state->Height,state->Stride))status=STATUS_DATA_ERROR;
        } else for(ULONG plane=0;plane<2;plane++)
            if(!state->ChangedBlockParity[plane][0]||!state->ChangedBlockParity[plane][1])status=STATUS_DATA_ERROR;
    }
    if(NT_SUCCESS(status)&&(state->Stage&16)&&!CamIspFdSignalValid(state->Profile,state->SignalMinimum[0],state->SignalMaximum[0]))status=STATUS_DATA_ERROR;
    state->Status=state->StopStatus=(ULONG)status;
    if(c->IspAssist&&status==STATUS_DATA_ERROR&&!c->Faulted&&state->Stage==0x6f&&
       !state->GuardChanged&&!state->DrainStatus&&!state->RestoreStatus&&!state->NocRestoreStatus&&
       !state->NocLoggerOwned&&state->NocAfterCount==9&&state->NocAfter[0]==1&&
       state->NocAfter[1]==0x114&&state->NocAfter[3]==0x11) {
        BOOLEAN known=TRUE;
        for(ULONG i=2;i<9;i++)if(i!=3&&state->NocAfter[i])known=FALSE;
        for(ULONG i=0;i<8;i++)if(state->ContextSampleMask&(1u<<i))
            if(state->ContextSampleStatus[i]||CamSmmuFault(state->ContextSample[i][5]|state->ContextSample[i][10])||state->ContextSample[i][12])known=FALSE;
        if(known) {
            QCAM_NOC_CLEAR_OPTIONS clear={sizeof(clear),QCAM_ABI,state->NocLoggerRestored,{0}};
            RtlCopyMemory(clear.Words,state->NocAfter,sizeof(clear.Words));
            status=CamBusOn(c);
            if(NT_SUCCESS(status))status=CamIspNocClearMatched(c->Base[CamNoc],&clear);
            NTSTATUS off=CamBusOff(c);if(NT_SUCCESS(status))status=off;
        }
    }
    if(!c->DmaActive&&!c->RxActive&&!c->IspFdOwned)c->IspAssist=FALSE;
    return status;
}

NTSTATUS CamIspFdStop(CAM *c) {
    NTSTATUS status=FdStop(c);
    if(c->IspFd)c->IspFd->StopStatus=(ULONG)status;
    return status;
}

#include "isp-pump.h"
