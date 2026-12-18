#pragma once
#define NOMINMAX
#include <windows.h>
#include <winbio.h>
#define ARGUMENT_PRESENT(a) ((a)!=nullptr)
#include <winbio_adapter.h>
#include <winbio_ioctl.h>
#include "../wbdi_frame.h"
#include <stdio.h>
using Pipe=PWINBIO_PIPELINE;
static constexpr GUID EngineId={0xf9873d13,0x327f,0x4851,{0x83,0xcd,0x56,0x68,0x93,0xea,0x04,0x75}};
inline HRESULT WINAPI Control(Pipe,ULONG,PUCHAR,SIZE_T,PUCHAR,SIZE_T,PSIZE_T,PULONG){return E_NOTIMPL;}

inline bool ValidHeader(const JFP_VENDOR_BIR &b,BYTE purpose){
    return b.Format==JfpVendorFormat && b.Header.Purpose==purpose &&
        b.Header.DataFlags==WINBIO_DATA_FLAG_RAW && b.Header.Type==WINBIO_TYPE_FINGERPRINT &&
        b.Bir.HeaderBlock.Offset==offsetof(JFP_VENDOR_BIR,Header) && b.Bir.HeaderBlock.Size==sizeof(b.Header) &&
        b.Bir.VendorDataBlock.Offset==offsetof(JFP_VENDOR_BIR,Format) &&
        b.Bir.VendorDataBlock.Size==sizeof(b)-offsetof(JFP_VENDOR_BIR,Format);
}
