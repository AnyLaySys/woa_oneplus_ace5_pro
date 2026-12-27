#pragma once
#define GMU_TABLE_BYTES (3u*1024*1024)
#define GPU_TABLE_BYTES ((ULONG)((1+GPU_VA_END/0x40000000+GPU_VA_END/0x200000)*4096))
static __forceinline PULONGLONG L2Entry(GPU_VM *vm,ULONGLONG address,BOOLEAN create) {
    PULONGLONG table=(PULONGLONG)vm->Tables.Cpu;
    PULONGLONG p=table+((address>>30)&511);
    if(!*p) {
        if(!create || vm->Used>=vm->Tables.Size/4096)return NULL;
        *p=(vm->Tables.Physical+((ULONGLONG)vm->Used++<<12))|3;
        vm->RootGeneration++;
    }
    ULONGLONG offset=(*p&0xFFFFFFFFF000ULL)-vm->Tables.Physical;
    if(offset>=vm->Tables.Size)return NULL;
    table=(PULONGLONG)(vm->Tables.Cpu+offset);
    return table+((address>>21)&511);
}
static __forceinline PULONGLONG Entry(GPU_VM *vm,ULONGLONG address,BOOLEAN create) {
    PULONGLONG l2=L2Entry(vm,address,create);
    if(!l2)return NULL;
    ULONGLONG descriptor=*l2;
    if(!descriptor) {
        if(!create || vm->Used>=vm->Tables.Size/4096)return NULL;
        descriptor=(vm->Tables.Physical+((ULONGLONG)vm->Used++<<12))|3;
        *l2=descriptor;
    } else if((descriptor&3)==1) {
        if(!create || vm->Used>=vm->Tables.Size/4096)return NULL;
        ULONG page=vm->Used++;
        PULONGLONG leaf=(PULONGLONG)(vm->Tables.Cpu+((ULONGLONG)page<<12));
        ULONGLONG base=descriptor&0xFFFFFFFFF000ULL,attr=(descriptor&0xFFF0000000000FFFULL)|2;
        for(ULONG i=0;i<512;i++)leaf[i]=(base+((ULONGLONG)i<<12))|attr;
        KeMemoryBarrier();
        descriptor=(vm->Tables.Physical+((ULONGLONG)page<<12))|3;
        *l2=descriptor;
    }
    ULONGLONG offset=(descriptor&0xFFFFFFFFF000ULL)-vm->Tables.Physical;
    if(offset>=vm->Tables.Size)return NULL;
    return (PULONGLONG)(vm->Tables.Cpu+offset)+((address>>12)&511);
}
