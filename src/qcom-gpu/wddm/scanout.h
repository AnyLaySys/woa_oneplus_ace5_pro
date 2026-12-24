#pragma once
#include "../gpu.h"
static inline BOOLEAN A830ScanoutFits(ULONGLONG physical,ULONG pitch,ULONG format,ULONG width,ULONG height,ULONGLONG available) {
    ULONGLONG bytes=(ULONGLONG)pitch*height;
    return physical && physical<=MAXULONG && width && pitch>=(ULONGLONG)width*A830PixelBytes(format) && pitch<=0xffffu &&
        bytes && bytes<=available && bytes-1<=MAXULONG-physical;
}
NTSTATUS A830ScanoutStart(PVOID adapter);
VOID A830ScanoutStop(PVOID adapter);
NTSTATUS A830ScanoutAllocate(PVOID adapter,GPU_BO *buffer,ULONG bytes);
BOOLEAN A830ScanoutFree(PVOID adapter,GPU_BO *buffer);
