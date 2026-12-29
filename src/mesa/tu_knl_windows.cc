#include "a830_windows.h"
#include "util/os_time.h"
#include <cfgmgr32.h>
#include <new>
#include "tu_device.h"
#include "tu_image.h"
#include "a830_surface.h"
#include "tu_knl.h"
#include "vk_sync_timeline.h"
#include "vk_fence.h"
#include "vk_semaphore.h"
#include "tu_wsi_windows.h"
static thread_local const A830_HOST *current_host;
static thread_local windows_context **context_sink;
void tu_windows_capture_context(windows_context **sink){context_sink=sink;}
extern "C" __declspec(dllexport) void WINAPI A830SetHost(const A830_HOST *host){current_host=host;}

struct windows_waiter { windows_waiter *next; HANDLE event; };
struct windows_sync { vk_sync base; SRWLOCK lock; CONDITION_VARIABLE changed; windows_context *ctx; uint64_t fence; bool signaled; windows_waiter *waiters; };
static void sync_notify(windows_sync *s) {
   WakeAllConditionVariable(&s->changed);
   for(auto waiter=s->waiters;waiter;waiter=waiter->next)SetEvent(waiter->event);
}
static VkResult sync_init(vk_device *,vk_sync *sync,uint64_t value) {
   auto s=(windows_sync *)sync;s->ctx=nullptr;s->fence=0;InitializeSRWLock(&s->lock);
   InitializeConditionVariable(&s->changed);s->signaled=value!=0;s->waiters=nullptr;
   return VK_SUCCESS;
}
static void sync_finish(vk_device *,vk_sync *) {}
static VkResult sync_signal(vk_device *,vk_sync *sync,uint64_t) {
   auto s=(windows_sync *)sync;AcquireSRWLockExclusive(&s->lock);s->ctx=nullptr;s->fence=0;
   s->signaled=true;sync_notify(s);ReleaseSRWLockExclusive(&s->lock);return VK_SUCCESS;
}
static VkResult sync_reset(vk_device *,vk_sync *sync) {
   auto s=(windows_sync *)sync;AcquireSRWLockExclusive(&s->lock);s->ctx=nullptr;s->fence=0;
   s->signaled=false;ReleaseSRWLockExclusive(&s->lock);return VK_SUCCESS;
}
static VkResult sync_move(vk_device *,vk_sync *dst,vk_sync *src) {
   auto d=(windows_sync *)dst;auto s=(windows_sync *)src;
   if(d==s)return VK_SUCCESS;
   auto first=(uintptr_t)d<(uintptr_t)s?d:s;auto second=first==d?s:d;
   AcquireSRWLockExclusive(&first->lock);AcquireSRWLockExclusive(&second->lock);
   d->ctx=s->ctx;d->fence=s->fence;d->signaled=s->signaled;
   s->ctx=nullptr;s->fence=0;s->signaled=false;
   sync_notify(d);
   ReleaseSRWLockExclusive(&second->lock);ReleaseSRWLockExclusive(&first->lock);return VK_SUCCESS;
}
static VkResult sync_wait(vk_device *,vk_sync *sync,uint64_t,vk_sync_wait_flags flags,uint64_t deadline) {
   auto s=(windows_sync *)sync;
   for(;;) {
      AcquireSRWLockShared(&s->lock);auto ctx=s->ctx;uint64_t fence=s->fence;
      if(ctx || s->signaled) {
         ReleaseSRWLockShared(&s->lock);
         return ctx && !(flags&VK_SYNC_WAIT_PENDING)?(VkResult)a830_context_wait_until(ctx,fence,deadline,os_time_get_nano):VK_SUCCESS;
      }
      if(!deadline){ReleaseSRWLockShared(&s->lock);return VK_TIMEOUT;}
      DWORD ms=INFINITE;
      if(deadline!=UINT64_MAX) {
         uint64_t now=os_time_get_nano();
         if(now>=deadline){ReleaseSRWLockShared(&s->lock);return VK_TIMEOUT;}
         ms=(DWORD)MIN2((deadline-now+999999)/1000000,(uint64_t)INFINITE-1);
      }
      BOOL ok=SleepConditionVariableSRW(&s->changed,&s->lock,ms,CONDITION_VARIABLE_LOCKMODE_SHARED);
      DWORD error=ok?ERROR_SUCCESS:GetLastError();ReleaseSRWLockShared(&s->lock);
      if(!ok && error!=ERROR_TIMEOUT)return VK_ERROR_DEVICE_LOST;
   }
}
static void sync_point(windows_sync *sync,windows_context *ctx,uint64_t fence) {
   AcquireSRWLockExclusive(&sync->lock);sync->ctx=ctx;sync->fence=fence;sync->signaled=false;
   sync_notify(sync);ReleaseSRWLockExclusive(&sync->lock);
}
static VkResult sync_probe(vk_device *dev,uint32_t count,const struct vk_sync_wait *waits,vk_sync_wait_flags flags) {
   struct snapshot { windows_context *ctx; uint64_t completed; int status; } local[16],*snapshots=local;
   unsigned ready=0,contexts=0;
   auto finish=[&](VkResult result){if(snapshots!=local)vk_free(&dev->alloc,snapshots);return result;};
   for(unsigned i=0;i<count;i++) {
      auto sync=(windows_sync *)waits[i].sync;
      AcquireSRWLockShared(&sync->lock);auto ctx=sync->ctx;uint64_t fence=sync->fence;bool signaled=sync->signaled;ReleaseSRWLockShared(&sync->lock);
      bool complete=signaled || (ctx && (flags&VK_SYNC_WAIT_PENDING));
      if(ctx && !(flags&VK_SYNC_WAIT_PENDING)) {
         unsigned at=0;while(at<contexts && snapshots[at].ctx!=ctx)at++;
         if(at==contexts) {
            if(contexts==ARRAY_SIZE(local) && snapshots==local) {
               auto allocated=(snapshot *)vk_alloc(&dev->alloc,(size_t)count*sizeof(snapshot),8,VK_SYSTEM_ALLOCATION_SCOPE_COMMAND);
               if(!allocated)return finish(VK_ERROR_OUT_OF_HOST_MEMORY);
               memcpy(allocated,local,sizeof(local));snapshots=allocated;
            }
            snapshots[at].ctx=ctx;snapshots[at].status=a830_context_completed(ctx,&snapshots[at].completed);contexts++;
         }
         if(snapshots[at].status)return finish((VkResult)snapshots[at].status);
         complete=snapshots[at].completed>=fence;
      }
      if(complete){if(flags&VK_SYNC_WAIT_ANY)return finish(VK_SUCCESS);ready++;}
   }
   return finish(ready==count?VK_SUCCESS:VK_TIMEOUT);
}
static VkResult sync_wait_many(vk_device *dev,uint32_t count,const struct vk_sync_wait *waits,vk_sync_wait_flags flags,uint64_t deadline) {
   VkResult result=sync_probe(dev,count,waits,flags);
   if(result!=VK_TIMEOUT || !deadline)return result;
   windows_context *common=nullptr;uint64_t value=(flags&VK_SYNC_WAIT_ANY)?UINT64_MAX:0;bool shared=true;
   for(unsigned i=0;i<count;i++) {
      auto s=(windows_sync *)waits[i].sync;AcquireSRWLockShared(&s->lock);
      if(s->ctx) {
         if(common && common!=s->ctx)shared=false;
         common=s->ctx;value=(flags&VK_SYNC_WAIT_ANY)?MIN2(value,s->fence):MAX2(value,s->fence);
      } else if(!s->signaled)shared=false;
      else if(flags&VK_SYNC_WAIT_ANY){ReleaseSRWLockShared(&s->lock);return VK_SUCCESS;}
      ReleaseSRWLockShared(&s->lock);
   }
   if(shared && common && !(flags&VK_SYNC_WAIT_PENDING))return (VkResult)a830_context_wait_until(common,value,deadline,os_time_get_nano);
   windows_waiter local[16],*registrations=local;
   if(count>ARRAY_SIZE(local)){
      registrations=(windows_waiter *)vk_alloc(&dev->alloc,(size_t)count*sizeof(windows_waiter),8,VK_SYSTEM_ALLOCATION_SCOPE_COMMAND);
      if(!registrations)return VK_ERROR_OUT_OF_HOST_MEMORY;
   }
   HANDLE changed=CreateEventW(nullptr,TRUE,FALSE,nullptr);
   if(!changed){if(registrations!=local)vk_free(&dev->alloc,registrations);return VK_ERROR_OUT_OF_HOST_MEMORY;}
   for(unsigned i=0;i<count;i++) {
      auto s=(windows_sync *)waits[i].sync;AcquireSRWLockExclusive(&s->lock);
      registrations[i]={s->waiters,changed};s->waiters=&registrations[i];ReleaseSRWLockExclusive(&s->lock);
   }
   for(;;) {
      struct {
         windows_context *ctx;
         uint64_t fence;
      } contexts[MAXIMUM_WAIT_OBJECTS-1];
      HANDLE events[MAXIMUM_WAIT_OBJECTS];events[0]=changed;
      DWORD context_count=0;
      bool overflow=false;
      ResetEvent(changed);
      if(!(flags&VK_SYNC_WAIT_PENDING))for(unsigned i=0;i<count;i++) {
         auto s=(windows_sync *)waits[i].sync;
         AcquireSRWLockShared(&s->lock);
         auto ctx=s->ctx;uint64_t fence=s->fence;
         ReleaseSRWLockShared(&s->lock);
         if(!ctx || a830_context_status(ctx,fence)!=1)continue;
         DWORD at=0;while(at<context_count && contexts[at].ctx!=ctx)at++;
         if(at<context_count)contexts[at].fence=MIN2(contexts[at].fence,fence);
         else if(context_count<ARRAY_SIZE(contexts)){
            contexts[context_count].ctx=ctx;
            contexts[context_count++].fence=fence;
         } else overflow=true;
      }
      for(DWORD i=0;i<context_count;i++) {
         auto &context=contexts[i];
         events[i+1]=context.ctx->completion;
         a830_arm_completion(context.ctx,context.fence);
      }
      result=sync_probe(dev,count,waits,flags);
      DWORD status=WAIT_TIMEOUT;
      uint64_t now=os_time_get_nano();
      if(result==VK_TIMEOUT && (deadline==UINT64_MAX || now<deadline)) {
         DWORD ms=(context_count || overflow)?10:INFINITE;
         if(deadline!=UINT64_MAX) {
            uint64_t remaining=deadline-now;
            ms=(DWORD)MIN2(remaining/1000000+(remaining%1000000!=0),(uint64_t)ms);
         }
         status=WaitForMultipleObjects(context_count+1,events,FALSE,ms);
      }
      for(DWORD i=0;i<context_count;i++)a830_disarm_completion(contexts[i].ctx);
      if(status==WAIT_FAILED){result=VK_ERROR_DEVICE_LOST;break;}
      if(result!=VK_TIMEOUT || (deadline!=UINT64_MAX && now>=deadline))break;
   }
   for(unsigned i=0;i<count;i++) {
      auto s=(windows_sync *)waits[i].sync;AcquireSRWLockExclusive(&s->lock);
      auto link=&s->waiters;while(*link && *link!=&registrations[i])link=&(*link)->next;
      if(*link)*link=(*link)->next;ReleaseSRWLockExclusive(&s->lock);
   }
   CloseHandle(changed);if(registrations!=local)vk_free(&dev->alloc,registrations);return result;
}
static const vk_sync_type windows_sync_type={
   .size=sizeof(windows_sync),
   .features=(vk_sync_features)(VK_SYNC_FEATURE_BINARY|VK_SYNC_FEATURE_GPU_WAIT|VK_SYNC_FEATURE_GPU_MULTI_WAIT|VK_SYNC_FEATURE_CPU_WAIT|VK_SYNC_FEATURE_CPU_RESET|VK_SYNC_FEATURE_CPU_SIGNAL|VK_SYNC_FEATURE_WAIT_PENDING|VK_SYNC_FEATURE_WAIT_ANY),
   .init=sync_init,.finish=sync_finish,.signal=sync_signal,.reset=sync_reset,.move=sync_move,.wait=sync_wait,.wait_many=sync_wait_many,
};

VkResult tu_windows_wsi_signal_acquire(VkDevice handle,uint64_t acquired,VkSemaphore semaphore,VkFence ready) {
   VK_FROM_HANDLE(tu_device, dev, handle);
   auto ctx=(windows_context *)dev->windows_context;
   if(!ctx || !acquired)return vk_device_set_lost(&dev->vk,nullptr);
   if(acquired==UINT64_MAX) {
      if(semaphore){VK_FROM_HANDLE(vk_semaphore, sem, semaphore);vk_semaphore_reset_temporary(&dev->vk,sem);sync_signal(&dev->vk,&sem->permanent,0);}
      if(ready){VK_FROM_HANDLE(vk_fence, fence, ready);vk_fence_reset_temporary(&dev->vk,fence);sync_signal(&dev->vk,&fence->permanent,0);}
      return VK_SUCCESS;
   }
   if(semaphore) {
      VK_FROM_HANDLE(vk_semaphore, sem, semaphore);vk_semaphore_reset_temporary(&dev->vk,sem);
      sync_point((windows_sync *)&sem->permanent,ctx,acquired);
   }
   if(ready) {
      VK_FROM_HANDLE(vk_fence, fence, ready);vk_fence_reset_temporary(&dev->vk,fence);
      sync_point((windows_sync *)&fence->permanent,ctx,acquired);
   }
   return VK_SUCCESS;
}

static VkResult device_init(tu_device *dev) {
   dev->fd=-1;
   if(!DuplicateHandle(GetCurrentProcess(),dev->physical_device->windows_handle,GetCurrentProcess(),&dev->windows_handle,0,FALSE,DUPLICATE_SAME_ACCESS))
      return VK_ERROR_INITIALIZATION_FAILED;
   dev->windows_context=a830_context_new(dev->windows_handle,current_host);
   if(dev->windows_context) {
      if(context_sink && current_host)*context_sink=(windows_context *)dev->windows_context;
      return VK_SUCCESS;
   }
   CloseHandle(dev->windows_handle);dev->windows_handle=nullptr;return VK_ERROR_INITIALIZATION_FAILED;
}
static void device_finish(tu_device *dev);
static int gpu_timestamp(tu_device *,uint64_t *) { return -1; }
static int suspend_count(tu_device *dev,uint64_t *value) {
   uint32_t count;
   if(!a830_ioctl(dev->windows_handle,GPU_IOCTL_SUSPEND_COUNT,nullptr,0,&count,sizeof(count)))return -1;
   *value=count;
   return 0;
}
static VkResult check_status(tu_device *dev) {
   return a830_context_status((windows_context *)dev->windows_context,0)==0?VK_SUCCESS:vk_device_set_lost(&dev->vk,nullptr);
}
static int queue_new(tu_device *,tu_queue *queue) { queue->msm_queue_id=(queue->vk.queue_family_index<<16)+queue->vk.index_in_family+1;return 0; }

static VkResult bo_init(tu_device *dev,vk_object_base *base,tu_bo **out,uint64_t size,uint64_t,uint64_t iova,VkMemoryPropertyFlags properties,tu_bo_alloc_flags,tu_sparse_vma *,const char *name) {
   if(!size || size>(iova?GPU_MAX_SHARED_SIZE:GPU_MAX_BUFFER_SIZE) || (iova && (iova<A830_SHARED_BASE || iova>=A830_SHARED_END || size>A830_SHARED_END-iova)))return VK_ERROR_OUT_OF_DEVICE_MEMORY;
   auto bo=(tu_bo *)vk_zalloc(&dev->vk.alloc,sizeof(tu_bo),8,VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if(!bo)return VK_ERROR_OUT_OF_HOST_MEMORY;
   if(iova) {
      GPU_SHARED_IMPORT import={iova,size};ULONG handle=0;
      if(!a830_ioctl(dev->windows_handle,GPU_IOCTL_SHARED_RETAIN,&import,sizeof(import),&handle,sizeof(handle))){vk_free(&dev->vk.alloc,bo);return VK_ERROR_INVALID_EXTERNAL_HANDLE;}
      bo->gem_handle=handle;
      bo->size=size;bo->iova=iova;bo->refcnt=1;bo->base=base;
      bo->never_unmap=true;*out=bo;return VK_SUCCESS;
   }
   uint32_t bytes=(uint32_t)size;
   GPU_ALLOCATION allocation;
   bool hostVisible=(properties&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)!=0;
   bool allocated=hostVisible?
      a830_allocate_buffer(dev->windows_handle,bytes,(properties&VK_MEMORY_PROPERTY_HOST_CACHED_BIT)!=0,&allocation):
      a830_allocate_device_buffer(dev->windows_handle,bytes,&allocation);
   if(!allocated) {
      vk_free(&dev->vk.alloc,bo);return VK_ERROR_OUT_OF_DEVICE_MEMORY;
   }
   bo->gem_handle=allocation.Handle;bo->size=allocation.Size;bo->iova=allocation.Address;
   bo->map=(void *)(uintptr_t)allocation.Map;bo->refcnt=1;bo->never_unmap=true;
   bo->base=base;bo->unique_id=bo->gem_handle;
   *out=bo;
   return VK_SUCCESS;
}
VkResult tu_windows_alloc_external(tu_device *dev, tu_device_memory *mem,
                                   const VkMemoryAllocateInfo *info)
{
   const auto *import = vk_find_struct_const(info->pNext, IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR);
   const auto *export_info = vk_find_struct_const(info->pNext, EXPORT_MEMORY_WIN32_HANDLE_INFO_KHR);
   const auto *replay = vk_find_struct_const(info->pNext, MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO);
   if (replay && replay->opaqueCaptureAddress)
      return VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS;
   if (info->allocationSize > GPU_MAX_SHARED_SIZE)
      return VK_ERROR_OUT_OF_DEVICE_MEMORY;
   const uint32_t size = align64(info->allocationSize, 4096);

   HANDLE section = nullptr;
   HANDLE process = GetCurrentProcess();
   if (import && import->handleType) {
      if (import->handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT)
         return VK_ERROR_INVALID_EXTERNAL_HANDLE;
      if (import->name)
         section = OpenFileMappingW(FILE_MAP_WRITE, FALSE, import->name);
      else
         DuplicateHandle(process, import->handle, process, &section, 0, FALSE, DUPLICATE_SAME_ACCESS);
   } else {
      section = CreateFileMappingW(INVALID_HANDLE_VALUE,
         export_info ? const_cast<SECURITY_ATTRIBUTES *>(export_info->pAttributes) : nullptr,
         PAGE_READWRITE, 0, size, export_info ? export_info->name : nullptr);
      if (section && GetLastError() == ERROR_ALREADY_EXISTS) {
         CloseHandle(section);
         return VK_ERROR_INVALID_EXTERNAL_HANDLE;
      }
   }
   if (!section)
      return import ? VK_ERROR_INVALID_EXTERNAL_HANDLE : VK_ERROR_OUT_OF_HOST_MEMORY;

   void *map = MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, size);
   if (!map) {
      CloseHandle(section);
      return import ? VK_ERROR_INVALID_EXTERNAL_HANDLE : VK_ERROR_MEMORY_MAP_FAILED;
   }

   auto bo = (tu_bo *)vk_zalloc(&dev->vk.alloc, sizeof(tu_bo), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   const GPU_PIN pin = {(uintptr_t)map, size};
   GPU_ALLOCATION allocation;
   if (!bo || !a830_ioctl(dev->windows_handle, GPU_IOCTL_PIN, &pin, sizeof(pin),
                          &allocation, sizeof(allocation))) {
      UnmapViewOfFile(map);
      CloseHandle(section);
      vk_free(&dev->vk.alloc, bo);
      return bo ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_ERROR_OUT_OF_HOST_MEMORY;
   }
   bo->gem_handle = allocation.Handle;
   bo->size = allocation.Size;
   bo->iova = allocation.Address;
   bo->map = map;
   bo->refcnt = 1;
   bo->never_unmap = true;
   bo->base = &mem->vk.base;
   bo->unique_id = bo->gem_handle;
   bo->windows_section = section;
   bo->windows_export_access = export_info ? export_info->dwAccess : 0;
   mem->bo = bo;
   return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
tu_GetMemoryWin32HandleKHR(VkDevice device, const VkMemoryGetWin32HandleInfoKHR *info,
                           HANDLE *out)
{
   VK_FROM_HANDLE(tu_device_memory, mem, info->memory);
   if (info->handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT ||
       !(mem->vk.export_handle_types & info->handleType) || !mem->bo->windows_section)
      return VK_ERROR_INVALID_EXTERNAL_HANDLE;

   HANDLE process = GetCurrentProcess();
   DWORD access = mem->bo->windows_export_access;
   return DuplicateHandle(process, mem->bo->windows_section, process, out, access,
                          FALSE, access ? 0 : DUPLICATE_SAME_ACCESS) ?
      VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
}

VKAPI_ATTR VkResult VKAPI_CALL
tu_GetMemoryWin32HandlePropertiesKHR(VkDevice device, VkExternalMemoryHandleTypeFlagBits type,
                                     HANDLE section, VkMemoryWin32HandlePropertiesKHR *properties)
{
   VK_FROM_HANDLE(tu_device, dev, device);
   if (type != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT)
      return VK_ERROR_INVALID_EXTERNAL_HANDLE;
   void *map = MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, 1);
   if (!map)
      return VK_ERROR_INVALID_EXTERNAL_HANDLE;
   UnmapViewOfFile(map);
   properties->memoryTypeBits = BITFIELD_MASK(dev->physical_device->memory.non_lazy_type_count);
   return VK_SUCCESS;
}

static VkResult bo_map(tu_device *dev,tu_bo *bo,void *placed) {
   if(placed)return VK_ERROR_MEMORY_MAP_FAILED;
   if(bo->map)return VK_SUCCESS;
   if(!bo->gem_handle)return VK_ERROR_MEMORY_MAP_FAILED;
   return a830_map_buffer(dev->windows_handle,bo->gem_handle,&bo->map)?VK_SUCCESS:VK_ERROR_MEMORY_MAP_FAILED;
}
void tu_windows_bo_sync_cache(tu_device *,tu_bo *bo,VkDeviceSize,VkDeviceSize,tu_mem_sync_op) {
   if(bo->cached_non_coherent)MemoryBarrier();
}
static void bo_finish(tu_device *dev,tu_bo *bo) {
   if(!p_atomic_dec_zero(&bo->refcnt))return;
   if(bo->gem_handle)a830_release_buffer(dev->windows_handle,bo->gem_handle);
   if(bo->windows_section) {
      UnmapViewOfFile(bo->map);
      CloseHandle(bo->windows_section);
   }
   vk_free(&dev->vk.alloc,bo);
}
static VkResult bo_import(tu_device *,tu_bo **,uint64_t,uint64_t,tu_bo_alloc_flags,int) { return VK_ERROR_INVALID_EXTERNAL_HANDLE; }
static int bo_export(tu_device *,tu_bo *) { return -1; }
static VkResult bo_lazy(tu_device *,tu_bo *) { return VK_ERROR_FEATURE_NOT_PRESENT; }
static int metadata_get(tu_device *,tu_bo *,void *,uint32_t) { return -1; }

struct windows_submit { util_dynarray entries,binds; windows_submit *next; bool failed; };
static void *submit_create(tu_device *dev) {
   auto ctx=(windows_context *)dev->windows_context;
   AcquireSRWLockExclusive(&ctx->submit_lock);
   auto data=(windows_submit *)ctx->submit_free;
   if(data)ctx->submit_free=data->next;
   ReleaseSRWLockExclusive(&ctx->submit_lock);
   if(!data) {
      data=new(std::nothrow) windows_submit;
      if(data){util_dynarray_init(&data->entries,nullptr);util_dynarray_init(&data->binds,nullptr);}
   }
   if(data)data->failed=false;return data;
}
static void submit_finish(tu_device *dev,void *data) {
   auto ctx=(windows_context *)dev->windows_context;auto submit=(windows_submit *)data;
   util_dynarray_clear(&submit->entries);util_dynarray_clear(&submit->binds);
   AcquireSRWLockExclusive(&ctx->submit_lock);
   submit->next=(windows_submit *)ctx->submit_free;ctx->submit_free=submit;
   ReleaseSRWLockExclusive(&ctx->submit_lock);
}
static void device_finish(tu_device *dev) {
   tu_windows_wsi_finish(dev);
   auto ctx=(windows_context *)dev->windows_context;
   for(auto submit=(windows_submit *)ctx->submit_free;submit;) {
      auto next=submit->next;util_dynarray_fini(&submit->entries);util_dynarray_fini(&submit->binds);delete submit;submit=next;
   }
   a830_context_finish(ctx);CloseHandle(dev->windows_handle);
}
static void submit_entries(tu_device *,void *data,tu_cs_entry *entries,unsigned count) {
   auto submit=(windows_submit *)data;
   if(!count || submit->failed)return;
   auto output=(GPU_SUBMIT *)util_dynarray_grow(&submit->entries,GPU_SUBMIT,count);
   if(!output){submit->failed=true;return;}
   for(unsigned i=0;i<count;i++) {
      output[i]={entries[i].bo->gem_handle,entries[i].offset,entries[i].size/4,0};
   }
}
static void submit_bind(tu_device *,void *data,tu_sparse_vma *vma,uint64_t offset,tu_bo *bo,uint64_t bo_offset,uint64_t size) {
   auto submit=(windows_submit *)data;if(submit->failed)return;
   auto bind=(GPU_VA_BIND *)util_dynarray_grow(&submit->binds,GPU_VA_BIND,1);
   if(!bind){submit->failed=true;return;}
   *bind={vma->kgsl.virtual_bo->gem_handle,bo?bo->gem_handle:0,offset,bo_offset,size};
}
static VkResult sparse_init(tu_device *dev,vk_object_base *base,tu_sparse_vma *vma,uint64_t *iova,tu_sparse_vma_flags flags,uint64_t size,uint64_t,uint64_t address) {
   auto bo=(tu_bo *)vk_zalloc(&dev->vk.alloc,sizeof(tu_bo),8,VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);if(!bo)return VK_ERROR_OUT_OF_HOST_MEMORY;
   GPU_VA_RESERVE request={address,size,(flags&TU_SPARSE_VMA_MAP_ZERO)?1u:0u,0};GPU_VA_ALLOCATION allocation;
   if(!a830_ioctl(dev->windows_handle,GPU_IOCTL_VA_RESERVE,&request,sizeof(request),&allocation,sizeof(allocation))){vk_free(&dev->vk.alloc,bo);return VK_ERROR_OUT_OF_DEVICE_MEMORY;}
   bo->gem_handle=allocation.Handle;bo->size=allocation.Size;bo->iova=allocation.Address;bo->refcnt=1;bo->base=base;
   vma->kgsl.virtual_bo=bo;*iova=bo->iova;return VK_SUCCESS;
}
static void sparse_finish(tu_device *dev,tu_sparse_vma *vma) {
   auto bo=vma->kgsl.virtual_bo;
   a830_ioctl(dev->windows_handle,GPU_IOCTL_VA_RELEASE,&bo->gem_handle,sizeof(bo->gem_handle),nullptr,0);
   vk_free(&dev->vk.alloc,bo);
}

VkResult tu_windows_submit_streams(tu_queue *queue,const tu_cs &draw,const tu_cs *tune,uint64_t *fence) {
   auto dev=queue->device;
   auto ctx=static_cast<windows_context *>(dev->windows_context);
   if(!ctx || !ctx->page)return VK_ERROR_DEVICE_LOST;
   unsigned extra=tune?tune->entry_count:0;
   if(extra>UINT_MAX-draw.entry_count)return VK_ERROR_OUT_OF_HOST_MEMORY;
   auto fill=[&](GPU_SUBMIT *out,unsigned first,unsigned length) {
      while(length) {
         bool main=first<draw.entry_count;
         const tu_cs &stream=main?draw:*tune;
         unsigned offset=main?first:first-draw.entry_count;
         unsigned n=MIN2(length,stream.entry_count-offset);
         for(unsigned i=0;i<n;i++) {
            const auto &entry=stream.entries[offset+i];
            out[i]={entry.bo->gem_handle,entry.offset,entry.size/4,0};
         }
         out+=n;first+=n;length-=n;
      }
   };
   int result=a830_submit_batches(ctx,draw.entry_count+extra,fence,fill);
   queue->fence=static_cast<uint32_t>(*fence);
   return result==0?VK_SUCCESS:vk_device_set_lost(&dev->vk,nullptr);
}
extern "C" __declspec(dllexport) bool VKAPI_CALL A830ImageSurface(VkImage handle, A830Surface *surface) {
   VK_FROM_HANDLE(tu_image, image, handle);
   if (!image || !surface || image->vk.image_type != VK_IMAGE_TYPE_2D ||
       image->vk.samples != VK_SAMPLE_COUNT_1_BIT || image->vk.array_layers != 1 ||
       image->vk.mip_levels != 1 || (image->vk.format != VK_FORMAT_R8G8B8A8_UNORM &&
       image->vk.format != VK_FORMAT_B8G8R8A8_UNORM &&
       image->vk.format != VK_FORMAT_R8_UNORM && image->vk.format != VK_FORMAT_A8_UNORM_KHR &&
       image->vk.format != VK_FORMAT_R5G6B5_UNORM_PACK16)) return false;
   const auto *layout = &image->layout[0];
   bool flags = fdl_ubwc_enabled(layout, 0);
   *surface = {image->iova + fdl_surface_offset(layout, 0, 0),
               flags ? image->iova + fdl_ubwc_offset(layout, 0, 0) : 0,
               fdl_pitch(layout, 0), fdl_layer_stride(layout, 0),
               flags ? fdl_ubwc_pitch(layout, 0) : 0, flags ? layout->ubwc_layer_size : 0,
               (uint32_t)fdl_tile_mode(layout, 0), layout->pitchalign, layout->tile_all, layout->is_mutable};
   return true;
}

extern "C" __declspec(dllexport) bool VKAPI_CALL A830ImageMip(VkImage handle, uint32_t level, A830Surface *surface) {
   VK_FROM_HANDLE(tu_image, image, handle);
   if (!image || !surface || image->vk.image_type != VK_IMAGE_TYPE_2D ||
       image->vk.array_layers != 1 || level >= image->vk.mip_levels) return false;
   if (image->vk.samples == VK_SAMPLE_COUNT_1_BIT) {
      if (image->vk.format != VK_FORMAT_R8G8B8A8_UNORM && image->vk.format != VK_FORMAT_D24_UNORM_S8_UINT &&
          image->vk.format != VK_FORMAT_B8G8R8A8_UNORM) return false;
   } else if ((image->vk.samples != VK_SAMPLE_COUNT_8_BIT && image->vk.samples != VK_SAMPLE_COUNT_4_BIT) ||
              image->vk.mip_levels != 1 || (image->vk.format != VK_FORMAT_D24_UNORM_S8_UINT &&
              image->vk.format != VK_FORMAT_R8_UNORM)) return false;
   const auto *layout = &image->layout[0];
   bool flags = fdl_ubwc_enabled(layout, level);
   *surface = {image->iova + fdl_surface_offset(layout, level, 0),
               flags ? image->iova + fdl_ubwc_offset(layout, level, 0) : 0,
               fdl_pitch(layout, level), layout->slices[level].size0,
               flags ? fdl_ubwc_pitch(layout, level) : 0, flags ? layout->ubwc_slices[level].size0 : 0,
               (uint32_t)fdl_tile_mode(layout, level), layout->pitchalign, layout->tile_all, layout->is_mutable};
   return true;
}

extern "C" __declspec(dllexport) HANDLE VKAPI_CALL A830GraphicsAllocationHandle(VkDevice device) {
   VK_FROM_HANDLE(tu_device, dev, device);
   return dev->windows_handle;
}
extern "C" __declspec(dllexport) VkResult VKAPI_CALL
A830SubmitGraphics(VkQueue handle, const GPU_SUBMIT *entry, uint64_t *fence) {
   VK_FROM_HANDLE(tu_queue, queue, handle);
   auto dev = queue->device;
   auto ctx = static_cast<windows_context *>(dev->windows_context);
   mtx_lock(&dev->submit_mutex);
   int result = a830_context_submit(ctx, entry, 1, fence);
   if (!result) {
      queue->fence = static_cast<uint32_t>(*fence);
      dev->submit_count++;
   }
   mtx_unlock(&dev->submit_mutex);
   return result ? vk_device_set_lost(&dev->vk, nullptr) : VK_SUCCESS;
}
extern "C" __declspec(dllexport) VkResult VKAPI_CALL
A830Completion(VkDevice device,uint64_t fence,uint64_t timeout) {
   VK_FROM_HANDLE(tu_device,dev,device);
   auto ctx=static_cast<windows_context *>(dev->windows_context);
   if(!ctx || !ctx->page)return VK_ERROR_DEVICE_LOST;
   if(!timeout)return static_cast<VkResult>(a830_context_status(ctx,fence));
   return static_cast<VkResult>(a830_context_wait(ctx,fence,timeout));
}
extern "C" __declspec(dllexport) VkResult VKAPI_CALL
A830SyncWddm(VkDevice device) {
   VK_FROM_HANDLE(tu_device,dev,device);
   auto ctx=static_cast<windows_context *>(dev->windows_context);
   if(!ctx || !ctx->page)return VK_ERROR_DEVICE_LOST;
   return a830_context_sync_wddm(ctx)==0?VK_SUCCESS:vk_device_set_lost(&dev->vk,nullptr);
}
static VkResult queue_wait(tu_queue *queue,uint32_t fence,uint64_t timeout) {
   if(fence==UINT32_MAX)return VK_SUCCESS;
   auto ctx=(windows_context *)queue->device->windows_context;
   return (VkResult)a830_context_wait(ctx,fence,timeout);
}
static VkResult queue_submit(tu_queue *queue,void *data,struct vk_sync_wait *waits,uint32_t wait_count,struct vk_sync_signal *signals,uint32_t signal_count,tu_u_trace_submission_data *) {
   auto dev=queue->device;auto ctx=(windows_context *)dev->windows_context;
   auto submit=(windows_submit *)data;if(submit->failed)return VK_ERROR_OUT_OF_HOST_MEMORY;
   unsigned bind_count=util_dynarray_num_elements(&submit->binds,GPU_VA_BIND);
   for(unsigned i=0;i<wait_count;i++) {
      bool ordered=false;
      if(!bind_count && ctx && waits[i].sync->type==&windows_sync_type) {
         auto sync=(windows_sync *)waits[i].sync;
         AcquireSRWLockShared(&sync->lock);ordered=sync->ctx==ctx;ReleaseSRWLockShared(&sync->lock);
      }
      if(!ordered) {
         VkResult result=vk_sync_wait(&dev->vk,waits[i].sync,waits[i].wait_value,VK_SYNC_WAIT_COMPLETE,UINT64_MAX);
         if(result!=VK_SUCCESS)return result;
      }
   }
   if(bind_count) {
      if(!ctx)return VK_ERROR_DEVICE_LOST;
      AcquireSRWLockExclusive(&ctx->submit_lock);
      VkResult result=a830_ioctl(dev->windows_handle,GPU_IOCTL_VA_BIND,submit->binds.data,(DWORD)submit->binds.size,nullptr,0)?VK_SUCCESS:VK_ERROR_DEVICE_LOST;
      ReleaseSRWLockExclusive(&ctx->submit_lock);
      if(result!=VK_SUCCESS)return result;
   }
   auto entries=(GPU_SUBMIT *)submit->entries.data;
   unsigned count=util_dynarray_num_elements(&submit->entries,GPU_SUBMIT);
   if(!ctx || !ctx->page)return vk_device_set_lost(&dev->vk,nullptr);
   uint64_t fence;
   VkResult result=(VkResult)a830_context_submit(ctx,entries,count,&fence);queue->fence=(uint32_t)fence;
   if(result==VK_SUCCESS)for(unsigned i=0;i<signal_count;i++) {
      sync_point((windows_sync *)signals[i].sync,ctx,fence);
   }
   return result==VK_SUCCESS?VK_SUCCESS:vk_device_set_lost(&dev->vk,nullptr);
}
static const tu_knl windows_knl={
   .name="windows",.device_init=device_init,.device_finish=device_finish,
   .device_get_gpu_timestamp=gpu_timestamp,.device_get_suspend_count=suspend_count,.device_check_status=check_status,
   .submitqueue_new=queue_new,.bo_init=bo_init,
   .bo_init_dmabuf=bo_import,.bo_export_dmabuf=bo_export,.bo_alloc_lazy=bo_lazy,.bo_map=bo_map,
   .bo_finish=bo_finish,.bo_get_metadata=metadata_get,
   .submit_create=submit_create,.submit_finish=submit_finish,.submit_add_entries=submit_entries,.submit_add_bind=submit_bind,
   .queue_submit=queue_submit,.queue_wait_fence=queue_wait,.sparse_vma_init=sparse_init,.sparse_vma_finish=sparse_finish,
};

VkResult tu_knl_windows_load(tu_instance *instance) {
   const GUID guid={0x19c45a12,0xc057,0x4903,{0xa8,0x30,0x61,0x19,0x45,0x61,0x20,0x26}};
   HANDLE handle=CreateFileW(L"\\\\.\\QcomGpu",GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
   ULONG length=0;
   if(handle==INVALID_HANDLE_VALUE) {
   if(CM_Get_Device_Interface_List_SizeW(&length,(GUID *)&guid,nullptr,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)!=CR_SUCCESS || length<2)return VK_ERROR_INCOMPATIBLE_DRIVER;
   auto path=(WCHAR *)vk_alloc(&instance->vk.alloc,length*sizeof(WCHAR),8,VK_SYSTEM_ALLOCATION_SCOPE_COMMAND);
   if(!path)return VK_ERROR_OUT_OF_HOST_MEMORY;
   CONFIGRET status=CM_Get_Device_Interface_ListW((GUID *)&guid,nullptr,path,length,CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
   handle=status==CR_SUCCESS?CreateFileW(path,GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr):INVALID_HANDLE_VALUE;
   vk_free(&instance->vk.alloc,path);
   }
   if(handle==INVALID_HANDLE_VALUE){return VK_ERROR_INITIALIZATION_FAILED;}
   GPU_INFO info;
   if(!a830_ioctl(handle,GPU_IOCTL_QUERY,nullptr,0,&info,sizeof(info)) || info.Version!=GPU_UAPI_VERSION) {
      CloseHandle(handle);return VK_ERROR_INCOMPATIBLE_DRIVER;
   }
   auto device=(tu_physical_device *)vk_zalloc(&instance->vk.alloc,sizeof(tu_physical_device),8,VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE);
   if(!device){CloseHandle(handle);return VK_ERROR_OUT_OF_HOST_MEMORY;}
   device->instance=instance;device->windows_handle=handle;
   device->local_fd=device->master_fd=device->kgsl_dma_fd=-1;
   device->dev_id={.gpu_id=830,.chip_id=info.Chip};
   device->gmem_size=12*1024*1024;device->gmem_base=0;
   device->uche_trap_base=0x1FFFFFFFFF000ull;
   device->va_start=GPU_CLIENT_VA_BASE;device->va_size=GPU_CLIENT_VA_SIZE;
   device->ubwc_config.highest_bank_bit=16;device->ubwc_config.bank_swizzle_levels=6;device->ubwc_config.macrotile_mode=FDL_MACROTILE_8_CHANNEL;
   ULONG sparse=0;
   device->has_sparse=device->has_sparse_prr=a830_ioctl(handle,GPU_IOCTL_SPARSE_CAPS,nullptr,0,&sparse,sizeof(sparse)) && sparse==1;
   device->has_raytracing=info.RayTracing;
   device->has_cached_coherent_memory=true;
   device->submitqueue_priority_count=1;
   device->heap.size=device->va_size;device->heap.flags=VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
   device->sync_types[0]=&windows_sync_type;
   device->timeline_type=vk_sync_timeline_get_type(&windows_sync_type);
   device->sync_types[1]=&device->timeline_type.sync;
   instance->knl=&windows_knl;
   VkResult result=tu_physical_device_init(device,instance);
   if(result!=VK_SUCCESS){CloseHandle(handle);vk_free(&instance->vk.alloc,device);return result;}
   auto &ext=device->vk.supported_extensions;
   DWORD bytes;
   ext.KHR_external_memory_win32=DeviceIoControl(handle,GPU_IOCTL_PIN,nullptr,0,nullptr,0,&bytes,nullptr);
   ext.KHR_external_fence_fd=ext.KHR_external_memory_fd=ext.KHR_external_semaphore_fd=false;
   ext.EXT_external_memory_dma_buf=ext.EXT_image_drm_format_modifier=ext.EXT_map_memory_placed=false;
   ext.KHR_calibrated_timestamps=ext.EXT_calibrated_timestamps=false;
   list_addtail(&device->vk.link,&instance->vk.physical_devices.list);
   return VK_SUCCESS;
}
