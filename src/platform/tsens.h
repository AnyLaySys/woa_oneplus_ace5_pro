#pragma once

typedef struct {
    LONG Cpu[2],Gpu;
} TSENS_PEAKS;

enum { CpuChanged=1, GpuReady=2, GpuChanged=4, GpuOffline=8 };

static inline NTSTATUS TsensOpen(PCALLBACK_OBJECT *object,PCWSTR path) {
    UNICODE_STRING name;
    RtlInitUnicodeString(&name,path);
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes,&name,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE|OBJ_PERMANENT,NULL,NULL);
    return ExCreateCallback(object,&attributes,TRUE,TRUE);
}

static inline NTSTATUS TsensChannel(PCALLBACK_OBJECT *object) {
    return TsensOpen(object,L"\\Callback\\HummerTsens");
}

static inline NTSTATUS TsensEvents(PCALLBACK_OBJECT *object) {
    return TsensOpen(object,L"\\Callback\\HummerThermalEvents");
}

static inline VOID TsensSignal(PCALLBACK_OBJECT events,ULONG event) {
    if(events)ExNotifyCallback(events,(PVOID)(ULONG_PTR)event,NULL);
}

static inline LONG TsensValue(PUCHAR base,ULONG index) {
    for(ULONG attempt=0;attempt<3;attempt++) {
        ULONG raw=READ_REGISTER_ULONG((PULONG)(base+0xa0+4*index));
        LONG t=(LONG)(raw<<20)>>20;
        if(raw!=MAXULONG&&(raw&0x200000)&&t>=-400&&t<=2000)return t;
    }
    return MINLONG;
}

static inline LONG TsensScan(PUCHAR base,ULONG last,ULONG peakEnd,LONG *samples,ULONG *cool) {
    LONG peak=MINLONG;
    if(base)for(ULONG i=samples?0:1;i<=(samples?last:peakEnd);i++) {
        LONG t=TsensValue(base,i);
        if(samples)samples[i]=t==MINLONG?MINLONG:t*100;
        if(t==MINLONG)continue;
        if(i&&i<=peakEnd)peak=max(peak,t);
        if(cool&&t<=1090)*cool|=1u<<i;
    }
    return peak;
}

static inline TSENS_PEAKS TsensQuery(PCALLBACK_OBJECT channel,LONG *samples) {
    TSENS_PEAKS peaks={{MINLONG,MINLONG},MINLONG};
    if(channel)ExNotifyCallback(channel,&peaks,samples);
    return peaks;
}
