#include "../../platform/rpmh_ldo.inc"

static NTSTATUS VoteLdoLocked(PHRPMH ctx,ULONG id,ULONG mv) {
    static const CHAR *const Names[2][4] = {
        { "L4B_E0", "L4B_E1", "L4B", "ldob4" },
        { "L16B_E0", "L16B_E1", "L16B", "ldob16" }
    };
    ULONG index=id==4?0:1;
    ULONG expected=index?0x41900u:0x40800u;
    for(ULONG i=0;i<RTL_NUMBER_OF(Names[0]);i++){
        ULONG address=0;
        NTSTATUS status=HrFind(ctx,Names[index][i],&address);
        if(status==STATUS_NOT_FOUND)continue;
        if(!NT_SUCCESS(status))return status;
        if(address!=expected)return STATUS_DEVICE_CONFIGURATION_ERROR;
        ULONG values[3]={mv,7,1};
        status=HrTransferLocked(ctx,address,TRUE,values);
        if(status!=STATUS_NOT_FOUND)return status;
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS
HrpmhVoteLdo (
    _In_ PHRPMH Ctx,
    _In_ ULONG Id,
    _In_ ULONG MilliVolts
    )
{
    if (Ctx == NULL || !Ctx->Initialized || Ctx->Faulted) return STATUS_INVALID_DEVICE_STATE;
    if ((Id != 4 || MilliVolts != 1800) && (Id != 16 || MilliVolts != 3104)) return STATUS_INVALID_PARAMETER;
    PLATFORM_LOCK_GUARD Guard = {0};
    NTSTATUS Status = PlatformLockAcquire(&Guard,FALSE);
    if (Status != STATUS_SUCCESS) return Status;
    __try {
        Status = VoteLdoLocked(Ctx, Id, MilliVolts);
    } __finally {
        NTSTATUS Released = PlatformLockRelease(&Guard);
        if (NT_SUCCESS(Status) && !NT_SUCCESS(Released)) Status = Released;
    }
    return Status;
}
