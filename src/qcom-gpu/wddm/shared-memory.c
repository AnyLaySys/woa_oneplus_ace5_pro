#include "adapter.h"

#define UNMAPPED_PFN ((PFN_NUMBER)-1)

static BOOLEAN Range(const A830_SHARED_MEMORY *s,SIZE_T page,SIZE_T count) {
    return s->Pfns && count && page<s->PageCount && count<=s->PageCount-page;
}
NTSTATUS A830PhysicalAddress(A830_ADAPTER *a,ULONG segment,ULONGLONG offset,PULONGLONG physical) {
    if(offset&4095)return STATUS_INVALID_PARAMETER;
    if(!segment){*physical=offset;return STATUS_SUCCESS;}
    if(segment==1) {
        if(!a->Memory.Segment.Mdl || offset>=a->Memory.Segment.Size)return STATUS_INVALID_PARAMETER;
        *physical=a->Memory.Segment.Physical+offset;return STATUS_SUCCESS;
    }
    A830_SHARED_MEMORY *s=&a->Memory.Shared;
    if(segment!=2 || !s->Pfns || offset>=s->Bytes)return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&s->Lock,Executive,KernelMode,FALSE,NULL);
    PFN_NUMBER pfn=s->Pfns && offset<s->Bytes?s->Pfns[(SIZE_T)(offset>>12)]:UNMAPPED_PFN;
    KeReleaseMutex(&s->Lock,FALSE);
    if(pfn==UNMAPPED_PFN)return STATUS_INVALID_ADDRESS;
    *physical=(ULONGLONG)pfn<<12;return STATUS_SUCCESS;
}
static NTSTATUS UnmapPages(A830_ADAPTER *a,SIZE_T page,SIZE_T count) {
    while(count) {
        SIZE_T chunk=min(count,(SIZE_T)(GPU_BUFFER_LIMIT/PAGE_SIZE));
        GPU_BO b={0};b.Size=(ULONG)(chunk*PAGE_SIZE);b.Address=A830_SHARED_ADDRESS+(ULONGLONG)page*PAGE_SIZE;
        NTSTATUS status=STATUS_SUCCESS;
        if(a->BridgeAttached)status=A830BridgeUnmap(&b);
        else GpuUnmap(&a->Hardware,0,&b);
        if(!NT_SUCCESS(status))return status;
        page+=chunk;count-=chunk;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS MapPages(A830_ADAPTER *a,SIZE_T page,SIZE_T count,const PFN_NUMBER *source,SIZE_T *attempted) {
    SIZE_T done=0;*attempted=0;
    while(done<count) {
        SIZE_T chunk=min(count-done,(SIZE_T)(GPU_BUFFER_LIMIT/PAGE_SIZE));
        ULONG bytes=(ULONG)(chunk*PAGE_SIZE);
        PMDL mdl=a->Memory.Shared.Mapping;
        PPFN_NUMBER target=MmGetMdlPfnArray(mdl);
        RtlCopyMemory(target,source?source+done:a->Memory.Shared.Pfns+page+done,chunk*sizeof(*target));
        GPU_BO b={0};b.Mdl=mdl;b.Size=bytes;
        *attempted=done+chunk;
        NTSTATUS status=A830Map(a,&b,A830_SHARED_ADDRESS+(ULONGLONG)(page+done)*PAGE_SIZE);
        if(!NT_SUCCESS(status))return status;
        done+=chunk;
    }
    return STATUS_SUCCESS;
}
NTSTATUS A830SharedStart(A830_ADAPTER *a) {
    A830_SHARED_MEMORY *s=&a->Memory.Shared;
    if(s->Pfns)return STATUS_DEVICE_BUSY;

    PPHYSICAL_MEMORY_RANGE ranges=MmGetPhysicalMemoryRangesEx2(NULL,0);
    if(!ranges)return STATUS_INSUFFICIENT_RESOURCES;
    ULONGLONG total=0;NTSTATUS status=STATUS_SUCCESS;
    for(PPHYSICAL_MEMORY_RANGE r=ranges;r->NumberOfBytes.QuadPart;r++) {
        if(r->NumberOfBytes.QuadPart<0 || (ULONGLONG)r->NumberOfBytes.QuadPart>~0ULL-total) {
            status=STATUS_INVALID_PARAMETER;break;
        }
        total+=(ULONGLONG)r->NumberOfBytes.QuadPart;
    }
    ExFreePool(ranges);if(!NT_SUCCESS(status))return status;
    ULONGLONG bytes=A830SharedBudget(total,A830_SEGMENT_BYTES);
    if(!bytes)return STATUS_INSUFFICIENT_RESOURCES;
    SIZE_T pages=(SIZE_T)(bytes/PAGE_SIZE);
    /* Every PFN is filled with UNMAPPED_PFN before publishing this table. */
    PPFN_NUMBER pfns=ExAllocatePool2(POOL_FLAG_NON_PAGED|POOL_FLAG_UNINITIALIZED,pages*sizeof(*pfns),GPU_TAG);
    if(!pfns)return STATUS_INSUFFICIENT_RESOURCES;
    PMDL mapping=IoAllocateMdl(NULL,(ULONG)min(bytes,(ULONGLONG)GPU_BUFFER_LIMIT),FALSE,FALSE,NULL);
    if(!mapping){ExFreePoolWithTag(pfns,GPU_TAG);return STATUS_INSUFFICIENT_RESOURCES;}
    RtlFillMemory(pfns,pages*sizeof(*pfns),0xff);mapping->MdlFlags|=MDL_PAGES_LOCKED;
    KeInitializeMutex(&s->Lock,0);s->Bytes=bytes;s->PageCount=pages;s->Pfns=pfns;s->Mapping=mapping;
    return STATUS_SUCCESS;
}
VOID A830SharedStop(A830_ADAPTER *a) {
    A830_SHARED_MEMORY *s=&a->Memory.Shared;if(!s->Pfns)return;
    KeWaitForSingleObject(&s->Lock,Executive,KernelMode,FALSE,NULL);
    if(s->Pfns) {
        IoFreeMdl(s->Mapping);s->Mapping=NULL;
        ExFreePoolWithTag(s->Pfns,GPU_TAG);s->Pfns=NULL;s->Bytes=0;s->PageCount=0;
    }
    KeReleaseMutex(&s->Lock,FALSE);
}
NTSTATUS A830SharedMap(A830_ADAPTER *a,SIZE_T page,SIZE_T count,PMDL source,ULONG offset) {
    A830_SHARED_MEMORY *s=&a->Memory.Shared;
    if(!source || !Range(s,page,count))return STATUS_INVALID_PARAMETER;
    SIZE_T sourcePages=ADDRESS_AND_SIZE_TO_SPAN_PAGES(MmGetMdlVirtualAddress(source),MmGetMdlByteCount(source));
    if(offset>sourcePages || count>sourcePages-offset)return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&s->Lock,Executive,KernelMode,FALSE,NULL);
    if(!Range(s,page,count)){KeReleaseMutex(&s->Lock,FALSE);return STATUS_INVALID_PARAMETER;}
    NTSTATUS status=STATUS_SUCCESS;
    const PFN_NUMBER *pfns=MmGetMdlPfnArray(source)+offset;
    for(SIZE_T i=0;i<count;i++) {
        if(s->Pfns[page+i]!=UNMAPPED_PFN){status=STATUS_CONFLICTING_ADDRESSES;break;}
        if(pfns[i]==UNMAPPED_PFN){status=STATUS_INVALID_PARAMETER;break;}
    }
    if(NT_SUCCESS(status)) {
        SIZE_T attempted=0;status=MapPages(a,page,count,pfns,&attempted);
        if(!NT_SUCCESS(status) && attempted) {
            NTSTATUS rollback=UnmapPages(a,page,attempted);
            if(!NT_SUCCESS(rollback))A830SetFailure(a,rollback);
        }
    }
    if(NT_SUCCESS(status))RtlCopyMemory(s->Pfns+page,pfns,count*sizeof(*pfns));
    KeReleaseMutex(&s->Lock,FALSE);return status;
}
NTSTATUS A830SharedUnmap(A830_ADAPTER *a,SIZE_T page,SIZE_T count) {
    A830_SHARED_MEMORY *s=&a->Memory.Shared;if(!Range(s,page,count))return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&s->Lock,Executive,KernelMode,FALSE,NULL);
    if(!Range(s,page,count)){KeReleaseMutex(&s->Lock,FALSE);return STATUS_INVALID_PARAMETER;}
    NTSTATUS status=UnmapPages(a,page,count);
    if(NT_SUCCESS(status)) {
        RtlFillMemory(s->Pfns+page,count*sizeof(*s->Pfns),0xff);
    } else A830SetFailure(a,status);
    KeReleaseMutex(&s->Lock,FALSE);return status;
}
NTSTATUS A830SharedRestore(A830_ADAPTER *a) {
    A830_SHARED_MEMORY *s=&a->Memory.Shared;if(!s->Pfns)return STATUS_SUCCESS;
    KeWaitForSingleObject(&s->Lock,Executive,KernelMode,FALSE,NULL);
    SIZE_T page=0;NTSTATUS status=STATUS_SUCCESS;
    while(page<s->PageCount && NT_SUCCESS(status)) {
        if(s->Pfns[page]==UNMAPPED_PFN){page++;continue;}
        SIZE_T start=page;while(page<s->PageCount && s->Pfns[page]!=UNMAPPED_PFN)page++;
        SIZE_T attempted=0;status=MapPages(a,start,page-start,NULL,&attempted);
    }
    KeReleaseMutex(&s->Lock,FALSE);return status;
}
NTSTATUS A830MapSharedCpu(A830_ADAPTER *a,ULONGLONG address,SIZE_T bytes,PVOID *map,PMDL *mapping) {
    *map=NULL;*mapping=NULL;A830_SHARED_MEMORY *s=&a->Memory.Shared;
    if(address>=A830_SHARED_ADDRESS)address-=A830_SHARED_ADDRESS;
    if(!s->Pfns || !bytes || bytes>MAXULONG || address>=s->Bytes || bytes>s->Bytes-address)
        return STATUS_INVALID_PARAMETER;
    SIZE_T first=(SIZE_T)(address/PAGE_SIZE);ULONG offset=(ULONG)(address&(PAGE_SIZE-1));
    SIZE_T count=(offset+bytes+PAGE_SIZE-1)/PAGE_SIZE;
    PMDL mdl=IoAllocateMdl((PVOID)(ULONG_PTR)offset,(ULONG)bytes,FALSE,FALSE,NULL);
    if(!mdl)return STATUS_INSUFFICIENT_RESOURCES;
    KeWaitForSingleObject(&s->Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=STATUS_DEVICE_NOT_READY;PPFN_NUMBER pfns=MmGetMdlPfnArray(mdl);PVOID cpu=NULL;
    if(!s->Pfns || address>=s->Bytes || bytes>s->Bytes-address)goto done;
    for(SIZE_T i=0;i<count;i++) {
        pfns[i]=s->Pfns[first+i];if(pfns[i]==UNMAPPED_PFN)goto done;
    }
    mdl->MdlFlags|=MDL_PAGES_LOCKED;status=STATUS_INSUFFICIENT_RESOURCES;
    __try {cpu=MmMapLockedPagesSpecifyCache(mdl,KernelMode,MmCached,NULL,FALSE,NormalPagePriority|MdlMappingNoExecute);}
    __except(EXCEPTION_EXECUTE_HANDLER){status=GetExceptionCode();}
    if(cpu){*map=cpu;*mapping=mdl;status=STATUS_SUCCESS;}
done:
    KeReleaseMutex(&s->Lock,FALSE);if(!cpu)IoFreeMdl(mdl);return status;
}
