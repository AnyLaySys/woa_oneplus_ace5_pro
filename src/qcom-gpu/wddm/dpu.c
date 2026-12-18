#include "adapter.h"
#include "dpu.h"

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
static NTSTATUS RestoreAhb(A830_ADAPTER *a) {
    if(PlatformAdapter!=a || !Platform.AddedAhb)return STATUS_SUCCESS;
    PHYSICAL_ADDRESS p;p.QuadPart=0xaf08000;
    PUCHAR mapping=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
    if(!mapping)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG value=READ_REGISTER_ULONG((PULONG)(mapping+0xb0));
    if(value==MAXULONG){MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_IO_DEVICE_ERROR;}
    if(Platform.AddedAhb&1) {

        WRITE_REGISTER_ULONG((PULONG)(mapping+0xb0),value&~1u);KeMemoryBarrier();
        value=READ_REGISTER_ULONG((PULONG)(mapping+0xb0));
        if(value==MAXULONG || (value&1)){MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_IO_DEVICE_ERROR;}
        Platform.DispBranches[0]=value;Platform.ProofMask&=~4u;Platform.AddedAhb&=~1u;
    }
    MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_SUCCESS;
}
static NTSTATUS EnableAhb(A830_ADAPTER *a) {
    if(PlatformAdapter!=a || (Platform.ProofMask&3)!=3 || A830DpuEnabled(a))return STATUS_DEVICE_NOT_READY;
    KeMemoryBarrier();
    PHYSICAL_ADDRESS p;p.QuadPart=0xaf08000;
    PUCHAR mapping=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
    if(!mapping)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG value=READ_REGISTER_ULONG((PULONG)(mapping+0xb0));
    if(value==MAXULONG){MmUnmapIoSpace(mapping,PAGE_SIZE);return STATUS_IO_DEVICE_ERROR;}
    if(!(value&1)) {

        Platform.AddedAhb|=1;KeMemoryBarrier();
        WRITE_REGISTER_ULONG((PULONG)(mapping+0xb0),value|1);KeMemoryBarrier();
    }
    NTSTATUS status=WaitBranch(mapping,0xb0,&Platform.DispBranches[0]);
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
typedef struct { ULONG Base,OriginalAddress,OriginalStride,Row,Column,OffsetPitch,Offset,OriginalFormat,OriginalUnpack,OriginalSrcXy,OriginalOpMode,OriginalUbwcCtrl,OriginalFetchConfig,OriginalColor[11],Format;BOOLEAN Hdr; } DPU_PIPE;
typedef struct { ULONG Base,Mask; } DPU_CTL;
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
#define DPU_QSEED_RGB_BILINEAR 0x80034001u
#define DPU_QSEED_MODE_READ_MASK 0x7fffffffu
#define DPU_QSEED_ALPHA_BILINEAR 0x20000400u
#define DPU_VIG_CSC_MODE 0x1a00u
static const ULONG ScalerRegisters[]={DPU_VIG_CSC_MODE,0xb4,
    0xa10,0xa14,0xa18,0xa1c,0xa20,0xa40,0xa44,0xa48,0xa90,0xa94,0xa98,0xa9c,0xa04};
static const ULONG OverlayRegisters[]={0,8,0xc,0x10,0x14,0x24,0x30,0x34,0x38,0x48,
    0x100,0x104,0x108,0x110,0x114,0x118,0x120,0x124,0x128,0x170};
typedef struct {
    ULONG Mixer,Pipe,Width,BaseSelector,OriginalBaseSelector,Stage[3],Original[RTL_NUMBER_OF(OverlayRegisters)];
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
    ULONG OverlayMask,OverlayFlush;
    BOOLEAN ScaledPrimaryProgrammed;
    ULONG VigOriginal[RTL_NUMBER_OF(OverlayRegisters)];
    ULONG ScalerOriginal[RTL_NUMBER_OF(ScalerRegisters)];
    BOOLEAN OverlayChanged;
    ULONG Intf,AutoRefresh;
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
    BOOLEAN TransactionGated;
    volatile LONG Kick;
    volatile LONG WakeNeeded;
    ULONG Line;
    ULONGLONG LastEdge,LastSample,EdgeError,Period,TimerLate,PollBegin,PollDue,LineTime,TransactionWait;
    volatile LONG Changing;
    ULONG VsyncHz;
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
} A830_DPU;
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
    ULONGLONG due=A830AodUpdate(a),ltpo=LtpoWork(a);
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
        if(d->LtpoIdle && d->Vsync)SetPoll(d,GpuNow()+d->Period);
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
static ULONG TxFrame(A830_DPU *d);
static VOID CaptureTransaction(A830_DPU *d) {
    A830_DISPLAY_TOPOLOGY *t=&d->Adapter->DisplayTopology;
    t->TransactionState=d->TransactionState;t->TransactionLine=Read(d,d->Intf+0x2b0)&0xffffu;
    t->TransactionEvent=Read(d,d->Intf+0x804);t->TransactionPingpong=Read(d,0x14)&d->PpMask;
    t->TransactionFrame=TxFrame(d);
    t->TransactionFetchActive=Read(d,d->Ctls[0].Base+0xfc);
    t->TransactionPipeActive=Read(d,d->Ctls[0].Base+0x12c);
    t->TransactionLayerActive=Read(d,d->Ctls[0].Base+0x130);
    t->TransactionLayer0=Read(d,d->Ctls[0].Base);
    t->TransactionLayer1=Read(d,d->Ctls[0].Base+4);
    t->TransactionLayerExt0=Read(d,d->Ctls[0].Base+0x40);
    t->TransactionLayerExt1=Read(d,d->Ctls[0].Base+0x44);
    t->TransactionFlush=Read(d,d->Ctls[0].Base+0x18);
    if(t->OverlayCapacity==2){
        t->TransactionStage0=Read(d,d->OverlayHalves[0].Mixer+0x224);
        t->TransactionStage1=Read(d,d->OverlayHalves[1].Mixer+0x224);
        t->TransactionPipe0Address=Read(d,d->OverlayHalves[0].Pipe+0x14);
        t->TransactionPipe1Address=Read(d,d->OverlayHalves[1].Pipe+0x14);
        t->TransactionDma0Control=Read(d,d->OverlayHalves[0].Pipe+0x38);
        t->TransactionDma1Control=Read(d,d->OverlayHalves[1].Pipe+0x38);
        t->TransactionDma0Format=Read(d,d->OverlayHalves[0].Pipe+0x30);
        t->TransactionDma1Format=Read(d,d->OverlayHalves[1].Pipe+0x30);
    }else{
        t->TransactionStage0=0;t->TransactionStage1=0;t->TransactionPipe0Address=0;t->TransactionPipe1Address=0;
        t->TransactionDma0Control=0;t->TransactionDma1Control=0;t->TransactionDma0Format=0;t->TransactionDma1Format=0;
    }
}
static BOOLEAN FindOverlayHalves(A830_DPU *d,ULONG active,ULONG mixers) {
    A830_DISPLAY_TOPOLOGY *topology=&d->Adapter->DisplayTopology;
    topology->BlankReady=QcomGpuScanoutBlankPhysical(d->Adapter)!=0;
    if(Platform.HwVersion!=0xc0000000 || active!=0x30000 || mixers!=3 || d->CtlCount!=1 || d->PipeCount!=2)return FALSE;
    for(ULONG i=0;i<2;i++){
        ULONG mixer=0x44000+i*0x1000,vig=0x4000+i*0x2000;
        topology->MixerSize[i]=Read(d,mixer+4);
        topology->VigSize[i]=Read(d,vig+0xc);topology->VigPosition[i]=Read(d,vig+0x10);
        for(ULONG j=0;j<12;j++)topology->MixerSources[i][j]=Read(d,mixer+(j?0x44+(j-1)*0x30:0x14));
    }
    if(!topology->BlankReady)return FALSE;
    ULONG totalWidth=0,origin=0;
    for(ULONG i=0;i<2;i++){
        DPU_OVERLAY_HALF *half=d->OverlayHalves+i;
        half->Mixer=0x44000+i*0x1000;half->Pipe=0x24000+i*0x2000;
        ULONG size=topology->MixerSize[i];
        half->Width=size&0xffff;
        if(!half->Width || (size>>16)!=d->Adapter->DisplayInfo.Height)return FALSE;
        ULONG sourcePair=0;
        for(ULONG j=0;j<=11;j++){
            ULONG selector=topology->MixerSources[i][j]&0xffff;
            if(j==11 && selector!=0xc0c0)return FALSE;
            ULONG low=selector&0xff,high=(selector>>8)&0xff;
            if((low==0x40 && high==0x41) || (low==0x41 && high==0x40)){
                if(sourcePair)return FALSE;
                sourcePair=selector;
                half->BaseSelector=j?0x44+(j-1)*0x30:0x14;
                half->OriginalBaseSelector=topology->MixerSources[i][j];
            }else if(low!=0xc0 || high!=0xc0)return FALSE;
        }
        if(!sourcePair)return FALSE;
        ULONG pipe=MAXULONG;
        for(ULONG j=0;j<2;j++)if(topology->VigSize[j]==size && !(topology->VigPosition[j]>>16) &&
            (topology->VigPosition[j]&0xffff)==origin)pipe=j;
        if(pipe==MAXULONG)return FALSE;
        if(topology->VigSize[pipe]!=size || topology->VigPosition[pipe]>>16)return FALSE;

        totalWidth+=half->Width;
        origin+=half->Width;
        for(ULONG j=0;j<3;j++)half->Stage[j]=Read(d,half->Mixer+0x220+j*4);
        for(ULONG j=0;j<RTL_NUMBER_OF(OverlayRegisters);j++)half->Original[j]=Read(d,half->Pipe+OverlayRegisters[j]);
    }
    return totalWidth==d->Adapter->DisplayInfo.Width && totalWidth<=2048;
}

static VOID DetectOverlayScaler(A830_DPU *d) {
    A830_DISPLAY_TOPOLOGY *topology=&d->Adapter->DisplayTopology;
    ULONG ctl=d->Ctls[0].Base;
    if((Read(d,ctl+0xfc)|Read(d,ctl+0x12c))&DPU_VIG2_ACTIVE)return;
    ULONG version=Read(d,DPU_VIG2_BASE+DPU_QSEED_BASE);
    topology->ScalerVersion=version;
    if(version!=0x3004u || version!=Read(d,0x4000+DPU_QSEED_BASE))return;
    for(ULONG i=0;i<RTL_NUMBER_OF(OverlayRegisters);i++)
        d->VigOriginal[i]=Read(d,DPU_VIG2_BASE+OverlayRegisters[i]);
    for(ULONG i=0;i<RTL_NUMBER_OF(ScalerRegisters);i++)
        d->ScalerOriginal[i]=Read(d,DPU_VIG2_BASE+ScalerRegisters[i]);
    topology->ScaleAvailable=1;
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

static ULONG ScalerMode(const A830_OVERLAY *layer) {
    return DPU_QSEED_RGB_BILINEAR|(layer->Blend?DPU_QSEED_ALPHA_BILINEAR:0u);
}

static VOID ProgramScaler(A830_DPU *d,const A830_OVERLAY *layer,ULONG sourceSize,ULONG destinationSize) {
    ULONG scaler=DPU_VIG2_BASE+DPU_QSEED_BASE;
    ULONG stepX=ScalePhaseStep(layer->SourceWidth,layer->Width);
    ULONG stepY=ScalePhaseStep(layer->SourceHeight,layer->Height);
    Write(d,DPU_VIG2_BASE+DPU_VIG_CSC_MODE,0);
    Write(d,DPU_VIG2_BASE+0xb4,0);
    for(ULONG offset=0x90;offset<=0x9c;offset+=4)Write(d,scaler+offset,0);
    Write(d,scaler+DPU_QSEED_STEP_X,stepX);
    Write(d,scaler+DPU_QSEED_STEP_Y,stepY);
    Write(d,scaler+0x18,stepX);
    Write(d,scaler+0x1c,stepY);
    Write(d,scaler+0x20,0x02040204u);
    Write(d,scaler+DPU_QSEED_RGB_SIZE,sourceSize);
    Write(d,scaler+0x44,sourceSize);
    Write(d,scaler+DPU_QSEED_DST_SIZE,destinationSize);
    Write(d,scaler+DPU_QSEED_MODE,ScalerMode(layer));
}

static VOID ProgramPlane(A830_DPU *d,ULONG base,const A830_OVERLAY *layer,BOOLEAN scaled) {
    ULONG sourceSize=(layer->SourceHeight<<16)|layer->SourceWidth;
    ULONG destinationSize=(layer->Height<<16)|layer->Width;
    Write(d,base,sourceSize);
    Write(d,base+8,(layer->SourceY<<16)|layer->SourceX);
    Write(d,base+0xc,destinationSize);
    Write(d,base+0x10,(layer->Y<<16)|layer->X);
    Write(d,base+0x14,(ULONG)layer->Physical);
    Write(d,base+0x24,layer->Pitch);
    Write(d,base+0x30,0x236ffu|(layer->Blend?DPU_SRC_ALPHA:0u));
    Write(d,base+0x34,layer->Format==D3DDDIFMT_A8B8G8R8?0x03010002:0x03020001);
    Write(d,base+0x38,0x80000000);
    Write(d,base+0x48,0x87);
    for(ULONG j=0;j<3;j++){
        ULONG offset=base+0x100+j*0x10;
        Write(d,offset,0);
        Write(d,offset+4,0);
        Write(d,offset+8,sourceSize);
    }
    Write(d,base+0x170,0);
    if(scaled)ProgramScaler(d,layer,sourceSize,destinationSize);
}

static VOID ProgramOverlay(A830_DPU *d,const A830_OVERLAY *layer,const A830_OVERLAY *primary) {
    if(d->Adapter->DisplayTopology.OverlayCapacity!=2)return;
    DPU_OVERLAY_HALF *dma=d->OverlayHalves;
    BOOLEAN scaledTop=layer->Physical &&
        (layer->SourceWidth!=layer->Width || layer->SourceHeight!=layer->Height);
    BOOLEAN scaledPrimary=primary->Physical!=0;
    ULONG topMask=layer->Physical?(scaledTop?DPU_VIG2_ACTIVE:1u):0u;
    ULONG oldMask=d->OverlayMask|(d->ScaledPrimaryProgrammed?DPU_VIG2_ACTIVE:0u);
    ULONG newMask=topMask|(scaledPrimary?DPU_VIG2_ACTIVE:0u);
    d->OverlayFlush=DPU_OVERLAY_FLUSH;
    if((oldMask|newMask)&DPU_VIG2_ACTIVE)d->OverlayFlush|=DPU_VIG2_FLUSH;

    if((oldMask&1u) && !(newMask&1u)){
        for(ULONG i=0;i<RTL_NUMBER_OF(OverlayRegisters);i++)
            Write(d,dma->Pipe+OverlayRegisters[i],dma->Original[i]);
    }
    if((oldMask&DPU_VIG2_ACTIVE) && !(newMask&DPU_VIG2_ACTIVE)){
        for(ULONG i=0;i<RTL_NUMBER_OF(OverlayRegisters);i++)
            Write(d,DPU_VIG2_BASE+OverlayRegisters[i],d->VigOriginal[i]);
        for(ULONG i=0;i<RTL_NUMBER_OF(ScalerRegisters);i++)
            Write(d,DPU_VIG2_BASE+ScalerRegisters[i],d->ScalerOriginal[i]);
    }
    if(topMask)ProgramPlane(d,scaledTop?DPU_VIG2_BASE:dma->Pipe,layer,scaledTop);
    if(scaledPrimary)ProgramPlane(d,DPU_VIG2_BASE,primary,TRUE);

    for(ULONG i=0;i<2;i++){
        DPU_OVERLAY_HALF *half=d->OverlayHalves+i;
        if(scaledPrimary || d->ScaledPrimaryProgrammed)
            Write(d,half->Mixer+half->BaseSelector,scaledPrimary?DPU_VIG2_SOURCE:half->OriginalBaseSelector);
        if(topMask){
            Write(d,half->Mixer+0x228,DPU_FG_FULL_ALPHA);
            Write(d,half->Mixer+0x220,layer->Blend?DPU_BLEND_PREMULTIPLIED:DPU_BLEND_OPAQUE);
            Write(d,half->Mixer+0x224,scaledTop?DPU_VIG2_SOURCE:DPU_DMA0_SOURCE);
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
        if((!ReadAcquire(&d->IrqActive) && (!r->Idle || d->Vsync)) || HasDisplayWork(d,FALSE))SetPoll(d,GpuNow()+10000);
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
static ULONGLONG LtpoWork(A830_ADAPTER *a) {
    A830_DPU *fast=a->Dpu;
    if(!fast || !fast->Enabled || fast->Stopping || a->Stopping)return 0;
    if(!ReadAcquire(&fast->LtpoIdle) && !HasDisplayWork(fast,FALSE) &&
       ReadAcquire64(&fast->Queued)==fast->IdleSequence && fast->IdleDue &&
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
    if(HasDisplayWork(d,FALSE) || (newFrame && d->LtpoIdle) || !a->PanelOn || !a->MonitorOn ||
       !a->AdapterOn || !a->PanelBrightness || a->BrightnessQueued) {
        d->IdleDue=0;
        NTSTATUS status=A830DpuResume(a);
        if(!NT_SUCCESS(status))A830SetFailure(a,status);
        goto done;
    }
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
            ULONG line=Read(d,d->Intf+0x2b0)&0xffffu;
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
    NTSTATUS status=A830DpuResume(a);
    if(!NT_SUCCESS(status)){UnlockPanel(a);return status;}
    A830_DPU *d=NULL;KIRQL old;
    ULONGLONG end=GpuNow()+2000000;LARGE_INTEGER delay;delay.QuadPart=-10000;
    do {
        KeAcquireSpinLock(&a->QueueLock,&old);d=a->Dpu;
        if(!d || !d->Enabled || d->Stopping || !d->VsyncHz){status=hz==120?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;d=NULL;}
        else if(A830RefreshRate(a)==hz){status=STATUS_SUCCESS;d=NULL;}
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
            while((Read(d,d->Intf+0x2b0)&0xffffu)>0 && (Read(d,d->Intf+0x2b0)&0xffffu)<a->DisplayInfo.Height && GpuNow()<end)
                KeDelayExecutionThread(KernelMode,FALSE,&delay);
            if(GpuNow()>=end)status=STATUS_IO_TIMEOUT;
            else {
                status=A830PanelRefresh(hz);
                if(!NT_SUCCESS(status)) {
                    NTSTATUS restored=A830PanelRefresh(previous);
                    if(!NT_SUCCESS(restored)){A830SetFailure(a,restored);status=restored;}
                }
            }
            r.Status=status;r.Resume=TRUE;
            NTSTATUS resumed=SyncRefresh(a,&r);
            if(!NT_SUCCESS(resumed))status=resumed;
        } else InterlockedExchange(&d->Changing,0);
        A830WakeDisplay(a);
    }
    UnlockPanel(a);return status;
}
BOOLEAN A830DpuCanRefresh(PVOID context) {
    A830_ADAPTER *a=context;KIRQL old;KeAcquireSpinLock(&a->QueueLock,&old);A830_DPU *d=a->Dpu;
    BOOLEAN ready=d && d->Enabled && !d->Stopping && d->VsyncHz;
    KeReleaseSpinLock(&a->QueueLock,old);return ready;
}
static ULONG TxFrame(A830_DPU *d) {return Read(d,d->Intf+0xac);}
static VOID RecoverTiming(A830_DPU *d) {
    ULONG te=Read(d,d->Intf+0x284),domain=READ_REGISTER_ULONG((PULONG)(d->Dispcc+0x9004));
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
    for(ULONG i=0;i<d->CtlCount;i++)if(Read(d,d->Ctls[i].Base+0x18)&(d->Ctls[i].Mask|(d->OverlayChanged?d->OverlayFlush:0)))return FALSE;
    return TRUE;
}
static VOID RestoreTransaction(A830_DPU *d) {
    if(!d->TransactionGated)return;

    Write(d,d->Intf+0x2b4,d->TransactionAuto);
    Write(d,d->Intf+0x288,d->TransactionSync);KeMemoryBarrier();
    d->TransactionGated=FALSE;
}
static VOID CompleteTransaction(A830_DPU *d) {
    d->AodProgrammed=d->TransactionAod;
    InterlockedIncrement64(&d->OwnershipSequence);
    InterlockedExchange64((volatile LONG64 *)&d->Adapter->ScanoutAddress,(LONG64)d->TransactionAddress);
    InterlockedExchange64((volatile LONG64 *)&d->Adapter->ScanoutPresentId,(LONG64)d->TransactionPresentId);
    InterlockedExchange64(&d->ActivePhysical,ReadAcquire64(&d->TransactionPhysical));
    d->Adapter->LatchedBaseLayer=d->TransactionBaseLayer;
    d->ActiveScaled=d->TransactionScaled;
    d->ActiveOverlay=d->TransactionOverlay;d->Adapter->OverlayPresentId=d->ActiveOverlay.PresentId;
    d->Adapter->DisplayTopology.OverlayActiveMask=d->OverlayMask;
    d->Adapter->DisplayTopology.PrimaryPresentId=(ULONG)d->TransactionPresentId;
    d->Adapter->DisplayTopology.OverlayPresentId=(ULONG)d->ActiveOverlay.PresentId;
    if(d->OverlayChanged && !d->TransactionAod){
        A830_DISPLAY_TOPOLOGY *t=&d->Adapter->DisplayTopology;
        t->LatchedPipeMask=0;t->LatchedMixerMask=0;
        ULONG active=Read(d,d->Ctls[0].Base+0x12c);
        ULONG mask=d->OverlayMask;
        BOOLEAN scaled=mask==DPU_VIG2_ACTIVE;
        ULONG base=scaled?DPU_VIG2_BASE:d->OverlayHalves[0].Pipe;
        if(mask && (active&mask) && Read(d,base+0x14)==(ULONG)d->ActiveOverlay.Physical)
            t->LatchedPipeMask=mask;
        for(ULONG i=0;i<2 && mask;i++){
            ULONG sources=Read(d,d->OverlayHalves[i].Mixer+0x224)&0xffff;
            if(sources==(scaled?DPU_VIG2_SOURCE:DPU_DMA0_SOURCE))t->LatchedMixerMask|=1u<<i;
        }
        if(scaled || d->ActiveScaled.Physical){
            const A830_OVERLAY *layer=scaled?&d->ActiveOverlay:&d->ActiveScaled;
            BOOLEAN routed=(active&DPU_VIG2_ACTIVE) && Read(d,DPU_VIG2_BASE+0x14)==(ULONG)layer->Physical;
            for(ULONG i=0;i<2;i++){
                const DPU_OVERLAY_HALF *half=&d->OverlayHalves[i];
                ULONG selector=scaled?0x224:half->BaseSelector;
                if((Read(d,half->Mixer+selector)&0xffff)!=DPU_VIG2_SOURCE)routed=FALSE;
            }
            ULONG scaler=DPU_VIG2_BASE+DPU_QSEED_BASE;
            t->ScaleMode=Read(d,scaler+DPU_QSEED_MODE);
            t->ScaleStepX=Read(d,scaler+DPU_QSEED_STEP_X);
            t->ScaleStepY=Read(d,scaler+DPU_QSEED_STEP_Y);
            t->ScaleSourceSize=Read(d,scaler+DPU_QSEED_RGB_SIZE);
            t->ScaleDestinationSize=Read(d,scaler+DPU_QSEED_DST_SIZE);
            if(!routed || (t->ScaleMode&DPU_QSEED_MODE_READ_MASK)!=(ScalerMode(layer)&DPU_QSEED_MODE_READ_MASK) ||
               t->ScaleStepX!=ScalePhaseStep(layer->SourceWidth,layer->Width) ||
               t->ScaleStepY!=ScalePhaseStep(layer->SourceHeight,layer->Height) ||
               t->ScaleSourceSize!=((layer->SourceHeight<<16)|layer->SourceWidth) ||
               t->ScaleDestinationSize!=((layer->Height<<16)|layer->Width))
                InterlockedIncrement((LONG *)&t->ScaleMismatch);
            InterlockedIncrement((LONG *)&t->ScaleCommits);
        }
        if(d->ActiveOverlay.Physical)InterlockedIncrement((LONG *)&t->OverlayCommits);
        if(d->ActiveOverlay.Physical && d->ActiveOverlay.Blend){
            BOOLEAN match=mask && t->LatchedPipeMask==mask && t->LatchedMixerMask==3u;
            t->LastAlphaMask=mask;
            for(ULONG i=0;i<2;i++){
                DPU_OVERLAY_HALF *half=d->OverlayHalves+i;
                t->LastAlphaOp[i]=Read(d,half->Mixer+0x220);
                t->LastAlphaConstant[i]=Read(d,half->Mixer+0x228);
                t->LastAlphaFormat[i]=Read(d,i?half->Pipe+0x30:base+0x30);
                if(t->LastAlphaOp[i]!=DPU_BLEND_PREMULTIPLIED ||
                   t->LastAlphaConstant[i]!=DPU_FG_FULL_ALPHA || (!i && !(t->LastAlphaFormat[i]&DPU_SRC_ALPHA)))match=FALSE;
            }
            if(!match)InterlockedIncrement((LONG *)&t->AlphaMismatch);
            InterlockedIncrement((LONG *)&t->AlphaCommits);
        }
    }
    if(d->OverlayChanged){
        const A830_DISPLAY_TOPOLOGY *top=&d->Adapter->DisplayTopology;
        BOOLEAN filled=!d->TransactionAod && d->GuideLayer.Physical &&
            d->ActiveOverlay.Physical==FillAddress(d) &&
            top->LatchedPipeMask==1 && top->LatchedMixerMask==3;
        InterlockedExchange(&d->Adapter->FingerFillLatched,filled);
    }
    d->OverlayChanged=FALSE;RtlZeroMemory(&d->TransactionOverlay,sizeof(d->TransactionOverlay));
    InterlockedExchange64(&d->Applied,d->TransactionSequence);

    InterlockedExchange64(&d->TransactionPhysical,0);d->TransactionState=0;
    d->TxDoneSeen=0;d->PpDoneSeen=0;
    InterlockedExchange(&d->AodFramePending,0);
    InterlockedIncrement64(&d->OwnershipSequence);
    UpdateDpuIrq(d);

    InterlockedExchange(&d->WakeNeeded,1);
}
static VOID FailTransaction(A830_DPU *d,NTSTATUS status) {
    d->TransactionState=4;
    UpdateDpuIrq(d);
    CaptureTransaction(d);
    RestoreTransaction(d);
    A830SetFailure(d->Adapter,status);InterlockedExchange(&d->WakeNeeded,1);
}

static BOOLEAN AdvanceTransaction(PVOID context) {
    A830_DPU *d=context;
    if(d->Stopping || d->Changing || !d->Enabled || d->TransactionState==4)return TRUE;
    if(!d->TransactionState) {
        LONG64 sequence=ReadAcquire64(&d->Queued);
        BOOLEAN aodFrame=d->AodFramePending!=0;
        if((sequence&1) || (!aodFrame && sequence<=ReadAcquire64(&d->Applied)))return TRUE;
        d->TransactionAod=d->AodPhysical!=0;
        d->TransactionSync=Read(d,d->Intf+0x288);d->TransactionAuto=Read(d,d->Intf+0x2b4);
        if(!TimingValid(d->TransactionSync,d->TransactionAuto)) {
            RecoverTiming(d);return TRUE;
        }
        d->SavedSync=d->TransactionSync;d->SavedAuto=d->TransactionAuto;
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
        const SIZE_T planeBytes=FIELD_OFFSET(A830_OVERLAY,Blend)+sizeof(d->TransactionOverlay.Blend);
        d->OverlayChanged=d->AodProgrammed!=d->TransactionAod ||
            (!d->TransactionAod && (RtlCompareMemory(&d->TransactionOverlay,&d->ActiveOverlay,planeBytes)!=planeBytes ||
            RtlCompareMemory(&d->TransactionScaled,&d->ActiveScaled,planeBytes)!=planeBytes));
        A830_ADAPTER *a=d->Adapter;
        d->TransactionPitch=d->TransactionAod?a->DisplayInfo.Pitch:d->PendingPitch;
        d->TransactionFormat=d->TransactionAod?a->DisplayInfo.ColorFormat:d->PendingFormat;
        d->TransactionHdr=!d->TransactionAod && d->PendingHdr;
        InterlockedExchange64(&d->TransactionPhysical,ReadAcquire64(&d->PendingPhysical));
        InterlockedIncrement64(&d->OwnershipSequence);
        d->TransactionGated=TRUE;

        Write(d,d->Intf+0x288,d->TransactionSync&~(1u<<20));
        Write(d,d->Intf+0x2b4,d->TransactionAuto&~(1u<<31));KeMemoryBarrier();
        if((Read(d,d->Intf+0x288)&(1u<<20)) || (Read(d,d->Intf+0x2b4)&(1u<<31))) {
            FailTransaction(d,STATUS_IO_DEVICE_ERROR);return TRUE;
        }
        d->TransactionState=1;d->LineTime=0;d->TxDoneSeen=0;d->PpDoneSeen=0;
        UpdateDpuIrq(d);

    }
    if(d->TransactionState==2) {
        ULONG sync=Read(d,d->Intf+0x288),autorefresh=Read(d,d->Intf+0x2b4);
        if(!TimingValid(sync,autorefresh)) {
            RecoverTiming(d);return TRUE;
        }
    }
    ULONG line=Read(d,d->Intf+0x2b0)&0xffffu;
    BOOLEAN active=line>0 && line<d->Adapter->DisplayInfo.Height;
    ULONGLONG now=GpuNow(),step=PollStep(d);d->TransactionWait=2000;
    if(active && d->LineTime && line>d->Line && now-d->LineTime<=d->Period) {
        ULONGLONG remaining=(d->Adapter->DisplayInfo.Height-line)*(now-d->LineTime)/(line-d->Line);
        d->TransactionWait=remaining>step*4?min(remaining/2,d->Period/8):step;
    }
    d->Line=line;d->LineTime=active?now:0;
    if(d->TransactionState==1) {
        if(active)return TRUE;

        Write(d,d->Intf+0x808,1);Write(d,0x18,d->PpMask);KeMemoryBarrier();
        d->TxDoneSeen=0;d->PpDoneSeen=0;
        if((Read(d,d->Intf+0x804)&1) || (Read(d,0x14)&d->PpMask)) {
            FailTransaction(d,STATUS_IO_DEVICE_ERROR);return TRUE;
        }
        ULONGLONG physical=d->TransactionAod?d->AodPhysical:(ULONGLONG)ReadAcquire64(&d->TransactionPhysical);

        for(ULONG i=0;(d->TransactionAod || !d->TransactionScaled.Physical) && i<d->PipeCount;i++) {
            DPU_PIPE *p=d->Pipes+i;
            if(p->OffsetPitch!=d->Adapter->DisplayInfo.Pitch){p->OffsetPitch=d->Adapter->DisplayInfo.Pitch;p->Row=p->Offset/p->OffsetPitch;p->Column=p->Offset%p->OffsetPitch;}
            Write(d,p->Base+0x14,(ULONG)physical+p->Row*d->TransactionPitch+p->Column);
            Write(d,p->Base+0x24,(p->OriginalStride&0xffff0000u)|d->TransactionPitch);
            if(p->Format!=d->TransactionFormat) {
                ULONG format=d->TransactionFormat,source=0x236ffu,unpack=0x03020001u;
                if(format==D3DDDIFMT_A2R10G10B10 || format==D3DDDIFMT_A2B10G10R10)source|=0x4000u;
                if(format==D3DDDIFMT_A8B8G8R8 || format==D3DDDIFMT_A2B10G10R10)unpack=0x03010002u;
                if(format==(ULONG)d->Adapter->DisplayInfo.ColorFormat){source=p->OriginalFormat;unpack=p->OriginalUnpack;}
                Write(d,p->Base+0x30,source);Write(d,p->Base+0x34,unpack);p->Format=format;
            }
            if(p->Hdr!=d->TransactionHdr) {
                static const ULONG matrix[]={0xb4843d60u,0x0000abdcu,0x3c4dac2eu,0x0000a15fu,0xa50419c8u,
                    0x00003c11u,0x3c000000u,0x3c000000u,0x3c000000u,0x3c000000u};
                for(ULONG j=0;j<RTL_NUMBER_OF(matrix);j++)Write(d,p->Base+0x704+j*4,
                    d->TransactionHdr?matrix[j]:p->OriginalColor[j+1]);
                Write(d,p->Base+0x700,d->TransactionHdr?0x300456u:p->OriginalColor[0]);p->Hdr=d->TransactionHdr;
            }
        }

        if(d->OverlayChanged && d->Adapter->DisplayTopology.OverlayCapacity==2) {
            A830_OVERLAY disabled={0};
            ProgramOverlay(d,d->TransactionAod?&disabled:&d->TransactionOverlay,
                d->TransactionAod?&disabled:&d->TransactionScaled);
        }
        KeMemoryBarrier();
        for(ULONG i=0;i<d->CtlCount;i++)Write(d,d->Ctls[i].Base+0x18,d->Ctls[i].Mask|(d->OverlayChanged?d->OverlayFlush:0));
        d->TransactionFrame=TxFrame(d);RestoreTransaction(d);d->TransactionState=2;d->LineTime=0;
        UpdateDpuIrq(d);

        return TRUE;
    }
    ULONG rawEvent=Read(d,d->Intf+0x804)&1u;
    if(rawEvent){d->TxDoneSeen|=rawEvent;Write(d,d->Intf+0x808,rawEvent);}
    ULONG rawDone=Read(d,0x14)&d->PpMask;
    if(rawDone){d->PpDoneSeen|=rawDone;Write(d,0x18,rawDone);}
    if(d->TransactionState==2 && (d->TxDoneSeen&1u) && (d->PpDoneSeen&d->PpMask)) {
        ULONG frame=TxFrame(d);
        BOOLEAN flushed=FlushComplete(d);
        if(frame!=d->TransactionFrame && flushed){CompleteTransaction(d);return TRUE;}
    }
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
    InterlockedExchange(&d->IrqActive,1);
    if(tear)Write(d,d->Intf+0x808,tear);
    if(mdp)Write(d,0x18,mdp);
    if(tear&1u)d->TxDoneSeen|=1u;
    if(mdp&d->PpMask)d->PpDoneSeen|=mdp&d->PpMask;
    if(HasDisplayWork(d,TRUE))
        AdvanceTransaction(d);
    if((tear&8u) && d->Vsync && !d->LtpoIdle && !d->Stopping) {
        d->LastEdge=GpuNow();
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
    if(ReadAcquire(&d->IrqActive) && !d->LtpoIdle) {
        if(!HasDisplayWork(d,TRUE))return;
        KeAcquireSpinLock(&d->Adapter->QueueLock,&old);SetPoll(d,GpuNow()+200000);
        KeReleaseSpinLock(&d->Adapter->QueueLock,old);
        return;
    }
    now=GpuNow();ULONGLONG gap=d->LastSample?now-d->LastSample:0;d->LastSample=now;
    BOOLEAN edge=(Read(d,d->Intf+0x804)&8)!=0;
    if(edge) {
        Write(d,d->Intf+0x808,8);
        if(gap>d->Period*3/2)d->LastEdge=0;
        else if(gap && gap<=d->Period/4) {
            SampleEdge(d,now-gap/2);d->EdgeError=gap/2;
        }
        else if(!d->LastEdge)d->LastEdge=now;
        d->PollBegin=now;
    }
    if(edge && d->Vsync)RunDisplayCallback(d->Adapter,A830NotifyVsync,d->Adapter);

    now=GpuNow();ULONGLONG step=PollStep(d),guard=step*2,wait=d->LastEdge?step:2000;
    if(d->LastEdge) {
        ULONGLONG elapsed=edge?now-d->LastEdge:d->PollBegin-d->LastEdge+d->Period/2;
        ULONGLONG next=d->LastEdge+(elapsed/d->Period+1)*d->Period;
        ULONGLONG lead=d->EdgeError+(d->TimerLate<guard?guard-d->TimerLate:0);
        if(next>now)wait=next-now>lead?next-now-lead:step;
    }
    if((!d->Vsync && d->Applied==InterlockedCompareExchange64(&d->Queued,0,0)) ||
       now-d->PollBegin>d->Period*2)wait=100000;
    else if(d->LastEdge && now-d->LastEdge>d->Period*32)wait=min(wait,2000);
    if(d->TransactionState)wait=min(wait,d->TransactionWait);
    else if(d->AodFramePending || FrameQueued(d))wait=min(wait,2000);
    if(!d->Vsync && !HasDisplayWork(d,TRUE))return;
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
        for(ULONG j=0;j<RTL_NUMBER_OF(pipe->OriginalColor);j++)pipe->OriginalColor[j]=Read(d,base+0x700+j*4);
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
    a->DisplayTopology.ActivePipes=active;a->DisplayTopology.Mixers=mixers;
    a->DisplayTopology.Interfaces=intfs;a->DisplayTopology.PipeCount=d->PipeCount;a->DisplayTopology.CtlCount=d->CtlCount;
    a->DisplayTopology.OverlayCapacity=FindOverlayHalves(d,active,mixers)?2u:1u;
    if(a->DisplayTopology.OverlayCapacity==2)DetectOverlayScaler(d);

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
    ULONG initial=TxFrame(d),frame=initial;
    ULONGLONG deadline=GpuNow()+500000;
    LARGE_INTEGER pause;pause.QuadPart=-10000;
    do {
        KeDelayExecutionThread(KernelMode,FALSE,&pause);frame=TxFrame(d);
    } while(frame==initial && GpuNow()<deadline);
    if(frame==initial){status=STATUS_IO_TIMEOUT;goto failed;}
    {

        Write(d,d->Intf+0x808,8);ULONG edges=0;
        deadline=GpuNow()+500000;
        do {
            KeDelayExecutionThread(KernelMode,FALSE,&pause);
            if(Read(d,d->Intf+0x804)&8) {
                Write(d,d->Intf+0x808,8);d->LastEdge=GpuNow();edges++;
            }
        }while(edges<2 && GpuNow()<deadline);
        if(edges<2){status=STATUS_IO_TIMEOUT;goto failed;}
    }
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
    a->DisplayTopology.DpuStatus=(ULONG)status;a->DisplayTopology.HardwareVersion=Platform.HwVersion;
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
        !A830ScanoutFits(primary->Physical,primary->Pitch,adapter->DisplayInfo.Width,adapter->DisplayInfo.Height,MAXULONGLONG))))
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
        if(previousTop.Physical && (d->PendingHdr || (d->PendingFormat!=D3DDDIFMT_A8R8G8B8 &&
           d->PendingFormat!=D3DDDIFMT_X8R8G8B8 && d->PendingFormat!=D3DDDIFMT_A8B8G8R8)))return STATUS_NOT_SUPPORTED;
        overlay=&previousTop;
    }
    const A830_OVERLAY *newTop=overlay?overlay:&d->PendingOverlay;
    const A830_OVERLAY *newBase=primary?&primary->Scaled:&d->PendingScaled;
    if(newBase->Physical && newTop->Physical &&
       (newTop->SourceWidth!=newTop->Width || newTop->SourceHeight!=newTop->Height))return STATUS_NOT_SUPPORTED;
    InterlockedIncrement64(&d->OwnershipSequence);InterlockedIncrement64(&d->Queued);
    if(primary){
        InterlockedExchange(&adapter->RequestedBaseLayer,(LONG)primary->LayerIndex);
        d->PendingAddress=primary->Address;d->PendingPresentId=primary->PresentId;d->PendingPitch=primary->Pitch;
        InterlockedExchange64(&d->PendingPhysical,(LONG64)primary->Physical);
        d->PendingFormat=primary->Format;d->PendingHdr=primary->Hdr;
        d->PendingScaled=primary->Scaled;
    }
    if(overlay){
        d->PendingOverlay=*overlay;
    }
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
NTSTATUS A830DpuQueue(PVOID context,ULONGLONG physical,ULONG pitch,ULONGLONG address,ULONG format,BOOLEAN hdr,ULONGLONG presentId) {
    A830_PRIMARY_FLIP primary={physical,address,presentId,pitch,format,hdr};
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
            if(enabled && (!ReadAcquire(&d->IrqActive) || d->LtpoIdle))SetPoll(d,GpuNow()+10000);
        }
    }
    KeReleaseSpinLock(&a->QueueLock,old);
}
VOID A830DpuRestoreRegisters(PVOID context) {
    A830_DPU *d=((A830_ADAPTER *)context)->Dpu;
    if(!d || !d->Enabled || d->Restored)return;
    RestoreTransaction(d);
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
        for(ULONG j=1;j<RTL_NUMBER_OF(d->Pipes[i].OriginalColor);j++)Write(d,d->Pipes[i].Base+0x700+j*4,d->Pipes[i].OriginalColor[j]);
        Write(d,d->Pipes[i].Base+0x700,d->Pipes[i].OriginalColor[0]);
    }
    if(d->OverlayMask || d->ScaledPrimaryProgrammed){
        A830_OVERLAY disabled={0};ProgramOverlay(d,&disabled,&disabled);
        d->Ctls[0].Mask|=d->OverlayFlush;d->OverlayChanged=FALSE;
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
