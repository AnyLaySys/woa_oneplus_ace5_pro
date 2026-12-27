#pragma once
#include "abi.h"

static inline dm_u16 rd16_le(const dm_u8 *p) {
    return (dm_u16)((dm_u16)p[0] | ((dm_u16)p[1] << 8));
}
static inline dm_u32 rd32_le(const dm_u8 *p) {
    return (dm_u32)p[0] | ((dm_u32)p[1] << 8) | ((dm_u32)p[2] << 16) | ((dm_u32)p[3] << 24);
}
static inline void wr16_le(dm_u8 *p, dm_u16 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
}
static inline void wr32_le(dm_u8 *p, dm_u32 v) {
    p[0] = (dm_u8)(v & 0xFFu);
    p[1] = (dm_u8)((v >> 8) & 0xFFu);
    p[2] = (dm_u8)((v >> 16) & 0xFFu);
    p[3] = (dm_u8)((v >> 24) & 0xFFu);
}
static inline void wr64_le(dm_u8 *p, dm_u64 v) {
    wr32_le(p, (dm_u32)(v & 0xFFFFFFFFu));
    wr32_le(p + 4, (dm_u32)(v >> 32));
}
static inline dm_u16 rd16_be(const dm_u8 *p) {
    return (dm_u16)(((dm_u16)p[0] << 8) | (dm_u16)p[1]);
}
static inline void wr16_be(dm_u8 *p, dm_u16 v) {
    p[0] = (dm_u8)((v >> 8) & 0xFFu);
    p[1] = (dm_u8)(v & 0xFFu);
}

static inline dm_u64 rd64_le(const dm_u8 *p) {
    return (dm_u64)rd32_le(p) | ((dm_u64)rd32_le(p + 4) << 32);
}
static inline void wr32_be(dm_u8 *p, dm_u32 host_v) {
    p[0] = (dm_u8)((host_v >> 24) & 0xFFu);
    p[1] = (dm_u8)((host_v >> 16) & 0xFFu);
    p[2] = (dm_u8)((host_v >> 8) & 0xFFu);
    p[3] = (dm_u8)(host_v & 0xFFu);
}
