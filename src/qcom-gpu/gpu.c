#include "gpu.h"
#include "regs.h"
#include "tables.h"
#include "context-protocol.h"

#define GPU_FENCE_WORDS 27u
#define GPU_RING_MASK (GPU_RING_WORDS-1)

C_ASSERT(GPU_RING_FENCES*(GPU_FENCE_WORDS+6u)>GPU_RING_MASK);

static VOID Emit(GPU *g,ULONG value) {
    ((PULONG)g->Ring.Cpu)[g->WriteIndex++&GPU_RING_MASK]=value;
}
static VOID Flush(GPU *g) {
    KeMemoryBarrier();
    Gw(g,REG_A6XX_CP_RB_WPTR,g->WriteIndex&GPU_RING_MASK);
}
static NTSTATUS Idle(GPU *g) {
    Flush(g);
    return GpuPoll(g->Registers,REG_A6XX_CP_RB_RPTR*4,GPU_RING_MASK,g->WriteIndex&GPU_RING_MASK,1000000);
}
typedef struct { LIST_ENTRY Entry; KEVENT Event; } GPU_FENCE_WAIT;

VOID GpuNotifyWaiters(GPU *g) {
    KIRQL old;
    KeAcquireSpinLock(&g->WaitLock,&old);
    for(PLIST_ENTRY entry=g->FenceWaits.Flink;entry!=&g->FenceWaits;entry=entry->Flink) {
        GPU_FENCE_WAIT *wait=CONTAINING_RECORD(entry,GPU_FENCE_WAIT,Entry);
        KeSetEvent(&wait->Event,IO_NO_INCREMENT,FALSE);
    }
    BOOLEAN wakeAll=!g->Online || g->Fault!=0;
    for(PLIST_ENTRY entry=g->DirectWaits.Flink;entry!=&g->DirectWaits;entry=entry->Flink) {
        GPU_DIRECT_WAIT *wait=CONTAINING_RECORD(entry,GPU_DIRECT_WAIT,Entry);
        if(wakeAll || ReadAcquire(wait->Flag)>0)
            KeSetEvent(wait->Event,IO_NO_INCREMENT,FALSE);
    }
    KeReleaseSpinLock(&g->WaitLock,old);
}
NTSTATUS GpuRegisterDirectWait(GPU *g,GPU_DIRECT_WAIT *wait) {
    KIRQL old;
    KeAcquireSpinLock(&g->WaitLock,&old);
    ULONG slot=MAXULONG;
    for(ULONG i=0;i<GPU_MAX_DIRECT_WAITERS;i++)if(!g->DirectFlags[i]){slot=i;break;}
    if(slot==MAXULONG){KeReleaseSpinLock(&g->WaitLock,old);return STATUS_INSUFFICIENT_RESOURCES;}
    wait->Slot=slot;
    WritePointerRelease((PVOID volatile *)&g->DirectFlags[slot],(PVOID)wait->Flag);
    LONG limit=ReadNoFence(&g->DirectFlagLimit);
    if((LONG)(slot+1)>limit)WriteRelease(&g->DirectFlagLimit,(LONG)(slot+1));
    InsertTailList(&g->DirectWaits,&wait->Entry);
    KeReleaseSpinLock(&g->WaitLock,old);
    return STATUS_SUCCESS;
}
VOID GpuUnregisterDirectWait(GPU *g,GPU_DIRECT_WAIT *wait) {
    KIRQL old;
    KeAcquireSpinLock(&g->WaitLock,&old);
    RemoveEntryList(&wait->Entry);
    WritePointerRelease((PVOID volatile *)&g->DirectFlags[wait->Slot],NULL);
    KeReleaseSpinLock(&g->WaitLock,old);
    if(g->Synchronize)g->Synchronize(g->Host);
}
BOOLEAN GpuDirectWaiterArmed(const GPU *g) {
    LONG limit=ReadAcquire(&g->DirectFlagLimit);
    for(LONG i=0;i<limit;i++) {
        volatile LONG *flag=(volatile LONG *)ReadPointerAcquire((PVOID const volatile *)&g->DirectFlags[i]);
        if(flag && ReadNoFence(flag)>0)return TRUE;
    }
    return FALSE;
}

NTSTATUS GpuWait(GPU *g,ULONGLONG fence,ULONGLONG timeout) {
    if(fence>g->Submitted || timeout>100000000)return STATUS_INVALID_PARAMETER;
    if(!fence)return STATUS_SUCCESS;
    ULONGLONG end=GpuNow()+timeout;
    GPU_FENCE_WAIT wait;
    KeInitializeEvent(&wait.Event,SynchronizationEvent,FALSE);
    KIRQL old;
    KeAcquireSpinLock(&g->WaitLock,&old);
    InsertTailList(&g->FenceWaits,&wait.Entry);
    InterlockedIncrement(&g->Waiters);
    KeReleaseSpinLock(&g->WaitLock,old);
    NTSTATUS status;
    for(;;) {
        KeAcquireSpinLock(&g->RingLock,&old);
        BOOLEAN ready=g->Online || (g->Powered && g->Stage==6);
        ULONG completed=ready?GpuCompleted(g):0,fault=g->Fault;
        KeReleaseSpinLock(&g->RingLock,old);
        if(completed>=fence){status=STATUS_SUCCESS;break;}
        if(!ready || fault){status=fault?(NTSTATUS)fault:STATUS_DEVICE_NOT_READY;break;}
        ULONGLONG now=GpuNow();
        if(now>=end){status=STATUS_IO_TIMEOUT;break;}
        LARGE_INTEGER delay;delay.QuadPart=-(LONGLONG)(end-now);
        KeWaitForSingleObject(&wait.Event,Executive,KernelMode,FALSE,&delay);
    }
    KeAcquireSpinLock(&g->WaitLock,&old);
    RemoveEntryList(&wait.Entry);
    InterlockedDecrement(&g->Waiters);
    KeReleaseSpinLock(&g->WaitLock,old);
    return status;
}

static VOID PipeFence(GPU *g,ULONG offset,ULONG sequence,BOOLEAN irq) {
    ULONGLONG address=g->Memory.Address+offset;
    Emit(g,GpuContextPacket(CP_EVENT_WRITE,4));Emit(g,0x31|(1u<<27)|(irq?(1u<<31):0));
    Emit(g,(ULONG)address);Emit(g,(ULONG)(address>>32));Emit(g,sequence);
}

static VOID Fence(GPU *g) {
    ULONG sequence=(ULONG)++g->Submitted;
    g->FenceIndices[sequence%GPU_RING_FENCES]=g->WriteIndex;
    ULONGLONG bvAddress=g->Memory.Address+8;
    Emit(g,GpuContextPacket(CP_THREAD_CONTROL,1));Emit(g,1);
    Emit(g,GpuContextPacket(CP_EVENT_WRITE,1));Emit(g,0x18);
    Emit(g,GpuContextPacket(CP_EVENT_WRITE,1));Emit(g,0x19);
    Emit(g,GpuContextPacket(CP_THREAD_CONTROL,1));Emit(g,2);
    PipeFence(g,8,sequence,FALSE);
    Emit(g,GpuContextPacket(CP_THREAD_CONTROL,1));Emit(g,1);
    Emit(g,GpuContextPacket(CP_WAIT_TIMESTAMP,4));Emit(g,0);
    Emit(g,(ULONG)bvAddress);Emit(g,(ULONG)(bvAddress>>32));Emit(g,sequence);
    PipeFence(g,0,sequence,TRUE);
    Emit(g,GpuContextPacket(CP_THREAD_CONTROL,1));Emit(g,3);
}
NTSTATUS GpuSubmit(GPU *g,GPU_BO *bo,ULONG offset,ULONG words) {
    GPU_COMMAND entry={bo,offset,words};
    return GpuSubmitBatch(g,&entry,1);
}
NTSTATUS GpuSubmitBatch(GPU *g,const GPU_COMMAND *entries,ULONG count) {
    if(g->Fault)return (NTSTATUS)g->Fault;
    if(!g->Online || !entries || !count || count>GPU_MAX_COMMANDS)return STATUS_INVALID_PARAMETER;
    GPU_IB ibs[GPU_MAX_COMMANDS];
    for(ULONG i=0;i<count;i++) {
        const GPU_COMMAND *s=entries+i;
        if(!s->Buffer || !s->Words || s->Words>0xFFFFF || (s->Offset&3))return STATUS_INVALID_PARAMETER;
        GPU_BO *bo=s->Buffer;
        if(!bo->Mdl || !bo->Address || s->Offset>bo->Size || s->Words>(bo->Size-s->Offset)/4)return STATUS_INVALID_PARAMETER;
        ibs[i].Address=bo->Address+s->Offset;ibs[i].Words=s->Words;
    }
    return GpuSubmitRootBatch(g,ibs,count,0,0,NULL);
}
NTSTATUS GpuSubmitRootBatch(GPU *g,const GPU_IB *entries,ULONG count,ULONGLONG root,ULONGLONG cookie,PULONGLONG fence) {
    if(g->Fault)return (NTSTATUS)g->Fault;
    if(!g->Online || !entries || !count || count>GPU_MAX_COMMANDS)return STATUS_INVALID_PARAMETER;
    for(ULONG i=0;i<count;i++)if(!entries[i].Words || entries[i].Words>0xfffff ||
        (entries[i].Address&3) || !entries[i].Address || entries[i].Address>=0x8000000000ULL ||
        (ULONGLONG)entries[i].Words*4>0x8000000000ULL-entries[i].Address)return STATUS_INVALID_PARAMETER;
    return GpuSubmitPreparedBatch(g,entries,count,root,cookie,fence);
}
NTSTATUS GpuSubmitPreparedBatch(GPU *g,const GPU_IB *entries,ULONG count,ULONGLONG root,ULONGLONG cookie,PULONGLONG fence) {
    if(g->Fault)return (NTSTATUS)g->Fault;
    if(!g->Online || !entries || !count || count>GPU_MAX_COMMANDS)return STATUS_INVALID_PARAMETER;
    KIRQL old;KeAcquireSpinLock(&g->RingLock,&old);
    if(!g->Online || !g->Ring.Mdl || !g->Ring.Cpu || !g->Memory.Mdl || !g->Memory.Cpu){KeReleaseSpinLock(&g->RingLock,old);return STATUS_DEVICE_NOT_READY;}
    ULONGLONG defaultRoot=g->Vm[0].Tables.Physical;if(!root)root=defaultRoot;
    if(!root || (root&4095) || (root>>44)){KeReleaseSpinLock(&g->RingLock,old);return STATUS_INVALID_PARAMETER;}
    BOOLEAN changed=root!=(g->LastRoot?g->LastRoot:defaultRoot);
    BOOLEAN switched=(!g->LastContextValid || cookie!=g->LastContextCookie);
    GPU_U32 contextWords[GPU_PAGETABLE_PREAMBLE_MAX_WORDS];
    ULONG n=changed?GpuBuildPageTablePreamble(contextWords,RTL_NUMBER_OF(contextWords),g->Memory.Address,(ULONG)g->Submitted,root):
        switched?GpuBuildContextPreamble(contextWords,RTL_NUMBER_OF(contextWords),g->Memory.Address,(ULONG)g->Submitted):0;
    if((changed || switched) && !n){KeReleaseSpinLock(&g->RingLock,old);return STATUS_INVALID_PARAMETER;}
    ULONG needed=4*count+4+GPU_FENCE_WORDS+n+(n?4:0);
    if(g->WriteIndex-g->ReadIndex+needed>GPU_RING_MASK) {
        ULONG completed=GpuCompleted(g);
        if(completed)g->ReadIndex=g->FenceIndices[completed%GPU_RING_FENCES];
    }
    if(g->WriteIndex-g->ReadIndex+needed>GPU_RING_MASK || g->Submitted>=MAXULONG-1) {
        KeReleaseSpinLock(&g->RingLock,old);return STATUS_DEVICE_BUSY;
    }
    BOOLEAN wake=!g->GovernorActive;
    if(wake && g->Ifpc) {
        Gw(g,REG_A6XX_GMU_HOST2GMU_INTR_SET,1u<<30);
        NTSTATUS status=GpuPoll(g->Registers,REG_A6XX_GMU_GMU2HOST_INTR_INFO*4,1u<<31,1u<<31,2000);
        Gw(g,REG_A6XX_GMU_GMU2HOST_INTR_CLR,1u<<31);
        if(NT_SUCCESS(status))status=GpuPoll(g->Registers,REG_A6XX_GMU_AO_AHB_FENCE_CTRL*4,MAXULONG,0,2000);
        if(NT_SUCCESS(status))status=GpuPoll(g->Registers,REG_A8XX_GMU_PWR_CLK_STATUS*4,3,0,100);
        if(!NT_SUCCESS(status)) {
            Gw(g,REG_A6XX_GMU_HOST2GMU_INTR_SET,1u<<31);
            KeReleaseSpinLock(&g->RingLock,old);return status;
        }
        Gw(g,REG_A6XX_GMU_AHB_FENCE_STATUS_CLR,1);
    }
    wake=wake || g->GovernorParked;
    g->GovernorParked=FALSE;
    g->GovernorActive=TRUE;
    WriteRelease8(&g->GxAwake,TRUE);
    if(n) {
        Emit(g,GpuContextPacket(CP_THREAD_CONTROL,1));Emit(g,0x80000001);
        for(ULONG i=0;i<n;i++)Emit(g,contextWords[i]);
        Emit(g,GpuContextPacket(CP_THREAD_CONTROL,1));Emit(g,3);
    }
    if(switched || changed){g->LastContextCookie=cookie;g->LastContextValid=TRUE;}g->LastRoot=root;
    Emit(g,GpuContextPacket(CP_SET_MARKER,1));Emit(g,0x101);
    for(ULONG i=0;i<count;i++) {
        const GPU_IB *s=entries+i;
        Emit(g,GpuContextPacket(CP_INDIRECT_BUFFER,3));Emit(g,(ULONG)s->Address);Emit(g,(ULONG)(s->Address>>32));Emit(g,s->Words);
    }
    Fence(g);
    if(g->Ifpc){Emit(g,GpuContextPacket(CP_SET_MARKER,1));Emit(g,0x100);}
    if(fence)*fence=g->Submitted;
    Flush(g);
    KeReleaseSpinLock(&g->RingLock,old);
    if(wake)GpuWakeGovernor(g);
    return STATUS_SUCCESS;
}
static NTSTATUS Microcode(GPU *g,GPU_BO *bo,PCWSTR name,ULONGLONG address) {
    PUCHAR data=NULL;ULONG size=0;
    NTSTATUS status=GpuFirmware(NULL,name,0x40000,&data,&size);
    if(!NT_SUCCESS(status))return status;
    if(size<8 || (size&3))status=STATUS_INVALID_IMAGE_FORMAT;
    else {
        status=GpuAllocate(bo,size-4);
        if(NT_SUCCESS(status)) {
            RtlCopyMemory(bo->Cpu,data+4,size-4);status=GpuMap(g,0,bo,address);
        }
    }
    ExFreePoolWithTag(data,GPU_TAG);return status;
}
static VOID Pipe(GPU *g,ULONG pipe) {
    Gw(g,REG_A8XX_CP_APERTURE_CNTL_HOST,pipe<<12);
    Gr(g,REG_A8XX_CP_APERTURE_CNTL_HOST);
}
static VOID PatchPwrupReglist(GPU *g) {
    PULONG lock=(PULONG)(g->Memory.Cpu+256);
    PULONG dest=lock+4;
    lock[0]=lock[1]=lock[2]=0;
    Pipe(g,0);
    ULONG ifpcCount=0;
    for(ULONG i=0;i<RTL_NUMBER_OF(GpuIfpcRegisters);i++) {
        *dest++=GpuIfpcRegisters[i];*dest++=Gr(g,GpuIfpcRegisters[i]);ifpcCount++;
    }
    for(ULONG i=0;i<64;i++) {
        *dest++=REG_A8XX_CP_PROTECT_GLOBAL_BASE+i;*dest++=Gr(g,REG_A8XX_CP_PROTECT_GLOBAL_BASE+i);ifpcCount++;
    }
    ULONG pwrupCount=0;
    for(ULONG i=0;i<RTL_NUMBER_OF(GpuPwrupRegisters);i++) {
        *dest++=GpuPwrupRegisters[i];*dest++=Gr(g,GpuPwrupRegisters[i]);pwrupCount++;
    }
    for(ULONG i=0;i<20;i++) {
        *dest++=REG_A8XX_TPL1_BICUBIC_WEIGHTS_TABLE_BASE+i;*dest++=Gr(g,REG_A8XX_TPL1_BICUBIC_WEIGHTS_TABLE_BASE+i);pwrupCount++;
    }
    ULONG dynCount=0;
    for(ULONG pipe=1;pipe<=7;pipe++) {
        if(pipe==3)continue;
        Pipe(g,pipe);
        for(ULONG i=0;i<RTL_NUMBER_OF(GpuDynPwrupRegisters);i++) {
            if(!(GpuDynPwrupRegisters[i].Pipes&(1u<<pipe)))continue;
            *dest++=pipe<<12;*dest++=GpuDynPwrupRegisters[i].Register;*dest++=Gr(g,GpuDynPwrupRegisters[i].Register);dynCount++;
        }
    }
    Pipe(g,0);
    lock[3]=(ifpcCount&255u)|((pwrupCount&255u)<<8)|((dynCount&65535u)<<16);
    KeMemoryBarrier();
}
static NTSTATUS Buffers(GPU *g) {

    NTSTATUS status=Microcode(g,&g->Sqe,L"\\SystemRoot\\System32\\drivers\\qcom-gpu\\gen80000_sqe.fw",0x40010000);
    if(NT_SUCCESS(status))status=Microcode(g,&g->Aqe,L"\\SystemRoot\\System32\\drivers\\qcom-gpu\\gen80000_aqe.fw",0x40030000);
    if(NT_SUCCESS(status))status=GpuAllocate(&g->Memory,4096);
    if(NT_SUCCESS(status))status=GpuMap(g,0,&g->Memory,0x40000000);
    if(NT_SUCCESS(status))status=GpuAllocate(&g->Ring,GPU_RING_WORDS*sizeof(ULONG));
    if(NT_SUCCESS(status))status=GpuMap(g,0,&g->Ring,0x40040000);
    return status;
}
static NTSTATUS Core(GPU *g) {

    Gw(g,REG_A6XX_GMU_HOST2GMU_INTR_SET,1u<<30);
    NTSTATUS status=GpuPoll(g->Registers,REG_A6XX_GMU_GMU2HOST_INTR_INFO*4,0x80000000,0x80000000,100000);
    Gw(g,REG_A6XX_GMU_GMU2HOST_INTR_CLR,0x80000000);
    if(!NT_SUCCESS(status))return status;
    g->Stage=6;
    Pipe(g,0);Gw(g,REG_A6XX_GBIF_HALT,0);Gw(g,REG_A8XX_RBBM_GBIF_HALT,0);
    if((g->Llc=GpuLlc(g,TRUE))!=FALSE){Gw(g,REG_A6XX_GBIF_SCACHE_CNTL1,0x09249249u);Gw(g,REG_A6XX_GBIF_SCACHE_CNTL0,0x02492500u);}
    Gw(g,REG_A6XX_RBBM_SECVID_TSB_CNTL,0);Gw64(g,REG_A6XX_RBBM_SECVID_TSB_TRUSTED_BASE,0);Gw(g,REG_A6XX_RBBM_SECVID_TSB_TRUSTED_SIZE,0);
    Gw(g,REG_A8XX_RBBM_PERFCTR_GPU_BUSY_MASKED,MAXULONG);
    for(ULONG i=0;i<RTL_NUMBER_OF(GpuRegisters);i++)for(ULONG p=0;p<3;p++)if(GpuRegisters[i].Pipes&(1u<<p)) {
        if(GpuRegisters[i].Register==REG_A8XX_RB_GC_GMEM_PROTECT)continue;
        Pipe(g,p);Gw(g,GpuRegisters[i].Register,GpuRegisters[i].Value);
    }
    Pipe(g,0);
    Gw64(g,REG_A8XX_UCHE_CCHE_GC_GMEM_RANGE_MIN,0x4000000);Gw64(g,REG_A8XX_SP_HLSQ_GC_GMEM_RANGE_MIN,0x4000000);
    static const ULONG traps[]={REG_A8XX_UCHE_WRITE_THRU_BASE,REG_A8XX_UCHE_TRAP_BASE,REG_A8XX_UCHE_CCHE_WRITE_THRU_BASE,REG_A8XX_UCHE_CCHE_TRAP_BASE};
    for(ULONG i=0;i<RTL_NUMBER_OF(traps);i++)Gw64(g,traps[i],0x1FFFFFFFFF000ULL);
    Gw(g,REG_A6XX_SP_NC_MODE_CNTL,0x26);Gw(g,REG_A6XX_TPL1_NC_MODE_CNTL,6);
    for(ULONG p=1;p<=2;p++){Pipe(g,p);Gw(g,REG_A8XX_GRAS_NC_MODE_CNTL,0x60);}
    Pipe(g,1);Gw(g,REG_A8XX_RB_CCU_NC_MODE_CNTL,6);Gw(g,REG_A8XX_RB_CMP_NC_MODE_CNTL,0x20006);
    for(ULONG p=1;p<=7;p++) {
        if(p==3)continue;
        Pipe(g,p);Gw(g,REG_A8XX_CP_APRIV_CNTL_PIPE,p==1?0x6F:0xF);
        Gw(g,REG_A8XX_CP_HW_FAULT_STATUS_MASK_PIPE,0xFFFFFFFF);
        Gw(g,REG_A8XX_CP_INTERRUPT_STATUS_MASK_PIPE,0xFFFFFFFF);
    }
    Pipe(g,0);Gw(g,REG_A8XX_CP_INTERRUPT_STATUS_MASK_GLOBAL,0xFFFFFFFF);
    Gw(g,REG_A8XX_RBBM_INT_0_MASK,A8XX_RBBM_INT_0_MASK);
    Gw64(g,REG_A8XX_CP_SQE_INSTR_BASE,g->Sqe.Address);
    Gw64(g,REG_A8XX_CP_AQE_INSTR_BASE_0,g->Aqe.Address);
    Gw64(g,REG_A6XX_CP_RB_BASE,g->Ring.Address);Gw(g,REG_A6XX_CP_RB_CNTL,0x20C);
    Gw64(g,REG_A6XX_CP_RB_RPTR_ADDR,g->Memory.Address+64);Gw64(g,REG_A8XX_CP_RB_RPTR_ADDR_BV,g->Memory.Address+68);
    g->WriteIndex=g->ReadIndex=0;Gw(g,REG_A8XX_CP_SQE_CNTL,1);
    Emit(g,GpuContextPacket(CP_THREAD_CONTROL,1));Emit(g,1u<<27);
    Emit(g,GpuContextPacket(CP_ME_INIT,7));Emit(g,0x14B);Emit(g,3);Emit(g,0x20000000);Emit(g,2);
    Emit(g,(ULONG)g->Memory.Address+256);Emit(g,(ULONG)(g->Memory.Address>>32));Emit(g,0x80000000);

    status=Idle(g);if(!NT_SUCCESS(status))return status;
    Emit(g,GpuContextPacket(CP_SET_SECURE_MODE,1));Emit(g,0);

    status=Idle(g);if(!NT_SUCCESS(status))return status;
    Pipe(g,1);Gw(g,REG_A8XX_RB_GC_GMEM_PROTECT,0x0C000000);Pipe(g,0);
    PatchPwrupReglist(g);
    Gw(g,REG_A8XX_RBBM_CGC_0_PC,0x702);
    Gw(g,0x23B09,0);Gw(g,0x23B0A,0x110111);Gw(g,0x23B0B,0x55555);
    Gw(g,REG_A8XX_RBBM_CLOCK_CNTL_GLOBAL,1);Gw(g,REG_A8XX_RBBM_CGC_GLOBAL_LOAD_CMD,1);Gw(g,REG_A8XX_RBBM_CGC_P2S_TRIG_CMD,1);
    status=GpuPoll(g->Registers,REG_A8XX_RBBM_CGC_P2S_STATUS*4,1,1,100);
    if(!NT_SUCCESS(status))return status;
    Gw(g,REG_A8XX_RBBM_CLOCK_CNTL_GLOBAL,0);
    Gw(g,0x23b0e,0xff000000);
    g->Stage=6;
    Emit(g,GpuContextPacket(CP_THREAD_CONTROL,1));Emit(g,3);
    Emit(g,GpuContextPacket(CP_SET_MARKER,1));Emit(g,0x101);
    Emit(g,GpuContextPacket(CP_MEM_WRITE,3));Emit(g,(ULONG)g->Memory.Address+128);Emit(g,0);Emit(g,0x08308750);
    Fence(g);
    if(g->Ifpc){Emit(g,GpuContextPacket(CP_SET_MARKER,1));Emit(g,0x100);}
    Flush(g);status=GpuWait(g,g->Submitted,10000000);
    if(NT_SUCCESS(status))status=Idle(g);
    if(NT_SUCCESS(status) && *(volatile ULONG *)(g->Memory.Cpu+128)!=0x08308750)status=STATUS_DEVICE_DATA_ERROR;
    if(NT_SUCCESS(status) && g->Ifpc)Gw(g,REG_A6XX_GMU_HOST2GMU_INTR_SET,0x80000000u);
    return status;
}
static NTSTATUS StartLocked(GPU *g) {
    KIRQL contextIrql;KeAcquireSpinLock(&g->RingLock,&contextIrql);g->LastContextValid=FALSE;g->LastContextCookie=g->LastRoot=0;KeReleaseSpinLock(&g->RingLock,contextIrql);
    if(g->StatusBuffer.Cpu) {
        InterlockedExchange64((volatile LONG64 *)&((GPU_STATUS *)g->StatusBuffer.Cpu)->Completed,0);
        InterlockedIncrement((volatile LONG *)&((GPU_STATUS *)g->StatusBuffer.Cpu)->Generation);
    }
    GpuSetFault(g,0);g->Submitted=0;g->Sequence=0;g->GmuResetReleased=FALSE;g->Ifpc=FALSE;
    g->GovernorActive=FALSE;g->GovernorParked=FALSE;g->GxAwake=FALSE;
    g->PerfLast=g->BusyLast=g->IdleDue=g->LastCompleted=0;
    g->WatchdogDue=g->IrqPendingSince=0;
    g->ThermalLast=g->ThermalStep=0;
    g->TemperatureAverage=MINLONG;
    g->Stage=1;
    NTSTATUS status=GpuPower(g,TRUE);
    if(NT_SUCCESS(status)){g->Powered=TRUE;g->Stage=2;status=GpuMmuStart(g);}
    if(NT_SUCCESS(status))status=Buffers(g);
    if(NT_SUCCESS(status)){g->Stage=3;status=GpuGmuStart(g);}
    if(NT_SUCCESS(status))status=Core(g);
    if(NT_SUCCESS(status)) {
        KIRQL old;KeAcquireSpinLock(&g->RingLock,&old);g->Stage=7;g->Online=TRUE;KeReleaseSpinLock(&g->RingLock,old);
    }
    else {GpuSetFault(g,(ULONG)status);GpuStop(g);}
    return status;
}
static VOID StopLocked(GPU *g) {
    KIRQL old;KeAcquireSpinLock(&g->RingLock,&old);g->Online=FALSE;WriteRelease8(&g->GxAwake,FALSE);KeReleaseSpinLock(&g->RingLock,old);
    GpuNotifyWaiters(g);
    if(g->Powered && g->Stage>=6) {
        Gw(g,REG_A8XX_GMU_GMU_PWR_COL_KEEPALIVE,0);
        BOOLEAN gxOn=TRUE;
        if(g->Ifpc && !g->GovernorActive) {
            Gw(g,REG_A6XX_GMU_HOST2GMU_INTR_SET,1u<<30);
            NTSTATUS oob=GpuPoll(g->Registers,REG_A6XX_GMU_GMU2HOST_INTR_INFO*4,0x80000000u,0x80000000u,100000);
            Gw(g,REG_A6XX_GMU_GMU2HOST_INTR_CLR,0x80000000u);
            gxOn=NT_SUCCESS(oob) && !(Gr(g,REG_A8XX_GMU_PWR_CLK_STATUS)&3);
        }
        if(gxOn) {
            Gw(g,REG_A8XX_CP_SQE_CNTL,3);
            for(ULONG bit=1;bit<=2;bit++) {
                Gw(g,REG_A6XX_GBIF_HALT,bit);GpuPoll(g->Registers,0x3C46*4,bit,bit,10000);
            }
            Gw(g,REG_A6XX_GBIF_HALT,0);
        }
        Gw(g,REG_A6XX_GMU_HOST2GMU_INTR_SET,0x80000000u);
    }
    if(g->Powered && g->Stage>=3)GpuGmuStop(g);
    g->Llc=GpuLlc(g,FALSE);
    BOOLEAN powered=g->Powered;g->Powered=FALSE;KeMemoryBarrier();
    if(g->Synchronize)g->Synchronize(g->Host);
    if(powered)GpuMmuStop(g);
    GPU_BO *internal[]={&g->Cache,&g->Dummy,&g->Debug,&g->Log,&g->Hfi,&g->Sqe,&g->Aqe,&g->Ring,&g->Memory};
    for(ULONG i=0;i<RTL_NUMBER_OF(internal);i++)GpuFree(internal[i]);
    if(g->ClockMask)GpuPower(g,FALSE);
}

NTSTATUS GpuStart(GPU *g) {
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    KeWaitForSingleObject(&g->PowerLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=StartLocked(g);KeReleaseMutex(&g->PowerLock,FALSE);KeReleaseMutex(&g->MappingLock,FALSE);return status;
}
VOID GpuStop(GPU *g) {
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    KeWaitForSingleObject(&g->PowerLock,Executive,KernelMode,FALSE,NULL);
    StopLocked(g);KeReleaseMutex(&g->PowerLock,FALSE);KeReleaseMutex(&g->MappingLock,FALSE);
}
