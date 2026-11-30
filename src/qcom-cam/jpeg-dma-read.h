#pragma once

static NTSTATUS CamJpegDmaRead(CAM *c,QCAM_JPEG_DMA_STATE *state) {
    if(!state||!c->Powered||!c->BusOn||c->DmaActive||c->RxActive||c->StreamFile||c->IspFdOwned||
       c->CdmPending||c->ScmPending||c->TbuPending||c->CrmPending||
       !CamDmaResourcesIdle(c->Base[CamCsid],c->Base[CamTfe]))return STATUS_DEVICE_BUSY;
    PLATFORM_LOCK_GUARD guard={0};NTSTATUS status=PlatformLockAcquire(&guard,TRUE);
    if(status!=STATUS_SUCCESS)return status;
    state->SfOutstanding[0]=CamRead64(c->Base[CamSfTbu],0xc10);
    state->SfOutstanding[1]=CamRead64(c->Base[CamSfTbu],0xc20);
    if(state->SfOutstanding[0]||state->SfOutstanding[1])status=STATUS_DEVICE_BUSY;
    state->RouteSlot=MAXULONG;
    if(NT_SUCCESS(status))for(ULONG i=0;i<128;i++) {
        ULONG smr=CamRead(c->Base[CamSmmu],0x800+i*4),mask=(smr>>16)&0x7fff;
        if((smr&0x80000000u)&&!((smr^0x18a0)&~mask&0x7fff)) {
            state->RouteCount++;state->RouteSlot=i;state->RouteSmr=smr;
            state->RouteControl=CamRead(c->Base[CamSmmu],0xc00+i*4);
        }
    }
    PUCHAR jpeg=NULL;
    if(NT_SUCCESS(status)) {
        PHYSICAL_ADDRESS address;address.QuadPart=0x0ac26000;
        jpeg=MmMapIoSpaceEx(address,4096,PAGE_READONLY|PAGE_NOCACHE);
        if(!jpeg)status=STATUS_INSUFFICIENT_RESOURCES;
    }
    if(jpeg) {
        const ULONG offsets[]={0,4,0xc,0x10,0x18,0x1c,0x2c,0x34,0x44,0x48,0xb8,0xbc,0xc4,0xc8,0x144,0x154};
        for(ULONG i=0;i<16;i++){state->Offset[i]=offsets[i];state->Value[i]=CamRead(jpeg,offsets[i]);state->ReadCount++;}
        if(CamRead(jpeg,0)!=state->Value[0]||!state->Value[0]||state->Value[0]==MAXULONG)status=STATUS_REVISION_MISMATCH;
        MmUnmapIoSpace(jpeg,4096);
    }
    NTSTATUS released=PlatformLockRelease(&guard);
    return NT_SUCCESS(status)?released:status;
}
