#pragma once
#include <windows.h>
#include <winioctl.h>
#if __has_include("qcom_gpu_uapi.h")
#include "qcom_gpu_uapi.h"
#else
#include "../uapi.h"
#endif

static inline int a830_ioctl(HANDLE handle, DWORD code, const void *input, DWORD input_size, void *output, DWORD output_size) {
   DWORD bytes;
   return DeviceIoControl(handle,code,(void *)input,input_size,output,output_size,&bytes,NULL)!=FALSE;
}
static inline bool a830_allocate_buffer(HANDLE handle,uint32_t bytes,bool cached,GPU_ALLOCATION *allocation) {
   if(!bytes || bytes>GPU_MAX_BUFFER_SIZE)return false;
   DWORD code=cached?GPU_IOCTL_ALLOC_CACHED:GPU_IOCTL_ALLOC;
   return a830_ioctl(handle,code,&bytes,sizeof(bytes),allocation,sizeof(*allocation))!=0;
}
static inline bool a830_allocate_device_buffer(HANDLE handle,uint32_t bytes,GPU_ALLOCATION *allocation) {
   if(!bytes || bytes>GPU_MAX_BUFFER_SIZE)return false;
   return a830_ioctl(handle,GPU_IOCTL_ALLOC_DEVICE,&bytes,sizeof(bytes),allocation,sizeof(*allocation))!=0;
}
static inline bool a830_map_buffer(HANDLE handle,uint32_t id,void **map) {
   uint64_t address=0;
   if(!id || !map || !a830_ioctl(handle,GPU_IOCTL_MAP,&id,sizeof(id),&address,sizeof(address)) || !address)return false;
   *map=(void *)(uintptr_t)address;
   return true;
}
static inline bool a830_release_buffer(HANDLE handle,uint32_t id) {
   DWORD code=(id&0x80000000u)?GPU_IOCTL_SHARED_RELEASE:GPU_IOCTL_FREE;
   return a830_ioctl(handle,code,&id,sizeof(id),nullptr,0)!=0;
}
