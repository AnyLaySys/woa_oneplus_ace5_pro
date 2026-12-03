#pragma once

#define CAM_FRAME_MAP_IOVA 0x10000000ULL
#define CAM_FRAME_MAP_NATIVE_IOVA 0xff0000000ULL
#define CAM_FRAME_MAP_TABLE_BYTES 139264u

static BOOLEAN CamFrameMapTableAddressPolicy(PULONGLONG table,ULONGLONG tablePhysical,ULONGLONG physical,ULONG bytes,BOOLEAN cached,BOOLEAN native) {
    if((cached!=TRUE&&cached!=FALSE)||(native!=TRUE&&native!=FALSE)||(native&&!cached)||
       !table||!tablePhysical||((tablePhysical|physical|bytes)&4095)||!bytes||bytes>16384u*4096u||
       tablePhysical>0xffffffffULL-CAM_FRAME_MAP_TABLE_BYTES||physical>0xfffffffffULL-bytes+1)return FALSE;
    ULONGLONG iova=native?CAM_FRAME_MAP_NATIVE_IOVA:CAM_FRAME_MAP_IOVA;
    RtlZeroMemory(table,CAM_FRAME_MAP_TABLE_BYTES);
    table[iova>>30]=(tablePhysical+4096)|3;
    for(ULONG page=0;page<bytes/4096;page++) {
        ULONG leaf=page/512;
        table[512+((iova>>21)&511)+leaf]=(tablePhysical+(leaf+2)*4096)|3;
        table[(leaf+2)*512+(page&511)]=(physical+(ULONGLONG)page*4096)|(native?0xf47u:cached?0xe47u:0xe43u);
    }
    return TRUE;
}

static BOOLEAN CamFrameMapTablePolicy(PULONGLONG table,ULONGLONG tablePhysical,ULONGLONG physical,ULONG bytes,BOOLEAN cached) {
    return CamFrameMapTableAddressPolicy(table,tablePhysical,physical,bytes,cached,FALSE);
}

static BOOLEAN CamFrameMapTable(PULONGLONG table,ULONGLONG tablePhysical,ULONGLONG physical,ULONG bytes) {
    return CamFrameMapTablePolicy(table,tablePhysical,physical,bytes,FALSE);
}

/* The owned context has MAIR0={normal NC,normal WBWA}. Native sun camera
   dma-coherent/force_cache_allocs requires cached CPU and device mappings. */
static inline BOOLEAN CamFrameMapCoherentReady(ULONG leaf,ULONG mair,ULONG cpuAttribute) {
    return leaf==0xe47u&&((mair>>8)&255)==255&&cpuAttribute==255;
}

static inline BOOLEAN CamFrameMapNativeReady(ULONG leaf,ULONG mair,ULONG cpuAttribute) {
    return leaf==0xf47u&&mair==0xf404ff44u&&cpuAttribute==255;
}
