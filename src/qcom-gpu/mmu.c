#include "gpu.h"
#include "mmu-table.h"

static NTSTATUS Allocate(GPU_BO *bo,ULONG size,MEMORY_CACHING_TYPE cache,BOOLEAN kernelMap) {
    if(!size || size>(kernelMap?GPU_BUFFER_LIMIT:GPU_MAX_BUFFER_SIZE))return STATUS_INVALID_BUFFER_SIZE;
    size=(size+4095)&~4095u;
    PHYSICAL_ADDRESS low={0},high,skip={0};high.QuadPart=0xFFFFFFFFFFF;
    BOOLEAN large=size>=0x200000;
    ULONG flags=MM_ALLOCATE_FULLY_REQUIRED|(large?MM_ALLOCATE_PREFER_CONTIGUOUS:0);
    bo->Mdl=MmAllocatePagesForMdlEx(low,high,skip,size,cache,flags|(large?MM_ALLOCATE_FAST_LARGE_PAGES:0));
    if(!bo->Mdl && large)bo->Mdl=MmAllocatePagesForMdlEx(low,high,skip,size,cache,flags);
    if(!bo->Mdl && !kernelMap && size>=64u*1024*1024)
        bo->Mdl=MmAllocatePagesForMdlEx(low,high,skip,size,cache,MM_ALLOCATE_FULLY_REQUIRED);
    if(!bo->Mdl)return STATUS_INSUFFICIENT_RESOURCES;
    if(kernelMap) {
        bo->Cpu=MmMapLockedPagesSpecifyCache(bo->Mdl,KernelMode,cache,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute);
        if(!bo->Cpu){MmFreePagesFromMdl(bo->Mdl);ExFreePool(bo->Mdl);bo->Mdl=NULL;return STATUS_INSUFFICIENT_RESOURCES;}
    }
    bo->Size=size;bo->Physical=(ULONGLONG)MmGetMdlPfnArray(bo->Mdl)[0]<<12;
    KeMemoryBarrier();
    bo->Cached=cache==MmCached;
    if(kernelMap && bo->Cached)KeFlushIoBuffers(bo->Mdl,TRUE,TRUE);
    return STATUS_SUCCESS;
}
NTSTATUS GpuAllocate(GPU_BO *bo,ULONG size){return Allocate(bo,size,MmWriteCombined,TRUE);}
NTSTATUS GpuAllocateCached(GPU_BO *bo,ULONG size){return Allocate(bo,size,MmCached,TRUE);}
NTSTATUS GpuAllocateClient(GPU_BO *bo,ULONG size,BOOLEAN cached) {
    return Allocate(bo,size,cached?MmCached:MmWriteCombined,FALSE);
}
NTSTATUS GpuAllocateContiguous(GPU_BO *bo,ULONG size,MEMORY_CACHING_TYPE cache,ULONGLONG maximum,ULONG boundary) {
    if(!size || size>GPU_BUFFER_LIMIT || maximum<size-1)return STATUS_INVALID_BUFFER_SIZE;
    PHYSICAL_ADDRESS low={0},high,skip;high.QuadPart=maximum;skip.QuadPart=boundary;
    size=(size+4095)&~4095u;
    PUCHAR cpu=MmAllocateContiguousMemorySpecifyCache(size,low,high,skip,cache);
    if(!cpu)return STATUS_INSUFFICIENT_RESOURCES;
    PMDL mdl=IoAllocateMdl(cpu,size,FALSE,FALSE,NULL);
    if(!mdl){MmFreeContiguousMemory(cpu);return STATUS_INSUFFICIENT_RESOURCES;}
    MmBuildMdlForNonPagedPool(mdl);
    bo->Cpu=cpu;bo->Mdl=mdl;bo->Size=size;bo->Physical=MmGetPhysicalAddress(cpu).QuadPart;
    bo->Contiguous=TRUE;bo->Cached=cache==MmCached;
    RtlZeroMemory(cpu,size);KeMemoryBarrier();
    if(bo->Cached)KeFlushIoBuffers(mdl,TRUE,TRUE);
    return STATUS_SUCCESS;
}
NTSTATUS GpuPin(GPU_BO *bo,PVOID address,ULONG size) {
    PMDL mdl=IoAllocateMdl(address,size,FALSE,FALSE,NULL);
    if(!mdl)return STATUS_INSUFFICIENT_RESOURCES;
    __try {
        MmProbeAndLockPages(mdl,UserMode,IoModifyAccess);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        IoFreeMdl(mdl);
        return GetExceptionCode();
    }
    PPFN_NUMBER pages=MmGetMdlPfnArray(mdl);
    for(ULONG i=0;i<size/PAGE_SIZE;i++) {
        if(pages[i]>0xFFFFFFFFULL) {
            MmUnlockPages(mdl);
            IoFreeMdl(mdl);
            return STATUS_INVALID_ADDRESS;
        }
    }
    bo->Mdl=mdl;
    bo->Size=size;
    bo->Physical=(ULONGLONG)pages[0]<<PAGE_SHIFT;
    bo->Cached=bo->Pinned=TRUE;
    return STATUS_SUCCESS;
}
ULONG GpuHugePhase(const GPU_BO *bo) {
    if(bo->Size<0x200000)return MAXULONG;
    const PFN_NUMBER *pfn=MmGetMdlPfnArray(bo->Mdl);
    ULONG pages=bo->Size>>PAGE_SHIFT;
    for(ULONG i=0;i+512<=pages;) {
        PFN_NUMBER base=pfn[i];
        ULONG rem=(ULONG)(base&511u);
        if(rem) {
            ULONG step=512u-rem;
            if(i+step+512>pages)break;
            if(pfn[i+step]==base+step)i+=step;
            else {i++;continue;}
        }
        base=pfn[i];
        BOOLEAN run=TRUE;
        for(ULONG j=1;j<512;j++)if(pfn[i+j]!=base+j){i+=j;run=FALSE;break;}
        if(run)return (ULONG)((512u-(i&511u))&511u);
    }
    return MAXULONG;
}
VOID GpuFree(GPU_BO *bo) {
    if(!bo->Mdl)return;
    if(bo->Pinned) {
        MmUnlockPages(bo->Mdl);
        IoFreeMdl(bo->Mdl);
    } else {
        if(bo->Contiguous)MmFreeContiguousMemory(bo->Cpu);
        else { if(bo->Cpu)MmUnmapLockedPages(bo->Cpu,bo->Mdl);MmFreePagesFromMdl(bo->Mdl); }
        ExFreePool(bo->Mdl);
    }
    RtlZeroMemory(bo,sizeof(*bo));
}
static NTSTATUS Tables(GPU_VM *vm) {
    if(vm->Tables.Mdl)return STATUS_SUCCESS;
    NTSTATUS status=GpuAllocateContiguous(&vm->Tables,vm->Bank==1?GMU_TABLE_BYTES:GPU_TABLE_BYTES,MmCached,0xFFFFFFFF,0);
    if(NT_SUCCESS(status)){vm->Used=1;vm->RootGeneration++;}
    return status;
}
static PUCHAR ContextBank(GPU *g,ULONG vm) {
    return g->Registers+0xA0000+g->CbBase+g->Vm[vm].Bank*4096;
}
static NTSTATUS SyncTlb(PUCHAR cb) {
    GpuWrite(cb,0x7F0,0);
    return GpuPoll(cb,0x7F4,1,0,10000);
}
static NTSTATUS Flush(GPU *g,ULONG vm) {
    PUCHAR cb=ContextBank(g,vm);
    KeMemoryBarrier();
    GpuWrite(cb,0x610,0);
    return SyncTlb(cb);
}
static BOOLEAN ContiguousBlock(const GPU_BO *bo,const PFN_NUMBER *pfn,ULONG first) {
    PFN_NUMBER base=pfn[first];
    if(base&511)return FALSE;
    if(bo->Contiguous)return TRUE;
    for(ULONG i=1;i<512;i++)if(pfn[first+i]!=base+i)return FALSE;
    return TRUE;
}
static NTSTATUS FlushRangeLocked(GPU *g,ULONG vm,ULONGLONG address,ULONGLONG size,BOOLEAN walk) {
    if(!size)return STATUS_SUCCESS;
    PUCHAR cb=ContextBank(g,vm);
    ULONGLONG pages=size>>PAGE_SHIFT;
    if(pages>64)return Flush(g,vm);
    KeMemoryBarrier();
    ULONG reg=walk?0x600:0x620;
    ULONGLONG first=address>>PAGE_SHIFT;
    for(ULONGLONG i=0;i<pages;i++)WRITE_REGISTER_ULONG64((PULONG64)(cb+reg),first+i);
    return SyncTlb(cb);
}
static NTSTATUS MapRangeLocked(GPU *g,ULONG vm,ULONGLONG address,ULONGLONG size,GPU_BO *bo,ULONGLONG offset,BOOLEAN zero,BOOLEAN flush) {
    if(vm>1 || !size || ((address|size|offset)&4095) || !address || address>=GPU_VA_END || size>GPU_VA_END-address ||
       (bo && (!bo->Mdl || offset>bo->Size || size>bo->Size-offset)))return STATUS_INVALID_PARAMETER;
    if(!g->Vm[vm].Tables.Mdl || !g->Vm[vm].Tables.Cpu || !g->Registers)return STATUS_DEVICE_NOT_READY;
    if(!bo && zero) {
        PUCHAR m=g->Registers+0xA0000;
        if(!g->Prr.Mdl) {
            NTSTATUS status=GpuAllocate(&g->Prr,4096);if(!NT_SUCCESS(status))return status;
            GpuWrite(m,0x6008,(ULONG)g->Prr.Physical);GpuWrite(m,0x600C,(ULONG)(g->Prr.Physical>>32));
        }
        PUCHAR cb=m+g->CbBase+g->Vm[vm].Bank*4096;
        ULONG actlr=GpuRead(cb,4);if(!(actlr&32))GpuWrite(cb,4,actlr|32);
    }
    PPFN_NUMBER pfn=bo?MmGetMdlPfnArray(bo->Mdl):NULL;
    ULONG attributes=0xE43;
    if(bo==&g->Sqe || bo==&g->Aqe)attributes|=0x80;
    else if(address<(vm?0x60000000:0x44000000))attributes&=~0x40u;
    else if(!vm && bo) {
        if(bo->Cached)attributes=0xF47;
        else if(g->Llc && !bo->NoLlc)attributes|=0xC;
    }
    BOOLEAN present=bo || zero;
    for(ULONGLONG at=0;at<size;) {
        ULONGLONG current=address+at,remaining=size-at;
        if(present) {
            if(bo && !(current&0x1fffff) && remaining>=0x200000 && ContiguousBlock(bo,pfn,(ULONG)((offset+at)>>12))) {
                PULONGLONG l2=L2Entry(g->Vm+vm,current,TRUE);
                if(!l2)return STATUS_INSUFFICIENT_RESOURCES;
                if(!*l2 || (*l2&3)==1){at+=0x200000;continue;}
            }
            if(!Entry(g->Vm+vm,current,TRUE))return STATUS_INSUFFICIENT_RESOURCES;
        } else if((current&0x1fffff) || remaining<0x200000) {
            PULONGLONG l2=L2Entry(g->Vm+vm,current,FALSE);
            if(l2 && (*l2&3)==1 && !Entry(g->Vm+vm,current,TRUE))return STATUS_INSUFFICIENT_RESOURCES;
        }
        at+=min(remaining,0x200000-(current&0x1fffff));
    }
    for(ULONGLONG at=0;at<size;) {
        ULONGLONG current=address+at,remaining=size-at;
        if(!(current&0x1fffff) && remaining>=0x200000) {
            PULONGLONG l2=L2Entry(g->Vm+vm,current,FALSE);
            if(l2 && (!*l2 || (*l2&3)==1)) {
                if(bo && ContiguousBlock(bo,pfn,(ULONG)((offset+at)>>12))) {
                    *l2=((ULONGLONG)pfn[(offset+at)>>12]<<12)|(attributes&~2ULL);
                    at+=0x200000;continue;
                }
                if(!present && (*l2&3)==1) {
                    *l2=0;at+=0x200000;continue;
                }
            }
        }
        ULONG count=(ULONG)(min(remaining,0x200000-(current&0x1fffff))>>12);
        PULONGLONG p=Entry(g->Vm+vm,current,present);
        if(p)for(ULONG i=0;i<count;i++)p[i]=bo?((ULONGLONG)pfn[((offset+at)>>12)+i]<<12)|attributes:zero?g->Prr.Physical|attributes:0;
        at+=(ULONGLONG)count<<12;
    }
    if(flush)return FlushRangeLocked(g,vm,address,size,TRUE);
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}
static NTSTATUS MapLocked(GPU *g,ULONG vm,GPU_BO *bo,ULONGLONG address) {
    if(!bo || !bo->Mdl)return STATUS_INVALID_PARAMETER;
    NTSTATUS status=MapRangeLocked(g,vm,address,bo->Size,bo,0,FALSE,FALSE);
    if(NT_SUCCESS(status))bo->Address=address;
    return status;
}
static BOOLEAN ClearMappingLocked(GPU *g,ULONG vm,GPU_BO *bo,PULONGLONG pages,PULONG entries) {
    BOOLEAN block=FALSE;
    ULONG total=bo->Size>>PAGE_SHIFT;
    for(ULONG i=0;i<total;) {
        ULONGLONG current=bo->Address+((ULONGLONG)i<<12);
        ULONG remaining=total-i;
        if(!(current&0x1fffff) && remaining>=512) {
            PULONGLONG l2=L2Entry(g->Vm+vm,current,FALSE);
            if(l2 && (*l2&3)==1) {
                *l2=0;block=TRUE;
                if(*entries<64)pages[*entries]=current>>PAGE_SHIFT;
                (*entries)++;i+=512;continue;
            }
        }
        ULONG count=min(remaining,512u-(ULONG)((current>>12)&511));
        PULONGLONG p=Entry(g->Vm+vm,current,FALSE);
        if(p)for(ULONG j=0;j<count;j++)p[j]=0;
        for(ULONG j=0;j<count && *entries<64;j++)pages[*entries]=(current>>PAGE_SHIFT)+j;
        (*entries)+=count;
        i+=count;
    }
    return block;
}
static NTSTATUS MmuStartLocked(GPU *g) {
    PUCHAR m=g->Registers+0xA0000;
    ULONG id=GpuRead(m,0x20),id1=GpuRead(m,0x24),id2=GpuRead(m,0x28);
    g->CbBase=(1u<<(((id1>>28)&7)+1))*4096;
    if(g->CbBase+(id1&255)*4096>0x40000)return STATUS_DEVICE_CONFIGURATION_ERROR;
    if(!(id&(1u<<30)) || !(id2&0x1000) || (id1&255)<2 || (id1&0x80000000))return STATUS_NOT_SUPPORTED;
    for(ULONG i=0;i<2;i++) {
        GPU_VM *vm=g->Vm+i;vm->Bank=i;
        NTSTATUS status=Tables(vm);if(!NT_SUCCESS(status))return status;
        PUCHAR cb=m+g->CbBase+i*4096;
        GpuWrite(cb,0,0);
        GpuWrite(cb,4,0x32B);
        GpuWrite(m,0x1000+i*4,0x1F300);
        GpuWrite(m,0x1800+i*4,1);
        GpuWrite(cb,0x10,0x38000|((id2>>4)&15)|0x10);
        GpuWrite(cb,0x30,0x803519);
        GpuWrite(cb,0x20,(ULONG)vm->Tables.Physical);GpuWrite(cb,0x24,(ULONG)(vm->Tables.Physical>>32));
        GpuWrite(cb,0x28,0);GpuWrite(cb,0x2C,0);
        GpuWrite(cb,0x38,0xF404FF44u);GpuWrite(cb,0x3C,0);
        GpuWrite(cb,0x58,0xFFFFFFFF);
        GpuWrite(cb,0,0x1167);
    }
    g->LastRoot=0;
    static const ULONG streams[]={0,1,5};
    for(ULONG i=0;i<RTL_NUMBER_OF(streams);i++) {
        ULONG sid=streams[i];
        GpuWrite(m,0xC00+sid*4,sid==5?1:0);
        GpuWrite(m,0x800+sid*4,0x80000000|sid);
    }
    GpuWrite(m,0x60,0);GpuWrite(m,0x70,0);
    GpuWrite(m,0x0,GpuRead(m,0x0)&~0x403u);
    return GpuPoll(m,0x74,1,0,10000);
}
static VOID MmuStopLocked(GPU *g) {
    if(!g->Vm[0].Tables.Mdl)return;
    PUCHAR m=g->Registers+0xA0000;
    GpuWrite(m,0x800,0);GpuWrite(m,0x804,0);GpuWrite(m,0x814,0);
    GpuWrite(m,g->CbBase,0);GpuWrite(m,g->CbBase+4096,0);
    GpuFree(&g->Prr);
}

NTSTATUS GpuMapRange(GPU *g,ULONG vm,ULONGLONG address,ULONGLONG size,GPU_BO *bo,ULONGLONG offset,BOOLEAN zero,BOOLEAN flush) {
    if(KeGetCurrentIrql()>APC_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=MapRangeLocked(g,vm,address,size,bo,offset,zero,flush);
    KeReleaseMutex(&g->MappingLock,FALSE);return status;
}
NTSTATUS GpuMapRanges(GPU *g,ULONG vm,const GPU_MAP_RANGE *ranges,ULONG count,BOOLEAN flush) {
    if(vm>1 || !ranges || !count || KeGetCurrentIrql()>APC_LEVEL)return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=STATUS_SUCCESS;
    ULONGLONG totalPages=0;
    for(ULONG i=0;i<count && NT_SUCCESS(status);i++) {
        status=MapRangeLocked(g,vm,ranges[i].Address,ranges[i].Size,ranges[i].Buffer,ranges[i].Offset,ranges[i].Zero,FALSE);
        if(NT_SUCCESS(status))totalPages+=ranges[i].Size>>PAGE_SHIFT;
    }
    if(NT_SUCCESS(status) && flush) {
        if(totalPages>64)status=Flush(g,vm);
        else if(totalPages) {
            PUCHAR cb=ContextBank(g,vm);
            KeMemoryBarrier();
            for(ULONG i=0;i<count;i++) {
                ULONGLONG first=ranges[i].Address>>PAGE_SHIFT,pages=ranges[i].Size>>PAGE_SHIFT;
                for(ULONGLONG j=0;j<pages;j++)WRITE_REGISTER_ULONG64((PULONG64)(cb+0x600),first+j);
            }
            status=SyncTlb(cb);
        }
    }
    KeReleaseMutex(&g->MappingLock,FALSE);return status;
}
NTSTATUS GpuFlushMappings(GPU *g,ULONG vm) {
    if(vm>1 || KeGetCurrentIrql()>APC_LEVEL)return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=!g->Online?STATUS_SUCCESS:
        g->Registers && g->Vm[vm].Tables.Mdl?Flush(g,vm):STATUS_DEVICE_NOT_READY;
    KeReleaseMutex(&g->MappingLock,FALSE);return status;
}
NTSTATUS GpuFlushRange(GPU *g,ULONG vm,ULONGLONG address,ULONGLONG size) {
    if(vm>1 || KeGetCurrentIrql()>APC_LEVEL)return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=!g->Online?STATUS_SUCCESS:
        g->Registers && g->Vm[vm].Tables.Mdl?FlushRangeLocked(g,vm,address,size,TRUE):STATUS_DEVICE_NOT_READY;
    KeReleaseMutex(&g->MappingLock,FALSE);return status;
}
NTSTATUS GpuMap(GPU *g,ULONG vm,GPU_BO *bo,ULONGLONG address) {
    if(KeGetCurrentIrql()>APC_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=MapLocked(g,vm,bo,address);
    KeReleaseMutex(&g->MappingLock,FALSE);return status;
}
VOID GpuUnmap(GPU *g,ULONG vm,GPU_BO *bo) {
    GpuUnmapBatch(g,vm,&bo,1);
}
VOID GpuUnmapBatch(GPU *g,ULONG vm,GPU_BO *const *buffers,ULONG count) {
    if(!buffers || !count)return;
    if(KeGetCurrentIrql()>APC_LEVEL)return;
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    BOOLEAN available=vm<RTL_NUMBER_OF(g->Vm) && g->Vm[vm].Tables.Mdl && g->Vm[vm].Tables.Cpu && g->Registers;
    ULONG entries=0;BOOLEAN walk=FALSE;ULONGLONG pages[64];
    if(available)for(ULONG i=0;i<count;i++)if(buffers[i] && buffers[i]->Address) {
        if(ClearMappingLocked(g,vm,buffers[i],pages,&entries))walk=TRUE;
    }
    NTSTATUS status=STATUS_SUCCESS;
    if(entries>64)status=Flush(g,vm);
    else if(entries) {
        PUCHAR cb=ContextBank(g,vm);
        ULONG reg=walk?0x600:0x620;
        KeMemoryBarrier();
        for(ULONG i=0;i<entries;i++)WRITE_REGISTER_ULONG64((PULONG64)(cb+reg),pages[i]);
        status=SyncTlb(cb);
    }
    for(ULONG i=0;i<count;i++)if(buffers[i])buffers[i]->Address=0;
    if(!NT_SUCCESS(status))GpuSetFault(g,(ULONG)status);
    KeReleaseMutex(&g->MappingLock,FALSE);
    if(!NT_SUCCESS(status))GpuStop(g);
}
NTSTATUS GpuMmuStart(GPU *g) {
    if(KeGetCurrentIrql()>APC_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=MmuStartLocked(g);KeReleaseMutex(&g->MappingLock,FALSE);return status;
}
VOID GpuMmuStop(GPU *g) {
    KeWaitForSingleObject(&g->MappingLock,Executive,KernelMode,FALSE,NULL);
    MmuStopLocked(g);KeReleaseMutex(&g->MappingLock,FALSE);
}
