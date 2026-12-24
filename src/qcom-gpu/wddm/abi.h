#pragma once
#include "../uapi.h"
#define A830_ABI_VERSION 4
#define A830_SHARED_BASE GPU_SHARED_VA_BASE
#define A830_SHARED_END GPU_VA_END
#define A830_RESOURCE_OWNED 2u
#define A830_RESOURCE_PRIMARY 4u
#define A830_RESOURCE_OVERLAY 8u
#define A830_RESOURCE_UBWC 16u
#define A830_FORMAT_NV12 0x3231564eu
#define A830_FORMAT_P010 0x30313050u
#define A830_OP_FILL 1
#define A830_OP_CLIENT 3
#define A830_DMA_BYTES 8192
typedef struct { unsigned Version,Flags,Status,Chip; } A830_ADAPTER_INFO;
#define A830_ADAPTER_DUAL_PLANE 4u
#define A830_ADAPTER_RGB_SCALE 8u
#define A830_OVERLAY_MAX_SCALE 2u
typedef struct { unsigned Version,Reserved; GPU_U64 CompletionEvent,CompletionPage; } A830_CONTEXT_DATA;
typedef struct { GPU_U64 Submitted,Completed; unsigned Status,Generation; } A830_COMPLETION;
typedef struct { unsigned Version,Reserved; GPU_U64 CompletionPage; } A830_CONTEXT_QUERY;
typedef struct { unsigned Version,Rotation; } A830_DISPLAY_ROTATION;
typedef struct { unsigned Version,Size,Width,Height,Pitch,Format,Flags,Rotation; } A830_RESOURCE;
typedef struct { A830_RESOURCE Resource; D3DDDI_RATIONAL RefreshRate; unsigned VidPnSourceId,Flags; } A830_PRIMARY_RESOURCE;
#define A830_ROTATION_MAX_HEIGHT 1088u
static inline unsigned A830MetaPitch(unsigned width) {return ((width+1023u)/1024u)*64u;}
static inline unsigned A830MetaBytes(unsigned width,unsigned height) {
    return (A830MetaPitch(width)*(((height+63u)/64u)*16u)+4095u)&~4095u;
}
static inline int A830UbwcLayout(const A830_RESOURCE *r) {
    return r->Flags==(A830_RESOURCE_OWNED|A830_RESOURCE_OVERLAY|A830_RESOURCE_UBWC) &&
        r->Format==D3DDDIFMT_A8B8G8R8 && r->Rotation==1 && r->Width && r->Width<=4096 &&
        r->Height && r->Height<=A830_ROTATION_MAX_HEIGHT && !(r->Width&63u) && !(r->Height&15u) &&
        r->Pitch==r->Width*4 && r->Size==A830MetaBytes(r->Width,r->Height)+r->Pitch*r->Height;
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
static inline int A830ScanoutFormat(unsigned format) {
    return format==D3DDDIFMT_X8R8G8B8 || format==D3DDDIFMT_A8R8G8B8 || format==D3DDDIFMT_A8B8G8R8 ||
        format==D3DDDIFMT_A2R10G10B10 || format==D3DDDIFMT_A2B10G10R10 || format==D3DDDIFMT_A16B16G16R16F;
}
static inline int A830LinearRgbLayout(A830_RESOURCE *resource,GPU_U64 limit) {
    if(!resource || !A830ScanoutFormat(resource->Format) || !resource->Width || !resource->Height ||
       resource->Width>(0xffffffffu-255u)/A830PixelBytes(resource->Format))return 0;
    unsigned pitch=(resource->Width*A830PixelBytes(resource->Format)+255u)&~255u;
    GPU_U64 bytes=(GPU_U64)resource->Height*pitch;
    if(bytes>limit || bytes>0xffffffffu)return 0;
    resource->Pitch=pitch;resource->Size=(unsigned)bytes;return 1;
}
typedef struct { unsigned Version,Allocation; GPU_U64 Address; unsigned Size,Pitch,Format,LayoutFlags; } A830_ALLOCATION_ADDRESS;
typedef struct { unsigned Version,Operation,Allocation,Offset,Bytes,Value; } A830_COMMAND;
typedef struct {
    unsigned Version,Operation,Count,Reserved;
    GPU_U64 Lease;
    GPU_U64 Fence;
    GPU_SUBMIT Commands[256];
} A830_BATCH_COMMAND;
