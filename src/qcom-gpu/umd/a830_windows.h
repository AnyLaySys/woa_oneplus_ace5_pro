#pragma once
#include <windows.h>
#include <winioctl.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#if __has_include("a830_wddm_abi.h")
#include "a830_wddm_abi.h"
#else
#include "../wddm/abi.h"
#endif
#include "a830_completion.h"
#include "a830_host.h"

typedef struct {
   HMODULE gdi;
   D3DKMT_HANDLE adapter, device, context;
   HANDLE completion;
   void *commands, *submit_free;
   UINT command_size, generation, device_generation;
   uint64_t lease, submitted;
   A830_HOST host;
   SRWLOCK submit_lock, completion_lock;
   unsigned waiters;
   volatile A830_COMPLETION *page;
   volatile LONG *waiter_page;
   volatile GPU_STATUS *status_page;
   decltype(&D3DKMTEnumAdapters2) EnumAdapters2;
   decltype(&D3DKMTQueryAdapterInfo) QueryAdapterInfo;
   decltype(&D3DKMTCloseAdapter) CloseAdapter;
   decltype(&D3DKMTCreateDevice) CreateDevice;
   decltype(&D3DKMTCreateContext) CreateContext;
   decltype(&D3DKMTRender) Render;
   decltype(&D3DKMTEscape) Escape;
   decltype(&D3DKMTDestroyContext) DestroyContext;
   decltype(&D3DKMTDestroyDevice) DestroyDevice;
} windows_context;

#include "a830_buffers.h"

static __declspec(noinline) int a830_read_status(const volatile GPU_STATUS *page,GPU_STATUS *out) {
   __try {
      if(!page)return 0;
      out->Generation=(ULONG)ReadAcquire((volatile LONG *)&page->Generation);
      out->Fault=page->Fault;out->Failure=page->Failure;
      return out->Generation==page->Generation;
   } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
static int a830_context_completed_fast(windows_context *ctx, uint64_t *completed) {
   const volatile GPU_STATUS *status=ctx->status_page;
   const volatile A830_COMPLETION *page=ctx->page;
   if(!status || !page)return -4;
   uint64_t done=(uint64_t)ReadAcquire64((volatile LONG64 *)&page->Completed);
   if(status->Fault || status->Failure || status->Generation!=ctx->device_generation ||
      page->Status || page->Generation!=ctx->generation)return -4;
   *completed=done;
   return 0;
}
static __declspec(noinline) int a830_context_completed(windows_context *ctx, uint64_t *completed) {
   __try {return a830_context_completed_fast(ctx,completed);}
   __except(EXCEPTION_EXECUTE_HANDLER){return -4;}
}
static int a830_context_status_fast(windows_context *ctx, uint64_t fence) {
   uint64_t completed;
   int result=a830_context_completed_fast(ctx,&completed);
   return result?result:completed>=fence?0:1;
}
static int a830_context_status(windows_context *ctx, uint64_t fence) {
   uint64_t completed;
   int result=a830_context_completed(ctx,&completed);
   return result?result:completed>=fence?0:1;
}
static void a830_arm_completion(windows_context *ctx,uint64_t fence) {
   AcquireSRWLockExclusive(&ctx->completion_lock);
   bool first=ctx->waiters++==0;
   if(ctx->waiter_page)InterlockedIncrement(ctx->waiter_page);
   if(first && a830_context_status(ctx,fence)==1) {
      ResetEvent(ctx->completion);
      if(a830_context_status(ctx,fence)!=1)SetEvent(ctx->completion);
   }
   ReleaseSRWLockExclusive(&ctx->completion_lock);
}

static void a830_disarm_completion(windows_context *ctx) {
   AcquireSRWLockExclusive(&ctx->completion_lock);
   --ctx->waiters;
   if(ctx->waiter_page)InterlockedDecrement(ctx->waiter_page);
   ReleaseSRWLockExclusive(&ctx->completion_lock);
}

template<class Clock>
static int a830_context_wait_until(windows_context *ctx,uint64_t fence,uint64_t deadline,Clock clock) {
   int result=a830_context_status(ctx,fence);
   if(result!=1)return result;
   if(!deadline)return 2;
   uint64_t now=clock();
   if(now>=deadline)return 2;
   uint64_t spin=deadline-now<32000?deadline:now+32000;
   do {
      YieldProcessor();
      result=a830_context_status_fast(ctx,fence);
      if(result!=1)return result;
      now=clock();
   } while(now<spin);
   while(now<deadline) {
      a830_arm_completion(ctx,fence);
      result=a830_context_status_fast(ctx,fence);
      DWORD status=WAIT_OBJECT_0;
      if(result==1) {
         uint64_t remaining=deadline-now;
         DWORD ms=remaining>=60000000000ull?60000:(DWORD)((remaining+999999)/1000000);
         status=WaitForSingleObject(ctx->completion,ms);
      }
      a830_disarm_completion(ctx);
      if(result!=1)return result;
      if(status!=WAIT_OBJECT_0 && status!=WAIT_TIMEOUT)return -4;
      result=a830_context_status(ctx,fence);
      if(result!=1)return result;
      now=clock();
   }
   return 2;
}
static uint64_t a830_time_ns() {
   static const uint64_t hz=[] {
      LARGE_INTEGER frequency;
      QueryPerformanceFrequency(&frequency);
      return (uint64_t)frequency.QuadPart;
   }();
   LARGE_INTEGER counter;
   QueryPerformanceCounter(&counter);
   uint64_t ticks=(uint64_t)counter.QuadPart;
   return ticks/hz*1000000000ull+(ticks%hz)*1000000000ull/hz;
}
static int a830_context_wait(windows_context *ctx,uint64_t fence,uint64_t timeout) {
   if(!timeout)return a830_context_wait_until(ctx,fence,0,a830_time_ns);
   uint64_t now=a830_time_ns();
   uint64_t deadline=timeout>=UINT64_MAX-now?UINT64_MAX:now+timeout;
   return a830_context_wait_until(ctx,fence,deadline,a830_time_ns);
}
static void a830_context_finish(windows_context *ctx) {
   if(!ctx)return;
   if(ctx->page && ctx->submitted)a830_context_wait(ctx,ctx->submitted,10000000000ull);
   if(ctx->host.User)ctx->host.Destroy(ctx->host.User);
   else if(ctx->context){D3DKMT_DESTROYCONTEXT args={ctx->context};ctx->DestroyContext(&args);}
   if(ctx->device){D3DKMT_DESTROYDEVICE args={ctx->device};ctx->DestroyDevice(&args);}
   if(ctx->adapter){D3DKMT_CLOSEADAPTER args={ctx->adapter};ctx->CloseAdapter(&args);}
   if(ctx->completion)CloseHandle(ctx->completion);
   if(ctx->gdi)FreeLibrary(ctx->gdi);
   free(ctx);
}
static windows_context *a830_context_new(HANDLE handle, const A830_HOST *host) {
   windows_context *ctx=(windows_context *)calloc(1,sizeof(*ctx));
   if(!ctx)return NULL;
   InitializeSRWLock(&ctx->submit_lock);
   InitializeSRWLock(&ctx->completion_lock);
   if(host) {
      if(host->Version!=A830_HOST_VERSION || host->Size!=sizeof(A830_HOST) || !host->Create ||
         !host->BeginRender || !host->EndRender || !host->Destroy || !host->Synchronize ||
         !host->OpenImage || !host->QueryImage || !host->CloseImage)goto fail;
      ctx->host=*host;ctx->completion=CreateEventW(NULL,TRUE,FALSE,NULL);
      HANDLE context=NULL;void *page=NULL;
      if(!ctx->completion || !a830_ioctl(handle,GPU_IOCTL_CLIENT_LEASE,NULL,0,&ctx->lease,sizeof(ctx->lease)) ||
          FAILED(ctx->host.Create(ctx->host.User,ctx->completion,&context,&page)))goto fail;
      ctx->page=(volatile A830_COMPLETION *)page;if(!ctx->page)goto fail;
   } else {
      ctx->gdi=LoadLibraryExW(L"gdi32.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
      if(!ctx->gdi)goto fail;
#define LOAD_KMT(name) ctx->name=(decltype(ctx->name))GetProcAddress(ctx->gdi,"D3DKMT" #name);if(!ctx->name)goto fail;
      LOAD_KMT(EnumAdapters2);LOAD_KMT(QueryAdapterInfo);LOAD_KMT(CloseAdapter);
      LOAD_KMT(CreateDevice);LOAD_KMT(CreateContext);LOAD_KMT(Render);LOAD_KMT(Escape);
      LOAD_KMT(DestroyContext);LOAD_KMT(DestroyDevice);
#undef LOAD_KMT
      D3DKMT_ADAPTERINFO adapters[32]={0};D3DKMT_ENUMADAPTERS2 enumeration={32,adapters};
      if(ctx->EnumAdapters2(&enumeration)<0)goto fail;
      for(UINT i=0;i<enumeration.NumAdapters;i++) {
         A830_ADAPTER_INFO info={0};D3DKMT_QUERYADAPTERINFO query={adapters[i].hAdapter,KMTQAITYPE_UMDRIVERPRIVATE,&info,sizeof(info)};
         if(!ctx->adapter && ctx->QueryAdapterInfo(&query)>=0 && info.Version==A830_ABI_VERSION &&
             info.Chip==0x44050001 && (info.Flags&1) && !info.Status)
            ctx->adapter=adapters[i].hAdapter;
         else {D3DKMT_CLOSEADAPTER close={adapters[i].hAdapter};ctx->CloseAdapter(&close);}
      }
      if(!ctx->adapter || !a830_ioctl(handle,GPU_IOCTL_CLIENT_LEASE,NULL,0,&ctx->lease,sizeof(ctx->lease)))goto fail;
      D3DKMT_CREATEDEVICE device={0};device.hAdapter=ctx->adapter;
      if(ctx->CreateDevice(&device)<0)goto fail;
      ctx->device=device.hDevice;ctx->completion=CreateEventW(NULL,TRUE,FALSE,NULL);
      if(!ctx->completion)goto fail;
      A830_CONTEXT_DATA data={A830_ABI_VERSION,0,(uint64_t)(uintptr_t)ctx->completion,0};
      D3DKMT_CREATECONTEXT context={0};context.hDevice=ctx->device;context.ClientHint=D3DKMT_CLIENTHINT_UNKNOWN;
      context.pPrivateDriverData=&data;context.PrivateDriverDataSize=sizeof(data);
      if(ctx->CreateContext(&context)<0)goto fail;
      ctx->context=context.hContext;ctx->commands=context.pCommandBuffer;ctx->command_size=context.CommandBufferSize;
      if(!data.CompletionPage) {
         A830_CONTEXT_QUERY query={A830_ABI_VERSION,0,0};D3DKMT_ESCAPE escape={0};
         escape.hAdapter=ctx->adapter;escape.hDevice=ctx->device;escape.hContext=ctx->context;
         escape.Type=D3DKMT_ESCAPE_DRIVERPRIVATE;escape.pPrivateDriverData=&query;escape.PrivateDriverDataSize=sizeof(query);
         if(ctx->Escape(&escape)<0)goto fail;
         data.CompletionPage=query.CompletionPage;
      }
      ctx->page=(volatile A830_COMPLETION *)(uintptr_t)data.CompletionPage;
      if(!ctx->page)goto fail;
      A830_CONTEXT_QUERY waiterQuery={A830_ABI_VERSION,1,0};D3DKMT_ESCAPE waiterEscape={0};
      waiterEscape.hAdapter=ctx->adapter;waiterEscape.hDevice=ctx->device;waiterEscape.hContext=ctx->context;
      waiterEscape.Type=D3DKMT_ESCAPE_DRIVERPRIVATE;waiterEscape.pPrivateDriverData=&waiterQuery;waiterEscape.PrivateDriverDataSize=sizeof(waiterQuery);
      if(ctx->Escape(&waiterEscape)>=0 && waiterQuery.CompletionPage)
         ctx->waiter_page=(volatile LONG *)(uintptr_t)waiterQuery.CompletionPage;
   }
   uint64_t status_map;
   GPU_STATUS status;
   if(!a830_ioctl(handle,GPU_IOCTL_STATUS_MAP,NULL,0,&status_map,sizeof(status_map)))goto fail;
   ctx->status_page=(volatile GPU_STATUS *)(uintptr_t)status_map;
   if(!a830_read_status(ctx->status_page,&status) || status.Fault || status.Failure)goto fail;
   ctx->device_generation=status.Generation;
   A830_COMPLETION page;
   if(!a830_read_completion(ctx->page,&page) || page.Status)goto fail;
   ctx->generation=page.Generation;
   return ctx;
fail:
   a830_context_finish(ctx);return NULL;
}
template<class Fill>
static int a830_submit_batches(windows_context *ctx, unsigned count, uint64_t *fence, Fill fill) {
   AcquireSRWLockExclusive(&ctx->submit_lock);
   int result=a830_context_status(ctx,0);
   for(unsigned at=0;result==0 && at<count;) {
      unsigned n=count-at>256?256:count-at;
      if(ctx->submitted>=INT32_MAX){result=-4;break;}
      UINT bytes=(UINT)(offsetof(A830_BATCH_COMMAND,Commands)+n*sizeof(GPU_SUBMIT));
      A830_BATCH_COMMAND *batch;
      if(ctx->host.User) {
         void *commands=NULL;
         if(FAILED(ctx->host.BeginRender(ctx->host.User,bytes,&commands))){result=-4;break;}
         if(!commands){ctx->host.EndRender(ctx->host.User,0);result=-4;break;}
         batch=(A830_BATCH_COMMAND *)commands;
      }
      else {
         if(!ctx->commands || ctx->command_size<bytes){result=-4;break;}
         batch=(A830_BATCH_COMMAND *)ctx->commands;
      }
      uint64_t submitted=ctx->submitted+1;
      batch->Version=A830_ABI_VERSION;batch->Operation=A830_OP_CLIENT;
      batch->Count=n;batch->Reserved=0;batch->Lease=ctx->lease;batch->Fence=submitted;
      fill(batch->Commands,at,n);
      if(ctx->host.User) {
         if(FAILED(ctx->host.EndRender(ctx->host.User,bytes))){result=-4;break;}
      } else {
         D3DKMT_RENDER render={0};render.hContext=ctx->context;render.CommandLength=bytes;
         if(ctx->Render(&render)<0){result=-4;break;}
         ctx->commands=render.pNewCommandBuffer;ctx->command_size=render.NewCommandBufferSize;
      }
      ctx->submitted=submitted;at+=n;
   }
   *fence=ctx->submitted;ReleaseSRWLockExclusive(&ctx->submit_lock);return result;
}

static int a830_context_submit(windows_context *ctx,const GPU_SUBMIT *entries,unsigned count,uint64_t *fence) {
   return a830_submit_batches(ctx,count,fence,[entries](GPU_SUBMIT *out,unsigned first,unsigned length) {
      memcpy(out,entries+first,length*sizeof(*out));
   });
}
