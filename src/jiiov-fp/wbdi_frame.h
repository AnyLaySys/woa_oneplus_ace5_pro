#pragma once
#include "raw12.h"
typedef struct {
    ULONG Exposure;
    USHORT Samples[JV_WIDTH*JV_HEIGHT];
} JFP_RAW_FRAME;

static const GUID JfpVendorFormat = {0xddb34be9,0x5f2b,0x4cf4,{0xb4,0x5d,0x71,0x99,0x46,0x80,0x30,0x01}};
static const GUID JfpPanelFormat = {0x6c52c481,0x616c,0x4133,{0x9a,0x65,0x35,0x47,0x1b,0x13,0x94,0xb6}};
typedef struct {
    WINBIO_BIR Bir;
    WINBIO_BIR_HEADER Header;
    GUID Format;
    JFP_RAW_FRAME Frame;
} JFP_VENDOR_BIR;
#define JFP_CAPTURE_SIZE (FIELD_OFFSET(WINBIO_CAPTURE_DATA,CaptureData.Data)+sizeof(JFP_VENDOR_BIR))
