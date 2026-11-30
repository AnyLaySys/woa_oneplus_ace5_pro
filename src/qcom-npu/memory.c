#include "npu.h"

NTSTATUS NpuMappingAcquire(NPU *n) {
    if(n->MappingReady)return STATUS_SUCCESS;
    NTSTATUS status=NpuIommuAcquire(n);
    if(NT_SUCCESS(status)){n->MappingReady=TRUE;NpuMemoryInitialize(n);}
    return status;
}
VOID NpuMappingRelease(NPU *n) {
    if(NpuBusy(n))return;
    NpuIommuRelease(n);
    if(!n->SmmuDomain)n->MappingReady=FALSE;
}
