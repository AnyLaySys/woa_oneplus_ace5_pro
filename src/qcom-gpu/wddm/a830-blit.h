#pragma once
#include "../context-protocol.h"

enum {
    A830_GRAS_A2D_CONTROL = 0x8500,
    A830_GRAS_A2D_SRC_XMIN = 0x8501,
    A830_GRAS_A2D_SRC_XMAX = 0x8502,
    A830_GRAS_A2D_SRC_YMIN = 0x8503,
    A830_GRAS_A2D_SRC_YMAX = 0x8504,
    A830_GRAS_A2D_DEST_TL = 0x8505,
    A830_GRAS_A2D_DEST_BR = 0x8506,
    A830_RB_CCU_CACHE_CONTROL = 0x88e5,
    A830_RB_A2D_CONTROL = 0x8c00,
    A830_RB_A2D_PIXEL_CONTROL = 0x8c01,
    A830_RB_A2D_DEST_INFO = 0x8c17,
    A830_RB_A2D_DEST_BASE = 0x8c18,
    A830_RB_A2D_DEST_BASE_HIGH = 0x8c19,
    A830_RB_A2D_DEST_PITCH = 0x8c1a,
    A830_RB_A2D_CLEAR_COLOR = 0x8c2c,
    A830_SP_A2D_OUTPUT_INFO = 0xa9bf,
    A830_TPL1_A2D_SRC_INFO = 0xb2c0,
    A830_TPL1_A2D_SRC_SIZE = 0xb2c1,
    A830_TPL1_A2D_SRC_BASE = 0xb2c2,
    A830_TPL1_A2D_SRC_BASE_HIGH = 0xb2c3,
    A830_TPL1_A2D_SRC_PITCH = 0xb2c4,
    A830_TPL1_A2D_WINDOW_OFFSET = 0xb2d1,
    A830_TPL1_A2D_CONTROL = 0xb2d2
};

typedef struct {
    GPU_U64 Address;
    GPU_U32 Bytes, Pitch, Width, Height, Bgra;
} A830_BLIT_SURFACE;

typedef struct {
    GPU_U32 Left, Top, Right, Bottom;
} A830_BLIT_RECT;

static inline int A830BlitSurfaceValid(const A830_BLIT_SURFACE *surface) {
    if (!surface || !surface->Address || (surface->Address & 63) ||
        !surface->Width || surface->Width > 16384 ||
        !surface->Height || surface->Height > 16384 ||
        (surface->Pitch & 127) || surface->Pitch < surface->Width * 4 ||
        surface->Pitch > 0x1fffffu || surface->Bgra > 1)
        return 0;
    GPU_U64 size = (GPU_U64)surface->Height * surface->Pitch;
    return size <= surface->Bytes && surface->Address < 0x8000000000ull &&
        size <= 0x8000000000ull - surface->Address;
}

static inline int A830BlitRectValid(const A830_BLIT_RECT *rect, const A830_BLIT_SURFACE *surface) {
    return rect && rect->Left < rect->Right && rect->Top < rect->Bottom &&
        rect->Right <= surface->Width && rect->Bottom <= surface->Height;
}

static inline void A830BlitReg(GPU_U32 **cursor, GPU_U32 reg, GPU_U32 value) {
    *(*cursor)++ = GpuContextRegisterPacket(reg);
    *(*cursor)++ = value;
}

static inline void A830BlitCommand(GPU_U32 **cursor, GPU_U32 opcode, GPU_U32 value) {
    *(*cursor)++ = GpuContextPacket(opcode, 1);
    *(*cursor)++ = value;
}

static inline unsigned A830BuildBlit(GPU_U32 *commands, unsigned capacity, unsigned count,
    const A830_BLIT_SURFACE *source, const A830_BLIT_RECT *src,
    const A830_BLIT_SURFACE *destination, const A830_BLIT_RECT *dst, GPU_U32 rgba) {
    if (!commands || !count || capacity < 44 || count > (capacity - 44) / 14 ||
        !dst || !A830BlitSurfaceValid(destination))
        return 0;
    if (source) {
        if (!src || !A830BlitSurfaceValid(source))
            return 0;
        GPU_U64 srcEnd = source->Address + (GPU_U64)source->Pitch * source->Height;
        GPU_U64 dstEnd = destination->Address + (GPU_U64)destination->Pitch * destination->Height;
        if (source->Address < dstEnd && destination->Address < srcEnd)
            return 0;
    }
    for (unsigned i = 0; i < count; i++)
        if (!A830BlitRectValid(dst + i, destination) ||
            (source && !A830BlitRectValid(src + i, source)))
            return 0;
    GPU_U32 *out = commands;
    const GPU_U32 rgba8 = 0x30;
    const GPU_U32 control = (15u << 20) | (rgba8 << 8) | (source ? 0 : 1u << 7);
    A830BlitCommand(&out, 0x17, 1);
    A830BlitCommand(&out, 0x46, 0x19);
    A830BlitCommand(&out, 0x46, 0x33);
    *out++ = GpuContextPacket(0x26, 0);
    A830BlitReg(&out, A830_RB_CCU_CACHE_CONTROL, 0x087009f0);
    A830BlitReg(&out, A830_RB_A2D_CONTROL, control);
    A830BlitReg(&out, A830_GRAS_A2D_CONTROL, control);
    A830BlitReg(&out, A830_RB_A2D_PIXEL_CONTROL, 0);
    A830BlitReg(&out, A830_TPL1_A2D_CONTROL, 1u << 29);
    A830BlitReg(&out, A830_SP_A2D_OUTPUT_INFO, (15u << 12) | (rgba8 << 3));
    A830BlitReg(&out, A830_TPL1_A2D_WINDOW_OFFSET, 0);
    A830BlitReg(&out, A830_RB_A2D_DEST_INFO, rgba8 | destination->Bgra << 10);
    A830BlitReg(&out, A830_RB_A2D_DEST_BASE, (GPU_U32)destination->Address);
    A830BlitReg(&out, A830_RB_A2D_DEST_BASE_HIGH, (GPU_U32)(destination->Address >> 32));
    A830BlitReg(&out, A830_RB_A2D_DEST_PITCH, destination->Pitch >> 6);
    if (source) {
        A830BlitReg(&out, A830_TPL1_A2D_SRC_INFO, rgba8 | source->Bgra << 10 | 0x500000);
        A830BlitReg(&out, A830_TPL1_A2D_SRC_SIZE, source->Width | source->Height << 15);
        A830BlitReg(&out, A830_TPL1_A2D_SRC_BASE, (GPU_U32)source->Address);
        A830BlitReg(&out, A830_TPL1_A2D_SRC_BASE_HIGH, (GPU_U32)(source->Address >> 32));
        A830BlitReg(&out, A830_TPL1_A2D_SRC_PITCH, source->Pitch << 3);
    } else {
        for (unsigned i = 0; i < 4; i++)
            A830BlitReg(&out, A830_RB_A2D_CLEAR_COLOR + i, (rgba >> (8 * i)) & 255);
    }
    for (unsigned i = 0; i < count; i++) {
        A830BlitReg(&out, A830_GRAS_A2D_DEST_TL, dst[i].Left | dst[i].Top << 16);
        A830BlitReg(&out, A830_GRAS_A2D_DEST_BR, (dst[i].Right - 1) | (dst[i].Bottom - 1) << 16);
        if (source) {
            A830BlitReg(&out, A830_GRAS_A2D_SRC_XMIN, src[i].Left << 8);
            A830BlitReg(&out, A830_GRAS_A2D_SRC_XMAX, (src[i].Right - 1) << 8);
            A830BlitReg(&out, A830_GRAS_A2D_SRC_YMIN, src[i].Top << 8);
            A830BlitReg(&out, A830_GRAS_A2D_SRC_YMAX, (src[i].Bottom - 1) << 8);
        }
        A830BlitCommand(&out, 0x2c, 3);
    }
    A830BlitCommand(&out, 0x46, 0x21);
    A830BlitCommand(&out, 0x17, 3);
    return (unsigned)(out - commands);
}
