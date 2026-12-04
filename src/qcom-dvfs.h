#pragma once
#define DVFS_SAMPLE_100NS 90000
#define DVFS_IDLE_PERCENT 9

static inline LONG DvfsTemperatureAverage(LONG average,LONG temperature) {
    return average==MINLONG?temperature*8:average+temperature-average/8;
}
static inline BOOLEAN DvfsHold(ULONGLONG now,ULONGLONG raised,int pending,ULONGLONG last) {
    return raised && now-raised<900000 && (pending || (last && now-last<=1800000));
}
static inline ULONG DvfsDelayDown(ULONG target,ULONG current,ULONG busy,ULONG ceiling,ULONG *samples) {
    if(target<current && busy>DVFS_IDLE_PERCENT && current<=ceiling) {
        if(++*samples<10)return current;
        if(target+1<current)target=current-1;
    }
    *samples=0;return target;
}
