#include "cpupower.h"
#include "../platform/tsens.h"
#define TSENS_INT_ENABLE 0x04
#define TSENS_INT_STATUS 0x08
#define TSENS_INT_CLEAR  0x0c
#define TSENS_INT_MASK   0x10
#define TSENS_THRESHOLD  0x20

static ULONG Read(ULONG domain,ULONG offset) {
    return READ_REGISTER_ULONG((PULONG)(Sm.Thermal[domain]+offset));
}
static VOID Write(ULONG domain,ULONG offset,ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(Sm.Thermal[domain]+offset),value);
}

static ULONG Sensors(ULONG domain) {
    return domain?0x007e:0x7ffe;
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
    ULONG mask=Read(domain,TSENS_INT_MASK);
    if(!(Read(domain,TSENS_INT_STATUS)&~mask&ThresholdMask(domain)))return FALSE;
    Write(domain,TSENS_INT_MASK,mask|ThresholdMask(domain));
    Clear(domain,ThresholdMask(domain));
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

static VOID SetTrips(ULONG domain,LONG peak,BOOLEAN throttled,ULONG cool,const LONG *samples) {
    ULONG sensors=Sensors(domain);
    SM_THERMAL_ARM arm={domain,0};
    ULONG high=peak>=1100?2047:(ULONG)(min(peak+50,1100)&0xfff);
    LONG low=max(peak-50,-400);
    if(throttled)arm.Unmasked=sensors&~cool;
    arm.Unmasked|=sensors<<16;
    SM_THERMAL_ARM masked={domain,0};
    KeSynchronizeExecution(Sm.Interrupts[domain+1],ArmThermal,&masked);
    for(ULONG i=1;i<=(domain?6u:14u);i++) {
        ULONG offset=TSENS_THRESHOLD+4*i;
        LONG lower=1090;
        if(samples[i]==peak*100&&peak>low) {
            lower=throttled&&peak>1090?max(low,1090):low;
            arm.Unmasked|=1u<<i;
        }
        ULONG value=(Read(domain,offset)&0xff000000u)|(high<<12)|(lower&0xfff);
        Write(domain,offset,value);
    }
    KeSynchronizeExecution(Sm.Interrupts[domain+1],ArmThermal,&arm);
}

static LONG CpuSamples(ULONG domain,LONG *samples,ULONG *cool) {
    ULONG last=domain?6:14;
    return TsensScan(Sm.Thermal[domain],last,last,samples,cool);
}

static VOID QueryCpu(PVOID context,PVOID result,PVOID data) {
    UNREFERENCED_PARAMETER(context);
    TSENS_PEAKS *peaks=result;
    peaks->Cpu[0]=CpuSamples(0,data,NULL);
    peaks->Cpu[1]=CpuSamples(1,data?(LONG*)data+15:NULL,NULL);
}

VOID SmThermalInitialize(VOID) {
    for(ULONG d=0;d<2;d++) {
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
    for(ULONG d=0;d<2;d++)if(Sm.Thermal[d]) {
        MmUnmapIoSpace(Sm.Thermal[d],PAGE_SIZE);Sm.Thermal[d]=NULL;
    }
}
BOOLEAN SmThermalUpdate(VOID) {
    BOOLEAN sampleAgain=FALSE;
    ULONGLONG now=KeQueryInterruptTime();
    for(ULONG d=0;d<2;d++) {
        ULONG cool=0;
        LONG samples[15];
        LONG temperature=CpuSamples(d,samples,&cool);
        if(temperature==MINLONG) {
            InterlockedExchange(&Sm.TemperatureAverage[d],MINLONG);
            sampleAgain=TRUE;
            continue;
        }
        LONG average=DvfsTemperatureAverage(Sm.TemperatureAverage[d],temperature);
        InterlockedExchange(&Sm.TemperatureAverage[d],average);
        LONG filtered=average/8;
        ULONG limit=(ULONG)Sm.ThermalLimit[d];
        ULONG floor=d?2u:4u;
        if(temperature>=1110 || filtered>=1100) {
            if(!Sm.ThermalAt[d] || now-Sm.ThermalAt[d]>=12000000ULL) {
                if(limit>floor)limit--;
                Sm.ThermalAt[d]=now;
            }
        } else if(filtered<=1090 && limit<SM_LEVEL_COUNT-1) {
            if(!Sm.ThermalAt[d] || now-Sm.ThermalAt[d]>=9000000ULL) {
                limit++;
                Sm.ThermalAt[d]=now;
            }
        }
        InterlockedExchange(&Sm.ThermalLimit[d],(LONG)limit);
        BOOLEAN throttled=limit<SM_LEVEL_COUNT-1;
        if(Sm.ThermalInterrupts)
            SetTrips(d,temperature,throttled,cool,samples);
        if(temperature>=1100 || filtered>=1100 ||
           (throttled && (temperature<=1090 || filtered<=1090)))sampleAgain=TRUE;
    }
    if(Sm.ThermalInterrupts)TsensSignal(Sm.ThermalEvents,CpuChanged);
    return sampleAgain;
}

NTSTATUS SmThermalConnect(PCM_PARTIAL_RESOURCE_DESCRIPTOR *resources) {
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++) {
        if(!Sm.Thermal[d])return STATUS_INSUFFICIENT_RESOURCES;
    }
    for(ULONG d=0;d<SM_DOMAIN_COUNT;d++) {
        Sm.ThermalMask[d]=Read(d,TSENS_INT_MASK);
        Sm.ThermalEnable[d]=Read(d,TSENS_INT_ENABLE);
        for(ULONG i=1;i<=(d?6u:14u);i++)
            Sm.ThermalTrips[d][i]=Read(d,TSENS_THRESHOLD+4*i);
        Write(d,TSENS_INT_MASK,Sm.ThermalMask[d]|ThresholdMask(d));
        Clear(d,ThresholdMask(d));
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
        for(ULONG i=1;i<=(d?6u:14u);i++)
            Write(d,TSENS_THRESHOLD+4*i,Sm.ThermalTrips[d][i]);
        Write(d,TSENS_INT_ENABLE,Sm.ThermalEnable[d]);
        Write(d,TSENS_INT_MASK,Sm.ThermalMask[d]);
    }
}

ULONG SmEffectiveCeiling(ULONG domain) {
    if(domain>=2 || Sm.Fault || Sm.TemperatureAverage[domain]==MINLONG)return 0;
    return (ULONG)Sm.ThermalLimit[domain];
}
