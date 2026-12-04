#include "cpupower.h"
VOID SmThermalInitialize(VOID) {
    for(ULONG d=0;d<2;d++) {
        Sm.TemperatureAverage[d]=MINLONG;
        Sm.ThermalLimit[d]=SM_LEVEL_COUNT-1;
        PHYSICAL_ADDRESS p;p.QuadPart=0x0c228000ULL+d*0x1000;
        Sm.Thermal[d]=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READONLY|PAGE_NOCACHE);
    }
}
VOID SmThermalClose(VOID) {
    for(ULONG d=0;d<2;d++)if(Sm.Thermal[d]) {
        MmUnmapIoSpace(Sm.Thermal[d],PAGE_SIZE);Sm.Thermal[d]=NULL;
    }
}
VOID SmThermalUpdate(VOID) {
    ULONGLONG now=KeQueryInterruptTime();
    for(ULONG d=0;d<2;d++) {
        LONG temperature=MINLONG;
        if(Sm.Thermal[d])for(ULONG i=1;i<=(d?6u:14u);i++) {
            ULONG raw=READ_REGISTER_ULONG((PULONG)(Sm.Thermal[d]+0xa0+4*i));
            LONG value=(LONG)(raw<<20)>>20;
            if(raw!=MAXULONG && (raw&0x200000u) && value>=-400 && value<=2000)
                temperature=max(temperature,value);
        }
        if(temperature==MINLONG){InterlockedExchange(&Sm.TemperatureAverage[d],MINLONG);continue;}
        LONG average=DvfsTemperatureAverage(Sm.TemperatureAverage[d],temperature);
        InterlockedExchange(&Sm.TemperatureAverage[d],average);
        ULONG limit=(ULONG)Sm.ThermalLimit[d];
        if(temperature>=1110){limit=0;Sm.ThermalAt[d]=now;}
        else if(average/8>=1050 || temperature>=1060) {
            if(limit && (!Sm.ThermalAt[d] || now-Sm.ThermalAt[d]>=2700000ULL)){limit--;Sm.ThermalAt[d]=now;}
        } else if(average/8<=1010 && temperature<=1020) {
            limit=SM_LEVEL_COUNT-1;Sm.ThermalAt[d]=0;
        }
        InterlockedExchange(&Sm.ThermalLimit[d],(LONG)limit);
    }
}
ULONG SmEffectiveCeiling(ULONG domain) {
    if(domain>=2 || Sm.Fault || Sm.TemperatureAverage[domain]==MINLONG)return 0;
    return (ULONG)Sm.ThermalLimit[domain];
}
