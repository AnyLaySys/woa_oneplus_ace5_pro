#pragma once
#include "../qcom-smmu/client.h"

#define IRIS_IOVA_START 0x25800000u
#define IRIS_IOVA_END 0x80000000u
#define IRIS_MEMORY_BYTES ((5+(IRIS_IOVA_END-IRIS_IOVA_START)/0x200000)*4096u)
typedef struct {
    GPU_BO Tables;
    ULONG Domain,Tag;
    NTSTATUS Error;
    BOOLEAN Owned,Route;
} IRIS_MEMORY;
static PULONGLONG IrisMemoryLeaf(IRIS_MEMORY *m,ULONG address) {
    return (PULONGLONG)m->Tables.Cpu+(5+(address-IRIS_IOVA_START)/0x200000)*512+((address>>12)&511);
}
static NTSTATUS IrisMemorySync(IRIS_MEMORY *m) {
    NTSTATUS status=QcomSmmuDomain(m->Tag,m->Domain,QCOM_SMMU_SYNC,0);
    if(!NT_SUCCESS(status))m->Error=status;
    return status;
}
static NTSTATUS IrisMemoryStop(IRIS_MEMORY *m) {
    if(m->Domain) {
        NTSTATUS status=QcomSmmuDomain(m->Tag,m->Domain,QCOM_SMMU_RELEASE,0);
        if(!NT_SUCCESS(status))return status;
        m->Domain=0;
    }
    m->Owned=m->Route=FALSE;GpuFree(&m->Tables);return STATUS_SUCCESS;
}
static NTSTATUS IrisMemoryStart(IRIS_MEMORY *m,ULONG stream) {
    PPHYSICAL_MEMORY_RANGE ranges=MmGetPhysicalMemoryRanges();
    if(!ranges)return STATUS_INSUFFICIENT_RESOURCES;
    BOOLEAN conflict=FALSE;
    for(ULONG i=0;ranges[i].NumberOfBytes.QuadPart;i++)
        if(ranges[i].BaseAddress.QuadPart<IRIS_IOVA_END&&
           ranges[i].BaseAddress.QuadPart+ranges[i].NumberOfBytes.QuadPart>IRIS_IOVA_START)conflict=TRUE;
    ExFreePool(ranges);if(conflict)return STATUS_DEVICE_CONFIGURATION_ERROR;
    NTSTATUS status=GpuAllocateContiguous(&m->Tables,IRIS_MEMORY_BYTES,MmNonCached,0xdfffffff,0);
    if(!NT_SUCCESS(status))return status;
    PULONGLONG table=(PULONGLONG)m->Tables.Cpu;ULONGLONG physical=m->Tables.Physical;
    for(ULONG i=0;i<4;i++)table[i]=(physical+(i+1)*4096)|3;
    for(ULONG i=0;i<2048;i++) {
        ULONG address=i*0x200000u;
        table[512+i]=address>=IRIS_IOVA_START&&address<IRIS_IOVA_END?
            (physical+(5+(address-IRIS_IOVA_START)/0x200000)*4096)|3:(ULONGLONG)address|0xe41;
    }
    const QCOM_SMMU_STREAM streams[]={{stream,0}};QCOM_SMMU_REPLY reply;
    m->Tag=0x49520000u|stream;status=QcomSmmuCreate(m->Tag,physical,1,streams,&reply);
    m->Domain=reply.domain;m->Owned=m->Domain!=0;m->Route=NT_SUCCESS(status);
    if(!NT_SUCCESS(status)&&!m->Domain)GpuFree(&m->Tables);
    return status;
}
static NTSTATUS IrisMemoryAllocate(IRIS_MEMORY *m,GPU_BO *bo,ULONG bytes,BOOLEAN cached) {
    if(!m->Owned || !m->Route || !NT_SUCCESS(m->Error) || !bytes || bytes>GPU_BUFFER_LIMIT || bo->Mdl)return STATUS_INVALID_DEVICE_STATE;
    bytes=(bytes+4095)&~4095u;
    ULONG pages=bytes/4096,run=0,address=0;
    for(ULONG at=IRIS_IOVA_START;at<IRIS_IOVA_END;at+=4096) {
        run=*IrisMemoryLeaf(m,at)?0:run+1;
        if(run==pages){address=at+4096-bytes;break;}
    }
    if(!address)return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=cached?GpuAllocateCached(bo,bytes):GpuAllocate(bo,bytes);if(!NT_SUCCESS(status))return status;
    PPFN_NUMBER pfns=MmGetMdlPfnArray(bo->Mdl);
    for(ULONG i=0;i<pages;i++)*IrisMemoryLeaf(m,address+i*4096)=((ULONGLONG)pfns[i]<<12)|(cached?0xe47:0xe43);
    bo->Address=address;
    return IrisMemorySync(m);
}
static NTSTATUS IrisMemoryBorrow(IRIS_MEMORY *m,GPU_BO *target,GPU_BO *source,ULONG offset,ULONG chroma,ULONG luma,ULONG bytes) {
    if(!m->Owned || !m->Route || !NT_SUCCESS(m->Error) || !source->Mdl || (target->Mdl && target->Size!=bytes) ||
       !bytes || ((offset|chroma|luma|bytes)&4095) || luma>bytes || offset>source->Size || luma>source->Size-offset ||
       chroma>source->Size || bytes-luma>source->Size-chroma)return STATUS_INVALID_PARAMETER;
    ULONG pages=bytes/4096,run=0,address=(ULONG)target->Address;
    for(ULONG at=IRIS_IOVA_START;!address && at<IRIS_IOVA_END;at+=4096) {
        run=*IrisMemoryLeaf(m,at)?0:run+1;
        if(run==pages){address=at+4096-bytes;break;}
    }
    if(!address)return STATUS_INSUFFICIENT_RESOURCES;
    PVOID virtualAddress=(PVOID)((ULONG_PTR)MmGetMdlVirtualAddress(source->Mdl)+offset);
    if(target->Mdl) {
        for(ULONG i=0;i<bytes;i+=4096)*IrisMemoryLeaf(m,address+i)=0;
        NTSTATUS status=IrisMemorySync(m);if(!NT_SUCCESS(status))return status;
    }
    PMDL mdl=target->Mdl?target->Mdl:IoAllocateMdl(virtualAddress,bytes,FALSE,FALSE,NULL);
    if(!mdl)return STATUS_INSUFFICIENT_RESOURCES;
    mdl->MdlFlags|=MDL_PARTIAL;
    PPFN_NUMBER original=MmGetMdlPfnArray(source->Mdl),pfns=MmGetMdlPfnArray(mdl);
    for(ULONG i=0;i<pages;i++)pfns[i]=original[i<luma/4096?offset/4096+i:chroma/4096+i-luma/4096];
    target->Mdl=mdl;target->Size=bytes;target->Address=address;target->Cached=source->Cached;
    for(ULONG i=0;i<pages;i++)*IrisMemoryLeaf(m,address+i*4096)=((ULONGLONG)pfns[i]<<12)|(source->Cached?0xe47:0xe43);
    return IrisMemorySync(m);
}
static NTSTATUS IrisMemoryReturn(IRIS_MEMORY *m,GPU_BO *bo) {
    if(bo->Address && m->Owned) {
        for(ULONG i=0;i<bo->Size;i+=4096)*IrisMemoryLeaf(m,(ULONG)bo->Address+i)=0;
        NTSTATUS status=IrisMemorySync(m);if(!NT_SUCCESS(status))return status;
    }
    if(bo->Mdl)IoFreeMdl(bo->Mdl);
    RtlZeroMemory(bo,sizeof(*bo));return STATUS_SUCCESS;
}
static NTSTATUS IrisMemoryFree(IRIS_MEMORY *m,GPU_BO *bo) {
    if(bo->Address && m->Owned) {
        for(ULONG i=0;i<bo->Size;i+=4096)*IrisMemoryLeaf(m,(ULONG)bo->Address+i)=0;
        NTSTATUS status=IrisMemorySync(m);if(!NT_SUCCESS(status))return status;
    }
    GpuFree(bo);return STATUS_SUCCESS;
}
