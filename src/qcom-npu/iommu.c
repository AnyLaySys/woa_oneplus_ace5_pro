#include "npu.h"

#define IOVA_START 0x10000000ULL
#define IOVA_END 0x80000000ULL
#define LEAF_COUNT ((IOVA_END - IOVA_START) >> 21)
#define TABLE_BYTES ((5 + LEAF_COUNT) * PAGE_SIZE)

static NTSTATUS Invalidate(NPU *n) {
    NTSTATUS status=QcomSmmuDomain(' UPN',n->SmmuDomain,QCOM_SMMU_SYNC,0);
    if(!NT_SUCCESS(status))n->Poisoned=TRUE;
    return status;
}
static PULONGLONG Leaf(NPU *n, ULONGLONG iova) {
    return n->PageTables + (5 + ((iova - IOVA_START) >> 21)) * 512 + ((iova >> 12) & 511);
}
NTSTATUS NpuIommuAcquire(NPU *n) {
    if(n->PagedMemory)return STATUS_SUCCESS;
    if(n->PageTables)return STATUS_DEVICE_BUSY;
    PPHYSICAL_MEMORY_RANGE ranges = MmGetPhysicalMemoryRanges();
    if (!ranges) return STATUS_INSUFFICIENT_RESOURCES;
    BOOLEAN conflict = FALSE;
    for (ULONG i = 0; ranges[i].NumberOfBytes.QuadPart; i++) {
        ULONGLONG base = ranges[i].BaseAddress.QuadPart, size = ranges[i].NumberOfBytes.QuadPart;
        if (base < IOVA_END && base + size > IOVA_START) conflict = TRUE;
    }
    ExFreePool(ranges);
    if (conflict) return STATUS_DEVICE_CONFIGURATION_ERROR;
    PHYSICAL_ADDRESS low = { 0 }, high, boundary = { 0 }; high.QuadPart = MAXULONG;
    n->PageTables = MmAllocateContiguousMemorySpecifyCache(TABLE_BYTES, low, high, boundary, MmNonCached);
    if (!n->PageTables) return STATUS_INSUFFICIENT_RESOURCES;
    n->PageTableAddress = MmGetPhysicalAddress(n->PageTables);
    RtlZeroMemory(n->PageTables, TABLE_BYTES);
    ULONGLONG physical = n->PageTableAddress.QuadPart;
    for (ULONG i = 0; i < 4; i++) n->PageTables[i] = (physical + (1ULL + i) * PAGE_SIZE) | 3;
    for (ULONG i = 0; i < 2048; i++) {
        ULONGLONG iova = (ULONGLONG)i << 21;
        n->PageTables[512 + i] = iova >= IOVA_START && iova < IOVA_END ?
            (physical + (5 + ((iova - IOVA_START) >> 21)) * PAGE_SIZE) | 3 : iova | 0xe41;
    }
    const QCOM_SMMU_STREAM streams[]={{0x19c1,0},{0xc21,0},{0xc01,0x40}};
    QCOM_SMMU_REPLY reply;NTSTATUS status=QcomSmmuCreate(' UPN',physical,3,streams,&reply);
    n->SmmuDomain=reply.domain;
    if(!NT_SUCCESS(status)){NpuIommuRelease(n);return status;}
    n->PagedMemory=TRUE;return STATUS_SUCCESS;
}
VOID NpuIommuRelease(NPU *n) {
    if(!n->PageTables||NpuBusy(n))return;
    if(n->SmmuDomain) {
        if(!NT_SUCCESS(QcomSmmuDomain(' UPN',n->SmmuDomain,QCOM_SMMU_RELEASE,0)))return;
        n->SmmuDomain=0;
    }
    MmFreeContiguousMemorySpecifyCache(n->PageTables,TABLE_BYTES,MmNonCached);
    n->PageTables=NULL;n->PagedMemory=FALSE;
}
NTSTATUS NpuIommuMap(NPU *n, NPU_ALLOCATION *a) {
    if (!n->PagedMemory || !a->Paged || !a->Mdl) return STATUS_INVALID_DEVICE_STATE;
    if (a->Iova) return STATUS_SUCCESS;
    ULONGLONG next = IOVA_START;
    for (ULONG attempt = 0; attempt <= NPU_ALLOCATIONS * NPU_CLIENTS; attempt++) {
        if (a->Bytes > IOVA_END - next) return STATUS_INSUFFICIENT_RESOURCES;
        BOOLEAN collision = FALSE;
        for (PLIST_ENTRY p = n->Clients.Flink; p != &n->Clients && !collision; p = p->Flink) {
            NPU_CLIENT *s = CONTAINING_RECORD(p, NPU_CLIENT, Entry);
            for (ULONG i = 0; i < NPU_ALLOCATIONS; i++) {
                NPU_ALLOCATION *other = &s->Allocations[i];
                if (other->Iova && next < other->Iova + other->Bytes && next + a->Bytes > other->Iova) {
                    next = other->Iova + other->Bytes; collision = TRUE; break;
                }
            }
        }
        if (collision) continue;
        PPFN_NUMBER pages = MmGetMdlPfnArray(a->Mdl);
        ULONGLONG entries[128];
        for (ULONG i = 0; i < a->Bytes / PAGE_SIZE;) {
            ULONGLONG address = next + (ULONGLONG)i * PAGE_SIZE;
            ULONG count = min((ULONG)RTL_NUMBER_OF(entries), min(a->Bytes / PAGE_SIZE - i, 512u - ((ULONG)(address >> PAGE_SHIFT) & 511u)));
            for (ULONG j = 0; j < count; j++) entries[j] = ((ULONGLONG)pages[i + j] << PAGE_SHIFT) | 0xe43;
            // Generate entries in cached stack memory before writing the noncached table.
            RtlCopyMemory(Leaf(n, address), entries, count * sizeof(*entries));
            i += count;
        }
        a->Iova = next;
        return Invalidate(n);
    }
    return STATUS_INSUFFICIENT_RESOURCES;
}
NTSTATUS NpuIommuUnmap(NPU *n, NPU_ALLOCATION *a) {
    if (!a->Iova) return STATUS_SUCCESS;
    for (ULONG i = 0; i < a->Bytes / PAGE_SIZE;) {
        ULONGLONG address = a->Iova + (ULONGLONG)i * PAGE_SIZE;
        ULONG count = min(a->Bytes / PAGE_SIZE - i, 512u - ((ULONG)(address >> PAGE_SHIFT) & 511u));
        RtlZeroMemory(Leaf(n, address), count * sizeof(ULONGLONG));
        i += count;
    }
    NTSTATUS status = Invalidate(n);
    if (NT_SUCCESS(status)) a->Iova = 0;
    return status;
}
