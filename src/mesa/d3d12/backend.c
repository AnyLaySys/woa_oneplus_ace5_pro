
#include <vkd3d.h>
#include <stdlib.h>
#include <string.h>
#include "backend.h"
extern void *vkd3d_wddm_heap_get_cpu_address(ID3D12Heap *iface);
extern void *vkd3d_wddm_resource_get_cpu_address(ID3D12Resource *iface);
extern HRESULT vkd3d_wddm_create_borrowed_image_resource(ID3D12Device *iface, const D3D12_RESOURCE_DESC *desc, VkImage vk_image, bool is_import,
                                                         D3D12_RESOURCE_STATES initial_state, ID3D12Resource **out_res);

extern void vkd3d_wddm_device_get_vk_handles(ID3D12Device *iface, VkInstance *out_inst, VkPhysicalDevice *out_phys, VkDevice *out_dev,
                                             PFN_vkGetInstanceProcAddr *out_gipa, PFN_vkGetDeviceProcAddr *out_gdpa);

#define MAX_TRACKED_QUEUES 64
struct BackendQueue {
  BackendDevice *dev;
  ID3D12CommandQueue *q;
  ID3D12Fence *internalFence;
  uint64_t internalVal;
  uint32_t clType;
  int hasPendingExternalWait;
};
typedef struct BackendRetiredRes {
  struct BackendRetiredRes *next;
  ID3D12Resource *res;
  VkImage extImage;
  VkDeviceMemory extMem;
  uint32_t fenceCount;
  ID3D12Fence *fences[MAX_TRACKED_QUEUES];
  uint64_t fenceVals[MAX_TRACKED_QUEUES];
} BackendRetiredRes;
struct BackendDevice {
  ID3D12Device *d3d;
  ID3D12Device1 *d3d1;
  ID3D12Device2 *d3d2;
  ID3D12Device4 *d3d4;
  ID3D12Device11 *d3d11;
  VkInstance vkInst;
  VkPhysicalDevice vkPhys;
  VkDevice vkDev;
  PFN_vkGetInstanceProcAddr vkGipa;
  PFN_vkGetDeviceProcAddr vkGdpa;
  PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties;
  PFN_vkCreateImage vkCreateImage;
  PFN_vkDestroyImage vkDestroyImage;
  PFN_vkGetImageMemoryRequirements vkGetImageMemoryRequirements;
  PFN_vkBindImageMemory vkBindImageMemory;
  PFN_vkGetImageSubresourceLayout vkGetImageSubresourceLayout;
  PFN_vkAllocateMemory vkAllocateMemory;
  PFN_vkFreeMemory vkFreeMemory;
  PFN_vkDestroyCommandPool vkDestroyCommandPool;
  PFN_vkDestroyFence vkDestroyFence;
  PFN_vkDeviceWaitIdle vkDeviceWaitIdle;
  VkCommandPool presentPool;
  VkCommandBuffer presentCb;
  VkFence presentFence;
  uint32_t presentFamily;
  int presentReady;
  ID3D12CommandQueue *fallbackPresentQueue;
  CRITICAL_SECTION queueLock;
  BackendQueue *queues[MAX_TRACKED_QUEUES];
  uint32_t queueCount;
  CRITICAL_SECTION retireLock;
  BackendRetiredRes *retiredHead;
  BackendRetiredRes *retiredTail;
  uint32_t retiredCount;
  int isUma;
};
struct BackendAllocator {
  BackendDevice *dev;
  ID3D12CommandAllocator *alloc;
  uint32_t clType;
};
struct BackendCmdList {
  BackendDevice *dev;
  ID3D12GraphicsCommandList *cl;
  ID3D12GraphicsCommandList1 *cl1;
  ID3D12GraphicsCommandList2 *cl2;
  ID3D12GraphicsCommandList8 *cl8;
  uint32_t clType;
};
struct BackendHeap {
  BackendDevice *dev;
  ID3D12Heap *heap;
  uint32_t cpuProp;
  D3D12_HEAP_TYPE heapType;
};
struct BackendResource {
  BackendDevice *dev;
  ID3D12Resource *res;
  uint32_t cpuProp;
  VkImage extImage;
  VkDeviceMemory extMem;
};
struct BackendDescHeap {
  BackendDevice *dev;
  ID3D12DescriptorHeap *heap;
};
struct BackendRootSig {
  ID3D12RootSignature *rs;
};
struct BackendPso {
  ID3D12PipelineState *pso;
};
struct BackendFence {
  ID3D12Fence *fence;
  HANDLE eventHandle;
};
struct BackendQueryHeap {
  ID3D12QueryHeap *qh;
};
struct BackendCmdSig {
  ID3D12CommandSignature *cs;
};
struct BackendPipeLib {
  ID3D12PipelineLibrary1 *lib;
};
static void FillResourceDesc(D3D12_RESOURCE_DESC *out, const ResourceDesc *in) {
  memset(out, 0, sizeof(*out));
  out->Dimension = (D3D12_RESOURCE_DIMENSION)in->dimension;
  out->Alignment = in->alignment;
  out->Width = in->width;
  out->Height = in->height ? in->height : 1u;
  out->DepthOrArraySize = in->depthOrArray ? in->depthOrArray : 1u;
  out->MipLevels = in->mipLevels;
  out->Format = (DXGI_FORMAT)in->format;
  out->SampleDesc.Count = in->sampleCount ? in->sampleCount : 1u;
  out->SampleDesc.Quality = in->sampleQuality;
  out->Flags = (D3D12_RESOURCE_FLAGS)in->d3d12Flags;
  if (in->dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
    out->Height = 1u;
    out->DepthOrArraySize = 1u;
    out->MipLevels = 1u;
    out->Format = DXGI_FORMAT_UNKNOWN;
    out->SampleDesc.Count = 1u;
    out->SampleDesc.Quality = 0u;
    out->Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    out->Flags &= ~(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE |
                    D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS);
  } else {
    if (in->layout == 1u && in->dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && (in->d3d12Flags & D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER) &&
        in->mipLevels <= 1u && in->depthOrArray <= 1u)
      out->Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    else if (in->layout == 2u) out->Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE;
    else if (in->layout == 3u) out->Layout = D3D12_TEXTURE_LAYOUT_64KB_STANDARD_SWIZZLE;
    else out->Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  }
}
static void FillClearValue(D3D12_CLEAR_VALUE *out, const ClearValue *in) {
  memset(out, 0, sizeof(*out));
  out->Format = (DXGI_FORMAT)in->format;
  if (in->isDepth) {
    out->DepthStencil.Depth = in->depth;
    out->DepthStencil.Stencil = in->stencil;
  } else {
    memcpy(out->Color, in->color, sizeof(out->Color));
  }
}
static void FillHeapProps(const BackendDevice *dev, D3D12_HEAP_PROPERTIES *props, const HeapDesc *hp, const ResourceDesc *res) {
  D3D12_MEMORY_POOL pool;
  memset(props, 0, sizeof(*props));
  props->CreationNodeMask = 1;
  props->VisibleNodeMask = 1;
  if (hp->ddiHeapFlags & 0x8u) {
    props->Type = (D3D12_HEAP_TYPE)5;
    props->CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    props->MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    return;
  }
  if (hp->ddiCpuPageProperty == 1u || hp->ddiCpuPageProperty == 0u) {
    props->Type = D3D12_HEAP_TYPE_DEFAULT;
    props->CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    props->MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    return;
  }
  pool = (hp->ddiMemoryPool == 0u || (dev && dev->isUma) || hp->ddiCpuPageProperty == 3u) ? D3D12_MEMORY_POOL_L0 : D3D12_MEMORY_POOL_L1;
  if (hp->ddiCpuPageProperty == 2u) {
    if (res && res->dimension == D3D12_RESOURCE_DIMENSION_BUFFER && !(res->d3d12Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) &&
        !(res->initialState & ~D3D12_RESOURCE_STATE_GENERIC_READ)) {
      props->Type = D3D12_HEAP_TYPE_UPLOAD;
      props->CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
      props->MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
      return;
    }
    props->Type = D3D12_HEAP_TYPE_CUSTOM;
    props->CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_COMBINE;
    props->MemoryPoolPreference = pool;
    return;
  }
  if (hp->ddiCpuPageProperty == 3u) {
    if (res && res->dimension == D3D12_RESOURCE_DIMENSION_BUFFER && !(res->d3d12Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) &&
        (res->initialState == D3D12_RESOURCE_STATE_COPY_DEST || res->initialState == D3D12_RESOURCE_STATE_COMMON)) {
      props->Type = D3D12_HEAP_TYPE_READBACK;
      props->CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
      props->MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
      return;
    }
    props->Type = D3D12_HEAP_TYPE_CUSTOM;
    props->CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
    props->MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
    return;
  }
  props->Type = D3D12_HEAP_TYPE_DEFAULT;
}
static D3D12_HEAP_FLAGS TranslateDdiHeapAllowToDenyFlags(uint32_t ddiFlags) {
  const uint32_t classMask = ddiFlags & (0x02u | 0x04u | 0x20u);
  if (classMask == 0x04u) return D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
  if (classMask == 0x02u) return D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
  if (classMask == 0x20u) return D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES;
  return D3D12_HEAP_FLAG_NONE;
}
static uint32_t FindMemoryType(const VkPhysicalDeviceMemoryProperties *mp, uint32_t typeBits, VkMemoryPropertyFlags req) {
  uint32_t i;
  for (i = 0; i < mp->memoryTypeCount; ++i) {
    if ((typeBits & (1u << i)) && ((mp->memoryTypes[i].propertyFlags & req) == req)) return i;
  }
  return UINT32_MAX;
}
static HMODULE LoadSiblingDll(const char *dllName) {
  HMODULE selfMod = NULL;
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&BackendDeviceCreate,
                         &selfMod) &&
      selfMod) {
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(selfMod, path, sizeof(path) - 1);
    if (n > 0 && n < sizeof(path)) {
      char *sl = strrchr(path, '\\');
      if (sl && (size_t)(sl - path + 1) + strlen(dllName) + 1 < sizeof(path)) {
        strcpy(sl + 1, dllName);
        return LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
      }
    }
  }
  return NULL;
}
static INIT_ONCE g_VkIcdOnce = INIT_ONCE_STATIC_INIT;
static PFN_vkGetInstanceProcAddr g_VkIcdGipa = NULL;
static BOOL CALLBACK InitPinnedVkIcdOnce(PINIT_ONCE once, PVOID param, PVOID *ctx) {
  HMODULE mod = NULL;
  HMODULE pinned = NULL;
  PFN_vkGetInstanceProcAddr gipa = NULL;
#ifdef _M_ARM64
  const char *icdName = "vulkan_freedreno.dll";
#else
  const char *icdName = "vulkan_freedreno_x64.dll";
#endif
  (void)once;
  (void)param;
  (void)ctx;
  mod = LoadSiblingDll(icdName);
  if (mod) gipa = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(mod, "vk_icdGetInstanceProcAddr");
  if (mod && gipa) {
    (void)GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)gipa, &pinned);
    g_VkIcdGipa = gipa;
  }
  return TRUE;
}
BackendDevice *BackendDeviceCreate(void) {
  static const char *const optDeviceExts[] = {VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME};
  BackendDevice *dev;
  struct vkd3d_instance_create_info inst_info;
  struct vkd3d_device_create_info dev_info;
  PFN_vkGetInstanceProcAddr gipa = NULL;
  HRESULT hr;
  dev = (BackendDevice *)calloc(1, sizeof(*dev));
  if (!dev) return NULL;
  InitializeCriticalSection(&dev->queueLock);
  InitializeCriticalSection(&dev->retireLock);
  InitOnceExecuteOnce(&g_VkIcdOnce, InitPinnedVkIcdOnce, NULL, NULL);
  gipa = g_VkIcdGipa;
  if (!gipa) {
    BackendDeviceDestroy(dev);
    return NULL;
  }
  memset(&inst_info, 0, sizeof(inst_info));
  inst_info.pfn_vkGetInstanceProcAddr = gipa;
  memset(&dev_info, 0, sizeof(dev_info));
  dev_info.minimum_feature_level = D3D_FEATURE_LEVEL_11_0;
  dev_info.instance_create_info = &inst_info;
  dev_info.optional_device_extensions = optDeviceExts;
  dev_info.optional_device_extension_count = 1u;
  dev_info.independent = true;
  hr = vkd3d_create_device(&dev_info, &IID_ID3D12Device4, (void **)&dev->d3d4);
  if (FAILED(hr) || !dev->d3d4) {
    BackendDeviceDestroy(dev);
    return NULL;
  }
  hr = ID3D12Device4_QueryInterface(dev->d3d4, &IID_ID3D12Device, (void **)&dev->d3d);
  if (SUCCEEDED(hr)) hr = ID3D12Device4_QueryInterface(dev->d3d4, &IID_ID3D12Device2, (void **)&dev->d3d2);
  if (!dev->d3d || !dev->d3d2) {
    BackendDeviceDestroy(dev);
    return NULL;
  }
  ID3D12Device4_QueryInterface(dev->d3d4, &IID_ID3D12Device1, (void **)&dev->d3d1);
  ID3D12Device4_QueryInterface(dev->d3d4, &IID_ID3D12Device11, (void **)&dev->d3d11);
  {
    D3D12_FEATURE_DATA_ARCHITECTURE1 arch;
    memset(&arch, 0, sizeof(arch));
    if (SUCCEEDED(ID3D12Device_CheckFeatureSupport(dev->d3d, D3D12_FEATURE_ARCHITECTURE1, &arch, sizeof(arch)))) dev->isUma = arch.UMA ? 1 : 0;
  }
  vkd3d_wddm_device_get_vk_handles(dev->d3d, &dev->vkInst, &dev->vkPhys, &dev->vkDev, &dev->vkGipa, &dev->vkGdpa);
  if (dev->vkGipa && dev->vkInst) {
    dev->vkGetPhysicalDeviceMemoryProperties =
        (PFN_vkGetPhysicalDeviceMemoryProperties)dev->vkGipa(dev->vkInst, "vkGetPhysicalDeviceMemoryProperties");
  }
  if (dev->vkGdpa && dev->vkDev) {
    dev->vkCreateImage = (PFN_vkCreateImage)dev->vkGdpa(dev->vkDev, "vkCreateImage");
    dev->vkDestroyImage = (PFN_vkDestroyImage)dev->vkGdpa(dev->vkDev, "vkDestroyImage");
    dev->vkGetImageMemoryRequirements = (PFN_vkGetImageMemoryRequirements)dev->vkGdpa(dev->vkDev, "vkGetImageMemoryRequirements");
    dev->vkBindImageMemory = (PFN_vkBindImageMemory)dev->vkGdpa(dev->vkDev, "vkBindImageMemory");
    dev->vkGetImageSubresourceLayout = (PFN_vkGetImageSubresourceLayout)dev->vkGdpa(dev->vkDev, "vkGetImageSubresourceLayout");
    dev->vkAllocateMemory = (PFN_vkAllocateMemory)dev->vkGdpa(dev->vkDev, "vkAllocateMemory");
    dev->vkFreeMemory = (PFN_vkFreeMemory)dev->vkGdpa(dev->vkDev, "vkFreeMemory");
    dev->vkDestroyCommandPool = (PFN_vkDestroyCommandPool)dev->vkGdpa(dev->vkDev, "vkDestroyCommandPool");
    dev->vkDestroyFence = (PFN_vkDestroyFence)dev->vkGdpa(dev->vkDev, "vkDestroyFence");
    dev->vkDeviceWaitIdle = (PFN_vkDeviceWaitIdle)dev->vkGdpa(dev->vkDev, "vkDeviceWaitIdle");
  }
  return dev;
}
static void BackendDestroyRetiredItem(BackendDevice *dev, BackendRetiredRes *item) {
  uint32_t i;
  if (!item) return;
  if (item->res) ID3D12Resource_Release(item->res);
  if (dev && dev->vkDev) {
    if (item->extImage != VK_NULL_HANDLE && dev->vkDestroyImage) dev->vkDestroyImage(dev->vkDev, item->extImage, NULL);
    if (item->extMem != VK_NULL_HANDLE && dev->vkFreeMemory) dev->vkFreeMemory(dev->vkDev, item->extMem, NULL);
  }
  for (i = 0; i < item->fenceCount; ++i) {
    if (item->fences[i]) ID3D12Fence_Release(item->fences[i]);
  }
  free(item);
}
static int BackendRetiredItemReady(const BackendRetiredRes *item) {
  uint32_t i;
  for (i = 0; i < item->fenceCount; ++i) {
    if (item->fences[i] && ID3D12Fence_GetCompletedValue(item->fences[i]) < item->fenceVals[i]) return 0;
  }
  return 1;
}
void BackendReapRetired(BackendDevice *dev, int forceDrain) {
  BackendRetiredRes *readyHead = NULL;
  BackendRetiredRes *readyTail = NULL;
  BackendRetiredRes *cur, *prev, *next;
  if (!dev) return;
  EnterCriticalSection(&dev->retireLock);
  prev = NULL;
  cur = dev->retiredHead;
  while (cur) {
    next = cur->next;
    if (forceDrain || BackendRetiredItemReady(cur)) {
      if (prev) prev->next = next;
      else dev->retiredHead = next;
      if (cur == dev->retiredTail) dev->retiredTail = prev;
      if (dev->retiredCount > 0u) dev->retiredCount--;
      cur->next = NULL;
      if (readyTail) readyTail->next = cur;
      else readyHead = cur;
      readyTail = cur;
    } else {
      prev = cur;
    }
    cur = next;
  }
  LeaveCriticalSection(&dev->retireLock);
  while (readyHead) {
    next = readyHead->next;
    BackendDestroyRetiredItem(dev, readyHead);
    readyHead = next;
  }
}
void BackendDeviceDestroy(BackendDevice *dev) {
  if (!dev) return;
  if (dev->vkDev && dev->vkDeviceWaitIdle) dev->vkDeviceWaitIdle(dev->vkDev);
  BackendReapRetired(dev, 1);
  if (dev->presentReady && dev->vkDev) {
    if (dev->presentFence && dev->vkDestroyFence) dev->vkDestroyFence(dev->vkDev, dev->presentFence, NULL);
    if (dev->presentPool && dev->vkDestroyCommandPool) dev->vkDestroyCommandPool(dev->vkDev, dev->presentPool, NULL);
    dev->presentReady = 0;
  }
  if (dev->fallbackPresentQueue) {
    ID3D12CommandQueue_Release(dev->fallbackPresentQueue);
    dev->fallbackPresentQueue = NULL;
  }
  if (dev->d3d11) ID3D12Device11_Release(dev->d3d11);
  if (dev->d3d1) ID3D12Device1_Release(dev->d3d1);
  if (dev->d3d2) ID3D12Device2_Release(dev->d3d2);
  if (dev->d3d) ID3D12Device_Release(dev->d3d);
  if (dev->d3d4) ID3D12Device4_Release(dev->d3d4);
  DeleteCriticalSection(&dev->retireLock);
  DeleteCriticalSection(&dev->queueLock);
  free(dev);
}
int BackendCheckFormatSupport(BackendDevice *dev, uint32_t dxgiFormat, uint32_t *outSupport1, uint32_t *outSupport2) {
  D3D12_FEATURE_DATA_FORMAT_SUPPORT fs;
  HRESULT hr;
  if (outSupport1) *outSupport1 = 0u;
  if (outSupport2) *outSupport2 = 0u;
  if (!dev || !dev->d3d) return (int)E_INVALIDARG;
  memset(&fs, 0, sizeof(fs));
  fs.Format = (DXGI_FORMAT)dxgiFormat;
  hr = ID3D12Device_CheckFeatureSupport(dev->d3d, D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs));
  if (FAILED(hr)) return (int)hr;
  if (outSupport1) *outSupport1 = (uint32_t)fs.Support1;
  if (outSupport2) *outSupport2 = (uint32_t)fs.Support2;
  return 0;
}
int BackendCheckMsaaQualityLevels(BackendDevice *dev, uint32_t dxgiFormat, uint32_t sampleCount, uint32_t flags, uint32_t *outNumQualityLevels) {
  D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS mq;
  HRESULT hr;
  if (outNumQualityLevels) *outNumQualityLevels = 0u;
  if (!dev || !dev->d3d) return (int)E_INVALIDARG;
  memset(&mq, 0, sizeof(mq));
  mq.Format = (DXGI_FORMAT)dxgiFormat;
  mq.SampleCount = sampleCount;
  mq.Flags = (D3D12_MULTISAMPLE_QUALITY_LEVEL_FLAGS)flags;
  hr = ID3D12Device_CheckFeatureSupport(dev->d3d, D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &mq, sizeof(mq));
  if (FAILED(hr)) return (int)hr;
  if (outNumQualityLevels) *outNumQualityLevels = (uint32_t)mq.NumQualityLevels;
  return 0;
}
void BackendDeviceGetResAllocInfo(BackendDevice *dev, const ResourceDesc *desc, uint64_t *outSize, uint64_t *outAlign) {
  D3D12_RESOURCE_DESC d;
  D3D12_RESOURCE_ALLOCATION_INFO info;
  if (!dev || !dev->d3d || !desc) return;
  FillResourceDesc(&d, desc);
  info = ID3D12Device_GetResourceAllocationInfo(dev->d3d, 0, 1, &d);
  if (outSize) *outSize = info.SizeInBytes;
  if (outAlign) *outAlign = (info.SizeInBytes == UINT64_MAX) ? info.Alignment : (info.Alignment ? info.Alignment : 65536ULL);
}
void BackendResGetAllocInfo(BackendDevice *dev, BackendResource *res, uint64_t *outSize, uint64_t *outAlign) {
  D3D12_RESOURCE_DESC d;
  D3D12_RESOURCE_ALLOCATION_INFO info;
  if (!dev || !dev->d3d || !res || !res->res) return;
  d = ID3D12Resource_GetDesc(res->res);
  info = ID3D12Device_GetResourceAllocationInfo(dev->d3d, 0, 1, &d);
  if (outSize) *outSize = info.SizeInBytes;
  if (outAlign) *outAlign = (info.SizeInBytes == UINT64_MAX) ? info.Alignment : (info.Alignment ? info.Alignment : 65536ULL);
}
BackendQueue *BackendQueueCreate(BackendDevice *dev, uint32_t clType) {
  BackendQueue *q;
  D3D12_COMMAND_QUEUE_DESC qd;
  HRESULT hr;
  if (!dev || !dev->d3d) return NULL;
  q = (BackendQueue *)calloc(1, sizeof(*q));
  if (!q) return NULL;
  q->dev = dev;
  q->clType = clType;
  memset(&qd, 0, sizeof(qd));
  qd.Type = (D3D12_COMMAND_LIST_TYPE)clType;
  qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
  qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
  qd.NodeMask = 1;
  hr = ID3D12Device_CreateCommandQueue(dev->d3d, &qd, &IID_ID3D12CommandQueue, (void **)&q->q);
  if (FAILED(hr) || !q->q) {
    free(q);
    return NULL;
  }
  ID3D12Device_CreateFence(dev->d3d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&q->internalFence);
  EnterCriticalSection(&dev->queueLock);
  if (dev->queueCount < MAX_TRACKED_QUEUES) dev->queues[dev->queueCount++] = q;
  LeaveCriticalSection(&dev->queueLock);
  return q;
}
void BackendQueueDestroy(BackendQueue *q) {
  BackendDevice *dev;
  uint32_t i;
  if (!q) return;
  dev = q->dev;
  if (dev) {
    EnterCriticalSection(&dev->queueLock);
    for (i = 0; i < dev->queueCount; ++i) {
      if (dev->queues[i] == q) {
        dev->queues[i] = dev->queues[--dev->queueCount];
        break;
      }
    }
    LeaveCriticalSection(&dev->queueLock);
  }
  if (q->internalFence) ID3D12Fence_Release(q->internalFence);
  if (q->q) ID3D12CommandQueue_Release(q->q);
  free(q);
}
void BackendQueueExecute(BackendQueue *q, uint32_t count, BackendCmdList **lists) {
  ID3D12CommandList *stackBuf[16];
  ID3D12CommandList **arr;
  uint32_t i, n;
  if (!q || !q->q || !lists || count == 0) return;
  arr = (count <= 16u) ? stackBuf : (ID3D12CommandList **)calloc(count, sizeof(*arr));
  if (!arr) return;
  n = 0;
  for (i = 0; i < count; ++i) {
    if (lists[i] && lists[i]->cl) arr[n++] = (ID3D12CommandList *)lists[i]->cl;
  }
  if (n > 0) {
    ID3D12CommandQueue_ExecuteCommandLists(q->q, n, arr);
  }
  if (arr != stackBuf) free(arr);
  if (q->dev && q->dev->retiredCount > 0u) BackendReapRetired(q->dev, 0);
}
int BackendQueueSignalAsync(BackendQueue *q, BackendFence *f, uint64_t val) {
  HRESULT hr;
  if (!q || !q->q || !f || !f->fence) return -1;
  hr = ID3D12CommandQueue_Signal(q->q, f->fence, val);
  q->hasPendingExternalWait = 0;
  return SUCCEEDED(hr) ? 0 : -1;
}
int BackendQueueWaitAsync(BackendQueue *q, BackendFence *f, uint64_t val) {
  HRESULT hr;
  if (!q || !q->q || !f || !f->fence) return -1;
  hr = ID3D12CommandQueue_Wait(q->q, f->fence, val);
  return SUCCEEDED(hr) ? 0 : -1;
}
void BackendQueueSignal(BackendQueue *q, BackendFence *f, uint64_t val, int hasReadbackHeaps) {
  if (!q || !q->q || !f || !f->fence) return;
  ID3D12CommandQueue_Signal(q->q, f->fence, val);
  if (!q->hasPendingExternalWait) {
    (void)hasReadbackHeaps;
    BackendFenceWaitCpu(f, val);
  }
  q->hasPendingExternalWait = 0;
}
void BackendQueueWait(BackendQueue *q, BackendFence *f, uint64_t val) {
  if (!q || !q->q || !f || !f->fence) return;
  ID3D12CommandQueue_Wait(q->q, f->fence, val);
  q->hasPendingExternalWait = 1;
}
void BackendQueueUpdateTileMappings(BackendQueue *q, BackendResource *res, uint32_t numRegions, const TileCoord *coords,
                                    const TileRegionSize *sizes, BackendHeap *heap, uint32_t numRanges, const uint32_t *rangeFlags,
                                    const uint32_t *heapOffsets, const uint32_t *tileCounts, uint32_t flags) {
  D3D12_TILED_RESOURCE_COORDINATE *cArr = NULL;
  D3D12_TILE_REGION_SIZE *sArr = NULL;
  uint32_t i;
  if (!q || !q->q || !res || !res->res) return;
  if (numRegions > 0 && coords) {
    cArr = (D3D12_TILED_RESOURCE_COORDINATE *)calloc(numRegions, sizeof(*cArr));
    if (!cArr) return;
    for (i = 0; i < numRegions; ++i) {
      cArr[i].X = coords[i].x;
      cArr[i].Y = coords[i].y;
      cArr[i].Z = coords[i].z;
      cArr[i].Subresource = coords[i].subresource;
    }
  }
  if (numRegions > 0 && sizes) {
    sArr = (D3D12_TILE_REGION_SIZE *)calloc(numRegions, sizeof(*sArr));
    if (!sArr) {
      free(cArr);
      return;
    }
    for (i = 0; i < numRegions; ++i) {
      sArr[i].NumTiles = sizes[i].numTiles;
      sArr[i].UseBox = sizes[i].useBox ? TRUE : FALSE;
      sArr[i].Width = sizes[i].width;
      sArr[i].Height = sizes[i].height;
      sArr[i].Depth = sizes[i].depth;
    }
  }
  ID3D12CommandQueue_UpdateTileMappings(q->q, res->res, numRegions, cArr, sArr, heap ? heap->heap : NULL, numRanges,
                                        (const D3D12_TILE_RANGE_FLAGS *)rangeFlags, heapOffsets, tileCounts, (D3D12_TILE_MAPPING_FLAGS)flags);
  free(sArr);
  free(cArr);
}
void BackendQueueCopyTileMappings(BackendQueue *q, BackendResource *dst, const TileCoord *dstCoord, BackendResource *src, const TileCoord *srcCoord,
                                  const TileRegionSize *size, uint32_t flags) {
  D3D12_TILED_RESOURCE_COORDINATE dc, sc;
  D3D12_TILE_REGION_SIZE rs;
  if (!q || !q->q || !dst || !dst->res || !src || !src->res || !dstCoord || !srcCoord || !size) return;
  dc.X = dstCoord->x;
  dc.Y = dstCoord->y;
  dc.Z = dstCoord->z;
  dc.Subresource = dstCoord->subresource;
  sc.X = srcCoord->x;
  sc.Y = srcCoord->y;
  sc.Z = srcCoord->z;
  sc.Subresource = srcCoord->subresource;
  rs.NumTiles = size->numTiles;
  rs.UseBox = size->useBox ? TRUE : FALSE;
  rs.Width = size->width;
  rs.Height = size->height;
  rs.Depth = size->depth;
  ID3D12CommandQueue_CopyTileMappings(q->q, dst->res, &dc, src->res, &sc, &rs, (D3D12_TILE_MAPPING_FLAGS)flags);
}
BackendAllocator *BackendAllocatorCreate(BackendDevice *dev, uint32_t clType) {
  BackendAllocator *a;
  HRESULT hr;
  if (!dev || !dev->d3d) return NULL;
  a = (BackendAllocator *)calloc(1, sizeof(*a));
  if (!a) return NULL;
  a->dev = dev;
  a->clType = clType;
  hr = ID3D12Device_CreateCommandAllocator(dev->d3d, (D3D12_COMMAND_LIST_TYPE)clType, &IID_ID3D12CommandAllocator, (void **)&a->alloc);
  if (FAILED(hr) || !a->alloc) {
    free(a);
    return NULL;
  }
  return a;
}
void BackendAllocatorDestroy(BackendAllocator *a) {
  if (!a) return;
  if (a->alloc) ID3D12CommandAllocator_Release(a->alloc);
  free(a);
}
void BackendAllocatorReset(BackendDevice *dev, BackendAllocator *a) {
  HRESULT hr;
  if (!a || !a->alloc) return;
  hr = ID3D12CommandAllocator_Reset(a->alloc);
  if (FAILED(hr) && dev) {
    BackendDeviceWaitIdle(dev);
    ID3D12CommandAllocator_Reset(a->alloc);
  }
}
BackendCmdList *BackendCmdListCreate(BackendDevice *dev, uint32_t clType) {
  BackendCmdList *cl;
  HRESULT hr;
  if (!dev || !dev->d3d4) return NULL;
  cl = (BackendCmdList *)calloc(1, sizeof(*cl));
  if (!cl) return NULL;
  cl->dev = dev;
  cl->clType = clType;
  hr = ID3D12Device4_CreateCommandList1(dev->d3d4, 0, (D3D12_COMMAND_LIST_TYPE)clType, D3D12_COMMAND_LIST_FLAG_NONE,
                                        &IID_ID3D12GraphicsCommandList2, (void **)&cl->cl2);
  if (FAILED(hr) || !cl->cl2) {
    free(cl);
    return NULL;
  }
  ID3D12GraphicsCommandList2_QueryInterface(cl->cl2, &IID_ID3D12GraphicsCommandList, (void **)&cl->cl);
  ID3D12GraphicsCommandList2_QueryInterface(cl->cl2, &IID_ID3D12GraphicsCommandList1, (void **)&cl->cl1);
  ID3D12GraphicsCommandList2_QueryInterface(cl->cl2, &IID_ID3D12GraphicsCommandList8, (void **)&cl->cl8);
  if (!cl->cl) {
    BackendCmdListDestroy(cl);
    return NULL;
  }
  return cl;
}
void BackendCmdListDestroy(BackendCmdList *cl) {
  if (!cl) return;
  if (cl->cl8) ID3D12GraphicsCommandList8_Release(cl->cl8);
  if (cl->cl1) ID3D12GraphicsCommandList1_Release(cl->cl1);
  if (cl->cl) ID3D12GraphicsCommandList_Release(cl->cl);
  if (cl->cl2) ID3D12GraphicsCommandList2_Release(cl->cl2);
  free(cl);
}
int BackendCmdListReset(BackendCmdList *cl, BackendAllocator *alloc, BackendPso *pso) {
  HRESULT hr;
  if (!cl || !cl->cl || !alloc || !alloc->alloc) return (int)E_INVALIDARG;
  hr = ID3D12GraphicsCommandList_Reset(cl->cl, alloc->alloc, pso ? pso->pso : NULL);
  return SUCCEEDED(hr) ? 0 : (int)hr;
}
int BackendCmdListClose(BackendCmdList *cl) {
  HRESULT hr;
  if (!cl || !cl->cl) return (int)E_INVALIDARG;
  hr = ID3D12GraphicsCommandList_Close(cl->cl);
  return SUCCEEDED(hr) ? 0 : (int)hr;
}
BackendFence *BackendFenceCreate(BackendDevice *dev, uint64_t initialVal) {
  BackendFence *f;
  HRESULT hr;
  if (!dev || !dev->d3d) return NULL;
  f = (BackendFence *)calloc(1, sizeof(*f));
  if (!f) return NULL;
  hr = ID3D12Device_CreateFence(dev->d3d, initialVal, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f->fence);
  if (FAILED(hr) || !f->fence) {
    free(f);
    return NULL;
  }
  f->eventHandle = CreateEventW(NULL, FALSE, FALSE, NULL);
  return f;
}
void BackendFenceDestroy(BackendFence *f) {
  if (!f) return;
  if (f->eventHandle) CloseHandle(f->eventHandle);
  if (f->fence) ID3D12Fence_Release(f->fence);
  free(f);
}
void BackendFenceWaitCpu(BackendFence *f, uint64_t val) {
  if (!f || !f->fence) return;
  if (ID3D12Fence_GetCompletedValue(f->fence) >= val) return;
  if (f->eventHandle) {
    if (SUCCEEDED(ID3D12Fence_SetEventOnCompletion(f->fence, val, f->eventHandle))) WaitForSingleObject(f->eventHandle, 5000u);
  }
}
uint64_t BackendFenceGetCompletedValue(BackendFence *f) {
  if (!f || !f->fence) return 0ULL;
  return ID3D12Fence_GetCompletedValue(f->fence);
}
int BackendFenceSignalCpu(BackendFence *f, uint64_t val) {
  HRESULT hr;
  if (!f || !f->fence) return -1;
  hr = ID3D12Fence_Signal(f->fence, val);
  return SUCCEEDED(hr) ? 0 : -1;
}
int BackendFenceSetEvent(BackendFence *f, uint64_t val, void *win32Event) {
  HRESULT hr;
  if (!f || !f->fence) return -1;
  hr = ID3D12Fence_SetEventOnCompletion(f->fence, val, (HANDLE)win32Event);
  return SUCCEEDED(hr) ? 0 : -1;
}
int BackendResidency(BackendHeap *heap, BackendResource *resource, int resident) {
  ID3D12Device *d = (heap ? heap->dev : resource->dev)->d3d;
  ID3D12Pageable *p = heap ? (ID3D12Pageable *)heap->heap : (ID3D12Pageable *)resource->res;
  return resident ? ID3D12Device_MakeResident(d, 1, &p) : ID3D12Device_Evict(d, 1, &p);
}
int BackendPriority(BackendResource *resource, uint32_t priority) {
  ID3D12Pageable *p = (ID3D12Pageable *)resource->res;
  D3D12_RESIDENCY_PRIORITY level = (D3D12_RESIDENCY_PRIORITY)priority;
  return resource->dev->d3d1 ? ID3D12Device1_SetResidencyPriority(resource->dev->d3d1, 1, &p, &level) : E_NOINTERFACE;
}
void BackendDeviceWaitIdle(BackendDevice *dev) {
  uint32_t i;
  if (!dev) return;
  EnterCriticalSection(&dev->queueLock);
  for (i = 0; i < dev->queueCount; ++i) {
    BackendQueue *q = dev->queues[i];
    if (q && q->q) {
      if (vkd3d_acquire_vk_queue(q->q)) vkd3d_release_vk_queue(q->q);
    }
  }
  LeaveCriticalSection(&dev->queueLock);
  if (dev->vkDev && dev->vkDeviceWaitIdle) dev->vkDeviceWaitIdle(dev->vkDev);
}
BackendHeap *BackendHeapCreate(BackendDevice *dev, const HeapDesc *desc, int32_t *error) {
  BackendHeap *hp;
  D3D12_HEAP_DESC hd;
  HRESULT hr;
  *error = E_INVALIDARG;
  if (!dev || !dev->d3d || !desc) return NULL;
  *error = E_OUTOFMEMORY;
  hp = (BackendHeap *)calloc(1, sizeof(*hp));
  if (!hp) return NULL;
  hp->dev = dev;
  hp->cpuProp = desc->ddiCpuPageProperty;
  memset(&hd, 0, sizeof(hd));
  hd.SizeInBytes = desc->sizeBytes ? ((desc->sizeBytes + 65535ULL) & ~65535ULL) : 65536ULL;
  hd.Alignment = (desc->alignment > 65536ULL) ? D3D12_DEFAULT_MSAA_RESOURCE_PLACEMENT_ALIGNMENT : D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
  FillHeapProps(dev, &hd.Properties, desc, NULL);
  hd.Flags = TranslateDdiHeapAllowToDenyFlags(desc->ddiHeapFlags);
  hp->heapType = hd.Properties.Type;
  hr = ID3D12Device_CreateHeap(dev->d3d, &hd, &IID_ID3D12Heap, (void **)&hp->heap);
  if (FAILED(hr) || !hp->heap) {
    *error = FAILED(hr) ? hr : E_FAIL;
    free(hp);
    return NULL;
  }
  return hp;
}
void BackendHeapDestroy(BackendHeap *hp) {
  if (!hp) return;
  if (hp->heap) ID3D12Heap_Release(hp->heap);
  free(hp);
}
void *BackendHeapGetCpuPtr(BackendHeap *hp) {
  if (!hp || !hp->heap) return NULL;
  return vkd3d_wddm_heap_get_cpu_address(hp->heap);
}
BackendResource *BackendResCreateCommitted(BackendDevice *dev, const HeapDesc *hpDesc, const ResourceDesc *resDesc, const ClearValue *clearVal, int32_t *error) {
  BackendResource *r;
  D3D12_HEAP_PROPERTIES props;
  D3D12_RESOURCE_DESC rd;
  D3D12_CLEAR_VALUE cv;
  const D3D12_CLEAR_VALUE *pCv = NULL;
  HRESULT hr;
  *error = E_INVALIDARG;
  if (!dev || !dev->d3d || !hpDesc || !resDesc) return NULL;
  *error = E_OUTOFMEMORY;
  r = (BackendResource *)calloc(1, sizeof(*r));
  if (!r) return NULL;
  r->dev = dev;
  r->cpuProp = hpDesc->ddiCpuPageProperty;
  FillHeapProps(dev, &props, hpDesc, resDesc);
  FillResourceDesc(&rd, resDesc);
  if (rd.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && (props.Type == D3D12_HEAP_TYPE_UPLOAD || props.Type == D3D12_HEAP_TYPE_READBACK)) {
    rd.Flags &= ~(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  }
  if (clearVal && clearVal->valid && rd.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER &&
      (rd.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) != 0) {
    FillClearValue(&cv, clearVal);
    pCv = &cv;
  }
  hr = ID3D12Device_CreateCommittedResource(dev->d3d, &props, D3D12_HEAP_FLAG_NONE, &rd, (D3D12_RESOURCE_STATES)resDesc->initialState, pCv,
                                            &IID_ID3D12Resource, (void **)&r->res);
  if (FAILED(hr) || !r->res) {
    *error = FAILED(hr) ? hr : E_FAIL;
    free(r);
    return NULL;
  }
  return r;
}
BackendResource *BackendResCreatePlaced(BackendDevice *dev, BackendHeap *hp, uint64_t heapOffset, const ResourceDesc *resDesc,
                                        const ClearValue *clearVal, int32_t *error) {
  BackendResource *r;
  D3D12_RESOURCE_DESC rd;
  D3D12_CLEAR_VALUE cv;
  const D3D12_CLEAR_VALUE *pCv = NULL;
  HRESULT hr;
  *error = E_INVALIDARG;
  if (!dev || !dev->d3d || !hp || !hp->heap || !resDesc) return NULL;
  *error = E_OUTOFMEMORY;
  r = (BackendResource *)calloc(1, sizeof(*r));
  if (!r) return NULL;
  r->dev = dev;
  r->cpuProp = hp->cpuProp;
  FillResourceDesc(&rd, resDesc);
  if (rd.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && (hp->heapType == D3D12_HEAP_TYPE_UPLOAD || hp->heapType == D3D12_HEAP_TYPE_READBACK)) {
    rd.Flags &= ~(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  }
  if (clearVal && clearVal->valid && rd.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER &&
      (rd.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) != 0) {
    FillClearValue(&cv, clearVal);
    pCv = &cv;
  }
  hr = ID3D12Device_CreatePlacedResource(dev->d3d, hp->heap, heapOffset, &rd, (D3D12_RESOURCE_STATES)resDesc->initialState, pCv,
                                         &IID_ID3D12Resource, (void **)&r->res);
  if (FAILED(hr) || !r->res) {
    *error = FAILED(hr) ? hr : E_FAIL;
    free(r);
    return NULL;
  }
  return r;
}
BackendResource *BackendResCreateReserved(BackendDevice *dev, const ResourceDesc *resDesc, const ClearValue *clearVal, int32_t *error) {
  BackendResource *r;
  D3D12_RESOURCE_DESC rd;
  D3D12_CLEAR_VALUE cv;
  const D3D12_CLEAR_VALUE *pCv = NULL;
  HRESULT hr;
  *error = E_INVALIDARG;
  if (!dev || !dev->d3d || !resDesc) return NULL;
  *error = E_OUTOFMEMORY;
  r = (BackendResource *)calloc(1, sizeof(*r));
  if (!r) return NULL;
  r->dev = dev;
  FillResourceDesc(&rd, resDesc);
  if (rd.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) rd.Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE;
  if (clearVal && clearVal->valid && rd.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER &&
      (rd.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) != 0) {
    FillClearValue(&cv, clearVal);
    pCv = &cv;
  }
  hr = ID3D12Device_CreateReservedResource(dev->d3d, &rd, (D3D12_RESOURCE_STATES)resDesc->initialState, pCv, &IID_ID3D12Resource, (void **)&r->res);
  if (FAILED(hr) || !r->res) {
    *error = FAILED(hr) ? hr : E_FAIL;
    free(r);
    return NULL;
  }
  return r;
}
static void ClassifyLinearExternalFormat(DXGI_FORMAT fmt, int *outMutable, int *outSrgb) {
  int isMutable = 0;
  int isSrgb = 0;
  switch (fmt) {
  case DXGI_FORMAT_R32G32B32A32_TYPELESS:
  case DXGI_FORMAT_R32G32B32_TYPELESS:
  case DXGI_FORMAT_R16G16B16A16_TYPELESS:
  case DXGI_FORMAT_R32G32_TYPELESS:
  case DXGI_FORMAT_R10G10B10A2_TYPELESS:
  case DXGI_FORMAT_R8G8B8A8_TYPELESS:
  case DXGI_FORMAT_R16G16_TYPELESS:
  case DXGI_FORMAT_R32_TYPELESS:
  case DXGI_FORMAT_R8G8_TYPELESS:
  case DXGI_FORMAT_R16_TYPELESS:
  case DXGI_FORMAT_R8_TYPELESS:
  case DXGI_FORMAT_B8G8R8A8_TYPELESS:
  case DXGI_FORMAT_B8G8R8X8_TYPELESS:
    isMutable = 1;
    break;
  case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
  case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
  case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    isMutable = 1;
    isSrgb = 1;
    break;
  case DXGI_FORMAT_R8G8B8A8_UNORM:
  case DXGI_FORMAT_B8G8R8A8_UNORM:
  case DXGI_FORMAT_B8G8R8X8_UNORM:
    isMutable = 1;
    break;
  default:
    break;
  }
  if (outMutable) *outMutable = isMutable;
  if (outSrgb) *outSrgb = isSrgb;
}
BackendResource *ImportImage(BackendDevice *dev, const ResourceDesc *resDesc, uint64_t address, uint32_t *pitch, uint64_t *size, int opened) {
  D3D12_RESOURCE_DESC rd;
  VkFormat vkFmt;
  int isMutable = 0, isSrgb = 0;
  VkImageCreateInfo ici;
  VkImage vkImg = VK_NULL_HANDLE;
  VkDeviceMemory vkMem = VK_NULL_HANDLE;
  VkMemoryRequirements mr;
  VkPhysicalDeviceMemoryProperties mp;
  VkMemoryDedicatedAllocateInfo mdai;
  VkMemoryOpaqueCaptureAddressAllocateInfo replay = {VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO, NULL, address};
  VkMemoryAllocateInfo mai;
  VkImageSubresource subRes;
  VkSubresourceLayout subLayout;
  uint32_t memType;
  VkResult vr;
  HRESULT hr;
  BackendResource *r = NULL;
  if (!dev || !dev->d3d || !dev->vkDev || !dev->vkPhys || !resDesc || !dev->vkCreateImage || !dev->vkDestroyImage ||
      !dev->vkGetImageMemoryRequirements || !dev->vkAllocateMemory || !dev->vkFreeMemory || !dev->vkBindImageMemory ||
      !dev->vkGetImageSubresourceLayout || !dev->vkGetPhysicalDeviceMemoryProperties)
    return NULL;
  FillResourceDesc(&rd, resDesc);
  rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  rd.Alignment = 0ULL;
  if (rd.Width == 0ULL) rd.Width = 1ULL;
  if (rd.Height == 0u) rd.Height = 1u;
  rd.DepthOrArraySize = 1u;
  rd.MipLevels = 1u;
  rd.SampleDesc.Count = 1u;
  rd.SampleDesc.Quality = 0u;
  rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  vkFmt = vkd3d_get_vk_format(rd.Format);
  if (vkFmt == VK_FORMAT_UNDEFINED) {
    return NULL;
  }
  ClassifyLinearExternalFormat(rd.Format, &isMutable, &isSrgb);
  memset(&ici, 0, sizeof(ici));
  ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  if (isMutable) ici.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
  ici.imageType = VK_IMAGE_TYPE_2D;
  ici.format = vkFmt;
  ici.extent.width = (uint32_t)rd.Width;
  ici.extent.height = rd.Height;
  ici.extent.depth = 1u;
  ici.mipLevels = 1u;
  ici.arrayLayers = 1u;
  ici.samples = VK_SAMPLE_COUNT_1_BIT;
  ici.tiling = VK_IMAGE_TILING_LINEAR;
  ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  if (rd.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) ici.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  if ((rd.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) && !isSrgb) ici.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  vr = dev->vkCreateImage(dev->vkDev, &ici, NULL, &vkImg);
  if (vr != VK_SUCCESS || vkImg == VK_NULL_HANDLE) {
    return NULL;
  }
  memset(&mr, 0, sizeof(mr));
  dev->vkGetImageMemoryRequirements(dev->vkDev, vkImg, &mr);
  dev->vkGetPhysicalDeviceMemoryProperties(dev->vkPhys, &mp);
  memset(&subRes, 0, sizeof(subRes));
  subRes.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  dev->vkGetImageSubresourceLayout(dev->vkDev, vkImg, &subRes, &subLayout);
  if (!address) {
    *pitch = (uint32_t)subLayout.rowPitch;
    *size = mr.size;
    goto fail;
  }
  if (subLayout.offset || *pitch != subLayout.rowPitch || *size < mr.size) goto fail;
  memType = FindMemoryType(&mp, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (memType == UINT32_MAX) memType = FindMemoryType(&mp, mr.memoryTypeBits, 0u);
  if (memType == UINT32_MAX) goto fail;
  memset(&mdai, 0, sizeof(mdai));
  mdai.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
  mdai.image = vkImg;
  memset(&mai, 0, sizeof(mai));
  mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  mai.allocationSize = mr.size;
  mai.memoryTypeIndex = memType;
  mai.pNext = &mdai;
  mdai.pNext = &replay;
  vr = dev->vkAllocateMemory(dev->vkDev, &mai, NULL, &vkMem);
  if (vr != VK_SUCCESS || vkMem == VK_NULL_HANDLE) {
    goto fail;
  }
  vr = dev->vkBindImageMemory(dev->vkDev, vkImg, vkMem, 0);
  if (vr != VK_SUCCESS) {
    goto fail;
  }
  r = (BackendResource *)calloc(1, sizeof(*r));
  if (!r) goto fail;
  r->dev = dev;
  r->extImage = vkImg;
  r->extMem = vkMem;
  hr = vkd3d_wddm_create_borrowed_image_resource(dev->d3d, &rd, vkImg, opened, (D3D12_RESOURCE_STATES)resDesc->initialState, &r->res);
  if (FAILED(hr) || !r->res) {
    free(r);
    r = NULL;
    goto fail;
  }
  return r;
fail:
  if (vkMem != VK_NULL_HANDLE) dev->vkFreeMemory(dev->vkDev, vkMem, NULL);
  if (vkImg != VK_NULL_HANDLE) dev->vkDestroyImage(dev->vkDev, vkImg, NULL);
  return NULL;
}
void BackendResDestroy(BackendResource *res) {
  BackendDevice *dev;
  int hasExt;
  if (!res) return;
  dev = res->dev;
  hasExt = (res->extImage != VK_NULL_HANDLE || res->extMem != VK_NULL_HANDLE);
  if (hasExt && dev && dev->vkDev) {
    BackendRetiredRes *item;
    uint32_t i;
    BackendReapRetired(dev, 0);
    item = (BackendRetiredRes *)calloc(1, sizeof(*item));
    if (item) {
      item->res = res->res;
      item->extImage = res->extImage;
      item->extMem = res->extMem;
      EnterCriticalSection(&dev->queueLock);
      for (i = 0; i < dev->queueCount && item->fenceCount < MAX_TRACKED_QUEUES; ++i) {
        BackendQueue *q = dev->queues[i];
        if (q && q->q && q->internalFence) {
          uint64_t nextVal = ++q->internalVal;
          if (SUCCEEDED(ID3D12CommandQueue_Signal(q->q, q->internalFence, nextVal))) {
            ID3D12Fence_AddRef(q->internalFence);
            item->fences[item->fenceCount] = q->internalFence;
            item->fenceVals[item->fenceCount] = nextVal;
            item->fenceCount++;
          }
        }
      }
      LeaveCriticalSection(&dev->queueLock);
      if (item->fenceCount == 0u || BackendRetiredItemReady(item)) {
        BackendDestroyRetiredItem(dev, item);
      } else {
        EnterCriticalSection(&dev->retireLock);
        if (dev->retiredTail) dev->retiredTail->next = item;
        else dev->retiredHead = item;
        dev->retiredTail = item;
        dev->retiredCount++;
        LeaveCriticalSection(&dev->retireLock);
      }
      free(res);
      return;
    }
    BackendDeviceWaitIdle(dev);
    if (res->res) ID3D12Resource_Release(res->res);
    if (res->extImage != VK_NULL_HANDLE && dev->vkDestroyImage) dev->vkDestroyImage(dev->vkDev, res->extImage, NULL);
    if (res->extMem != VK_NULL_HANDLE && dev->vkFreeMemory) dev->vkFreeMemory(dev->vkDev, res->extMem, NULL);
    free(res);
    return;
  }
  if (res->res) ID3D12Resource_Release(res->res);
  free(res);
}
uint64_t BackendResGetGpuVa(BackendResource *res) {
  if (!res || !res->res) return 0ULL;
  return ID3D12Resource_GetGPUVirtualAddress(res->res);
}
void *BackendResGetCpuPtr(BackendResource *res) {
  void *ptr = NULL;
  if (!res || !res->res) return NULL;
  ptr = vkd3d_wddm_resource_get_cpu_address(res->res);
  if (ptr) return ptr;
  if (SUCCEEDED(ID3D12Resource_Map(res->res, 0, NULL, &ptr)) && ptr) return ptr;
  return NULL;
}
int BackendResMap(BackendResource *res, uint32_t subresource, void **outPtr) {
  HRESULT hr;
  if (outPtr) *outPtr = NULL;
  if (!res || !res->res) return (int)E_INVALIDARG;
  hr = ID3D12Resource_Map(res->res, subresource, NULL, outPtr);
  return SUCCEEDED(hr) ? 0 : (int)hr;
}
void BackendResUnmap(BackendResource *res, uint32_t subresource) {
  if (!res || !res->res) return;
  ID3D12Resource_Unmap(res->res, subresource, NULL);
}
void *BackendResAcquireCpuPtr(BackendResource *res) {
  void *ptr = NULL;
  if (!res || !res->res) return NULL;
  if (FAILED(vkd3d_acquire_resource_cpu_pointer(res->res, &ptr))) return NULL;
  return ptr;
}
int BackendResGetSubresourceLayout(BackendResource *res, uint32_t subresource, uint64_t *outOffset, uint32_t *outRowPitch,
                                   uint32_t *outDepthPitch) {
  UINT64 off = 0, rowPitch = 0, depthPitch = 0;
  if (outOffset) *outOffset = 0ULL;
  if (outRowPitch) *outRowPitch = 0u;
  if (outDepthPitch) *outDepthPitch = 0u;
  if (!res || !res->res) return -1;
  if (FAILED(vkd3d_get_resource_subresource_layout(res->res, subresource, &off, &rowPitch, &depthPitch))) return -1;
  if (outOffset) *outOffset = (uint64_t)off;
  if (outRowPitch) *outRowPitch = (uint32_t)rowPitch;
  if (outDepthPitch) *outDepthPitch = (uint32_t)depthPitch;
  return 0;
}
int BackendResFlushCpuWrites(BackendResource *res) {
  HRESULT hr;
  if (!res || !res->res) return 0;
  hr = vkd3d_flush_resource_cpu_writes(res->res);
  return SUCCEEDED(hr) ? 0 : (int)hr;
}
void BackendResGetMipPacking(BackendDevice *dev, BackendResource *res, uint32_t *outNumPackedMips, uint32_t *outNumTilesForPackedMips) {
  D3D12_PACKED_MIP_INFO packed;
  UINT numSub = 0;
  if (outNumPackedMips) *outNumPackedMips = 0u;
  if (outNumTilesForPackedMips) *outNumTilesForPackedMips = 0u;
  if (!dev || !dev->d3d || !res || !res->res) return;
  memset(&packed, 0, sizeof(packed));
  ID3D12Device_GetResourceTiling(dev->d3d, res->res, NULL, &packed, NULL, &numSub, 0, NULL);
  if (outNumPackedMips) *outNumPackedMips = (uint32_t)packed.NumPackedMips;
  if (outNumTilesForPackedMips) *outNumTilesForPackedMips = (uint32_t)packed.NumTilesForPackedMips;
}
uint32_t BackendGetDescIncrement(BackendDevice *dev, uint32_t type) {
  if (!dev || !dev->d3d) return 64u;
  return ID3D12Device_GetDescriptorHandleIncrementSize(dev->d3d, (D3D12_DESCRIPTOR_HEAP_TYPE)type);
}
BackendDescHeap *BackendDescHeapCreate(BackendDevice *dev, uint32_t type, uint32_t numDescs, uint32_t shaderVisible, uint64_t *outCpuStart,
                                       uint64_t *outGpuStart, int32_t *error) {
  BackendDescHeap *dh;
  D3D12_DESCRIPTOR_HEAP_DESC d;
  D3D12_CPU_DESCRIPTOR_HANDLE cpuH;
  D3D12_GPU_DESCRIPTOR_HANDLE gpuH;
  HRESULT hr;
  if (outCpuStart) *outCpuStart = 0ULL;
  if (outGpuStart) *outGpuStart = 0ULL;
  *error = E_INVALIDARG;
  if (!dev || !dev->d3d) return NULL;
  *error = E_OUTOFMEMORY;
  dh = (BackendDescHeap *)calloc(1, sizeof(*dh));
  if (!dh) return NULL;
  dh->dev = dev;
  memset(&d, 0, sizeof(d));
  d.Type = (D3D12_DESCRIPTOR_HEAP_TYPE)type;
  d.NumDescriptors = numDescs;
  d.Flags = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
  d.NodeMask = 1;
  hr = ID3D12Device_CreateDescriptorHeap(dev->d3d, &d, &IID_ID3D12DescriptorHeap, (void **)&dh->heap);
  if (FAILED(hr) || !dh->heap) {
    *error = FAILED(hr) ? hr : E_FAIL;
    free(dh);
    return NULL;
  }
  cpuH = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(dh->heap);
  if (outCpuStart) *outCpuStart = (uint64_t)(uintptr_t)cpuH.ptr;
  if (shaderVisible) {
    gpuH = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(dh->heap);
    if (outGpuStart) *outGpuStart = gpuH.ptr;
  }
  return dh;
}
void BackendDescHeapDestroy(BackendDescHeap *dh) {
  if (!dh) return;
  if (dh->heap) ID3D12DescriptorHeap_Release(dh->heap);
  free(dh);
}
void BackendCreateCbv(BackendDevice *dev, uint64_t gpuVa, uint32_t sizeBytes, uint64_t dstCpu) {
  D3D12_CONSTANT_BUFFER_VIEW_DESC d;
  D3D12_CPU_DESCRIPTOR_HANDLE h;
  if (!dev || !dev->d3d || !dstCpu) return;
  d.BufferLocation = gpuVa;
  d.SizeInBytes = sizeBytes;
  h.ptr = (SIZE_T)(uintptr_t)dstCpu;
  ID3D12Device_CreateConstantBufferView(dev->d3d, (gpuVa || sizeBytes) ? &d : NULL, h);
}
void BackendCreateSrv(BackendDevice *dev, BackendResource *res, const SrvDesc *desc, uint64_t dstCpu) {
  D3D12_SHADER_RESOURCE_VIEW_DESC d;
  D3D12_CPU_DESCRIPTOR_HANDLE h;
  if (!dev || !dev->d3d || !desc || !dstCpu) return;
  memset(&d, 0, sizeof(d));
  d.Format = (DXGI_FORMAT)desc->format;
  d.Shader4ComponentMapping = desc->shader4Mapping;
  switch (desc->ddiDim) {
  case 1u:
    d.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    d.Buffer.FirstElement = desc->firstElement;
    d.Buffer.NumElements = desc->numElements;
    d.Buffer.StructureByteStride = desc->structStride;
    d.Buffer.Flags = (D3D12_BUFFER_SRV_FLAGS)desc->bufFlags;
    break;
  case 2u:
    if (desc->isArray) {
      d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1DARRAY;
      d.Texture1DArray.MostDetailedMip = desc->mostDetailedMip;
      d.Texture1DArray.MipLevels = desc->mipLevels;
      d.Texture1DArray.FirstArraySlice = desc->firstArraySlice;
      d.Texture1DArray.ArraySize = desc->arraySize ? desc->arraySize : 1u;
      d.Texture1DArray.ResourceMinLODClamp = desc->minLODClamp;
    } else {
      d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1D;
      d.Texture1D.MostDetailedMip = desc->mostDetailedMip;
      d.Texture1D.MipLevels = desc->mipLevels;
      d.Texture1D.ResourceMinLODClamp = desc->minLODClamp;
    }
    break;
  case 3u:
    if (desc->isMultisample) {
      if (desc->isArray) {
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY;
        d.Texture2DMSArray.FirstArraySlice = desc->firstArraySlice;
        d.Texture2DMSArray.ArraySize = desc->arraySize ? desc->arraySize : 1u;
      } else {
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
      }
    } else if (desc->isArray) {
      d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
      d.Texture2DArray.MostDetailedMip = desc->mostDetailedMip;
      d.Texture2DArray.MipLevels = desc->mipLevels;
      d.Texture2DArray.FirstArraySlice = desc->firstArraySlice;
      d.Texture2DArray.ArraySize = desc->arraySize ? desc->arraySize : 1u;
      d.Texture2DArray.PlaneSlice = desc->planeSlice;
      d.Texture2DArray.ResourceMinLODClamp = desc->minLODClamp;
    } else {
      d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      d.Texture2D.MostDetailedMip = desc->mostDetailedMip;
      d.Texture2D.MipLevels = desc->mipLevels;
      d.Texture2D.PlaneSlice = desc->planeSlice;
      d.Texture2D.ResourceMinLODClamp = desc->minLODClamp;
    }
    break;
  case 4u:
    d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
    d.Texture3D.MostDetailedMip = desc->mostDetailedMip;
    d.Texture3D.MipLevels = desc->mipLevels;
    d.Texture3D.ResourceMinLODClamp = desc->minLODClamp;
    break;
  case 5u:
    if (desc->isArray || (desc->arraySize > 1u && desc->arraySize != 0xFFFFFFFFu) || desc->firstArraySlice > 0u) {
      d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
      d.TextureCubeArray.MostDetailedMip = desc->mostDetailedMip;
      d.TextureCubeArray.MipLevels = desc->mipLevels;
      d.TextureCubeArray.First2DArrayFace = desc->firstArraySlice;
      d.TextureCubeArray.NumCubes = desc->arraySize ? desc->arraySize : 1u;
      d.TextureCubeArray.ResourceMinLODClamp = desc->minLODClamp;
    } else {
      d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
      d.TextureCube.MostDetailedMip = desc->mostDetailedMip;
      d.TextureCube.MipLevels = desc->mipLevels;
      d.TextureCube.ResourceMinLODClamp = desc->minLODClamp;
    }
    break;
  default:
    return;
  }
  h.ptr = (SIZE_T)(uintptr_t)dstCpu;
  ID3D12Device_CreateShaderResourceView(dev->d3d, res ? res->res : NULL, &d, h);
}
void BackendCreateUav(BackendDevice *dev, BackendResource *res, const UavDesc *desc, uint64_t dstCpu) {
  D3D12_UNORDERED_ACCESS_VIEW_DESC d;
  D3D12_CPU_DESCRIPTOR_HANDLE h;
  if (!dev || !dev->d3d || !desc || !dstCpu) return;
  memset(&d, 0, sizeof(d));
  d.Format = (DXGI_FORMAT)desc->format;
  switch (desc->ddiDim) {
  case 1u:
    d.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    d.Buffer.FirstElement = desc->firstElement;
    d.Buffer.NumElements = desc->numElements;
    d.Buffer.StructureByteStride = desc->structStride;
    d.Buffer.CounterOffsetInBytes = desc->counterOffsetBytes;
    d.Buffer.Flags = (D3D12_BUFFER_UAV_FLAGS)desc->bufFlags;
    break;
  case 2u:
    if (desc->isArray) {
      d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1DARRAY;
      d.Texture1DArray.MipSlice = desc->mipSlice;
      d.Texture1DArray.FirstArraySlice = desc->firstArrayOrW;
      d.Texture1DArray.ArraySize = desc->arrayOrWSize ? desc->arrayOrWSize : 1u;
    } else {
      d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1D;
      d.Texture1D.MipSlice = desc->mipSlice;
    }
    break;
  case 3u:
    if (desc->isArray) {
      d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
      d.Texture2DArray.MipSlice = desc->mipSlice;
      d.Texture2DArray.FirstArraySlice = desc->firstArrayOrW;
      d.Texture2DArray.ArraySize = desc->arrayOrWSize ? desc->arrayOrWSize : 1u;
      d.Texture2DArray.PlaneSlice = desc->planeSlice;
    } else {
      d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
      d.Texture2D.MipSlice = desc->mipSlice;
      d.Texture2D.PlaneSlice = desc->planeSlice;
    }
    break;
  case 4u:
    d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
    d.Texture3D.MipSlice = desc->mipSlice;
    d.Texture3D.FirstWSlice = desc->firstArrayOrW;
    d.Texture3D.WSize = desc->arrayOrWSize;
    break;
  default:
    return;
  }
  h.ptr = (SIZE_T)(uintptr_t)dstCpu;
  ID3D12Device_CreateUnorderedAccessView(dev->d3d, res ? res->res : NULL, desc->counterRes ? desc->counterRes->res : NULL, &d, h);
}
void BackendCreateRtv(BackendDevice *dev, BackendResource *res, const RtvDesc *desc, uint64_t dstCpu) {
  D3D12_RENDER_TARGET_VIEW_DESC d;
  D3D12_CPU_DESCRIPTOR_HANDLE h;
  if (!dev || !dev->d3d || !desc || !dstCpu) return;
  memset(&d, 0, sizeof(d));
  d.Format = (DXGI_FORMAT)desc->format;
  switch (desc->ddiDim) {
  case 1u:
    d.ViewDimension = D3D12_RTV_DIMENSION_BUFFER;
    d.Buffer.FirstElement = desc->firstElement;
    d.Buffer.NumElements = desc->numElements;
    break;
  case 2u:
    if (desc->isArray) {
      d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE1DARRAY;
      d.Texture1DArray.MipSlice = desc->mipSlice;
      d.Texture1DArray.FirstArraySlice = desc->firstArrayOrW;
      d.Texture1DArray.ArraySize = desc->arrayOrWSize ? desc->arrayOrWSize : 1u;
    } else {
      d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE1D;
      d.Texture1D.MipSlice = desc->mipSlice;
    }
    break;
  case 3u:
  case 5u:
    if (desc->isMultisample) {
      if (desc->isArray) {
        d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY;
        d.Texture2DMSArray.FirstArraySlice = desc->firstArrayOrW;
        d.Texture2DMSArray.ArraySize = desc->arrayOrWSize ? desc->arrayOrWSize : 1u;
      } else {
        d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
      }
    } else if (desc->isArray || desc->ddiDim == 5u) {
      d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
      d.Texture2DArray.MipSlice = desc->mipSlice;
      d.Texture2DArray.FirstArraySlice = desc->firstArrayOrW;
      d.Texture2DArray.ArraySize = desc->arrayOrWSize ? desc->arrayOrWSize : 1u;
      d.Texture2DArray.PlaneSlice = desc->planeSlice;
    } else {
      d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
      d.Texture2D.MipSlice = desc->mipSlice;
      d.Texture2D.PlaneSlice = desc->planeSlice;
    }
    break;
  case 4u:
    d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
    d.Texture3D.MipSlice = desc->mipSlice;
    d.Texture3D.FirstWSlice = desc->firstArrayOrW;
    d.Texture3D.WSize = desc->arrayOrWSize;
    break;
  default:
    return;
  }
  h.ptr = (SIZE_T)(uintptr_t)dstCpu;
  ID3D12Device_CreateRenderTargetView(dev->d3d, res ? res->res : NULL, &d, h);
}
void BackendCreateDsv(BackendDevice *dev, BackendResource *res, const DsvDesc *desc, uint64_t dstCpu) {
  D3D12_DEPTH_STENCIL_VIEW_DESC d;
  D3D12_CPU_DESCRIPTOR_HANDLE h;
  if (!dev || !dev->d3d || !desc || !dstCpu) return;
  memset(&d, 0, sizeof(d));
  d.Format = (DXGI_FORMAT)desc->format;
  d.Flags = (D3D12_DSV_FLAGS)desc->flags;
  switch (desc->ddiDim) {
  case 2u:
    if (desc->isArray) {
      d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE1DARRAY;
      d.Texture1DArray.MipSlice = desc->mipSlice;
      d.Texture1DArray.FirstArraySlice = desc->firstArraySlice;
      d.Texture1DArray.ArraySize = desc->arraySize ? desc->arraySize : 1u;
    } else {
      d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE1D;
      d.Texture1D.MipSlice = desc->mipSlice;
    }
    break;
  case 3u:
  case 5u:
    if (desc->isMultisample) {
      if (desc->isArray) {
        d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY;
        d.Texture2DMSArray.FirstArraySlice = desc->firstArraySlice;
        d.Texture2DMSArray.ArraySize = desc->arraySize ? desc->arraySize : 1u;
      } else {
        d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS;
      }
    } else if (desc->isArray || desc->ddiDim == 5u) {
      d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
      d.Texture2DArray.MipSlice = desc->mipSlice;
      d.Texture2DArray.FirstArraySlice = desc->firstArraySlice;
      d.Texture2DArray.ArraySize = desc->arraySize ? desc->arraySize : 1u;
    } else {
      d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
      d.Texture2D.MipSlice = desc->mipSlice;
    }
    break;
  default:
    return;
  }
  h.ptr = (SIZE_T)(uintptr_t)dstCpu;
  ID3D12Device_CreateDepthStencilView(dev->d3d, res ? res->res : NULL, &d, h);
}
void BackendCreateSampler(BackendDevice *dev, const SamplerDesc *desc, uint64_t dstCpu, int extended) {
  D3D12_CPU_DESCRIPTOR_HANDLE h;
  if (!dev || !dev->d3d || !desc || !dstCpu) return;
  h.ptr = (SIZE_T)(uintptr_t)dstCpu;
  D3D12_SAMPLER_DESC d = {0};
  d.Filter = (D3D12_FILTER)desc->filter;
  d.AddressU = (D3D12_TEXTURE_ADDRESS_MODE)desc->addressU;
  d.AddressV = (D3D12_TEXTURE_ADDRESS_MODE)desc->addressV;
  d.AddressW = (D3D12_TEXTURE_ADDRESS_MODE)desc->addressW;
  d.MipLODBias = desc->mipLODBias;
  d.MaxAnisotropy = desc->maxAnisotropy;
  d.ComparisonFunc = (D3D12_COMPARISON_FUNC)desc->comparisonFunc;
  memcpy(d.BorderColor, desc->borderColor, sizeof(d.BorderColor));
  d.MinLOD = desc->minLOD;
  d.MaxLOD = desc->maxLOD;
  if (extended && dev->d3d11) {
    D3D12_SAMPLER_DESC2 d2 = {0};
    _Static_assert(offsetof(D3D12_SAMPLER_DESC2, Flags) == sizeof(d), "Sampler layout");
    memcpy(&d2, &d, sizeof(d));
    d2.Flags = (D3D12_SAMPLER_FLAGS)desc->flags;
    ID3D12Device11_CreateSampler2(dev->d3d11, &d2, h);
  } else ID3D12Device_CreateSampler(dev->d3d, &d, h);
}
void BackendCopyDescriptors(BackendDevice *dev, uint32_t numDst, const uint64_t *dstStarts, const uint32_t *dstSizes, uint32_t numSrc,
                            const uint64_t *srcStarts, const uint32_t *srcSizes, uint32_t heapType) {
  D3D12_CPU_DESCRIPTOR_HANDLE stackDst[16], stackSrc[16];
  D3D12_CPU_DESCRIPTOR_HANDLE *dArr, *sArr;
  uint32_t i;
  if (!dev || !dev->d3d || numDst == 0 || numSrc == 0 || !dstStarts || !srcStarts) return;
  dArr = (numDst <= 16u) ? stackDst : (D3D12_CPU_DESCRIPTOR_HANDLE *)calloc(numDst, sizeof(*dArr));
  sArr = (numSrc <= 16u) ? stackSrc : (D3D12_CPU_DESCRIPTOR_HANDLE *)calloc(numSrc, sizeof(*sArr));
  if (dArr && sArr) {
    for (i = 0; i < numDst; ++i)
      dArr[i].ptr = (SIZE_T)(uintptr_t)dstStarts[i];
    for (i = 0; i < numSrc; ++i)
      sArr[i].ptr = (SIZE_T)(uintptr_t)srcStarts[i];
    ID3D12Device_CopyDescriptors(dev->d3d, numDst, dArr, dstSizes, numSrc, sArr, srcSizes, (D3D12_DESCRIPTOR_HEAP_TYPE)heapType);
  }
  if (dArr && dArr != stackDst) free(dArr);
  if (sArr && sArr != stackSrc) free(sArr);
}
void BackendCopyDescriptorsSimple(BackendDevice *dev, uint32_t count, uint64_t dstStart, uint64_t srcStart, uint32_t heapType) {
  D3D12_CPU_DESCRIPTOR_HANDLE d, s;
  if (!dev || !dev->d3d || count == 0 || !dstStart || !srcStart) return;
  d.ptr = (SIZE_T)(uintptr_t)dstStart;
  s.ptr = (SIZE_T)(uintptr_t)srcStart;
  ID3D12Device_CopyDescriptorsSimple(dev->d3d, count, d, s, (D3D12_DESCRIPTOR_HEAP_TYPE)heapType);
}
BackendRootSig *BackendRootSigCreate(BackendDevice *dev, const RootSigDesc *desc) {
  D3D12_VERSIONED_ROOT_SIGNATURE_DESC vrs;
  D3D12_ROOT_PARAMETER1 *params = NULL;
  D3D12_DESCRIPTOR_RANGE1 *allRanges = NULL;
  D3D12_STATIC_SAMPLER_DESC *samplers = NULL;
  ID3DBlob *blob = NULL;
  ID3DBlob *errBlob = NULL;
  BackendRootSig *out = NULL;
  uint32_t totalRanges = 0, rangeCursor = 0;
  uint32_t i, j;
  HRESULT hr;
  if (!dev || !dev->d3d || !desc) return NULL;
  for (i = 0; i < desc->numParameters; ++i) {
    if (desc->parameters[i].parameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) totalRanges += desc->parameters[i].numRanges;
  }
  if (desc->numParameters > 0) {
    params = (D3D12_ROOT_PARAMETER1 *)calloc(desc->numParameters, sizeof(*params));
    if (!params) goto done;
  }
  if (totalRanges > 0) {
    allRanges = (D3D12_DESCRIPTOR_RANGE1 *)calloc(totalRanges, sizeof(*allRanges));
    if (!allRanges) goto done;
  }
  if (desc->numStaticSamplers > 0) {
    samplers = (D3D12_STATIC_SAMPLER_DESC *)calloc(desc->numStaticSamplers, sizeof(*samplers));
    if (!samplers) goto done;
  }
  for (i = 0; i < desc->numParameters; ++i) {
    const RootParam *sp = &desc->parameters[i];
    D3D12_ROOT_PARAMETER1 *dp = &params[i];
    dp->ParameterType = (D3D12_ROOT_PARAMETER_TYPE)sp->parameterType;
    dp->ShaderVisibility = (D3D12_SHADER_VISIBILITY)sp->shaderVisibility;
    if (sp->parameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) {
      dp->DescriptorTable.NumDescriptorRanges = sp->numRanges;
      dp->DescriptorTable.pDescriptorRanges = sp->numRanges ? &allRanges[rangeCursor] : NULL;
      for (j = 0; j < sp->numRanges; ++j) {
        const DescRange *sr = &sp->ranges[j];
        D3D12_DESCRIPTOR_RANGE1 *dr = &allRanges[rangeCursor++];
        dr->RangeType = (D3D12_DESCRIPTOR_RANGE_TYPE)sr->rangeType;
        dr->NumDescriptors = sr->numDescriptors;
        dr->BaseShaderRegister = sr->baseShaderRegister;
        dr->RegisterSpace = sr->registerSpace;
        dr->Flags = (D3D12_DESCRIPTOR_RANGE_FLAGS)sr->flags;
        dr->OffsetInDescriptorsFromTableStart = sr->offsetInDescriptorsFromTableStart;
      }
    } else if (sp->parameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS) {
      dp->Constants.ShaderRegister = sp->shaderRegister;
      dp->Constants.RegisterSpace = sp->registerSpace;
      dp->Constants.Num32BitValues = sp->num32BitValues;
    } else {
      dp->Descriptor.ShaderRegister = sp->shaderRegister;
      dp->Descriptor.RegisterSpace = sp->registerSpace;
      dp->Descriptor.Flags = (D3D12_ROOT_DESCRIPTOR_FLAGS)sp->descriptorFlags;
    }
  }
  for (i = 0; i < desc->numStaticSamplers; ++i) {
    const StaticSampler *ss = &desc->staticSamplers[i];
    D3D12_STATIC_SAMPLER_DESC *ds = &samplers[i];
    ds->Filter = (D3D12_FILTER)ss->filter;
    ds->AddressU = (D3D12_TEXTURE_ADDRESS_MODE)ss->addressU;
    ds->AddressV = (D3D12_TEXTURE_ADDRESS_MODE)ss->addressV;
    ds->AddressW = (D3D12_TEXTURE_ADDRESS_MODE)ss->addressW;
    ds->MipLODBias = ss->mipLODBias;
    ds->MaxAnisotropy = ss->maxAnisotropy;
    ds->ComparisonFunc = (D3D12_COMPARISON_FUNC)ss->comparisonFunc;
    ds->BorderColor = (D3D12_STATIC_BORDER_COLOR)ss->borderColor;
    ds->MinLOD = ss->minLOD;
    ds->MaxLOD = ss->maxLOD;
    ds->ShaderRegister = ss->shaderRegister;
    ds->RegisterSpace = ss->registerSpace;
    ds->ShaderVisibility = (D3D12_SHADER_VISIBILITY)ss->shaderVisibility;
  }
  memset(&vrs, 0, sizeof(vrs));
  vrs.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
  vrs.Desc_1_1.NumParameters = desc->numParameters;
  vrs.Desc_1_1.pParameters = params;
  vrs.Desc_1_1.NumStaticSamplers = desc->numStaticSamplers;
  vrs.Desc_1_1.pStaticSamplers = samplers;
  vrs.Desc_1_1.Flags = (D3D12_ROOT_SIGNATURE_FLAGS)desc->flags;
  hr = vkd3d_serialize_versioned_root_signature(&vrs, &blob, &errBlob);
  if (SUCCEEDED(hr) && blob) {
    out = (BackendRootSig *)calloc(1, sizeof(*out));
    if (out) {
      hr = ID3D12Device_CreateRootSignature(dev->d3d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&out->rs);
      if (FAILED(hr) || !out->rs) {
        free(out);
        out = NULL;
      }
    }
  }
done:
  if (errBlob) ID3D10Blob_Release(errBlob);
  if (blob) ID3D10Blob_Release(blob);
  free(samplers);
  free(allRanges);
  free(params);
  return out;
}
void BackendRootSigDestroy(BackendRootSig *rs) {
  if (!rs) return;
  if (rs->rs) ID3D12RootSignature_Release(rs->rs);
  free(rs);
}
#define ALIGN_PTR(x) (((x) + sizeof(void *) - 1u) & ~(sizeof(void *) - 1u))
#define APPEND_SO(buf, off, type_enum, T, val)                                                                                                     \
  do {                                                                                                                                             \
    struct {                                                                                                                                       \
      D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;                                                                                                    \
      T data;                                                                                                                                      \
    } _so;                                                                                                                                         \
    memset(&_so, 0, sizeof(_so));                                                                                                                  \
    _so.type = (type_enum);                                                                                                                        \
    _so.data = (val);                                                                                                                              \
    memcpy((buf) + (off), &_so, sizeof(_so));                                                                                                      \
    (off) += ALIGN_PTR(sizeof(_so));                                                                                                               \
  } while (0)
typedef struct GraphicsPsoBuild {
  D3D12_INPUT_ELEMENT_DESC *elems;
  D3D12_SO_DECLARATION_ENTRY *soEntries;
  D3D12_VIEW_INSTANCE_LOCATION *viLocs;
  uint8_t *streamBuf;
  size_t streamSize;
  D3D12_GRAPHICS_PIPELINE_STATE_DESC legacyDesc;
} GraphicsPsoBuild;
static void FreeGraphicsPsoBuild(GraphicsPsoBuild *b) {
  if (!b) return;
  free(b->streamBuf);
  free(b->viLocs);
  free(b->soEntries);
  free(b->elems);
  memset(b, 0, sizeof(*b));
}
static int BuildGraphicsPsoStream(const GraphicsPsoDesc *desc, GraphicsPsoBuild *b) {
  D3D12_GRAPHICS_PIPELINE_STATE_DESC *gpso;
  D3D12_DEPTH_STENCIL_DESC2 ds2;
  D3D12_RT_FORMAT_ARRAY rtf;
  D3D12_VIEW_INSTANCING_DESC vid;
  uint32_t i;
  size_t sz = 0;
  memset(b, 0, sizeof(*b));
  gpso = &b->legacyDesc;
  if (desc->numInputElements > 0 && desc->inputElements) {
    b->elems = (D3D12_INPUT_ELEMENT_DESC *)calloc(desc->numInputElements, sizeof(*b->elems));
    if (!b->elems) goto fail;
    for (i = 0; i < desc->numInputElements; ++i) {
      b->elems[i].SemanticName = "__WDDM_REG__";
      b->elems[i].SemanticIndex = desc->inputElements[i].inputRegister;
      b->elems[i].Format = (DXGI_FORMAT)desc->inputElements[i].format;
      b->elems[i].InputSlot = desc->inputElements[i].inputSlot;
      b->elems[i].AlignedByteOffset = desc->inputElements[i].alignedByteOffset;
      b->elems[i].InputSlotClass = (D3D12_INPUT_CLASSIFICATION)desc->inputElements[i].inputSlotClass;
      b->elems[i].InstanceDataStepRate = desc->inputElements[i].instanceDataStepRate;
    }
  }
  if (desc->so.numEntries > 0 && desc->so.entries) {
    b->soEntries = (D3D12_SO_DECLARATION_ENTRY *)calloc(desc->so.numEntries, sizeof(*b->soEntries));
    if (!b->soEntries) goto fail;
    for (i = 0; i < desc->so.numEntries; ++i) {
      b->soEntries[i].Stream = desc->so.entries[i].stream;
      b->soEntries[i].SemanticName = desc->so.entries[i].semanticName;
      b->soEntries[i].SemanticIndex = desc->so.entries[i].semanticIndex;
      b->soEntries[i].StartComponent = desc->so.entries[i].startComponent;
      b->soEntries[i].ComponentCount = desc->so.entries[i].componentCount;
      b->soEntries[i].OutputSlot = desc->so.entries[i].outputSlot;
    }
  }
  gpso->pRootSignature = desc->rootSig ? desc->rootSig->rs : NULL;
  gpso->VS.pShaderBytecode = desc->vs.code;
  gpso->VS.BytecodeLength = desc->vs.size;
  gpso->PS.pShaderBytecode = desc->ps.code;
  gpso->PS.BytecodeLength = desc->ps.size;
  gpso->DS.pShaderBytecode = desc->ds.code;
  gpso->DS.BytecodeLength = desc->ds.size;
  gpso->HS.pShaderBytecode = desc->hs.code;
  gpso->HS.BytecodeLength = desc->hs.size;
  gpso->GS.pShaderBytecode = desc->gs.code;
  gpso->GS.BytecodeLength = desc->gs.size;
  gpso->StreamOutput.pSODeclaration = b->soEntries;
  gpso->StreamOutput.NumEntries = desc->so.numEntries;
  gpso->StreamOutput.pBufferStrides = desc->so.bufferStrides;
  gpso->StreamOutput.NumStrides = desc->so.numStrides;
  gpso->StreamOutput.RasterizedStream = desc->so.rasterizedStream;
  gpso->BlendState.AlphaToCoverageEnable = desc->blend.alphaToCoverage ? TRUE : FALSE;
  gpso->BlendState.IndependentBlendEnable = desc->blend.independentBlend ? TRUE : FALSE;
  for (i = 0; i < 8u; ++i) {
    gpso->BlendState.RenderTarget[i].BlendEnable = desc->blend.rt[i].blendEnable ? TRUE : FALSE;
    gpso->BlendState.RenderTarget[i].LogicOpEnable = desc->blend.rt[i].logicOpEnable ? TRUE : FALSE;
    gpso->BlendState.RenderTarget[i].SrcBlend = (D3D12_BLEND)desc->blend.rt[i].srcBlend;
    gpso->BlendState.RenderTarget[i].DestBlend = (D3D12_BLEND)desc->blend.rt[i].destBlend;
    gpso->BlendState.RenderTarget[i].BlendOp = (D3D12_BLEND_OP)desc->blend.rt[i].blendOp;
    gpso->BlendState.RenderTarget[i].SrcBlendAlpha = (D3D12_BLEND)desc->blend.rt[i].srcBlendAlpha;
    gpso->BlendState.RenderTarget[i].DestBlendAlpha = (D3D12_BLEND)desc->blend.rt[i].destBlendAlpha;
    gpso->BlendState.RenderTarget[i].BlendOpAlpha = (D3D12_BLEND_OP)desc->blend.rt[i].blendOpAlpha;
    gpso->BlendState.RenderTarget[i].LogicOp = (D3D12_LOGIC_OP)desc->blend.rt[i].logicOp;
    gpso->BlendState.RenderTarget[i].RenderTargetWriteMask = desc->blend.rt[i].writeMask;
  }
  gpso->SampleMask = desc->sampleMask;
  gpso->RasterizerState.FillMode = desc->rasterizer.fillMode ? (D3D12_FILL_MODE)desc->rasterizer.fillMode : D3D12_FILL_MODE_SOLID;
  gpso->RasterizerState.CullMode = desc->rasterizer.cullMode ? (D3D12_CULL_MODE)desc->rasterizer.cullMode : D3D12_CULL_MODE_BACK;
  gpso->RasterizerState.FrontCounterClockwise = desc->rasterizer.frontCounterClockwise ? TRUE : FALSE;
  gpso->RasterizerState.DepthBias = desc->rasterizer.depthBias;
  gpso->RasterizerState.DepthBiasClamp = desc->rasterizer.depthBiasClamp;
  gpso->RasterizerState.SlopeScaledDepthBias = desc->rasterizer.slopeScaledDepthBias;
  gpso->RasterizerState.DepthClipEnable = desc->rasterizer.depthClipEnable ? TRUE : FALSE;
  gpso->RasterizerState.MultisampleEnable = desc->rasterizer.multisampleEnable ? TRUE : FALSE;
  gpso->RasterizerState.AntialiasedLineEnable = desc->rasterizer.antialiasedLineEnable ? TRUE : FALSE;
  gpso->RasterizerState.ForcedSampleCount = desc->rasterizer.forcedSampleCount;
  gpso->RasterizerState.ConservativeRaster = (D3D12_CONSERVATIVE_RASTERIZATION_MODE)desc->rasterizer.conservativeRaster;
  memset(&ds2, 0, sizeof(ds2));
  ds2.DepthEnable = desc->depthStencil.depthEnable ? TRUE : FALSE;
  ds2.DepthWriteMask = (D3D12_DEPTH_WRITE_MASK)desc->depthStencil.depthWriteMask;
  ds2.DepthFunc = desc->depthStencil.depthFunc ? (D3D12_COMPARISON_FUNC)desc->depthStencil.depthFunc : D3D12_COMPARISON_FUNC_LESS;
  ds2.StencilEnable = desc->depthStencil.stencilEnable ? TRUE : FALSE;
  ds2.FrontFace.StencilFailOp = desc->depthStencil.frontFace.failOp ? (D3D12_STENCIL_OP)desc->depthStencil.frontFace.failOp : D3D12_STENCIL_OP_KEEP;
  ds2.FrontFace.StencilDepthFailOp =
      desc->depthStencil.frontFace.depthFailOp ? (D3D12_STENCIL_OP)desc->depthStencil.frontFace.depthFailOp : D3D12_STENCIL_OP_KEEP;
  ds2.FrontFace.StencilPassOp = desc->depthStencil.frontFace.passOp ? (D3D12_STENCIL_OP)desc->depthStencil.frontFace.passOp : D3D12_STENCIL_OP_KEEP;
  ds2.FrontFace.StencilFunc =
      desc->depthStencil.frontFace.func ? (D3D12_COMPARISON_FUNC)desc->depthStencil.frontFace.func : D3D12_COMPARISON_FUNC_ALWAYS;
  ds2.FrontFace.StencilReadMask =
      desc->depthStencil.hasSeparateMasks ? desc->depthStencil.frontFace.stencilReadMask : desc->depthStencil.stencilReadMask;
  ds2.FrontFace.StencilWriteMask =
      desc->depthStencil.hasSeparateMasks ? desc->depthStencil.frontFace.stencilWriteMask : desc->depthStencil.stencilWriteMask;
  ds2.BackFace.StencilFailOp = desc->depthStencil.backFace.failOp ? (D3D12_STENCIL_OP)desc->depthStencil.backFace.failOp : D3D12_STENCIL_OP_KEEP;
  ds2.BackFace.StencilDepthFailOp =
      desc->depthStencil.backFace.depthFailOp ? (D3D12_STENCIL_OP)desc->depthStencil.backFace.depthFailOp : D3D12_STENCIL_OP_KEEP;
  ds2.BackFace.StencilPassOp = desc->depthStencil.backFace.passOp ? (D3D12_STENCIL_OP)desc->depthStencil.backFace.passOp : D3D12_STENCIL_OP_KEEP;
  ds2.BackFace.StencilFunc =
      desc->depthStencil.backFace.func ? (D3D12_COMPARISON_FUNC)desc->depthStencil.backFace.func : D3D12_COMPARISON_FUNC_ALWAYS;
  ds2.BackFace.StencilReadMask =
      desc->depthStencil.hasSeparateMasks ? desc->depthStencil.backFace.stencilReadMask : desc->depthStencil.stencilReadMask;
  ds2.BackFace.StencilWriteMask =
      desc->depthStencil.hasSeparateMasks ? desc->depthStencil.backFace.stencilWriteMask : desc->depthStencil.stencilWriteMask;
  ds2.DepthBoundsTestEnable = desc->depthStencil.depthBoundsTestEnable ? TRUE : FALSE;
  gpso->DepthStencilState.DepthEnable = ds2.DepthEnable;
  gpso->DepthStencilState.DepthWriteMask = ds2.DepthWriteMask;
  gpso->DepthStencilState.DepthFunc = ds2.DepthFunc;
  gpso->DepthStencilState.StencilEnable = ds2.StencilEnable;
  gpso->DepthStencilState.StencilReadMask = ds2.FrontFace.StencilReadMask;
  gpso->DepthStencilState.StencilWriteMask = ds2.FrontFace.StencilWriteMask;
  gpso->DepthStencilState.FrontFace.StencilFailOp = ds2.FrontFace.StencilFailOp;
  gpso->DepthStencilState.FrontFace.StencilDepthFailOp = ds2.FrontFace.StencilDepthFailOp;
  gpso->DepthStencilState.FrontFace.StencilPassOp = ds2.FrontFace.StencilPassOp;
  gpso->DepthStencilState.FrontFace.StencilFunc = ds2.FrontFace.StencilFunc;
  gpso->DepthStencilState.BackFace.StencilFailOp = ds2.BackFace.StencilFailOp;
  gpso->DepthStencilState.BackFace.StencilDepthFailOp = ds2.BackFace.StencilDepthFailOp;
  gpso->DepthStencilState.BackFace.StencilPassOp = ds2.BackFace.StencilPassOp;
  gpso->DepthStencilState.BackFace.StencilFunc = ds2.BackFace.StencilFunc;
  gpso->InputLayout.pInputElementDescs = b->elems;
  gpso->InputLayout.NumElements = desc->numInputElements;
  gpso->IBStripCutValue = (D3D12_INDEX_BUFFER_STRIP_CUT_VALUE)desc->ibStripCutValue;
  gpso->PrimitiveTopologyType = (D3D12_PRIMITIVE_TOPOLOGY_TYPE)desc->primitiveTopologyType;
  gpso->NumRenderTargets = desc->numRenderTargets;
  for (i = 0; i < 8u; ++i)
    gpso->RTVFormats[i] = (DXGI_FORMAT)desc->rtvFormats[i];
  gpso->DSVFormat = (DXGI_FORMAT)desc->dsvFormat;
  gpso->SampleDesc.Count = desc->sampleCount ? desc->sampleCount : 1u;
  gpso->SampleDesc.Quality = desc->sampleQuality;
  gpso->NodeMask = 0;
  memset(&rtf, 0, sizeof(rtf));
  rtf.NumRenderTargets = gpso->NumRenderTargets;
  memcpy(rtf.RTFormats, gpso->RTVFormats, sizeof(rtf.RTFormats));
  memset(&vid, 0, sizeof(vid));
  if (desc->viewInstanceCount > 0 && desc->viewInstanceLocs) {
    b->viLocs = (D3D12_VIEW_INSTANCE_LOCATION *)calloc(desc->viewInstanceCount, sizeof(*b->viLocs));
    if (!b->viLocs) goto fail;
    for (i = 0; i < desc->viewInstanceCount; ++i) {
      b->viLocs[i].ViewportArrayIndex = desc->viewInstanceLocs[i].viewportArrayIndex;
      b->viLocs[i].RenderTargetArrayIndex = desc->viewInstanceLocs[i].renderTargetArrayIndex;
    }
    vid.ViewInstanceCount = desc->viewInstanceCount;
    vid.pViewInstanceLocations = b->viLocs;
    vid.Flags = (D3D12_VIEW_INSTANCING_FLAGS)desc->viewInstancingFlags;
  }
  b->streamBuf = (uint8_t *)calloc(1, 2048);
  if (!b->streamBuf) goto fail;
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, ID3D12RootSignature *, gpso->pRootSignature);
  if (gpso->VS.pShaderBytecode && gpso->VS.BytecodeLength)
    APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, D3D12_SHADER_BYTECODE, gpso->VS);
  if (gpso->PS.pShaderBytecode && gpso->PS.BytecodeLength)
    APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE, gpso->PS);
  if (gpso->DS.pShaderBytecode && gpso->DS.BytecodeLength)
    APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DS, D3D12_SHADER_BYTECODE, gpso->DS);
  if (gpso->HS.pShaderBytecode && gpso->HS.BytecodeLength)
    APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_HS, D3D12_SHADER_BYTECODE, gpso->HS);
  if (gpso->GS.pShaderBytecode && gpso->GS.BytecodeLength)
    APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_GS, D3D12_SHADER_BYTECODE, gpso->GS);
  if (gpso->StreamOutput.NumEntries > 0 || gpso->StreamOutput.NumStrides > 0 || gpso->StreamOutput.RasterizedStream != 0)
    APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_STREAM_OUTPUT, D3D12_STREAM_OUTPUT_DESC, gpso->StreamOutput);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND, D3D12_BLEND_DESC, gpso->BlendState);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK, UINT, gpso->SampleMask);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER, D3D12_RASTERIZER_DESC, gpso->RasterizerState);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL2, D3D12_DEPTH_STENCIL_DESC2, ds2);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT, D3D12_INPUT_LAYOUT_DESC, gpso->InputLayout);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_IB_STRIP_CUT_VALUE, D3D12_INDEX_BUFFER_STRIP_CUT_VALUE, gpso->IBStripCutValue);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY, D3D12_PRIMITIVE_TOPOLOGY_TYPE, gpso->PrimitiveTopologyType);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY, rtf);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, DXGI_FORMAT, gpso->DSVFormat);
  APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, DXGI_SAMPLE_DESC, gpso->SampleDesc);
  if (vid.ViewInstanceCount > 0) APPEND_SO(b->streamBuf, sz, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VIEW_INSTANCING, D3D12_VIEW_INSTANCING_DESC, vid);
  b->streamSize = sz;
  return 0;
fail:
  FreeGraphicsPsoBuild(b);
  return -1;
}
BackendPso *BackendGraphicsPsoCreate(BackendDevice *dev, const GraphicsPsoDesc *desc) {
  GraphicsPsoBuild build;
  BackendPso *out = NULL;
  HRESULT hr = E_FAIL;
  if (!dev || !dev->d3d || !desc) return NULL;
  if (BuildGraphicsPsoStream(desc, &build) != 0) {
    return NULL;
  }
  out = (BackendPso *)calloc(1, sizeof(*out));
  if (out) {
    if (dev->d3d2) {
      D3D12_PIPELINE_STATE_STREAM_DESC sdesc;
      sdesc.SizeInBytes = build.streamSize;
      sdesc.pPipelineStateSubobjectStream = build.streamBuf;
      hr = ID3D12Device2_CreatePipelineState(dev->d3d2, &sdesc, &IID_ID3D12PipelineState, (void **)&out->pso);
    } else {
      hr = ID3D12Device_CreateGraphicsPipelineState(dev->d3d, &build.legacyDesc, &IID_ID3D12PipelineState, (void **)&out->pso);
    }
    if (FAILED(hr) || !out->pso) {
      free(out);
      out = NULL;
    }
  }
  FreeGraphicsPsoBuild(&build);
  return out;
}
BackendPso *BackendComputePsoCreate(BackendDevice *dev, BackendRootSig *rs, ShaderBytecode cs) {
  D3D12_COMPUTE_PIPELINE_STATE_DESC cpso;
  BackendPso *out;
  HRESULT hr;
  if (!dev || !dev->d3d || !cs.code || cs.size == 0) return NULL;
  memset(&cpso, 0, sizeof(cpso));
  cpso.pRootSignature = rs ? rs->rs : NULL;
  cpso.CS.pShaderBytecode = cs.code;
  cpso.CS.BytecodeLength = cs.size;
  out = (BackendPso *)calloc(1, sizeof(*out));
  if (!out) return NULL;
  hr = ID3D12Device_CreateComputePipelineState(dev->d3d, &cpso, &IID_ID3D12PipelineState, (void **)&out->pso);
  if (FAILED(hr) || !out->pso) {
    free(out);
    return NULL;
  }
  return out;
}
void BackendPsoDestroy(BackendPso *pso) {
  if (!pso) return;
  if (pso->pso) ID3D12PipelineState_Release(pso->pso);
  free(pso);
}
BackendPipeLib *BackendPipeLibCreate(BackendDevice *dev, const void *blob, size_t blobSize, int32_t *outHr) {
  BackendPipeLib *out;
  HRESULT hr;
  if (outHr) *outHr = (int32_t)E_INVALIDARG;
  if (!dev || !dev->d3d1) {
    if (outHr) *outHr = (int32_t)(dev ? E_NOINTERFACE : E_INVALIDARG);
    return NULL;
  }
  out = (BackendPipeLib *)calloc(1, sizeof(*out));
  if (!out) {
    if (outHr) *outHr = (int32_t)E_OUTOFMEMORY;
    return NULL;
  }
  hr = ID3D12Device1_CreatePipelineLibrary(dev->d3d1, blob, (SIZE_T)blobSize, &IID_ID3D12PipelineLibrary1, (void **)&out->lib);
  if (outHr) *outHr = (int32_t)hr;
  if (FAILED(hr) || !out->lib) {
    if (outHr && SUCCEEDED(hr)) *outHr = (int32_t)E_FAIL;
    free(out);
    return NULL;
  }
  return out;
}
void BackendPipeLibDestroy(BackendPipeLib *lib) {
  if (!lib) return;
  if (lib->lib) ID3D12PipelineLibrary1_Release(lib->lib);
  free(lib);
}
int32_t BackendPipeLibStore(BackendPipeLib *lib, const uint16_t *nameUtf16, BackendPso *pso) {
  HRESULT hr;
  if (!lib || !lib->lib || !nameUtf16 || !pso || !pso->pso) return (int32_t)E_INVALIDARG;
  hr = ID3D12PipelineLibrary1_StorePipeline(lib->lib, (LPCWSTR)nameUtf16, pso->pso);
  return (int32_t)hr;
}
size_t BackendPipeLibGetSerializedSize(BackendPipeLib *lib) {
  if (!lib || !lib->lib) return 0;
  return (size_t)ID3D12PipelineLibrary1_GetSerializedSize(lib->lib);
}
int32_t BackendPipeLibSerialize(BackendPipeLib *lib, void *outBuf, size_t bufSize) {
  HRESULT hr;
  if (!lib || !lib->lib || !outBuf) return (int32_t)E_INVALIDARG;
  hr = ID3D12PipelineLibrary1_Serialize(lib->lib, outBuf, (SIZE_T)bufSize);
  return (int32_t)hr;
}
BackendPso *BackendPipeLibLoadGraphicsPso(BackendDevice *dev, BackendPipeLib *lib, const uint16_t *nameUtf16, const GraphicsPsoDesc *desc,
                                          int32_t *outHr) {
  GraphicsPsoBuild build;
  D3D12_PIPELINE_STATE_STREAM_DESC sdesc;
  BackendPso *out = NULL;
  HRESULT hr = E_OUTOFMEMORY;
  if (outHr) *outHr = (int32_t)E_INVALIDARG;
  if (!dev || !lib || !lib->lib || !nameUtf16 || !desc) return NULL;
  if (BuildGraphicsPsoStream(desc, &build) != 0) {
    if (outHr) *outHr = (int32_t)E_OUTOFMEMORY;
    return NULL;
  }
  out = (BackendPso *)calloc(1, sizeof(*out));
  if (out) {
    sdesc.SizeInBytes = build.streamSize;
    sdesc.pPipelineStateSubobjectStream = build.streamBuf;
    hr = ID3D12PipelineLibrary1_LoadPipeline(lib->lib, (LPCWSTR)nameUtf16, &sdesc, &IID_ID3D12PipelineState, (void **)&out->pso);
    if (FAILED(hr) || !out->pso) {
      if (SUCCEEDED(hr)) hr = E_FAIL;
      free(out);
      out = NULL;
    }
  }
  if (outHr) *outHr = (int32_t)hr;
  FreeGraphicsPsoBuild(&build);
  return out;
}
BackendPso *BackendPipeLibLoadComputePso(BackendDevice *dev, BackendPipeLib *lib, const uint16_t *nameUtf16, BackendRootSig *rs, ShaderBytecode cs,
                                         int32_t *outHr) {
  D3D12_COMPUTE_PIPELINE_STATE_DESC cpso;
  BackendPso *out;
  HRESULT hr;
  if (outHr) *outHr = (int32_t)E_INVALIDARG;
  if (!dev || !lib || !lib->lib || !nameUtf16 || !cs.code || cs.size == 0) return NULL;
  memset(&cpso, 0, sizeof(cpso));
  cpso.pRootSignature = rs ? rs->rs : NULL;
  cpso.CS.pShaderBytecode = cs.code;
  cpso.CS.BytecodeLength = cs.size;
  out = (BackendPso *)calloc(1, sizeof(*out));
  if (!out) {
    if (outHr) *outHr = (int32_t)E_OUTOFMEMORY;
    return NULL;
  }
  hr = ID3D12PipelineLibrary1_LoadComputePipeline(lib->lib, (LPCWSTR)nameUtf16, &cpso, &IID_ID3D12PipelineState, (void **)&out->pso);
  if (outHr) *outHr = (int32_t)hr;
  if (FAILED(hr) || !out->pso) {
    if (outHr && SUCCEEDED(hr)) *outHr = (int32_t)E_FAIL;
    free(out);
    return NULL;
  }
  return out;
}
BackendQueryHeap *BackendQueryHeapCreate(BackendDevice *dev, uint32_t type, uint32_t count) {
  D3D12_QUERY_HEAP_DESC qd;
  BackendQueryHeap *out;
  HRESULT hr;
  if (!dev || !dev->d3d) return NULL;
  memset(&qd, 0, sizeof(qd));
  qd.Type = (D3D12_QUERY_HEAP_TYPE)type;
  qd.Count = count;
  qd.NodeMask = 1;
  out = (BackendQueryHeap *)calloc(1, sizeof(*out));
  if (!out) return NULL;
  hr = ID3D12Device_CreateQueryHeap(dev->d3d, &qd, &IID_ID3D12QueryHeap, (void **)&out->qh);
  if (FAILED(hr) || !out->qh) {
    free(out);
    return NULL;
  }
  return out;
}
void BackendQueryHeapDestroy(BackendQueryHeap *qh) {
  if (!qh) return;
  if (qh->qh) ID3D12QueryHeap_Release(qh->qh);
  free(qh);
}
BackendCmdSig *BackendCmdSigCreate(BackendDevice *dev, uint32_t byteStride, uint32_t numArgs, const IndirectArgDesc *args, BackendRootSig *rs) {
  D3D12_COMMAND_SIGNATURE_DESC csd;
  D3D12_INDIRECT_ARGUMENT_DESC *iargs = NULL;
  BackendCmdSig *out = NULL;
  uint32_t i;
  HRESULT hr;
  if (!dev || !dev->d3d || numArgs == 0 || !args) return NULL;
  iargs = (D3D12_INDIRECT_ARGUMENT_DESC *)calloc(numArgs, sizeof(*iargs));
  if (!iargs) return NULL;
  for (i = 0; i < numArgs; ++i) {
    iargs[i].Type = (D3D12_INDIRECT_ARGUMENT_TYPE)args[i].type;
    switch (args[i].type) {
    case D3D12_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW:
      iargs[i].VertexBuffer.Slot = args[i].slotOrParam;
      break;
    case D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT:
      iargs[i].Constant.RootParameterIndex = args[i].slotOrParam;
      iargs[i].Constant.DestOffsetIn32BitValues = args[i].destOffset32;
      iargs[i].Constant.Num32BitValuesToSet = args[i].num32BitValues;
      break;
    case D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW:
      iargs[i].ConstantBufferView.RootParameterIndex = args[i].slotOrParam;
      break;
    case D3D12_INDIRECT_ARGUMENT_TYPE_SHADER_RESOURCE_VIEW:
      iargs[i].ShaderResourceView.RootParameterIndex = args[i].slotOrParam;
      break;
    case D3D12_INDIRECT_ARGUMENT_TYPE_UNORDERED_ACCESS_VIEW:
      iargs[i].UnorderedAccessView.RootParameterIndex = args[i].slotOrParam;
      break;
    default:
      break;
    }
  }
  memset(&csd, 0, sizeof(csd));
  csd.ByteStride = byteStride;
  csd.NumArgumentDescs = numArgs;
  csd.pArgumentDescs = iargs;
  csd.NodeMask = 1;
  out = (BackendCmdSig *)calloc(1, sizeof(*out));
  if (out) {
    hr = ID3D12Device_CreateCommandSignature(dev->d3d, &csd, rs ? rs->rs : NULL, &IID_ID3D12CommandSignature, (void **)&out->cs);
    if (FAILED(hr) || !out->cs) {
      free(out);
      out = NULL;
    }
  }
  free(iargs);
  return out;
}
void BackendCmdSigDestroy(BackendCmdSig *cs) {
  if (!cs) return;
  if (cs->cs) ID3D12CommandSignature_Release(cs->cs);
  free(cs);
}
void BackendCmdDraw(BackendCmdList *cl, uint32_t vtxCnt, uint32_t instCnt, uint32_t startVtx, uint32_t startInst) {
  if (cl && cl->cl) ID3D12GraphicsCommandList_DrawInstanced(cl->cl, vtxCnt, instCnt, startVtx, startInst);
}
void BackendCmdDrawIndexed(BackendCmdList *cl, uint32_t idxCnt, uint32_t instCnt, uint32_t startIdx, int32_t baseVtx, uint32_t startInst) {
  if (cl && cl->cl) ID3D12GraphicsCommandList_DrawIndexedInstanced(cl->cl, idxCnt, instCnt, startIdx, baseVtx, startInst);
}
void BackendCmdDispatch(BackendCmdList *cl, uint32_t gx, uint32_t gy, uint32_t gz) {
  if (cl && cl->cl) ID3D12GraphicsCommandList_Dispatch(cl->cl, gx, gy, gz);
}
void BackendCmdCopyBufferRegion(BackendCmdList *cl, BackendResource *dst, uint64_t dstOff, BackendResource *src, uint64_t srcOff,
                                uint64_t numBytes) {
  if (cl && cl->cl && dst && dst->res && src && src->res)
    ID3D12GraphicsCommandList_CopyBufferRegion(cl->cl, dst->res, dstOff, src->res, srcOff, numBytes);
}
static void FillTexCopyLoc(D3D12_TEXTURE_COPY_LOCATION *out, const TexCopyLoc *in) {
  memset(out, 0, sizeof(*out));
  out->pResource = in->res ? in->res->res : NULL;
  if (in->isSubresourceIndex) {
    out->Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    out->SubresourceIndex = in->subresourceIndex;
  } else {
    out->Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    out->PlacedFootprint.Offset = in->placedOffset;
    out->PlacedFootprint.Footprint.Format = (DXGI_FORMAT)in->format;
    out->PlacedFootprint.Footprint.Width = in->width;
    out->PlacedFootprint.Footprint.Height = in->height;
    out->PlacedFootprint.Footprint.Depth = in->depth ? in->depth : 1u;
    out->PlacedFootprint.Footprint.RowPitch = in->rowPitch;
  }
}
extern HRESULT vkd3d_wddm_blt(ID3D12GraphicsCommandList *, ID3D12Resource *, UINT, const D3D12_RECT *, ID3D12Resource *, UINT, const D3D12_RECT *, UINT);
int BackendBlt(BackendCmdList *cl, BackendResource *dst, uint32_t ds, const Rect *dr, BackendResource *src, uint32_t ss, const Rect *sr, uint32_t rotation) {
  return vkd3d_wddm_blt(cl->cl, dst->res, ds, (const D3D12_RECT *)dr, src->res, ss, (const D3D12_RECT *)sr, rotation);
}
void BackendCmdCopyTextureRegion(BackendCmdList *cl, const TexCopyLoc *dst, uint32_t dx, uint32_t dy, uint32_t dz, const TexCopyLoc *src,
                                 const Box *srcBox) {
  D3D12_TEXTURE_COPY_LOCATION dl, sl;
  D3D12_BOX box;
  if (!cl || !cl->cl || !dst || !src || !dst->res || !src->res) return;
  FillTexCopyLoc(&dl, dst);
  FillTexCopyLoc(&sl, src);
  if (srcBox) {
    box.left = srcBox->left;
    box.top = srcBox->top;
    box.front = srcBox->front;
    box.right = srcBox->right;
    box.bottom = srcBox->bottom;
    box.back = srcBox->back;
  }
  ID3D12GraphicsCommandList_CopyTextureRegion(cl->cl, &dl, dx, dy, dz, &sl, srcBox ? &box : NULL);
}
void BackendCmdCopyResource(BackendCmdList *cl, BackendResource *dst, BackendResource *src) {
  if (cl && cl->cl && dst && dst->res && src && src->res) ID3D12GraphicsCommandList_CopyResource(cl->cl, dst->res, src->res);
}
void BackendCmdCopyTiles(BackendCmdList *cl, BackendResource *tiledRes, const TileCoord *coord, const TileRegionSize *size, BackendResource *buf,
                         uint64_t bufOff, uint32_t flags) {
  D3D12_TILED_RESOURCE_COORDINATE c;
  D3D12_TILE_REGION_SIZE rs;
  if (!cl || !cl->cl || !tiledRes || !tiledRes->res || !buf || !buf->res || !coord || !size) return;
  c.X = coord->x;
  c.Y = coord->y;
  c.Z = coord->z;
  c.Subresource = coord->subresource;
  rs.NumTiles = size->numTiles;
  rs.UseBox = size->useBox ? TRUE : FALSE;
  rs.Width = size->width;
  rs.Height = size->height;
  rs.Depth = size->depth;
  ID3D12GraphicsCommandList_CopyTiles(cl->cl, tiledRes->res, &c, &rs, buf->res, bufOff, (D3D12_TILE_COPY_FLAGS)flags);
}
void BackendCmdResolveSubresource(BackendCmdList *cl, BackendResource *dst, uint32_t dstSub, BackendResource *src, uint32_t srcSub,
                                  uint32_t format) {
  if (cl && cl->cl && dst && dst->res && src && src->res)
    ID3D12GraphicsCommandList_ResolveSubresource(cl->cl, dst->res, dstSub, src->res, srcSub, (DXGI_FORMAT)format);
}
void BackendCmdResolveSubresourceRegion(BackendCmdList *cl, BackendResource *dst, uint32_t dstSub, uint32_t dstX, uint32_t dstY,
                                        BackendResource *src, uint32_t srcSub, const Rect *srcRect, uint32_t format, uint32_t mode) {
  D3D12_RECT r;
  if (!cl || !cl->cl1 || !dst || !dst->res || !src || !src->res) return;
  if (srcRect) {
    r.left = srcRect->left;
    r.top = srcRect->top;
    r.right = srcRect->right;
    r.bottom = srcRect->bottom;
  }
  ID3D12GraphicsCommandList1_ResolveSubresourceRegion(cl->cl1, dst->res, dstSub, dstX, dstY, src->res, srcSub, srcRect ? &r : NULL,
                                                      (DXGI_FORMAT)format, (D3D12_RESOLVE_MODE)mode);
}
void BackendCmdClearRtv(BackendCmdList *cl, uint64_t rtvCpu, const float color[4], uint32_t numRects, const Rect *rects) {
  D3D12_CPU_DESCRIPTOR_HANDLE h;
  if (!cl || !cl->cl || !rtvCpu || !color) return;
  h.ptr = (SIZE_T)(uintptr_t)rtvCpu;
  ID3D12GraphicsCommandList_ClearRenderTargetView(cl->cl, h, color, numRects, (const D3D12_RECT *)rects);
}
void BackendCmdClearDsv(BackendCmdList *cl, uint64_t dsvCpu, uint32_t clearFlags, float depth, uint8_t stencil, uint32_t numRects,
                        const Rect *rects) {
  D3D12_CPU_DESCRIPTOR_HANDLE h;
  if (!cl || !cl->cl || !dsvCpu) return;
  h.ptr = (SIZE_T)(uintptr_t)dsvCpu;
  ID3D12GraphicsCommandList_ClearDepthStencilView(cl->cl, h, (D3D12_CLEAR_FLAGS)clearFlags, depth, stencil, numRects, (const D3D12_RECT *)rects);
}
void BackendCmdClearUavUint(BackendCmdList *cl, uint64_t gpuH, uint64_t cpuH, BackendResource *res, const uint32_t vals[4], uint32_t numRects,
                            const Rect *rects) {
  D3D12_GPU_DESCRIPTOR_HANDLE g;
  D3D12_CPU_DESCRIPTOR_HANDLE c;
  if (!cl || !cl->cl || !res || !res->res || !vals) return;
  g.ptr = gpuH;
  c.ptr = (SIZE_T)(uintptr_t)cpuH;
  ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(cl->cl, g, c, res->res, vals, numRects, (const D3D12_RECT *)rects);
}
void BackendCmdClearUavFloat(BackendCmdList *cl, uint64_t gpuH, uint64_t cpuH, BackendResource *res, const float vals[4], uint32_t numRects,
                             const Rect *rects) {
  D3D12_GPU_DESCRIPTOR_HANDLE g;
  D3D12_CPU_DESCRIPTOR_HANDLE c;
  if (!cl || !cl->cl || !res || !res->res || !vals) return;
  g.ptr = gpuH;
  c.ptr = (SIZE_T)(uintptr_t)cpuH;
  ID3D12GraphicsCommandList_ClearUnorderedAccessViewFloat(cl->cl, g, c, res->res, vals, numRects, (const D3D12_RECT *)rects);
}
void BackendCmdDiscardResource(BackendCmdList *cl, BackendResource *res, uint32_t numRects, const Rect *rects, uint32_t firstSub, uint32_t numSubs,
                               int hasRegion) {
  D3D12_DISCARD_REGION reg;
  if (!cl || !cl->cl || !res || !res->res) return;
  if (hasRegion) {
    reg.NumRects = numRects;
    reg.pRects = (const D3D12_RECT *)rects;
    reg.FirstSubresource = firstSub;
    reg.NumSubresources = numSubs;
  }
  ID3D12GraphicsCommandList_DiscardResource(cl->cl, res->res, hasRegion ? &reg : NULL);
}
void BackendCmdResourceBarrier(BackendCmdList *cl, uint32_t count, const Barrier *barriers) {
  D3D12_RESOURCE_BARRIER stackArr[16];
  D3D12_RESOURCE_BARRIER *arr;
  uint32_t i, n;
  if (!cl || !cl->cl || count == 0 || !barriers) return;
  arr = (count <= 16u) ? stackArr : (D3D12_RESOURCE_BARRIER *)calloc(count, sizeof(*arr));
  if (!arr) return;
  n = 0;
  for (i = 0; i < count; ++i) {
    D3D12_RESOURCE_BARRIER *b = &arr[n];
    memset(b, 0, sizeof(*b));
    b->Flags = (D3D12_RESOURCE_BARRIER_FLAGS)(barriers[i].flags & 0x3u);
    if (barriers[i].type == 0u) {
      if (!barriers[i].res || !barriers[i].res->res) continue;
      b->Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
      b->Transition.pResource = barriers[i].res->res;
      b->Transition.Subresource = barriers[i].subresource;
      b->Transition.StateBefore = (D3D12_RESOURCE_STATES)barriers[i].stateBefore;
      b->Transition.StateAfter = (D3D12_RESOURCE_STATES)barriers[i].stateAfter;
      n++;
    } else if (barriers[i].type == 1u) {
      b->Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
      b->Aliasing.pResourceBefore = barriers[i].beforeRes ? barriers[i].beforeRes->res : NULL;
      b->Aliasing.pResourceAfter = barriers[i].res ? barriers[i].res->res : NULL;
      n++;
    } else if (barriers[i].type == 2u) {
      b->Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
      b->UAV.pResource = barriers[i].res ? barriers[i].res->res : NULL;
      n++;
    }
  }
  if (n > 0) ID3D12GraphicsCommandList_ResourceBarrier(cl->cl, n, arr);
  if (arr != stackArr) free(arr);
}
void BackendCmdExecuteBundle(BackendCmdList *cl, BackendCmdList *bundle) {
  if (cl && cl->cl && bundle && bundle->cl) ID3D12GraphicsCommandList_ExecuteBundle(cl->cl, bundle->cl);
}
void BackendCmdExecuteIndirect(BackendCmdList *cl, BackendCmdSig *sig, uint32_t maxCount, BackendResource *argBuf, uint64_t argOff,
                               BackendResource *cntBuf, uint64_t cntOff) {
  if (cl && cl->cl && sig && sig->cs && argBuf && argBuf->res)
    ID3D12GraphicsCommandList_ExecuteIndirect(cl->cl, sig->cs, maxCount, argBuf->res, argOff, cntBuf ? cntBuf->res : NULL, cntOff);
}
void BackendCmdBeginQuery(BackendCmdList *cl, BackendQueryHeap *qh, uint32_t type, uint32_t idx) {
  if (cl && cl->cl && qh && qh->qh) ID3D12GraphicsCommandList_BeginQuery(cl->cl, qh->qh, (D3D12_QUERY_TYPE)type, idx);
}
void BackendCmdEndQuery(BackendCmdList *cl, BackendQueryHeap *qh, uint32_t type, uint32_t idx) {
  if (cl && cl->cl && qh && qh->qh) ID3D12GraphicsCommandList_EndQuery(cl->cl, qh->qh, (D3D12_QUERY_TYPE)type, idx);
}
void BackendCmdResolveQueryData(BackendCmdList *cl, BackendQueryHeap *qh, uint32_t type, uint32_t startIdx, uint32_t numQueries,
                                BackendResource *dst, uint64_t dstOff) {
  if (cl && cl->cl && qh && qh->qh && dst && dst->res)
    ID3D12GraphicsCommandList_ResolveQueryData(cl->cl, qh->qh, (D3D12_QUERY_TYPE)type, startIdx, numQueries, dst->res, dstOff);
}
void BackendCmdSetPredication(BackendCmdList *cl, BackendResource *buf, uint64_t offset, uint32_t op) {
  if (cl && cl->cl) ID3D12GraphicsCommandList_SetPredication(cl->cl, buf ? buf->res : NULL, offset, (D3D12_PREDICATION_OP)op);
}
void BackendCmdSetTopology(BackendCmdList *cl, uint32_t topo) {
  if (cl && cl->cl) ID3D12GraphicsCommandList_IASetPrimitiveTopology(cl->cl, (D3D12_PRIMITIVE_TOPOLOGY)topo);
}
void BackendCmdSetViewports(BackendCmdList *cl, uint32_t count, const Viewport *vps) {
  if (cl && cl->cl && (count == 0u || vps)) ID3D12GraphicsCommandList_RSSetViewports(cl->cl, count, (const D3D12_VIEWPORT *)vps);
}
void BackendCmdSetScissors(BackendCmdList *cl, uint32_t count, const Rect *rects) {
  if (cl && cl->cl && (count == 0u || rects)) ID3D12GraphicsCommandList_RSSetScissorRects(cl->cl, count, (const D3D12_RECT *)rects);
}
void BackendCmdSetBlendFactor(BackendCmdList *cl, const float factor[4]) {
  if (cl && cl->cl && factor) ID3D12GraphicsCommandList_OMSetBlendFactor(cl->cl, factor);
}
void BackendCmdSetStencilRef(BackendCmdList *cl, uint32_t ref) {
  if (cl && cl->cl) ID3D12GraphicsCommandList_OMSetStencilRef(cl->cl, ref);
}
void BackendCmdSetFrontAndBackStencilRef(BackendCmdList *cl, uint32_t frontRef, uint32_t backRef) {
  if (!cl) return;
  if (cl->cl8) ID3D12GraphicsCommandList8_OMSetFrontAndBackStencilRef(cl->cl8, frontRef, backRef);
  else if (cl->cl) ID3D12GraphicsCommandList_OMSetStencilRef(cl->cl, frontRef);
}
void BackendCmdSetDepthBounds(BackendCmdList *cl, float minD, float maxD) {
  if (cl && cl->cl1) ID3D12GraphicsCommandList1_OMSetDepthBounds(cl->cl1, minD, maxD);
}
void BackendCmdSetSamplePositions(BackendCmdList *cl, uint32_t numSamples, uint32_t numPixels, const int8_t *xyPairs) {
  if (cl && cl->cl1) ID3D12GraphicsCommandList1_SetSamplePositions(cl->cl1, numSamples, numPixels, (D3D12_SAMPLE_POSITION *)xyPairs);
}
void BackendCmdSetViewInstanceMask(BackendCmdList *cl, uint32_t mask) {
  if (cl && cl->cl1) ID3D12GraphicsCommandList1_SetViewInstanceMask(cl->cl1, mask);
}
void BackendCmdWriteBufferImmediate(BackendCmdList *cl, uint32_t count, const uint64_t *dests, const uint32_t *vals, const uint32_t *modes) {
  D3D12_WRITEBUFFERIMMEDIATE_PARAMETER stackP[16];
  D3D12_WRITEBUFFERIMMEDIATE_PARAMETER *arr;
  uint32_t i;
  if (!cl || !cl->cl2 || count == 0 || !dests || !vals) return;
  arr = (count <= 16u) ? stackP : (D3D12_WRITEBUFFERIMMEDIATE_PARAMETER *)calloc(count, sizeof(*arr));
  if (!arr) return;
  for (i = 0; i < count; ++i) {
    arr[i].Dest = dests[i];
    arr[i].Value = vals[i];
  }
  ID3D12GraphicsCommandList2_WriteBufferImmediate(cl->cl2, count, arr, (const D3D12_WRITEBUFFERIMMEDIATE_MODE *)modes);
  if (arr != stackP) free(arr);
}
void BackendCmdSetPso(BackendCmdList *cl, BackendPso *pso) {
  if (cl && cl->cl && pso && pso->pso) ID3D12GraphicsCommandList_SetPipelineState(cl->cl, pso->pso);
}
void BackendCmdSetDescriptorHeaps(BackendCmdList *cl, uint32_t count, BackendDescHeap **heaps) {
  ID3D12DescriptorHeap *arr[2];
  uint32_t i, n = 0;
  if (!cl || !cl->cl) return;
  for (i = 0; i < count && i < 2u; ++i) {
    if (heaps && heaps[i] && heaps[i]->heap) arr[n++] = heaps[i]->heap;
  }
  ID3D12GraphicsCommandList_SetDescriptorHeaps(cl->cl, n, arr);
}
void BackendCmdSetRootSig(BackendCmdList *cl, int isCompute, BackendRootSig *rs) {
  if (!cl || !cl->cl) return;
  if (isCompute) ID3D12GraphicsCommandList_SetComputeRootSignature(cl->cl, rs ? rs->rs : NULL);
  else ID3D12GraphicsCommandList_SetGraphicsRootSignature(cl->cl, rs ? rs->rs : NULL);
}
void BackendCmdSetRootDescTable(BackendCmdList *cl, int isCompute, uint32_t idx, uint64_t gpuHandle) {
  D3D12_GPU_DESCRIPTOR_HANDLE h;
  if (!cl || !cl->cl) return;
  h.ptr = gpuHandle;
  if (isCompute) ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(cl->cl, idx, h);
  else ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(cl->cl, idx, h);
}
void BackendCmdSetRoot32BitConst(BackendCmdList *cl, int isCompute, uint32_t idx, uint32_t val, uint32_t off) {
  if (!cl || !cl->cl) return;
  if (isCompute) ID3D12GraphicsCommandList_SetComputeRoot32BitConstant(cl->cl, idx, val, off);
  else ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstant(cl->cl, idx, val, off);
}
void BackendCmdSetRoot32BitConsts(BackendCmdList *cl, int isCompute, uint32_t idx, uint32_t num, const void *data, uint32_t off) {
  if (!cl || !cl->cl || !data || num == 0) return;
  if (isCompute) ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(cl->cl, idx, num, data, off);
  else ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(cl->cl, idx, num, data, off);
}
void BackendCmdSetRootCbv(BackendCmdList *cl, int isCompute, uint32_t idx, uint64_t va) {
  if (!cl || !cl->cl) return;
  if (isCompute) ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(cl->cl, idx, va);
  else ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(cl->cl, idx, va);
}
void BackendCmdSetRootSrv(BackendCmdList *cl, int isCompute, uint32_t idx, uint64_t va) {
  if (!cl || !cl->cl) return;
  if (isCompute) ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(cl->cl, idx, va);
  else ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView(cl->cl, idx, va);
}
void BackendCmdSetRootUav(BackendCmdList *cl, int isCompute, uint32_t idx, uint64_t va) {
  if (!cl || !cl->cl) return;
  if (isCompute) ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(cl->cl, idx, va);
  else ID3D12GraphicsCommandList_SetGraphicsRootUnorderedAccessView(cl->cl, idx, va);
}
void BackendCmdSetIndexBuffer(BackendCmdList *cl, uint64_t va, uint32_t sizeBytes, uint32_t format, int valid) {
  D3D12_INDEX_BUFFER_VIEW ibv;
  if (!cl || !cl->cl) return;
  if (!valid) {
    ID3D12GraphicsCommandList_IASetIndexBuffer(cl->cl, NULL);
    return;
  }
  ibv.BufferLocation = va;
  ibv.SizeInBytes = sizeBytes;
  ibv.Format = (DXGI_FORMAT)format;
  ID3D12GraphicsCommandList_IASetIndexBuffer(cl->cl, &ibv);
}
void BackendCmdSetVertexBuffers(BackendCmdList *cl, uint32_t startSlot, uint32_t numViews, const VertexBufferView *views) {
  D3D12_VERTEX_BUFFER_VIEW vbv[32];
  uint32_t i, n;
  if (!cl || !cl->cl) return;
  if (!views || numViews == 0) {
    ID3D12GraphicsCommandList_IASetVertexBuffers(cl->cl, startSlot, numViews, NULL);
    return;
  }
  n = (numViews > 32u) ? 32u : numViews;
  for (i = 0; i < n; ++i) {
    vbv[i].BufferLocation = views[i].bufferLocation;
    vbv[i].SizeInBytes = views[i].sizeInBytes;
    vbv[i].StrideInBytes = views[i].strideInBytes;
  }
  ID3D12GraphicsCommandList_IASetVertexBuffers(cl->cl, startSlot, n, vbv);
}
void BackendCmdSetSoTargets(BackendCmdList *cl, uint32_t startSlot, uint32_t numViews, const StreamOutputView *views) {
  D3D12_STREAM_OUTPUT_BUFFER_VIEW sov[4];
  uint32_t i, n;
  if (!cl || !cl->cl) return;
  if (!views || numViews == 0) {
    ID3D12GraphicsCommandList_SOSetTargets(cl->cl, startSlot, numViews, NULL);
    return;
  }
  n = (numViews > 4u) ? 4u : numViews;
  for (i = 0; i < n; ++i) {
    sov[i].BufferLocation = views[i].bufferLocation;
    sov[i].SizeInBytes = views[i].sizeInBytes;
    sov[i].BufferFilledSizeLocation = views[i].bufferFilledSizeLocation;
  }
  ID3D12GraphicsCommandList_SOSetTargets(cl->cl, startSlot, n, sov);
}
void BackendCmdSetRenderTargets(BackendCmdList *cl, uint32_t numRtv, const uint64_t *rtvCpu, int singleHandle, uint64_t dsvCpu, int hasDsv) {
  D3D12_CPU_DESCRIPTOR_HANDLE rtvs[8];
  D3D12_CPU_DESCRIPTOR_HANDLE dsv;
  uint32_t i, n;
  if (!cl || !cl->cl) return;
  n = (numRtv > 8u) ? 8u : numRtv;
  if (singleHandle && rtvCpu && n > 0) {
    rtvs[0].ptr = (SIZE_T)(uintptr_t)rtvCpu[0];
  } else {
    for (i = 0; i < n; ++i)
      rtvs[i].ptr = rtvCpu ? (SIZE_T)(uintptr_t)rtvCpu[i] : 0;
  }
  dsv.ptr = hasDsv ? (SIZE_T)(uintptr_t)dsvCpu : 0;
  ID3D12GraphicsCommandList_OMSetRenderTargets(cl->cl, n, (n > 0 && rtvCpu) ? rtvs : NULL, singleHandle ? TRUE : FALSE, hasDsv ? &dsv : NULL);
}
void BackendCmdClearRootArguments(BackendCmdList *cl) {
  if (!cl || !cl->cl) return;
  vkd3d_clear_root_arguments(cl->cl);
}
