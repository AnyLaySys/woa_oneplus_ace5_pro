#pragma once
#include <d3dkmthk.h>
static HRESULT Kernel(NTSTATUS status){return status<0?HRESULT_FROM_NT(status):S_OK;}
static HRESULT Io(HANDLE handle,DWORD code,const void *input=nullptr,DWORD size=0,void *output=nullptr,DWORD capacity=0) {
 DWORD used=0;return DeviceIoControl(handle,code,const_cast<void *>(input),size,output,capacity,&used,nullptr)?S_OK:HRESULT_FROM_WIN32(GetLastError());
}
