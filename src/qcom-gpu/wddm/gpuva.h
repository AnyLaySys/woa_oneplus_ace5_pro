#pragma once

static __inline VOID A830FlushPageTable(PVOID table) {
    struct { MDL Header; PFN_NUMBER Page; } mapping={0};
    MmInitializeMdl(&mapping.Header,table,PAGE_SIZE);
    mapping.Header.MdlFlags=MDL_PAGES_LOCKED|MDL_MAPPED_TO_SYSTEM_VA;mapping.Header.MappedSystemVa=table;
    mapping.Page=(PFN_NUMBER)(MmGetPhysicalAddress(table).QuadPart>>12);
    KeFlushIoBuffers(&mapping.Header,FALSE,TRUE);
}

/* Traversal state is local to one paging operation. The batch caller holds
   PagingLock against descriptor updates; WDDM retains table storage. No
   cached physical pointer survives the operation. */
typedef struct { ULONGLONG Root,Prefix,Table;BOOLEAN Valid; } A830_GPUVA_WALK;
static __inline NTSTATUS A830ReadGpuPte(A830_ADAPTER *a,ULONGLONG root,ULONG index,PULONGLONG entry) {
    if(!root || (root&4095) || root>>44)return STATUS_INVALID_ADDRESS;
    if(a->Memory.Segment.Cpu && root>=a->Memory.Segment.Physical && root-a->Memory.Segment.Physical<=A830_SEGMENT_BYTES-PAGE_SIZE) {
        volatile ULONGLONG *table=(PVOID)(a->Memory.Segment.Cpu+(SIZE_T)(root-a->Memory.Segment.Physical));*entry=table[index];
    } else {
        MM_COPY_ADDRESS source;source.PhysicalAddress.QuadPart=root+index*8;SIZE_T copied=0;
        NTSTATUS status=MmCopyMemory(entry,source,8,MM_COPY_MEMORY_PHYSICAL,&copied);
        if(!NT_SUCCESS(status) || copied!=8)return STATUS_INVALID_ADDRESS;
    }
    KeMemoryBarrier();return (*entry&3)==3?STATUS_SUCCESS:STATUS_INVALID_ADDRESS;
}
static __inline NTSTATUS A830ResolveGpuAddressWalk(A830_ADAPTER *a,ULONGLONG root,ULONGLONG address,PULONGLONG physical,A830_GPUVA_WALK *walk) {
    if(address>>39)return STATUS_INVALID_ADDRESS;
    ULONGLONG prefix=address>>21,entry;NTSTATUS status;
    if(!walk->Valid || walk->Root!=root || walk->Prefix!=prefix) {
        ULONGLONG table=root;
        for(ULONG level=2;level;level--) {
            status=A830ReadGpuPte(a,table,(ULONG)((address>>(12+9*level))&511),&entry);
            if(!NT_SUCCESS(status)){walk->Valid=FALSE;return status;}
            table=entry&0xFFFFFFFF000ULL;
        }
        walk->Root=root;walk->Prefix=prefix;walk->Table=table;walk->Valid=TRUE;
    }
    status=A830ReadGpuPte(a,walk->Table,(ULONG)((address>>12)&511),&entry);
    if(NT_SUCCESS(status))*physical=(entry&0xFFFFFFFF000ULL)+(address&4095);
    return status;
}
static __inline NTSTATUS A830ResolveGpuAddress(A830_ADAPTER *a,ULONGLONG root,ULONGLONG address,PULONGLONG physical) {
    A830_GPUVA_WALK walk={0};return A830ResolveGpuAddressWalk(a,root,address,physical,&walk);
}

/* WDDM level 0 is the leaf; SMMU stage-1 uses 4K, 512-entry tables. */
static __inline BOOLEAN A830GpuPte(const DXGK_PTE *p,ULONG level,ULONGLONG physical,PULONGLONG out) {
    if(level>2 || p->Zero || p->LargePage || p->PhysicalAdapterIndex ||
       p->PageTablePageSize!=DXGK_PTE_PAGE_TABLE_PAGE_4KB)return FALSE;
    if(!p->Valid){*out=0;return TRUE;}
    if((physical&4095) || (physical>>44))return FALSE;
    if(level) {
        *out=physical|3|(p->ReadOnly?0x4000000000000000ULL:0)|(p->NoExecute?0x1800000000000000ULL:0);
    } else {
        *out=physical|(p->CacheCoherent?0xF47ULL:0xE43ULL)|(p->ReadOnly?0x80ULL:0)|
            (p->NoExecute?0x60000000000000ULL:0);
    }
    return TRUE;
}
