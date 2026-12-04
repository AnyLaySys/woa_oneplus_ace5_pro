#pragma once
#include "uapi.h"

/* A marked slot keeps its original BO/import and cannot be reallocated until
   both prepared-command ownership and the captured hardware fence retire. */
typedef struct {
    GPU_U32 Buffers[GPU_MAX_BUFFERS/32],Imports[GPU_MAX_BUFFERS/32];
    GPU_U64 Fence;
    unsigned Pending;
} GPU_DEFERRED_FREE;

static inline int GpuIsDeferred(const GPU_DEFERRED_FREE *state,unsigned slot,int imported) {
    return slot<GPU_MAX_BUFFERS && ((imported?state->Imports:state->Buffers)[slot/32]&(1u<<(slot%32)))!=0;
}
static inline void GpuClearDeferred(GPU_DEFERRED_FREE *state,unsigned slot,int imported) {
    GPU_U32 *bits=imported?state->Imports:state->Buffers;
    if(bits[slot/32]&(1u<<(slot%32))){bits[slot/32]&=~(1u<<(slot%32));state->Pending--;}
}
static inline int GpuDeferFree(GPU_DEFERRED_FREE *state,unsigned slot,int imported,GPU_U64 fence) {
    if(slot>=GPU_MAX_BUFFERS)return 0;
    GPU_U32 *pending=imported?state->Imports:state->Buffers;
    GPU_U32 bit=1u<<(slot%32);if(pending[slot/32]&bit)return 0;
    pending[slot/32]|=bit;state->Pending++;if(state->Fence<fence)state->Fence=fence;return 1;
}
static inline int GpuDeferredReady(const GPU_DEFERRED_FREE *state,unsigned pendingRefs,int online,int completionMapped,GPU_U64 completed) {
    return state->Pending && !pendingRefs && (!online || (completionMapped && completed>=state->Fence));
}
