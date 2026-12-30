#include "gpu.h"
#include "regs.h"
#include "../platform/tsens.h"

ULONG GpuRead(PUCHAR base,ULONG offset) {
    return READ_REGISTER_ULONG((PULONG)(base+offset));
}
VOID GpuWrite(PUCHAR base,ULONG offset,ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(base+offset),value);
}
NTSTATUS GpuPoll(PUCHAR base,ULONG offset,ULONG mask,ULONG value,ULONG timeout) {
    for(ULONG spin=0;spin<8;spin++) {
        if((GpuRead(base,offset)&mask)==value)return STATUS_SUCCESS;
        YieldProcessor();
    }
    ULONGLONG end=GpuNow()+(ULONGLONG)timeout*10;
    do {
        if((GpuRead(base,offset)&mask)==value)return STATUS_SUCCESS;
        KeStallExecutionProcessor(10);
    } while(GpuNow()<end);
    return STATUS_IO_TIMEOUT;
}
static VOID GpuSamples(PVOID context,PVOID result,PVOID data) {
    GPU *g=context;
    ((TSENS_PEAKS*)result)->Gpu=TsensScan(g->Thermal,15,8,data?(LONG*)data+22:NULL,NULL);
}

static VOID GpuThermalEvent(PVOID context,PVOID event,PVOID data) {
    UNREFERENCED_PARAMETER(data);
    GPU *g=context;
    ULONG kind=(ULONG)(ULONG_PTR)event;
    if(kind!=GpuChanged&&kind!=GpuOffline)return;
    InterlockedExchange(&g->ThermalIrq,kind==GpuChanged);
    InterlockedExchange(&g->ThermalDirty,1);
    GpuWakeGovernor(g);
}

static VOID ReleaseCallback(PCALLBACK_OBJECT *channel,PVOID *registration) {
    PVOID handle=InterlockedExchangePointer(registration,NULL);
    if(handle)ExUnregisterCallback(handle);
    if(*channel){ObDereferenceObject(*channel);*channel=NULL;}
}
VOID GpuDetachThermal(GPU *g) {
    ReleaseCallback(&g->ThermalEvents,&g->ThermalRegistration);
    ReleaseCallback(&g->Tsens,&g->TsensRegistration);
    g->ThermalIrq=0;
}
VOID GpuUnbind(GPU *g) {
    GpuFree(&g->StatusBuffer);
    for(ULONG i=0;i<RTL_NUMBER_OF(g->Vm);i++){GpuFree(&g->Vm[i].Tables);g->Vm[i].Used=0;}
    if(g->Gicd)MmUnmapIoSpace(g->Gicd,PAGE_SIZE);
    if(g->Registers)MmUnmapIoSpace(g->Registers,GPU_WINDOW);
    if(g->Gcc)MmUnmapIoSpace(g->Gcc,0x72000);
    if(g->Rsc)MmUnmapIoSpace(g->Rsc,0x10000);
    if(g->Db)MmUnmapIoSpace(g->Db,0x20000);
    if(g->Thermal)MmUnmapIoSpace(g->Thermal,4096);
    if(g->LlcBcast)MmUnmapIoSpace(g->LlcBcast,0x10000);
    if(g->LlcBcastAnd)MmUnmapIoSpace(g->LlcBcastAnd,0x10000);
    g->Gicd=g->Registers=g->Gcc=g->Rsc=g->Db=g->Thermal=g->LlcBcast=g->LlcBcastAnd=NULL;
}
NTSTATUS GpuBind(GPU *g,PHYSICAL_ADDRESS registers,ULONG length) {
    if(!g->Synchronize || g->Registers || g->Gcc || g->Rsc || g->Db || g->Thermal)return STATUS_INVALID_DEVICE_STATE;
    if(registers.QuadPart!=0x03D00000 || length!=GPU_WINDOW)return STATUS_DEVICE_CONFIGURATION_ERROR;
    PHYSICAL_ADDRESS p;
    g->Registers=MmMapIoSpaceEx(registers,length,PAGE_READWRITE|PAGE_NOCACHE);
    p.QuadPart=0x100000;g->Gcc=MmMapIoSpaceEx(p,0x72000,PAGE_READWRITE|PAGE_NOCACHE);
    p.QuadPart=0x16520000;g->Rsc=MmMapIoSpaceEx(p,0x10000,PAGE_READWRITE|PAGE_NOCACHE);
    p.QuadPart=0x81C60000;g->Db=MmMapIoSpaceEx(p,0x20000,PAGE_READONLY|PAGE_NOCACHE);
    p.QuadPart=0x0C22A000;g->Thermal=MmMapIoSpaceEx(p,4096,PAGE_READONLY|PAGE_NOCACHE);
    if(!g->Registers || !g->Gcc || !g->Rsc || !g->Db || !g->Thermal){GpuUnbind(g);return STATUS_INSUFFICIENT_RESOURCES;}
    p.QuadPart=0x16000000;g->Gicd=MmMapIoSpaceEx(p,PAGE_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
    p.QuadPart=0x26800000;g->LlcBcast=MmMapIoSpaceEx(p,0x10000,PAGE_READWRITE|PAGE_NOCACHE);
    p.QuadPart=0x26C00000;g->LlcBcastAnd=MmMapIoSpaceEx(p,0x10000,PAGE_READONLY|PAGE_NOCACHE);
    NTSTATUS status=GpuAllocateCached(&g->StatusBuffer,PAGE_SIZE);
    if(!NT_SUCCESS(status)){GpuUnbind(g);return status;}
    if(NT_SUCCESS(TsensChannel(&g->Tsens)))
        g->TsensRegistration=ExRegisterCallback(g->Tsens,GpuSamples,g);
    if(NT_SUCCESS(TsensEvents(&g->ThermalEvents))) {
        g->ThermalRegistration=ExRegisterCallback(g->ThermalEvents,GpuThermalEvent,g);
        TsensSignal(g->ThermalEvents,GpuReady);
    }
    g->Stage=1;return STATUS_SUCCESS;
}
BOOLEAN GpuInterrupt(GPU *g,ULONG index) {
    if(!g->Powered)return FALSE;
    ULONG value=0;
    if(index>=4+RTL_NUMBER_OF(g->Vm))return FALSE;
    if(index==0) {
        if(g->Stage<6)return FALSE;
        if(g->Ifpc && !ReadAcquire8(&g->GxAwake)) {
            if((Gr(g,REG_A6XX_GMU_AO_AHB_FENCE_CTRL) || (Gr(g,REG_A8XX_GMU_PWR_CLK_STATUS)&3)) &&
               !(Gr(g,REG_A6XX_GMU_RBBM_INT_UNMASKED_STATUS)&A8XX_RBBM_INT_0_MASK))return FALSE;
            Gw(g,REG_A8XX_GMU_GMU_PWR_COL_KEEPALIVE,1);
            BOOLEAN clear=FALSE;
            for(ULONG i=0;i<100;i++) {
                if(!Gr(g,REG_A6XX_GMU_AO_AHB_FENCE_CTRL)){clear=TRUE;break;}
                KeStallExecutionProcessor(1);
            }
            if(clear && !(Gr(g,REG_A8XX_GMU_PWR_CLK_STATUS)&3)) {
                value=Gr(g,REG_A8XX_RBBM_INT_0_STATUS);
                if(value)Gw(g,REG_A8XX_RBBM_INT_CLEAR_CMD,value);
            }
            Gw(g,REG_A8XX_GMU_GMU_PWR_COL_KEEPALIVE,0);
        } else {
            value=Gr(g,REG_A8XX_RBBM_INT_0_STATUS);
            if(value)Gw(g,REG_A8XX_RBBM_INT_CLEAR_CMD,value);
        }
        if(value && g->StatusBuffer.Cpu && g->Memory.Cpu)
            InterlockedExchange64((volatile LONG64 *)&((GPU_STATUS *)g->StatusBuffer.Cpu)->Completed,(LONG64)GpuCompleted(g));
    } else if(index==1) {
        if(g->Stage<4)return FALSE;
        value=Gr(g,REG_A6XX_GMU_GMU2HOST_INTR_INFO)&3;
        if(value) {
            Gw(g,REG_A6XX_GMU_GMU2HOST_INTR_CLR,value);
            if(value&GMU_HFI_MSGQ)InterlockedOr(&g->DpcSignals,GPU_WAKE_HFI);
        }
    } else if(index==2) {
        if(g->Stage<4)return FALSE;
        value=Gr(g,REG_A6XX_GMU_AO_HOST_INTERRUPT_STATUS)&GMU_AO_INTERRUPT_STATUS_BITS;
        if(value) {
            Gw(g,REG_A6XX_GMU_AO_HOST_INTERRUPT_CLR,value);
            if(value&(1u<<3))Gw(g,REG_A6XX_GMU_AHB_FENCE_STATUS_CLR,7);
            if(value&GMU_AO_FAULT_BITS)GpuSetFault(g,(ULONG)STATUS_DEVICE_HARDWARE_ERROR);
        }
    } else {
        if(g->Stage<3)return FALSE;
        if(index>3 && !g->Vm[index-4].Tables.Mdl)return FALSE;
        PUCHAR m=g->Registers+0xA0000;
        ULONG offset=index==3?0x48:g->CbBase+0x58+(index-4)*4096;
        value=GpuRead(m,offset);
        if(index>3 && !(value&0xC00001FEu))return FALSE;
        if(value){
            if(index>3) {
                GpuWrite(m,offset-0x58,GpuRead(m,offset-0x58)&~0x40u);

            } else GpuWrite(m,0,GpuRead(m,0)&~0x24u);
            GpuWrite(m,offset,value);GpuSetFault(g,(ULONG)STATUS_DEVICE_HARDWARE_ERROR);
            if(index>3 && (value&0x40000000))GpuWrite(m,offset-0x50,1);
        }
    }
    if(!value)return FALSE;
    return TRUE;
}
VOID GpuDpc(GPU *g) {
    LONG signals=InterlockedExchange(&g->DpcSignals,0);
    GpuNotifyWaiters(g);
    if((signals&GPU_WAKE_HFI) || g->Fault)KeSetEvent(&g->HfiReply,IO_NO_INCREMENT,FALSE);
}
NTSTATUS GpuTimestamp(GPU *g,PULONGLONG counter) {
    if(!g->Online || !g->Powered)return STATUS_DEVICE_NOT_READY;
    for(ULONG i=0;i<8;i++) {
        ULONG high=Gr(g,REG_A8XX_GMU_ALWAYS_ON_COUNTER_H);
        ULONG low=Gr(g,REG_A8XX_GMU_ALWAYS_ON_COUNTER_L);
        if(high==Gr(g,REG_A8XX_GMU_ALWAYS_ON_COUNTER_H)) {
            *counter=((ULONGLONG)high<<32)|low;return STATUS_SUCCESS;
        }
    }
    return STATUS_RETRY;
}
