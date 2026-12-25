#pragma once
#include <ntifs.h>

typedef struct {
    ULONGLONG Physical,PresentId;
    ULONG Pitch,Format,SourceX,SourceY,X,Y,Width,Height;
    ULONG SourceWidth,SourceHeight;
    ULONG WhiteLevel;
    UCHAR Rotation;
    BOOLEAN Blend;
} A830_OVERLAY;
static inline BOOLEAN A830Rgb10(ULONG format) {
    return format==D3DDDIFMT_A2R10G10B10 || format==D3DDDIFMT_A2B10G10R10;
}
static inline BOOLEAN A830UsesVig(const A830_OVERLAY *p) {
    return p->Rotation || p->SourceWidth!=p->Width || p->SourceHeight!=p->Height;
}
typedef struct {
    ULONGLONG Physical,Address,PresentId;
    ULONG Pitch,Format;
    BOOLEAN Hdr;
    ULONG LayerIndex;
    A830_OVERLAY Scaled;
} A830_PRIMARY_FLIP;
NTSTATUS A830QueuePlanes(PVOID adapter,const A830_PRIMARY_FLIP *primary,const A830_OVERLAY *overlay);

NTSTATUS A830DpuInitialize(PVOID adapter);
BOOLEAN A830DpuInterrupt(PVOID adapter);
BOOLEAN A830DpuRestart(PVOID adapter);
BOOLEAN A830DpuCanRefresh(PVOID adapter);
NTSTATUS A830DpuSetRefresh(PVOID adapter,ULONG hz);
NTSTATUS A830DpuStop(PVOID adapter);
VOID A830DpuRestoreRegisters(PVOID adapter);
BOOLEAN A830DpuEnabled(PVOID adapter);
BOOLEAN A830DpuReferences(PVOID adapter,ULONGLONG physical);
NTSTATUS A830DpuQueue(PVOID adapter,ULONGLONG physical,ULONG pitch,ULONGLONG wddmAddress,ULONG format,BOOLEAN hdr,ULONGLONG presentId,ULONG width,ULONG height);
VOID A830DpuEnableVsync(PVOID adapter,BOOLEAN enabled);
ULONGLONG A830DpuWork(A830_ADAPTER *adapter);
NTSTATUS A830DpuResume(A830_ADAPTER *adapter);
GPU_BO *A830DpuAodBackBuffer(A830_ADAPTER *adapter);
NTSTATUS A830DpuAodFrame(A830_ADAPTER *adapter,ULONGLONG physical);
