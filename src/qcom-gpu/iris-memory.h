#pragma once
#include "../qcom-smmu/client.h"

#define IRIS_INPUT_STREAM 0x1940u
#define IRIS_OUTPUT_STREAM 0x1947u
#define IRIS_INPUT_START 0x25800000u
#define IRIS_OUTPUT_START 0x00100000u
#define IRIS_IOVA_END 0xe0000000u
#define IRIS_BLOCK_SIZE 0x200000u
#define IRIS_MEMORY_BYTES(start) ((5+IRIS_IOVA_END/IRIS_BLOCK_SIZE-(start)/IRIS_BLOCK_SIZE)*4096u)
typedef struct {
    GPU_BO Tables;
    RTL_BITMAP Used;
    ULONG Domain,Tag,Start;
    NTSTATUS Error;
    BOOLEAN Owned,Route;
} IRIS_MEMORY;
static ULONG IrisLeafTable(IRIS_MEMORY *m,ULONG address) {
    return 5+address/IRIS_BLOCK_SIZE-m->Start/IRIS_BLOCK_SIZE;
}
static PULONGLONG IrisMemoryLeaf(IRIS_MEMORY *m,ULONG address) {
    return (PULONGLONG)m->Tables.Cpu+IrisLeafTable(m,address)*512+((address>>12)&511);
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
    if(m->Used.Buffer){ExFreePoolWithTag(m->Used.Buffer,GPU_TAG);m->Used.Buffer=NULL;}
    m->Owned=m->Route=FALSE;GpuFree(&m->Tables);return STATUS_SUCCESS;
}
static NTSTATUS IrisMemoryStart(IRIS_MEMORY *m,ULONG stream) {
    if(stream!=IRIS_INPUT_STREAM && stream!=IRIS_OUTPUT_STREAM)return STATUS_INVALID_PARAMETER;
    m->Start=stream==IRIS_OUTPUT_STREAM?IRIS_OUTPUT_START:IRIS_INPUT_START;
    NTSTATUS status=GpuAllocateContiguous(&m->Tables,IRIS_MEMORY_BYTES(m->Start),MmNonCached,0xdfffffff,0);
    if(!NT_SUCCESS(status))return status;
    ULONG pages=(IRIS_IOVA_END-m->Start)/4096;
    PULONG bits=ExAllocatePool2(POOL_FLAG_NON_PAGED,((pages+31)/32)*sizeof(ULONG),GPU_TAG);
    if(!bits){GpuFree(&m->Tables);return STATUS_INSUFFICIENT_RESOURCES;}
    RtlInitializeBitMap(&m->Used,bits,pages);
    PULONGLONG table=(PULONGLONG)m->Tables.Cpu;ULONGLONG physical=m->Tables.Physical;
    for(ULONG i=0;i<4;i++)table[i]=(physical+(i+1)*4096)|3;
    for(ULONG i=m->Start/IRIS_BLOCK_SIZE;i<IRIS_IOVA_END/IRIS_BLOCK_SIZE;i++)
        table[512+i]=(physical+IrisLeafTable(m,i*IRIS_BLOCK_SIZE)*4096)|3;
    KeMemoryBarrier();
    const QCOM_SMMU_STREAM streams[]={{stream,0}};QCOM_SMMU_REPLY reply;
    m->Tag=0x49520000u|stream;status=QcomSmmuCreate(m->Tag,physical,1,streams,&reply);
    m->Domain=reply.domain;m->Owned=m->Domain!=0;m->Route=NT_SUCCESS(status);
    if(!NT_SUCCESS(status)&&!m->Domain)IrisMemoryStop(m);
    return status;
}
static ULONG IrisFindRange(IRIS_MEMORY *m,ULONG bytes) {
    ULONG count=bytes/4096,alignment=1,base=m->Start/4096,best=0,shortest=MAXULONG;
    while(alignment<count && alignment<256)alignment*=2;
    for(ULONG at=0;at<m->Used.SizeOfBitMap;) {
        ULONG start=0,length=RtlFindNextForwardRunClear(&m->Used,at,&start);
        if(!length)break;
        at=start+length;
        ULONG aligned=((base+start+alignment-1)&~(alignment-1))-base;
        if(aligned<=at && count<=at-aligned && length<shortest) {
            best=m->Start+aligned*4096;shortest=length;
            if(length==count)break;
        }
    }
    return best;
}
static VOID IrisMarkRange(IRIS_MEMORY *m,ULONG address,ULONG bytes,BOOLEAN used) {
    ULONG index=(address-m->Start)/4096;
    if(used)RtlSetBits(&m->Used,index,bytes/4096);
    else RtlClearBits(&m->Used,index,bytes/4096);
}
static NTSTATUS IrisControlAllocate(IRIS_MEMORY *m,GPU_BO *bo,ULONG bytes,ULONG boundary) {
    if(!m->Owned || !m->Route || !NT_SUCCESS(m->Error) || bo->Mdl || !bytes || (bytes&4095))return STATUS_INVALID_DEVICE_STATE;
    ULONG address=IrisFindRange(m,bytes);
    if(!address)return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=GpuAllocateContiguous(bo,bytes,MmNonCached,0xdfffffff,boundary);
    if(!NT_SUCCESS(status))return status;
    bo->Address=address;
    IrisMarkRange(m,address,bytes,TRUE);
    for(ULONG i=0;i<bytes;i+=4096)*IrisMemoryLeaf(m,address+i)=(bo->Physical+i)|0xe43;
    return IrisMemorySync(m);
}
static NTSTATUS IrisMemoryAllocate(IRIS_MEMORY *m,GPU_BO *bo,ULONG bytes,BOOLEAN cached) {
    if(!m->Owned || !m->Route || !NT_SUCCESS(m->Error) || !bytes || bytes>GPU_BUFFER_LIMIT || bo->Mdl)return STATUS_INVALID_DEVICE_STATE;
    bytes=(bytes+4095)&~4095u;
    ULONG pages=bytes/4096,address=IrisFindRange(m,bytes);
    if(!address)return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=cached?GpuAllocateCached(bo,bytes):GpuAllocate(bo,bytes);if(!NT_SUCCESS(status))return status;
    PPFN_NUMBER pfns=MmGetMdlPfnArray(bo->Mdl);
    for(ULONG i=0;i<pages;i++)*IrisMemoryLeaf(m,address+i*4096)=((ULONGLONG)pfns[i]<<12)|(cached?0xe47:0xe43);
    bo->Address=address;
    IrisMarkRange(m,address,bytes,TRUE);
    return IrisMemorySync(m);
}
static NTSTATUS IrisMemoryBorrow(IRIS_MEMORY *m,GPU_BO *target,GPU_BO *source,ULONG offset,ULONG chroma,ULONG luma,ULONG bytes) {
    if(!m->Owned || !m->Route || !NT_SUCCESS(m->Error) || !source->Mdl || (target->Mdl && target->Size!=bytes) ||
       !bytes || ((offset|chroma|luma|bytes)&4095) || luma>bytes || offset>source->Size || luma>source->Size-offset ||
       chroma>source->Size || bytes-luma>source->Size-chroma)return STATUS_INVALID_PARAMETER;
    ULONG pages=bytes/4096,address=target->Address?(ULONG)target->Address:IrisFindRange(m,bytes);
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
    IrisMarkRange(m,address,bytes,TRUE);
    target->Mdl=mdl;target->Size=bytes;target->Address=address;target->Cached=source->Cached;
    for(ULONG i=0;i<pages;i++)*IrisMemoryLeaf(m,address+i*4096)=((ULONGLONG)pfns[i]<<12)|(source->Cached?0xe47:0xe43);
    return IrisMemorySync(m);
}
static NTSTATUS IrisMemoryReturn(IRIS_MEMORY *m,GPU_BO *bo) {
    if(bo->Address && m->Owned) {
        for(ULONG i=0;i<bo->Size;i+=4096)*IrisMemoryLeaf(m,(ULONG)bo->Address+i)=0;
        IrisMarkRange(m,(ULONG)bo->Address,bo->Size,FALSE);
        NTSTATUS status=IrisMemorySync(m);if(!NT_SUCCESS(status))return status;
    }
    if(bo->Mdl)IoFreeMdl(bo->Mdl);
    RtlZeroMemory(bo,sizeof(*bo));return STATUS_SUCCESS;
}
static NTSTATUS IrisMemoryFree(IRIS_MEMORY *m,GPU_BO *bo) {
    if(bo->Address && m->Owned) {
        for(ULONG i=0;i<bo->Size;i+=4096)*IrisMemoryLeaf(m,(ULONG)bo->Address+i)=0;
        IrisMarkRange(m,(ULONG)bo->Address,bo->Size,FALSE);
        NTSTATUS status=IrisMemorySync(m);if(!NT_SUCCESS(status))return status;
    }
    GpuFree(bo);return STATUS_SUCCESS;
}
