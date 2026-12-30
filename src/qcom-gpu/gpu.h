#pragma once
#include <ntifs.h>
#include "uapi.h"
#include "../qcom-dvfs.h"
#include "multimedia-power.h"

#define GPU_TAG '083G'
#define GPU_WINDOW 0xE0000
#define GPU_BUFFER_LIMIT GPU_MAX_SHARED_SIZE
#define GPU_MAX_COMMANDS 256
#define GPU_MAX_DIRECT_WAITERS 256
#define GPU_PERF_LEVELS 16
#define GPU_RING_WORDS 8192u
#define GPU_RING_FENCES 256u
typedef struct GPU_BO GPU_BO;
struct GPU_BO { PMDL Mdl; PUCHAR Cpu; ULONGLONG Physical,Address; ULONG Size; BOOLEAN Contiguous,Cached,Pinned,NoLlc; };
typedef struct { GPU_BO Tables; ULONG Used,Bank; ULONGLONG RootGeneration; } GPU_VM;
typedef struct { GPU_BO *Buffer; ULONG Offset,Words; } GPU_COMMAND;
typedef struct { ULONGLONG Address; ULONG Words; } GPU_IB;
typedef VOID (*GPU_SYNCHRONIZE)(PVOID context);
enum { GPU_WAKE_HFI=1 };
typedef struct {
    PUCHAR Registers,Gcc,Rsc,Db,Thermal,LlcBcast,LlcBcastAnd,Gicd;
    GPU_VM Vm[2];
    GPU_BO Cache,Dummy,Debug,Log,Hfi,Sqe,Aqe,Ring,Memory,Prr,StatusBuffer;
    KEVENT HfiReply;
    KSPIN_LOCK WaitLock;
    LIST_ENTRY FenceWaits;
    LIST_ENTRY DirectWaits;
    volatile LONG *volatile DirectFlags[GPU_MAX_DIRECT_WAITERS];
    volatile LONG DirectFlagLimit;
    PKEVENT volatile GovernorWake;
    volatile LONG DpcSignals;
    volatile LONG Waiters;
    BOOLEAN GovernorActive;
    volatile CHAR GxAwake;
    GPU_SYNCHRONIZE Synchronize;
    PVOID Host;
    ULONG Stage,Fault,Sequence,WriteIndex,ReadIndex,ClockMask,Gdscr,LlcMask;
    ULONG FenceIndices[GPU_RING_FENCES];
    ULONGLONG Submitted;
    KSPIN_LOCK RingLock;
    KMUTEX MappingLock,PowerLock;
    BOOLEAN Online,Powered,GmuResetReleased,Llc,Ifpc;
    ULONG CbBase;
    volatile LONG StablePower,SuspendCount;
    ULONG PerfCount,PerfIndex,FixedKhz,MaxKhz;
    ULONG PerfKhz[GPU_PERF_LEVELS],PerfBw[GPU_PERF_LEVELS];
    ULONGLONG PerfLast,BusyLast,IdleDue,LastCompleted;
    ULONGLONG WatchdogDue,IrqPendingSince;
    PCALLBACK_OBJECT Tsens,ThermalEvents;
    PVOID TsensRegistration,ThermalRegistration;
    volatile LONG ThermalIrq,ThermalDirty;
    ULONGLONG ThermalLast,ThermalStep;
    LONG TemperatureAverage;
    ULONG ThermalLimit;
    BOOLEAN LastContextValid;
    ULONGLONG LastContextCookie;
    ULONGLONG LastRoot;
    GPU_MULTIMEDIA_RAIL MultimediaRails[2];
    BOOLEAN GovernorParked,HfiTxConsumed;
} GPU;
static __forceinline VOID GpuSetFault(GPU *g,ULONG fault) {
    g->Fault=fault;
    if(g->StatusBuffer.Cpu)InterlockedExchange((volatile LONG *)&((GPU_STATUS *)g->StatusBuffer.Cpu)->Fault,(LONG)fault);
}
NTSTATUS GpuBind(GPU *gpu,PHYSICAL_ADDRESS registers,ULONG length);
VOID GpuDetachThermal(GPU *gpu);
VOID GpuUnbind(GPU *gpu);
BOOLEAN GpuInterrupt(GPU *gpu,ULONG index);
VOID GpuDpc(GPU *gpu);
typedef struct { LIST_ENTRY Entry; PKEVENT Event; volatile LONG *Flag; ULONG Slot; } GPU_DIRECT_WAIT;
VOID GpuNotifyWaiters(GPU *gpu);
NTSTATUS GpuRegisterDirectWait(GPU *gpu,GPU_DIRECT_WAIT *wait);
VOID GpuUnregisterDirectWait(GPU *gpu,GPU_DIRECT_WAIT *wait);
BOOLEAN GpuDirectWaiterArmed(const GPU *gpu);
static __forceinline VOID GpuWakeGovernor(GPU *g) {
    PKEVENT event=g->GovernorWake;
    if(event)KeSetEvent(event,IO_NO_INCREMENT,FALSE);
}
NTSTATUS GpuTimestamp(GPU *gpu,PULONGLONG counter);
ULONG GpuRead(PUCHAR base,ULONG offset);
VOID GpuWrite(PUCHAR base,ULONG offset,ULONG value);
NTSTATUS GpuPoll(PUCHAR base,ULONG offset,ULONG mask,ULONG value,ULONG timeout);
NTSTATUS GpuAllocate(GPU_BO *bo,ULONG size);
NTSTATUS GpuAllocateCached(GPU_BO *bo,ULONG size);
NTSTATUS GpuAllocateContiguous(GPU_BO *bo,ULONG size,MEMORY_CACHING_TYPE cache,ULONGLONG maximum,ULONG boundary);
NTSTATUS GpuAllocateClient(GPU_BO *bo,ULONG size,BOOLEAN cached);
NTSTATUS GpuPin(GPU_BO *bo,PVOID address,ULONG size);
ULONG GpuHugePhase(const GPU_BO *bo);
VOID GpuFree(GPU_BO *bo);
NTSTATUS GpuMap(GPU *gpu,ULONG vm,GPU_BO *bo,ULONGLONG address);
VOID GpuUnmap(GPU *gpu,ULONG vm,GPU_BO *bo);
VOID GpuUnmapBatch(GPU *gpu,ULONG vm,GPU_BO *const *buffers,ULONG count);
typedef struct { ULONGLONG Address,Size,Offset; GPU_BO *Buffer; BOOLEAN Zero; } GPU_MAP_RANGE;
NTSTATUS GpuMapRange(GPU *gpu,ULONG vm,ULONGLONG address,ULONGLONG size,GPU_BO *bo,ULONGLONG offset,BOOLEAN zero,BOOLEAN flush);
NTSTATUS GpuMapRanges(GPU *gpu,ULONG vm,const GPU_MAP_RANGE *ranges,ULONG count,BOOLEAN flush);
NTSTATUS GpuFlushMappings(GPU *gpu,ULONG vm);
NTSTATUS GpuFlushRange(GPU *gpu,ULONG vm,ULONGLONG address,ULONGLONG size);
NTSTATUS GpuMmuStart(GPU *gpu);
VOID GpuMmuStop(GPU *gpu);
NTSTATUS GpuPower(GPU *gpu,BOOLEAN enable);
BOOLEAN GpuLlc(GPU *gpu,BOOLEAN enable);
NTSTATUS GpuDb(GPU *gpu,PCSTR name,PULONG address,PULONG auxiliary,PULONG length);
NTSTATUS GpuArc(GPU *gpu,PCSTR primary,PCSTR secondary,ULONG level,PULONG vote);
NTSTATUS GpuRscWrite(GPU *gpu,ULONG address,ULONG value);
NTSTATUS GpuMultimediaPower(GPU *gpu,ULONG owner,BOOLEAN enable);
NTSTATUS GpuFirmware(HANDLE directory,PCWSTR name,ULONG maximum,PUCHAR *data,PULONG size);
NTSTATUS GpuStart(GPU *gpu);
VOID GpuStop(GPU *gpu);
NTSTATUS GpuSubmit(GPU *gpu,GPU_BO *bo,ULONG offset,ULONG words);
NTSTATUS GpuSubmitBatch(GPU *gpu,const GPU_COMMAND *entries,ULONG count);
NTSTATUS GpuSubmitRootBatch(GPU *gpu,const GPU_IB *entries,ULONG count,ULONGLONG root,ULONGLONG cookie,PULONGLONG fence);
NTSTATUS GpuSubmitPreparedBatch(GPU *gpu,const GPU_IB *entries,ULONG count,ULONGLONG root,ULONGLONG cookie,PULONGLONG fence);
NTSTATUS GpuWait(GPU *gpu,ULONGLONG fence,ULONGLONG timeout);
static __forceinline ULONG GpuCompleted(const GPU *g) {
    PUCHAR memory=g->Memory.Cpu;
    if(!memory)return 0;
    ULONG br=(ULONG)ReadAcquire((volatile LONG *)memory);
    ULONG bv=(ULONG)ReadAcquire((volatile LONG *)(memory+8));
    return min(br,bv);
}
static __forceinline ULONGLONG GpuNow(VOID) {
    ULONGLONG counter;
    return KeQueryInterruptTimePrecise(&counter);
}
VOID GpuSmc(ULONGLONG *registers);
NTSTATUS GpuGmuStart(GPU *gpu);
VOID GpuGmuStop(GPU *gpu);
ULONGLONG GpuGovern(GPU *gpu);
LONG GpuTemperature(GPU *gpu);
BOOLEAN HbmThermalReady(GPU *gpu);
static __forceinline ULONG Gr(GPU *g,ULONG word) { return GpuRead(g->Registers,word*4); }
static __forceinline VOID Gw(GPU *g,ULONG word,ULONG value) { GpuWrite(g->Registers,word*4,value); }
static __forceinline VOID Gw64(GPU *g,ULONG word,ULONGLONG value) { Gw(g,word,(ULONG)value);Gw(g,word+1,(ULONG)(value>>32)); }
