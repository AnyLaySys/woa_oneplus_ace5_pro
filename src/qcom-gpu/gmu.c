#include "gpu.h"
#include "../platform/tsens.h"
#include "regs.h"
#include "perf-table.h"
#include "policy.h"
#include "../platform/lock.h"

typedef struct { ULONG Status,Address,Type,Size,MessageSize,Dropped,RxWatermark,TxWatermark,RxRequest,TxRequest,Read,Write; } HFI_QUEUE;
typedef struct { ULONG Version,Size,Offset,Stride,Count,Active; HFI_QUEUE Queue[3]; } HFI_TABLE;
NTSTATUS GpuFirmware(HANDLE directory,PCWSTR name,ULONG maximum,PUCHAR *data,PULONG size) {
    UNICODE_STRING path;RtlInitUnicodeString(&path,name);
    OBJECT_ATTRIBUTES attr;InitializeObjectAttributes(&attr,&path,OBJ_KERNEL_HANDLE|OBJ_CASE_INSENSITIVE,directory,NULL);
    IO_STATUS_BLOCK io;HANDLE file;
    NTSTATUS status=ZwCreateFile(&file,FILE_GENERIC_READ,&attr,&io,NULL,0,FILE_SHARE_READ,FILE_OPEN,FILE_SYNCHRONOUS_IO_NONALERT|FILE_NON_DIRECTORY_FILE,NULL,0);
    if(!NT_SUCCESS(status))return status;
    FILE_STANDARD_INFORMATION info;
    status=ZwQueryInformationFile(file,&io,&info,sizeof(info),FileStandardInformation);
    if(NT_SUCCESS(status) && (info.EndOfFile.QuadPart<=0 || info.EndOfFile.QuadPart>maximum))status=STATUS_INVALID_IMAGE_FORMAT;
    if(NT_SUCCESS(status)) {
        *size=(ULONG)info.EndOfFile.QuadPart;*data=ExAllocatePool2(POOL_FLAG_NON_PAGED|POOL_FLAG_UNINITIALIZED,*size,GPU_TAG);
        if(!*data)status=STATUS_INSUFFICIENT_RESOURCES;
        else {
            status=ZwReadFile(file,NULL,NULL,NULL,&io,*data,*size,NULL,NULL);
            if(NT_SUCCESS(status) && io.Information!=*size)status=STATUS_END_OF_FILE;
            if(!NT_SUCCESS(status)){ExFreePoolWithTag(*data,GPU_TAG);*data=NULL;}
        }
    }
    ZwClose(file);return status;
}
static NTSTATUS Allocate(GPU *g,GPU_BO *bo,ULONG size,ULONGLONG address) {
    NTSTATUS status=GpuAllocate(bo,size);
    return NT_SUCCESS(status)?GpuMap(g,1,bo,address):status;
}
static NTSTATUS Load(GPU *g) {
    PUCHAR data=NULL;ULONG size=0;
    NTSTATUS status=GpuFirmware(NULL,L"\\SystemRoot\\System32\\drivers\\qcom-gpu\\gen80000_gmu.bin",0x40000,&data,&size);
    if(!NT_SUCCESS(status))return status;
    for(ULONG at=0;at<size;) {
        if(size-at<16){status=STATUS_INVALID_IMAGE_FORMAT;break;}
        ULONG *block=(PULONG)(data+at),address=block[0],bytes=block[1];
        at+=16;
        if(bytes>size-at || (bytes|address)&3){status=STATUS_INVALID_IMAGE_FORMAT;break;}
        if(bytes) {
            if(address<0x4000 && bytes<=0x4000-address) {
                for(ULONG i=0;i<bytes/4;i++)Gw(g,REG_A6XX_GMU_CM3_ITCM_START+address/4+i,((PULONG)(data+at))[i]);
            } else if(address>=0x10004000 && address<0x10008000 && bytes<=0x10008000-address) {
                for(ULONG i=0;i<bytes/4;i++)Gw(g,REG_A6XX_GMU_CM3_DTCM_START+(address-0x10004000)/4+i,((PULONG)(data+at))[i]);
            } else if(address>=0x4000 && address<0x1000000 && bytes<=0x1000000-address)
                RtlCopyMemory(g->Cache.Cpu+address-0x4000,data+at,bytes);
            else {status=STATUS_INVALID_IMAGE_FORMAT;break;}
        }
        at+=bytes;
    }
    ExFreePoolWithTag(data,GPU_TAG);KeMemoryBarrier();return status;
}
static VOID Queues(GPU *g) {
    HFI_TABLE *t=(PVOID)g->Hfi.Cpu;
    t->Size=sizeof(*t);t->Offset=6;t->Stride=12;t->Count=t->Active=3;
    for(ULONG i=0;i<3;i++) {
        HFI_QUEUE *q=t->Queue+i;
        q->Status=1;q->Address=(ULONG)g->Hfi.Address+(i+1)*4096;q->Type=0xA00|i;q->Size=1024;
        q->RxWatermark=q->TxWatermark=q->RxRequest=1;
    }
}
static NTSTATUS Send(GPU *g,ULONG id,PULONG data,ULONG words) {
    if(!words || words>255)return STATUS_INVALID_PARAMETER;
    volatile HFI_TABLE *t=(PVOID)g->Hfi.Cpu;volatile HFI_QUEUE *tx=t->Queue,*rx=t->Queue+1;
    volatile ULONG *out=(PULONG)(g->Hfi.Cpu+4096),*in=(PULONG)(g->Hfi.Cpu+8192);
    ULONG at=tx->Write,space=(tx->Read-at-1)&1023,padded=(words+3)&~3u;
    if(at>=1024 || tx->Read>=1024 || space<padded)return STATUS_DEVICE_BUSY;
    BOOLEAN interrupt=g->Stage>=7;
    if(interrupt)KeClearEvent(&g->HfiReply);
    rx->RxRequest=1;
    g->Sequence=(g->Sequence+1)%4095;data[0]=(g->Sequence<<20)|(words<<8)|id;
    for(ULONG i=0;i<padded;i++)out[(at+i)&1023]=i<words?data[i]:0xFAFAFAFA;
    KeMemoryBarrier();tx->Write=(at+padded)&1023;Gw(g,REG_A6XX_GMU_HOST2GMU_INTR_SET,1);
    ULONGLONG end=KeQueryInterruptTime()+10000000;
    ULONG limit=1024;
    for(;;) {
        if(g->Fault && id!=33)return (NTSTATUS)g->Fault;
        ULONGLONG now=KeQueryInterruptTime();
        ULONG r=rx->Read,w=limit<1024?limit:rx->Write;
        if(r>=1024 || w>=1024)return STATUS_DEVICE_PROTOCOL_ERROR;
        if(now>=end)limit=w;
        if(r==w) {
            if(limit<1024) {
                g->HfiTxConsumed=tx->Read==tx->Write;
                return STATUS_IO_TIMEOUT;
            }
            if(interrupt) {
                rx->RxRequest=1;
                KeMemoryBarrier();
                if(rx->Write!=w)continue;
                LARGE_INTEGER timeout={.QuadPart=-(LONGLONG)min(end-now,100000ULL)};
                NTSTATUS wait=KeWaitForSingleObject(&g->HfiReply,Executive,KernelMode,FALSE,&timeout);
                if(wait!=STATUS_SUCCESS && wait!=STATUS_TIMEOUT)return STATUS_UNSUCCESSFUL;
            } else KeStallExecutionProcessor(10);
            continue;
        }
        KeMemoryBarrier();
        ULONG header=in[r],n=(header>>8)&255,available=(w-r)&1023;
        if(n<3 || n>20 || ((n+3)&~3u)>available)return STATUS_DEVICE_PROTOCOL_ERROR;
        ULONG original=in[(r+1)&1023],error=in[(r+2)&1023];
        KeMemoryBarrier();rx->Read=(r+n+3)&1020;
        if(!interrupt)Gw(g,REG_A6XX_GMU_GMU2HOST_INTR_CLR,GMU_HFI_MSGQ);
        if((header&255)==100)return STATUS_DEVICE_HARDWARE_ERROR;
        if(((header>>16)&15)==1 && original==data[0])
            return error?STATUS_DEVICE_PROTOCOL_ERROR:STATUS_SUCCESS;
    }
}
static NTSTATUS Bandwidth(GPU *g,PULONG bw) {
    ULONG addr=0,aux=0,n=0;NTSTATUS status;
    RtlZeroMemory(bw,160*sizeof(ULONG));bw[1]=g->PerfCount?g->PerfCount:2;bw[2]=1;bw[3]=3;bw[4]=1;
    status=GpuDb(g,"CN0",&addr,&aux,&n);
    if(!NT_SUCCESS(status))return status;
    bw[6]=addr;bw[12]=0x40000000;bw[18]=0x60000001;
    static const PCSTR names[]={"SH0","MC0","ACV"};
    ULONG units[3],widths[3],vcd[3];
    for(ULONG i=0;i<3;i++) {
        status=GpuDb(g,names[i],&addr,&aux,&n);if(!NT_SUCCESS(status) || n<8)return STATUS_DEVICE_CONFIGURATION_ERROR;
        bw[24+i]=addr;units[i]=GpuRead(g->Db,aux);
        ULONG tail=GpuRead(g->Db,aux+4);widths[i]=tail&65535;vcd[i]=(tail>>16)&255;
        if(!units[i] && i<2)return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    for(ULONG i=0;i<3;i++) {
        ULONG commit=i==2 || vcd[i]!=vcd[i+1]?0x40000000:0;
        bw[32+i]=commit;if(commit)bw[5]|=1u<<i;
        for(ULONG j=1;j<bw[1];j++) {
            ULONG bandwidth=g->PerfCount?g->PerfBw[j]:2136718;
            ULONGLONG peak=i==2?0:((ULONGLONG)bandwidth*widths[i]*1000/((i?4:16)*units[i]));
            ULONG vote=i==2?(bandwidth>=10687500?4u:0u):(ULONG)min(max(peak,1),0x3FFF);
            bw[32+j*8+i]=commit|0x20000000|(i==2?vote:((vote<<14)|vote));
        }
    }
    return STATUS_SUCCESS;
}
static NTSTATUS AcdPower(VOID) {
    PLATFORM_LOCK_GUARD guard={0};NTSTATUS status=PlatformLockAcquire(&guard,FALSE);
    if(!NT_SUCCESS(status))return status;
    PHYSICAL_ADDRESS address;address.QuadPart=0x0C300000;
    PUCHAR qmp=MmMapIoSpaceEx(address,0x400,PAGE_READWRITE|PAGE_NOCACHE);
    address.QuadPart=0x00406000;
    PUCHAR ipcc=MmMapIoSpaceEx(address,4096,PAGE_READWRITE|PAGE_NOCACHE);
    status=STATUS_INSUFFICIENT_RESOURCES;
    if(!qmp || !ipcc)goto done;
    status=STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONG mailbox=GpuRead(qmp,0x38);
    if(GpuRead(qmp,0)!=0x4D41494C || GpuRead(qmp,4)!=1 || GpuRead(qmp,0x34)<68 || mailbox>0x400-68)goto done;
    GpuWrite(qmp,0x10,GpuRead(qmp,0x0C));GpuWrite(qmp,0x24,0xFFFF);GpuWrite(ipcc,0x0C,0);
    status=GpuPoll(qmp,0x28,MAXULONG,0xFFFF,1000000);if(!NT_SUCCESS(status))goto done;
    GpuWrite(qmp,0x2C,0xFFFF);GpuWrite(ipcc,0x0C,0);
    status=GpuPoll(qmp,0x14,MAXULONG,0xFFFF,1000000);if(!NT_SUCCESS(status))goto done;
    GpuWrite(qmp,0x18,0xFFFF);GpuWrite(ipcc,0x0C,0);
    status=GpuPoll(qmp,0x30,MAXULONG,0xFFFF,1000000);if(!NT_SUCCESS(status))goto done;
    status=GpuPoll(qmp,mailbox,MAXULONG,0,1000000);if(!NT_SUCCESS(status))goto done;
    const CHAR message[64]="{class: gpu, res: acd, val: 1}";
    for(ULONG i=0;i<sizeof(message)/4;i++){ULONG word;RtlCopyMemory(&word,message+i*4,4);GpuWrite(qmp,mailbox+4+i*4,word);}
    GpuWrite(qmp,mailbox,sizeof(message));GpuRead(qmp,mailbox);GpuWrite(ipcc,0x0C,0);
    status=GpuPoll(qmp,mailbox,MAXULONG,0,1000000);
done:
    if(ipcc)MmUnmapIoSpace(ipcc,4096);
    if(qmp)MmUnmapIoSpace(qmp,0x400);
    NTSTATUS released=PlatformLockRelease(&guard);return NT_SUCCESS(status)?released:status;
}
static NTSTATUS SetFrequency(GPU *g,ULONG index) {
    ULONG message[]={0,1,index,index};
    NTSTATUS status=Send(g,30,message,RTL_NUMBER_OF(message));
    if(NT_SUCCESS(status))g->PerfIndex=index;
    return status;
}

static ULONGLONG BusyCounter(GPU *g) {
    ULONG high,low;
    do { high=Gr(g,0x1fca1);low=Gr(g,0x1fca0); } while(high!=Gr(g,0x1fca1));
    return ((ULONGLONG)high<<32)|low;
}

#define GPU_DVFS_SAMPLE_100NS 50000ULL
static NTSTATUS Configure(GPU *g) {
    PHYSICAL_ADDRESS fuseAddress;fuseAddress.QuadPart=0x221c8000;
    PUCHAR fuse=MmMapIoSpaceEx(fuseAddress,4096,PAGE_READONLY|PAGE_NOCACHE);
    if(!fuse)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG mask=GpuSpeedMask(GpuRead(fuse,0x138)&511);MmUnmapIoSpace(fuse,4096);
    ULONG cx=0,cx650=0,addr=0,aux=0,n=0;
    NTSTATUS status=GpuArc(g,"cx.lvl","mx.lvl",64,&cx);
    BOOLEAN hasCx650=NT_SUCCESS(status) && NT_SUCCESS(GpuArc(g,"cx.lvl","mx.lvl",128,&cx650));
    if(NT_SUCCESS(status))status=GpuDb(g,"mx.lvl",&addr,&aux,&n);
    if(!NT_SUCCESS(status))return status;
    ULONG perf[5+3*GPU_PERF_LEVELS+8]={0,0,1,0,3,0,0xFFFFFFFF,0},acd[37]={0,1,0,1,0};g->PerfCount=1;
    for(ULONG i=0;i<RTL_NUMBER_OF(GpuOpps);i++)if(GpuOpps[i].Mask&mask) {
        const GPU_OPP *opp=GpuOpps+i;ULONG gx=0,mxindex=MAXULONG;
        status=GpuArc(g,"gfx.lvl","gmxc.lvl",opp->Level,&gx);
        if(!NT_SUCCESS(status)){if(opp->Khz>1100000)continue;return status;}
        for(ULONG j=0;j<n/2;j++) {
            USHORT v=(USHORT)(GpuRead(g->Db,(aux+j*2)&~3u)>>(((aux+j*2)&3)*8));
            if(v>=opp->Level){mxindex=j;break;}
        }
        if(mxindex==MAXULONG || g->PerfCount>=GPU_PERF_LEVELS){if(opp->Khz>1100000)continue;return STATUS_NOT_SUPPORTED;}
        ULONG index=g->PerfCount++,at=5+index*3;
        perf[at]=gx;perf[at+1]=0xFFFC000|(mxindex<<8)|255;perf[at+2]=opp->Khz;
        g->PerfKhz[index]=opp->Khz;g->PerfBw[index]=opp->Bandwidth;
        if(opp->Acd){acd[2]|=1u<<index;acd[5+acd[4]++]=opp->Acd;}
    }
    g->MaxKhz=g->FixedKhz=0;
    g->ThermalLimit=g->PerfCount-1;
    perf[3]=g->PerfCount;ULONG at=5+g->PerfCount*3;
    const ULONG cxLevels[]={3,2,0,0,cx,500000,cx650,650000};
    RtlCopyMemory(perf+at,cxLevels,sizeof(cxLevels));
    if(hasCx650)status=Send(g,15,perf,at+RTL_NUMBER_OF(cxLevels));
    if(!hasCx650 || !NT_SUCCESS(status)) {
        perf[at]=2;
        status=Send(g,15,perf,at+6);
    }
    if(!NT_SUCCESS(status))return status;
    ULONG bw[160];status=Bandwidth(g,bw);if(!NT_SUCCESS(status))return status;
    status=Send(g,3,bw,RTL_NUMBER_OF(bw));if(!NT_SUCCESS(status))return status;
    if(acd[2]) {
        status=AcdPower();if(!NT_SUCCESS(status))return status;
        ULONG feature[]={0,12,1,0};status=Send(g,11,feature,RTL_NUMBER_OF(feature));if(!NT_SUCCESS(status))return status;
        status=Send(g,7,acd,RTL_NUMBER_OF(acd));if(!NT_SUCCESS(status))return status;
    }
    ULONG ifpc[]={0,9,1,0x1680};
    g->Ifpc=NT_SUCCESS(Send(g,11,ifpc,RTL_NUMBER_OF(ifpc)));
    ULONG start[]={0,0};status=Send(g,14,start,2);
    if(NT_SUCCESS(status))status=Send(g,10,start,1);
    if(NT_SUCCESS(status))status=SetFrequency(g,1);
    if(NT_SUCCESS(status)) {
        Gw(g,REG_A6XX_GPU_GMU_AO_GPU_CX_BUSY_MASK,0xff000000u);
        Gw(g,0x1fc40,(Gr(g,0x1fc40)&~255u)|32);Gw(g,0x1fc10,1);
    }
    return status;
}
LONG GpuTemperature(GPU *g) {
    return TsensScan(g->Thermal,15,8,NULL,NULL);
}
BOOLEAN HbmThermalReady(GPU *g) {
    TSENS_PEAKS t=TsensQuery(g->Tsens,NULL);
    return t.Cpu[0]!=MINLONG&&t.Cpu[1]!=MINLONG&&t.Gpu!=MINLONG&&max(max(t.Cpu[0],t.Cpu[1]),t.Gpu)<=900;
}
static VOID UpdateThermal(GPU *g,ULONGLONG now,ULONG maximum) {
    g->ThermalLast=now;
    LONG temperature=GpuTemperature(g);
    ULONG limit=g->ThermalLimit?min(g->ThermalLimit,maximum):maximum;
    if(temperature==MINLONG){g->ThermalLimit=limit;return;}
    g->TemperatureAverage=DvfsTemperatureAverage(g->TemperatureAverage,temperature);
    LONG filtered=g->TemperatureAverage/8;
    ULONG floor=GpuChooseLevel(g->PerfKhz,maximum,342000);
    if(temperature>=1110 || filtered>=1100) {
        if(!g->ThermalStep || now-g->ThermalStep>=12000000ULL) {
            if(limit>floor)--limit;
            g->ThermalStep=now;
        }
    } else if(filtered<=1090 && limit<maximum) {
        if(!g->ThermalStep || now-g->ThermalStep>=9000000ULL) {
            ++limit;
            g->ThermalStep=now;
        }
    }
    g->ThermalLimit=limit;
}

static ULONGLONG GovernLocked(GPU *g) {
    if(!g->Online || !g->PerfCount || g->Fault)return 0;
    ULONGLONG now=GpuNow(),due=0;
    ULONG maximum=g->PerfCount-1;
    if(g->MaxKhz)while(maximum>1 && g->PerfKhz[maximum]>g->MaxKhz)--maximum;
    KIRQL old;
    KeAcquireSpinLock(&g->RingLock,&old);
    ULONGLONG completed=GpuCompleted(g);
    BOOLEAN pending=g->Submitted>completed;
    BOOLEAN active=g->GovernorActive;
    const ULONG irq=1u<<(332%32);
    if(!active || !g->Gicd || !(GpuRead(g->Gicd,0x228)&irq))g->IrqPendingSince=0;
    else if(!g->IrqPendingSince)g->IrqPendingSince=now;
    else if(!pending && now-g->IrqPendingSince>=100000 &&
            !(Gr(g,REG_A6XX_GMU_RBBM_INT_UNMASKED_STATUS)&A8XX_RBBM_INT_0_MASK) &&
            (GpuRead(g->Gicd,0x128)&irq) && !(GpuRead(g->Gicd,0x328)&irq)) {
        GpuWrite(g->Gicd,0x2A8,irq);
        g->IrqPendingSince=0;
    }
    BOOLEAN releaseOob=active && !pending && g->IdleDue && now>=g->IdleDue;
    if(releaseOob)WriteRelease8(&g->GxAwake,FALSE);
    KeReleaseSpinLock(&g->RingLock,old);
    if(releaseOob) {
        if(g->Ifpc && g->Synchronize)g->Synchronize(g->Host);
        KeAcquireSpinLock(&g->RingLock,&old);
        completed=GpuCompleted(g);
        pending=g->Submitted>completed;
        if(g->GovernorActive && !pending && g->IdleDue && now>=g->IdleDue) {
            if(g->Ifpc)Gw(g,REG_A6XX_GMU_HOST2GMU_INTR_SET,1u<<31);
            g->GovernorActive=FALSE;
            active=FALSE;
        } else if(g->GovernorActive) {
            WriteRelease8(&g->GxAwake,TRUE);
        }
        KeReleaseSpinLock(&g->RingLock,old);
    }
    BOOLEAN progress=completed!=g->LastCompleted;
    if(pending) {
        if(progress || !g->WatchdogDue) {
            g->WatchdogDue=now+50000000ULL;
        } else if(now>=g->WatchdogDue) {
            GpuSetFault(g,(ULONG)STATUS_IO_TIMEOUT);
            GpuNotifyWaiters(g);
            return 0;
        }
    } else g->WatchdogDue=0;
    BOOLEAN start=active && !g->PerfLast;
    g->LastCompleted=completed;
    BOOLEAN verify=!g->ThermalIrq||g->ThermalLimit<maximum||g->TemperatureAverage>=1090*8;
    if(InterlockedExchange(&g->ThermalDirty,0)||!g->ThermalLast||start||(active&&verify&&now-g->ThermalLast>=1000000ULL))
        UpdateThermal(g,now,maximum);
    maximum=g->ThermalLimit;
    ULONG floor=GpuChooseLevel(g->PerfKhz,maximum,342000);
    ULONG target=min(g->PerfIndex,maximum);
    if(!active) {
        g->PerfLast=g->BusyLast=g->IdleDue=0;
        target=floor;
    } else {
        if(start) {
            g->PerfLast=now;
            g->BusyLast=BusyCounter(g);
            target=max(target,GpuChooseLevel(g->PerfKhz,maximum,525000));
        }
        if(pending)g->IdleDue=0;
        else if(!g->IdleDue || progress)g->IdleDue=now+900000;

        ULONGLONG elapsed=now-g->PerfLast;
        if(elapsed>=GPU_DVFS_SAMPLE_100NS) {
            ULONGLONG busy=BusyCounter(g);
            ULONGLONG delta=busy-g->BusyLast,ticks=elapsed*192/100;
            ULONG load=delta>=ticks?100:(ULONG)(delta*100/ticks);
            g->PerfLast=now;
            g->BusyLast=busy;
            target=(!pending && load<=DVFS_IDLE_PERCENT)?floor:
                max(floor,GpuBusyLevel(g->PerfKhz,target,load,maximum));
        }
        due=g->PerfLast+GPU_DVFS_SAMPLE_100NS;
        if(g->IdleDue && g->IdleDue<due)due=g->IdleDue;
    }
    if(ReadAcquire(&g->StablePower))target=GpuChooseLevel(g->PerfKhz,maximum,832000);
    else if(g->FixedKhz)target=GpuChooseLevel(g->PerfKhz,maximum,g->FixedKhz);
    if(target!=g->PerfIndex) {
        NTSTATUS status=SetFrequency(g,target);
        if(status==STATUS_IO_TIMEOUT && !g->Fault && g->HfiTxConsumed)
            status=SetFrequency(g,target);
        if(!NT_SUCCESS(status)){GpuSetFault(g,(ULONG)status);GpuNotifyWaiters(g);return 0;}
    }
    if(active && !pending && g->IdleDue && target==floor && !progress) {
        KeAcquireSpinLock(&g->RingLock,&old);
        if(g->Submitted==completed && g->GovernorActive) {
            g->GovernorParked=TRUE;
            due=g->IdleDue;
        }
        KeReleaseSpinLock(&g->RingLock,old);
    }
    return due;
}

ULONGLONG GpuGovern(GPU *g) {
    KeWaitForSingleObject(&g->PowerLock,Executive,KernelMode,FALSE,NULL);
    ULONGLONG due=GovernLocked(g);
    KeReleaseMutex(&g->PowerLock,FALSE);
    return due;
}
NTSTATUS GpuGmuStart(GPU *g) {

    if(GpuRead(g->Registers,0x50010)&(1u<<16)) {
        Gw(g,REG_A6XX_GMU_RSCC_CONTROL_REQ,2);
        NTSTATUS status=GpuPoll(g->Registers,REG_A6XX_GMU_RSCC_CONTROL_ACK*4,2,2,10000);
        if(NT_SUCCESS(status))status=GpuPoll(g->Registers,0x50404,MAXULONG,0,10000);
        Gw(g,REG_A6XX_GMU_RSCC_CONTROL_REQ,0);
        if(!NT_SUCCESS(status))return status;
    }
    Gw(g,REG_A6XX_GMU_AHB_FENCE_STATUS_CLR,7);Gw(g,REG_A6XX_GMU_AO_AHB_FENCE_CTRL,0);
    NTSTATUS status=Allocate(g,&g->Cache,0xFFC000,0x4000);

    if(NT_SUCCESS(status))status=Allocate(g,&g->Dummy,0x4000,0x60000000);
    if(NT_SUCCESS(status))status=Allocate(g,&g->Debug,0x7000,0x60400000);
    if(NT_SUCCESS(status))status=Allocate(g,&g->Log,0x4000,0x60004000);
    if(NT_SUCCESS(status))status=Allocate(g,&g->Hfi,0x4000,0x60008000);
    if(!NT_SUCCESS(status))return status;
    Queues(g);status=Load(g);if(!NT_SUCCESS(status))return status;
    ULONG bw[160];status=Bandwidth(g,bw);if(!NT_SUCCESS(status))return status;
    status=GpuRscWrite(g,bw[6],bw[18]);
    for(ULONG i=0;i<3 && NT_SUCCESS(status);i++)status=GpuRscWrite(g,bw[24+i],bw[40+i]);
    if(!NT_SUCCESS(status))return status;
    Gw(g,REG_A8XX_GPU_GMU_CX_GMU_CX_FALNEXT_INTF,1);
    Gw(g,REG_A8XX_GPU_GMU_CX_GMU_CX_FAL_INTF,1);
    Gw(g,REG_A6XX_GMU_CM3_SYSRESET,1);Gw(g,REG_A6XX_GMU_CM3_FW_INIT_RESULT,0);
    Gw(g,REG_A6XX_GMU_CM3_BOOT_CONFIG,2);
    Gw(g,REG_A6XX_GMU_HFI_QTBL_ADDR,(ULONG)g->Hfi.Address);Gw(g,REG_A6XX_GMU_HFI_QTBL_INFO,1);
    Gw(g,REG_A6XX_GMU_AHB_FENCE_RANGE_0,0x80C808C0);Gw(g,REG_A6XX_GMU_CM3_CFG,0x4052);
    Gw(g,REG_A8XX_GMU_GENERAL_10,0x8000100);
    Gw(g,REG_A8XX_GMU_GENERAL_8,(ULONG)g->Log.Address|3);Gw(g,REG_A8XX_GMU_GENERAL_9,0);
    for(ULONG i=0;i<4;i++)Gw(g,REG_A6XX_GBIF_QSB_SIDE0+i,0x71E20);
    Gw(g,REG_A8XX_GBIF_CX_CONFIG,0x20023000);Gw(g,REG_A6XX_GMU_MRC_GBIF_QOS_CTRL,0x33);
    Gw(g,REG_A6XX_GMU_SYS_BUS_CONFIG,1);Gw(g,REG_A6XX_GMU_ICACHE_CONFIG,1);Gw(g,REG_A6XX_GMU_DCACHE_CONFIG,1);
    Gw(g,REG_A6XX_GMU_CM3_SYSRESET,0);
    g->GmuResetReleased=TRUE;
    ULONGLONG end=KeQueryInterruptTime()+1000000;
    do {
        if(g->Fault)return (NTSTATUS)g->Fault;
        if((Gr(g,REG_A6XX_GMU_CM3_FW_INIT_RESULT)&0x1FF)==0x100)break;
        LARGE_INTEGER delay;delay.QuadPart=-1000;KeDelayExecutionThread(KernelMode,FALSE,&delay);
    } while(KeQueryInterruptTime()<end);
    status=(Gr(g,REG_A6XX_GMU_CM3_FW_INIT_RESULT)&0x1FF)==0x100?STATUS_SUCCESS:STATUS_IO_TIMEOUT;
    if(!NT_SUCCESS(status))return status;
    g->Stage=4;
    Gw(g,REG_A6XX_GMU_GMU2HOST_INTR_CLR,0xFFFFFFFF);Gw(g,REG_A6XX_GMU_GMU2HOST_INTR_MASK,0xFFFFFFFC);
    Gw(g,REG_A6XX_GMU_AO_HOST_INTERRUPT_CLR,0xFFFFFFFF);
    Gw(g,REG_A6XX_GMU_AO_HOST_INTERRUPT_MASK,~GMU_AO_IRQ_MASK);
    Gw(g,REG_A6XX_GMU_HFI_CTRL_INIT,1);
    status=GpuPoll(g->Registers,REG_A6XX_GMU_HFI_CTRL_STATUS*4,1,1,100000);
    if(NT_SUCCESS(status)){status=Configure(g);}
    if(NT_SUCCESS(status))g->Stage=5;
    return status;
}
VOID GpuGmuStop(GPU *g) {
    if(g->Stage>=4) {
        Gw(g,REG_A8XX_GMU_GMU_PWR_COL_KEEPALIVE,0);
        ULONG slumber[]={0,0,0};Send(g,33,slumber,3);
        Gw(g,REG_A6XX_GMU_AHB_FENCE_STATUS_CLR,7);Gw(g,REG_A6XX_GMU_AO_AHB_FENCE_CTRL,0);
    }
    if(g->GmuResetReleased)Gw(g,REG_A6XX_GMU_CM3_SYSRESET,1);
    if(g->Stage>=4) {
        Gw(g,REG_A6XX_GMU_GMU2HOST_INTR_MASK,0xFFFFFFFF);
        Gw(g,REG_A6XX_GMU_AO_HOST_INTERRUPT_MASK,0xFFFFFFFF);
        Gw(g,REG_A6XX_GMU_CM3_SYSRESET,1);
        Gw(g,REG_A6XX_GMU_RSCC_CONTROL_REQ,1);
        GpuPoll(g->Registers,0x50010,1u<<16,1u<<16,10000);
        Gw(g,REG_A6XX_GMU_RSCC_CONTROL_REQ,0);
    }
    g->GmuResetReleased=FALSE;
}
