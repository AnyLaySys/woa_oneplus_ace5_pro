#pragma once
#define DDR_WINDOW_MS 4u
#define DDR_LEVEL_COUNT 7u

static const unsigned DdrLlcKhz[DDR_LEVEL_COUNT]={350000,533000,600000,806000,933000,1066000,1211000};
static const unsigned DdrFrequencyKhz[DDR_LEVEL_COUNT]={547000,1555000,2092000,3187000,3686000,4224000,4761000};

static inline unsigned DdrDemand(unsigned bytes) {
    return (unsigned)(((unsigned long long)bytes*100+DDR_WINDOW_MS*16*70-1)/(DDR_WINDOW_MS*16*70));
}
static inline unsigned DdrLevel(unsigned long long demand) {
    unsigned level=0;
    while(level<DDR_LEVEL_COUNT-1 && DdrLlcKhz[level]<demand)level++;
    return level;
}
static inline unsigned DdrThreshold(unsigned level,unsigned percent) {
    return (unsigned)(((unsigned long long)DdrLlcKhz[level]*16*percent*DDR_WINDOW_MS+6553600-1)/6553600);
}
