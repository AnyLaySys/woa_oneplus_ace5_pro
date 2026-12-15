#pragma once
#include "../uapi.h"
#define A830_ABI_VERSION 4
#define A830_SHARED_BASE GPU_SHARED_VA_BASE
#define A830_SHARED_END GPU_VA_END
#define A830_RESOURCE_OWNED 2u
#define A830_RESOURCE_PRIMARY 4u
#define A830_RESOURCE_OVERLAY 8u
#define A830_FORMAT_NV12 0x3231564eu
#define A830_FORMAT_P010 0x30313050u
#define A830_OP_FILL 1
#define A830_OP_CLIENT 3
#define A830_DMA_BYTES 8192
typedef struct { unsigned Version,Flags,Status,Chip; } A830_ADAPTER_INFO;
#define A830_ADAPTER_DUAL_PLANE 4u
#define A830_ADAPTER_RGB_SCALE 8u
#define A830_OVERLAY_MAX_SCALE 2u
typedef struct {
    A830_ADAPTER_INFO Adapter;
    unsigned DpuStatus,HardwareVersion,ActivePipes,Mixers,Interfaces,PipeCount,CtlCount;
    unsigned OverlayCapacity,OverlayCommits;
    unsigned MixerSize[2],MixerSources[2][12],VigSize[2],VigPosition[2],BlankReady;
    unsigned OverlayActiveMask,PrimaryPresentId,OverlayPresentId;
    unsigned SupportQueries[3],LastPlaneCount,LastPostCount,Hdr;
    unsigned Layer[2],Format[2],AllocationWidth[2],AllocationHeight[2],Direct[2];
    unsigned Rotation[2],ColorSpace[2],PlaneFlags[2],Blend[2];
    int SourceRect[2][4],DestinationRect[2][4];
    unsigned SetPlaneCalls,LastSetStatus,LatchedPipeMask,LatchedMixerMask;
    unsigned TransactionState,TransactionLine,TransactionEvent,TransactionPingpong,TransactionFlush,TransactionFrame;
    unsigned TransactionFetchActive,TransactionPipeActive,TransactionLayerActive,TransactionStage0,TransactionStage1;
    unsigned TransactionPipe0Address,TransactionPipe1Address;
    unsigned TransactionLayer0,TransactionLayer1,TransactionLayerExt0,TransactionLayerExt1;
    unsigned TransactionDma0Control,TransactionDma1Control,TransactionDma0Format,TransactionDma1Format;
    unsigned AlphaQueries,AlphaAccepted,AlphaCommits,AlphaMismatch;
    unsigned LastAlphaMask,LastAlphaOp[2],LastAlphaFormat[2],LastAlphaConstant[2];
    unsigned ScalerVersion,ScaleAvailable,ScaleQueries,ScaleAccepted,ScaleCommits,ScaleMismatch;
    unsigned ScaleMode,ScaleStepX,ScaleStepY,ScaleSourceSize,ScaleDestinationSize;
    unsigned StretchQuality[2];
    int ClipRect[2][4];
} A830_DISPLAY_TOPOLOGY;
typedef struct { unsigned Version,Reserved; GPU_U64 CompletionEvent,CompletionPage; } A830_CONTEXT_DATA;
typedef struct { GPU_U64 Submitted,Completed; unsigned Status,Generation; } A830_COMPLETION;
typedef struct { unsigned Version,Reserved; GPU_U64 CompletionPage; } A830_CONTEXT_QUERY;
typedef struct { unsigned Version,Rotation; } A830_DISPLAY_ROTATION;
typedef struct { unsigned Version,Size,Width,Height,Pitch,Format,Flags,Rotation; } A830_RESOURCE;
typedef struct { A830_RESOURCE Resource; D3DDDI_RATIONAL RefreshRate; unsigned VidPnSourceId,Flags; } A830_PRIMARY_RESOURCE;
static inline int A830ScanoutFormat(unsigned format) {
    return format==D3DDDIFMT_X8R8G8B8 || format==D3DDDIFMT_A8R8G8B8 || format==D3DDDIFMT_A8B8G8R8 ||
        format==D3DDDIFMT_A2R10G10B10 || format==D3DDDIFMT_A2B10G10R10;
}
static inline int A830LinearRgbLayout(A830_RESOURCE *resource,GPU_U64 limit) {
    if(!resource || !A830ScanoutFormat(resource->Format) || !resource->Width || !resource->Height ||
       resource->Width>(0xffffffffu-255u)/4u)return 0;
    unsigned pitch=(resource->Width*4u+255u)&~255u;
    GPU_U64 bytes=(GPU_U64)resource->Height*pitch;
    if(bytes>limit || bytes>0xffffffffu)return 0;
    resource->Pitch=pitch;resource->Size=(unsigned)bytes;return 1;
}
static inline unsigned A830PixelBytes(unsigned format) {
    switch(format) {
    case D3DDDIFMT_A8:case A830_FORMAT_NV12:return 1;
    case A830_FORMAT_P010:return 2;
    case D3DDDIFMT_A8R8G8B8:case D3DDDIFMT_X8R8G8B8:case D3DDDIFMT_A8B8G8R8:
    case D3DDDIFMT_A2R10G10B10:case D3DDDIFMT_A2B10G10R10:return 4;
    case D3DDDIFMT_A16B16G16R16F:return 8;
    default:return 0;
    }
}
typedef struct { unsigned Version,Allocation; GPU_U64 Address; unsigned Size,Pitch,Format,Reserved; } A830_ALLOCATION_ADDRESS;
typedef struct { unsigned Version,Operation,Allocation,Offset,Bytes,Value; } A830_COMMAND;
typedef struct {
    unsigned Version,Operation,Count,Reserved;
    GPU_U64 Lease;
    GPU_U64 Fence;
    GPU_SUBMIT Commands[256];
} A830_BATCH_COMMAND;
