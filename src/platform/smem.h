#pragma once
#include "lock.h"

static BOOLEAN PlatformSmemLock(PUCHAR mutex,PLATFORM_LOCK_GUARD *guard,ULONG polls) {
    if(!mutex || !NT_SUCCESS(PlatformLockAcquireNamed(guard,L"\\Device\\AnyLaySys.Smem.Serialization.v1",1000)))return FALSE;
    for(ULONG i=0;i<polls;i++) {
        WRITE_REGISTER_ULONG((PULONG)mutex,1);
        KeMemoryBarrier();
        if(READ_REGISTER_ULONG((PULONG)mutex)==1)return TRUE;
        KeStallExecutionProcessor(1);
    }
    PlatformLockRelease(guard);return FALSE;
}

static VOID PlatformSmemUnlock(PUCHAR mutex,PLATFORM_LOCK_GUARD *guard) {
    KeMemoryBarrier();WRITE_REGISTER_ULONG((PULONG)mutex,0);
    PlatformLockRelease(guard);
}
