#pragma once
#include "video-trace.h"

struct BatchTrace {
 REGHANDLE handle;
 const wchar_t *name;
 LARGE_INTEGER start{};
 explicit BatchTrace(const wchar_t *label):handle(TraceProvider()),name(label){
  if(handle && EventProviderEnabled(handle,5,2))QueryPerformanceCounter(&start);
 }
 ~BatchTrace(){
  if(!start.QuadPart)return;
  LARGE_INTEGER end;
  QueryPerformanceCounter(&end);
  wchar_t line[128];
  swprintf_s(line,L"batch,%lu,%ls,%lld",GetCurrentProcessId(),name,end.QuadPart-start.QuadPart);
  EventWriteString(handle,5,2,line);
 }
};
