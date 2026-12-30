#include "cpupower.h"
#include "../platform/tsens.h"
#define TSENS_INT_ENABLE 0x04
#define TSENS_INT_STATUS 0x08
#define TSENS_INT_CLEAR  0x0c
#define TSENS_INT_MASK   0x10
#define TSENS_THRESHOLD  0x20

#define SM_WARM 900
#define SM_HOT 950
#define SM_COOL 850
#define SM_PEAK 1000
#define SM_CRITICAL 1100

static ULONG Read(ULONG domain,ULONG offset) {
    return READ_REGISTER_ULONG((PULONG)(Sm.Thermal[domain]+offset));
}
static VOID Write(ULONG domain,ULONG offset,ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(Sm.Thermal[domain]+offset),value);
}

static ULONG LastSensor(ULONG domain) {
    return domain?6:14;
}
static ULONG Sensors(ULONG domain) {
    return (2u<<LastSensor(domain))-2;
}
static ULONG ThresholdMask(ULONG domain) {
    ULONG sensors=Sensors(domain);
    return sensors|(sensors<<16);
}
static VOID Clear(ULONG domain,ULONG mask) {
    Write(domain,TSENS_INT_CLEAR,mask);
    Write(domain,TSENS_INT_CLEAR,0);
}

static BOOLEAN ThermalIsr(PKINTERRUPT interrupt,PVOID context) {
    UNREFERENCED_PARAMETER(interrupt);
    ULONG domain=(ULONG)(ULONG_PTR)context;
    ULONG mask=Read(domain,TSENS_INT_MASK),bits=ThresholdMask(domain);
    if(!(Read(domain,TSENS_INT_STATUS)&~mask&bits))return FALSE;
    Write(domain,TSENS_INT_MASK,mask|bits);
    Clear(domain,bits);
    InterlockedExchange(&Sm.ThermalPending,1);
    KeInsertQueueDpc(&Sm.WakeDpc,NULL,NULL);
    return TRUE;
}

typedef struct {
    ULONG Domain,Unmasked;
} SM_THERMAL_ARM;

static BOOLEAN ArmThermal(PVOID context) {
    const SM_THERMAL_ARM *arm=context;
    ULONG domain=arm->Domain;
    ULONG mask=ThresholdMask(domain);
    ULONG saved=Read(domain,TSENS_INT_MASK)&~mask;
    Write(domain,TSENS_INT_MASK,saved|mask);
    Clear(domain,mask);
    Write(domain,TSENS_INT_MASK,saved|(mask&~arm->Unmasked));
    return TRUE;
}

static VOID SetTrips(ULONG domain,LONG peak,const LONG *samples) {
    SM_THERMAL_ARM arm={domain,0};
    KeSynchronizeExecution(Sm.Interrupts[domain+1],ArmThermal,&arm);
    LONG trip=peak<SM_WARM?SM_WARM:(peak<SM_HOT?SM_HOT:(peak<SM_PEAK?SM_PEAK:SM_CRITICAL));
    ULONG high=peak>=SM_CRITICAL?2047:(ULONG)(min(peak+50,trip)&0xfff);
    LONG low=max(peak-50,-400);
    if(peak<SM_CRITICAL)arm.Unmasked=Sensors(domain)<<16;
    for(ULONG i=1;i<=LastSensor(domain);i++) {
        ULONG offset=TSENS_THRESHOLD+4*i;
        LONG lower=-400;
        if(samples[i]==peak*100&&peak>low) {
            lower=low;
            arm.Unmasked|=1u<<i;
        }
        ULONG value=(Read(domain,offset)&0xff000000u)|(high<<12)|(lower&0xfff);
        Write(domain,offset,value);
    }
    KeSynchronizeExecution(Sm.Interrupts[domain+1],ArmThermal,&arm);
}

static LONG CpuSamples(ULONG domain,LONG *samples) {
    ULONG last=LastSensor(domain);
    return TsensScan(Sm.Thermal[domain],last,last,samples,NULL);
}

static VOID QueryCpu(PVOID context,PVOID result,PVOID data) {
    UNREFERENCED_PARAMETER(context);
    TSENS_PEAKS *peaks=result;
    peaks->Cpu[0]=CpuSamples(0,data);
    peaks->Cpu[1]=CpuSamples(1,data?(LONG*)data+15:NULL);
}

VOID SmThermalInitialize(VOID) {
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++) {
        Sm.TemperatureAverage[d]=MINLONG;
        Sm.ThermalLimit[d]=SM_LEVEL_COUNT-1;
        PHYSICAL_ADDRESS p;p.QuadPart=0x0c228000ULL+d*0x1000;
        Sm.Thermal[d]=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
    }
    TsensEvents(&Sm.ThermalEvents);
    PCALLBACK_OBJECT channel;
    if(NT_SUCCESS(TsensChannel(&channel))) {
        Sm.TsensRegistration=ExRegisterCallback(channel,QueryCpu,NULL);
        ObDereferenceObject(channel);
    }
}
VOID SmThermalClose(VOID) {
    if(Sm.TsensRegistration)ExUnregisterCallback(Sm.TsensRegistration);
    if(Sm.ThermalEvents)ObDereferenceObject(Sm.ThermalEvents);
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++)if(Sm.Thermal[d]) {
        MmUnmapIoSpace(Sm.Thermal[d],PAGE_SIZE);Sm.Thermal[d]=NULL;
    }
}
ULONG SmThermalUpdate(VOID) {
    ULONG interval=0;
    ULONGLONG now=KeQueryInterruptTime();
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++) {
        LONG samples[15];
        LONG temperature=CpuSamples(d,samples);
        if(temperature==MINLONG) {
            InterlockedExchange(&Sm.TemperatureAverage[d],MINLONG);
            interval=DVFS_SAMPLE_100NS;
            continue;
        }
        LONG average=DvfsTemperatureAverage(Sm.TemperatureAverage[d],temperature);
        InterlockedExchange(&Sm.TemperatureAverage[d],average);
        LONG filtered=average/8;
        ULONG limit=(ULONG)Sm.ThermalLimit[d];
        ULONG floor=d?2u:4u;
        if(temperature>=SM_CRITICAL || filtered>=SM_CRITICAL) {
            interval=DVFS_SAMPLE_100NS;
            limit=min(limit,floor);
            Sm.ThermalAt[d]=now;
        } else if(temperature>=SM_PEAK || filtered>=SM_HOT) {
            BOOLEAN peak=temperature>=SM_PEAK && limit>12u;
            if(peak || !Sm.ThermalAt[d] || now-Sm.ThermalAt[d]>=2500000ULL) {
                if(peak)limit=12u;
                else if(limit>floor)--limit;
                Sm.ThermalAt[d]=now;
            }
        } else if(temperature>=SM_WARM && limit>13u) {
            limit=13u;
            Sm.ThermalAt[d]=now;
        } else if(temperature<=SM_COOL && filtered<=SM_COOL &&
                  limit<SM_LEVEL_COUNT-1 && now-Sm.ThermalAt[d]>=2500000ULL) {
            ++limit;
            Sm.ThermalAt[d]=now;
        }
        InterlockedExchange(&Sm.ThermalLimit[d],(LONG)limit);
        if(Sm.ThermalInterrupts)
            SetTrips(d,temperature,samples);
        if(!interval && (temperature>=SM_HOT || filtered>=SM_HOT || limit<SM_LEVEL_COUNT-1))
            interval=SM_THERMAL_INTERVAL;
    }
    if(Sm.ThermalInterrupts)TsensSignal(Sm.ThermalEvents,CpuChanged);
    return interval;
}

NTSTATUS SmThermalConnect(PCM_PARTIAL_RESOURCE_DESCRIPTOR *resources) {
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++) {
        if(!Sm.Thermal[d])return STATUS_INSUFFICIENT_RESOURCES;
    }
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++) {
        Sm.ThermalMask[d]=Read(d,TSENS_INT_MASK);
        Sm.ThermalEnable[d]=Read(d,TSENS_INT_ENABLE);
        for(ULONG i=1;i<=LastSensor(d);i++)
            Sm.ThermalTrips[d][i]=Read(d,TSENS_THRESHOLD+4*i);
        ULONG mask=ThresholdMask(d);
        Write(d,TSENS_INT_MASK,Sm.ThermalMask[d]|mask);
        Clear(d,mask);
        NTSTATUS status=SmConnectInterrupt(resources[d],ThermalIsr,(PVOID)(ULONG_PTR)d,&Sm.Interrupts[d+1]);
        if(!NT_SUCCESS(status)) {
            Write(d,TSENS_INT_MASK,Sm.ThermalMask[d]);
            SmThermalDisconnect();
            return status;
        }
        Write(d,TSENS_INT_ENABLE,Sm.ThermalEnable[d]|3);
    }
    Sm.ThermalInterrupts=TRUE;
    return STATUS_SUCCESS;
}

VOID SmThermalDisconnect(VOID) {
    Sm.ThermalInterrupts=FALSE;
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++) {
        if(!Sm.Interrupts[d+1])continue;
        SM_THERMAL_ARM masked={d,0};
        KeSynchronizeExecution(Sm.Interrupts[d+1],ArmThermal,&masked);
        SmDisconnectInterrupt(Sm.Interrupts[d+1]);
        Sm.Interrupts[d+1]=NULL;
        for(ULONG i=1;i<=LastSensor(d);i++)
            Write(d,TSENS_THRESHOLD+4*i,Sm.ThermalTrips[d][i]);
        Write(d,TSENS_INT_ENABLE,Sm.ThermalEnable[d]);
        Write(d,TSENS_INT_MASK,Sm.ThermalMask[d]);
    }
}

ULONG SmEffectiveCeiling(ULONG domain) {
    if(domain>=SM_DOMAIN_COUNT || Sm.Fault || Sm.TemperatureAverage[domain]==MINLONG)return 0;
    return (ULONG)Sm.ThermalLimit[domain];
}
