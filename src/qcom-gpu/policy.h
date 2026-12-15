#pragma once

static inline ULONG GpuChooseLevel(const ULONG *khz,ULONG maximum,ULONG desired) {
    ULONG level=1;
    while(level<maximum && khz[level]<desired)++level;
    return level;
}
static inline ULONG GpuBusyLevel(const ULONG *khz,ULONG current,ULONG busy,ULONG ceiling) {
    if(busy<=DVFS_IDLE_PERCENT)return current;
    if(busy>=45)return min(current+6,ceiling);
    if(busy>=25)return max(current,GpuChooseLevel(khz,ceiling,khz[current]*busy/35));
    ULONG desired=GpuChooseLevel(khz,ceiling,khz[current]*busy/35);
    return current>1 && desired<current-1?current-1:desired;
}
