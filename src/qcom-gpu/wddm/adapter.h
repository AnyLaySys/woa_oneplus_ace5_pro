#pragma once
#define DXGKDDI_INTERFACE_VERSION 0x11007
#include "../gpu.h"
#include <dispmprt.h>
#include <ntstrsafe.h>
#include "abi.h"
#include "memory-layout.h"
#include "fence-order.h"
#include "display-color.h"
#define A830_SEGMENT_ADDRESS 0x70000000ULL
#define A830_COMMAND_ADDRESS (A830_SEGMENT_ADDRESS-A830_COMMAND_BYTES)
C_ASSERT(A830_COMMAND_ADDRESS>=0x40000000ULL);
C_ASSERT(A830_SEGMENT_ADDRESS+A830_SEGMENT_BYTES<=GPU_CLIENT_VA_BASE);
#define A830_QUEUE_DEPTH 32
#define A830_NODE_COUNT 2
#define A830_PRESENT_RECTS 32
static __inline USHORT A830BacklightLevel(UCHAR brightness) {return (USHORT)(1+((ULONG)brightness*(0xDBBu-1)+50)/100);}
typedef struct A830_CONTEXT A830_CONTEXT;
typedef struct A830_PREPARED A830_PREPARED;
typedef struct A830_ALLOCATION A830_ALLOCATION;
typedef struct { PEPROCESS Owner; ULONGLONG Root; KMUTEX Lock; BOOLEAN Reserved,System,KernelMappingsValid; ULONGLONG KernelRoot,KernelVersion; LONG KernelAdapterGeneration; } A830_PROCESS;
typedef struct {
    KMUTEX Lock;
    ULONGLONG Bytes;
    SIZE_T PageCount;
    PPFN_NUMBER Pfns;
    PMDL Mapping;
} A830_SHARED_MEMORY;
typedef struct { GPU_BO Segment,Commands; A830_SHARED_MEMORY Shared; } A830_MEMORY;
typedef struct {
    ULONG Operation,Offset,Bytes,Value;
    PVOID Source,Destination;
    PMDL SourceMdl,DestinationMdl;
    A830_ALLOCATION *SourceAllocation,*DestinationAllocation;
    ULONGLONG SourceShared,DestinationShared;
    SIZE_T SourceBytes,DestinationBytes;
    ULONG SourcePitch,DestinationPitch,SourceFormat,DestinationFormat;
    RECT SourceRect,DestinationRect;
    BOOLEAN SourceSharedMap,DestinationSharedMap,SourcePinned,DestinationPinned,ColorFill,HardwarePresent;
    ULONGLONG CommandAddress,Root,FenceValue;
    PEPROCESS Process;
    PKEVENT Completion;
    ULONGLONG Lease;
    A830_PREPARED *Prepared;
    A830_CONTEXT *Context;
    ULONGLONG Sequence;
    ULONG Count;
} A830_DMA;
typedef struct { A830_DMA Dma; RECT Rects[A830_PRESENT_RECTS]; } A830_PRESENT_DMA;
static __forceinline ULONG A830PresentDmaBytes(ULONG count) {
    return (ULONG)sizeof(A830_DMA)+count*(ULONG)sizeof(RECT);
}
static __forceinline BOOLEAN A830ValidPresentDma(const A830_DMA *dma,ULONG bytes) {
    return bytes>=sizeof(*dma) && dma->Count<=A830_PRESENT_RECTS && bytes==A830PresentDmaBytes(dma->Count);
}
typedef struct { LIST_ENTRY Entry; ULONGLONG HardwareFence; ULONG Fence,Node; BOOLEAN Dynamic; A830_PRESENT_DMA Present; } A830_JOB;
typedef struct {
    GPU Hardware;
    PVOID Dpu,ScanoutPool,GpuScanout;
    struct {ULONG ActivePipes,OverlayCapacity,ScaleAvailable;} DisplayTopology;
    PHYSICAL_ADDRESS GpuRegisters;
    ULONG GpuRegisterSize;
    DXGKRNL_INTERFACE Dxgk;
    A830_MEMORY Memory;
    KMUTEX PagingLock;
    DXGK_DISPLAY_INFORMATION DisplayInfo;
    volatile LONG DisplayRotation;
    SIZE_T FramebufferSize;
    BOOLEAN PanelOn,AdapterOn,MonitorOn;
    UCHAR Brightness;
    volatile USHORT PanelBrightness;
    ULONGLONG HbmUntil,HbmCheck;
    volatile LONG64 BatterySample;
    volatile LONG DisplayBlanked,DisplayOverrides;
    BOOLEAN BrightnessQueued;
    PIO_WORKITEM BrightnessWork;
    KEVENT BrightnessIdle;
    KMUTEX DisplayPowerLock;
    volatile LONG64 FingerFillUntil;
    volatile LONG FingerFillLatched,FingerPulseBusy;
    GPU_AOD_SETTINGS AodSettings;
    PKEY_VALUE_PARTIAL_INFORMATION AodFont;
    GPU_BO AodBuffers[2],*AodFrame;
    ULONGLONG AodDue,AodTransitionStart;
    PCALLBACK_OBJECT AodBatteryChannel;
    PVOID AodEnergyRegistration,AodBatteryRegistration;
    volatile LONG AodEnergySaver,AodBatteryState;
    ULONG AodShownBattery,AodPreviousBattery;
    UCHAR AodStartMinute;
    BOOLEAN AodActive;
    BOOLEAN BridgeAttached;
    volatile LONG VsyncEnabled;
    volatile LONG VsyncMask,VsyncNotificationType;
    volatile LONG RefreshRate,ModeHz,HalfRate;
    ULONG ScanoutPitch;
    ULONGLONG ScanoutAddress;
    ULONGLONG ScanoutPresentId;
    ULONG SourceFormat,SourceWidth,SourceHeight;
    volatile LONG HdrEnabled;
    HANDLE Thread;
    KEVENT Wake;
    KDPC DisplayWake;
    KSPIN_LOCK QueueLock;
    LIST_ENTRY Pending,Free;
    LIST_ENTRY Inflight;
    LIST_ENTRY Contexts;
    SINGLE_LIST_ENTRY RenderBuckets[128];
    KSPIN_LOCK ContextLock;
    volatile LONG64 FaultFence;
    struct { ULONGLONG HardwareFence,Sequence; ULONG Fence,Node; A830_CONTEXT *Context; PKEVENT Completion; } IrqRecords[128];
    volatile ULONG IrqRead,IrqWrite,IrqNotified;
    KSPIN_LOCK CompletionNotifyLock;
    volatile LONG WorkerBusy;
    ULONG CommandSlot,PresentInflight;
    A830_JOB Jobs[A830_QUEUE_DEPTH];
    volatile LONG Stopping,Failed,PreemptPending,SchedulerDpcPending,Generation,CpuBarriers;
    ULONG Completed[A830_NODE_COUNT],Preemption[A830_NODE_COUNT],LastSubmitted[A830_NODE_COUNT];
    DXGKARGCB_NOTIFY_INTERRUPT_DATA Notify;
} A830_ADAPTER;
static __forceinline VOID A830SetFailure(A830_ADAPTER *a,LONG status) {
    InterlockedExchange(&a->Failed,status);
    if(a->Hardware.StatusBuffer.Cpu)InterlockedExchange((volatile LONG *)&((GPU_STATUS *)a->Hardware.StatusBuffer.Cpu)->Failure,status);
}
static __forceinline BOOLEAN A830SyncInterrupt(A830_ADAPTER *a,PKSYNCHRONIZE_ROUTINE routine) {
    BOOLEAN result=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,routine,a,0,&result);
    if(NT_SUCCESS(status))return TRUE;
    A830SetFailure(a,status);
    return FALSE;
}
static __forceinline ULONGLONG A830Reported(const GPU_STATUS *page) {
    return (ULONGLONG)ReadAcquire64((volatile LONG64 *)&page->Completed);
}
static __forceinline LONG A830CompareFailure(A830_ADAPTER *a,LONG status,LONG expected) {
    LONG previous=InterlockedCompareExchange(&a->Failed,status,expected);
    if(previous==expected && a->Hardware.StatusBuffer.Cpu)
        InterlockedExchange((volatile LONG *)&((GPU_STATUS *)a->Hardware.StatusBuffer.Cpu)->Failure,status);
    return previous;
}
BOOLEAN A830RotationSupported(D3DKMDT_VIDPN_PRESENT_PATH_ROTATION rotation);
static __forceinline VOID A830PublishFence(volatile ULONG *field,ULONG fence) {
    LONG previous=InterlockedCompareExchange((volatile LONG *)field,0,0);
    while(A830FenceAfter(fence,(ULONG)previous)) {
        LONG seen=InterlockedCompareExchange((volatile LONG *)field,(LONG)fence,previous);
        if(seen==previous)return;
        previous=seen;
    }
}
static __forceinline VOID A830WakeDisplay(A830_ADAPTER *a) {
    if(KeGetCurrentIrql()<=DISPATCH_LEVEL)KeSetEvent(&a->Wake,IO_NO_INCREMENT,FALSE);
    else KeInsertQueueDpc(&a->DisplayWake,NULL,NULL);
}
typedef struct { A830_ADAPTER *Adapter; A830_PROCESS *Process; } A830_DEVICE;
struct A830_CONTEXT { A830_ADAPTER *Adapter; PEPROCESS Process; PKEVENT Completion; GPU_BO CompletionBuffer,WaiterBuffer; PVOID CompletionMap,WaiterMap; EX_RUNDOWN_REF Jobs; LIST_ENTRY Entry; KSPIN_LOCK TokenLock; LIST_ENTRY Rendered; NPAGED_LOOKASIDE_LIST RenderPool; BOOLEAN Closing,Virtual,System; ULONG Node; ULONGLONG ClientLease; A830_PROCESS *AddressSpace; ULONGLONG PagingRoot; };
struct A830_ALLOCATION { A830_RESOURCE Resource; D3DDDI_RATIONAL RefreshRate; A830_ADAPTER *Adapter; LIST_ENTRY Entry,ReleaseEntry; SINGLE_LIST_ENTRY AddressEntry; GPU_BO Buffer; ULONG References; ULONGLONG ReleaseFence; BOOLEAN ReleasePending; volatile LONG ScanoutReferences;D3DGPU_PHYSICAL_ADDRESS Resident; };
NTSTATUS A830SharedCreate(A830_ALLOCATION *allocation);
VOID A830SharedDestroy(A830_ALLOCATION *allocation);
NTSTATUS APIENTRY A830Escape(HANDLE adapter,const DXGKARG_ESCAPE *args);
VOID A830FinishJob(A830_JOB *job,BOOLEAN signal);
VOID A830RecycleJob(A830_ADAPTER *adapter,A830_JOB *job);
NTSTATUS A830Prepare(PEPROCESS process,ULONGLONG lease,const GPU_SUBMIT *commands,ULONG count,A830_PREPARED **prepared);
NTSTATUS A830Issue(A830_PREPARED *prepared,PULONGLONG fence);
VOID A830ReleasePrepared(A830_PREPARED *prepared);
VOID A830RetireJobs(A830_ADAPTER *adapter,ULONGLONG completed,BOOLEAN force);
VOID A830SchedulerDpc(A830_ADAPTER *adapter);
BOOLEAN A830InterruptComplete(PVOID context);
VOID A830DrainCompletionNotifications(A830_ADAPTER *adapter,BOOLEAN stopped);
NTSTATUS A830ContextStart(A830_CONTEXT *context,A830_CONTEXT_DATA *data);
NTSTATUS A830ContextWaiterPage(A830_CONTEXT *context,PULONGLONG map);
VOID A830ContextStop(A830_CONTEXT *context);
VOID A830CancelRendered(A830_ADAPTER *adapter,const A830_DMA *token);
VOID A830CancelRenderedClient(A830_ADAPTER *adapter,PEPROCESS process,ULONGLONG lease);
VOID A830FreezeFences(A830_ADAPTER *adapter,ULONG boundaries[A830_NODE_COUNT]);
A830_JOB *A830TakePending(A830_ADAPTER *adapter);
NTSTATUS A830MemoryStart(A830_ADAPTER *adapter);
VOID A830MemoryStop(A830_ADAPTER *adapter);
NTSTATUS APIENTRY A830Query(HANDLE adapter,const DXGKARG_QUERYADAPTERINFO *args);
NTSTATUS APIENTRY A830CreateAllocation(HANDLE adapter,DXGKARG_CREATEALLOCATION *args);
NTSTATUS APIENTRY A830DestroyAllocation(HANDLE adapter,const DXGKARG_DESTROYALLOCATION *args);
NTSTATUS APIENTRY A830Paging(HANDLE adapter,DXGKARG_BUILDPAGINGBUFFER *args);
NTSTATUS A830SharedStart(A830_ADAPTER *adapter);
VOID A830SharedStop(A830_ADAPTER *adapter);
NTSTATUS A830SharedMap(A830_ADAPTER *adapter,SIZE_T page,SIZE_T count,PMDL source,ULONG offset);
NTSTATUS A830SharedUnmap(A830_ADAPTER *adapter,SIZE_T page,SIZE_T count);
NTSTATUS A830SharedRestore(A830_ADAPTER *adapter);
NTSTATUS A830PhysicalAddress(A830_ADAPTER *adapter,ULONG segment,ULONGLONG offset,PULONGLONG physical);
NTSTATUS A830SyncKernelMappings(A830_ADAPTER *adapter,A830_PROCESS *process,ULONGLONG root,BOOLEAN force);
NTSTATUS A830MapSharedCpu(A830_ADAPTER *adapter,ULONGLONG address,SIZE_T bytes,PVOID *map,PMDL *mapping);
VOID A830ReleasePaging(A830_DMA *dma);
NTSTATUS A830ResolvePaging(A830_ADAPTER *adapter,A830_DMA *dma);
NTSTATUS APIENTRY A830StandardAllocation(HANDLE adapter,DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *args);
NTSTATUS APIENTRY A830Present(HANDLE context,DXGKARG_PRESENT *args);
NTSTATUS A830PatchPresent(HANDLE adapter,const DXGKARG_PATCH *args);
NTSTATUS A830PinPresent(A830_DMA *dma);
NTSTATUS A830MapPresent(A830_ADAPTER *adapter,A830_DMA *dma);
BOOLEAN A830CanHardwarePresent(const A830_DMA *dma);
unsigned A830BuildPresentBlit(A830_ADAPTER *adapter,const A830_DMA *dma,ULONG slot);
NTSTATUS A830CopyPresent(const A830_DMA *dma);
VOID A830ReleasePresent(A830_DMA *dma);
NTSTATUS APIENTRY A830Render(HANDLE context,DXGKARG_RENDER *args);
NTSTATUS APIENTRY A830Patch(HANDLE adapter,const DXGKARG_PATCH *args);
NTSTATUS APIENTRY A830Submit(HANDLE adapter,const DXGKARG_SUBMITCOMMAND *args);
NTSTATUS APIENTRY A830SubmitVirtual(HANDLE adapter,const DXGKARG_SUBMITCOMMANDVIRTUAL *args);
VOID A830Worker(PVOID context);
BOOLEAN A830NotifyVsync(PVOID context);
NTSTATUS A830DisplayStart(A830_ADAPTER *adapter);
NTSTATUS A830DisplayLayout(const DXGK_DISPLAY_INFORMATION *display,SIZE_T *bytes);
ULONG A830RefreshRate(const A830_ADAPTER *adapter);
extern const ULONG A830RefreshRates[4];
D3DKMDT_VIDEO_SIGNAL_INFO A830SignalAtRate(const A830_ADAPTER *adapter,ULONG hz);
D3DKMDT_VIDEO_SIGNAL_INFO A830Signal(const A830_ADAPTER *adapter);
ULONG A830Edid(const A830_ADAPTER *adapter,UCHAR edid[256]);
NTSTATUS A830AdapterStop(PVOID context);
VOID A830DisplayStop(A830_ADAPTER *adapter);
VOID A830DisplayDdi(DRIVER_INITIALIZATION_DATA *data);
NTSTATUS A830BridgeInitialize(PDRIVER_OBJECT object);
VOID A830BridgeDestroy(VOID);
VOID A830BridgeRemove(VOID);
VOID A830BridgeAttach(A830_ADAPTER *adapter);
VOID A830BridgeDetach(A830_ADAPTER *adapter);
VOID A830BridgeCollectShared(VOID);
BOOLEAN A830SourceSize(const A830_ADAPTER *a,ULONG w,ULONG h);
BOOLEAN A830PathSupport(BOOLEAN scale,D3DKMDT_VIDPN_PRESENT_PATH *path,const DXGKARG_ENUMVIDPNCOFUNCMODALITY *args);
NTSTATUS A830Map(A830_ADAPTER *adapter,GPU_BO *buffer,ULONGLONG address);
NTSTATUS A830BridgeExecute(const GPU_COMMAND *commands,ULONG count);
NTSTATUS A830BridgeMap(GPU_BO *buffer,ULONGLONG address);
NTSTATUS A830BridgeUnmap(GPU_BO *buffer);
NTSTATUS A830BridgeReset(VOID);
NTSTATUS A830BridgeCloseVideo(VOID);
VOID A830BridgeStopHardware(A830_ADAPTER *adapter);
NTSTATUS A830BridgeTimestamp(PULONGLONG counter);
#include "dpu.h"
#include "scanout.h"
#include "gpu-scanout.h"
NTSTATUS A830DisplayPower(A830_ADAPTER *adapter,ULONG uid,BOOLEAN on);
NTSTATUS A830DisplayRelease(A830_ADAPTER *adapter);
NTSTATUS A830AodSettings(A830_ADAPTER *adapter,PVOID buffer,ULONG bytes,BOOLEAN write);
NTSTATUS A830AodFont(A830_ADAPTER *adapter,PVOID buffer,ULONG input,ULONG output);
#include "../../platform/jfp_contact.h"
static inline VOID LockPanel(A830_ADAPTER *a){
    KeWaitForSingleObject(&a->DisplayPowerLock,Executive,KernelMode,FALSE,NULL);
}
static inline VOID UnlockPanel(A830_ADAPTER *a){
    KeReleaseMutex(&a->DisplayPowerLock,FALSE);
}
static inline BOOLEAN A830FingerVisible(A830_ADAPTER *a){
    return !a->Stopping && a->Dpu && a->PanelOn && a->MonitorOn && a->AdapterOn &&
        !a->AodActive && !ReadAcquire(&a->DisplayBlanked) && !ReadAcquire(&a->DisplayOverrides);
}
NTSTATUS A830Guide(A830_ADAPTER *a,ULONG ms);
NTSTATUS A830FingerPulse(A830_ADAPTER *a,const JFP_LIGHT_EVENTS *events);
NTSTATUS A830AodButton(A830_ADAPTER *adapter,BOOLEAN wakeOnly);
ULONGLONG A830PanelUpdate(A830_ADAPTER *adapter);
VOID A830BrightnessUpdate(A830_ADAPTER *adapter);
NTSTATUS A830PanelRefresh(ULONG hz);
#define A830_LTPO_LAST_STEP 5u
NTSTATUS A830PanelMinRefresh(ULONG hz,ULONG step);
NTSTATUS A830BrightnessInterface(PVOID context,PQUERY_INTERFACE query);
VOID A830BrightnessStop(A830_ADAPTER *adapter);
