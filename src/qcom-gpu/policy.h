#pragma once

static inline ULONG GpuChooseLevel(const ULONG *khz,ULONG maximum,ULONG desired) {
    ULONG level=1;
    while(level<maximum && khz[level]<desired)++level;
    return level;
}
static inline ULONG GpuResponsiveDemand(const ULONG *khz,
    ULONG current,ULONG busy,ULONG ceiling,int slowPending,int holdRaised) {
    if(current>ceiling)return ceiling;
    ULONG target=GpuChooseLevel(khz,ceiling,342000);
    if(busy>DVFS_IDLE_PERCENT || slowPending) {
        ULONG level=(slowPending || busy>=63)?current+2:
            GpuChooseLevel(khz,ceiling,khz[current]*busy/63);
        if(target<level)target=level;
    }
    if(holdRaised && target<current)target=current;
    return target<ceiling?target:ceiling;
}
