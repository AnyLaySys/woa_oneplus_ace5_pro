#pragma once

#define CAM_FRAME_MAP_NATIVE_IOVA 0xff0000000ULL
#define CAM_FRAME_MAP_TABLE_BYTES 172032u

static BOOLEAN CamFrameMapTable(PULONGLONG table,ULONGLONG tablePhysical,ULONGLONG physical,ULONG bytes) {
    if(!table||!tablePhysical||((tablePhysical|physical|bytes)&4095)||!bytes||bytes>16384u*4096u||
       tablePhysical>0xffffffffULL-CAM_FRAME_MAP_TABLE_BYTES||physical>0xfffffffffULL-bytes+1)return FALSE;
    ULONGLONG iova=CAM_FRAME_MAP_NATIVE_IOVA;
    RtlZeroMemory(table,CAM_FRAME_MAP_TABLE_BYTES);
    table[iova>>30]=(tablePhysical+4096)|3;
    for(ULONG page=0;page<bytes/4096;page++) {
        ULONG leaf=page/512;
        table[512+((iova>>21)&511)+leaf]=(tablePhysical+(leaf+2)*4096)|3;
        table[(leaf+2)*512+(page&511)]=(physical+(ULONGLONG)page*4096)|(0xf47u);
    }
    return TRUE;
}

static inline BOOLEAN CamFrameMapPdaf(PULONGLONG table,ULONGLONG tablePhysical,ULONGLONG physical,ULONG bytes) {
    if(!table||!tablePhysical||((tablePhysical|physical|bytes)&4095)||!bytes||bytes>8u*512u*4096u||
       tablePhysical>0xffffffffULL-CAM_FRAME_MAP_TABLE_BYTES||!physical||physical>0xfffffffffULL-bytes+1)return FALSE;
    ULONGLONG iova=(CAM_FRAME_MAP_NATIVE_IOVA)+0x4000000ULL;
    for(ULONG page=0;page<bytes/4096;page++) {
        ULONG leaf=page/512;
        table[512+((iova>>21)&511)+leaf]=(tablePhysical+(leaf+34)*4096)|3;
        table[(leaf+34)*512+(page&511)]=(physical+(ULONGLONG)page*4096)|(0xf47u);
    }
    return TRUE;
}
