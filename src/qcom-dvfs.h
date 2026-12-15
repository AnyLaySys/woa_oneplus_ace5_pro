#pragma once
#define DVFS_SAMPLE_100NS 90000
#define DVFS_IDLE_PERCENT 9

static inline LONG DvfsTemperatureAverage(LONG average,LONG temperature) {
    return average==MINLONG?temperature*8:average+temperature-average/8;
}
