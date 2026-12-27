#include "adapter.h"

#define DPU_REGISTER_BYTES 0x90000u
static BOOLEAN TimingValid(ULONG sync,ULONG autorefresh) {
    return sync!=MAXULONG && autorefresh!=MAXULONG && (sync&0x180000u)==0x180000u &&
        (autorefresh&0x80000000u) && (autorefresh&0xffffu);
}
typedef struct {
    ULONG ProofMask,Cn1Address,Cn1Vote,DispPower,DispBranches[3],HwVersion;
    ULONG SmmuId0,SmmuId1,Slots[2],Smr[2],S2cr[2],Sctlr[2],Cbar[2];
    ULONG AddedAhb;
} DPU_PLATFORM;
static DPU_PLATFORM Platform;
static PVOID PlatformAdapter;
static NTSTATUS WaitBranch(PUCHAR mapping,ULONG offset,PULONG observed) {
    ULONGLONG end=KeQueryInterruptTime()+20000;
    do {
        ULONG value=READ_REGISTER_ULONG((PULONG)(mapping+offset));*observed=value;
        if(value==MAXULONG)return STATUS_IO_DEVICE_ERROR;

        if((value&1) && (!(value&0x80000000u) || ((value>>28)&7u)==2))return STATUS_SUCCESS;
        KeStallExecutionProcessor(10);
    } while(KeQueryInterruptTime()<end);
    return STATUS_IO_TIMEOUT;
}
static NTSTATUS MapAhb(PUCHAR *mapping,PULONG value) {
    PHYSICAL_ADDRESS p;p.QuadPart=0xaf08000;
    *mapping=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
    if(!*mapping)return STATUS_INSUFFICIENT_RESOURCES;
    *value=READ_REGISTER_ULONG((PULONG)(*mapping+0xb0));
    if(*value!=MAXULONG)return STATUS_SUCCESS;
    MmUnmapIoSpace(*mapping,PAGE_SIZE);return STATUS_IO_DEVICE_ERROR;
}
static NTSTATUS RestoreAhb(A830_ADAPTER *a) {
    if(PlatformAdapter!=a || !Platform.AddedAhb)return STATUS_SUCCESS;
    PUCHAR mapping;ULONG value;
    NTSTATUS status=MapAhb(&mapping,&value);if(!NT_SUCCESS(status))return status;
    WRITE_REGISTER_ULONG((PULONG)(mapping+0xb0),value&~1u);KeMemoryBarrier();
    value=READ_REGISTER_ULONG((PULONG)(mapping+0xb0));
    if(value==MAXULONG || (value&1)){MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_IO_DEVICE_ERROR;}
    Platform.DispBranches[0]=value;Platform.ProofMask&=~4u;Platform.AddedAhb=0;
    MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_SUCCESS;
}
static NTSTATUS EnableAhb(A830_ADAPTER *a) {
    if(PlatformAdapter!=a || (Platform.ProofMask&3)!=3 || A830DpuEnabled(a))return STATUS_DEVICE_NOT_READY;
    KeMemoryBarrier();
    PUCHAR mapping;ULONG value;
    NTSTATUS status=MapAhb(&mapping,&value);if(!NT_SUCCESS(status))return status;
    if(!(value&1)) {
        Platform.AddedAhb=1;KeMemoryBarrier();
        WRITE_REGISTER_ULONG((PULONG)(mapping+0xb0),value|1);KeMemoryBarrier();
    }
    status=WaitBranch(mapping,0xb0,&Platform.DispBranches[0]);
    MmUnmapIoSpace(mapping,PAGE_SIZE);
    if(NT_SUCCESS(status))Platform.ProofMask|=4;
    else {
        Platform.ProofMask&=~4u;
        NTSTATUS restored=RestoreAhb(a);if(!NT_SUCCESS(restored))return restored;
    }
    return status;
}
static BOOLEAN TranslationProved(A830_ADAPTER *a) {
    if(PlatformAdapter!=a || (Platform.ProofMask&0x1ff)!=0x1ff)return FALSE;
    if(!(Platform.DispPower&(1u<<16)) || !Platform.HwVersion)return FALSE;
    for(ULONG i=0;i<3;i++)if(!(Platform.DispBranches[i]&1))return FALSE;
    for(ULONG i=0;i<2;i++) {
        ULONG smr=Platform.Smr[i],mask=(smr>>16)&0x7fffu;
        if(!(smr&0x80000000u) || (mask!=0 && mask!=2) ||
           (((smr&0xffffu)&~mask)!=0x800u && ((smr&0xffffu)&~mask)!=0x802u))return FALSE;
        ULONG type=(Platform.S2cr[i]>>16)&3u;
        if(type==1)continue;
        if(type || !(Platform.ProofMask&(0x200u<<i)) || !(Platform.ProofMask&(0x800u<<i)) ||
           (Platform.Sctlr[i]&1) || ((Platform.Cbar[i]>>16)&3u)!=1)return FALSE;
    }
    return TRUE;
}
static NTSTATUS ReadPlatform(ULONGLONG physical,PULONG value) {
    KeMemoryBarrier();
    PHYSICAL_ADDRESS p;p.QuadPart=(LONGLONG)(physical&~(ULONGLONG)(PAGE_SIZE-1));
    PUCHAR mapping=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READONLY|PAGE_NOCACHE);
    if(!mapping)return STATUS_INSUFFICIENT_RESOURCES;
    *value=READ_REGISTER_ULONG((PULONG)(mapping+(ULONG)(physical&(PAGE_SIZE-1))));
    MmUnmapIoSpace(mapping,PAGE_SIZE);
    return *value==MAXULONG?STATUS_IO_DEVICE_ERROR:STATUS_SUCCESS;
}
static NTSTATUS PreparePlatform(A830_ADAPTER *a) {
    RtlZeroMemory(&Platform,sizeof(Platform));PlatformAdapter=a;
    GPU *g=&a->Hardware;ULONG aux=0,length=0;
    NTSTATUS status=GpuDb(g,"CN1",&Platform.Cn1Address,&aux,&length);
    if(!NT_SUCCESS(status))return status;
    if(length<8 || (aux&3) || aux>0x20000-8)return STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONG unit=GpuRead(g->Db,aux),width=GpuRead(g->Db,aux+4)&0xffffu;
    if(!unit || !width)return STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONGLONG scaled=((ULONGLONG)57000*width/4)*1000;
    ULONGLONG vote=scaled/unit;if(scaled && !vote)vote=1;
    if(vote>0x3fff)return STATUS_INTEGER_OVERFLOW;
    Platform.Cn1Vote=0x60000000u|(ULONG)vote;
    status=GpuRscWrite(g,Platform.Cn1Address,Platform.Cn1Vote);
    if(!NT_SUCCESS(status))return status;
    Platform.ProofMask=1;
    ULONG ahb=GpuRead(g->Gcc,0x27004),axi=GpuRead(g->Gcc,0x27008);
    if(ahb==MAXULONG || axi==MAXULONG || !(ahb&1) || !(axi&1))return STATUS_DEVICE_NOT_READY;
    status=ReadPlatform(0xaf09004,&Platform.DispPower);
    if(!NT_SUCCESS(status))return status;
    if(!(Platform.DispPower&(1u<<16)))return STATUS_DEVICE_NOT_READY;
    Platform.ProofMask|=2;
    static const ULONG branches[]={0x80b0,0x8010,0x8030};
    for(ULONG i=0;i<RTL_NUMBER_OF(branches);i++) {
        status=ReadPlatform(0xaf00000ULL+branches[i],Platform.DispBranches+i);
        if(!NT_SUCCESS(status))return status;
        if(Platform.DispBranches[i]&1)Platform.ProofMask|=4u<<i;
    }
    if(!(Platform.DispBranches[0]&1)){status=EnableAhb(a);if(!NT_SUCCESS(status))return status;}
    if((Platform.ProofMask&0x1f)!=0x1f)return STATUS_DEVICE_NOT_READY;
    status=ReadPlatform(0xae00000,&Platform.HwVersion);
    if(!NT_SUCCESS(status))return status;
    if(!Platform.HwVersion)return STATUS_DEVICE_NOT_READY;
    Platform.ProofMask|=0x20;
    status=ReadPlatform(0x15000020,&Platform.SmmuId0);
    if(NT_SUCCESS(status))status=ReadPlatform(0x15000024,&Platform.SmmuId1);
    if(!NT_SUCCESS(status))return status;
    if(!(Platform.SmmuId0&(1u<<27)) || !(Platform.SmmuId0&255))return STATUS_DEVICE_CONFIGURATION_ERROR;
    Platform.ProofMask|=0xc0;Platform.Slots[0]=Platform.Slots[1]=MAXULONG;
    for(ULONG slot=0;slot<min(Platform.SmmuId0&255u,128u);slot++) {
        ULONG smr=0;status=ReadPlatform(0x15000800ULL+slot*4,&smr);
        if(!NT_SUCCESS(status))return status;
        if(!(smr&0x80000000u))continue;
        ULONG mask=(smr>>16)&0x7fffu;
        for(ULONG i=0;i<2;i++) {
            if(((smr^(0x800u+i*2))&0xffffu&~mask)!=0)continue;
            if(Platform.Slots[i]!=MAXULONG)return STATUS_DEVICE_CONFIGURATION_ERROR;
            Platform.Slots[i]=slot;Platform.Smr[i]=smr;
            status=ReadPlatform(0x15000c00ULL+slot*4,Platform.S2cr+i);
            if(!NT_SUCCESS(status))return status;
        }
    }
    if(Platform.Slots[0]==MAXULONG || Platform.Slots[1]==MAXULONG)return STATUS_NOT_FOUND;
    Platform.ProofMask|=0x100;
    for(ULONG i=0;i<2;i++) {
        ULONG bank=Platform.S2cr[i]&255u,shift=(Platform.SmmuId1&0x80000000u)?16u:12u;
        ULONG pages=1u<<(((Platform.SmmuId1>>28)&7u)+1);
        ULONGLONG offset=(ULONGLONG)(pages+bank)<<shift;
        if(bank>=(Platform.SmmuId1&255u) || offset>=0x100000)return STATUS_DEVICE_CONFIGURATION_ERROR;
        status=ReadPlatform(0x15000000+offset,Platform.Sctlr+i);
        if(NT_SUCCESS(status))status=ReadPlatform(0x15000000+(1ULL<<shift)+bank*4,Platform.Cbar+i);
        if(!NT_SUCCESS(status))return status;
        Platform.ProofMask|=(0x200u<<i)|(0x800u<<i);
    }
    return TranslationProved(a)?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;
}
typedef struct { ULONG Base,Flush,Active; } DPU_PIPE_DESCRIPTION;
static const DPU_PIPE_DESCRIPTION PipeDescriptions[]={
    {0x4000,1u<<0,1u<<16},{0x6000,1u<<1,1u<<17},
    {0x8000,1u<<2,1u<<18},{0xa000,1u<<18,1u<<19},
    {0x24000,1u<<11,1u<<0},{0x26000,1u<<12,1u<<1},
    {0x28000,1u<<24,1u<<2},{0x2a000,1u<<25,1u<<3},
    {0x2c000,1u<<13,1u<<4},{0x2e000,1u<<14,1u<<5}
};
typedef struct {ULONG Saved[11],Linear[11];ULONG WhiteLevel;BOOLEAN Hdr,Fp16,Blend;} DPU_COLOR;
typedef struct { ULONG Base,OriginalAddress,OriginalStride,Row,Column,OffsetPitch,Offset,OriginalFormat,OriginalUnpack,OriginalSrcXy,OriginalOpMode,OriginalUbwcCtrl,OriginalFetchConfig,Format;DPU_COLOR Color; } DPU_PIPE;
typedef struct { ULONG Base,Mask; } DPU_CTL;
#define DPU_DMA1_BASE 0x26000u
#define DPU_DMA1_FLUSH (1u<<12)
#define DPU_DMA0_BASE 0x24000u
#define DPU_VIG2_BASE 0x8000u
#define DPU_VIG2_ACTIVE (1u<<18)
#define DPU_VIG2_FLUSH (1u<<2)
#define DPU_VIG2_SOURCE 0xc042u
#define DPU_QSEED_BASE 0xa00u
#define DPU_QSEED_MODE 0x04u
#define DPU_QSEED_STEP_X 0x10u
#define DPU_QSEED_STEP_Y 0x14u
#define DPU_QSEED_RGB_SIZE 0x40u
#define DPU_QSEED_DST_SIZE 0x48u
#define DPU_QSEED_RGB_BILINEAR 0x80030001u
#define DPU_QSEED_ALPHA_BILINEAR 0x20000400u
#define DPU_VIG_CSC_MODE 0x1a00u
static const ULONG ScalerRegisters[]={DPU_VIG_CSC_MODE,0xb4,
    0xa10,0xa14,0xa18,0xa1c,0xa20,0xa40,0xa44,0xa48,0xa90,0xa94,0xa98,0xa9c,0xa04};
static const ULONG SplitSizes[]={0,0xc,0x108,0x118,0x128};
static const ULONG OverlayRegisters[]={0,8,0xc,0x10,0x14,0x1c,0x24,0x28,0x30,0x34,0x38,0x44,0x48,
    0x100,0x104,0x108,0x110,0x114,0x118,0x120,0x124,0x128,0x170,0x134,0x60,0x64,0x74,0x78,0x6c};
typedef struct {
    ULONG Mixer,BaseSelector,OriginalBaseSelector,Stage[3];
} DPU_OVERLAY_HALF;
typedef struct {
    A830_ADAPTER *Adapter;
    PUCHAR Registers,Smmu,Gcc,Dispcc;
    ULONG ClockAdded;
    PEX_TIMER Timer;
    DPU_PIPE Pipes[10];ULONG PipeCount;
    DPU_CTL Ctls[6];ULONG CtlCount;
    DPU_OVERLAY_HALF OverlayHalves[2];
    A830_OVERLAY PendingOverlay,TransactionOverlay,ActiveOverlay;
    A830_OVERLAY PendingScaled,TransactionScaled,ActiveScaled;
    ULONG SplitOriginal[2][RTL_NUMBER_OF(SplitSizes)],SplitHeight,SplitOrigin[2];
    A830_OVERLAY SplitLayout;
    BOOLEAN SplitAvailable;
    ULONG OverlayMask,OverlayFlush;
    BOOLEAN ScaledPrimaryProgrammed;
    DPU_COLOR VigColor,DmaColor,Dma1Color;
    ULONG Dma1Original[RTL_NUMBER_OF(OverlayRegisters)],DmaPair;
    BOOLEAN DmaSplitAvailable;
    ULONG DmaOriginal[RTL_NUMBER_OF(OverlayRegisters)],VigOriginal[RTL_NUMBER_OF(OverlayRegisters)];
    ULONG ScalerOriginal[RTL_NUMBER_OF(ScalerRegisters)];
    BOOLEAN ActiveHdr;
    ULONG Intf,AutoRefresh,FrameCounter;
    BOOLEAN Restored;
    volatile LONG Stopping,Enabled,Vsync;
    volatile LONG64 Queued,Applied;
    ULONGLONG PendingAddress;
    ULONGLONG PendingPresentId;
    ULONG PendingPitch,PendingFormat;BOOLEAN PendingHdr;
    volatile LONG64 OwnershipSequence;
    volatile LONG64 PendingPhysical,ActivePhysical;
    volatile LONG64 TransactionPhysical;
    LONG64 TransactionSequence;
    ULONGLONG TransactionAddress;
    ULONGLONG TransactionPresentId;
    ULONG TransactionBaseLayer;
    ULONG TransactionPitch,TransactionFrame,TransactionState,TransactionSync,TransactionAuto,PpMask,TransactionFormat;
    BOOLEAN TransactionHdr;
    BOOLEAN TransactionGated,PreviousScanDone;
    volatile LONG Kick;
    volatile LONG WakeNeeded;
    ULONG Line;
    ULONGLONG LastEdge,LastSample,EdgeError,Period,TimerLate,PollBegin,PollDue,LineTime,TransactionWait;
    volatile LONG Changing;
    ULONG VsyncHz,MdpConfig;
    volatile ULONG MdpDivider;
    volatile LONG MdpDisabled;
    ULONG SavedSync,SavedAuto;
    ULONGLONG IdleDue;
    LONG64 IdleSequence;
    ULONG IdleStep;
    volatile LONG LtpoIdle;
    GPU_BO GuideBuffer;
    A830_OVERLAY GuideLayer;
    volatile LONG64 GuideUntil;
    volatile LONG GuideOn;
    volatile LONG AodFramePending;
    ULONGLONG AodPhysical;
    BOOLEAN TransactionAod,AodProgrammed;
    ULONG IrqTearMask,IrqMdpMask,TxDoneSeen,PpDoneSeen;
    volatile LONG IrqActive;
    BOOLEAN IrqLost;
    ULONGLONG IrqSince;
} A830_DPU;
#define DPU_IRQ_LIMIT 1000000ULL
static ULONGLONG PollStep(A830_DPU *d){return min(max(max(d->Period/128,d->EdgeError/4),500ULL),1000ULL);}
static BOOLEAN AdvanceTransaction(PVOID context);
static ULONG Read(A830_DPU *d,ULONG offset);
static VOID Write(A830_DPU *d,ULONG offset,ULONG value);
static VOID UpdateDpuIrq(A830_DPU *d) {
    if(!d || !d->Registers || !d->Intf)return;
    ULONG tear=0,mdp=0;
    if(d->Enabled && !d->Stopping && !d->Changing && d->TransactionState!=4) {
        if(d->Vsync && !d->LtpoIdle)tear|=8u;
        if(d->TransactionState==1) {
            tear|=1u;mdp|=d->PpMask;
        } else if(d->TransactionState==2) {
            if(!(d->TxDoneSeen&1u))tear|=1u;
            if(!(d->PpDoneSeen&d->PpMask))mdp|=d->PpMask;
        }
    }
    if(tear!=d->IrqTearMask) {
        ULONG current=Read(d,d->Intf+0x800);
        Write(d,d->Intf+0x800,(current&~9u)|tear);
        if((tear&8u) && !(d->IrqTearMask&8u))d->IrqSince=GpuNow();
        d->IrqTearMask=tear;
    }
    if(mdp!=d->IrqMdpMask) {
        ULONG current=Read(d,0x10);
        Write(d,0x10,(current&~d->PpMask)|mdp);
        d->IrqMdpMask=mdp;
    }
}
static BOOLEAN SyncDpuIrq(PVOID context) {
    UpdateDpuIrq(context);
    return TRUE;
}
static VOID SampleEdge(A830_DPU *d,ULONGLONG now) {
    if(d->LastEdge) {
        ULONGLONG elapsed=now-d->LastEdge;
        if(elapsed>=d->Period*16 && elapsed<=d->Period*128) {
            ULONGLONG frames=(elapsed+d->Period/2)/d->Period;
            d->Period=(d->Period*3+elapsed/frames)/4;
        }
    }
    d->LastEdge=now;
}
static VOID SetPoll(A830_DPU *d,ULONGLONG due) {
    if(d->Stopping || (d->Changing && !d->LtpoIdle) || !d->Enabled || d->TransactionState==4 || !d->Timer)return;
    if(d->PollDue && d->PollDue<=due)return;
    ULONGLONG now=GpuNow();d->PollDue=due;
    ExSetTimer(d->Timer,due>now?-(LONGLONG)(due-now):-1,0,NULL);
}

static ULONGLONG FillAddress(const A830_DPU *d){
    return d->GuideLayer.Physical+d->GuideLayer.Height*d->GuideLayer.Pitch;
}
static NTSTATUS PrepareGuide(A830_DPU *d) {
    enum { D=195, Inner=D-18, Pitch=(D*4+255)&~255, Bytes=Pitch*D };
    if(d->GuideBuffer.Mdl)return STATUS_SUCCESS;
    NTSTATUS s=GpuAllocateContiguous(&d->GuideBuffer,2*Bytes,MmWriteCombined,MAXULONG,0);
    if(!NT_SUCCESS(s))return s;
    RtlZeroMemory(d->GuideBuffer.Cpu,2*Bytes);
    for(int y=0;y<D;y++){
        PULONG row=(PULONG)((PUCHAR)d->GuideBuffer.Cpu+y*Pitch);
        for(int x=0;x<D;x++){
            int dx=2*x+1-D,dy=2*y+1-D,r2=dx*dx+dy*dy;
            if(r2<=D*D){
                row[x+Bytes/sizeof(ULONG)]=MAXULONG;
                if(r2>=Inner*Inner)row[x]=MAXULONG;
            }
        }
    }
    A830_OVERLAY *p=&d->GuideLayer;
    p->Physical=d->GuideBuffer.Physical;p->Pitch=Pitch;
    p->X=JFP_CONTACT_X-D/2;p->Y=JFP_CONTACT_Y-D/2;
    p->SourceWidth=p->Width=D;p->SourceHeight=p->Height=D;
    p->Format=D3DDDIFMT_A8R8G8B8;p->Blend=TRUE;
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}
NTSTATUS A830Guide(A830_ADAPTER *a,ULONG ms) {
    if(ms>3000 || KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_PARAMETER;
    NTSTATUS s=STATUS_DEVICE_NOT_READY;
    LockPanel(a);
    A830_DPU *d=a->Dpu;
    if(!d || d->Stopping || a->Stopping)goto done;
    if(ms){
        if(!A830FingerVisible(a) || a->DisplayTopology.OverlayCapacity!=2 ||
           a->DisplayInfo.Width!=JFP_PANEL_WIDTH || a->DisplayInfo.Height!=JFP_PANEL_HEIGHT)goto done;
        s=PrepareGuide(d);
        if(!NT_SUCCESS(s))goto done;
    }
    InterlockedExchange64(&d->GuideUntil,ms?(LONG64)KeQueryInterruptTime()+ms*10000LL:0);
    KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    s=STATUS_SUCCESS;
done:
    UnlockPanel(a);
    return s;
}
static ULONGLONG GuideWork(A830_ADAPTER *a){
    A830_DPU *d=a->Dpu;
    if(!d || d->Stopping || a->Stopping)return 0;
    ULONGLONG until=(ULONGLONG)ReadAcquire64(&d->GuideUntil);
    ULONGLONG now=KeQueryInterruptTime();
    LONG on=until>now && a->PanelOn && a->MonitorOn && !a->AodActive;
    ULONGLONG fill=(ULONGLONG)ReadAcquire64(&a->FingerFillUntil);
    if(on && fill>now){
        on=2;
        until=min(until,fill);
    }
    LONG previous=ReadAcquire(&d->GuideOn);
    if(on!=previous){
        InterlockedExchange(&d->GuideOn,on);
        if(!NT_SUCCESS(A830QueuePlanes(a,NULL,NULL))){
            InterlockedExchange(&d->GuideOn,previous);
            return KeQueryInterruptTime()+1000000;
        }
    }
    return on?until:0;
}
static BOOLEAN FrameQueued(A830_DPU *d) {
    return ReadAcquire64(&d->Queued)>ReadAcquire64(&d->Applied);
}
static BOOLEAN HasDisplayWork(A830_DPU *d,BOOLEAN includeAod) {
    return d->TransactionState || (includeAod && d->AodFramePending) || FrameQueued(d);
}
static VOID RunDisplayCallback(A830_ADAPTER *a,PKSYNCHRONIZE_ROUTINE callback,PVOID arg) {
    BOOLEAN result=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,callback,arg,0,&result);
    if(!NT_SUCCESS(status))A830SetFailure(a,status);
}
static ULONGLONG LtpoWork(A830_ADAPTER *a);
ULONGLONG A830DpuWork(A830_ADAPTER *a) {
    ULONGLONG due=A830PanelUpdate(a),ltpo=LtpoWork(a);
    if(ltpo && (!due || ltpo<due))due=ltpo;
    ULONGLONG guide=GuideWork(a);
    if(guide && (!due || guide<due))due=guide;
    BOOLEAN wake=FALSE;KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    if(d && d->Enabled && !d->Stopping && !d->Changing && d->TransactionState!=4 && InterlockedExchange(&d->Kick,0)) {
        RunDisplayCallback(a,AdvanceTransaction,d);
        BOOLEAN irq=ReadAcquire(&d->IrqActive)!=0;
        if((!irq && d->Vsync) || HasDisplayWork(d,FALSE))SetPoll(d,GpuNow()+(irq?200000:2000));
    }
    if(d) {
        if(d->Vsync)SetPoll(d,GpuNow()+(d->LtpoIdle?d->Period:DPU_IRQ_LIMIT));
        wake=InterlockedExchange(&d->WakeNeeded,0)!=0;
    }
    KeReleaseSpinLock(&a->QueueLock,old);
    if(wake)KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    return due;
}

static NTSTATUS Clocks(A830_DPU *d) {
    PHYSICAL_ADDRESS p;p.QuadPart=0x100000;
    d->Gcc=MmMapIoSpaceEx(p,0x30000,PAGE_READWRITE|PAGE_NOCACHE);
    if(!d->Gcc)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG axi=READ_REGISTER_ULONG((PULONG)(d->Gcc+0x27008));
    if(axi==MAXULONG || !(axi&1))return STATUS_NOT_SUPPORTED;
    ULONG ahb=READ_REGISTER_ULONG((PULONG)(d->Gcc+0x27004));
    if(ahb==MAXULONG)return STATUS_NOT_SUPPORTED;
    if(!(ahb&1)){WRITE_REGISTER_ULONG((PULONG)(d->Gcc+0x27004),ahb|1);d->ClockAdded|=1;}
    NTSTATUS status=(ahb&2)?STATUS_SUCCESS:GpuPoll(d->Gcc,0x27004,0x80000000u,0,2000);
    if(!NT_SUCCESS(status))return status;
    p.QuadPart=0xaf00000;
    d->Dispcc=MmMapIoSpaceEx(p,0x20000,PAGE_READWRITE|PAGE_NOCACHE);
    if(!d->Dispcc)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG domain=READ_REGISTER_ULONG((PULONG)(d->Dispcc+0x9004));
    if(domain==MAXULONG || !(domain&(1u<<16)))return STATUS_NOT_SUPPORTED;
    static const ULONG branches[]={0x80b0,0x8010,0x8030};
    for(ULONG i=0;i<RTL_NUMBER_OF(branches);i++) {
        ULONG value=READ_REGISTER_ULONG((PULONG)(d->Dispcc+branches[i]));
        if(value==MAXULONG)return STATUS_NOT_SUPPORTED;
        if(!(value&1)) {
            WRITE_REGISTER_ULONG((PULONG)(d->Dispcc+branches[i]),value|1);
            d->ClockAdded|=2u<<i;
        }
        status=GpuPoll(d->Dispcc,branches[i],0x80000000u,0,2000);
        if(!NT_SUCCESS(status))return status;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS ReleaseClocks(A830_DPU *d) {
    static const ULONG branches[]={0x80b0,0x8010,0x8030};
    if(d->Dispcc) {
        for(LONG i=RTL_NUMBER_OF(branches)-1;i>=0;i--)if(d->ClockAdded&(2u<<i)) {
            PULONG reg=(PULONG)(d->Dispcc+branches[i]);
            ULONG value=READ_REGISTER_ULONG(reg);if(value==MAXULONG)return STATUS_IO_DEVICE_ERROR;
            WRITE_REGISTER_ULONG(reg,value&~1u);KeMemoryBarrier();value=READ_REGISTER_ULONG(reg);
            if(value==MAXULONG || (value&1))return STATUS_IO_DEVICE_ERROR;
            d->ClockAdded&=~(2u<<i);
            if(PlatformAdapter==d->Adapter) {
                Platform.DispBranches[i]=value;Platform.ProofMask&=~(4u<<i);
            }
        }
        MmUnmapIoSpace(d->Dispcc,0x20000);d->Dispcc=NULL;
    }
    if(d->Gcc) {
        if(d->ClockAdded&1) {
            PULONG reg=(PULONG)(d->Gcc+0x27004);
            ULONG value=READ_REGISTER_ULONG(reg);if(value==MAXULONG)return STATUS_IO_DEVICE_ERROR;
            WRITE_REGISTER_ULONG(reg,value&~1u);KeMemoryBarrier();value=READ_REGISTER_ULONG(reg);
            if(value==MAXULONG || (value&1))return STATUS_IO_DEVICE_ERROR;
            d->ClockAdded&=~1u;
        }
        MmUnmapIoSpace(d->Gcc,0x30000);d->Gcc=NULL;
    }
    return STATUS_SUCCESS;
}
static ULONG Read(A830_DPU *d,ULONG offset) {
    return READ_REGISTER_ULONG((PULONG)(d->Registers+offset));
}
static VOID Write(A830_DPU *d,ULONG offset,ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(d->Registers+offset),value);
}
static ULONG WriteLine(A830_DPU *d) {
    ULONG line=Read(d,d->Intf+0x2b0);
    return Platform.HwVersion>=0xa0000000u?line:line&0xffffu;
}
static BOOLEAN FindOverlayHalves(A830_DPU *d,ULONG active,ULONG mixers) {
    if(Platform.HwVersion!=0xc0000000 || active!=0x30000 || mixers!=3 || d->CtlCount!=1 || d->PipeCount!=2)return FALSE;
    if(!QcomGpuScanoutBlankPhysical(d->Adapter))return FALSE;
    BOOLEAN split=TRUE;
    ULONG origin=0;
    for(ULONG i=0;i<2;i++){
        DPU_OVERLAY_HALF *half=d->OverlayHalves+i;
        half->Mixer=0x44000+i*0x1000;
        ULONG size=Read(d,half->Mixer+4);
        ULONG width=size&0xffff;
        if(!width || (size>>16)!=d->Adapter->DisplayInfo.Height)return FALSE;
        ULONG sourcePair=0;
        for(ULONG j=0;j<=11;j++){
            ULONG offset=j?0x44+(j-1)*0x30:0x14,value=Read(d,half->Mixer+offset),selector=value&0xffff;
            if(j==11 && selector!=0xc0c0)return FALSE;
            ULONG low=selector&0xff,high=(selector>>8)&0xff;
            if((low==0x40 && high==0x41) || (low==0x41 && high==0x40)){
                if(sourcePair)return FALSE;
                sourcePair=selector;
                ULONG pair=low==0x40?0x0100u:0x0001u;
                if(i && d->DmaPair!=pair)split=FALSE;
                d->DmaPair=pair;
                half->BaseSelector=offset;
                half->OriginalBaseSelector=value;
            }else if(low!=0xc0 || high!=0xc0)return FALSE;
        }
        if(!sourcePair)return FALSE;
        BOOLEAN found=FALSE;
        for(ULONG j=0;j<2;j++){
            DPU_PIPE *p=d->Pipes+j;
            if(Read(d,p->Base+0xc)!=size || Read(d,p->Base+0x10)!=origin)continue;
            d->SplitOrigin[j]=origin;
            for(ULONG k=0;k<RTL_NUMBER_OF(SplitSizes);k++)
                d->SplitOriginal[j][k]=Read(d,p->Base+SplitSizes[k]);
            if(d->SplitOriginal[j][0]!=size || p->Row || p->OriginalSrcXy>origin ||
               p->Column!=(origin-p->OriginalSrcXy)*4 || (Read(d,p->Base+DPU_QSEED_BASE+DPU_QSEED_MODE)&1))split=FALSE;
            found=TRUE;break;
        }
        if(!found)return FALSE;
        origin+=width;
        for(ULONG j=0;j<3;j++)half->Stage[j]=Read(d,half->Mixer+0x220+j*4);
    }
    if(origin!=d->Adapter->DisplayInfo.Width || origin>2048)return FALSE;
    for(ULONG j=0;j<RTL_NUMBER_OF(OverlayRegisters);j++)d->DmaOriginal[j]=Read(d,DPU_DMA0_BASE+OverlayRegisters[j]);
    d->SplitAvailable=split;
    return TRUE;
}

static BOOLEAN SplitPrimary(const A830_DPU *d,const A830_OVERLAY *p) {
    if(!d->SplitAvailable || !p->Physical || A830UsesVig(p) || !p->Height || p->Blend)return FALSE;
    ULONG boundary=max(d->SplitOrigin[0],d->SplitOrigin[1]);
    return p->X<boundary && p->X+p->Width>boundary && p->X+p->Width<=d->Adapter->DisplayInfo.Width &&
        p->Y+p->Height<=d->Adapter->DisplayInfo.Height && p->SourceX+p->Width<=2048 &&
        p->SourceY+p->Height<=4096;
}
static VOID SetSplitLayout(A830_DPU *d,const A830_OVERLAY *p) {
    if(!p && !d->SplitHeight)return;
    if(p && d->SplitHeight && p->X==d->SplitLayout.X && p->Y==d->SplitLayout.Y &&
       p->Width==d->SplitLayout.Width && p->Height==d->SplitLayout.Height &&
       p->SourceX==d->SplitLayout.SourceX && p->SourceY==d->SplitLayout.SourceY)return;
    for(ULONG i=0;i<2;i++){
        DPU_PIPE *pipe=d->Pipes+i;
        ULONG origin=d->SplitOrigin[i],src=pipe->OriginalSrcXy,dst=origin,size=0;
        if(p){
            ULONG left=max(origin,p->X),right=min(origin+(d->SplitOriginal[i][0]&0xffff),p->X+p->Width);
            size=(p->Height<<16)|(right-left);
            src=(p->SourceY<<16)|(p->SourceX+left-p->X);
            dst=(p->Y<<16)|left;
        }
        Write(d,pipe->Base+8,src);
        Write(d,pipe->Base+0x10,dst);
        for(ULONG j=0;j<RTL_NUMBER_OF(SplitSizes);j++)
            Write(d,pipe->Base+SplitSizes[j],p?size:d->SplitOriginal[i][j]);
    }
    d->SplitHeight=p?p->Height:0;
    if(p)d->SplitLayout=*p;
}

static VOID SaveColor(A830_DPU *d,ULONG base,DPU_COLOR *color) {
    for(ULONG i=0;i<RTL_NUMBER_OF(color->Saved);i++) {
        color->Saved[i]=Read(d,base+0x700+i*4);
        color->Linear[i]=Read(d,base+0x200+i*4);
    }
}
static VOID ColorBlock(A830_DPU *d,ULONG base,const ULONG *values) {
    for(ULONG i=1;i<11;i++)Write(d,base+i*4,values[i]);
    Write(d,base,values[0]);
}
static ULONG Gain(ULONG coefficient,ULONG white) {
    ULONG value=coefficient*white;
    ULONG shift;
    if(_BitScanReverse(&shift,value/400u))shift++;else shift=0;
    return (shift<<10)+(ULONG)((value*1024ull+(100ull<<shift))/(200ull<<shift));
}
static VOID SetColor(A830_DPU *d,ULONG base,DPU_COLOR *color,BOOLEAN hdr,ULONG format,ULONG white,BOOLEAN blend) {
    static const ULONG scRgb[]={0x14u,0x2c8c3544u,0,0x363022ccu,0,0x276a1effu,
        0x35d4u,0x3c000000u,0x3c000000u,0x3c000000u,0x3c000000u};
    static const ULONG pq[]={0x300456u,0xb4843d60u,0x0000abdcu,0x3c4dac2eu,0x0000a15fu,0xa50419c8u,
        0x00003c11u,0x3c000000u,0x3c000000u,0x3c000000u,0x3c000000u};
    BOOLEAN fp16=format==D3DDDIFMT_A16B16G16R16F;
    if(color->Fp16!=fp16) {
        ColorBlock(d,base+0x200,fp16?scRgb:color->Linear);
        color->Fp16=fp16;
    }
    if(fp16 && color->Blend!=blend)Write(d,base+0x200,scRgb[0]|blend);
    color->Blend=fp16 && blend;
    hdr=hdr && !fp16;
    if(color->Hdr==hdr && color->WhiteLevel==white)return;
    if(white) {
        ULONG sdr[]={0x300016u,Gain(13475,white)|(Gain(2909,white)<<16),0,
            Gain(544,white)|(Gain(15840,white)<<16),0,Gain(280,white)|(Gain(1186,white)<<16),
            Gain(14918,white),0x3c000000u,0x3c000000u,0x3c000000u,0x3c000000u};
        ColorBlock(d,base+0x700,sdr);
    } else ColorBlock(d,base+0x700,hdr?pq:color->Saved);
    color->Hdr=hdr;color->WhiteLevel=white;
}
static VOID DetectOverlayScaler(A830_DPU *d) {
    ULONG ctl=d->Ctls[0].Base;
    if((Read(d,ctl+0xfc)|Read(d,ctl+0x12c))&DPU_VIG2_ACTIVE)return;
    ULONG version=Read(d,DPU_VIG2_BASE+DPU_QSEED_BASE);
    if(version!=0x3004u || version!=Read(d,0x4000+DPU_QSEED_BASE))return;
    for(ULONG i=0;i<RTL_NUMBER_OF(OverlayRegisters);i++)
        d->VigOriginal[i]=Read(d,DPU_VIG2_BASE+OverlayRegisters[i]);
    for(ULONG i=0;i<RTL_NUMBER_OF(ScalerRegisters);i++)
        d->ScalerOriginal[i]=Read(d,DPU_VIG2_BASE+ScalerRegisters[i]);
    SaveColor(d,DPU_VIG2_BASE,&d->VigColor);
    d->Adapter->DisplayTopology.ScaleAvailable=1;
}
#define DPU_DMA0_SOURCE 0xc000u
#define DPU_OVERLAY_FLUSH 0x208c0u
#define DPU_SRC_ALPHA (1u<<8)
#define DPU_BLEND_PREMULTIPLIED ((2u<<8)|(1u<<10))
#define DPU_BLEND_OPAQUE (1u<<8)
#define DPU_FG_FULL_ALPHA (1023u<<16)
static ULONG ScalePhaseStep(ULONG source,ULONG destination) {
    return (ULONG)(((ULONGLONG)source<<21)/destination);
}

static VOID ProgramScaler(A830_DPU *d,const A830_OVERLAY *layer,ULONG sourceSize,ULONG destinationSize) {
    ULONG scaler=DPU_VIG2_BASE+DPU_QSEED_BASE;
    Write(d,DPU_VIG2_BASE+DPU_VIG_CSC_MODE,0);
    Write(d,DPU_VIG2_BASE+0xb4,0);
    ULONG mode=A830Rgb10(layer->Format)?0:0x4000u;
    if(!A830UsesVig(layer)){
        Write(d,scaler+DPU_QSEED_MODE,mode);
        return;
    }
    ULONG stepX=ScalePhaseStep(layer->SourceWidth,layer->Width);
    ULONG stepY=ScalePhaseStep(layer->SourceHeight,layer->Height);
    for(ULONG offset=0x90;offset<=0x9c;offset+=4)Write(d,scaler+offset,0);
    Write(d,scaler+DPU_QSEED_STEP_X,stepX);
    Write(d,scaler+DPU_QSEED_STEP_Y,stepY);
    Write(d,scaler+0x18,stepX);
    Write(d,scaler+0x1c,stepY);
    Write(d,scaler+0x20,0x02040204u);
    Write(d,scaler+DPU_QSEED_RGB_SIZE,sourceSize);
    Write(d,scaler+0x44,sourceSize);
    Write(d,scaler+DPU_QSEED_DST_SIZE,destinationSize);
    Write(d,scaler+DPU_QSEED_MODE,mode|DPU_QSEED_RGB_BILINEAR|(layer->Blend?DPU_QSEED_ALPHA_BILINEAR:0u));
}

static VOID SetFormat(A830_DPU *d,ULONG base,ULONG format,BOOLEAN blend,const DPU_PIPE *pipe) {
    ULONG source=0x236ffu|(blend?DPU_SRC_ALPHA:0u),unpack=0x03020001u;
    if(A830Rgb10(format))source|=0x4000u;
    if(format==D3DDDIFMT_A8B8G8R8 || format==D3DDDIFMT_A2B10G10R10)unpack=0x03010002u;
    if(format==D3DDDIFMT_A16B16G16R16F){source|=0x10000u|DPU_SRC_ALPHA;unpack=0x03010002u;}
    if(pipe && format==(ULONG)d->Adapter->DisplayInfo.ColorFormat){source=pipe->OriginalFormat;unpack=pipe->OriginalUnpack;}
    Write(d,base+0x30,source);Write(d,base+0x34,unpack);
}
static VOID PlaneAddress(A830_DPU *d,ULONG base,const A830_OVERLAY *layer) {
    ULONG address=(ULONG)layer->Physical;
    if(layer->Rotation){
        Write(d,base+0x1c,address);
        address+=A830MetaBytes(layer->SourceHeight,layer->SourceWidth);
    }
    Write(d,base+0x14,address);
}
static VOID ProgramPlane(A830_DPU *d,ULONG base,const A830_OVERLAY *layer,BOOLEAN vig) {
    ULONG sourceSize=(layer->SourceHeight<<16)|layer->SourceWidth;
    ULONG destinationSize=(layer->Height<<16)|layer->Width;
    ULONG mode=0x80000000u,fetch=0x87;
    if(layer->Rotation) {
        Write(d,base+0x28,A830MetaPitch(layer->SourceHeight));
        Write(d,base+0x44,0xc0000000u);
        mode|=1u|(layer->Rotation==D3DDDI_ROTATION_270?0x6000u:0u);
        fetch|=3u<<18;
        Write(d,base+0x30,0x80023fffu);
        Write(d,base+0x34,0x03010002u);
    } else SetFormat(d,base,layer->Format,layer->Blend,NULL);
    ULONG fetchSize=layer->Rotation?(layer->SourceWidth<<16)|layer->SourceHeight:sourceSize;
    Write(d,base,fetchSize);
    Write(d,base+8,(layer->SourceY<<16)|layer->SourceX);
    Write(d,base+0xc,destinationSize);
    Write(d,base+0x10,(layer->Y<<16)|layer->X);
    PlaneAddress(d,base,layer);
    Write(d,base+0x24,layer->Pitch);
    Write(d,base+0x38,mode);
    Write(d,base+0x48,fetch);
    Write(d,base+0x134,layer->Rotation?0xfu:9u);
    Write(d,base+0x60,0xffffu);
    Write(d,base+0x64,0xff00u);
    Write(d,base+0x74,A830UsesVig(layer)?0x66666666u:0x44556666u);
    Write(d,base+0x78,0x00112233u);
    Write(d,base+0x6c,1);
    for(ULONG j=0;j<3;j++){
        ULONG offset=base+0x100+j*0x10;
        Write(d,offset,0);
        Write(d,offset+4,0);
        Write(d,offset+8,fetchSize);
    }
    Write(d,base+0x170,0);
    if(vig)ProgramScaler(d,layer,sourceSize,destinationSize);
}

static BOOLEAN SameGeometry(const A830_OVERLAY *a,const A830_OVERLAY *b) {
    const SIZE_T bytes=FIELD_OFFSET(A830_OVERLAY,Blend)+sizeof(a->Blend)-FIELD_OFFSET(A830_OVERLAY,Pitch);
    return RtlEqualMemory(&a->Pitch,&b->Pitch,bytes);
}
static BOOLEAN SameLayout(const A830_OVERLAY *a,const A830_OVERLAY *b) {
    return !a->Physical?!b->Physical:b->Physical && SameGeometry(a,b);
}
static VOID ProgramOverlay(A830_DPU *d,const A830_OVERLAY *layer,const A830_OVERLAY *primary) {
    if(d->Adapter->DisplayTopology.OverlayCapacity!=2)return;
    BOOLEAN scaledTop=layer->Physical && A830UsesVig(layer);
    BOOLEAN scaledPrimary=primary->Physical!=0;
    ULONG topBase=scaledTop?DPU_VIG2_BASE:DPU_DMA0_BASE;
    BOOLEAN split=d->DmaSplitAvailable && layer->Physical && !scaledTop && !layer->X &&
        layer->Width==d->Adapter->DisplayInfo.Width && layer->Physical!=d->GuideLayer.Physical &&
        (!d->GuideLayer.Physical || layer->Physical!=FillAddress(d));
    ULONG topMask=layer->Physical?(scaledTop?DPU_VIG2_ACTIVE:split?3u:1u):0u;
    ULONG oldMask=d->OverlayMask|(d->ScaledPrimaryProgrammed?DPU_VIG2_ACTIVE:0u);
    ULONG newMask=topMask|(scaledPrimary?DPU_VIG2_ACTIVE:0u);
    if(!oldMask && !newMask)return;
    if(topMask==d->OverlayMask && d->TransactionHdr==d->ActiveHdr && d->TransactionAod==d->AodProgrammed &&
       SameLayout(layer,&d->ActiveOverlay) && SameLayout(primary,&d->ActiveScaled)){
        if(layer->Physical!=d->ActiveOverlay.Physical){
            PlaneAddress(d,topBase,layer);
            d->OverlayFlush=scaledTop?DPU_VIG2_FLUSH:1u<<11;
            if(split){
                PlaneAddress(d,DPU_DMA1_BASE,layer);
                d->OverlayFlush|=DPU_DMA1_FLUSH;
            }
        }
        if(primary->Physical!=d->ActiveScaled.Physical){
            PlaneAddress(d,DPU_VIG2_BASE,primary);
            d->OverlayFlush|=DPU_VIG2_FLUSH;
        }
        return;
    }
    d->OverlayFlush=DPU_OVERLAY_FLUSH;
    if((oldMask|newMask)&DPU_VIG2_ACTIVE)d->OverlayFlush|=DPU_VIG2_FLUSH;

    if((oldMask&1u) && !(newMask&1u)){
        for(ULONG i=0;i<RTL_NUMBER_OF(OverlayRegisters);i++)
            Write(d,DPU_DMA0_BASE+OverlayRegisters[i],d->DmaOriginal[i]);
    }
    if((oldMask&DPU_VIG2_ACTIVE) && !(newMask&DPU_VIG2_ACTIVE)){
        for(ULONG i=0;i<RTL_NUMBER_OF(OverlayRegisters);i++)
            Write(d,DPU_VIG2_BASE+OverlayRegisters[i],d->VigOriginal[i]);
        for(ULONG i=0;i<RTL_NUMBER_OF(ScalerRegisters);i++)
            Write(d,DPU_VIG2_BASE+ScalerRegisters[i],d->ScalerOriginal[i]);
    }
    if((oldMask|newMask)&2u)d->OverlayFlush|=DPU_DMA1_FLUSH;
    if((oldMask&2u) && !split){
        for(ULONG i=0;i<RTL_NUMBER_OF(OverlayRegisters);i++)
            Write(d,DPU_DMA1_BASE+OverlayRegisters[i],d->Dma1Original[i]);
        SetColor(d,DPU_DMA1_BASE,&d->Dma1Color,FALSE,0,0,FALSE);
    }
    if(split){
        ULONG boundary=max(d->SplitOrigin[0],d->SplitOrigin[1]);
        A830_OVERLAY half=*layer;
        half.Width=half.SourceWidth=boundary;
        ProgramPlane(d,DPU_DMA0_BASE,&half,FALSE);
        half.X=boundary;half.SourceX+=boundary;
        half.Width=half.SourceWidth=layer->Width-boundary;
        ProgramPlane(d,DPU_DMA1_BASE,&half,FALSE);
        SetColor(d,DPU_DMA1_BASE,&d->Dma1Color,d->TransactionHdr,layer->Format,layer->WhiteLevel,layer->Blend);
    }else if(topMask)ProgramPlane(d,topBase,layer,scaledTop);
    const A830_OVERLAY *vig=scaledPrimary?primary:scaledTop?layer:NULL;
    if(d->Adapter->DisplayTopology.ScaleAvailable)
        SetColor(d,DPU_VIG2_BASE,&d->VigColor,vig && d->TransactionHdr,vig?vig->Format:0,
            vig?vig->WhiteLevel:0,vig && vig->Blend);
    BOOLEAN useDma=topMask && !scaledTop && layer->Physical!=d->GuideLayer.Physical &&
        (!d->GuideLayer.Physical || layer->Physical!=FillAddress(d));
    SetColor(d,DPU_DMA0_BASE,&d->DmaColor,useDma && d->TransactionHdr,useDma?layer->Format:0,
        useDma?layer->WhiteLevel:0,useDma && layer->Blend);
    if(scaledPrimary)ProgramPlane(d,DPU_VIG2_BASE,primary,TRUE);

    for(ULONG i=0;i<2;i++){
        DPU_OVERLAY_HALF *half=d->OverlayHalves+i;
        if(scaledPrimary || d->ScaledPrimaryProgrammed)
            Write(d,half->Mixer+half->BaseSelector,scaledPrimary?DPU_VIG2_SOURCE:half->OriginalBaseSelector);
        if(topMask){
            Write(d,half->Mixer+0x228,DPU_FG_FULL_ALPHA);
            Write(d,half->Mixer+0x220,layer->Blend?(DPU_BLEND_PREMULTIPLIED|(layer->Format==D3DDDIFMT_A16B16G16R16F?2u:0u)):DPU_BLEND_OPAQUE);
            Write(d,half->Mixer+0x224,scaledTop?DPU_VIG2_SOURCE:split?d->DmaPair:DPU_DMA0_SOURCE);
        }else if(d->OverlayMask){
            for(ULONG j=0;j<3;j++)Write(d,half->Mixer+0x220+j*4,half->Stage[j]);
        }
    }
    ULONG active=scaledPrimary?newMask:(d->Adapter->DisplayTopology.ActivePipes|newMask);
    Write(d,d->Ctls[0].Base+0xfc,active);
    Write(d,d->Ctls[0].Base+0x12c,active);
    d->OverlayMask=topMask;
    d->ScaledPrimaryProgrammed=scaledPrimary;
}
typedef struct {A830_DPU *Dpu;ULONG Sync,Auto,Hz;NTSTATUS Status;BOOLEAN Resume,Idle;} REFRESH_ACCESS;
static BOOLEAN RefreshAccess(PVOID context) {
    REFRESH_ACCESS *r=context;A830_DPU *d=r->Dpu;
    if(!r->Resume) {
        if(r->Idle && (HasDisplayWork(d,FALSE) || ReadAcquire64(&d->Queued)!=d->IdleSequence)) {
            r->Status=STATUS_DEVICE_BUSY;return FALSE;
        }
        r->Sync=Read(d,d->Intf+0x288);r->Auto=Read(d,d->Intf+0x2b4);
        if(!TimingValid(r->Sync,r->Auto)){r->Status=STATUS_DEVICE_NOT_READY;return FALSE;}
        if(r->Idle)InterlockedExchange(&d->Changing,1);
        Write(d,d->Intf+0x288,r->Sync&~(1u<<20));Write(d,d->Intf+0x2b4,r->Auto&~(1u<<31));
        if(r->Idle) {
            d->SavedSync=r->Sync;d->SavedAuto=r->Auto;
            InterlockedExchange(&d->LtpoIdle,1);
            if(d->Vsync)SetPoll(d,GpuNow()+d->Period);
        }
        UpdateDpuIrq(d);
    } else {
        if(r->Hz && NT_SUCCESS(r->Status)) {
            r->Sync=(r->Sync&~0x7ffffu)|(d->VsyncHz/((d->Adapter->DisplayInfo.Height+102)*r->Hz));
            d->Period=10000000ULL/r->Hz;InterlockedExchange(&d->Adapter->RefreshRate,r->Hz);
        }
        Write(d,d->Intf+0x2b4,r->Auto);Write(d,d->Intf+0x288,r->Sync);
        d->SavedSync=r->Sync;d->SavedAuto=r->Auto;
        d->AutoRefresh=r->Auto&(1u<<31);d->LastEdge=d->LastSample=0;
        if(r->Idle)InterlockedExchange(&d->LtpoIdle,0);
        InterlockedExchange(&d->Changing,0);
        UpdateDpuIrq(d);
        if(d->Vsync || HasDisplayWork(d,FALSE))SetPoll(d,GpuNow()+10000);
    }
    KeMemoryBarrier();return TRUE;
}
static NTSTATUS SyncRefresh(A830_ADAPTER *a,REFRESH_ACCESS *access) {
    KIRQL old;BOOLEAN result=FALSE;
    KeAcquireSpinLock(&a->QueueLock,&old);
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,RefreshAccess,access,0,&result);
    KeReleaseSpinLock(&a->QueueLock,old);
    if(NT_SUCCESS(status) && !result)
        status=NT_SUCCESS(access->Status)?STATUS_DEVICE_NOT_READY:access->Status;
    return status;
}
#define MDP_RCG 0x8150u
#define MDP_CFG 0x8154u
#define MDP_FULL 5u
#define MDP_LOW 6u
static ULONG ClockReg(A830_DPU *d,ULONG reg) {
    return READ_REGISTER_ULONG((PULONG)(d->Dispcc+reg));
}
static BOOLEAN SetMdpDivider(A830_DPU *d,ULONG cfg) {
    if(!NT_SUCCESS(GpuPoll(d->Dispcc,MDP_RCG,1,0,500)))return FALSE;
    WRITE_REGISTER_ULONG((PULONG)(d->Dispcc+MDP_CFG),cfg);
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG((PULONG)(d->Dispcc+MDP_RCG),ClockReg(d,MDP_RCG)|1u);
    return NT_SUCCESS(GpuPoll(d->Dispcc,MDP_RCG,1,0,500)) && ClockReg(d,MDP_CFG)==cfg;
}
static NTSTATUS MdpRate(A830_DPU *d,ULONG divider) {
    if(!d->MdpConfig || (d->MdpDisabled && d->MdpDivider==MDP_FULL))return STATUS_SUCCESS;
    ULONG original=d->MdpConfig;
    ULONG current=ClockReg(d,MDP_CFG);
    if(current!=((original&~31u)|d->MdpDivider)){
        d->MdpDisabled=1;
        if(current!=original)return STATUS_DEVICE_CONFIGURATION_ERROR;
        d->MdpDivider=MDP_FULL;
    }
    if(d->MdpDisabled || (ClockReg(d,0x10)&0xffffu)!=52 || ClockReg(d,0x14)!=0xa800u ||
       (Read(d,0x14)&0x55000000u)) {
        d->MdpDisabled=1;divider=MDP_FULL;
    }
    if(divider==d->MdpDivider)return STATUS_SUCCESS;
    if(SetMdpDivider(d,(original&~31u)|divider)){
        d->MdpDivider=divider;
        return STATUS_SUCCESS;
    }
    d->MdpDisabled=1;
    if(!SetMdpDivider(d,original))return STATUS_IO_TIMEOUT;
    d->MdpDivider=MDP_FULL;
    return STATUS_SUCCESS;
}
static BOOLEAN MdpNeedsRestore(const A830_DPU *d) {
    return d->MdpConfig && d->MdpDisabled && d->MdpDivider!=MDP_FULL;
}
static ULONG ActiveDivider(ULONG hz) {
    return hz==60 || hz==72?MDP_LOW:MDP_FULL;
}
NTSTATUS A830DpuResume(A830_ADAPTER *a) {
    A830_DPU *d=a->Dpu;
    if(!d || !d->LtpoIdle)return STATUS_SUCCESS;

    ULONG hz=A830RefreshRate(a);
    NTSTATUS status=hz==72?A830PanelRefresh(hz):A830PanelMinRefresh(hz,0);
    if(!NT_SUCCESS(status))status=A830PanelRefresh(hz);
    if(!NT_SUCCESS(status))return status;

    REFRESH_ACCESS access={.Dpu=d,.Sync=d->SavedSync,.Auto=d->SavedAuto,.Resume=TRUE,.Idle=TRUE};
    status=SyncRefresh(a,&access);
    if(NT_SUCCESS(status)) {
        d->IdleDue=0;
        d->IdleStep=0;
    }
    return status;
}
static NTSTATUS SetRefresh(A830_ADAPTER *a,ULONG hz);
static ULONG RequestedRate(const A830_ADAPTER *a) {
    ULONG hz=ReadAcquire(&a->ModeHz);
    return hz==120 && ReadAcquire(&a->HalfRate)?60:hz;
}
static ULONGLONG LtpoWork(A830_ADAPTER *a) {
    A830_DPU *fast=a->Dpu;
    if(!fast || !fast->Enabled || fast->Stopping || a->Stopping)return 0;
    if(!ReadAcquire(&fast->LtpoIdle) && !HasDisplayWork(fast,FALSE) &&
       ReadAcquire64(&fast->Queued)==fast->IdleSequence && fast->IdleDue &&
       A830RefreshRate(a)==RequestedRate(a) && !MdpNeedsRestore(fast) &&
       a->PanelOn && a->MonitorOn && a->AdapterOn && a->PanelBrightness && !a->BrightnessQueued) {
        if(fast->IdleDue==MAXULONGLONG)return 0;
        ULONGLONG now=KeQueryInterruptTime();
        if(now<fast->IdleDue)return fast->IdleDue;
    }
    ULONGLONG due=0;
    LockPanel(a);
    A830_DPU *d=a->Dpu;
    if(!d || !d->Enabled || d->Stopping || a->Stopping)goto done;

    ULONG hz=A830RefreshRate(a);
    LONG64 sequence=ReadAcquire64(&d->Queued);
    BOOLEAN newFrame=sequence!=d->IdleSequence;
    if(newFrame) {
        d->IdleSequence=sequence;
        d->IdleDue=0;
    }
    if((HasDisplayWork(d,FALSE) && !MdpNeedsRestore(d)) || (newFrame && d->LtpoIdle) || !a->PanelOn || !a->MonitorOn ||
       !a->AdapterOn || !a->PanelBrightness || a->BrightnessQueued) {
        d->IdleDue=0;
        NTSTATUS status=A830DpuResume(a);
        if(!NT_SUCCESS(status))A830SetFailure(a,status);
        goto done;
    }
    ULONG target=RequestedRate(a);
    if(MdpNeedsRestore(d) && !d->LtpoIdle){
        if(d->TransactionState || !NT_SUCCESS(SetRefresh(a,hz)))due=KeQueryInterruptTime()+100000;
        goto done;
    }
    if(hz!=target && !a->AodActive && !a->DisplayBlanked && !d->LtpoIdle &&
       NT_SUCCESS(SetRefresh(a,target)))hz=target;
    if(d->IdleStep==A830_LTPO_LAST_STEP || d->IdleDue==MAXULONGLONG)goto done;

    ULONGLONG now=KeQueryInterruptTime();
    if(!d->IdleDue)d->IdleDue=now+10000000;
    if(now<d->IdleDue){due=d->IdleDue;goto done;}

    if(!d->LtpoIdle) {
        REFRESH_ACCESS access={.Dpu=d,.Idle=TRUE};
        NTSTATUS status=SyncRefresh(a,&access);
        if(!NT_SUCCESS(status)) {
            d->IdleDue=status==STATUS_DEVICE_BUSY?0:MAXULONGLONG;
            goto done;
        }
        d->IdleStep=hz==60?1:0;

        ULONGLONG end=GpuNow()+2000000;
        LARGE_INTEGER pause={.QuadPart=-10000};
        for(;;) {
            ULONG line=WriteLine(d);
            if(HasDisplayWork(d,FALSE) || GpuNow()>=end)goto restore;
            if(!line || line>=a->DisplayInfo.Height)break;
            KeDelayExecutionThread(KernelMode,FALSE,&pause);
        }
        if(hz==72 && !NT_SUCCESS(A830PanelRefresh(120)))goto restore;
    }
    if(NT_SUCCESS(A830PanelMinRefresh(hz==72?120:hz,d->IdleStep+1))) {
        if(++d->IdleStep<A830_LTPO_LAST_STEP)
            due=d->IdleDue=KeQueryInterruptTime()+20000000;
        goto done;
    }
restore:
    {
        NTSTATUS status=A830DpuResume(a);
        d->IdleDue=MAXULONGLONG;
        if(!NT_SUCCESS(status))A830SetFailure(a,status);
    }
done:
    UnlockPanel(a);
    return due;
}
NTSTATUS A830DpuSetRefresh(PVOID context,ULONG hz) {
    A830_ADAPTER *a=context;
    if(hz!=60 && hz!=72 && hz!=90 && hz!=120)return STATUS_INVALID_PARAMETER;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    LockPanel(a);
    NTSTATUS status=SetRefresh(a,hz);
    if(NT_SUCCESS(status)){
        InterlockedExchange(&a->ModeHz,hz);
        InterlockedExchange(&a->HalfRate,0);
    }
    UnlockPanel(a);return status;
}
static NTSTATUS SetRefresh(A830_ADAPTER *a,ULONG hz) {
    NTSTATUS status=A830DpuResume(a);
    if(!NT_SUCCESS(status))return status;
    A830_DPU *d=NULL;KIRQL old;
    ULONGLONG end=GpuNow()+2000000;LARGE_INTEGER delay;delay.QuadPart=-10000;
    do {
        KeAcquireSpinLock(&a->QueueLock,&old);d=a->Dpu;
        if(!d || !d->Enabled || d->Stopping || !d->VsyncHz){status=hz==120?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;d=NULL;}
        else if(A830RefreshRate(a)==hz && !MdpNeedsRestore(d)){status=STATUS_SUCCESS;d=NULL;}
        else if(!d->Changing && (!d->TransactionState || d->TransactionState==4)) {
            InterlockedExchange(&d->Changing,1);status=STATUS_SUCCESS;
        } else {d=NULL;status=STATUS_DEVICE_BUSY;}
        KeReleaseSpinLock(&a->QueueLock,old);
        if(status!=STATUS_DEVICE_BUSY)break;
        KeDelayExecutionThread(KernelMode,FALSE,&delay);
    } while(GpuNow()<end);
    if(d) {
        ULONG previous=A830RefreshRate(a);
        REFRESH_ACCESS r={.Dpu=d,.Hz=hz};
        status=SyncRefresh(a,&r);
        if(NT_SUCCESS(status)) {
            end=GpuNow()+2000000;
            while(GpuNow()<end){
                ULONG line=WriteLine(d);
                if(!line || line>=a->DisplayInfo.Height)break;
                KeDelayExecutionThread(KernelMode,FALSE,&delay);
            }
            if(GpuNow()>=end)status=STATUS_IO_TIMEOUT;
            else {
                status=MdpRate(d,ActiveDivider(hz));
                if(NT_SUCCESS(status) && previous!=hz)status=A830PanelRefresh(hz);
                if(!NT_SUCCESS(status)) {
                    NTSTATUS restored=MdpRate(d,MDP_FULL);
                    if(NT_SUCCESS(restored))restored=A830PanelRefresh(previous);
                    if(!NT_SUCCESS(restored)){A830SetFailure(a,restored);status=restored;}
                }
            }
            r.Status=status;r.Resume=TRUE;
            NTSTATUS resumed=SyncRefresh(a,&r);
            if(!NT_SUCCESS(resumed))status=resumed;
        } else InterlockedExchange(&d->Changing,0);
        A830WakeDisplay(a);
    }
    return status;
}
BOOLEAN A830DpuCanRefresh(PVOID context) {
    A830_ADAPTER *a=context;KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    BOOLEAN ready=d && d->Enabled && !d->Stopping && d->VsyncHz;
    KeReleaseSpinLock(&a->QueueLock,old);return ready;
}
static ULONG TxFrame(A830_DPU *d) {return Read(d,d->FrameCounter);}
static VOID RecoverTiming(A830_DPU *d) {
    ULONG te=Read(d,d->Intf+0x284),domain=READ_REGISTER_ULONG((PULONG)(d->Dispcc+0x9004));
    d->PreviousScanDone=FALSE;
    if(!TimingValid(d->SavedSync,d->SavedAuto) || !d->Adapter->PanelOn ||
       !d->Adapter->AdapterOn || !d->Adapter->MonitorOn || te==MAXULONG || domain==MAXULONG ||
       !(te&1) || !(domain&(1u<<16)))return;
    ULONG frame=TxFrame(d);
    Write(d,d->Intf+0x2b4,d->SavedAuto);Write(d,d->Intf+0x288,d->SavedSync);KeMemoryBarrier();
    if(!TimingValid(Read(d,d->Intf+0x288),Read(d,d->Intf+0x2b4)))return;
    if(d->TransactionState==2)d->TransactionFrame=frame;
}
static VOID Flush(A830_DPU *d) {
    KeMemoryBarrier();
    for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x18,d->Ctls[i].Mask);

    if(!d->AutoRefresh)for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x1c,1);
}
static BOOLEAN FlushComplete(A830_DPU *d) {
    for(ULONG i=0;i<d->CtlCount;i++)if(Read(d,d->Ctls[i].Base+0x18)&(d->Ctls[i].Mask|d->OverlayFlush))return FALSE;
    return TRUE;
}
static VOID RestoreTransaction(A830_DPU *d) {
    if(!d->TransactionGated)return;

    Write(d,d->Intf+0x2b4,d->TransactionAuto);
    Write(d,d->Intf+0x288,d->TransactionSync);KeMemoryBarrier();
    d->TransactionGated=FALSE;
}
static VOID ClearTransaction(A830_DPU *d) {
    d->PreviousScanDone=FALSE;
    d->OverlayFlush=0;RtlZeroMemory(&d->TransactionOverlay,sizeof(d->TransactionOverlay));
    InterlockedExchange64(&d->TransactionPhysical,0);d->TransactionState=0;
    d->TxDoneSeen=0;d->PpDoneSeen=0;
}
BOOLEAN A830DpuRestart(PVOID context) {
    A830_ADAPTER *a=context;
    A830_DPU *d=a->Dpu;
    if(!d || !d->Enabled || d->Stopping)return TRUE;
    InterlockedExchange(&d->IrqActive,0);
    d->IrqLost=FALSE;d->IrqSince=GpuNow();
    if(d->TransactionState==4) {
        InterlockedIncrement64(&d->OwnershipSequence);
        ClearTransaction(d);
        InterlockedIncrement64(&d->OwnershipSequence);
        UpdateDpuIrq(d);
    }
    if(d->Vsync || HasDisplayWork(d,TRUE)){
        InterlockedExchange(&d->Kick,1);
        A830WakeDisplay(a);
    }
    return TRUE;
}
static VOID CompleteTransaction(A830_DPU *d) {
    d->ActiveHdr=d->TransactionHdr;
    d->AodProgrammed=d->TransactionAod;
    InterlockedIncrement64(&d->OwnershipSequence);
    InterlockedExchange64((volatile LONG64 *)&d->Adapter->ScanoutAddress,(LONG64)d->TransactionAddress);
    InterlockedExchange64((volatile LONG64 *)&d->Adapter->ScanoutPresentId,(LONG64)d->TransactionPresentId);
    InterlockedExchange64(&d->ActivePhysical,ReadAcquire64(&d->TransactionPhysical));
    d->Adapter->LatchedBaseLayer=d->TransactionBaseLayer;
    d->ActiveScaled=d->TransactionScaled;
    d->ActiveOverlay=d->TransactionOverlay;d->Adapter->OverlayPresentId=d->ActiveOverlay.PresentId;
    if(d->OverlayFlush){
        BOOLEAN filled=!d->TransactionAod && d->GuideLayer.Physical && d->ActiveOverlay.Physical==FillAddress(d) &&
            d->OverlayMask==1 && (Read(d,d->Ctls[0].Base+0x12c)&1) &&
            Read(d,DPU_DMA0_BASE+0x14)==(ULONG)d->ActiveOverlay.Physical;
        for(ULONG i=0;filled && i<2;i++)
            filled=(Read(d,d->OverlayHalves[i].Mixer+0x224)&0xffff)==DPU_DMA0_SOURCE;
        InterlockedExchange(&d->Adapter->FingerFillLatched,filled);
    }
    InterlockedExchange64(&d->Applied,d->TransactionSequence);
    ClearTransaction(d);
    InterlockedExchange(&d->AodFramePending,0);
    InterlockedIncrement64(&d->OwnershipSequence);
    UpdateDpuIrq(d);

    InterlockedExchange(&d->WakeNeeded,1);
}
static VOID FailTransaction(A830_DPU *d,NTSTATUS status) {
    d->TransactionState=4;
    UpdateDpuIrq(d);
    RestoreTransaction(d);
    A830SetFailure(d->Adapter,status);InterlockedExchange(&d->WakeNeeded,1);
}

static BOOLEAN OverlayAddressOnly(A830_DPU *d) {
    if(d->OverlayMask!=1 || d->CtlCount!=1 || !ReadAcquire64(&d->Applied) || d->AodPhysical ||
       d->AodProgrammed || d->AodFramePending || d->GuideOn || d->SplitHeight || d->PendingHdr!=d->ActiveHdr ||
       d->PendingPitch!=d->TransactionPitch || d->PendingFormat!=d->TransactionFormat ||
       (ULONG)d->Adapter->RequestedBaseLayer!=d->Adapter->LatchedBaseLayer ||
       !d->PendingOverlay.Physical || !SameLayout(&d->PendingOverlay,&d->ActiveOverlay) ||
       !SameLayout(&d->PendingScaled,&d->ActiveScaled))return FALSE;
    if(d->PendingScaled.Physical)
        return d->ScaledPrimaryProgrammed && d->PendingScaled.Physical!=d->ActiveScaled.Physical &&
            d->PendingOverlay.Physical==d->ActiveOverlay.Physical;
    return ReadAcquire64(&d->PendingPhysical)==ReadAcquire64(&d->ActivePhysical) &&
        d->PendingAddress==d->Adapter->ScanoutAddress && d->PendingPresentId==d->Adapter->ScanoutPresentId &&
        d->PendingOverlay.Physical!=d->ActiveOverlay.Physical;
}
static BOOLEAN AdvanceTransaction(PVOID context) {
    A830_DPU *d=context;
    if(d->Stopping || d->Changing || !d->Enabled || d->TransactionState==4)return TRUE;
    if(d->TransactionState==2) {
        ULONG sync=Read(d,d->Intf+0x288),autorefresh=Read(d,d->Intf+0x2b4);
        if(!TimingValid(sync,autorefresh)) {
            RecoverTiming(d);return TRUE;
        }
        ULONG rawEvent=Read(d,d->Intf+0x804)&1u;
        if(rawEvent){d->TxDoneSeen|=rawEvent;Write(d,d->Intf+0x808,rawEvent);}
        ULONG rawDone=Read(d,0x14)&d->PpMask;
        if(rawDone){d->PpDoneSeen|=rawDone;Write(d,0x18,rawDone);}
        if(!(d->TxDoneSeen&1u) || (!(d->PpDoneSeen&d->PpMask) && !d->PreviousScanDone) ||
           TxFrame(d)==d->TransactionFrame || !FlushComplete(d)){
            UpdateDpuIrq(d);
            return TRUE;
        }
        CompleteTransaction(d);
    }
    LONG64 sequence=ReadAcquire64(&d->Queued);
    if(sequence&1)return TRUE;
    if(!d->TransactionState) {
        if(!d->AodFramePending && sequence<=ReadAcquire64(&d->Applied))return TRUE;
        d->TransactionSync=Read(d,d->Intf+0x288);d->TransactionAuto=Read(d,d->Intf+0x2b4);
        if(!TimingValid(d->TransactionSync,d->TransactionAuto)) {
            RecoverTiming(d);return TRUE;
        }
        d->SavedSync=d->TransactionSync;d->SavedAuto=d->TransactionAuto;
        d->TransactionState=1;d->LineTime=0;d->TxDoneSeen=0;d->PpDoneSeen=0;
        UpdateDpuIrq(d);
    }
    ULONG line=WriteLine(d);
    BOOLEAN active=line>0 && line<d->Adapter->DisplayInfo.Height;
    if(!d->TransactionGated && (!OverlayAddressOnly(d) || (active && (d->TxDoneSeen || d->PpDoneSeen)))) {
        d->TransactionGated=TRUE;
        Write(d,d->Intf+0x288,d->TransactionSync&~(1u<<20));
        Write(d,d->Intf+0x2b4,d->TransactionAuto&~(1u<<31));KeMemoryBarrier();
        if((Read(d,d->Intf+0x288)&(1u<<20)) || (Read(d,d->Intf+0x2b4)&(1u<<31))) {
            FailTransaction(d,STATUS_IO_DEVICE_ERROR);return TRUE;
        }
        line=WriteLine(d);
        active=line>0 && line<d->Adapter->DisplayInfo.Height;
    }
    BOOLEAN addressOnly=!d->TransactionGated;
    ULONGLONG now=GpuNow(),step=PollStep(d);d->TransactionWait=2000;
    if(active && d->LineTime && line>d->Line && now-d->LineTime<=d->Period) {
        ULONGLONG remaining=(d->Adapter->DisplayInfo.Height-line)*(now-d->LineTime)/(line-d->Line);
        d->TransactionWait=remaining>step*4?min(remaining/2,d->Period/8):step;
    }
    d->Line=line;d->LineTime=active?now:0;
    if(active)return TRUE;
    d->PreviousScanDone=d->TransactionGated && line==d->Adapter->DisplayInfo.Height &&
        (d->PpDoneSeen&d->PpMask) && d->Vsync && d->IrqActive && !d->IrqLost &&
        d->CtlCount==1 && d->OverlayMask==3 && d->SplitHeight && !d->AodPhysical &&
        !d->AodProgrammed && !d->AodFramePending && !d->GuideOn && d->PendingHdr==d->ActiveHdr &&
        (ULONG)d->Adapter->RequestedBaseLayer==d->Adapter->LatchedBaseLayer &&
        d->PendingPitch==d->TransactionPitch && d->PendingFormat==d->TransactionFormat &&
        SplitPrimary(d,&d->PendingScaled) && SameGeometry(&d->PendingScaled,&d->SplitLayout) &&
        SameLayout(&d->PendingOverlay,&d->ActiveOverlay) &&
        d->PendingOverlay.Physical==d->ActiveOverlay.Physical;
    d->TransactionAod=d->AodPhysical!=0;
    InterlockedIncrement64(&d->OwnershipSequence);
    d->TransactionSequence=sequence;d->TransactionAddress=d->PendingAddress;
    d->TransactionPresentId=d->PendingPresentId;
    d->TransactionBaseLayer=(ULONG)d->Adapter->RequestedBaseLayer;
    d->TransactionOverlay=d->PendingOverlay;
    LONG guide=ReadAcquire(&d->GuideOn);
    if(!d->TransactionAod && !d->TransactionOverlay.Physical && guide){
        d->TransactionOverlay=d->GuideLayer;
        if(guide==2 && (ULONGLONG)ReadAcquire64(&d->Adapter->FingerFillUntil)>KeQueryInterruptTime())
            d->TransactionOverlay.Physical=FillAddress(d);
    }
    d->TransactionScaled=d->PendingScaled;
    if(SplitPrimary(d,&d->TransactionScaled))d->TransactionScaled.Physical=0;
    d->TransactionHdr=!d->TransactionAod && d->PendingHdr;
    A830_ADAPTER *a=d->Adapter;
    d->TransactionPitch=d->TransactionAod?a->DisplayInfo.Pitch:d->PendingPitch;
    d->TransactionFormat=d->TransactionAod?a->DisplayInfo.ColorFormat:d->PendingFormat;
    InterlockedExchange64(&d->TransactionPhysical,ReadAcquire64(&d->PendingPhysical));
    InterlockedIncrement64(&d->OwnershipSequence);
    Write(d,d->Intf+0x808,1);Write(d,0x18,d->PpMask);KeMemoryBarrier();
    d->TxDoneSeen=0;d->PpDoneSeen=0;
    if((Read(d,d->Intf+0x804)&1) || (Read(d,0x14)&d->PpMask)) {
        FailTransaction(d,STATUS_IO_DEVICE_ERROR);return TRUE;
    }
    ULONGLONG physical=d->TransactionAod?d->AodPhysical:(ULONGLONG)ReadAcquire64(&d->TransactionPhysical);

    if(!addressOnly)SetSplitLayout(d,!d->TransactionAod && !d->TransactionScaled.Physical && d->TransactionScaled.Height?&d->TransactionScaled:NULL);
    for(ULONG i=0;!addressOnly && (d->TransactionAod || !d->TransactionScaled.Physical) && i<d->PipeCount;i++) {
        DPU_PIPE *p=d->Pipes+i;
        if(p->OffsetPitch!=d->Adapter->DisplayInfo.Pitch){p->OffsetPitch=d->Adapter->DisplayInfo.Pitch;p->Row=p->Offset/p->OffsetPitch;p->Column=p->Offset%p->OffsetPitch;}
        Write(d,p->Base+0x14,d->SplitHeight?(ULONG)physical:(ULONG)physical+p->Row*d->TransactionPitch+p->Column*(d->TransactionFormat==D3DDDIFMT_A16B16G16R16F?2u:1u));
        Write(d,p->Base+0x24,(p->OriginalStride&0xffff0000u)|d->TransactionPitch);
        if(p->Format!=d->TransactionFormat) {
            SetFormat(d,p->Base,d->TransactionFormat,FALSE,p);p->Format=d->TransactionFormat;
        }
        SetColor(d,p->Base,&p->Color,d->TransactionHdr,d->TransactionFormat,d->TransactionAod?0:d->TransactionScaled.WhiteLevel,FALSE);
    }

    if(!d->TransactionAod || !d->AodProgrammed) {
        A830_OVERLAY disabled={0};
        ProgramOverlay(d,d->TransactionAod?&disabled:&d->TransactionOverlay,
            d->TransactionAod?&disabled:&d->TransactionScaled);
    }
    KeMemoryBarrier();
    for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x18,(addressOnly?0u:d->Ctls[i].Mask)|d->OverlayFlush);
    d->TransactionFrame=TxFrame(d);RestoreTransaction(d);d->TransactionState=2;d->LineTime=0;
    UpdateDpuIrq(d);
    return TRUE;
}
BOOLEAN A830DpuInterrupt(PVOID context) {
    A830_ADAPTER *a=context;
    A830_DPU *d=a->Dpu;
    if(!d || !d->Enabled || d->Stopping || !d->Registers || !d->Intf)return FALSE;
    ULONG tearMask=d->IrqTearMask,mdpMask=d->IrqMdpMask;
    if(!tearMask && !mdpMask)return FALSE;
    ULONG tear=tearMask?(Read(d,d->Intf+0x804)&tearMask):0;
    ULONG mdp=mdpMask?(Read(d,0x14)&mdpMask):0;
    if(!tear && !mdp)return FALSE;
    if((tear&8u) && d->MdpConfig && d->MdpDivider!=MDP_FULL && !d->MdpDisabled &&
       (Read(d,0x14)&0x55000000u)){
        InterlockedExchange(&d->MdpDisabled,1);
        InterlockedExchange(&d->WakeNeeded,1);
    }
    if(tear)Write(d,d->Intf+0x808,tear);
    if(mdp)Write(d,0x18,mdp);
    if(tear&1u)d->TxDoneSeen|=1u;
    if(mdp&d->PpMask)d->PpDoneSeen|=mdp&d->PpMask;
    if(HasDisplayWork(d,TRUE))
        AdvanceTransaction(d);
    if((tear&8u) && d->Vsync && !d->LtpoIdle && !d->Stopping) {
        d->IrqSince=d->LastEdge=GpuNow();
        InterlockedExchange(&d->IrqActive,1);
        d->IrqLost=FALSE;
        A830NotifyVsync(a);
    }
    UpdateDpuIrq(d);
    if(InterlockedExchange(&d->WakeNeeded,0))A830WakeDisplay(a);
    return TRUE;
}
typedef struct {
    A830_DPU *Dpu;
    ULONGLONG Physical;
} DPU_AOD_FRAME;

static BOOLEAN QueueAod(PVOID context) {
    DPU_AOD_FRAME *frame=context;
    A830_DPU *d=frame->Dpu;
    if(d->TransactionState || d->AodFramePending || d->Changing || !ReadAcquire64(&d->PendingPhysical))
        return FALSE;
    d->AodPhysical=frame->Physical;
    InterlockedExchange(&d->AodFramePending,1);
    return AdvanceTransaction(d);
}

GPU_BO *A830DpuAodBackBuffer(A830_ADAPTER *a) {
    KIRQL old;
    GPU_BO *buffer=NULL;
    KeAcquireSpinLock(&a->QueueLock,&old);
    A830_DPU *d=a->Dpu;
    if(d && d->Enabled && !d->Stopping && !d->AodFramePending && d->TransactionState!=4)
        buffer=&a->AodBuffers[d->AodPhysical==a->AodBuffers[0].Physical && a->AodBuffers[1].Mdl];
    KeReleaseSpinLock(&a->QueueLock,old);
    return buffer;
}

NTSTATUS A830DpuAodFrame(A830_ADAPTER *a,ULONGLONG physical) {
    A830_DPU *d=a->Dpu;
    if(!d || !d->Enabled || d->Stopping)return STATUS_DEVICE_NOT_READY;

    DPU_AOD_FRAME frame={d,physical};
    ULONGLONG end=GpuNow()+2000000;
    LARGE_INTEGER pause={.QuadPart=-10000};
    do {
        BOOLEAN queued=FALSE;
        KIRQL old;
        KeAcquireSpinLock(&a->QueueLock,&old);
        NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,QueueAod,&frame,0,&queued);
        SetPoll(d,GpuNow()+2000);
        KeReleaseSpinLock(&a->QueueLock,old);
        if(!NT_SUCCESS(status))return status;
        if(queued) {
            while(ReadAcquire(&d->AodFramePending) && d->TransactionState!=4 && GpuNow()<end)
                KeDelayExecutionThread(KernelMode,FALSE,&pause);
            return ReadAcquire(&d->AodFramePending)?STATUS_IO_TIMEOUT:STATUS_SUCCESS;
        }
        if(d->TransactionState==4)return STATUS_DEVICE_NOT_READY;
        KeDelayExecutionThread(KernelMode,FALSE,&pause);
    } while(GpuNow()<end);
    return STATUS_DEVICE_BUSY;
}

static BOOLEAN NotifyIdleVsync(PVOID context) {
    A830_DPU *d=context;
    if(d->LtpoIdle && d->Vsync && !d->Stopping)A830NotifyVsync(d->Adapter);
    return TRUE;
}
static BOOLEAN CheckVsync(PVOID context) {
    A830_DPU *d=context;
    if(!d->Vsync || d->Stopping || d->Changing || d->LtpoIdle || d->TransactionState==4)return TRUE;
    ULONGLONG now=GpuNow();
    if(!d->Adapter->PanelOn || !d->Adapter->MonitorOn || !d->Adapter->AdapterOn){
        d->IrqSince=now;return TRUE;
    }
    if(!d->IrqLost && now>=d->IrqSince+DPU_IRQ_LIMIT) {
        d->IrqLost=TRUE;
        InterlockedExchange(&d->IrqActive,0);
        d->IrqTearMask=d->IrqMdpMask=MAXULONG;
        UpdateDpuIrq(d);
    }
    if(d->IrqActive)return TRUE;
    ULONGLONG gap=d->LastSample?now-d->LastSample:0;d->LastSample=now;
    BOOLEAN edge=(Read(d,d->Intf+0x804)&8)!=0;
    if(edge) {
        Write(d,d->Intf+0x808,8);
        if(gap>d->Period*3/2)d->LastEdge=0;
        else if(gap && gap<=d->Period/4) {
            SampleEdge(d,now-gap/2);d->EdgeError=gap/2;
        }
        else if(!d->LastEdge)d->LastEdge=now;
        d->PollBegin=now;
        A830NotifyVsync(d->Adapter);
    }
    return TRUE;
}
static VOID Poll(PEX_TIMER timer,PVOID context) {
    A830_DPU *d=context;UNREFERENCED_PARAMETER(timer);
    KIRQL old;KeAcquireSpinLock(&d->Adapter->QueueLock,&old);
    ULONGLONG due=d->PollDue;d->PollDue=0;
    if(d->LtpoIdle && !d->Stopping && d->Enabled && d->Vsync) {
        RunDisplayCallback(d->Adapter,NotifyIdleVsync,d);
        SetPoll(d,GpuNow()+d->Period);
        KeReleaseSpinLock(&d->Adapter->QueueLock,old);
        return;
    }
    KeReleaseSpinLock(&d->Adapter->QueueLock,old);
    if(d->Stopping || d->Changing || !d->Enabled || d->TransactionState==4)return;
    ULONGLONG now=GpuNow(),late=due && now>due?now-due:0;
    d->TimerLate=max(min(late,d->Period/4),d->TimerLate-d->TimerLate/32);
    if(HasDisplayWork(d,TRUE))RunDisplayCallback(d->Adapter,AdvanceTransaction,d);
    if(InterlockedExchange(&d->WakeNeeded,0))KeSetEvent(&d->Adapter->Wake,IO_NO_INCREMENT,FALSE);
    if(d->TransactionState==4)return;
    if(d->Vsync && (!ReadAcquire(&d->IrqActive) || now>=d->IrqSince+DPU_IRQ_LIMIT))
        RunDisplayCallback(d->Adapter,CheckVsync,d);
    if(ReadAcquire(&d->IrqActive) && !d->LtpoIdle) {
        BOOLEAN pending=HasDisplayWork(d,TRUE);
        if(!pending && !d->Vsync)return;
        KeAcquireSpinLock(&d->Adapter->QueueLock,&old);SetPoll(d,GpuNow()+(pending?200000:DPU_IRQ_LIMIT));
        KeReleaseSpinLock(&d->Adapter->QueueLock,old);
        return;
    }
    if(!d->Vsync && !HasDisplayWork(d,TRUE))return;
    now=GpuNow();ULONGLONG step=PollStep(d),guard=step*2,wait=d->LastEdge?step:2000;
    if(d->LastEdge) {
        ULONGLONG elapsed=d->PollBegin==d->LastSample?now-d->LastEdge:d->PollBegin-d->LastEdge+d->Period/2;
        ULONGLONG next=d->LastEdge+(elapsed/d->Period+1)*d->Period;
        ULONGLONG lead=d->EdgeError+(d->TimerLate<guard?guard-d->TimerLate:0);
        if(next>now)wait=next-now>lead?next-now-lead:step;
    }
    if((!d->Vsync && d->Applied==InterlockedCompareExchange64(&d->Queued,0,0)) ||
       now-d->PollBegin>d->Period*2)wait=100000;
    else if(d->LastEdge && now-d->LastEdge>d->Period*32)wait=min(wait,2000);
    if(d->TransactionState)wait=min(wait,d->TransactionWait);
    else if(d->AodFramePending || FrameQueued(d))wait=min(wait,2000);
    KeAcquireSpinLock(&d->Adapter->QueueLock,&old);SetPoll(d,now+wait);
    KeReleaseSpinLock(&d->Adapter->QueueLock,old);
}
static NTSTATUS Translation(A830_DPU *d) {
    if(!TranslationProved(d->Adapter))return STATUS_NOT_SUPPORTED;

    for(ULONG i=0;i<2;i++) {
        ULONG slot=Platform.Slots[i];if(slot>=128)return STATUS_NOT_SUPPORTED;
        ULONG smr=READ_REGISTER_ULONG((PULONG)(d->Smmu+0x800+slot*4));
        ULONG value=READ_REGISTER_ULONG((PULONG)(d->Smmu+0xc00+slot*4));
        if(smr!=Platform.Smr[i] || value!=Platform.S2cr[i])return STATUS_DEVICE_CONFIGURATION_ERROR;
        if(((value>>16)&3u)==0) {
            ULONG bank=value&255u,shift=(Platform.SmmuId1&0x80000000u)?16u:12u;
            ULONG pages=1u<<(((Platform.SmmuId1>>28)&7u)+1),sctlr=0,cbar=0;
            NTSTATUS status=ReadPlatform(0x15000000ULL+((ULONGLONG)(pages+bank)<<shift),&sctlr);
            if(NT_SUCCESS(status))status=ReadPlatform(0x15000000ULL+(1ULL<<shift)+bank*4,&cbar);
            if(!NT_SUCCESS(status))return status;
            if(sctlr!=Platform.Sctlr[i] || cbar!=Platform.Cbar[i])return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
    }
    return STATUS_SUCCESS;
}
static NTSTATUS Start(A830_ADAPTER *a) {

    if(a->Dpu)return STATUS_NOT_SUPPORTED;
    if(!TranslationProved(a))return STATUS_DEVICE_NOT_READY;
    if(!QcomGpuScanoutBlankPhysical(a))return STATUS_INSUFFICIENT_RESOURCES;
    A830_DPU *d=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*d),GPU_TAG);
    if(!d)return STATUS_INSUFFICIENT_RESOURCES;
    d->Adapter=a;d->Period=10000000ULL/A830RefreshRate(a);d->EdgeError=10000;a->Dpu=d;
    NTSTATUS status=Clocks(d);if(!NT_SUCCESS(status))goto failed;
    if(Platform.HwVersion==0xc0000000u && ClockReg(d,MDP_CFG)==0x100105u &&
       ClockReg(d,MDP_RCG)==0 && (ClockReg(d,0x10)&0xffffu)==52 && ClockReg(d,0x14)==0xa800u){
        d->MdpConfig=0x100105u;d->MdpDivider=MDP_FULL;
    }
    if((READ_REGISTER_ULONG((PULONG)(d->Dispcc+0x816c))&0x71fu)<=1)d->VsyncHz=19200000;

    if(!TranslationProved(a)){status=STATUS_NOT_SUPPORTED;goto failed;}
    PHYSICAL_ADDRESS p;p.QuadPart=0xae01000;
    d->Registers=MmMapIoSpaceEx(p,DPU_REGISTER_BYTES,PAGE_READWRITE|PAGE_NOCACHE);
    p.QuadPart=0x15000000;d->Smmu=MmMapIoSpaceEx(p,0x1000,PAGE_READONLY|PAGE_NOCACHE);
    if(!d->Registers || !d->Smmu){status=STATUS_INSUFFICIENT_RESOURCES;goto failed;}
    status=Translation(d);if(!NT_SUCCESS(status))goto failed;
    ULONGLONG firmware=(ULONGLONG)a->DisplayInfo.PhysicAddress.QuadPart;
    if(firmware>MAXULONG){status=STATUS_NOT_SUPPORTED;goto failed;}
    ULONG active=0,flush=0;
    for(ULONG i=0;i<RTL_NUMBER_OF(PipeDescriptions);i++) {
        ULONG base=PipeDescriptions[i].Base,address=Read(d,base+0x14),stride=Read(d,base+0x24);
        if((ULONGLONG)address<firmware || (ULONGLONG)address>=firmware+a->FramebufferSize ||
           (stride&0xffffu)!=a->DisplayInfo.Pitch)continue;
        if((Read(d,base+0x30)&0xc0000000u) || Read(d,base+0x170)){status=STATUS_NOT_SUPPORTED;goto failed;}
        DPU_PIPE *pipe=d->Pipes+d->PipeCount++;
        pipe->Base=base;pipe->OriginalAddress=address;pipe->OriginalStride=stride;
        pipe->OriginalFormat=Read(d,base+0x30);pipe->OriginalUnpack=Read(d,base+0x34);
        pipe->OriginalSrcXy=Read(d,base+0x08);pipe->OriginalOpMode=Read(d,base+0x38);
        pipe->OriginalUbwcCtrl=Read(d,base+0x44);pipe->OriginalFetchConfig=Read(d,base+0x48);
        pipe->Format=a->DisplayInfo.ColorFormat;
        SaveColor(d,base,&pipe->Color);
        pipe->Offset=(ULONG)((ULONGLONG)address-firmware);
        pipe->OffsetPitch=a->DisplayInfo.Pitch;pipe->Row=pipe->Offset/pipe->OffsetPitch;pipe->Column=pipe->Offset%pipe->OffsetPitch;
        active|=PipeDescriptions[i].Active;flush|=PipeDescriptions[i].Flush;
    }
    if(!d->PipeCount){status=STATUS_NOT_SUPPORTED;goto failed;}
    ULONG intfs=0;
    for(ULONG i=0;i<6;i++) {
        ULONG base=0x15000+i*0x1000,pipes=Read(d,base+0x12c);
        if(!(pipes&active))continue;
        if(pipes&~active){status=STATUS_NOT_SUPPORTED;goto failed;}
        d->Ctls[d->CtlCount].Base=base;d->Ctls[d->CtlCount++].Mask=flush;
        intfs|=Read(d,base+0xf4);
    }
    if(!d->CtlCount || !intfs){status=STATUS_NOT_SUPPORTED;goto failed;}
    ULONG mixers=0;for(ULONG i=0;i<d->CtlCount;i++)mixers|=Read(d,d->Ctls[i].Base+0x130);
    a->DisplayTopology.ActivePipes=active;
    a->DisplayTopology.OverlayCapacity=FindOverlayHalves(d,active,mixers)?2u:1u;
    if(a->DisplayTopology.OverlayCapacity==2){
        SaveColor(d,DPU_DMA0_BASE,&d->DmaColor);
        ULONG ctl=d->Ctls[0].Base;
        if(d->SplitAvailable && !((Read(d,ctl+0xfc)|Read(d,ctl+0x12c))&2u)){
            for(ULONG i=0;i<RTL_NUMBER_OF(OverlayRegisters);i++)
                d->Dma1Original[i]=Read(d,DPU_DMA1_BASE+OverlayRegisters[i]);
            SaveColor(d,DPU_DMA1_BASE,&d->Dma1Color);
            d->DmaSplitAvailable=TRUE;
        }
        DetectOverlayScaler(d);
    }

    if(!(mixers&1) || (mixers&~3u)){status=STATUS_NOT_SUPPORTED;goto failed;}
    d->PpMask=1u<<8;
    for(ULONG i=0;i<4;i++)if(intfs&(1u<<i)) {
        ULONG base=0x34000+i*0x1000;
        if(!(Read(d,base+0x284)&1) || (Read(d,base+0x288)&0x180000u)!=0x180000u){status=STATUS_NOT_SUPPORTED;goto failed;}
        if(!d->Intf)d->Intf=base;
        d->AutoRefresh|=Read(d,base+0x2b4)&0x80000000u;
    }
    if(Read(d,d->Intf+0x2b4)!=0x80000001u || !(Read(d,d->Intf+0x284)&1) ||
        (Read(d,d->Intf+0x288)&0x180000u)!=0x180000u) {
        status=STATUS_DEVICE_NOT_READY;goto failed;
    }
    d->SavedSync=Read(d,d->Intf+0x288);d->SavedAuto=Read(d,d->Intf+0x2b4);

    Write(d,0x10,Read(d,0x10)&~d->PpMask);Write(d,d->Intf+0x800,Read(d,d->Intf+0x800)&~9u);
    d->FrameCounter=d->Intf+0xac;
    ULONG initial=TxFrame(d),mdp=Platform.HwVersion>=0xa0000000u?Read(d,d->Intf+0xa4):0;
    Write(d,d->Intf+0x808,8);
    ULONG edges=0;
    ULONGLONG deadline=GpuNow()+500000;
    LARGE_INTEGER pause;pause.QuadPart=-10000;
    do {
        KeDelayExecutionThread(KernelMode,FALSE,&pause);
        if(Read(d,d->Intf+0x804)&8) {
            Write(d,d->Intf+0x808,8);d->LastEdge=GpuNow();edges++;
        }
    }while(edges<2 && GpuNow()<deadline);
    if(Platform.HwVersion>=0xa0000000u && Read(d,d->Intf+0xa4)!=mdp)d->FrameCounter=d->Intf+0xa4;
    if(edges<2 || (d->FrameCounter==d->Intf+0xac && TxFrame(d)==initial)){status=STATUS_IO_TIMEOUT;goto failed;}
    d->Timer=ExAllocateTimer(Poll,d,EX_TIMER_HIGH_RESOLUTION);
    if(!d->Timer){status=STATUS_INSUFFICIENT_RESOURCES;goto failed;}
    d->Vsync=InterlockedCompareExchange(&a->VsyncEnabled,0,0);d->PollBegin=d->LastSample=GpuNow();

    d->ClockAdded|=Platform.AddedAhb<<1;Platform.AddedAhb=0;
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    InterlockedExchange(&d->Enabled,1);
    BOOLEAN irqResult=FALSE;
    a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,SyncDpuIrq,d,0,&irqResult);
    SetPoll(d,GpuNow()+10000);
    KeReleaseSpinLock(&a->QueueLock,old);
    return STATUS_SUCCESS;
failed:A830DpuStop(a);return status;
}
NTSTATUS A830DpuInitialize(PVOID context) {
    A830_ADAPTER *a=context;
    RtlZeroMemory(&a->DisplayTopology,sizeof(a->DisplayTopology));
    NTSTATUS status=PreparePlatform(a);
    if(NT_SUCCESS(status))status=Start(a);
    if(!NT_SUCCESS(status)) {
        a->DisplayTopology.OverlayCapacity=1;
        a->DisplayTopology.ScaleAvailable=0;
        NTSTATUS restored=RestoreAhb(a);
        if(!NT_SUCCESS(restored))status=restored;
    }
    return status;
}
BOOLEAN A830DpuEnabled(PVOID context) {
    A830_ADAPTER *a=context;
    if(KeGetCurrentIrql()>DISPATCH_LEVEL) {
        A830_DPU *d=a->Dpu;return d && d->Enabled && !d->Stopping;
    }
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    BOOLEAN enabled=d && d->Enabled && !d->Stopping;
    KeReleaseSpinLock(&a->QueueLock,old);return enabled;
}
BOOLEAN A830DpuReferences(PVOID context,ULONGLONG physical) {
    A830_ADAPTER *a=context;KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    A830_DPU *d=a->Dpu;
    BOOLEAN referenced=FALSE;
    if(d) {
        LONG64 before=ReadAcquire64(&d->OwnershipSequence);
        referenced=(before&1) || (ULONGLONG)ReadAcquire64(&d->PendingPhysical)==physical ||
            (ULONGLONG)ReadAcquire64(&d->ActivePhysical)==physical || (ULONGLONG)ReadAcquire64(&d->TransactionPhysical)==physical ||
            d->PendingOverlay.Physical==physical || d->TransactionOverlay.Physical==physical || d->ActiveOverlay.Physical==physical;
        KeMemoryBarrier();if(before!=ReadAcquire64(&d->OwnershipSequence))referenced=TRUE;
    }
    KeReleaseSpinLock(&a->QueueLock,old);return referenced;
}
static NTSTATUS QueueAtInterrupt(A830_ADAPTER *adapter,const A830_PRIMARY_FLIP *primary,const A830_OVERLAY *overlay) {
    A830_DPU *d=adapter->Dpu;
    if(!d || !d->Enabled || d->Stopping || d->TransactionState==4)return STATUS_DEVICE_NOT_READY;
    if(primary && (!A830ScanoutFormat(primary->Format) ||
       (!primary->Scaled.Physical &&
        !A830ScanoutFits(primary->Physical,primary->Pitch,primary->Format,adapter->DisplayInfo.Width,adapter->DisplayInfo.Height,MAXULONGLONG))))
        return STATUS_INVALID_PARAMETER;
    if(!primary && !ReadAcquire64(&d->PendingPhysical))return STATUS_DEVICE_NOT_READY;
    if(overlay && overlay->Physical && adapter->DisplayTopology.OverlayCapacity!=2)return STATUS_NOT_SUPPORTED;

    A830_OVERLAY previousTop={0};
    if(primary && primary->LayerIndex==1 && !adapter->RequestedBaseLayer && !overlay){
        if(d->PendingScaled.Physical)return STATUS_NOT_SUPPORTED;
        previousTop.Physical=(ULONGLONG)ReadAcquire64(&d->PendingPhysical);
        previousTop.PresentId=d->PendingPresentId;
        previousTop.Pitch=d->PendingPitch;previousTop.Format=d->PendingFormat;
        previousTop.SourceWidth=previousTop.Width=adapter->DisplayInfo.Width;
        previousTop.SourceHeight=previousTop.Height=adapter->DisplayInfo.Height;
        if(previousTop.Physical && (d->PendingHdr!=primary->Hdr ||
           (d->PendingHdr?d->PendingFormat!=D3DDDIFMT_A16B16G16R16F:
            (d->PendingFormat!=D3DDDIFMT_A8R8G8B8 && d->PendingFormat!=D3DDDIFMT_X8R8G8B8 &&
             d->PendingFormat!=D3DDDIFMT_A8B8G8R8))))return STATUS_NOT_SUPPORTED;
        overlay=&previousTop;
    }
    const A830_OVERLAY *newTop=overlay?overlay:&d->PendingOverlay;
    const A830_OVERLAY *newBase=primary?&primary->Scaled:&d->PendingScaled;
    if(newTop->Physical && ((newBase->Physical && A830UsesVig(newTop)) ||
       (!overlay && primary && primary->Hdr!=d->PendingHdr) ||
       (!primary && d->PendingHdr!=(adapter->HdrEnabled!=0))))return STATUS_NOT_SUPPORTED;
    InterlockedIncrement64(&d->OwnershipSequence);InterlockedIncrement64(&d->Queued);
    if(primary){
        InterlockedExchange(&adapter->RequestedBaseLayer,(LONG)primary->LayerIndex);
        d->PendingAddress=primary->Address;d->PendingPresentId=primary->PresentId;d->PendingPitch=primary->Pitch;
        InterlockedExchange64(&d->PendingPhysical,(LONG64)primary->Physical);
        d->PendingFormat=primary->Format;d->PendingHdr=primary->Hdr;
        d->PendingScaled=primary->Scaled;
    }
    if(overlay)d->PendingOverlay=*overlay;
    KeMemoryBarrier();
    InterlockedIncrement64(&d->Queued);InterlockedIncrement64(&d->OwnershipSequence);
    if(!d->LtpoIdle && !d->Changing && !d->TransactionState) {
        AdvanceTransaction(d);
        if(InterlockedExchange(&d->WakeNeeded,0))A830WakeDisplay(d->Adapter);
        if(!ReadAcquire(&d->IrqActive)){InterlockedExchange(&d->Kick,1);A830WakeDisplay(d->Adapter);}
    } else {
        InterlockedExchange(&d->Kick,1);A830WakeDisplay(d->Adapter);
    }
    return STATUS_SUCCESS;
}
typedef struct {
    A830_ADAPTER *Adapter;
    const A830_PRIMARY_FLIP *Primary;
    const A830_OVERLAY *Overlay;
    NTSTATUS Status;
} DPU_QUEUE_REQUEST;
static BOOLEAN QueueSynchronized(PVOID context) {
    DPU_QUEUE_REQUEST *request=context;
    request->Status=QueueAtInterrupt(request->Adapter,request->Primary,request->Overlay);
    return TRUE;
}
NTSTATUS A830QueuePlanes(PVOID context,const A830_PRIMARY_FLIP *primary,const A830_OVERLAY *overlay) {
    A830_ADAPTER *adapter=context;
    if(KeGetCurrentIrql()>DISPATCH_LEVEL)
        return QueueAtInterrupt(adapter,primary,overlay);
    DPU_QUEUE_REQUEST request={adapter,primary,overlay,STATUS_UNSUCCESSFUL};
    BOOLEAN result=FALSE;
    NTSTATUS status=adapter->Dxgk.DxgkCbSynchronizeExecution(adapter->Dxgk.DeviceHandle,QueueSynchronized,&request,0,&result);
    return NT_SUCCESS(status)?request.Status:status;
}
NTSTATUS A830DpuQueue(PVOID context,ULONGLONG physical,ULONG pitch,ULONGLONG address,ULONG format,BOOLEAN hdr,ULONGLONG presentId,ULONG width,ULONG height) {
    A830_PRIMARY_FLIP primary={physical,address,presentId,pitch,format,hdr};
    A830_ADAPTER *a=context;
    if(width!=a->DisplayInfo.Width)
        primary.Scaled=(A830_OVERLAY){physical,presentId,pitch,format,0,0,0,0,
            a->DisplayInfo.Width,a->DisplayInfo.Height,width,height};
    A830_OVERLAY disabled={0};
    return A830QueuePlanes(context,&primary,&disabled);
}
VOID A830DpuEnableVsync(PVOID context,BOOLEAN enabled) {
    A830_ADAPTER *a=context;
    if(KeGetCurrentIrql()>DISPATCH_LEVEL) {

        A830_DPU *d=a->Dpu;
        if(d && !d->Stopping && InterlockedExchange(&d->Vsync,enabled)!=enabled) {
            UpdateDpuIrq(d);
            if(enabled && !ReadAcquire(&d->IrqActive))InterlockedExchange(&d->Kick,1);
        }
        return;
    }
    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    if(d && !d->Stopping) {
        if(InterlockedExchange(&d->Vsync,enabled)!=enabled) {
            BOOLEAN result=FALSE;
            a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,SyncDpuIrq,d,0,&result);
            if(enabled)SetPoll(d,GpuNow()+(ReadAcquire(&d->IrqActive)?DPU_IRQ_LIMIT:10000));
        }
    }
    KeReleaseSpinLock(&a->QueueLock,old);
}
VOID A830DpuRestoreRegisters(PVOID context) {
    A830_DPU *d=((A830_ADAPTER *)context)->Dpu;
    if(!d || !d->Enabled || d->Restored)return;
    RestoreTransaction(d);
    if(d->MdpConfig && d->MdpDivider!=MDP_FULL)MdpRate(d,MDP_FULL);
    SetSplitLayout(d,NULL);
    for(ULONG i=0;i<d->PipeCount;i++) {
        Write(d,d->Pipes[i].Base+0x14,d->Pipes[i].OriginalAddress);
        Write(d,d->Pipes[i].Base+0x1c,0);
        Write(d,d->Pipes[i].Base+0x08,d->Pipes[i].OriginalSrcXy);
        Write(d,d->Pipes[i].Base+0x24,d->Pipes[i].OriginalStride);
        Write(d,d->Pipes[i].Base+0x28,0);
        Write(d,d->Pipes[i].Base+0x30,d->Pipes[i].OriginalFormat);Write(d,d->Pipes[i].Base+0x34,d->Pipes[i].OriginalUnpack);
        Write(d,d->Pipes[i].Base+0x38,d->Pipes[i].OriginalOpMode);
        Write(d,d->Pipes[i].Base+0x44,d->Pipes[i].OriginalUbwcCtrl);
        Write(d,d->Pipes[i].Base+0x48,d->Pipes[i].OriginalFetchConfig);
        SetColor(d,d->Pipes[i].Base,&d->Pipes[i].Color,FALSE,0,0,FALSE);
    }
    if(d->OverlayMask || d->ScaledPrimaryProgrammed){
        A830_OVERLAY disabled={0};ProgramOverlay(d,&disabled,&disabled);
        d->Ctls[0].Mask|=d->OverlayFlush;d->OverlayFlush=0;
    }
    Flush(d);
}
typedef struct { A830_ADAPTER *Adapter;A830_DPU *Dpu;BOOLEAN Retire; } DPU_STOP_ACCESS;
static BOOLEAN StopAccess(PVOID context) {
    DPU_STOP_ACCESS *access=context;
    if(access->Adapter->Dpu!=access->Dpu)return FALSE;
    if(access->Retire)access->Adapter->Dpu=NULL;
    else {InterlockedExchange(&access->Dpu->Stopping,1);UpdateDpuIrq(access->Dpu);}
    return TRUE;
}
static NTSTATUS SynchronizeStop(A830_ADAPTER *a,A830_DPU *d,BOOLEAN retire) {
    DPU_STOP_ACCESS access={a,d,retire};BOOLEAN result=FALSE;

    KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,StopAccess,&access,0,&result);
    KeReleaseSpinLock(&a->QueueLock,old);
    return NT_SUCCESS(status)?(result?STATUS_SUCCESS:STATUS_DEVICE_BUSY):status;
}
NTSTATUS A830DpuStop(PVOID context) {
    A830_ADAPTER *a=context;A830_DPU *d=a->Dpu;if(!d)return RestoreAhb(a);
    if(d->Enabled && d->VsyncHz && A830RefreshRate(a)!=120) {
        NTSTATUS restored=A830DpuSetRefresh(a,120);if(!NT_SUCCESS(restored))return restored;
    }
    NTSTATUS stopped=SynchronizeStop(a,d,FALSE);if(!NT_SUCCESS(stopped))return stopped;
    if(d->Timer){ExDeleteTimer(d->Timer,TRUE,TRUE,NULL);d->Timer=NULL;}
    RestoreTransaction(d);
    if(d->Enabled && !d->Restored) {
        A830DpuRestoreRegisters(a);

        ULONG frame=TxFrame(d);ULONGLONG end=KeQueryInterruptTime()+1000000;
        LARGE_INTEGER delay;delay.QuadPart=-10000;
        while(KeQueryInterruptTime()<end && (TxFrame(d)==frame || !FlushComplete(d)))
            KeDelayExecutionThread(KernelMode,FALSE,&delay);

        if(TxFrame(d)==frame || !FlushComplete(d))return STATUS_IO_TIMEOUT;
        d->Restored=TRUE;
    }
    NTSTATUS released=ReleaseClocks(d);if(!NT_SUCCESS(released))return released;
    stopped=SynchronizeStop(a,d,TRUE);if(!NT_SUCCESS(stopped))return stopped;
    if(d->Registers)MmUnmapIoSpace(d->Registers,DPU_REGISTER_BYTES);
    if(d->Smmu)MmUnmapIoSpace(d->Smmu,0x1000);
    InterlockedExchange64(&a->FingerFillUntil,0);
    InterlockedExchange(&a->FingerFillLatched,0);
    GpuFree(&d->GuideBuffer);
    GpuFree(&a->AodBuffers[0]);
    GpuFree(&a->AodBuffers[1]);
    ExFreePoolWithTag(d,GPU_TAG);return RestoreAhb(a);
}
