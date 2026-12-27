#pragma once
#include <evntprov.h>
#include <stdio.h>

inline REGHANDLE TraceProvider() {
 struct Provider {
  REGHANDLE handle=0;
  Provider(){
   const GUID id={0x0351ae71,0x23a3,0x4ac9,{0xb2,0xe6,0x10,0x23,0x34,0x45,0x51,0x72}};
   EventRegister(&id,nullptr,nullptr,&handle);
  }
  ~Provider(){if(handle)EventUnregister(handle);}
 };
 static Provider provider;
 return provider.handle;
}
inline void VideoTrace(const wchar_t *event,UINT type,UINT width,UINT height,UINT value) {
 REGHANDLE handle=TraceProvider();
 if(!handle || !EventProviderEnabled(handle,5,1))return;
 wchar_t line[128];
 swprintf_s(line,L"video,%lu,%ls,%u,%u,%u,%u",GetCurrentProcessId(),event,type,width,height,value);
 EventWriteString(handle,5,1,line);
}
