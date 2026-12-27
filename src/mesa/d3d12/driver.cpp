#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define D3D12DDI_MINOR_HEADER_VERSION 2
#define NTDDI_VERSION 0x0A00000C
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#define __in
#define __out
#define __inout
#define __in_opt
#define __out_opt
#define __inout_opt
#include <windows.h>
typedef LONG NTSTATUS;
#ifndef _Return_type_success_
#define _Return_type_success_(x)
#endif
#include <stdint.h>
#include <type_traits>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <d3d10umddi.h>
#include <d3d12umddi.h>
#include "../../qcom-gpu/wddm/abi.h"
#include "backend.h"
#include "../dxgi-overlay.h"
#include "dxbc.h"
#define DEFAULT_PITCH_ALIGN 256U
#define DEFAULT_OFFSET_ALIGN 512U
#ifndef DXGI_ERROR_DEVICE_HUNG
#define DXGI_ERROR_DEVICE_HUNG ((HRESULT)0x887A0006L)
#endif
#define D12_STATE_COMMON 0x00000000u
#define D12_STATE_RENDER_TARGET 0x00000004u
#define D12_STATE_UNORDERED_ACCESS 0x00000008u
#define D12_STATE_DEPTH_WRITE 0x00000010u
#define D12_STATE_DEPTH_READ 0x00000020u
#define D12_STATE_NON_PIXEL_SHADER_RES 0x00000040u
#define D12_STATE_PIXEL_SHADER_RES 0x00000080u
#define D12_STATE_COPY_DEST 0x00000400u
#define D12_STATE_COPY_SOURCE 0x00000800u
#define D12_STATE_RESOLVE_DEST 0x00001000u
#define D12_STATE_RESOLVE_SOURCE 0x00002000u
#define D12_STATE_GENERIC_READ (0x0001u | 0x0002u | 0x0040u | 0x0080u | 0x0200u | 0x0800u)
#define D12_STATE_PRESENT 0x00000000u
#define D12_ALL_SUBRESOURCES 0xFFFFFFFFu
#define D12_STENCIL_OP_KEEP 1u
#define D12_DEPTH_WRITE_MASK_ALL 1u
#define D12_COMPARISON_LESS 2u
#define D12_COMPARISON_ALWAYS 8u
#define FS1_BUFFER 0x00000001u
#define FS1_IA_VERTEX_BUFFER 0x00000002u
#define FS1_SHADER_SAMPLE 0x00000200u
#define FS1_RENDER_TARGET 0x00004000u
#define FS1_BLENDABLE 0x00008000u
#define FS1_DEPTH_STENCIL 0x00010000u
#define FS1_DISPLAY 0x00080000u
#define FS1_MULTISAMPLE_RENDERTARGET 0x00200000u
#define FS1_MULTISAMPLE_LOAD 0x00400000u
#define FS1_SHADER_GATHER 0x00800000u
#define FS1_TYPED_UAV 0x02000000u
#define FS2_UAV_TYPED_LOAD 0x00000040u
#define FS2_OUTPUT_MERGER_LOGIC_OP 0x00000100u
#define FS2_TILED 0x00000200u
struct Heap;
struct Resource;
struct Adapter {
  D3D12DDI_HRTADAPTER hRTAdapter;
  UINT planes;
  bool scale;
  D3D12DDI_HRTTABLE clTables[4];
};
struct Device {
  Adapter *adapter;
  D3D12DDI_HRTDEVICE hRTDevice;
  D3DDDI_DEVICECALLBACKS ktCallbacks;
  bool hasKtCallbacks;
  D3D12DDI_CORELAYER_DEVICECALLBACKS_0003 umCallbacks;
  D3D12DDI_CORELAYER_DEVICECALLBACKS_0022 umCallbacks0022;
  bool hasUmCallbacks;
  bool hasUmCallbacks0022;
  UINT ddiVersion;
  UINT interfaceVer;
  D3DKMT_HANDLE pagingQueue;
  D3DKMT_HANDLE pagingSyncObj;
  struct CommandQueue *direct;
  BackendDevice *vk;
  volatile LONG readbackHeapCount;
  CRITICAL_SECTION lock;
  SRWLOCK mappedTexLock;
  Heap *mappedTextures;
  Resource *residents;
};
struct DeviceLock {
  Device *d;
  explicit DeviceLock(Device *dev):d(dev) { EnterCriticalSection(&d->lock); }
  ~DeviceLock() { LeaveCriticalSection(&d->lock); }
};
struct Heap {
  Device *dev;
  D3DKMT_HANDLE hWddmAlloc;
  BackendHeap *vkHeap;
  BackendResource *spanBuf;
  Resource *committedRes;
  HANDLE hRTResource;
  bool cpuTexMapped;
  bool cpuWriteDirty;
  bool pendingGpuWrite;
  Heap *mappedNext;
  UINT64 byteSize;
  D3D12DDI_MEMORY_POOL pool;
  D3D12DDI_CPU_PAGE_PROPERTY cpuProp;
  D3D12DDI_HEAP_FLAGS flags;
};
struct Resource {
  Device *dev;
  Heap *heap;
  BackendResource *vkRes;
  Resource *presentShadow;
  Resource *nextResident;
  bool recentlyUsed,trimmed,managed;
  D3D12DDI_HRTRESOURCE hRTResource;
  D3DKMT_HANDLE kmtAlloc;
  bool kmtOwned;
  bool kmtAssocWithRes;
  D3D12DDI_RESOURCE_TYPE type;
  D3D12DDI_TEXTURE_LAYOUT origLayout;
  UINT64 width;
  UINT height;
  UINT16 depthOrArray;
  UINT16 mipLevels;
  UINT sampleCount;
  DXGI_FORMAT format;
  UINT rowPitch;
  UINT64 totalBytes;
  UINT64 heapOffset;
  D3D12DDI_RESOURCE_STATES state;
};
struct Fence {
  Device *dev;
  BackendFence *vkFence;
  volatile uint64_t *valPtr;
  uint64_t fallbackVal;
};
struct DescriptorHeap {
  Device *dev;
  D3D12DDI_DESCRIPTOR_HEAP_TYPE type;
  UINT numDescriptors;
  BackendDescHeap *vkHeap;
  uint64_t cpuStart;
  uint64_t gpuStart;
};
struct CommandPool {
  Device *dev;
  BackendAllocator *allocs[4];
};
struct CommandRecorder {
  Device *dev;
  CommandPool *pool;
  D3D12DDI_COMMAND_QUEUE_FLAGS queueFlags;
};
struct CommandList {
  Device *dev;
  D3D12DDI_HRTCOMMANDLIST hRTCommandList;
  D3D12DDI_COMMAND_LIST_TYPE type;
  uint32_t clType;
  BackendCmdList *vkCl;
  BackendAllocator *fallbackAlloc;
  bool closed;
  bool synchronousPresent;
  uint32_t barrierCount;
};
struct Admission {
  UINT64 value;
  HANDLE event;
};
struct CommandQueue {
  CommandQueue *next;
  Device *dev;
  D3D12DDI_HRTCOMMANDQUEUE hRTQueue;
  HANDLE hWddmCtx;
  D3D12DDI_COMMAND_QUEUE_FLAGS flags;
  uint32_t clType;
  UINT nodeMask;
  BackendQueue *vkQueue;
  uint64_t submittedCount;
  bool hasFenceBridge;
  bool hasUnbridgedVkWork;
  D3DKMT_HANDLE doneFence;
  BackendFence *execFence;
  BackendFence *admitFence;
  CRITICAL_SECTION submitLock;
  SRWLOCK lock;
  CONDITION_VARIABLE retiredCv;
  UINT64 submitted;
  UINT64 signaled;
  bool exiting;
  Admission *pending;
  UINT pendingHead;
  UINT pendingCount;
  UINT pendingCap;
  HANDLE *freeEvents;
  UINT freeCount;
  UINT freeCap;
  HANDLE workerThread;
  HANDLE wakeEvent;
  HANDLE doneEvent;
};
struct ElemLayoutObj {
  Device *dev;
  InputElement *elements;
  uint32_t numElements;
};
struct BlendObj {
  Device *dev;
  BlendDesc desc;
};
struct DepthStencilObj {
  Device *dev;
  DepthStencilDesc desc;
};
struct RasterizerObj {
  Device *dev;
  RasterizerDesc desc;
};
struct ShaderObj {
  Device *dev;
  uint8_t *dxbc;
  size_t dxbcSize;
  int stage;
  bool hasStreamOutput;
  SoDeclEntry *soEntries;
  uint32_t soNumEntries;
  uint32_t *soStrides;
  uint32_t soNumStrides;
  uint32_t soRasterizedStream;
};
struct RootSigObj {
  Device *dev;
  BackendRootSig *vk;
};
struct PsoObj {
  Device *dev;
  BackendPso *vk;
};
struct QueryHeapObj {
  Device *dev;
  BackendQueryHeap *vk;
};
struct CmdSigObj {
  Device *dev;
  BackendCmdSig *vk;
};
struct PipeLibObj {
  Device *dev;
  BackendPipeLib *vkLib;
  void *initialBlob;
};
static uint32_t ClTypeFromDdi(D3D12DDI_COMMAND_LIST_TYPE t, D3D12DDI_COMMAND_QUEUE_FLAGS qf) {
  if (t == D3D12DDI_COMMAND_LIST_TYPE_BUNDLE) return CL_TYPE_BUNDLE;
  if (qf & D3D12DDI_COMMAND_QUEUE_FLAG_3D) return CL_TYPE_DIRECT;
  if (qf & D3D12DDI_COMMAND_QUEUE_FLAG_COMPUTE) return CL_TYPE_COMPUTE;
  if (qf & D3D12DDI_COMMAND_QUEUE_FLAG_COPY) return CL_TYPE_COPY;
  return CL_TYPE_DIRECT;
}
static uint32_t ClTypeFromQueueFlags(D3D12DDI_COMMAND_QUEUE_FLAGS qf) {
  if (qf & D3D12DDI_COMMAND_QUEUE_FLAG_3D) return CL_TYPE_DIRECT;
  if (qf & D3D12DDI_COMMAND_QUEUE_FLAG_COMPUTE) return CL_TYPE_COMPUTE;
  if (qf & D3D12DDI_COMMAND_QUEUE_FLAG_COPY) return CL_TYPE_COPY;
  return CL_TYPE_DIRECT;
}
static uint32_t TranslateResFlags(D3D12DDI_RESOURCE_FLAGS_0003 f, D3D12DDI_RESOURCE_TYPE rtype) {
  uint32_t out = 0u;
  bool isBuf = (rtype == D3D12DDI_RT_BUFFER);
  if (f & D3D12DDI_RESOURCE_FLAG_0003_RENDER_TARGET) out |= 0x001u;
  if (f & D3D12DDI_RESOURCE_FLAG_0003_DEPTH_STENCIL) out |= 0x002u;
  if (f & D3D12DDI_RESOURCE_FLAG_0022_UNORDERED_ACCESS) out |= 0x004u;
  if (!isBuf && (f & D3D12DDI_RESOURCE_FLAG_0003_DEPTH_STENCIL) && !(f & D3D12DDI_RESOURCE_FLAG_0003_SHADER_RESOURCE)) out |= 0x008u;
  if (f & D3D12DDI_RESOURCE_FLAG_0003_CROSS_ADAPTER) out |= 0x010u;
  if (f & D3D12DDI_RESOURCE_FLAG_0003_SIMULTANEOUS_ACCESS) out |= 0x020u;
  if (f & D3D12DDI_RESOURCE_FLAG_0020_VIDEO_DECODE_REFERENCE_ONLY) out |= 0x040u;
  if (f & D3D12DDI_RESOURCE_FLAG_0088_RAYTRACING_ACCELERATION_STRUCTURE) out |= 0x100u;
  if ((UINT)f & 0x8000u) out |= 0x400u;
  return out;
}
static DXGI_FORMAT TextureStorageFormat(DXGI_FORMAT format) {
  switch (format) {
  case DXGI_FORMAT_R32G32B32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_TYPELESS;
  case DXGI_FORMAT_R32G32B32_FLOAT: return DXGI_FORMAT_R32G32B32A32_FLOAT;
  case DXGI_FORMAT_R32G32B32_UINT: return DXGI_FORMAT_R32G32B32A32_UINT;
  case DXGI_FORMAT_R32G32B32_SINT: return DXGI_FORMAT_R32G32B32A32_SINT;
  default: return format;
  }
}
static void FillResDesc(ResourceDesc *out, const D3D12DDIARG_CREATERESOURCE_0003 *r) {
  memset(out, 0, sizeof(*out));
  if (!r) return;
  out->dimension = (uint32_t)r->ResourceType;
  out->alignment = 0ULL;
  out->width = r->Width;
  out->height = r->Height ? r->Height : 1u;
  out->depthOrArray = r->DepthOrArraySize ? r->DepthOrArraySize : 1u;
  out->mipLevels = (r->ResourceType == D3D12DDI_RT_BUFFER) ? 1u : r->MipLevels;
  out->format = (r->ResourceType == D3D12DDI_RT_BUFFER) ? 0u : (uint32_t)r->Format;
  out->sampleCount = r->SampleDesc.Count ? r->SampleDesc.Count : 1u;
  out->sampleQuality = (r->ResourceType == D3D12DDI_RT_BUFFER) ? 0u : r->SampleDesc.Quality;
  out->layout = (r->ResourceType == D3D12DDI_RT_BUFFER) ? 1u : (uint32_t)r->Layout;
  out->d3d12Flags = TranslateResFlags(r->Flags, r->ResourceType);
  if (r->ResourceType != D3D12DDI_RT_BUFFER && !(out->d3d12Flags & 0x12U))
    out->format = TextureStorageFormat(r->Format);
  out->initialState = (uint32_t)r->InitialResourceState;
}
static bool IsDepthFormat(DXGI_FORMAT fmt) {
  switch (fmt) {
  case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
  case DXGI_FORMAT_D32_FLOAT:
  case DXGI_FORMAT_D24_UNORM_S8_UINT:
  case DXGI_FORMAT_D16_UNORM:
    return true;
  default:
    return false;
  }
}
static void FillClearValue(ClearValue *out, const D3D12DDI_CLEAR_VALUES *cv) {
  memset(out, 0, sizeof(*out));
  if (!cv || cv->Format == DXGI_FORMAT_UNKNOWN) return;
  out->valid = 1u;
  out->format = TextureStorageFormat(cv->Format);
  out->isDepth = IsDepthFormat(cv->Format) ? 1u : 0u;
  if (out->isDepth) {
    out->depth = cv->DepthStencil.Depth;
    out->stencil = cv->DepthStencil.Stencil;
  } else {
    memcpy(out->color, cv->Color, sizeof(out->color));
  }
}
static void FillHeapDesc(HeapDesc *out, const D3D12DDIARG_CREATEHEAP_0001 *h, UINT64 resolvedBytes) {
  memset(out, 0, sizeof(*out));
  if (!h) return;
  out->sizeBytes = resolvedBytes;
  out->alignment = h->Alignment;
  out->ddiMemoryPool = (uint32_t)h->MemoryPool;
  out->ddiCpuPageProperty = (uint32_t)h->CPUPageProperty + 1u;
  out->ddiHeapFlags = (uint32_t)h->Flags;
  out->isPrimary = (h->Flags & D3D12DDI_HEAP_FLAG_PRIMARY) ? 1u : 0u;
}
static uint32_t FormatBpp(DXGI_FORMAT fmt) {
  switch (fmt) {
  case DXGI_FORMAT_R32G32B32A32_TYPELESS:
  case DXGI_FORMAT_R32G32B32A32_FLOAT:
  case DXGI_FORMAT_R32G32B32A32_UINT:
  case DXGI_FORMAT_R32G32B32A32_SINT:
    return 16;
  case DXGI_FORMAT_R32G32B32_TYPELESS:
  case DXGI_FORMAT_R32G32B32_FLOAT:
  case DXGI_FORMAT_R32G32B32_UINT:
  case DXGI_FORMAT_R32G32B32_SINT:
    return 12;
  case DXGI_FORMAT_R16G16B16A16_TYPELESS:
  case DXGI_FORMAT_R16G16B16A16_FLOAT:
  case DXGI_FORMAT_R16G16B16A16_UNORM:
  case DXGI_FORMAT_R16G16B16A16_UINT:
  case DXGI_FORMAT_R16G16B16A16_SNORM:
  case DXGI_FORMAT_R16G16B16A16_SINT:
  case DXGI_FORMAT_R32G32_TYPELESS:
  case DXGI_FORMAT_R32G32_FLOAT:
  case DXGI_FORMAT_R32G32_UINT:
  case DXGI_FORMAT_R32G32_SINT:
    return 8;
  case DXGI_FORMAT_R8G8_TYPELESS:
  case DXGI_FORMAT_R8G8_UNORM:
  case DXGI_FORMAT_R16_TYPELESS:
  case DXGI_FORMAT_R16_FLOAT:
  case DXGI_FORMAT_R16_UNORM:
  case DXGI_FORMAT_R16_UINT:
  case DXGI_FORMAT_D16_UNORM:
  case DXGI_FORMAT_B5G6R5_UNORM:
    return 2;
  case DXGI_FORMAT_R8_TYPELESS:
  case DXGI_FORMAT_R8_UNORM:
  case DXGI_FORMAT_R8_UINT:
  case DXGI_FORMAT_A8_UNORM:
    return 1;
  default:
    return 4;
  }
}
static uint32_t D3dFormat(DXGI_FORMAT fmt) {
  switch (fmt) {
  case DXGI_FORMAT_B8G8R8A8_UNORM:
  case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
  case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    return 21;
  case DXGI_FORMAT_B8G8R8X8_UNORM:
  case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
  case DXGI_FORMAT_B8G8R8X8_TYPELESS:
    return 22;
  case DXGI_FORMAT_R10G10B10A2_UNORM:
  case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    return 31;
  case DXGI_FORMAT_R8G8B8A8_UNORM:
  case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
  case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    return 32;
  case DXGI_FORMAT_R16G16B16A16_FLOAT:
  case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    return 113;
  case DXGI_FORMAT_R32G32B32A32_TYPELESS:
  case DXGI_FORMAT_R32G32B32A32_FLOAT:
  case DXGI_FORMAT_R32G32B32A32_UINT:
  case DXGI_FORMAT_R32G32B32A32_SINT:
    return D3DDDIFMT_A32B32G32R32F;
  default:
    return 21;
  }
}
static UINT64 AlignUp64(UINT64 v, UINT64 a) {
  if (a <= 1) return v;
  return (v + a - 1) & ~(a - 1);
}
static UINT64 CalcResBytes(const D3D12DDIARG_CREATERESOURCE_0003 *r, UINT *outPitch) {
  if (!r) {
    if (outPitch) *outPitch = 0;
    return 4096ULL;
  }
  if (r->ResourceType == D3D12DDI_RT_BUFFER) {
    if (outPitch) *outPitch = (UINT)r->Width;
    return AlignUp64(r->Width, 4096ULL);
  }
  UINT bpp = FormatBpp(r->Format);
  UINT pitch = (UINT)AlignUp64(r->Width * bpp, DEFAULT_PITCH_ALIGN);
  UINT h = r->Height ? r->Height : 1U;
  UINT d = r->DepthOrArraySize ? r->DepthOrArraySize : 1U;
  if (outPitch) *outPitch = pitch;
  return AlignUp64((UINT64)pitch * h * d, 4096ULL);
}
static void SetDeviceError(Device *dev, HRESULT hr) {
  if (dev && dev->hasUmCallbacks && dev->umCallbacks.pfnSetErrorCb) dev->umCallbacks.pfnSetErrorCb(dev->hRTDevice, hr);
}
static void SetCmdListError(CommandList *cl, HRESULT hr) {
  if (cl && cl->dev && cl->dev->hasUmCallbacks && cl->dev->umCallbacks.pfnSetCommandListErrorCb)
    cl->dev->umCallbacks.pfnSetCommandListErrorCb(cl->hRTCommandList, hr);
}
static HRESULT paging_result(Device *dev,HRESULT hr,UINT64 value) {
  if (hr != E_PENDING) return hr;
  auto cb=dev->ktCallbacks.pfnWaitForSynchronizationObjectFromCpuCb;
  if (!cb || !dev->pagingSyncObj) return E_FAIL;
  D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMCPU w{};
  w.ObjectCount=1;
  w.ObjectHandleArray=&dev->pagingSyncObj;
  w.FenceValueArray=&value;
  return cb(dev->hRTDevice.handle,&w);
}
static HRESULT MakeResident(Device *dev, D3DKMT_HANDLE hAlloc) {
  if (!dev || !hAlloc) return E_INVALIDARG;
  if (!dev->ktCallbacks.pfnMakeResidentCb || !dev->pagingQueue) return DXGI_ERROR_UNSUPPORTED;
  D3DDDI_MAKERESIDENT mr;
  memset(&mr, 0, sizeof(mr));
  mr.hPagingQueue = dev->pagingQueue;
  mr.NumAllocations = 1;
  mr.AllocationList = &hAlloc;
  mr.Flags.CantTrimFurther = 1;
  mr.Flags.MustSucceed = 1;
  HRESULT hr = dev->ktCallbacks.pfnMakeResidentCb(dev->hRTDevice.handle, &mr);
  return paging_result(dev,hr,mr.PagingFenceValue);
}
static HRESULT ReleaseKmtAlloc(Device *dev, HANDLE hRTRes, D3DKMT_HANDLE hAlloc, bool assocWithRes) {
  if (!dev || (!hAlloc && !assocWithRes)) return S_OK;
  if (!dev->hasUmCallbacks0022 || !dev->umCallbacks0022.pfnDeallocateCb) return S_OK;
  D3D12DDICB_DEALLOCATE_0022 da;
  memset(&da, 0, sizeof(da));
  if (assocWithRes && hRTRes) {
    da.hResource = hRTRes;
    HRESULT hr = dev->umCallbacks0022.pfnDeallocateCb(dev->hRTDevice, &da);
    if (SUCCEEDED(hr) || !hAlloc) return hr;
  }
  if (hAlloc) {
    memset(&da, 0, sizeof(da));
    da.NumAllocations = 1;
    da.HandleList = &hAlloc;
    return dev->umCallbacks0022.pfnDeallocateCb(dev->hRTDevice, &da);
  }
  return S_OK;
}
static bool IsLinearExternalFormat(DXGI_FORMAT fmt) {
  switch (fmt) {
  case DXGI_FORMAT_B8G8R8A8_UNORM:
  case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
  case DXGI_FORMAT_B8G8R8A8_TYPELESS:
  case DXGI_FORMAT_B8G8R8X8_UNORM:
  case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
  case DXGI_FORMAT_B8G8R8X8_TYPELESS:
  case DXGI_FORMAT_R8G8B8A8_UNORM:
  case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
  case DXGI_FORMAT_R8G8B8A8_TYPELESS:
  case DXGI_FORMAT_R10G10B10A2_UNORM:
  case DXGI_FORMAT_R16G16B16A16_FLOAT:
    return true;
  default:
    return false;
  }
}
struct SharedTextureInfo {
  A830_RESOURCE allocation;
  UINT tag;
  DXGI_FORMAT format;
  UINT flags;
};
static constexpr UINT SharedTextureTag = 0x32314441u;
static bool IsExternalStorage(DXGI_FORMAT fmt) {
  return IsLinearExternalFormat(fmt) || (fmt >= DXGI_FORMAT_R32G32B32A32_TYPELESS && fmt <= DXGI_FORMAT_R32G32B32A32_SINT);
}
static bool IsShareableTexture(const D3D12DDIARG_CREATEHEAP_0001 *pHeapArgs, const ResourceDesc *rd) {
  if (!pHeapArgs || !rd) return false;
  if (pHeapArgs->CPUPageProperty != D3D12DDI_CPU_PAGE_PROPERTY_NOT_AVAILABLE) return false;
  if (rd->dimension != 3u) return false;
  if (rd->width == 0ULL || rd->height == 0u) return false;
  if (rd->depthOrArray != 1u || rd->mipLevels != 1u || rd->sampleCount != 1u) return false;
  if (rd->d3d12Flags & ~0x25u) return false;
  return IsExternalStorage((DXGI_FORMAT)rd->format);
}
static BackendResource *Import(Device *dev, UINT alloc, const ResourceDesc *rd, bool opened, UINT *pitch, uint64_t *size) {
  A830_ALLOCATION_ADDRESS addr = {A830_ABI_VERSION, alloc};
  D3DDDICB_ESCAPE cb{};
  cb.hDevice = dev->hRTDevice.handle;
  cb.pPrivateDriverData = &addr;
  cb.PrivateDriverDataSize = sizeof(addr);
  if (!dev->ktCallbacks.pfnEscapeCb || FAILED(dev->ktCallbacks.pfnEscapeCb(dev->adapter->hRTAdapter.handle, &cb))) return nullptr;
  *pitch = addr.Pitch;
  *size = addr.Size;
  return ImportImage(dev->vk, rd, addr.Address, pitch, size, opened);
}
static void TrackResident(Device *d, Resource *r) {
  DeviceLock lock(d);
  r->recentlyUsed=true;
  r->nextResident=d->residents;
  d->residents=r;
}
static HRESULT CreateLinearExternalRes(Device *dev, Resource *res, HANDLE hRTRes, const ResourceDesc *rd, bool isPrimary) {
  if (!dev || !dev->vk || !res || !rd) return E_INVALIDARG;
  if (rd->dimension != 3u || rd->width == 0ULL || rd->height == 0u || rd->depthOrArray != 1u || rd->sampleCount != 1u ||
      !IsExternalStorage((DXGI_FORMAT)rd->format))
    return E_INVALIDARG;
  if (!dev->hasUmCallbacks0022 || !dev->umCallbacks0022.pfnAllocateCb) return E_FAIL;
  UINT pitch = 0;
  uint64_t size = 0;
  ImportImage(dev->vk, rd, 0, &pitch, &size, false);
  if (!size || size > UINT_MAX) return E_INVALIDARG;
  A830_RESOURCE data = {A830_ABI_VERSION,
                        (UINT)size,
                        (UINT)rd->width,
                        rd->height,
                        pitch,
                        D3dFormat((DXGI_FORMAT)rd->format),
                        A830_RESOURCE_OWNED | (isPrimary ? A830_RESOURCE_PRIMARY : 0u),
                        D3DDDI_ROTATION_IDENTITY};
  D3D12DDI_ALLOCATION_INFO_0022 info{};
  info.pPrivateDriverData = &data;
  info.PrivateDriverDataSize = sizeof(data);
  if (dev->adapter->planes>1 && (isPrimary || (rd->d3d12Flags & 0x20u)) && A830ScanoutFormat(data.Format)) data.Flags|=A830_RESOURCE_OVERLAY;
  if (isPrimary) info.Flags = D3D12DDI_ALLOCATION_INFO_FLAGS_0022_PRIMARY;
  SharedTextureInfo meta{data, SharedTextureTag, res->format, rd->d3d12Flags};
  bool extended = !isPrimary && (!IsLinearExternalFormat((DXGI_FORMAT)rd->format) || (rd->d3d12Flags & 5u) != 1u);
  D3D12DDICB_ALLOCATE_0022 al{&meta, extended ? (UINT)sizeof(meta) : (UINT)sizeof(data), hRTRes, 0, 1, &info};
  HRESULT hr = dev->umCallbacks0022.pfnAllocateCb(dev->hRTDevice, &al);
  if (FAILED(hr)) return hr;
  hr = MakeResident(dev, info.hAllocation);
  if (SUCCEEDED(hr)) res->vkRes = Import(dev, info.hAllocation, rd, false, &pitch, &size);
  if (!res->vkRes) {
    ReleaseKmtAlloc(dev, hRTRes, info.hAllocation, hRTRes != nullptr);
    return FAILED(hr) ? hr : E_OUTOFMEMORY;
  }
  res->kmtAlloc = info.hAllocation;
  res->kmtOwned = true;
  res->kmtAssocWithRes = hRTRes != nullptr;
  res->rowPitch = pitch;
  res->totalBytes = size;
  TrackResident(dev,res);
  return S_OK;
}
static bool UntrackMappedTexture(Device *dev, Heap *hp, bool *outShouldFlush) {
  if (outShouldFlush) *outShouldFlush = false;
  if (!dev || !hp) return false;
  bool removed = false;
  AcquireSRWLockExclusive(&dev->mappedTexLock);
  Heap **pp = &dev->mappedTextures;
  while (*pp && *pp != hp)
    pp = &(*pp)->mappedNext;
  if (*pp) {
    if (outShouldFlush) {
      *outShouldFlush =
          (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_COMBINE) || (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_BACK && hp->cpuWriteDirty);
    }
    *pp = hp->mappedNext;
    hp->mappedNext = NULL;
    hp->cpuTexMapped = false;
    hp->cpuWriteDirty = false;
    hp->pendingGpuWrite = false;
    removed = true;
  }
  ReleaseSRWLockExclusive(&dev->mappedTexLock);
  return removed;
}
static void NoteGpuTextureWrite(Resource *dst) {
  if (!dst || !dst->dev || !dst->heap || dst->type == D3D12DDI_RT_BUFFER) return;
  Heap *hp = dst->heap;
  if (hp->cpuProp != D3D12DDI_CPU_PAGE_PROPERTY_WRITE_BACK) return;
  if (hp->cpuTexMapped) {
    AcquireSRWLockExclusive(&dst->dev->mappedTexLock);
    if (hp->cpuTexMapped) hp->pendingGpuWrite = true;
    ReleaseSRWLockExclusive(&dst->dev->mappedTexLock);
  }
}
static int FlushMappedTextures(Device *dev) {
  if (!dev) return 0;
  int rc = 0;
  AcquireSRWLockExclusive(&dev->mappedTexLock);
  for (Heap *hp = dev->mappedTextures; hp != NULL; hp = hp->mappedNext) {
    if (!hp->committedRes || !hp->committedRes->vkRes) continue;
    bool shouldFlush = false;
    if (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_COMBINE) {
      shouldFlush = true;
    } else if (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_BACK) {
      shouldFlush = hp->cpuWriteDirty;
      if (hp->pendingGpuWrite) {
        hp->cpuWriteDirty = false;
        hp->pendingGpuWrite = false;
      }
    }
    if (shouldFlush) {
      int r = BackendResFlushCpuWrites(hp->committedRes->vkRes);
      if (r != 0 && rc == 0) rc = r;
    }
  }
  ReleaseSRWLockExclusive(&dev->mappedTexLock);
  return rc;
}
static HANDLE QueueTakeEvent(CommandQueue *q) {
  HANDLE ev = NULL;
  AcquireSRWLockExclusive(&q->lock);
  if (q->freeCount > 0U) ev = q->freeEvents[--q->freeCount];
  ReleaseSRWLockExclusive(&q->lock);
  return ev ? ev : CreateEventW(NULL, FALSE, FALSE, NULL);
}
static void QueuePutEvent(CommandQueue *q, HANDLE ev) {
  if (!ev) return;
  AcquireSRWLockExclusive(&q->lock);
  if (q->freeCount == q->freeCap) {
    UINT cap = q->freeCap ? q->freeCap * 2U : 8U;
    HANDLE *arr = (HANDLE *)realloc(q->freeEvents, cap * sizeof(*arr));
    if (arr) {
      q->freeEvents = arr;
      q->freeCap = cap;
    }
  }
  if (q->freeCount < q->freeCap) {
    q->freeEvents[q->freeCount++] = ev;
    ev = NULL;
  }
  ReleaseSRWLockExclusive(&q->lock);
  if (ev) CloseHandle(ev);
}
static bool QueuePushAdmission(CommandQueue *q, UINT64 value, HANDLE ev) {
  if (q->pendingCount == q->pendingCap) {
    UINT cap = q->pendingCap ? q->pendingCap * 2U : 16U;
    Admission *ring = (Admission *)malloc(cap * sizeof(*ring));
    if (!ring) return false;
    for (UINT i = 0; i < q->pendingCount; i++)
      ring[i] = q->pending[(q->pendingHead + i) % q->pendingCap];
    free(q->pending);
    q->pending = ring;
    q->pendingHead = 0;
    q->pendingCap = cap;
  }
  Admission a;
  a.value = value;
  a.event = ev;
  q->pending[(q->pendingHead + q->pendingCount++) % q->pendingCap] = a;
  return true;
}
static void QueueSignalDone(CommandQueue *q, UINT64 value) {
  Device *dev = q->dev;
  if (!dev || !dev->hasKtCallbacks || !dev->ktCallbacks.pfnSignalSynchronizationObjectFromCpuCb || !q->doneFence) return;
  D3DDDICB_SIGNALSYNCHRONIZATIONOBJECTFROMCPU sig;
  memset(&sig, 0, sizeof(sig));
  sig.ObjectCount = 1;
  sig.ObjectHandleArray = &q->doneFence;
  sig.FenceValueArray = &value;
  HRESULT hr = dev->ktCallbacks.pfnSignalSynchronizationObjectFromCpuCb(dev->hRTDevice.handle, &sig);
  if (FAILED(hr)) SetDeviceError(dev, hr);
}
static DWORD WINAPI QueueWorker(LPVOID param) {
  CommandQueue *q = (CommandQueue *)param;
  UINT64 armed = 0ULL;
  bool drained = false;
  for (;;) {
    AcquireSRWLockExclusive(&q->lock);
    UINT64 submitted = q->submitted;
    bool exiting = q->exiting;
    Admission head;
    head.value = 0ULL;
    head.event = NULL;
    if (q->pendingCount > 0U && !exiting) head = q->pending[q->pendingHead];
    ReleaseSRWLockExclusive(&q->lock);
    UINT64 done = BackendFenceGetCompletedValue(q->execFence);
    if (done == UINT64_MAX) {
      done = submitted;
    }
    if (done > q->signaled) {
      QueueSignalDone(q, done);
      AcquireSRWLockExclusive(&q->lock);
      q->signaled = done;
      WakeAllConditionVariable(&q->retiredCv);
      ReleaseSRWLockExclusive(&q->lock);
    }
    if (exiting && !drained) {
      BackendFenceSignalCpu(q->admitFence, submitted);
      drained = true;
    }
    if (exiting && done >= submitted) break;
    bool setEvOk = true;
    if (done < submitted && armed != done + 1ULL) {
      if (BackendFenceSetEvent(q->execFence, done + 1ULL, q->doneEvent) == 0) {
        armed = done + 1ULL;
      } else {
        setEvOk = false;
      }
    }
    HANDLE handles[3];
    handles[0] = q->wakeEvent;
    handles[1] = q->doneEvent;
    handles[2] = head.event;
    DWORD waitMs = (done < submitted) ? (setEvOk ? 50U : 10U) : INFINITE;
    DWORD r = WaitForMultipleObjects(head.event ? 3U : 2U, handles, FALSE, waitMs);
    if (r == WAIT_OBJECT_0 + 2U) {
      BackendFenceSignalCpu(q->admitFence, head.value);
      AcquireSRWLockExclusive(&q->lock);
      if (q->pendingCount > 0U) {
        q->pendingHead = (q->pendingHead + 1U) % q->pendingCap;
        q->pendingCount--;
      }
      ReleaseSRWLockExclusive(&q->lock);
      QueuePutEvent(q, head.event);
    } else if (r == WAIT_FAILED) {
      Sleep(1);
    }
  }
  return 0;
}
static void QueueAdmit(CommandQueue *q, UINT64 value) {
  Device *dev = q->dev;
  HANDLE ev = QueueTakeEvent(q);
  if (!ev) return;
  D3DDDICB_SIGNALSYNCHRONIZATIONOBJECTFROMGPU2 sig;
  memset(&sig, 0, sizeof(sig));
  sig.Flags.SignalAtSubmission = 1;
  sig.Flags.EnqueueCpuEvent = 1;
  sig.BroadcastContextCount = 1;
  sig.BroadcastContextArray = &q->hWddmCtx;
  sig.CpuEventHandle = ev;
  HRESULT hr = dev->ktCallbacks.pfnSignalSynchronizationObjectFromGpu2Cb(dev->hRTDevice.handle, &sig);
  if (FAILED(hr)) {
    QueuePutEvent(q, ev);
    return;
  }
  if (WaitForSingleObject(ev, 0) == WAIT_OBJECT_0) {
    QueuePutEvent(q, ev);
    return;
  }
  BackendQueueWaitAsync(q->vkQueue, q->admitFence, value);
  AcquireSRWLockExclusive(&q->lock);
  bool queued = QueuePushAdmission(q, value, ev);
  ReleaseSRWLockExclusive(&q->lock);
  if (!queued) {
    BackendFenceSignalCpu(q->admitFence, value);
    QueuePutEvent(q, ev);
    return;
  }
}
static void QueueRetireAfter(CommandQueue *q, UINT64 value) {
  Device *dev = q->dev;
  D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMGPU wait;
  memset(&wait, 0, sizeof(wait));
  wait.hContext = q->hWddmCtx;
  wait.ObjectCount = 1;
  wait.ObjectHandleArray = &q->doneFence;
  wait.MonitoredFenceValueArray = &value;
  HRESULT hr = dev->ktCallbacks.pfnWaitForSynchronizationObjectFromGpuCb(dev->hRTDevice.handle, &wait);
  if (FAILED(hr)) SetDeviceError(dev, hr);
}
static void QueueWaitRetired(CommandQueue *q, DWORD timeoutMs) {
  if (!q || !q->hasFenceBridge) return;
  AcquireSRWLockExclusive(&q->lock);
  UINT64 target = q->submitted;
  while (q->signaled < target) {
    if (!SleepConditionVariableSRW(&q->retiredCv, &q->lock, timeoutMs, 0)) {
      break;
    }
  }
  ReleaseSRWLockExclusive(&q->lock);
}
static VOID APIENTRY D12ExecuteCommandLists(D3D12DDI_HCOMMANDQUEUE hQueue, UINT Count, const D3D12DDI_HCOMMANDLIST *pCmdLists) {
  CommandQueue *q = (CommandQueue *)hQueue.pDrvPrivate;
  if (!q || !q->vkQueue || !pCmdLists || Count == 0) return;
  BackendCmdList *stackLists[16];
  BackendCmdList **arr = (Count <= 16U) ? stackLists : (BackendCmdList **)calloc(Count, sizeof(*arr));
  if (!arr) {
    SetDeviceError(q->dev, E_OUTOFMEMORY);
    return;
  }
  UINT n = 0;
  bool syncPresent = false;
  for (UINT i = 0; i < Count; i++) {
    CommandList *cl = (CommandList *)pCmdLists[i].pDrvPrivate;
    if (cl && cl->vkCl) {
      arr[n++] = cl->vkCl;
      if (cl->synchronousPresent) syncPresent = true;
    }
  }
  if (n > 0) {
    if (FlushMappedTextures(q->dev) != 0) {
      SetDeviceError(q->dev, E_FAIL);
      if (arr != stackLists) free(arr);
      return;
    }
    EnterCriticalSection(&q->submitLock);
    UINT64 value = q->submitted + 1ULL;
    if (q->hasFenceBridge) {
      QueueAdmit(q, value);
      BackendQueueExecute(q->vkQueue, n, arr);
      BackendQueueSignalAsync(q->vkQueue, q->execFence, value);
      QueueRetireAfter(q, value);
      q->hasUnbridgedVkWork = false;
      AcquireSRWLockExclusive(&q->lock);
      q->submitted = value;
      ReleaseSRWLockExclusive(&q->lock);
      SetEvent(q->wakeEvent);
    } else {
      BackendQueueExecute(q->vkQueue, n, arr);
      q->submitted = value;
    }
    LeaveCriticalSection(&q->submitLock);
    if (syncPresent) {
      if (q->hasFenceBridge) {
        bool timedOut = false;
        AcquireSRWLockExclusive(&q->lock);
        while (q->signaled < value) {
          if (!SleepConditionVariableSRW(&q->retiredCv, &q->lock, 5000U, 0)) {
            timedOut = true;
            break;
          }
        }
        ReleaseSRWLockExclusive(&q->lock);
        if (timedOut) {
          SetDeviceError(q->dev, DXGI_ERROR_DEVICE_HUNG);
          if (arr != stackLists) free(arr);
          return;
        }
      } else if (q->dev && q->dev->vk) {
        BackendDeviceWaitIdle(q->dev->vk);
      }
    }
  }
  if (arr != stackLists) free(arr);
  q->submittedCount += Count;
}
static VOID APIENTRY D12UpdateTileMappings(D3D12DDI_HCOMMANDQUEUE hQueue, D3D12DDI_HRESOURCE hRes, UINT NumRegions,
                                           const D3D12DDI_TILED_RESOURCE_COORDINATE *pCoords, const D3D12DDI_TILE_REGION_SIZE *pSizes,
                                           D3D12DDI_HHEAP hHeap, UINT NumRanges, const D3D12DDI_TILE_RANGE_FLAGS *pRangeFlags,
                                           const UINT *pHeapOffsets, const UINT *pTileCounts, D3D12DDI_TILE_MAPPING_FLAGS Flags) {
  CommandQueue *q = (CommandQueue *)hQueue.pDrvPrivate;
  Resource *res = (Resource *)hRes.pDrvPrivate;
  Heap *hp = (Heap *)hHeap.pDrvPrivate;
  if (!q || !q->vkQueue || !res || !res->vkRes) return;
  TileCoord *cArr = NULL;
  TileRegionSize *sArr = NULL;
  if (NumRegions > 0 && pCoords) {
    cArr = (TileCoord *)calloc(NumRegions, sizeof(*cArr));
    if (!cArr) {
      SetDeviceError(q->dev, E_OUTOFMEMORY);
      return;
    }
    for (UINT i = 0; i < NumRegions; i++) {
      cArr[i].x = pCoords[i].X;
      cArr[i].y = pCoords[i].Y;
      cArr[i].z = pCoords[i].Z;
      cArr[i].subresource = pCoords[i].Subresource;
    }
  }
  if (NumRegions > 0 && pSizes) {
    sArr = (TileRegionSize *)calloc(NumRegions, sizeof(*sArr));
    if (!sArr) {
      free(cArr);
      SetDeviceError(q->dev, E_OUTOFMEMORY);
      return;
    }
    for (UINT i = 0; i < NumRegions; i++) {
      sArr[i].numTiles = pSizes[i].NumTiles;
      sArr[i].useBox = pSizes[i].UseBox ? 1u : 0u;
      sArr[i].width = pSizes[i].Width;
      sArr[i].height = pSizes[i].Height;
      sArr[i].depth = pSizes[i].Depth;
    }
  }
  EnterCriticalSection(&q->submitLock);
  BackendQueueUpdateTileMappings(q->vkQueue, res->vkRes, NumRegions, cArr, sArr, hp ? hp->vkHeap : NULL, NumRanges, (const uint32_t *)pRangeFlags,
                                 pHeapOffsets, pTileCounts, (uint32_t)Flags);
  q->hasUnbridgedVkWork = true;
  LeaveCriticalSection(&q->submitLock);
  free(sArr);
  free(cArr);
}
static VOID APIENTRY D12CopyTileMappings(D3D12DDI_HCOMMANDQUEUE hQueue, D3D12DDI_HRESOURCE hDst,
                                         const D3D12DDI_TILED_RESOURCE_COORDINATE *pDstCoord, D3D12DDI_HRESOURCE hSrc,
                                         const D3D12DDI_TILED_RESOURCE_COORDINATE *pSrcCoord, const D3D12DDI_TILE_REGION_SIZE *pSize,
                                         D3D12DDI_TILE_MAPPING_FLAGS Flags) {
  CommandQueue *q = (CommandQueue *)hQueue.pDrvPrivate;
  Resource *dst = (Resource *)hDst.pDrvPrivate;
  Resource *src = (Resource *)hSrc.pDrvPrivate;
  if (!q || !q->vkQueue || !dst || !dst->vkRes || !src || !src->vkRes || !pDstCoord || !pSrcCoord || !pSize) return;
  TileCoord dc = {pDstCoord->X, pDstCoord->Y, pDstCoord->Z, pDstCoord->Subresource};
  TileCoord sc = {pSrcCoord->X, pSrcCoord->Y, pSrcCoord->Z, pSrcCoord->Subresource};
  TileRegionSize rs = {pSize->NumTiles, pSize->UseBox ? 1u : 0u, pSize->Width, pSize->Height, pSize->Depth};
  EnterCriticalSection(&q->submitLock);
  BackendQueueCopyTileMappings(q->vkQueue, dst->vkRes, &dc, src->vkRes, &sc, &rs, (uint32_t)Flags);
  q->hasUnbridgedVkWork = true;
  LeaveCriticalSection(&q->submitLock);
}
static VOID APIENTRY D12SignalFence(D3D12DDI_HCOMMANDQUEUE hQueue, D3D12DDIARG_FENCE_OPERATION *pOp) {
  CommandQueue *q = (CommandQueue *)hQueue.pDrvPrivate;
  if (!q || !q->dev || !pOp) return;
  pOp->PhysicalAdapterMask = 1U;
  Fence *f = (Fence *)pOp->Fence.pDrvPrivate;
  if (!f) return;
  EnterCriticalSection(&q->submitLock);
  if (q->vkQueue && f->vkFence) {
    if (q->hasFenceBridge) {
      if (q->hasUnbridgedVkWork) {
        UINT64 val = q->submitted + 1ULL;
        BackendQueueSignalAsync(q->vkQueue, q->execFence, val);
        QueueRetireAfter(q, val);
        q->hasUnbridgedVkWork = false;
        AcquireSRWLockExclusive(&q->lock);
        q->submitted = val;
        ReleaseSRWLockExclusive(&q->lock);
        SetEvent(q->wakeEvent);
      }
      BackendQueueSignalAsync(q->vkQueue, f->vkFence, pOp->Value);
    } else {
      int hasRb = (InterlockedCompareExchange(&q->dev->readbackHeapCount, 0, 0) > 0) ? 1 : 0;
      BackendQueueSignal(q->vkQueue, f->vkFence, pOp->Value, hasRb);
    }
  }
  if (f->valPtr) *f->valPtr = pOp->Value;
  f->fallbackVal = pOp->Value;
  LeaveCriticalSection(&q->submitLock);
}
static VOID APIENTRY D12WaitForFence(D3D12DDI_HCOMMANDQUEUE hQueue, D3D12DDIARG_FENCE_OPERATION *pOp) {
  CommandQueue *q = (CommandQueue *)hQueue.pDrvPrivate;
  if (!pOp) return;
  pOp->PhysicalAdapterMask = 1U;
  if (!q || !q->vkQueue) return;
  Fence *f = (Fence *)pOp->Fence.pDrvPrivate;
  if (f && f->vkFence) {
    EnterCriticalSection(&q->submitLock);
    BackendQueueWait(q->vkQueue, f->vkFence, pOp->Value);
    LeaveCriticalSection(&q->submitLock);
  }
}
static VOID APIENTRY D12CloseCommandList(D3D12DDI_HCOMMANDLIST hCl) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl) return;
  if (!cl->vkCl) {
    SetCmdListError(cl, E_INVALIDARG);
    return;
  }
  if (BackendCmdListClose(cl->vkCl) != 0) SetCmdListError(cl, E_FAIL);
  cl->closed = true;
}
static VOID APIENTRY D12ResetCmdList_0040(D3D12DDI_HCOMMANDLIST hCl, const D3D12DDIARG_RESETCOMMANDLIST_0040 *pArgs) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl) return;
  cl->synchronousPresent = false;
  if (!cl->dev || !cl->vkCl) {
    SetCmdListError(cl, E_INVALIDARG);
    return;
  }
  BackendAllocator *alloc = NULL;
  if (pArgs && pArgs->hDrvCommandRecorder.pDrvPrivate) {
    CommandRecorder *rec = (CommandRecorder *)pArgs->hDrvCommandRecorder.pDrvPrivate;
    if (rec && rec->pool) {
      uint32_t idx = (cl->clType < 4u) ? cl->clType : 0u;
      if (!rec->pool->allocs[idx] && cl->dev->vk) rec->pool->allocs[idx] = BackendAllocatorCreate(cl->dev->vk, idx);
      alloc = rec->pool->allocs[idx];
    }
  }
  if (!alloc) {
    if (!cl->fallbackAlloc && cl->dev->vk) cl->fallbackAlloc = BackendAllocatorCreate(cl->dev->vk, cl->clType);
    alloc = cl->fallbackAlloc;
  }
  if (!alloc) {
    SetCmdListError(cl, E_INVALIDARG);
    return;
  }
  if (BackendCmdListReset(cl->vkCl, alloc, NULL) != 0) {
    SetCmdListError(cl, E_FAIL);
    return;
  }
  cl->closed = false;
  cl->barrierCount = 0;
}
static VOID APIENTRY D12DrawInstanced(D3D12DDI_HCOMMANDLIST hCl, UINT VertexCountPerInstance, UINT InstanceCount, UINT StartVertexLocation,
                                      UINT StartInstanceLocation) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl) return;
  BackendCmdDraw(cl->vkCl, VertexCountPerInstance, InstanceCount, StartVertexLocation, StartInstanceLocation);
}
static VOID APIENTRY D12DrawIndexedInstanced(D3D12DDI_HCOMMANDLIST hCl, UINT IndexCountPerInstance, UINT InstanceCount, UINT StartIndexLocation,
                                             INT BaseVertexLocation, UINT StartInstanceLocation) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl) return;
  BackendCmdDrawIndexed(cl->vkCl, IndexCountPerInstance, InstanceCount, StartIndexLocation, BaseVertexLocation, StartInstanceLocation);
}
static VOID APIENTRY D12Dispatch(D3D12DDI_HCOMMANDLIST hCl, UINT gx, UINT gy, UINT gz) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl) return;
  BackendCmdDispatch(cl->vkCl, gx, gy, gz);
}
static VOID APIENTRY D12ClearUavUint(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_GPU_DESCRIPTOR_HANDLE GpuH, D3D12DDI_CPU_DESCRIPTOR_HANDLE CpuH,
                                     D3D12DDI_HRESOURCE hRes, const UINT Vals[4], UINT NumRects, const D3D12DDI_RECT *pRects) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *res = (Resource *)hRes.pDrvPrivate;
  if (cl && cl->vkCl && res && res->vkRes && Vals) {
    BackendCmdClearUavUint(cl->vkCl, GpuH.ptr, (uint64_t)(uintptr_t)CpuH.ptr, res->vkRes, Vals, NumRects, (const Rect *)pRects);
  }
}
static VOID APIENTRY D12ClearUavFloat(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_GPU_DESCRIPTOR_HANDLE GpuH, D3D12DDI_CPU_DESCRIPTOR_HANDLE CpuH,
                                      D3D12DDI_HRESOURCE hRes, const FLOAT Vals[4], UINT NumRects, const D3D12DDI_RECT *pRects) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *res = (Resource *)hRes.pDrvPrivate;
  if (cl && cl->vkCl && res && res->vkRes && Vals) {
    BackendCmdClearUavFloat(cl->vkCl, GpuH.ptr, (uint64_t)(uintptr_t)CpuH.ptr, res->vkRes, Vals, NumRects, (const Rect *)pRects);
  }
}
static VOID APIENTRY D12ClearRenderTargetView(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_CPU_DESCRIPTOR_HANDLE Rtv, const FLOAT Color[4], UINT NumRects,
                                              const D3D12DDI_RECT *pRects) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl && Rtv.ptr && Color) {
    BackendCmdClearRtv(cl->vkCl, (uint64_t)(uintptr_t)Rtv.ptr, Color, NumRects, (const Rect *)pRects);
  }
}
static VOID APIENTRY D12ClearDepthStencilView(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_CPU_DESCRIPTOR_HANDLE Dsv, UINT ClearFlags, FLOAT Depth,
                                              UINT8 Stencil, UINT NumRects, const D3D12DDI_RECT *pRects) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl && Dsv.ptr) {
    BackendCmdClearDsv(cl->vkCl, (uint64_t)(uintptr_t)Dsv.ptr, ClearFlags, Depth, Stencil, NumRects, (const Rect *)pRects);
  }
}
static VOID APIENTRY D12DiscardResource(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HRESOURCE hRes, const D3D12DDIARG_DISCARD_RESOURCE_0003 *pReg) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *res = (Resource *)hRes.pDrvPrivate;
  if (!cl || !cl->vkCl || !res || !res->vkRes) return;
  if (pReg) {
    BackendCmdDiscardResource(cl->vkCl, res->vkRes, pReg->NumRects, (const Rect *)pReg->pRects, pReg->FirstSubresource, pReg->NumSubresources, 1);
  } else {
    BackendCmdDiscardResource(cl->vkCl, res->vkRes, 0, NULL, 0, 0, 0);
  }
}
static void DxgiFormatBlockDim(DXGI_FORMAT fmt, UINT *outBw, UINT *outBh) {
  switch (fmt) {
  case DXGI_FORMAT_BC1_TYPELESS:
  case DXGI_FORMAT_BC1_UNORM:
  case DXGI_FORMAT_BC1_UNORM_SRGB:
  case DXGI_FORMAT_BC2_TYPELESS:
  case DXGI_FORMAT_BC2_UNORM:
  case DXGI_FORMAT_BC2_UNORM_SRGB:
  case DXGI_FORMAT_BC3_TYPELESS:
  case DXGI_FORMAT_BC3_UNORM:
  case DXGI_FORMAT_BC3_UNORM_SRGB:
  case DXGI_FORMAT_BC4_TYPELESS:
  case DXGI_FORMAT_BC4_UNORM:
  case DXGI_FORMAT_BC4_SNORM:
  case DXGI_FORMAT_BC5_TYPELESS:
  case DXGI_FORMAT_BC5_UNORM:
  case DXGI_FORMAT_BC5_SNORM:
  case DXGI_FORMAT_BC6H_TYPELESS:
  case DXGI_FORMAT_BC6H_UF16:
  case DXGI_FORMAT_BC6H_SF16:
  case DXGI_FORMAT_BC7_TYPELESS:
  case DXGI_FORMAT_BC7_UNORM:
  case DXGI_FORMAT_BC7_UNORM_SRGB:
    *outBw = 4u;
    *outBh = 4u;
    return;
  case DXGI_FORMAT_R8G8_B8G8_UNORM:
  case DXGI_FORMAT_G8R8_G8B8_UNORM:
  case DXGI_FORMAT_YUY2:
    *outBw = 2u;
    *outBh = 1u;
    return;
  default:
    *outBw = 1u;
    *outBh = 1u;
    return;
  }
}
static bool FillCopyLocation(TexCopyLoc *out, const D3D12DDIARG_BUFFER_PLACEMENT *pPl, D3D12DDIARG_PLACED_RESOURCE loc) {
  memset(out, 0, sizeof(*out));
  if (!pPl) return false;
  Resource *r = (Resource *)pPl->BaseAddress.UMD.hResource.pDrvPrivate;
  out->res = r ? r->vkRes : NULL;
  if (loc.Layout == D3D12DDI_RL_SELECT_SUBRESOURCE) {
    out->isSubresourceIndex = 1u;
    out->subresourceIndex = (uint32_t)pPl->BaseAddress.UMD.Offset;
    return true;
  } else if (loc.Layout == D3D12DDI_RL_PLACED_VIRTUAL_SUBRESOURCE_PITCHED && loc.pLayout) {
    const D3D12DDIARG_VIRTUAL_SUBRESOURCE_PITCHED_LAYOUT *v = (const D3D12DDIARG_VIRTUAL_SUBRESOURCE_PITCHED_LAYOUT *)loc.pLayout;
    UINT bw = 1u, bh = 1u;
    DxgiFormatBlockDim(v->Format, &bw, &bh);
    out->isSubresourceIndex = 0u;
    out->placedOffset = pPl->BaseAddress.UMD.Offset;
    out->format = (uint32_t)v->Format;
    out->width = v->PhysicalWidth * bw;
    out->height = v->PhysicalHeight * bh;
    out->depth = v->PhysicalDepth ? v->PhysicalDepth : 1u;
    out->rowPitch = v->Pitch;
    return true;
  } else if (loc.Layout == D3D12DDI_RL_PLACED_PHYSICAL_SUBRESOURCE_PITCHED && loc.pLayout) {
    const D3D12DDIARG_PHYSICAL_SUBRESOURCE_PITCHED_LAYOUT *p = (const D3D12DDIARG_PHYSICAL_SUBRESOURCE_PITCHED_LAYOUT *)loc.pLayout;
    UINT bw = 1u, bh = 1u;
    DxgiFormatBlockDim(p->Format, &bw, &bh);
    out->isSubresourceIndex = 0u;
    out->placedOffset = pPl->BaseAddress.UMD.Offset;
    out->format = (uint32_t)p->Format;
    out->width = p->PhysicalWidth * bw;
    out->height = p->PhysicalHeight * bh;
    out->depth = p->PhysicalDepth ? p->PhysicalDepth : 1u;
    out->rowPitch = p->Pitch;
    return true;
  }
  return false;
}
static VOID APIENTRY D12CopyTextureRegion(D3D12DDI_HCOMMANDLIST hCl, const D3D12DDIARG_BUFFER_PLACEMENT *pDst, D3D12DDIARG_PLACED_RESOURCE DstLoc,
                                          UINT DstX, UINT DstY, UINT DstZ, const D3D12DDIARG_BUFFER_PLACEMENT *pSrc,
                                          D3D12DDIARG_PLACED_RESOURCE SrcLoc, const D3D12DDI_BOX *pBox) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl || !pDst || !pSrc) return;
  TexCopyLoc dl, sl;
  if (!FillCopyLocation(&dl, pDst, DstLoc) || !FillCopyLocation(&sl, pSrc, SrcLoc)) {
    SetCmdListError(cl, E_INVALIDARG);
    return;
  }
  if (!dl.res || !sl.res) {
    SetCmdListError(cl, E_INVALIDARG);
    return;
  }
  NoteGpuTextureWrite((Resource *)pDst->BaseAddress.UMD.hResource.pDrvPrivate);
  Box box;
  if (pBox) {
    box.left = pBox->Left;
    box.top = pBox->Top;
    box.front = pBox->Front;
    box.right = pBox->Right;
    box.bottom = pBox->Bottom;
    box.back = pBox->Back;
  }
  BackendCmdCopyTextureRegion(cl->vkCl, &dl, DstX, DstY, DstZ, &sl, pBox ? &box : NULL);
}
static VOID APIENTRY D12ResourceCopy(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HRESOURCE hDst, D3D12DDI_HRESOURCE hSrc) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *dst = (Resource *)hDst.pDrvPrivate;
  Resource *src = (Resource *)hSrc.pDrvPrivate;
  if (cl && cl->vkCl && dst && dst->vkRes && src && src->vkRes) {
    NoteGpuTextureWrite(dst);
    BackendCmdCopyResource(cl->vkCl, dst->vkRes, src->vkRes);
  }
}
static VOID APIENTRY D12CopyTiles(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HRESOURCE hTiledRes, const D3D12DDI_TILED_RESOURCE_COORDINATE *pCoord,
                                  const D3D12DDI_TILE_REGION_SIZE *pSize, D3D12DDI_HRESOURCE hBufRes, UINT64 BufOffset,
                                  D3D12DDI_TILE_COPY_FLAGS Flags) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *tRes = (Resource *)hTiledRes.pDrvPrivate;
  Resource *bRes = (Resource *)hBufRes.pDrvPrivate;
  if (cl && cl->vkCl && tRes && tRes->vkRes && bRes && bRes->vkRes && pCoord && pSize) {
    TileCoord c = {pCoord->X, pCoord->Y, pCoord->Z, pCoord->Subresource};
    TileRegionSize s = {pSize->NumTiles, pSize->UseBox ? 1u : 0u, pSize->Width, pSize->Height, pSize->Depth};
    BackendCmdCopyTiles(cl->vkCl, tRes->vkRes, &c, &s, bRes->vkRes, BufOffset, (uint32_t)Flags);
  }
}
static VOID APIENTRY D12CopyBufferRegion(D3D12DDI_HCOMMANDLIST hCl, D3D12DDIARG_BUFFER_PLACEMENT Dst, D3D12DDIARG_BUFFER_PLACEMENT Src,
                                         UINT64 NumBytes) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *dst = (Resource *)Dst.BaseAddress.UMD.hResource.pDrvPrivate;
  Resource *src = (Resource *)Src.BaseAddress.UMD.hResource.pDrvPrivate;
  if (cl && cl->vkCl && dst && dst->vkRes && src && src->vkRes) {
    BackendCmdCopyBufferRegion(cl->vkCl, dst->vkRes, Dst.BaseAddress.UMD.Offset, src->vkRes, Src.BaseAddress.UMD.Offset, NumBytes);
  }
}
static VOID APIENTRY D12ResolveSubresource(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HRESOURCE hDst, UINT DstSub, D3D12DDI_HRESOURCE hSrc, UINT SrcSub,
                                           DXGI_FORMAT fmt) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *dst = (Resource *)hDst.pDrvPrivate;
  Resource *src = (Resource *)hSrc.pDrvPrivate;
  if (cl && cl->vkCl && dst && dst->vkRes && src && src->vkRes) {
    NoteGpuTextureWrite(dst);
    BackendCmdResolveSubresource(cl->vkCl, dst->vkRes, DstSub, src->vkRes, SrcSub, TextureStorageFormat(fmt));
  }
}
static VOID APIENTRY D12ResolveSubresourceRegion_0027(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HRESOURCE hDst, UINT DstSub, UINT DstX, UINT DstY,
                                                      D3D12DDI_HRESOURCE hSrc, UINT SrcSub, D3D12DDI_RECT *pSrcRect, DXGI_FORMAT fmt,
                                                      D3D12DDI_RESOLVE_MODE mode) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *dst = (Resource *)hDst.pDrvPrivate;
  Resource *src = (Resource *)hSrc.pDrvPrivate;
  if (cl && cl->vkCl && dst && dst->vkRes && src && src->vkRes) {
    NoteGpuTextureWrite(dst);
    BackendCmdResolveSubresourceRegion(cl->vkCl, dst->vkRes, DstSub, DstX, DstY, src->vkRes, SrcSub, (const Rect *)pSrcRect, TextureStorageFormat(fmt),
                                       (uint32_t)mode);
  }
}
static VOID APIENTRY D12ExecuteBundle(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HCOMMANDLIST hBundle) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  CommandList *bd = (CommandList *)hBundle.pDrvPrivate;
  if (cl && cl->vkCl && bd && bd->vkCl) {
    BackendCmdExecuteBundle(cl->vkCl, bd->vkCl);
  }
}
static VOID APIENTRY D12ExecuteIndirect(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HCOMMANDSIGNATURE hSig, UINT MaxCommandCount,
                                        D3D12DDIARG_BUFFER_PLACEMENT ArgBuf, D3D12DDIARG_BUFFER_PLACEMENT CountBuf) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  CmdSigObj *sig = (CmdSigObj *)hSig.pDrvPrivate;
  Resource *argRes = (Resource *)ArgBuf.BaseAddress.UMD.hResource.pDrvPrivate;
  Resource *cntRes = (Resource *)CountBuf.BaseAddress.UMD.hResource.pDrvPrivate;
  if (cl && cl->vkCl && sig && sig->vk && argRes && argRes->vkRes) {
    BackendCmdExecuteIndirect(cl->vkCl, sig->vk, MaxCommandCount, argRes->vkRes, ArgBuf.BaseAddress.UMD.Offset, cntRes ? cntRes->vkRes : NULL,
                              CountBuf.BaseAddress.UMD.Offset);
  }
}
static VOID APIENTRY D12ResourceBarrier_0022(D3D12DDI_HCOMMANDLIST hCl, UINT Count, const D3D12DDIARG_RESOURCE_BARRIER_0022 *pBarriers) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl || Count == 0 || !pBarriers) return;
  Barrier stackArr[16];
  Barrier *arr = (Count <= 16U) ? stackArr : (Barrier *)calloc(Count, sizeof(*arr));
  if (!arr) {
    SetCmdListError(cl, E_OUTOFMEMORY);
    return;
  }
  UINT n = 0;
  for (UINT i = 0; i < Count; i++) {
    Barrier &b = arr[n];
    memset(&b, 0, sizeof(b));
    b.flags = (uint32_t)(pBarriers[i].Flags & (D3D12DDI_RESOURCE_BARRIER_FLAG_BEGIN_ONLY | D3D12DDI_RESOURCE_BARRIER_FLAG_END_ONLY));
    if (pBarriers[i].Type == D3D12DDI_RESOURCE_BARRIER_TYPE_TRANSITION) {
      Resource *r = (Resource *)pBarriers[i].Transition.hResource.pDrvPrivate;
      if (r) {
        r->state = pBarriers[i].Transition.StateAfter;
        b.type = 0u;
        b.res = r->vkRes;
        b.subresource = pBarriers[i].Transition.Subresource;
        b.stateBefore = (uint32_t)pBarriers[i].Transition.StateBefore;
        b.stateAfter = (uint32_t)pBarriers[i].Transition.StateAfter;
        n++;
      }
    } else if (pBarriers[i].Type == D3D12DDI_RESOURCE_BARRIER_TYPE_UAV) {
      Resource *r = (Resource *)pBarriers[i].UAV.hResource.pDrvPrivate;
      b.type = 2u;
      b.res = r ? r->vkRes : NULL;
      n++;
    } else if (pBarriers[i].Type == D3D12DDI_RESOURCE_BARRIER_TYPE_0022_RANGED) {
      if (!(pBarriers[i].Flags & D3D12DDI_RESOURCE_BARRIER_FLAG_0022_ALIASING)) continue;
      Resource *r = (Resource *)pBarriers[i].Ranged.hResource.pDrvPrivate;
      b.type = 1u;
      b.flags = 0u;
      b.beforeRes = NULL;
      b.res = r ? r->vkRes : NULL;
      n++;
    } else if (pBarriers[i].Type == D3D12DDI_RESOURCE_BARRIER_TYPE_ALIASING) {
      b.type = 1u;
      b.flags = 0u;
      b.beforeRes = NULL;
      b.res = NULL;
      n++;
    }
  }
  if (n > 0) BackendCmdResourceBarrier(cl->vkCl, n, arr);
  if (arr != stackArr) free(arr);
  cl->barrierCount += Count;
}
static D3DKMT_HANDLE ResourceAllocation(Resource *r) {
  if (!r) return 0;
  if (r->kmtAlloc) return r->kmtAlloc;
  return r->heap ? r->heap->hWddmAlloc : 0;
}
static HRESULT Blt(BackendCmdList *cl, const D3D12DDIARG_BLT &p) {
  auto *src = (Resource *)p.hSrcResource.pDrvPrivate;
  auto *dst = (Resource *)p.hDstResource.pDrvPrivate;
  if (!src || !dst || !src->vkRes || !dst->vkRes || src == dst || src->dev != dst->dev ||
      p.SrcLeft >= p.SrcRight || p.SrcTop >= p.SrcBottom || p.DstLeft >= p.DstRight || p.DstTop >= p.DstBottom) return E_INVALIDARG;
  if (p.Rotate > DXGI_DDI_MODE_ROTATION_ROTATE270 || src->type != D3D12DDI_RT_TEXTURE2D ||
      dst->type != D3D12DDI_RT_TEXTURE2D || dst->sampleCount != 1) return DXGI_ERROR_UNSUPPORTED;
  auto fits = [](Resource *r, UINT sub, UINT x, UINT y) {
    if (sub >= UINT(r->mipLevels)*r->depthOrArray) return false;
    UINT mip = sub % r->mipLevels;
    return (x == 1 || x <= (r->width >> mip)) && (y == 1 || y <= (r->height >> mip));
  };
  if (!fits(src,p.SrcSubresource,p.SrcRight,p.SrcBottom) || !fits(dst,p.DstSubresource,p.DstRight,p.DstBottom)) return E_INVALIDARG;
  if (p.Rotate > DXGI_DDI_MODE_ROTATION_IDENTITY || src->format != dst->format ||
      p.SrcRight-p.SrcLeft != p.DstRight-p.DstLeft || p.SrcBottom-p.SrcTop != p.DstBottom-p.DstTop) {
    if (src->sampleCount != 1 || !IsLinearExternalFormat(src->format) || !IsLinearExternalFormat(dst->format))
      return DXGI_ERROR_UNSUPPORTED;
    Rect dr{(int)p.DstLeft,(int)p.DstTop,(int)p.DstRight,(int)p.DstBottom};
    Rect sr{(int)p.SrcLeft,(int)p.SrcTop,(int)p.SrcRight,(int)p.SrcBottom};
    HRESULT hr=BackendBlt(cl,dst->vkRes,p.DstSubresource,&dr,src->vkRes,p.SrcSubresource,&sr,p.Rotate ? p.Rotate : 1);
    if (FAILED(hr)) return hr;
  } else if (src->sampleCount > 1) {
    if (p.SrcLeft || p.SrcTop || p.DstLeft || p.DstTop ||
        p.SrcRight != src->width || p.SrcBottom != src->height || dst->width != src->width || dst->height != src->height)
      return DXGI_ERROR_UNSUPPORTED;
    BackendCmdResolveSubresource(cl,dst->vkRes,p.DstSubresource,src->vkRes,p.SrcSubresource,TextureStorageFormat(dst->format));
  } else {
    TexCopyLoc d{dst->vkRes,1,p.DstSubresource}, s{src->vkRes,1,p.SrcSubresource};
    Box box{p.SrcLeft,p.SrcTop,0,p.SrcRight,p.SrcBottom,1};
    BackendCmdCopyTextureRegion(cl,&d,p.DstLeft,p.DstTop,0,&s,&box);
  }
  NoteGpuTextureWrite(dst);
  return S_OK;
}
static VOID APIENTRY D12ClBlt(D3D12DDI_HCOMMANDLIST h, const D3D12DDIARG_BLT *p) {
  auto *cl = (CommandList *)h.pDrvPrivate;
  HRESULT hr = cl && cl->vkCl && p ? Blt(cl->vkCl,*p) : E_INVALIDARG;
  if (FAILED(hr)) SetCmdListError(cl,hr);
}
static VOID APIENTRY D12ClPresent_0028(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HCOMMANDQUEUE hQueue, const D3D12DDIARG_PRESENT_0001 *pPres,
                                       D3D12DDI_PRESENT_0028 *pOut) {
  if (!pOut) return;
  memset(pOut, 0, sizeof(*pOut));
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  CommandQueue *q = (CommandQueue *)hQueue.pDrvPrivate;
  Device *dev = cl ? cl->dev : (q ? q->dev : NULL);
  if (!pPres || pPres->SurfacesToPresent != 1 || !pPres->phSurfacesToPresent) {
    if (cl) SetCmdListError(cl, E_INVALIDARG);
    else SetDeviceError(dev, E_INVALIDARG);
    return;
  }
  if (pPres->hDstResource.pDrvPrivate) {
    Resource *dst = (Resource *)pPres->hDstResource.pDrvPrivate;
    if (dst) {
      pOut->hDstAllocation = ResourceAllocation(dst);
    }
  }
  Resource *src = (Resource *)pPres->phSurfacesToPresent[0].hSurface.pDrvPrivate;
  D3DKMT_HANDLE srcAlloc = ResourceAllocation(src);
  bool usedShadow = false;
  if (src && (!srcAlloc)) {
    if (pPres->phSurfacesToPresent[0].SubResourceIndex != 0 || pPres->hDstResource.pDrvPrivate != NULL || src->type != D3D12DDI_RT_TEXTURE2D ||
        src->sampleCount != 1U || src->depthOrArray != 1U || src->mipLevels != 1U || !IsLinearExternalFormat(src->format) || !cl || !cl->vkCl ||
        !dev || !dev->vk || !src->vkRes) {
      SetDeviceError(dev, E_NOTIMPL);
      return;
    }
    if (!src->presentShadow) {
      Resource *shadow = (Resource *)calloc(1, sizeof(*shadow));
      if (!shadow) {
        SetDeviceError(dev, E_OUTOFMEMORY);
        return;
      }
      shadow->dev = dev;
      shadow->hRTResource = src->hRTResource;
      shadow->type = D3D12DDI_RT_TEXTURE2D;
      shadow->width = src->width;
      shadow->height = src->height;
      shadow->depthOrArray = 1U;
      shadow->mipLevels = 1U;
      shadow->sampleCount = 1U;
      shadow->format = src->format;
      ResourceDesc srd;
      memset(&srd, 0, sizeof(srd));
      srd.dimension = 3u;
      srd.width = src->width;
      srd.height = src->height;
      srd.depthOrArray = 1u;
      srd.mipLevels = 1u;
      srd.format = (uint32_t)src->format;
      srd.sampleCount = 1u;
      srd.d3d12Flags = 0x01u;
      srd.initialState = D12_STATE_COMMON;
      HRESULT hrSh = CreateLinearExternalRes(dev, shadow, src->hRTResource.handle, &srd, true);
      if (FAILED(hrSh)) {
        free(shadow);
        SetDeviceError(dev, hrSh);
        return;
      }
      src->presentShadow = shadow;
    }
    Resource *shadow = src->presentShadow;
    DeviceLock lock(dev);
    if (shadow->trimmed) {
      HRESULT hr = MakeResident(dev,shadow->kmtAlloc);
      if (FAILED(hr)) { SetDeviceError(dev,hr); return; }
      shadow->trimmed = false;
    }
    shadow->recentlyUsed = true;
    Barrier bar[2];
    memset(bar, 0, sizeof(bar));
    bar[0].type = 0u;
    bar[0].res = src->vkRes;
    bar[0].subresource = D12_ALL_SUBRESOURCES;
    bar[0].stateBefore = D12_STATE_PRESENT;
    bar[0].stateAfter = D12_STATE_COPY_SOURCE;
    bar[1].type = 0u;
    bar[1].res = shadow->vkRes;
    bar[1].subresource = D12_ALL_SUBRESOURCES;
    bar[1].stateBefore = D12_STATE_COMMON;
    bar[1].stateAfter = D12_STATE_COPY_DEST;
    BackendCmdResourceBarrier(cl->vkCl, 2, bar);
    BackendCmdCopyResource(cl->vkCl, shadow->vkRes, src->vkRes);
    bar[0].stateBefore = D12_STATE_COPY_SOURCE;
    bar[0].stateAfter = D12_STATE_PRESENT;
    bar[1].stateBefore = D12_STATE_COPY_DEST;
    bar[1].stateAfter = D12_STATE_COMMON;
    BackendCmdResourceBarrier(cl->vkCl, 2, bar);
    cl->synchronousPresent = true;
    pOut->AddedGpuWork = TRUE;
    src = shadow;
    srcAlloc = shadow->kmtAlloc;
    usedShadow = true;
  }
  HANDLE ctx = q ? q->hWddmCtx : NULL;
  if (!src || !srcAlloc || !ctx) {
    SetDeviceError(dev, E_INVALIDARG);
    return;
  }
  bool hasExplicitDst = (pPres->hDstResource.pDrvPrivate != NULL);
  bool needSyncWait = !usedShadow && hasExplicitDst;
  if (needSyncWait) {
    if (q && q->hasFenceBridge) QueueWaitRetired(q, 5000U);
    else if (dev && dev->vk) BackendDeviceWaitIdle(dev->vk);
  } else if (q && !q->hasFenceBridge && dev && dev->vk) {
    BackendDeviceWaitIdle(dev->vk);
  }
  pOut->hContext = ctx;
  pOut->hSrcAllocation = srcAlloc;
  pOut->BroadcastSrcAllocation[0] = srcAlloc;
  pOut->BackBufferMultiplicity = 1;
}
static VOID APIENTRY D12ClPresent_0051(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HCOMMANDQUEUE hQueue, const D3D12DDIARG_PRESENT_0001 *pPres,
                                       D3D12DDI_PRESENT_0051 *pOut, D3D12DDI_PRESENT_CONTEXTS_0051 *pContexts,
                                       D3D12DDI_PRESENT_HWQUEUES_0051 *pHwQueues) {
  D3D12DDI_PRESENT_0028 oldOut;
  memset(&oldOut, 0, sizeof(oldOut));
  D12ClPresent_0028(hCl, hQueue, pPres, &oldOut);
  if (pOut) {
    memset(pOut, 0, sizeof(*pOut));
    pOut->BroadcastSrcAllocation[0] = oldOut.hSrcAllocation;
    pOut->BroadcastDstAllocation[0] = oldOut.hDstAllocation;
    UINT maxBc = (UINT)(sizeof(oldOut.BroadcastSrcAllocation) / sizeof(oldOut.BroadcastSrcAllocation[0]));
    UINT nBc = (oldOut.BroadcastContextCount < maxBc) ? oldOut.BroadcastContextCount : maxBc;
    for (UINT i = 0; i < nBc; i++) {
      pOut->BroadcastSrcAllocation[i + 1] = oldOut.BroadcastSrcAllocation[i];
      pOut->BroadcastDstAllocation[i + 1] = oldOut.BroadcastDstAllocation[i];
    }
    pOut->AddedGpuWork = oldOut.AddedGpuWork;
    pOut->BackBufferMultiplicity = oldOut.BackBufferMultiplicity;
    pOut->SyncIntervalOverrideValid = oldOut.SyncIntervalOverrideValid;
    pOut->SyncIntervalOverride = oldOut.SyncIntervalOverride;
  }
  if (pContexts) {
    memset(pContexts, 0, sizeof(*pContexts));
    pContexts->hContext = oldOut.hContext;
    pContexts->BroadcastContextCount = oldOut.BroadcastContextCount;
    memcpy(pContexts->BroadcastContext, oldOut.BroadcastContext, sizeof(oldOut.BroadcastContext));
  }
  if (pHwQueues) memset(pHwQueues, 0, sizeof(*pHwQueues));
}
static VOID APIENTRY D12BeginQuery(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HQUERYHEAP hQh, D3D12DDI_QUERY_TYPE Type, UINT Index) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  QueryHeapObj *qh = (QueryHeapObj *)hQh.pDrvPrivate;
  if (cl && cl->vkCl && qh && qh->vk) BackendCmdBeginQuery(cl->vkCl, qh->vk, (uint32_t)Type, Index);
}
static VOID APIENTRY D12EndQuery(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HQUERYHEAP hQh, D3D12DDI_QUERY_TYPE Type, UINT Index) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  QueryHeapObj *qh = (QueryHeapObj *)hQh.pDrvPrivate;
  if (cl && cl->vkCl && qh && qh->vk) BackendCmdEndQuery(cl->vkCl, qh->vk, (uint32_t)Type, Index);
}
static VOID APIENTRY D12ResolveQueryData(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HQUERYHEAP hQh, D3D12DDI_QUERY_TYPE Type, UINT StartIdx, UINT Count,
                                         D3D12DDI_HRESOURCE hDst, UINT64 DstOff) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  QueryHeapObj *qh = (QueryHeapObj *)hQh.pDrvPrivate;
  Resource *dst = (Resource *)hDst.pDrvPrivate;
  if (cl && cl->vkCl && qh && qh->vk && dst && dst->vkRes)
    BackendCmdResolveQueryData(cl->vkCl, qh->vk, (uint32_t)Type, StartIdx, Count, dst->vkRes, DstOff);
}
static VOID APIENTRY D12SetPredication(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HRESOURCE hBuf, UINT64 AlignedOffset, D3D12DDI_PREDICATION_OP Op) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  Resource *res = (Resource *)hBuf.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetPredication(cl->vkCl, res ? res->vkRes : NULL, AlignedOffset, (uint32_t)Op);
}
static VOID APIENTRY D12IaSetTopology(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_PRIMITIVE_TOPOLOGY t) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetTopology(cl->vkCl, (uint32_t)t);
}
static VOID APIENTRY D12RsSetViewports(D3D12DDI_HCOMMANDLIST hCl, UINT n, const D3D12DDI_VIEWPORT *v) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl && (n == 0u || v)) BackendCmdSetViewports(cl->vkCl, n, (const Viewport *)v);
}
static VOID APIENTRY D12RsSetScissorRects(D3D12DDI_HCOMMANDLIST hCl, UINT n, const D3D12DDI_RECT *r) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl && (n == 0u || r)) BackendCmdSetScissors(cl->vkCl, n, (const Rect *)r);
}
static VOID APIENTRY D12OmSetBlendFactor(D3D12DDI_HCOMMANDLIST hCl, const FLOAT f[4]) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl && f) BackendCmdSetBlendFactor(cl->vkCl, f);
}
static VOID APIENTRY D12OmSetStencilRef(D3D12DDI_HCOMMANDLIST hCl, UINT ref) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetStencilRef(cl->vkCl, ref);
}
static VOID APIENTRY D12OmSetFrontAndBackStencilRef(D3D12DDI_HCOMMANDLIST hCl, UINT FrontRef, UINT BackRef) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl) return;
  if (!cl->vkCl) {
    SetCmdListError(cl, E_INVALIDARG);
    return;
  }
  BackendCmdSetFrontAndBackStencilRef(cl->vkCl, FrontRef, BackRef);
}
static VOID APIENTRY D12SetPipelineState(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HPIPELINESTATE hPso) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  PsoObj *pso = (PsoObj *)hPso.pDrvPrivate;
  if (cl && cl->vkCl && pso && pso->vk) BackendCmdSetPso(cl->vkCl, pso->vk);
}
static VOID APIENTRY D12SetDescriptorHeaps(D3D12DDI_HCOMMANDLIST hCl, UINT NumHeaps, D3D12DDI_HDESCRIPTORHEAP *pHeaps) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl) return;
  BackendDescHeap *arr[2] = {NULL, NULL};
  UINT n = 0;
  for (UINT i = 0; pHeaps && i < NumHeaps && n < 2U; i++) {
    DescriptorHeap *dh = (DescriptorHeap *)pHeaps[i].pDrvPrivate;
    if (dh && dh->vkHeap) arr[n++] = dh->vkHeap;
  }
  BackendCmdSetDescriptorHeaps(cl->vkCl, n, arr);
}
static VOID APIENTRY D12SetGfxRootSig(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HROOTSIGNATURE hRs) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  RootSigObj *rs = (RootSigObj *)hRs.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootSig(cl->vkCl, 0, rs ? rs->vk : NULL);
}
static VOID APIENTRY D12SetCmpRootSig(D3D12DDI_HCOMMANDLIST hCl, D3D12DDI_HROOTSIGNATURE hRs) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  RootSigObj *rs = (RootSigObj *)hRs.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootSig(cl->vkCl, 1, rs ? rs->vk : NULL);
}
static VOID APIENTRY D12SetGfxRootDescTable(D3D12DDI_HCOMMANDLIST hCl, UINT idx, D3D12DDI_GPU_DESCRIPTOR_HANDLE h) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootDescTable(cl->vkCl, 0, idx, h.ptr);
}
static VOID APIENTRY D12SetCmpRootDescTable(D3D12DDI_HCOMMANDLIST hCl, UINT idx, D3D12DDI_GPU_DESCRIPTOR_HANDLE h) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootDescTable(cl->vkCl, 1, idx, h.ptr);
}
static VOID APIENTRY D12SetGfxRoot32BitConst(D3D12DDI_HCOMMANDLIST hCl, UINT idx, UINT val, UINT off) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRoot32BitConst(cl->vkCl, 0, idx, val, off);
}
static VOID APIENTRY D12SetCmpRoot32BitConst(D3D12DDI_HCOMMANDLIST hCl, UINT idx, UINT val, UINT off) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRoot32BitConst(cl->vkCl, 1, idx, val, off);
}
static VOID APIENTRY D12SetGfxRoot32BitConsts(D3D12DDI_HCOMMANDLIST hCl, UINT idx, UINT n, const VOID *pData, UINT off) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRoot32BitConsts(cl->vkCl, 0, idx, n, pData, off);
}
static VOID APIENTRY D12SetCmpRoot32BitConsts(D3D12DDI_HCOMMANDLIST hCl, UINT idx, UINT n, const VOID *pData, UINT off) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRoot32BitConsts(cl->vkCl, 1, idx, n, pData, off);
}
static VOID APIENTRY D12SetGfxRootCbv(D3D12DDI_HCOMMANDLIST hCl, UINT idx, D3D12DDI_GPU_VIRTUAL_ADDRESS va) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootCbv(cl->vkCl, 0, idx, va);
}
static VOID APIENTRY D12SetCmpRootCbv(D3D12DDI_HCOMMANDLIST hCl, UINT idx, D3D12DDI_GPU_VIRTUAL_ADDRESS va) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootCbv(cl->vkCl, 1, idx, va);
}
static VOID APIENTRY D12SetGfxRootSrv(D3D12DDI_HCOMMANDLIST hCl, UINT idx, D3D12DDI_GPU_VIRTUAL_ADDRESS va) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootSrv(cl->vkCl, 0, idx, va);
}
static VOID APIENTRY D12SetCmpRootSrv(D3D12DDI_HCOMMANDLIST hCl, UINT idx, D3D12DDI_GPU_VIRTUAL_ADDRESS va) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootSrv(cl->vkCl, 1, idx, va);
}
static VOID APIENTRY D12SetGfxRootUav(D3D12DDI_HCOMMANDLIST hCl, UINT idx, D3D12DDI_GPU_VIRTUAL_ADDRESS va) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootUav(cl->vkCl, 0, idx, va);
}
static VOID APIENTRY D12SetCmpRootUav(D3D12DDI_HCOMMANDLIST hCl, UINT idx, D3D12DDI_GPU_VIRTUAL_ADDRESS va) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetRootUav(cl->vkCl, 1, idx, va);
}
static VOID APIENTRY D12IaSetIndexBuffer(D3D12DDI_HCOMMANDLIST hCl, const D3D12DDI_INDEX_BUFFER_VIEW *v) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl) return;
  if (v) BackendCmdSetIndexBuffer(cl->vkCl, v->BufferLocation, v->SizeInBytes, (uint32_t)v->Format, 1);
  else BackendCmdSetIndexBuffer(cl->vkCl, 0, 0, 0, 0);
}
static VOID APIENTRY D12IaSetVertexBuffers(D3D12DDI_HCOMMANDLIST hCl, UINT StartSlot, UINT NumViews, const D3D12DDI_VERTEX_BUFFER_VIEW *pViews) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl) return;
  if (!pViews || NumViews == 0) {
    BackendCmdSetVertexBuffers(cl->vkCl, StartSlot, NumViews, NULL);
    return;
  }
  VertexBufferView v[32];
  UINT n = (NumViews > 32U) ? 32U : NumViews;
  for (UINT i = 0; i < n; i++) {
    v[i].bufferLocation = pViews[i].BufferLocation;
    v[i].sizeInBytes = pViews[i].SizeInBytes;
    v[i].strideInBytes = pViews[i].StrideInBytes;
  }
  BackendCmdSetVertexBuffers(cl->vkCl, StartSlot, n, v);
}
static VOID APIENTRY D12SoSetTargets(D3D12DDI_HCOMMANDLIST hCl, UINT StartSlot, UINT NumViews, const D3D12DDI_STREAM_OUTPUT_BUFFER_VIEW *pViews) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl) return;
  if (!pViews || NumViews == 0) {
    BackendCmdSetSoTargets(cl->vkCl, StartSlot, NumViews, NULL);
    return;
  }
  StreamOutputView v[4];
  UINT n = (NumViews > 4U) ? 4U : NumViews;
  for (UINT i = 0; i < n; i++) {
    v[i].bufferLocation = pViews[i].BufferLocation;
    v[i].sizeInBytes = pViews[i].SizeInBytes;
    v[i].bufferFilledSizeLocation = pViews[i].BufferFilledSizeLocation;
  }
  BackendCmdSetSoTargets(cl->vkCl, StartSlot, n, v);
}
static VOID APIENTRY D12OmSetRenderTargets(D3D12DDI_HCOMMANDLIST hCl, UINT NumRtv, const D3D12DDI_CPU_DESCRIPTOR_HANDLE *pRtv, BOOL SingleHandle,
                                           const D3D12DDI_CPU_DESCRIPTOR_HANDLE *pDsv) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl) return;
  uint64_t rtvs[8] = {0};
  UINT n = (NumRtv > 8U) ? 8U : NumRtv;
  if (SingleHandle && pRtv && n > 0) {
    rtvs[0] = (uint64_t)(uintptr_t)pRtv[0].ptr;
  } else if (pRtv) {
    for (UINT i = 0; i < n; i++)
      rtvs[i] = (uint64_t)(uintptr_t)pRtv[i].ptr;
  }
  uint64_t dsv = (pDsv && pDsv->ptr) ? (uint64_t)(uintptr_t)pDsv->ptr : 0ULL;
  BackendCmdSetRenderTargets(cl->vkCl, n, (n > 0 && pRtv) ? rtvs : NULL, SingleHandle ? 1 : 0, dsv, (pDsv && pDsv->ptr) ? 1 : 0);
}
static VOID APIENTRY D12SetMarker(D3D12DDI_HCOMMANDLIST, UINT64) {}
static VOID APIENTRY D12ClearRootArguments(D3D12DDI_HCOMMANDLIST hCl) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdClearRootArguments(cl->vkCl);
}
static VOID APIENTRY D12OmSetDepthBounds_0025(D3D12DDI_HCOMMANDLIST hCl, FLOAT MinD, FLOAT MaxD) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetDepthBounds(cl->vkCl, MinD, MaxD);
}
static VOID APIENTRY D12SetSamplePositions_0027(D3D12DDI_HCOMMANDLIST hCl, UINT NumSamplesPerPixel, UINT NumPixels,
                                                D3D12DDI_SAMPLE_POSITION *pPositions) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetSamplePositions(cl->vkCl, NumSamplesPerPixel, NumPixels, (const int8_t *)pPositions);
}
static VOID APIENTRY D12SetProtectedResSession_0030(D3D12DDI_HCOMMANDLIST, D3D12DDI_HPROTECTEDRESOURCESESSION_0030) {}
static VOID APIENTRY D12WriteBufferImmediate_0032(D3D12DDI_HCOMMANDLIST hCl, UINT Count,
                                                  const D3D12DDI_WRITEBUFFERIMMEDIATE_PARAMETER_0032 *pParams,
                                                  const D3D12DDI_WRITEBUFFERIMMEDIATE_MODE_0032 *pModes) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl || !cl->vkCl || Count == 0 || !pParams) return;
  uint64_t stackD[16];
  uint32_t stackV[16];
  uint64_t *d = (Count <= 16U) ? stackD : (uint64_t *)calloc(Count, sizeof(uint64_t));
  uint32_t *v = (Count <= 16U) ? stackV : (uint32_t *)calloc(Count, sizeof(uint32_t));
  if (d && v) {
    for (UINT i = 0; i < Count; i++) {
      d[i] = pParams[i].Dst;
      v[i] = pParams[i].Value;
    }
    BackendCmdWriteBufferImmediate(cl->vkCl, Count, d, v, (const uint32_t *)pModes);
  } else {
    SetCmdListError(cl, E_OUTOFMEMORY);
  }
  if (d && d != stackD) free(d);
  if (v && v != stackV) free(v);
}
static VOID APIENTRY D12SetViewInstanceMask_0033(D3D12DDI_HCOMMANDLIST hCl, UINT Mask) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (cl && cl->vkCl) BackendCmdSetViewInstanceMask(cl->vkCl, Mask);
}
static UINT MapVkd3dFormatSupport(uint32_t s1, uint32_t s2) {
  UINT ddi = 0U;
  if (s1 & FS1_SHADER_SAMPLE) ddi |= D3D12DDI_FORMAT_SUPPORT_SHADER_SAMPLE;
  if (s1 & FS1_RENDER_TARGET) ddi |= D3D12DDI_FORMAT_SUPPORT_RENDERTARGET;
  if (s1 & FS1_BLENDABLE) ddi |= D3D12DDI_FORMAT_SUPPORT_BLENDABLE;
  if (s1 & FS1_MULTISAMPLE_RENDERTARGET) ddi |= D3D12DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;
  if (s1 & FS1_MULTISAMPLE_LOAD) ddi |= D3D12DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
  if (s1 & FS1_IA_VERTEX_BUFFER) ddi |= D3D12DDI_FORMAT_SUPPORT_VERTEX_BUFFER;
  if (s1 & FS1_TYPED_UAV) ddi |= D3D12DDI_FORMAT_SUPPORT_UAV_WRITES;
  if (s1 & FS1_BUFFER) ddi |= D3D12DDI_FORMAT_SUPPORT_BUFFER;
  if (s1 & FS1_SHADER_GATHER) ddi |= D3D12DDI_FORMAT_SUPPORT_SHADER_GATHER;
  if (s1 & FS1_DISPLAY) ddi |= D3D12DDI_FORMAT_SUPPORT_DISPLAY;
  if (s2 & FS2_OUTPUT_MERGER_LOGIC_OP) ddi |= D3D12DDI_FORMAT_SUPPORT_OUTPUT_MERGER_LOGIC_OP;
  if (s2 & FS2_UAV_TYPED_LOAD) ddi |= D3D12DDI_FORMAT_SUPPORT_UAV_READS;
  if (s2 & FS2_TILED) ddi |= D3D12DDI_FORMAT_SUPPORT_TILED;
  return ddi;
}
static UINT DepthPlaneSupportMask(DXGI_FORMAT fmt, uint32_t s1) {
  switch (fmt) {
  case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
  case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
  case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
  case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
    return D3D12DDI_FORMAT_SUPPORT_SHADER_SAMPLE | D3D12DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD | D3D12DDI_FORMAT_SUPPORT_SHADER_GATHER;
  case DXGI_FORMAT_R32G8X24_TYPELESS:
  case DXGI_FORMAT_R24G8_TYPELESS:
  case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
  case DXGI_FORMAT_D32_FLOAT:
  case DXGI_FORMAT_D24_UNORM_S8_UINT:
  case DXGI_FORMAT_D16_UNORM:
    return ~(UINT)(D3D12DDI_FORMAT_SUPPORT_RENDERTARGET | D3D12DDI_FORMAT_SUPPORT_BLENDABLE);
  default:
    if (s1 & FS1_DEPTH_STENCIL) return ~(UINT)(D3D12DDI_FORMAT_SUPPORT_RENDERTARGET | D3D12DDI_FORMAT_SUPPORT_BLENDABLE);
    return ~0U;
  }
}
static DXGI_FORMAT CanonicalTypedFormat(DXGI_FORMAT fmt) {
  switch (fmt) {
  case DXGI_FORMAT_R32G32B32A32_TYPELESS:
    return DXGI_FORMAT_R32G32B32A32_FLOAT;
  case DXGI_FORMAT_R32G32B32_TYPELESS:
    return DXGI_FORMAT_R32G32B32_FLOAT;
  case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    return DXGI_FORMAT_R16G16B16A16_FLOAT;
  case DXGI_FORMAT_R32G32_TYPELESS:
    return DXGI_FORMAT_R32G32_FLOAT;
  case DXGI_FORMAT_R32G8X24_TYPELESS:
    return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
  case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    return DXGI_FORMAT_R10G10B10A2_UNORM;
  case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    return DXGI_FORMAT_R8G8B8A8_UNORM;
  case DXGI_FORMAT_R16G16_TYPELESS:
    return DXGI_FORMAT_R16G16_FLOAT;
  case DXGI_FORMAT_R32_TYPELESS:
    return DXGI_FORMAT_D32_FLOAT;
  case DXGI_FORMAT_R24G8_TYPELESS:
    return DXGI_FORMAT_D24_UNORM_S8_UINT;
  case DXGI_FORMAT_R8G8_TYPELESS:
    return DXGI_FORMAT_R8G8_UNORM;
  case DXGI_FORMAT_R16_TYPELESS:
    return DXGI_FORMAT_R16_UNORM;
  case DXGI_FORMAT_R8_TYPELESS:
    return DXGI_FORMAT_R8_UNORM;
  case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    return DXGI_FORMAT_B8G8R8A8_UNORM;
  case DXGI_FORMAT_B8G8R8X8_TYPELESS:
    return DXGI_FORMAT_B8G8R8X8_UNORM;
  case DXGI_FORMAT_BC1_TYPELESS:
    return DXGI_FORMAT_BC1_UNORM;
  case DXGI_FORMAT_BC2_TYPELESS:
    return DXGI_FORMAT_BC2_UNORM;
  case DXGI_FORMAT_BC3_TYPELESS:
    return DXGI_FORMAT_BC3_UNORM;
  case DXGI_FORMAT_BC4_TYPELESS:
    return DXGI_FORMAT_BC4_UNORM;
  case DXGI_FORMAT_BC5_TYPELESS:
    return DXGI_FORMAT_BC5_UNORM;
  case DXGI_FORMAT_BC6H_TYPELESS:
    return DXGI_FORMAT_BC6H_UF16;
  case DXGI_FORMAT_BC7_TYPELESS:
    return DXGI_FORMAT_BC7_UNORM;
  default:
    return fmt;
  }
}
static VOID APIENTRY D12CheckFormatSupport(D3D12DDI_HDEVICE hDev, DXGI_FORMAT fmt, UINT *pOut) {
  if (!pOut) return;
  Device *dev = (Device *)hDev.pDrvPrivate;
  uint32_t s1 = 0u, s2 = 0u;
  UINT flags = 0U;
  if (dev && dev->vk) {
    if (BackendCheckFormatSupport(dev->vk, (uint32_t)fmt, &s1, &s2) == 0) flags = MapVkd3dFormatSupport(s1, s2) & DepthPlaneSupportMask(fmt, s1);
    if (TextureStorageFormat(fmt) != fmt) {
      uint32_t storage1 = 0, storage2 = 0;
      if (BackendCheckFormatSupport(dev->vk, TextureStorageFormat(fmt), &storage1, &storage2) == 0) {
        const UINT textureMask = D3D12DDI_FORMAT_SUPPORT_SHADER_SAMPLE | D3D12DDI_FORMAT_SUPPORT_SHADER_GATHER |
            D3D12DDI_FORMAT_SUPPORT_RENDERTARGET | D3D12DDI_FORMAT_SUPPORT_BLENDABLE |
            D3D12DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET | D3D12DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
        flags |= MapVkd3dFormatSupport(storage1, storage2) & textureMask;
      }
    }
    if (mpo_format(fmt,dev->adapter->planes)) flags |= D3D12DDI_FORMAT_SUPPORT_MULTIPLANE_OVERLAY;
    DXGI_FORMAT canon = TextureStorageFormat(CanonicalTypedFormat(fmt));
    if (canon != fmt) {
      uint32_t cs1 = 0u, cs2 = 0u;
      if (BackendCheckFormatSupport(dev->vk, (uint32_t)canon, &cs1, &cs2) == 0) {
        UINT extra = 0U;
        if (cs1 & FS1_MULTISAMPLE_RENDERTARGET) extra |= D3D12DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;
        if (cs2 & FS2_TILED) extra |= D3D12DDI_FORMAT_SUPPORT_TILED;
        flags |= (extra & DepthPlaneSupportMask(fmt, cs1));
      }
    }
    if (TextureStorageFormat(fmt) != fmt)
      flags &= ~(UINT)(D3D12DDI_FORMAT_SUPPORT_UAV_WRITES | D3D12DDI_FORMAT_SUPPORT_UAV_READS | D3D12DDI_FORMAT_SUPPORT_TILED);
    if ((fmt == DXGI_FORMAT_B8G8R8X8_UNORM || fmt == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB) && (flags & D3D12DDI_FORMAT_SUPPORT_RENDERTARGET)) {
      flags |= D3D12DDI_FORMAT_SUPPORT_DISPLAY;
    }
  }
  if (fmt == DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM && flags == 0U) flags = D3D12DDI_FORMAT_SUPPORT_NOT_SUPPORTED;
  *pOut = flags;
}
static VOID APIENTRY D12CheckMultisampleQualityLevels(D3D12DDI_HDEVICE hDev, DXGI_FORMAT fmt, UINT SampleCount,
                                                      D3D12DDI_MULTISAMPLE_QUALITY_LEVEL_FLAGS Flags, UINT *pNum) {
  if (!pNum) return;
  *pNum = 0U;
  if ((DepthPlaneSupportMask(fmt, 0u) & D3D12DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET) == 0U) return;
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk) return;
  DXGI_FORMAT queryFmt = TextureStorageFormat(CanonicalTypedFormat(fmt));
  if (fmt == DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM) {
    uint32_t s1 = 0u, s2 = 0u;
    if (BackendCheckFormatSupport(dev->vk, (uint32_t)fmt, &s1, &s2) != 0 || (s1 == 0u && s2 == 0u)) {
      return;
    }
  }
  if (SampleCount > 1U) {
    uint32_t s1 = 0u, s2 = 0u;
    if (BackendCheckFormatSupport(dev->vk, (uint32_t)queryFmt, &s1, &s2) != 0 || (s1 & FS1_MULTISAMPLE_RENDERTARGET) == 0u) {
      return;
    }
  }
  uint32_t levels = 0u;
  if (BackendCheckMsaaQualityLevels(dev->vk, (uint32_t)queryFmt, SampleCount, (uint32_t)Flags, &levels) == 0) *pNum = levels;
}
static VOID APIENTRY D12GetMipPacking(D3D12DDI_HDEVICE hDev, D3D12DDI_HRESOURCE hRes, UINT *pNumPackedMips, UINT *pNumTilesForPackedMips) {
  uint32_t packedMips = 0u, packedTiles = 0u;
  Device *dev = (Device *)hDev.pDrvPrivate;
  Resource *r = (Resource *)hRes.pDrvPrivate;
  if (dev && dev->vk && r && r->vkRes) BackendResGetMipPacking(dev->vk, r->vkRes, &packedMips, &packedTiles);
  if (pNumPackedMips) *pNumPackedMips = packedMips;
  if (pNumTilesForPackedMips) *pNumTilesForPackedMips = packedTiles;
}
static SIZE_T APIENTRY D12CalcElemLayoutSize_0010(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATEELEMENTLAYOUT_0010 *) { return sizeof(ElemLayoutObj); }
static VOID APIENTRY D12CreateElemLayout_0010(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATEELEMENTLAYOUT_0010 *pArgs,
                                              D3D12DDI_HELEMENTLAYOUT hObj) {
  ElemLayoutObj *el = (ElemLayoutObj *)hObj.pDrvPrivate;
  if (!el) return;
  memset(el, 0, sizeof(*el));
  el->dev = (Device *)hDev.pDrvPrivate;
  if (pArgs && pArgs->pVertexElements && pArgs->NumElements > 0) {
    el->elements = (InputElement *)calloc(pArgs->NumElements, sizeof(*el->elements));
    if (!el->elements) {
      SetDeviceError(el->dev, E_OUTOFMEMORY);
      return;
    }
    for (UINT i = 0; i < pArgs->NumElements; i++) {
      el->elements[i].inputSlot = pArgs->pVertexElements[i].InputSlot;
      el->elements[i].alignedByteOffset = pArgs->pVertexElements[i].AlignedByteOffset;
      el->elements[i].format = (uint32_t)pArgs->pVertexElements[i].Format;
      el->elements[i].inputSlotClass = (uint32_t)pArgs->pVertexElements[i].InputSlotClass;
      el->elements[i].instanceDataStepRate = pArgs->pVertexElements[i].InstanceDataStepRate;
      el->elements[i].inputRegister = pArgs->pVertexElements[i].InputRegister;
    }
    el->numElements = pArgs->NumElements;
  }
}
static VOID APIENTRY D12DestroyElemLayout(D3D12DDI_HDEVICE, D3D12DDI_HELEMENTLAYOUT hObj) {
  ElemLayoutObj *el = (ElemLayoutObj *)hObj.pDrvPrivate;
  if (el && el->elements) {
    free(el->elements);
    el->elements = NULL;
  }
}
static SIZE_T APIENTRY D12CalcBlendSize_0010(D3D12DDI_HDEVICE, const D3D12DDI_BLEND_DESC_0010 *) { return sizeof(BlendObj); }
static VOID APIENTRY D12CreateBlend_0010(D3D12DDI_HDEVICE hDev, const D3D12DDI_BLEND_DESC_0010 *pArgs, D3D12DDI_HBLENDSTATE hObj) {
  BlendObj *b = (BlendObj *)hObj.pDrvPrivate;
  if (!b) return;
  memset(b, 0, sizeof(*b));
  b->dev = (Device *)hDev.pDrvPrivate;
  if (pArgs) {
    b->desc.alphaToCoverage = pArgs->AlphaToCoverageEnable ? 1u : 0u;
    b->desc.independentBlend = pArgs->IndependentBlendEnable ? 1u : 0u;
    for (int i = 0; i < 8; i++) {
      b->desc.rt[i].blendEnable = pArgs->RenderTarget[i].BlendEnable ? 1u : 0u;
      b->desc.rt[i].logicOpEnable = pArgs->RenderTarget[i].LogicOpEnable ? 1u : 0u;
      b->desc.rt[i].srcBlend = (uint32_t)pArgs->RenderTarget[i].SrcBlend;
      b->desc.rt[i].destBlend = (uint32_t)pArgs->RenderTarget[i].DestBlend;
      b->desc.rt[i].blendOp = (uint32_t)pArgs->RenderTarget[i].BlendOp;
      b->desc.rt[i].srcBlendAlpha = (uint32_t)pArgs->RenderTarget[i].SrcBlendAlpha;
      b->desc.rt[i].destBlendAlpha = (uint32_t)pArgs->RenderTarget[i].DestBlendAlpha;
      b->desc.rt[i].blendOpAlpha = (uint32_t)pArgs->RenderTarget[i].BlendOpAlpha;
      b->desc.rt[i].logicOp = (uint32_t)pArgs->RenderTarget[i].LogicOp;
      b->desc.rt[i].writeMask = pArgs->RenderTarget[i].RenderTargetWriteMask;
    }
  }
}
static VOID APIENTRY D12DestroyBlend(D3D12DDI_HDEVICE, D3D12DDI_HBLENDSTATE) {}
static void FillDepthStencilOp(DepthStencilOp *dst, const D3D12DDI_DEPTH_STENCILOP_DESC *src, BOOL enable, uint8_t readMask, uint8_t writeMask) {
  if (!enable || !src) {
    dst->failOp = D12_STENCIL_OP_KEEP;
    dst->depthFailOp = D12_STENCIL_OP_KEEP;
    dst->passOp = D12_STENCIL_OP_KEEP;
    dst->func = D12_COMPARISON_ALWAYS;
    dst->stencilReadMask = readMask;
    dst->stencilWriteMask = writeMask;
    return;
  }
  dst->failOp = (uint32_t)src->StencilFailOp;
  dst->depthFailOp = (uint32_t)src->StencilDepthFailOp;
  dst->passOp = (uint32_t)src->StencilPassOp;
  dst->func = (uint32_t)src->StencilFunc;
  dst->stencilReadMask = readMask;
  dst->stencilWriteMask = writeMask;
}
static SIZE_T APIENTRY D12CalcDepthStencilSize_0025(D3D12DDI_HDEVICE, const D3D12DDI_DEPTH_STENCIL_DESC_0025 *) { return sizeof(DepthStencilObj); }
static VOID APIENTRY D12CreateDepthStencil_0025(D3D12DDI_HDEVICE hDev, const D3D12DDI_DEPTH_STENCIL_DESC_0025 *pArgs,
                                                D3D12DDI_HDEPTHSTENCILSTATE hObj) {
  DepthStencilObj *ds = (DepthStencilObj *)hObj.pDrvPrivate;
  if (!ds) return;
  memset(ds, 0, sizeof(*ds));
  ds->dev = (Device *)hDev.pDrvPrivate;
  if (pArgs) {
    ds->desc.depthEnable = pArgs->DepthEnable ? 1u : 0u;
    ds->desc.depthWriteMask = (uint32_t)pArgs->DepthWriteMask;
    ds->desc.depthFunc = (uint32_t)pArgs->DepthFunc;
    ds->desc.stencilEnable = pArgs->StencilEnable ? 1u : 0u;
    ds->desc.stencilReadMask = pArgs->StencilReadMask;
    ds->desc.stencilWriteMask = pArgs->StencilWriteMask;
    FillDepthStencilOp(&ds->desc.frontFace, &pArgs->FrontFace, pArgs->FrontEnable, pArgs->StencilReadMask, pArgs->StencilWriteMask);
    FillDepthStencilOp(&ds->desc.backFace, &pArgs->BackFace, pArgs->BackEnable, pArgs->StencilReadMask, pArgs->StencilWriteMask);
    ds->desc.depthBoundsTestEnable = pArgs->DepthBoundsTestEnable ? 1u : 0u;
    ds->desc.hasSeparateMasks = 0u;
  }
}
static SIZE_T APIENTRY D12CalcDepthStencilSize_0095(D3D12DDI_HDEVICE, const D3D12DDI_DEPTH_STENCIL_DESC_0095 *) { return sizeof(DepthStencilObj); }
static VOID APIENTRY D12CreateDepthStencil_0095(D3D12DDI_HDEVICE hDev, const D3D12DDI_DEPTH_STENCIL_DESC_0095 *pArgs,
                                                D3D12DDI_HDEPTHSTENCILSTATE hObj) {
  DepthStencilObj *ds = (DepthStencilObj *)hObj.pDrvPrivate;
  if (!ds) return;
  memset(ds, 0, sizeof(*ds));
  ds->dev = (Device *)hDev.pDrvPrivate;
  if (pArgs) {
    uint8_t fRead = pArgs->FrontFaceStencilReadMask;
    uint8_t fWrite = pArgs->FrontFaceStencilWriteMask;
    uint8_t bRead = pArgs->BackFaceStencilReadMask;
    uint8_t bWrite = pArgs->BackFaceStencilWriteMask;
    ds->desc.depthEnable = pArgs->DepthEnable ? 1u : 0u;
    ds->desc.depthWriteMask = (uint32_t)pArgs->DepthWriteMask;
    ds->desc.depthFunc = (uint32_t)pArgs->DepthFunc;
    ds->desc.stencilEnable = pArgs->StencilEnable ? 1u : 0u;
    ds->desc.stencilReadMask = pArgs->FrontEnable ? fRead : bRead;
    ds->desc.stencilWriteMask = pArgs->FrontEnable ? fWrite : bWrite;
    FillDepthStencilOp(&ds->desc.frontFace, &pArgs->FrontFace, pArgs->FrontEnable, fRead, fWrite);
    FillDepthStencilOp(&ds->desc.backFace, &pArgs->BackFace, pArgs->BackEnable, bRead, bWrite);
    ds->desc.depthBoundsTestEnable = pArgs->DepthBoundsTestEnable ? 1u : 0u;
    ds->desc.hasSeparateMasks = 1u;
  }
}
static VOID APIENTRY D12DestroyDepthStencil(D3D12DDI_HDEVICE, D3D12DDI_HDEPTHSTENCILSTATE) {}
static SIZE_T APIENTRY D12CalcRasterizerSize_0010(D3D12DDI_HDEVICE, const D3D12DDI_RASTERIZER_DESC_0010 *) { return sizeof(RasterizerObj); }
static VOID APIENTRY D12CreateRasterizer_0010(D3D12DDI_HDEVICE hDev, const D3D12DDI_RASTERIZER_DESC_0010 *pArgs, D3D12DDI_HRASTERIZERSTATE hObj) {
  RasterizerObj *r = (RasterizerObj *)hObj.pDrvPrivate;
  if (!r) return;
  memset(r, 0, sizeof(*r));
  r->dev = (Device *)hDev.pDrvPrivate;
  if (pArgs) {
    r->desc.fillMode = (uint32_t)pArgs->FillMode;
    r->desc.cullMode = (uint32_t)pArgs->CullMode;
    r->desc.frontCounterClockwise = pArgs->FrontCounterClockwise ? 1u : 0u;
    r->desc.depthBias = pArgs->DepthBias;
    r->desc.depthBiasClamp = pArgs->DepthBiasClamp;
    r->desc.slopeScaledDepthBias = pArgs->SlopeScaledDepthBias;
    r->desc.depthClipEnable = pArgs->DepthClipEnable ? 1u : 0u;
    r->desc.multisampleEnable = pArgs->MultisampleEnable ? 1u : 0u;
    r->desc.antialiasedLineEnable = pArgs->AntialiasedLineEnable ? 1u : 0u;
    r->desc.forcedSampleCount = pArgs->ForcedSampleCount;
    r->desc.conservativeRaster = (uint32_t)pArgs->ConservativeRasterizationMode;
  }
}
static VOID APIENTRY D12DestroyRasterizer(D3D12DDI_HDEVICE, D3D12DDI_HRASTERIZERSTATE) {}
static DxbcSigEntry *ConvertSigEntries(const D3D12DDIARG_SIGNATURE_ENTRY_0012 *src, UINT count) {
  if (!src || count == 0) return NULL;
  DxbcSigEntry *out = (DxbcSigEntry *)calloc(count, sizeof(*out));
  if (!out) return NULL;
  for (UINT i = 0; i < count; i++) {
    out[i].systemValue = (uint32_t)src[i].SystemValue;
    out[i].reg = src[i].Register;
    out[i].mask = src[i].Mask;
    out[i].stream = src[i].Stream;
    out[i].componentType = (uint32_t)src[i].RegisterComponentType;
    out[i].minPrecision = (uint32_t)src[i].MinPrecision;
  }
  return out;
}
static SIZE_T APIENTRY D12CalcShaderSize_0026(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_SHADER_0026 *) { return sizeof(ShaderObj); }
static VOID D12CreateShaderStage_0026(D3D12DDI_HDEVICE hDev, int stage, const D3D12DDIARG_CREATE_SHADER_0026 *pArgs, D3D12DDI_HSHADER hObj) {
  ShaderObj *sh = (ShaderObj *)hObj.pDrvPrivate;
  if (!sh) return;
  memset(sh, 0, sizeof(*sh));
  sh->dev = (Device *)hDev.pDrvPrivate;
  sh->stage = stage;
  if (!pArgs || !pArgs->pShaderCode) {
    SetDeviceError(sh->dev, E_INVALIDARG);
    return;
  }
  DxbcSigEntry *inSig = NULL, *outSig = NULL, *pcSig = NULL;
  uint32_t numIn = 0, numOut = 0, numPc = 0;
  bool oom = false;
  if ((stage == 3 || stage == 4) && pArgs->IOSignatures.Tessellation) {
    const D3D12DDIARG_TESSELLATION_IO_SIGNATURES *tio = pArgs->IOSignatures.Tessellation;
    if (tio->pInputSignature && tio->NumInputSignatureEntries > 0) {
      inSig = ConvertSigEntries(tio->pInputSignature, tio->NumInputSignatureEntries);
      if (!inSig) oom = true;
      else numIn = tio->NumInputSignatureEntries;
    }
    if (!oom && tio->pOutputSignature && tio->NumOutputSignatureEntries > 0) {
      outSig = ConvertSigEntries(tio->pOutputSignature, tio->NumOutputSignatureEntries);
      if (!outSig) oom = true;
      else numOut = tio->NumOutputSignatureEntries;
    }
    if (!oom && tio->pPatchConstantSignature && tio->NumPatchConstantSignatureEntries > 0) {
      pcSig = ConvertSigEntries(tio->pPatchConstantSignature, tio->NumPatchConstantSignatureEntries);
      if (!pcSig) oom = true;
      else numPc = tio->NumPatchConstantSignatureEntries;
    }
  } else if (stage != 5 && pArgs->IOSignatures.Standard) {
    const D3D12DDIARG_STAGE_IO_SIGNATURES *sio = pArgs->IOSignatures.Standard;
    if (sio->pInputSignature && sio->NumInputSignatureEntries > 0) {
      inSig = ConvertSigEntries(sio->pInputSignature, sio->NumInputSignatureEntries);
      if (!inSig) oom = true;
      else numIn = sio->NumInputSignatureEntries;
    }
    if (!oom && sio->pOutputSignature && sio->NumOutputSignatureEntries > 0) {
      outSig = ConvertSigEntries(sio->pOutputSignature, sio->NumOutputSignatureEntries);
      if (!outSig) oom = true;
      else numOut = sio->NumOutputSignatureEntries;
    }
  }
  if (oom) {
    SetDeviceError(sh->dev, E_OUTOFMEMORY);
  } else if (WrapDdiShaderToDxbc(stage, pArgs->pShaderCode, inSig, numIn, outSig, numOut, pcSig, numPc, &sh->dxbc, &sh->dxbcSize) != 0) {
    SetDeviceError(sh->dev, E_OUTOFMEMORY);
  }
  free(pcSig);
  free(outSig);
  free(inSig);
}
static VOID APIENTRY D12CreateVertexShader_0026(D3D12DDI_HDEVICE d, const D3D12DDIARG_CREATE_SHADER_0026 *a, D3D12DDI_HSHADER h) {
  D12CreateShaderStage_0026(d, 0, a, h);
}
static VOID APIENTRY D12CreatePixelShader_0026(D3D12DDI_HDEVICE d, const D3D12DDIARG_CREATE_SHADER_0026 *a, D3D12DDI_HSHADER h) {
  D12CreateShaderStage_0026(d, 1, a, h);
}
static VOID APIENTRY D12CreateGeometryShader_0026(D3D12DDI_HDEVICE d, const D3D12DDIARG_CREATE_SHADER_0026 *a, D3D12DDI_HSHADER h) {
  D12CreateShaderStage_0026(d, 2, a, h);
}
static VOID APIENTRY D12CreateHullShader_0026(D3D12DDI_HDEVICE d, const D3D12DDIARG_CREATE_SHADER_0026 *a, D3D12DDI_HSHADER h) {
  D12CreateShaderStage_0026(d, 3, a, h);
}
static VOID APIENTRY D12CreateDomainShader_0026(D3D12DDI_HDEVICE d, const D3D12DDIARG_CREATE_SHADER_0026 *a, D3D12DDI_HSHADER h) {
  D12CreateShaderStage_0026(d, 4, a, h);
}
static VOID APIENTRY D12CreateComputeShader_0026(D3D12DDI_HDEVICE d, const D3D12DDIARG_CREATE_SHADER_0026 *a, D3D12DDI_HSHADER h) {
  D12CreateShaderStage_0026(d, 5, a, h);
}
static bool PopulateStreamOutput(ShaderObj *sh, int sigStage, const D3D12DDIARG_SIGNATURE_ENTRY_0012 *outSig, UINT numOut,
                                 const D3D12DDIARG_CREATE_GEOMETRY_SHADER_WITH_STREAM_OUTPUT_0026 *pArgs) {
  sh->soRasterizedStream = pArgs->RasterizedStream;
  if (pArgs->NumEntries > 0 && pArgs->pOutputStreamDecl) {
    sh->soEntries = (SoDeclEntry *)calloc(pArgs->NumEntries, sizeof(*sh->soEntries));
    if (!sh->soEntries) return false;
    for (UINT i = 0; i < pArgs->NumEntries; i++) {
      const D3D12DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY &e = pArgs->pOutputStreamDecl[i];
      uint8_t m = e.RegisterMask & 0xFu;
      uint8_t first = 0u, cnt = 0u;
      while (first < 4u && !(m & (1u << first)))
        first++;
      for (uint8_t b = 0u; b < 4u; b++) {
        if (m & (1u << b)) cnt++;
      }
      sh->soEntries[i].stream = e.Stream;
      sh->soEntries[i].outputSlot = (uint8_t)e.OutputSlot;
      sh->soEntries[i].componentCount = cnt ? cnt : 1u;
      if (e.RegisterIndex == 0xFFFFFFFFu) {
        sh->soEntries[i].semanticName = NULL;
        sh->soEntries[i].semanticIndex = 0u;
        sh->soEntries[i].startComponent = 0u;
        sh->soEntries[i].componentCount = cnt;
        continue;
      }
      bool matched = false;
      for (UINT j = 0; outSig && j < numOut; j++) {
        const D3D12DDIARG_SIGNATURE_ENTRY_0012 &s = outSig[j];
        uint32_t sv = (uint32_t)s.SystemValue;
        uint32_t sMask = (uint32_t)(s.Mask & 0xFu);
        uint32_t sFirst = 0u;
        if (sMask != 0u) {
          while (sFirst < 4u && !(sMask & (1u << sFirst)))
            sFirst++;
        }
        uint32_t semIdx = 0u;
        if (sv == 0u || sv == 2u || sv == 3u) semIdx = (s.Register << 2) | sFirst;
        else if (sv >= 11u && sv <= 14u) semIdx = sv - 11u;
        else if (sv >= 15u && sv <= 16u) semIdx = sv - 15u;
        else if (sv >= 17u && sv <= 19u) semIdx = sv - 17u;
        else if (sv == 21u || sv == 22u) semIdx = sv - 21u;
        else if (sv > 25u && sv < 64u) semIdx = (s.Register << 2) | sFirst;
        if (s.Register == e.RegisterIndex && s.Stream == e.Stream && (sMask & (1u << first))) {
          sh->soEntries[i].semanticName = dxbc_sysval_name(sv, 1, sigStage, s.Register);
          sh->soEntries[i].semanticIndex = semIdx;
          sh->soEntries[i].startComponent = (uint8_t)(first >= sFirst ? (first - sFirst) : 0u);
          matched = true;
          break;
        }
      }
      if (!matched) {
        sh->soEntries[i].semanticName = "__WDDM_REG__";
        sh->soEntries[i].semanticIndex = (e.RegisterIndex << 2) | first;
        sh->soEntries[i].startComponent = 0u;
      }
    }
    sh->soNumEntries = pArgs->NumEntries;
  }
  if (pArgs->NumStrides > 0 && pArgs->BufferStridesInBytes) {
    sh->soStrides = (uint32_t *)calloc(pArgs->NumStrides, sizeof(uint32_t));
    if (!sh->soStrides) return false;
    memcpy(sh->soStrides, pArgs->BufferStridesInBytes, pArgs->NumStrides * sizeof(uint32_t));
    sh->soNumStrides = pArgs->NumStrides;
  }
  sh->hasStreamOutput = true;
  return true;
}
static SIZE_T APIENTRY D12CalcGsSoSize_0026(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_GEOMETRY_SHADER_WITH_STREAM_OUTPUT_0026 *) {
  return sizeof(ShaderObj);
}
static VOID APIENTRY D12CreateGsSo_0026(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_GEOMETRY_SHADER_WITH_STREAM_OUTPUT_0026 *pArgs,
                                        D3D12DDI_HSHADER hObj) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  ShaderObj *sh = (ShaderObj *)hObj.pDrvPrivate;
  if (!sh) return;
  if (!pArgs) {
    memset(sh, 0, sizeof(*sh));
    SetDeviceError(dev, E_INVALIDARG);
    return;
  }
  int sigStage = 2;
  if (pArgs->CreateShader.pShaderCode) {
    D12CreateShaderStage_0026(hDev, 2, &pArgs->CreateShader, hObj);
  } else {
    memset(sh, 0, sizeof(*sh));
    sh->dev = dev;
    sh->stage = 0;
    sigStage = 0;
  }
  const D3D12DDIARG_STAGE_IO_SIGNATURES *sio = pArgs->CreateShader.IOSignatures.Standard;
  const D3D12DDIARG_SIGNATURE_ENTRY_0012 *outSig = sio ? sio->pOutputSignature : NULL;
  UINT numOut = sio ? sio->NumOutputSignatureEntries : 0u;
  if (!PopulateStreamOutput(sh, sigStage, outSig, numOut, pArgs)) {
    free(sh->dxbc);
    sh->dxbc = NULL;
    sh->dxbcSize = 0;
    free(sh->soEntries);
    sh->soEntries = NULL;
    sh->soNumEntries = 0;
    free(sh->soStrides);
    sh->soStrides = NULL;
    sh->soNumStrides = 0;
    sh->hasStreamOutput = false;
    SetDeviceError(dev, E_OUTOFMEMORY);
  }
}
static VOID APIENTRY D12DestroyShader(D3D12DDI_HDEVICE, D3D12DDI_HSHADER hObj) {
  ShaderObj *sh = (ShaderObj *)hObj.pDrvPrivate;
  if (!sh) return;
  free(sh->dxbc);
  sh->dxbc = NULL;
  free(sh->soEntries);
  sh->soEntries = NULL;
  free(sh->soStrides);
  sh->soStrides = NULL;
}
static void FormatPipeLibName(UINT index, uint16_t outName[9]) {
  static const char hex[] = "0123456789abcdef";
  for (UINT i = 0; i < 8U; i++) {
    UINT shift = 28U - (i * 4U);
    outName[i] = (uint16_t)(unsigned char)hex[(index >> shift) & 0xFu];
  }
  outName[8] = 0u;
}
static SIZE_T APIENTRY D12CalcRootSigSize_0013(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_ROOT_SIGNATURE_0013 *) { return sizeof(RootSigObj); }
static HRESULT APIENTRY D12CreateRootSig_0013(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_ROOT_SIGNATURE_0013 *pArgs,
                                              D3D12DDI_HROOTSIGNATURE hObj) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  RootSigObj *rs = (RootSigObj *)hObj.pDrvPrivate;
  if (!dev || !dev->vk || !rs || !pArgs || pArgs->Version != D3D12DDI_ROOT_SIGNATURE_VERSION_1_1 || !pArgs->pRootSignature_1_1) {
    return E_INVALIDARG;
  }
  memset(rs, 0, sizeof(*rs));
  rs->dev = dev;
  const D3D12DDI_ROOT_SIGNATURE_0013 *src = pArgs->pRootSignature_1_1;
  uint32_t totalRanges = 0;
  for (UINT i = 0; i < src->NumParameters; i++) {
    if (src->pRootParameters[i].ParameterType == D3D12DDI_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE)
      totalRanges += src->pRootParameters[i].DescriptorTable.NumDescriptorRanges;
  }
  RootParam *params = src->NumParameters ? (RootParam *)calloc(src->NumParameters, sizeof(*params)) : NULL;
  DescRange *allRanges = totalRanges ? (DescRange *)calloc(totalRanges, sizeof(*allRanges)) : NULL;
  StaticSampler *samps = src->NumStaticSamplers ? (StaticSampler *)calloc(src->NumStaticSamplers, sizeof(*samps)) : NULL;
  if ((src->NumParameters && !params) || (totalRanges && !allRanges) || (src->NumStaticSamplers && !samps)) {
    free(samps);
    free(allRanges);
    free(params);
    return E_OUTOFMEMORY;
  }
  uint32_t rCursor = 0;
  for (UINT i = 0; params && i < src->NumParameters; i++) {
    const D3D12DDI_ROOT_PARAMETER_0013 &sp = src->pRootParameters[i];
    RootParam &dp = params[i];
    dp.parameterType = (uint32_t)sp.ParameterType;
    dp.shaderVisibility = (uint32_t)sp.ShaderVisibility;
    if (sp.ParameterType == D3D12DDI_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) {
      dp.numRanges = sp.DescriptorTable.NumDescriptorRanges;
      dp.ranges = (dp.numRanges && allRanges) ? &allRanges[rCursor] : NULL;
      for (UINT j = 0; j < dp.numRanges && allRanges; j++) {
        const D3D12DDI_DESCRIPTOR_RANGE_0013 &sr = sp.DescriptorTable.pDescriptorRanges[j];
        DescRange &dr = allRanges[rCursor++];
        dr.rangeType = (uint32_t)sr.RangeType;
        dr.numDescriptors = sr.NumDescriptors;
        dr.baseShaderRegister = sr.BaseShaderRegister;
        dr.registerSpace = sr.RegisterSpace;
        dr.flags = (uint32_t)sr.Flags;
        dr.offsetInDescriptorsFromTableStart = sr.OffsetInDescriptorsFromTableStart;
      }
    } else if (sp.ParameterType == D3D12DDI_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS) {
      dp.shaderRegister = sp.Constants.ShaderRegister;
      dp.registerSpace = sp.Constants.RegisterSpace;
      dp.num32BitValues = sp.Constants.Num32BitValues;
    } else {
      dp.shaderRegister = sp.Descriptor.ShaderRegister;
      dp.registerSpace = sp.Descriptor.RegisterSpace;
      dp.descriptorFlags = (uint32_t)sp.Descriptor.Flags;
    }
  }
  for (UINT i = 0; samps && i < src->NumStaticSamplers; i++) {
    const D3D12DDI_STATIC_SAMPLER &ss = src->pStaticSamplers[i];
    samps[i].filter = (uint32_t)ss.Filter;
    samps[i].addressU = (uint32_t)ss.AddressU;
    samps[i].addressV = (uint32_t)ss.AddressV;
    samps[i].addressW = (uint32_t)ss.AddressW;
    samps[i].mipLODBias = ss.MipLODBias;
    samps[i].maxAnisotropy = ss.MaxAnisotropy;
    samps[i].comparisonFunc = (uint32_t)ss.ComparisonFunc;
    samps[i].borderColor = (uint32_t)ss.BorderColor;
    samps[i].minLOD = ss.MinLOD;
    samps[i].maxLOD = ss.MaxLOD;
    samps[i].shaderRegister = ss.ShaderRegister;
    samps[i].registerSpace = ss.RegisterSpace;
    samps[i].shaderVisibility = (uint32_t)ss.ShaderVisibility;
  }
  RootSigDesc desc;
  desc.numParameters = src->NumParameters;
  desc.parameters = params;
  desc.numStaticSamplers = src->NumStaticSamplers;
  desc.staticSamplers = samps;
  desc.flags = (uint32_t)src->Flags;
  rs->vk = BackendRootSigCreate(dev->vk, &desc);
  free(samps);
  free(allRanges);
  free(params);
  return rs->vk ? S_OK : E_FAIL;
}
static VOID APIENTRY D12DestroyRootSig(D3D12DDI_HDEVICE, D3D12DDI_HROOTSIGNATURE hObj) {
  RootSigObj *rs = (RootSigObj *)hObj.pDrvPrivate;
  if (rs && rs->vk) {
    BackendRootSigDestroy(rs->vk);
    rs->vk = NULL;
  }
}
static SIZE_T APIENTRY D12CalcPsoSize_0033(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_PIPELINE_STATE_0033 *) { return sizeof(PsoObj); }
static HRESULT APIENTRY D12CreatePso_0033(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_PIPELINE_STATE_0033 *pArgs, D3D12DDI_HPIPELINESTATE hObj,
                                          D3D12DDI_HRTPIPELINESTATE) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  PsoObj *pso = (PsoObj *)hObj.pDrvPrivate;
  if (!dev || !dev->vk || !pso || !pArgs) return E_INVALIDARG;
  memset(pso, 0, sizeof(*pso));
  pso->dev = dev;
  RootSigObj *rs = (RootSigObj *)pArgs->hRootSignature.pDrvPrivate;
  ShaderObj *cs = (ShaderObj *)pArgs->hComputeShader.pDrvPrivate;
  PipeLibObj *lib = (PipeLibObj *)pArgs->LibraryReference.hLibrary.pDrvPrivate;
  if (cs != NULL) {
    if (!cs->dxbc || cs->dxbcSize == 0) {
      return E_INVALIDARG;
    }
    ShaderBytecode bc = {cs->dxbc, cs->dxbcSize};
    if (lib) {
      if (!lib->vkLib) {
        return E_INVALIDARG;
      }
      uint16_t name[9];
      FormatPipeLibName(pArgs->LibraryReference.PipelineIndex, name);
      int32_t hrLoad = 0;
      pso->vk = BackendPipeLibLoadComputePso(dev->vk, lib->vkLib, name, rs ? rs->vk : NULL, bc, &hrLoad);
      if (pso->vk) return S_OK;
      HRESULT hr = FAILED((HRESULT)hrLoad) ? (HRESULT)hrLoad : E_INVALIDARG;
      if (hr == D3D12_ERROR_DRIVER_VERSION_MISMATCH || hr == D3D12_ERROR_ADAPTER_NOT_FOUND) {
        return hr;
      }
    }
    pso->vk = BackendComputePsoCreate(dev->vk, rs ? rs->vk : NULL, bc);
    if (pso->vk && lib && lib->vkLib) {
      uint16_t name[9];
      FormatPipeLibName(pArgs->LibraryReference.PipelineIndex, name);
      (void)BackendPipeLibStore(lib->vkLib, name, pso->vk);
    }
    return pso->vk ? S_OK : E_FAIL;
  }
  ShaderObj *vs = (ShaderObj *)pArgs->hVertexShader.pDrvPrivate;
  ShaderObj *ps = (ShaderObj *)pArgs->hPixelShader.pDrvPrivate;
  ShaderObj *ds = (ShaderObj *)pArgs->hDomainShader.pDrvPrivate;
  ShaderObj *hs = (ShaderObj *)pArgs->hHullShader.pDrvPrivate;
  ShaderObj *gs = (ShaderObj *)pArgs->hGeometryShader.pDrvPrivate;
  ElemLayoutObj *el = (ElemLayoutObj *)pArgs->hElementLayout.pDrvPrivate;
  BlendObj *bl = (BlendObj *)pArgs->hBlendState.pDrvPrivate;
  DepthStencilObj *dss = (DepthStencilObj *)pArgs->hDepthStencilState.pDrvPrivate;
  RasterizerObj *ra = (RasterizerObj *)pArgs->hRasterizerState.pDrvPrivate;
  GraphicsPsoDesc g;
  memset(&g, 0, sizeof(g));
  g.rootSig = rs ? rs->vk : NULL;
  if (vs && vs->dxbc) {
    g.vs.code = vs->dxbc;
    g.vs.size = vs->dxbcSize;
  }
  if (ps && ps->dxbc) {
    g.ps.code = ps->dxbc;
    g.ps.size = ps->dxbcSize;
  }
  if (ds && ds->dxbc) {
    g.ds.code = ds->dxbc;
    g.ds.size = ds->dxbcSize;
  }
  if (hs && hs->dxbc) {
    g.hs.code = hs->dxbc;
    g.hs.size = hs->dxbcSize;
  }
  if (gs) {
    if (gs->dxbc && gs->dxbcSize > 0) {
      g.gs.code = gs->dxbc;
      g.gs.size = gs->dxbcSize;
    }
    if (gs->hasStreamOutput) {
      g.so.entries = gs->soEntries;
      g.so.numEntries = gs->soNumEntries;
      g.so.bufferStrides = gs->soStrides;
      g.so.numStrides = gs->soNumStrides;
      g.so.rasterizedStream = gs->soRasterizedStream;
    }
  }
  if (bl) {
    g.blend = bl->desc;
  } else {
    for (int i = 0; i < 8; i++)
      g.blend.rt[i].writeMask = 0xFu;
  }
  g.sampleMask = pArgs->SampleMask;
  if (ra) {
    g.rasterizer = ra->desc;
  } else {
    g.rasterizer.fillMode = 3u;
    g.rasterizer.cullMode = 3u;
    g.rasterizer.depthClipEnable = 1u;
  }
  if (dss) {
    g.depthStencil = dss->desc;
  } else {
    g.depthStencil.depthEnable = 1u;
    g.depthStencil.depthWriteMask = D12_DEPTH_WRITE_MASK_ALL;
    g.depthStencil.depthFunc = D12_COMPARISON_LESS;
    FillDepthStencilOp(&g.depthStencil.frontFace, NULL, FALSE, 0u, 0u);
    FillDepthStencilOp(&g.depthStencil.backFace, NULL, FALSE, 0u, 0u);
  }
  if (el && el->elements && el->numElements > 0) {
    g.inputElements = el->elements;
    g.numInputElements = el->numElements;
  }
  g.ibStripCutValue = (uint32_t)pArgs->IBStripCutValue;
  g.primitiveTopologyType = (uint32_t)pArgs->PrimitiveTopologyType;
  g.numRenderTargets = pArgs->NumRenderTargets;
  for (int i = 0; i < 8; i++)
    g.rtvFormats[i] = TextureStorageFormat(pArgs->RTVFormats[i]);
  g.dsvFormat = (uint32_t)pArgs->DSVFormat;
  g.sampleCount = pArgs->SampleDesc.Count ? pArgs->SampleDesc.Count : 1u;
  g.sampleQuality = pArgs->SampleDesc.Quality;
  ViewInstanceLoc viLocs[4];
  if (pArgs->ViewInstancingDesc.ViewInstanceCount > 0 && pArgs->ViewInstancingDesc.pViewInstanceLocations) {
    UINT vc = pArgs->ViewInstancingDesc.ViewInstanceCount;
    if (vc > 4U) vc = 4U;
    for (UINT i = 0; i < vc; i++) {
      viLocs[i].viewportArrayIndex = pArgs->ViewInstancingDesc.pViewInstanceLocations[i].ViewportArrayIndex;
      viLocs[i].renderTargetArrayIndex = pArgs->ViewInstancingDesc.pViewInstanceLocations[i].RenderTargetArrayIndex;
    }
    g.viewInstanceCount = vc;
    g.viewInstanceLocs = viLocs;
    g.viewInstancingFlags = (uint32_t)pArgs->ViewInstancingDesc.Flags;
  }
  if (lib) {
    if (!lib->vkLib) {
      return E_INVALIDARG;
    }
    uint16_t name[9];
    FormatPipeLibName(pArgs->LibraryReference.PipelineIndex, name);
    int32_t hrLoad = 0;
    pso->vk = BackendPipeLibLoadGraphicsPso(dev->vk, lib->vkLib, name, &g, &hrLoad);
    if (pso->vk) return S_OK;
    HRESULT hr = FAILED((HRESULT)hrLoad) ? (HRESULT)hrLoad : E_INVALIDARG;
    if (hr == D3D12_ERROR_DRIVER_VERSION_MISMATCH || hr == D3D12_ERROR_ADAPTER_NOT_FOUND) {
      return hr;
    }
  }
  pso->vk = BackendGraphicsPsoCreate(dev->vk, &g);
  if (pso->vk && lib && lib->vkLib) {
    uint16_t name[9];
    FormatPipeLibName(pArgs->LibraryReference.PipelineIndex, name);
    (void)BackendPipeLibStore(lib->vkLib, name, pso->vk);
  }
  return pso->vk ? S_OK : E_FAIL;
}
static SIZE_T APIENTRY D12CalcPsoSize_0075(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_PIPELINE_STATE_0075 *) { return sizeof(PsoObj); }
static HRESULT APIENTRY D12CreatePso_0075(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_PIPELINE_STATE_0075 *pArgs, D3D12DDI_HPIPELINESTATE hObj,
                                          D3D12DDI_HRTPIPELINESTATE hRTObj) {
  if (!pArgs) {
    return E_INVALIDARG;
  }
  if (pArgs->hMeshShader.pDrvPrivate || pArgs->hAmplificationShader.pDrvPrivate) {
    return E_NOTIMPL;
  }
#if defined(__clang__) || defined(__GNUC__)
  static_assert(__builtin_offsetof(D3D12DDIARG_CREATE_PIPELINE_STATE_0075, hMeshShader) == sizeof(D3D12DDIARG_CREATE_PIPELINE_STATE_0033),
                "D3D12DDIARG_CREATE_PIPELINE_STATE_0075 prefix must match 0033");
#else
  static_assert(offsetof(D3D12DDIARG_CREATE_PIPELINE_STATE_0075, hMeshShader) == sizeof(D3D12DDIARG_CREATE_PIPELINE_STATE_0033),
                "D3D12DDIARG_CREATE_PIPELINE_STATE_0075 prefix must match 0033");
#endif
  D3D12DDIARG_CREATE_PIPELINE_STATE_0033 legacyArgs;
  memcpy(&legacyArgs, pArgs, sizeof(legacyArgs));
  return D12CreatePso_0033(hDev, &legacyArgs, hObj, hRTObj);
}
static VOID APIENTRY D12DestroyPso(D3D12DDI_HDEVICE, D3D12DDI_HPIPELINESTATE hObj) {
  PsoObj *pso = (PsoObj *)hObj.pDrvPrivate;
  if (pso && pso->vk) {
    BackendPsoDestroy(pso->vk);
    pso->vk = NULL;
  }
}
static SIZE_T APIENTRY D12CalcCmdQueueSize_0023(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATECOMMANDQUEUE_0023 *) { return sizeof(CommandQueue); }
static void ReleaseFenceBridge(Device *dev, CommandQueue *q) {
  if (dev && q->doneFence && dev->hasKtCallbacks && dev->ktCallbacks.pfnDestroySynchronizationObjectCb) {
    D3DDDICB_DESTROYSYNCHRONIZATIONOBJECT ds;
    memset(&ds, 0, sizeof(ds));
    ds.hSyncObject = q->doneFence;
    dev->ktCallbacks.pfnDestroySynchronizationObjectCb(dev->hRTDevice.handle, &ds);
    q->doneFence = 0;
  }
  if (q->wakeEvent) {
    CloseHandle(q->wakeEvent);
    q->wakeEvent = NULL;
  }
  if (q->doneEvent) {
    CloseHandle(q->doneEvent);
    q->doneEvent = NULL;
  }
  if (q->execFence) {
    BackendFenceDestroy(q->execFence);
    q->execFence = NULL;
  }
  if (q->admitFence) {
    BackendFenceDestroy(q->admitFence);
    q->admitFence = NULL;
  }
}
static void ReleaseCmdQueue(Device *dev, CommandQueue *q) {
  if (!q) return;
  if (q->workerThread) {
    AcquireSRWLockExclusive(&q->lock);
    q->exiting = true;
    ReleaseSRWLockExclusive(&q->lock);
    if (q->wakeEvent) SetEvent(q->wakeEvent);
    WaitForSingleObject(q->workerThread, INFINITE);
    CloseHandle(q->workerThread);
    q->workerThread = NULL;
  }
  for (UINT i = 0; i < q->pendingCount; i++) {
    HANDLE ev = q->pending[(q->pendingHead + i) % q->pendingCap].event;
    if (ev) CloseHandle(ev);
  }
  for (UINT i = 0; i < q->freeCount; i++) {
    if (q->freeEvents[i]) CloseHandle(q->freeEvents[i]);
  }
  free(q->pending);
  q->pending = NULL;
  q->pendingCount = q->pendingHead = q->pendingCap = 0;
  free(q->freeEvents);
  q->freeEvents = NULL;
  q->freeCount = q->freeCap = 0;
  if (dev && q->hWddmCtx && dev->hasUmCallbacks && dev->umCallbacks.pfnDestroyContextCb) {
    D3DDDICB_DESTROYCONTEXT dc;
    memset(&dc, 0, sizeof(dc));
    dc.hContext = q->hWddmCtx;
    dev->umCallbacks.pfnDestroyContextCb(q->hRTQueue, &dc);
    q->hWddmCtx = NULL;
  }
  ReleaseFenceBridge(dev, q);
  if (q->vkQueue) {
    BackendQueueDestroy(q->vkQueue);
    q->vkQueue = NULL;
  }
  DeleteCriticalSection(&q->submitLock);
  q->hasFenceBridge = false;
}
static HRESULT APIENTRY D12CreateCmdQueue_0023(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATECOMMANDQUEUE_0023 *pArgs,
                                               D3D12DDI_HCOMMANDQUEUE hQueue, D3D12DDI_HRTCOMMANDQUEUE hRTQueue) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || !pArgs || !hQueue.pDrvPrivate) return E_INVALIDARG;
  const UINT validQueueMask = (UINT)(D3D12DDI_COMMAND_QUEUE_FLAG_3D | D3D12DDI_COMMAND_QUEUE_FLAG_COMPUTE | D3D12DDI_COMMAND_QUEUE_FLAG_COPY);
  if (((UINT)pArgs->QueueFlags & validQueueMask) == 0u || ((UINT)pArgs->QueueFlags & ~validQueueMask) != 0u) {
    return E_INVALIDARG;
  }
  if (((UINT)pArgs->QueueCreationFlags & ~(UINT)D3D12DDI_COMMAND_QUEUE_CREATION_FLAG_GLOBAL_REALTIME_PRIORITY) != 0u) {
    return E_INVALIDARG;
  }
  CommandQueue *q = (CommandQueue *)hQueue.pDrvPrivate;
  memset(q, 0, sizeof(*q));
  q->dev = dev;
  q->hRTQueue = hRTQueue;
  q->flags = pArgs->QueueFlags;
  q->clType = ClTypeFromQueueFlags(pArgs->QueueFlags);
  q->nodeMask = pArgs->NodeMask ? pArgs->NodeMask : 1U;
  InitializeCriticalSection(&q->submitLock);
  InitializeSRWLock(&q->lock);
  InitializeConditionVariable(&q->retiredCv);
  q->vkQueue = BackendQueueCreate(dev->vk, q->clType);
  if (!q->vkQueue) {
    DeleteCriticalSection(&q->submitLock);
    return E_FAIL;
  }
  if (dev->hasUmCallbacks && dev->umCallbacks.pfnCreateContextCb) {
    D3DDDICB_CREATECONTEXT cc;
    memset(&cc, 0, sizeof(cc));
    HRESULT hrCtx = dev->umCallbacks.pfnCreateContextCb(hRTQueue, &cc);
    if (FAILED(hrCtx)) {
      memset(&cc, 0, sizeof(cc));
      cc.NodeOrdinal = 0;
      cc.EngineAffinity = 1;
      hrCtx = dev->umCallbacks.pfnCreateContextCb(hRTQueue, &cc);
    }
    if (FAILED(hrCtx)) {
      ReleaseCmdQueue(dev, q);
      return hrCtx;
    }
    q->hWddmCtx = cc.hContext;
  }
  bool canBridge =
      q->hWddmCtx != NULL && dev->hasKtCallbacks && dev->ktCallbacks.pfnCreateSynchronizationObject2Cb != NULL &&
      dev->ktCallbacks.pfnDestroySynchronizationObjectCb != NULL && dev->ktCallbacks.pfnSignalSynchronizationObjectFromGpu2Cb != NULL &&
      dev->ktCallbacks.pfnWaitForSynchronizationObjectFromGpuCb != NULL && dev->ktCallbacks.pfnSignalSynchronizationObjectFromCpuCb != NULL;
  if (canBridge) {
    q->execFence = BackendFenceCreate(dev->vk, 0ULL);
    q->admitFence = BackendFenceCreate(dev->vk, 0ULL);
    D3DDDICB_CREATESYNCHRONIZATIONOBJECT2 fobj;
    memset(&fobj, 0, sizeof(fobj));
    fobj.Info.Type = D3DDDI_MONITORED_FENCE;
    fobj.Info.MonitoredFence.InitialFenceValue = 0ULL;
    HRESULT hrF =
        (q->execFence && q->admitFence) ? dev->ktCallbacks.pfnCreateSynchronizationObject2Cb(dev->hRTDevice.handle, &fobj) : E_OUTOFMEMORY;
    if (SUCCEEDED(hrF)) {
      q->doneFence = fobj.hSyncObject;
      q->wakeEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
      q->doneEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
      if (q->wakeEvent && q->doneEvent) {
        q->workerThread = CreateThread(NULL, 0, QueueWorker, q, 0, NULL);
      }
    }
    q->hasFenceBridge = q->workerThread != NULL;
    if (!q->hasFenceBridge) ReleaseFenceBridge(dev, q);
  }
  if (q->clType == CL_TYPE_DIRECT) {
    EnterCriticalSection(&dev->lock);
    q->next = dev->direct;
    dev->direct = q;
    LeaveCriticalSection(&dev->lock);
  }
  return S_OK;
}
static VOID APIENTRY D12DestroyCmdQueue_0023(D3D12DDI_HDEVICE hDev, D3D12DDI_HCOMMANDQUEUE hQueue) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  CommandQueue *q = (CommandQueue *)hQueue.pDrvPrivate;
  if (!q) return;
  if (q->clType == CL_TYPE_DIRECT) {
    EnterCriticalSection(&dev->lock);
    CommandQueue **it = &dev->direct;
    while (*it && *it != q) it = &(*it)->next;
    if (*it) *it = q->next;
    LeaveCriticalSection(&dev->lock);
  }
  ReleaseCmdQueue(dev, q);
}
static SIZE_T APIENTRY D12CalcCmdQueueSize_0050(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATECOMMANDQUEUE_0050 *) { return sizeof(CommandQueue); }
static HRESULT APIENTRY D12CreateCmdQueue_0050(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATECOMMANDQUEUE_0050 *pArgs,
                                               D3D12DDI_HCOMMANDQUEUE hQueue, D3D12DDI_HRTCOMMANDQUEUE hRTQueue) {
  if (!pArgs) return E_INVALIDARG;
  if (pArgs->SchedulingGroup.pDrvPrivate) return E_NOTIMPL;
  D3D12DDIARG_CREATECOMMANDQUEUE_0023 legacyArgs;
  memset(&legacyArgs, 0, sizeof(legacyArgs));
  legacyArgs.QueueFlags = pArgs->QueueFlags;
  legacyArgs.NodeMask = pArgs->NodeMask;
  legacyArgs.QueueCreationFlags = pArgs->QueueCreationFlags;
  return D12CreateCmdQueue_0023(hDev, &legacyArgs, hQueue, hRTQueue);
}
static SIZE_T APIENTRY D12CalcCmdPoolSize_0040(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_COMMAND_POOL_0040 *) { return sizeof(CommandPool); }
static HRESULT APIENTRY D12CreateCmdPool_0040(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_COMMAND_POOL_0040 *,
                                              D3D12DDI_HCOMMANDPOOL_0040 hPool) {
  if (!hPool.pDrvPrivate) return E_INVALIDARG;
  CommandPool *p = (CommandPool *)hPool.pDrvPrivate;
  memset(p, 0, sizeof(*p));
  p->dev = (Device *)hDev.pDrvPrivate;
  return S_OK;
}
static VOID APIENTRY D12DestroyCmdPool_0040(D3D12DDI_HDEVICE, D3D12DDI_HCOMMANDPOOL_0040 hPool) {
  CommandPool *p = (CommandPool *)hPool.pDrvPrivate;
  if (!p) return;
  for (int i = 0; i < 4; i++) {
    if (p->allocs[i]) {
      BackendAllocatorDestroy(p->allocs[i]);
      p->allocs[i] = NULL;
    }
  }
}
static VOID APIENTRY D12ResetCmdPool_0040(D3D12DDI_HDEVICE, D3D12DDI_HCOMMANDPOOL_0040 hPool) {
  CommandPool *p = (CommandPool *)hPool.pDrvPrivate;
  if (!p) return;
  for (int i = 0; i < 4; i++) {
    if (p->allocs[i] && p->dev && p->dev->vk) BackendAllocatorReset(p->dev->vk, p->allocs[i]);
  }
}
static SIZE_T APIENTRY D12CalcCmdRecorderSize_0040(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_COMMAND_RECORDER_0040 *) {
  return sizeof(CommandRecorder);
}
static HRESULT APIENTRY D12CreateCmdRecorder_0040(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_COMMAND_RECORDER_0040 *pArgs,
                                                  D3D12DDI_HCOMMANDRECORDER_0040 hRec) {
  if (!hRec.pDrvPrivate) return E_INVALIDARG;
  CommandRecorder *r = (CommandRecorder *)hRec.pDrvPrivate;
  memset(r, 0, sizeof(*r));
  r->dev = (Device *)hDev.pDrvPrivate;
  r->queueFlags = pArgs ? pArgs->QueueFlags : D3D12DDI_COMMAND_QUEUE_FLAG_NONE;
  return S_OK;
}
static VOID APIENTRY D12DestroyCmdRecorder_0040(D3D12DDI_HDEVICE, D3D12DDI_HCOMMANDRECORDER_0040) {}
static VOID APIENTRY D12SetCmdPoolTarget_0040(D3D12DDI_HDEVICE, D3D12DDI_HCOMMANDRECORDER_0040 hRec, D3D12DDI_HCOMMANDPOOL_0040 hPool) {
  CommandRecorder *r = (CommandRecorder *)hRec.pDrvPrivate;
  if (r) r->pool = (CommandPool *)hPool.pDrvPrivate;
}
static SIZE_T APIENTRY D12CalcCmdListSize_0040(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_COMMAND_LIST_0040 *) { return sizeof(CommandList); }
static HRESULT APIENTRY D12CreateCmdList_0040(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_COMMAND_LIST_0040 *pArgs, D3D12DDI_HCOMMANDLIST hCl,
                                              D3D12DDI_HRTCOMMANDLIST hRTCl) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || !pArgs || !hCl.pDrvPrivate) return E_INVALIDARG;
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  memset(cl, 0, sizeof(*cl));
  cl->dev = dev;
  cl->hRTCommandList = hRTCl;
  cl->type = pArgs->Type;
  cl->clType = ClTypeFromDdi(pArgs->Type, pArgs->QueueFlags);
  cl->closed = true;
  cl->vkCl = BackendCmdListCreate(dev->vk, cl->clType);
  if (!cl->vkCl) return E_FAIL;
  if (dev->hasUmCallbacks && dev->umCallbacks.pfnSetCommandListDDITableCb && dev->adapter)
    dev->umCallbacks.pfnSetCommandListDDITableCb(hRTCl, dev->adapter->clTables[0]);
  return S_OK;
}
static VOID APIENTRY D12DestroyCmdList(D3D12DDI_HDEVICE, D3D12DDI_HCOMMANDLIST hCl) {
  CommandList *cl = (CommandList *)hCl.pDrvPrivate;
  if (!cl) return;
  if (cl->vkCl) {
    BackendCmdListDestroy(cl->vkCl);
    cl->vkCl = NULL;
  }
  if (cl->fallbackAlloc) {
    BackendAllocatorDestroy(cl->fallbackAlloc);
    cl->fallbackAlloc = NULL;
  }
}
static SIZE_T APIENTRY D12CalcFenceSize(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_FENCE *) { return sizeof(Fence); }
static HRESULT APIENTRY D12CreateFence(D3D12DDI_HDEVICE hDev, D3D12DDI_HFENCE hFence, const D3D12DDIARG_CREATE_FENCE *pArgs) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  Fence *f = (Fence *)hFence.pDrvPrivate;
  if (!dev || !dev->vk || !f || !pArgs) return E_INVALIDARG;
  memset(f, 0, sizeof(*f));
  f->dev = dev;
  f->vkFence = BackendFenceCreate(dev->vk, 0);
  return f->vkFence ? S_OK : E_FAIL;
}
static VOID APIENTRY D12DestroyFence(D3D12DDI_HDEVICE, D3D12DDI_HFENCE hFence) {
  Fence *f = (Fence *)hFence.pDrvPrivate;
  if (f && f->vkFence) {
    BackendFenceDestroy(f->vkFence);
    f->vkFence = NULL;
  }
}
static SIZE_T APIENTRY D12CalcDescHeapSize(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_DESCRIPTOR_HEAP_0001 *) { return sizeof(DescriptorHeap); }
static HRESULT APIENTRY D12CreateDescHeap(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_DESCRIPTOR_HEAP_0001 *pArgs,
                                          D3D12DDI_HDESCRIPTORHEAP hHeap) {
  int32_t error = E_FAIL;
  Device *dev = (Device *)hDev.pDrvPrivate;
  DescriptorHeap *dh = (DescriptorHeap *)hHeap.pDrvPrivate;
  if (!dev || !dev->vk || !dh || !pArgs) return E_INVALIDARG;
  memset(dh, 0, sizeof(*dh));
  dh->dev = dev;
  dh->type = pArgs->Type;
  dh->numDescriptors = pArgs->NumDescriptors;
  uint32_t shaderVis = (pArgs->Flags & D3D12DDI_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) ? 1u : 0u;
  dh->vkHeap = BackendDescHeapCreate(dev->vk, (uint32_t)pArgs->Type, dh->numDescriptors, shaderVis, &dh->cpuStart, &dh->gpuStart, &error);
  if (dh->vkHeap && !shaderVis && dh->gpuStart == 0ULL) {
    dh->gpuStart = (1ULL << 62) | dh->cpuStart;
  }
  return dh->vkHeap ? S_OK : error;
}
static VOID APIENTRY D12DestroyDescHeap(D3D12DDI_HDEVICE, D3D12DDI_HDESCRIPTORHEAP hHeap) {
  DescriptorHeap *dh = (DescriptorHeap *)hHeap.pDrvPrivate;
  if (dh && dh->vkHeap) {
    BackendDescHeapDestroy(dh->vkHeap);
    dh->vkHeap = NULL;
  }
}
static UINT APIENTRY D12GetDescSize(D3D12DDI_HDEVICE hDev, D3D12DDI_DESCRIPTOR_HEAP_TYPE t) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  UINT sz = (dev && dev->vk) ? BackendGetDescIncrement(dev->vk, (uint32_t)t) : 64U;
  return sz;
}
static D3D12DDI_CPU_DESCRIPTOR_HANDLE APIENTRY D12GetCpuDescStart(D3D12DDI_HDEVICE, D3D12DDI_HDESCRIPTORHEAP hHeap) {
  DescriptorHeap *dh = (DescriptorHeap *)hHeap.pDrvPrivate;
  D3D12DDI_CPU_DESCRIPTOR_HANDLE h;
  h.ptr = dh ? (SIZE_T)(uintptr_t)dh->cpuStart : 0;
  return h;
}
static D3D12DDI_GPU_DESCRIPTOR_HANDLE APIENTRY D12GetGpuDescStart(D3D12DDI_HDEVICE, D3D12DDI_HDESCRIPTORHEAP hHeap) {
  DescriptorHeap *dh = (DescriptorHeap *)hHeap.pDrvPrivate;
  D3D12DDI_GPU_DESCRIPTOR_HANDLE h;
  h.ptr = dh ? dh->gpuStart : 0ULL;
  return h;
}
static VOID APIENTRY D12CreateCbv(D3D12DDI_HDEVICE hDev, const D3D12DDI_CONSTANT_BUFFER_VIEW_DESC *pArgs, D3D12DDI_CPU_DESCRIPTOR_HANDLE dst) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || !dst.ptr) return;
  if (pArgs) BackendCreateCbv(dev->vk, pArgs->BufferLocation, pArgs->SizeInBytes, (uint64_t)(uintptr_t)dst.ptr);
  else BackendCreateCbv(dev->vk, 0ULL, 0u, (uint64_t)(uintptr_t)dst.ptr);
}
static void ResolveViewArray(const Resource *r, UINT firstSlice, UINT rawSize, bool isCube, uint32_t *outSize, uint32_t *outIsArray) {
  uint32_t resDepth = (r && r->depthOrArray > 0u) ? (uint32_t)r->depthOrArray : (isCube ? 6u : 1u);
  uint32_t resolved = rawSize;
  if (resolved == 0xFFFFFFFFu && r != NULL) {
    if (isCube) {
      resolved = (resDepth > firstSlice) ? ((resDepth - firstSlice) / 6u) : 1u;
      if (resolved == 0u) resolved = 1u;
    } else {
      resolved = (resDepth > firstSlice) ? (resDepth - firstSlice) : 1u;
    }
  }
  uint32_t isArr = isCube ? (((r && r->depthOrArray > 6u) || firstSlice > 0u || rawSize > 1u) ? 1u : 0u)
                          : (((r && r->depthOrArray > 1u) || firstSlice > 0u || rawSize > 1u) ? 1u : 0u);
  if (outSize) *outSize = resolved;
  if (outIsArray) *outIsArray = isArr;
}
static VOID APIENTRY D12CreateSrv(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_SHADER_RESOURCE_VIEW_0002 *pArgs,
                                  D3D12DDI_CPU_DESCRIPTOR_HANDLE dst) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || !pArgs || !dst.ptr) return;
  Resource *r = (Resource *)pArgs->hDrvResource.pDrvPrivate;
  SrvDesc d;
  memset(&d, 0, sizeof(d));
  d.format = (uint32_t)pArgs->Format;
  d.ddiDim = (uint32_t)pArgs->ResourceDimension;
  d.shader4Mapping = pArgs->Shader4ComponentMapping;
  if (pArgs->ResourceDimension != D3D12DDI_RD_BUFFER && TextureStorageFormat(pArgs->Format) != pArgs->Format) {
    d.format = TextureStorageFormat(pArgs->Format);
    for (UINT shift = 0; shift < 12; shift += 3) {
      if (((d.shader4Mapping >> shift) & 7U) == 3U)
        d.shader4Mapping = (d.shader4Mapping & ~(7U << shift)) | (5U << shift);
    }
  }
  d.isMultisample = (r && r->sampleCount > 1u) ? 1u : 0u;
  switch (pArgs->ResourceDimension) {
  case D3D12DDI_RD_BUFFER:
    d.firstElement = pArgs->Buffer.FirstElement;
    d.numElements = pArgs->Buffer.NumElements;
    d.structStride = pArgs->Buffer.StructureByteStride;
    d.bufFlags = (uint32_t)pArgs->Buffer.Flags;
    break;
  case D3D12DDI_RD_TEXTURE1D:
    d.mostDetailedMip = pArgs->Tex1D.MostDetailedMip;
    d.mipLevels = pArgs->Tex1D.MipLevels;
    d.firstArraySlice = pArgs->Tex1D.FirstArraySlice;
    d.minLODClamp = pArgs->Tex1D.ResourceMinLODClamp;
    ResolveViewArray(r, pArgs->Tex1D.FirstArraySlice, pArgs->Tex1D.ArraySize, false, &d.arraySize, &d.isArray);
    break;
  case D3D12DDI_RD_TEXTURE2D:
    d.mostDetailedMip = pArgs->Tex2D.MostDetailedMip;
    d.mipLevels = pArgs->Tex2D.MipLevels;
    d.firstArraySlice = pArgs->Tex2D.FirstArraySlice;
    d.planeSlice = pArgs->Tex2D.PlaneSlice;
    d.minLODClamp = pArgs->Tex2D.ResourceMinLODClamp;
    ResolveViewArray(r, pArgs->Tex2D.FirstArraySlice, pArgs->Tex2D.ArraySize, false, &d.arraySize, &d.isArray);
    break;
  case D3D12DDI_RD_TEXTURE3D:
    d.mostDetailedMip = pArgs->Tex3D.MostDetailedMip;
    d.mipLevels = pArgs->Tex3D.MipLevels;
    d.minLODClamp = pArgs->Tex3D.ResourceMinLODClamp;
    break;
  case D3D12DDI_RD_TEXTURECUBE:
    d.mostDetailedMip = pArgs->TexCube.MostDetailedMip;
    d.mipLevels = pArgs->TexCube.MipLevels;
    d.firstArraySlice = pArgs->TexCube.First2DArrayFace;
    d.minLODClamp = pArgs->TexCube.ResourceMinLODClamp;
    ResolveViewArray(r, pArgs->TexCube.First2DArrayFace, pArgs->TexCube.NumCubes, true, &d.arraySize, &d.isArray);
    break;
  default:
    SetDeviceError(dev, E_INVALIDARG);
    return;
  }
  BackendCreateSrv(dev->vk, r ? r->vkRes : NULL, &d, (uint64_t)(uintptr_t)dst.ptr);
}
static VOID APIENTRY D12CreateUav(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_UNORDERED_ACCESS_VIEW_0002 *pArgs,
                                  D3D12DDI_CPU_DESCRIPTOR_HANDLE dst) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || !pArgs || !dst.ptr) return;
  Resource *r = (Resource *)pArgs->hDrvResource.pDrvPrivate;
  UavDesc d;
  memset(&d, 0, sizeof(d));
  d.format = pArgs->ResourceDimension == D3D12DDI_RD_BUFFER ? pArgs->Format : TextureStorageFormat(pArgs->Format);
  d.ddiDim = (uint32_t)pArgs->ResourceDimension;
  switch (pArgs->ResourceDimension) {
  case D3D12DDI_RD_BUFFER: {
    Resource *cnt = (Resource *)pArgs->Buffer.hDrvCounterResource.pDrvPrivate;
    d.counterRes = cnt ? cnt->vkRes : NULL;
    d.firstElement = pArgs->Buffer.FirstElement;
    d.numElements = pArgs->Buffer.NumElements;
    d.structStride = pArgs->Buffer.StructureByteStride;
    d.counterOffsetBytes = pArgs->Buffer.CounterOffsetInBytes;
    d.bufFlags = (uint32_t)pArgs->Buffer.Flags;
    break;
  }
  case D3D12DDI_RD_TEXTURE1D:
    d.mipSlice = pArgs->Tex1D.MipSlice;
    d.firstArrayOrW = pArgs->Tex1D.FirstArraySlice;
    ResolveViewArray(r, pArgs->Tex1D.FirstArraySlice, pArgs->Tex1D.ArraySize, false, &d.arrayOrWSize, &d.isArray);
    break;
  case D3D12DDI_RD_TEXTURE2D:
    d.mipSlice = pArgs->Tex2D.MipSlice;
    d.firstArrayOrW = pArgs->Tex2D.FirstArraySlice;
    d.planeSlice = pArgs->Tex2D.PlaneSlice;
    ResolveViewArray(r, pArgs->Tex2D.FirstArraySlice, pArgs->Tex2D.ArraySize, false, &d.arrayOrWSize, &d.isArray);
    break;
  case D3D12DDI_RD_TEXTURE3D:
    d.mipSlice = pArgs->Tex3D.MipSlice;
    d.firstArrayOrW = pArgs->Tex3D.FirstW;
    d.arrayOrWSize = pArgs->Tex3D.WSize;
    break;
  default:
    SetDeviceError(dev, E_INVALIDARG);
    return;
  }
  BackendCreateUav(dev->vk, r ? r->vkRes : NULL, &d, (uint64_t)(uintptr_t)dst.ptr);
}
static VOID APIENTRY D12CreateRtv(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_RENDER_TARGET_VIEW_0002 *pArgs,
                                  D3D12DDI_CPU_DESCRIPTOR_HANDLE dst) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || !pArgs || !dst.ptr) return;
  Resource *r = (Resource *)pArgs->hDrvResource.pDrvPrivate;
  RtvDesc d;
  memset(&d, 0, sizeof(d));
  d.format = pArgs->ResourceDimension == D3D12DDI_RD_BUFFER ? pArgs->Format : TextureStorageFormat(pArgs->Format);
  d.ddiDim = (uint32_t)pArgs->ResourceDimension;
  d.isMultisample = (r && r->sampleCount > 1u) ? 1u : 0u;
  switch (pArgs->ResourceDimension) {
  case D3D12DDI_RD_BUFFER:
    d.firstElement = pArgs->Buffer.FirstElement;
    d.numElements = pArgs->Buffer.NumElements;
    break;
  case D3D12DDI_RD_TEXTURE1D:
    d.mipSlice = pArgs->Tex1D.MipSlice;
    d.firstArrayOrW = pArgs->Tex1D.FirstArraySlice;
    ResolveViewArray(r, pArgs->Tex1D.FirstArraySlice, pArgs->Tex1D.ArraySize, false, &d.arrayOrWSize, &d.isArray);
    break;
  case D3D12DDI_RD_TEXTURE2D:
    d.mipSlice = pArgs->Tex2D.MipSlice;
    d.firstArrayOrW = pArgs->Tex2D.FirstArraySlice;
    d.planeSlice = pArgs->Tex2D.PlaneSlice;
    ResolveViewArray(r, pArgs->Tex2D.FirstArraySlice, pArgs->Tex2D.ArraySize, false, &d.arrayOrWSize, &d.isArray);
    break;
  case D3D12DDI_RD_TEXTURE3D:
    d.mipSlice = pArgs->Tex3D.MipSlice;
    d.firstArrayOrW = pArgs->Tex3D.FirstW;
    d.arrayOrWSize = pArgs->Tex3D.WSize;
    break;
  case D3D12DDI_RD_TEXTURECUBE:
    d.mipSlice = pArgs->TexCube.MipSlice;
    d.firstArrayOrW = pArgs->TexCube.FirstArraySlice;
    ResolveViewArray(r, pArgs->TexCube.FirstArraySlice, pArgs->TexCube.ArraySize, false, &d.arrayOrWSize, NULL);
    d.isArray = 1u;
    break;
  default:
    SetDeviceError(dev, E_INVALIDARG);
    return;
  }
  BackendCreateRtv(dev->vk, r ? r->vkRes : NULL, &d, (uint64_t)(uintptr_t)dst.ptr);
}
static VOID APIENTRY D12CreateDsv(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_DEPTH_STENCIL_VIEW *pArgs, D3D12DDI_CPU_DESCRIPTOR_HANDLE dst) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || !pArgs || !dst.ptr) return;
  Resource *r = (Resource *)pArgs->hDrvResource.pDrvPrivate;
  DsvDesc d;
  memset(&d, 0, sizeof(d));
  d.format = (uint32_t)pArgs->Format;
  d.ddiDim = (uint32_t)pArgs->ResourceDimension;
  d.flags = (uint32_t)(pArgs->Flags & 0x3u);
  d.isMultisample = (r && r->sampleCount > 1u) ? 1u : 0u;
  switch (pArgs->ResourceDimension) {
  case D3D12DDI_RD_TEXTURE1D:
    d.mipSlice = pArgs->Tex1D.MipSlice;
    d.firstArraySlice = pArgs->Tex1D.FirstArraySlice;
    ResolveViewArray(r, pArgs->Tex1D.FirstArraySlice, pArgs->Tex1D.ArraySize, false, &d.arraySize, &d.isArray);
    break;
  case D3D12DDI_RD_TEXTURE2D:
    d.mipSlice = pArgs->Tex2D.MipSlice;
    d.firstArraySlice = pArgs->Tex2D.FirstArraySlice;
    ResolveViewArray(r, pArgs->Tex2D.FirstArraySlice, pArgs->Tex2D.ArraySize, false, &d.arraySize, &d.isArray);
    break;
  case D3D12DDI_RD_TEXTURECUBE:
    d.mipSlice = pArgs->TexCube.MipSlice;
    d.firstArraySlice = pArgs->TexCube.FirstArraySlice;
    ResolveViewArray(r, pArgs->TexCube.FirstArraySlice, pArgs->TexCube.ArraySize, false, &d.arraySize, NULL);
    d.isArray = 1u;
    break;
  default:
    SetDeviceError(dev, E_INVALIDARG);
    return;
  }
  BackendCreateDsv(dev->vk, r ? r->vkRes : NULL, &d, (uint64_t)(uintptr_t)dst.ptr);
}
template<bool extended, typename Args>
static void CreateSampler(D3D12DDI_HDEVICE hDev, const Args *pArgs, D3D12DDI_CPU_DESCRIPTOR_HANDLE dst) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || !dst.ptr) return;
  if (!pArgs || !pArgs->pSamplerDesc) {
    SetDeviceError(dev, E_INVALIDARG);
    return;
  }
  const auto *s = pArgs->pSamplerDesc;
  SamplerDesc d{};
  d.filter = (uint32_t)s->Filter;
  d.addressU = (uint32_t)s->AddressU;
  d.addressV = (uint32_t)s->AddressV;
  d.addressW = (uint32_t)s->AddressW;
  d.mipLODBias = s->MipLODBias;
  d.maxAnisotropy = s->MaxAnisotropy;
  d.comparisonFunc = (uint32_t)s->ComparisonFunc;
  if constexpr (extended) {
    memcpy(d.borderColor, s->UintBorderColor, sizeof(d.borderColor));
    d.flags = (uint32_t)s->Flags;
  } else memcpy(d.borderColor, s->BorderColor, sizeof(d.borderColor));
  d.minLOD = s->MinLOD;
  d.maxLOD = s->MaxLOD;
  BackendCreateSampler(dev->vk, &d, (uint64_t)(uintptr_t)dst.ptr, extended);
}
static VOID APIENTRY D12CreateSampler(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_SAMPLER *pArgs, D3D12DDI_CPU_DESCRIPTOR_HANDLE dst) {
  CreateSampler<false>(hDev, pArgs, dst);
}
static VOID APIENTRY D12CreateSampler_0096(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_SAMPLER_0096 *pArgs,
                                           D3D12DDI_CPU_DESCRIPTOR_HANDLE dst) {
  CreateSampler<true>(hDev, pArgs, dst);
}
static VOID APIENTRY D12CopyDescriptors(D3D12DDI_HDEVICE hDev, UINT NumDst, const D3D12DDI_CPU_DESCRIPTOR_HANDLE *pDstStarts, const UINT *pDstSizes,
                                        UINT NumSrc, const D3D12DDI_CPU_DESCRIPTOR_HANDLE *pSrcStarts, const UINT *pSrcSizes,
                                        D3D12DDI_DESCRIPTOR_HEAP_TYPE Type) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (!dev || !dev->vk || NumDst == 0 || NumSrc == 0 || !pDstStarts || !pSrcStarts) return;
  uint64_t stackDst[16], stackSrc[16];
  uint64_t *dArr = (NumDst <= 16U) ? stackDst : (uint64_t *)calloc(NumDst, sizeof(uint64_t));
  uint64_t *sArr = (NumSrc <= 16U) ? stackSrc : (uint64_t *)calloc(NumSrc, sizeof(uint64_t));
  if (dArr && sArr) {
    for (UINT i = 0; i < NumDst; i++)
      dArr[i] = (uint64_t)(uintptr_t)pDstStarts[i].ptr;
    for (UINT i = 0; i < NumSrc; i++)
      sArr[i] = (uint64_t)(uintptr_t)pSrcStarts[i].ptr;
    BackendCopyDescriptors(dev->vk, NumDst, dArr, pDstSizes, NumSrc, sArr, pSrcSizes, (uint32_t)Type);
  } else {
    SetDeviceError(dev, E_OUTOFMEMORY);
  }
  if (dArr && dArr != stackDst) free(dArr);
  if (sArr && sArr != stackSrc) free(sArr);
}
static VOID APIENTRY D12CopyDescriptorsSimple(D3D12DDI_HDEVICE hDev, UINT NumDesc, D3D12DDI_CPU_DESCRIPTOR_HANDLE DstStart,
                                              D3D12DDI_CPU_DESCRIPTOR_HANDLE SrcStart, D3D12DDI_DESCRIPTOR_HEAP_TYPE Type) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (dev && dev->vk && NumDesc > 0 && DstStart.ptr && SrcStart.ptr) {
    BackendCopyDescriptorsSimple(dev->vk, NumDesc, (uint64_t)(uintptr_t)DstStart.ptr, (uint64_t)(uintptr_t)SrcStart.ptr, (uint32_t)Type);
  }
}
static HRESULT APIENTRY D12MapHeap(D3D12DDI_HDEVICE hDev, D3D12DDI_HHEAP hHeap, VOID **ppData) {
  int32_t error = E_FAIL;
  Device *dev = (Device *)hDev.pDrvPrivate;
  Heap *hp = (Heap *)hHeap.pDrvPrivate;
  if (!dev || !dev->vk || !hp || !ppData) return E_INVALIDARG;
  *ppData = NULL;
  if (!hp->spanBuf && !hp->committedRes && hp->vkHeap) {
    ResourceDesc bd;
    memset(&bd, 0, sizeof(bd));
    bd.dimension = 1u;
    bd.width = hp->byteSize ? hp->byteSize : 65536ULL;
    bd.height = 1u;
    bd.depthOrArray = 1u;
    bd.mipLevels = 1u;
    bd.sampleCount = 1u;
    bd.layout = 1u;
    if (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_COMBINE) bd.initialState = D12_STATE_GENERIC_READ;
    else if (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_BACK) bd.initialState = D12_STATE_COPY_DEST;
    else bd.initialState = D12_STATE_COMMON;
    hp->spanBuf = BackendResCreatePlaced(dev->vk, hp->vkHeap, 0ULL, &bd, NULL, &error);
    if (!hp->spanBuf) {
      void *hPtr = BackendHeapGetCpuPtr(hp->vkHeap);
      if (hPtr) {
        *ppData = hPtr;
        return S_OK;
      }
      return error;
    }
  }
  if (hp->committedRes && hp->committedRes->vkRes && hp->committedRes->type != D3D12DDI_RT_BUFFER && !hp->spanBuf) {
    if (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_NOT_AVAILABLE) {
      *ppData = NULL;
      return S_OK;
    }
    void *cpuPtr = BackendResAcquireCpuPtr(hp->committedRes->vkRes);
    if (cpuPtr) {
      AcquireSRWLockExclusive(&dev->mappedTexLock);
      hp->cpuWriteDirty = true;
      hp->pendingGpuWrite = false;
      if (!hp->cpuTexMapped) {
        hp->cpuTexMapped = true;
        hp->mappedNext = dev->mappedTextures;
        dev->mappedTextures = hp;
      }
      ReleaseSRWLockExclusive(&dev->mappedTexLock);
      (void)BackendResMap(hp->committedRes->vkRes, 0, NULL);
      *ppData = cpuPtr;
      return S_OK;
    }
    *ppData = NULL;
    return S_OK;
  }
  void *ptr = NULL;
  BackendResource *mapTarget = hp->spanBuf ? hp->spanBuf : (hp->committedRes ? hp->committedRes->vkRes : NULL);
  if (mapTarget) {
    if (BackendResMap(mapTarget, 0, &ptr) != 0 || !ptr) ptr = BackendResGetCpuPtr(mapTarget);
  }
  if (!ptr && hp->vkHeap) ptr = BackendHeapGetCpuPtr(hp->vkHeap);
  *ppData = ptr;
  return (ptr != NULL) ? S_OK : E_OUTOFMEMORY;
}
static VOID APIENTRY D12UnmapHeap(D3D12DDI_HDEVICE hDev, D3D12DDI_HHEAP hHeap) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  Heap *hp = (Heap *)hHeap.pDrvPrivate;
  if (!hp) return;
  if (hp->committedRes && hp->committedRes->vkRes && hp->committedRes->type != D3D12DDI_RT_BUFFER && !hp->spanBuf) {
    bool shouldFlush = false;
    bool wasMapped = UntrackMappedTexture(dev, hp, &shouldFlush);
    if (wasMapped) {
      if (shouldFlush) {
        int rc = BackendResFlushCpuWrites(hp->committedRes->vkRes);
        if (rc != 0) SetDeviceError(dev, E_FAIL);
      }
      BackendResUnmap(hp->committedRes->vkRes, 0);
    }
    return;
  }
  BackendResource *mapTarget = hp->spanBuf ? hp->spanBuf : (hp->committedRes ? hp->committedRes->vkRes : NULL);
  if (mapTarget) BackendResUnmap(mapTarget, 0);
}
static D3D12DDI_HEAP_AND_RESOURCE_SIZES APIENTRY D12CalcHeapResSizes_0030(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATEHEAP_0001 *pHeap,
                                                                          const D3D12DDIARG_CREATERESOURCE_0003 *pRes,
                                                                          D3D12DDI_HPROTECTEDRESOURCESESSION_0030) {
  D3D12DDI_HEAP_AND_RESOURCE_SIZES s;
  s.Heap = pHeap ? sizeof(Heap) : 0;
  s.Resource = pRes ? sizeof(Resource) : 0;
  return s;
}
static HRESULT APIENTRY D12CreateHeapAndResource_0030(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATEHEAP_0001 *pHeapArgs, D3D12DDI_HHEAP hHeap,
                                                      D3D12DDI_HRTRESOURCE hRTRes, const D3D12DDIARG_CREATERESOURCE_0003 *pResArgs,
                                                      const D3D12DDI_CLEAR_VALUES *pClear, D3D12DDI_HPROTECTEDRESOURCESESSION_0030 hProt,
                                                      D3D12DDI_HRESOURCE hRes) {
  int32_t error = E_FAIL;
  Device *dev = (Device *)hDev.pDrvPrivate;
  Heap *hp = (Heap *)hHeap.pDrvPrivate;
  Resource *res = (Resource *)hRes.pDrvPrivate;
  if (!dev || !dev->vk) return E_INVALIDARG;
  if (hProt.pDrvPrivate) return E_NOTIMPL;
  UINT pitch = 0;
  UINT64 resBytes = CalcResBytes(pResArgs, &pitch);
  ResourceDesc rd;
  ClearValue cv;
  if (pResArgs) FillResDesc(&rd, pResArgs);
  FillClearValue(&cv, pClear);
  if ((pHeapArgs && !hp) || (pResArgs && !res)) return S_OK;
  if (pHeapArgs) {
    memset(hp, 0, sizeof(*hp));
    hp->dev = dev;
    hp->byteSize = (pHeapArgs->ByteSize == 0ULL || pHeapArgs->ByteSize == UINT64_MAX) ? (pResArgs ? resBytes : 65536ULL) : pHeapArgs->ByteSize;
    hp->pool = pHeapArgs->MemoryPool;
    hp->cpuProp = pHeapArgs->CPUPageProperty;
    hp->flags = pHeapArgs->Flags;
  }
  if (pResArgs) {
    memset(res, 0, sizeof(*res));
    res->dev = dev;
    res->hRTResource = hRTRes;
    res->type = pResArgs->ResourceType;
    res->origLayout = pResArgs->Layout;
    res->width = pResArgs->Width;
    res->height = pResArgs->Height ? pResArgs->Height : 1U;
    res->depthOrArray = pResArgs->DepthOrArraySize ? pResArgs->DepthOrArraySize : 1U;
    res->mipLevels = pResArgs->MipLevels ? pResArgs->MipLevels : 1U;
    res->sampleCount = pResArgs->SampleDesc.Count ? pResArgs->SampleDesc.Count : 1U;
    res->format = pResArgs->Format;
    res->rowPitch = pitch;
    res->totalBytes = resBytes;
    res->state = pResArgs->InitialResourceState;
  }
  if (pHeapArgs && !pResArgs) {
    HeapDesc hd;
    FillHeapDesc(&hd, pHeapArgs, hp->byteSize);
    hp->vkHeap = BackendHeapCreate(dev->vk, &hd, &error);
    if (!hp->vkHeap) {
      memset(hp, 0, sizeof(*hp));
      return error;
    }
    if (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_BACK) InterlockedIncrement(&dev->readbackHeapCount);
    return S_OK;
  }
  if (pHeapArgs) {
    bool isPrimary = (pHeapArgs->Flags & D3D12DDI_HEAP_FLAG_PRIMARY) != 0;
    res->heap = hp;
    hp->committedRes = res;
    if (isPrimary || (hRTRes.handle && IsShareableTexture(pHeapArgs, &rd))) return CreateLinearExternalRes(dev, res, hRTRes.handle, &rd, isPrimary);
    HeapDesc hd;
    FillHeapDesc(&hd, pHeapArgs, hp->byteSize);
    if (pResArgs->ResourceType == D3D12DDI_RT_BUFFER) {
      UINT64 heapBytes = pHeapArgs->ByteSize;
      UINT64 heapAlign = pHeapArgs->Alignment;
      if (heapBytes == 0ULL || heapBytes == UINT64_MAX) {
        uint64_t infoSz = 0ULL, infoAlign = 0ULL;
        BackendDeviceGetResAllocInfo(dev->vk, &rd, &infoSz, &infoAlign);
        if (infoSz == 0ULL || infoSz == UINT64_MAX) {
          memset(hp, 0, sizeof(*hp));
          memset(res, 0, sizeof(*res));
          return E_INVALIDARG;
        }
        heapBytes = infoSz;
        if (infoAlign > heapAlign) heapAlign = infoAlign;
      }
      if (heapBytes < resBytes) heapBytes = resBytes;
      UINT64 alignedSz = AlignUp64(heapBytes, 65536ULL);
      if (alignedSz < 65536ULL) alignedSz = 65536ULL;
      hp->byteSize = alignedSz;
      HeapDesc hhd;
      FillHeapDesc(&hhd, pHeapArgs, alignedSz);
      if (heapAlign > hhd.alignment) hhd.alignment = heapAlign;
      hp->vkHeap = BackendHeapCreate(dev->vk, &hhd, &error);
      if (hp->vkHeap) {
        res->vkRes = BackendResCreatePlaced(dev->vk, hp->vkHeap, 0ULL, &rd, NULL, &error);
        if (!res->vkRes) {
          BackendHeapDestroy(hp->vkHeap);
          hp->vkHeap = NULL;
        }
      }
    } else {
      res->vkRes = BackendResCreateCommitted(dev->vk, &hd, &rd, &cv, &error);
    }
    if (!res->vkRes) {
      if (hp->vkHeap) {
        BackendHeapDestroy(hp->vkHeap);
        hp->vkHeap = NULL;
      }
      memset(hp, 0, sizeof(*hp));
      memset(res, 0, sizeof(*res));
      return error;
    }
    if (pResArgs->ResourceType != D3D12DDI_RT_BUFFER && (pHeapArgs->CPUPageProperty == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_COMBINE ||
                                                         pHeapArgs->CPUPageProperty == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_BACK)) {
      hp->hRTResource = hRTRes.handle;
    }
    if (hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_BACK) InterlockedIncrement(&dev->readbackHeapCount);
    return S_OK;
  }
  if (pResArgs) {
    Heap *existingHp = hp;
    Resource *parent = (Resource *)pResArgs->ReuseBufferGPUVA.BaseAddress.UMD.hResource.pDrvPrivate;
    UINT64 heapOff = (parent ? parent->heapOffset : 0ULL) + pResArgs->ReuseBufferGPUVA.BaseAddress.UMD.Offset;
    if (!existingHp && parent) {
      existingHp = parent->heap;
    }
    res->heap = existingHp;
    res->heapOffset = heapOff;
    if (existingHp && existingHp->vkHeap) {
      if (rd.dimension != 1u && !(rd.d3d12Flags & 0x400u)) {
        UINT64 defAlign = (rd.sampleCount > 1u) ? (4ULL << 20) : 65536ULL;
        if ((heapOff & (defAlign - 1ULL)) != 0ULL) {
          ResourceDesc smallRd = rd;
          smallRd.alignment = (rd.sampleCount > 1u) ? 65536ULL : 4096ULL;
          uint64_t infoSz = 0ULL, infoAlign = 0ULL;
          BackendDeviceGetResAllocInfo(dev->vk, &smallRd, &infoSz, &infoAlign);
          if (infoSz != UINT64_MAX && infoAlign == smallRd.alignment && (heapOff & (infoAlign - 1ULL)) == 0ULL) {
            rd.alignment = infoAlign;
          }
        }
      }
      res->vkRes = BackendResCreatePlaced(dev->vk, existingHp->vkHeap, heapOff, &rd, &cv, &error);
      if (!res->vkRes) {
        memset(res, 0, sizeof(*res));
        return error;
      }
      return S_OK;
    } else if (existingHp || parent) {
      memset(res, 0, sizeof(*res));
      return E_INVALIDARG;
    } else {
      res->vkRes = BackendResCreateReserved(dev->vk, &rd, &cv, &error);
      if (!res->vkRes) {
        memset(res, 0, sizeof(*res));
        return error;
      }
      return S_OK;
    }
  }
  return S_OK;
}
static D3D12DDI_RESOURCE_STATES BarrierLayoutToState(D3D12DDI_BARRIER_LAYOUT layout) {
  switch (layout) {
  case D3D12DDI_BARRIER_LAYOUT_GENERIC_READ:
  case D3D12DDI_BARRIER_LAYOUT_DIRECT_QUEUE_GENERIC_READ:
  case D3D12DDI_BARRIER_LAYOUT_COMPUTE_QUEUE_GENERIC_READ:
  case D3D12DDI_BARRIER_LAYOUT_LEGACY_DIRECT_QUEUE_GENERIC_READ_COMPUTE_QUEUE_ACCESSIBLE:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_GENERIC_READ;
  case D3D12DDI_BARRIER_LAYOUT_RENDER_TARGET:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_RENDER_TARGET;
  case D3D12DDI_BARRIER_LAYOUT_UNORDERED_ACCESS:
  case D3D12DDI_BARRIER_LAYOUT_DIRECT_QUEUE_UNORDERED_ACCESS:
  case D3D12DDI_BARRIER_LAYOUT_COMPUTE_QUEUE_UNORDERED_ACCESS:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_UNORDERED_ACCESS;
  case D3D12DDI_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_DEPTH_WRITE;
  case D3D12DDI_BARRIER_LAYOUT_DEPTH_STENCIL_READ:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_DEPTH_READ;
  case D3D12DDI_BARRIER_LAYOUT_SHADER_RESOURCE:
  case D3D12DDI_BARRIER_LAYOUT_DIRECT_QUEUE_SHADER_RESOURCE:
  case D3D12DDI_BARRIER_LAYOUT_COMPUTE_QUEUE_SHADER_RESOURCE:
  case D3D12DDI_BARRIER_LAYOUT_LEGACY_SHADER_RESOURCE:
    return (D3D12DDI_RESOURCE_STATES)(D12_STATE_PIXEL_SHADER_RES | D12_STATE_NON_PIXEL_SHADER_RES);
  case D3D12DDI_BARRIER_LAYOUT_LEGACY_PIXEL_SHADER_RESOURCE:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_PIXEL_SHADER_RES;
  case D3D12DDI_BARRIER_LAYOUT_COPY_SOURCE:
  case D3D12DDI_BARRIER_LAYOUT_DIRECT_QUEUE_COPY_SOURCE:
  case D3D12DDI_BARRIER_LAYOUT_COMPUTE_QUEUE_COPY_SOURCE:
  case D3D12DDI_BARRIER_LAYOUT_LEGACY_COPY_SOURCE:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_COPY_SOURCE;
  case D3D12DDI_BARRIER_LAYOUT_COPY_DEST:
  case D3D12DDI_BARRIER_LAYOUT_DIRECT_QUEUE_COPY_DEST:
  case D3D12DDI_BARRIER_LAYOUT_COMPUTE_QUEUE_COPY_DEST:
  case D3D12DDI_BARRIER_LAYOUT_LEGACY_COPY_DEST:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_COPY_DEST;
  case D3D12DDI_BARRIER_LAYOUT_RESOLVE_SOURCE:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_RESOLVE_SOURCE;
  case D3D12DDI_BARRIER_LAYOUT_RESOLVE_DEST:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_RESOLVE_DEST;
  default:
    return (D3D12DDI_RESOURCE_STATES)D12_STATE_COMMON;
  }
}
static void TranslateCreateRes0088(D3D12DDIARG_CREATERESOURCE_0003 *dst, const D3D12DDIARG_CREATERESOURCE_0088 *src) {
  memset(dst, 0, sizeof(*dst));
  if (!src) return;
  dst->ReuseBufferGPUVA = src->ReuseBufferGPUVA;
  dst->ResourceType = src->ResourceType;
  dst->Width = src->Width;
  dst->Height = src->Height;
  dst->DepthOrArraySize = src->DepthOrArraySize;
  dst->MipLevels = src->MipLevels;
  dst->Format = src->Format;
  dst->SampleDesc = src->SampleDesc;
  dst->Layout = src->Layout;
  dst->Flags = src->Flags;
  dst->InitialResourceState = BarrierLayoutToState(src->InitialBarrierLayout);
  dst->pRowMajorLayout = src->pRowMajorLayout;
}
static D3D12DDI_HEAP_AND_RESOURCE_SIZES APIENTRY D12CalcHeapResSizes_0088(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATEHEAP_0001 *pHeap,
                                                                          const D3D12DDIARG_CREATERESOURCE_0088 *pRes,
                                                                          D3D12DDI_HPROTECTEDRESOURCESESSION_0030 hProt) {
  D3D12DDIARG_CREATERESOURCE_0003 legacyRes;
  if (pRes) TranslateCreateRes0088(&legacyRes, pRes);
  return D12CalcHeapResSizes_0030(hDev, pHeap, pRes ? &legacyRes : NULL, hProt);
}
static HRESULT APIENTRY D12CreateHeapAndResource_0088(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATEHEAP_0001 *pHeapArgs, D3D12DDI_HHEAP hHeap,
                                                      D3D12DDI_HRTRESOURCE hRTRes, const D3D12DDIARG_CREATERESOURCE_0088 *pResArgs,
                                                      const D3D12DDI_CLEAR_VALUES *pClear, D3D12DDI_HPROTECTEDRESOURCESESSION_0030 hProt,
                                                      D3D12DDI_HRESOURCE hRes) {
  if (hProt.pDrvPrivate) {
    return E_NOTIMPL;
  }
  D3D12DDIARG_CREATERESOURCE_0003 legacyRes;
  if (pResArgs) {
    if (pResArgs->NumCastableFormats != 0 || pResArgs->SamplerFeedbackMipRegion.Width != 0 || pResArgs->SamplerFeedbackMipRegion.Height != 0 ||
        pResArgs->SamplerFeedbackMipRegion.Depth != 0) {
      return E_NOTIMPL;
    }
    TranslateCreateRes0088(&legacyRes, pResArgs);
  }
  HRESULT hr = D12CreateHeapAndResource_0030(hDev, pHeapArgs, hHeap, hRTRes, pResArgs ? &legacyRes : NULL, pClear, hProt, hRes);
  return hr;
}
static void DestroyResource(Device *d,Resource *r) {
  if (r->kmtAlloc) {
    DeviceLock lock(d);
    Resource **it=&d->residents;
    while (*it && *it!=r) it=&(*it)->nextResident;
    if (*it) *it=r->nextResident;
  }
  BackendResDestroy(r->vkRes);
  if (r->kmtOwned) ReleaseKmtAlloc(d,r->hRTResource.handle,r->kmtAlloc,r->kmtAssocWithRes);
}
static VOID APIENTRY D12DestroyHeapAndResource(D3D12DDI_HDEVICE hDev, D3D12DDI_HHEAP hHeap, D3D12DDI_HRESOURCE hRes) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  Resource *res = (Resource *)hRes.pDrvPrivate;
  Heap *hp = (Heap *)hHeap.pDrvPrivate;
  if (hp) {
    UntrackMappedTexture(dev, hp, NULL);
  }
  if (hp && hp->committedRes == res) hp->committedRes = NULL;
  if (res && res->heap && res->heap->committedRes == res) {
    if (res->heap != hp) UntrackMappedTexture(dev, res->heap, NULL);
    res->heap->committedRes = NULL;
  }
  if (res) {
    if (res->presentShadow) {
      DestroyResource(dev,res->presentShadow);
      free(res->presentShadow);
    }
    DestroyResource(dev,res);
  }
  if (hp) {
    if (dev && hp->cpuProp == D3D12DDI_CPU_PAGE_PROPERTY_WRITE_BACK) InterlockedDecrement(&dev->readbackHeapCount);
    if (hp->spanBuf) {
      BackendResDestroy(hp->spanBuf);
      hp->spanBuf = NULL;
    }
    if (hp->vkHeap) {
      BackendHeapDestroy(hp->vkHeap);
      hp->vkHeap = NULL;
    }
  }
}
static D3DKMT_HANDLE ObjectAllocation(const D3D12DDI_HANDLE_AND_TYPE &o) {
  if (o.Type == D3D12DDI_HT_0012_RESOURCE) return ResourceAllocation((Resource *)o.Handle);
  if (o.Type != D3D12DDI_HT_HEAP) return 0;
  auto *heap=(Heap *)o.Handle;
  return heap->hWddmAlloc ? heap->hWddmAlloc : ResourceAllocation(heap->committedRes);
}
template<class T, class F>
static HRESULT PageObjects(D3D12DDI_HDEVICE h, T *p, F submit) {
  auto *dev = (Device *)h.pDrvPrivate;
  if (!dev || !p || (p->NumObjects && !p->pObjects)) return E_INVALIDARG;
  if (!p->NumObjects) return S_OK;
  auto *list = (D3DKMT_HANDLE *)calloc(p->NumObjects,sizeof(D3DKMT_HANDLE));
  if (!list) return E_OUTOFMEMORY;
  HRESULT hr = S_OK;
  UINT count=0;
  for (UINT i=0;i<p->NumObjects;i++) {
    auto &o = p->pObjects[i];
    if (!o.Handle) { hr = E_INVALIDARG; break; }
    D3DKMT_HANDLE a=ObjectAllocation(o);
    if (a) { list[count++]=a; continue; }
    if (o.Type == D3D12DDI_HT_DESCRIPTOR_HEAP || o.Type == D3D12DDI_HT_QUERY_HEAP || o.Type == D3D12DDI_HT_PIPELINE_STATE) continue;
    Heap *heap=o.Type == D3D12DDI_HT_HEAP ? (Heap *)o.Handle : nullptr;
    Resource *r=heap ? heap->committedRes : o.Type == D3D12DDI_HT_0012_RESOURCE ? (Resource *)o.Handle : nullptr;
    if ((!heap || !heap->vkHeap) && (!r || !r->vkRes)) { hr=E_INVALIDARG; break; }
    if constexpr (std::is_same_v<T,D3D12DDIARG_MAKERESIDENT_0001> || std::is_same_v<T,const D3D12DDIARG_EVICT>) {
      hr=BackendResidency(heap ? heap->vkHeap : nullptr,r ? r->vkRes : nullptr,std::is_same_v<T,D3D12DDIARG_MAKERESIDENT_0001>);
      if (FAILED(hr)) break;
    }
  }
  if (SUCCEEDED(hr) && count) {
    hr=submit(dev,list,count);
    if constexpr (std::is_same_v<T,D3D12DDIARG_MAKERESIDENT_0001>) {
      if (SUCCEEDED(hr) || hr==E_PENDING) {
        DeviceLock lock(dev);
        for (UINT i=0;i<p->NumObjects;i++) {
          auto &o=p->pObjects[i];
          Resource *r=o.Type==D3D12DDI_HT_HEAP ? ((Heap *)o.Handle)->committedRes :
              o.Type==D3D12DDI_HT_0012_RESOURCE ? (Resource *)o.Handle : nullptr;
          if (r && r->kmtAlloc) r->managed=true;
        }
      }
    }
  }
  if constexpr (std::is_same_v<T,D3D12DDIARG_RECLAIMRESOURCES_0001>) {
    if ((SUCCEEDED(hr) || hr==E_PENDING) && p->pDiscarded && count<p->NumObjects)
      for (UINT i=p->NumObjects;i--;) p->pDiscarded[i]=ObjectAllocation(p->pObjects[i]) ? p->pDiscarded[--count] : FALSE;
  }
  free(list);
  return hr;
}
template<class T, class F>
static HRESULT PageIn(D3D12DDI_HDEVICE h, T *p, F submit) {
  if (!p || p->NumAdapters != 1 || !p->pRTPagingQueue || !p->pPagingFenceValue) return E_INVALIDARG;
  p->WaitMask = 0;
  HRESULT hr = PageObjects(h,p,submit);
  if (hr == E_PENDING) p->WaitMask = 1;
  return hr;
}
static HRESULT APIENTRY D12MakeResident(D3D12DDI_HDEVICE h, D3D12DDIARG_MAKERESIDENT_0001 *p) {
  return PageIn(h,p,[&](Device *d,D3DKMT_HANDLE *list,UINT count){
    auto cb = d->umCallbacks.pfnMakeResidentCb;
    if (!cb) return DXGI_ERROR_UNSUPPORTED;
    D3DDDI_MAKERESIDENT a{};
    a.NumAllocations=count;
    a.AllocationList=list;
    a.Flags=p->Flags;
    HRESULT hr=cb(d->hRTDevice,*p->pRTPagingQueue,&a);
    *p->pPagingFenceValue=a.PagingFenceValue;
    return hr;
  });
}
static HRESULT APIENTRY D12Evict(D3D12DDI_HDEVICE h, const D3D12DDIARG_EVICT *p) {
  return PageObjects(h,p,[&](Device *d,D3DKMT_HANDLE *list,UINT count){
    D3DDDICB_EVICT a{count,list,p->Flags};
    auto cb=d->umCallbacks.pfnEvictCb;
    return cb ? cb(d->hRTDevice,&a) : DXGI_ERROR_UNSUPPORTED;
  });
}
static DXGI_FORMAT DxgiFormatFromAlloc(const A830_RESOURCE *priv) {
  switch (priv->Format) {
  case 21:
    return DXGI_FORMAT_B8G8R8A8_UNORM;
  case 22:
    return DXGI_FORMAT_B8G8R8X8_UNORM;
  case 31:
    return DXGI_FORMAT_R10G10B10A2_UNORM;
  case 32:
    return DXGI_FORMAT_R8G8B8A8_UNORM;
  case 113:
    return DXGI_FORMAT_R16G16B16A16_FLOAT;
  case D3DDDIFMT_A32B32G32R32F:
    return DXGI_FORMAT_R32G32B32A32_FLOAT;
  default:
    return DXGI_FORMAT_B8G8R8A8_UNORM;
  }
}
static D3D12DDI_HEAP_AND_RESOURCE_SIZES APIENTRY D12CalcOpenHeapResSizes(D3D12DDI_HDEVICE, const D3D12DDIARG_OPENHEAP_0003 *) {
  D3D12DDI_HEAP_AND_RESOURCE_SIZES s = {sizeof(Heap), sizeof(Resource)};
  return s;
}
static HRESULT APIENTRY D12OpenHeapAndResource(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_OPENHEAP_0003 *pOpen, D3D12DDI_HHEAP hHeap,
                                               D3D12DDI_HRTRESOURCE hRTRes, D3D12DDI_HRESOURCE hRes) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  Heap *hp = (Heap *)hHeap.pDrvPrivate;
  Resource *res = (Resource *)hRes.pDrvPrivate;
  if (!dev || !dev->vk || (!hp && !res) || !pOpen || pOpen->NumAllocations == 0 || !pOpen->pOpenAllocationInfo) return E_INVALIDARG;
  if (hp) memset(hp, 0, sizeof(*hp));
  if (res) memset(res, 0, sizeof(*res));
  const A830_RESOURCE *priv = NULL;
  if (pOpen->pOpenAllocationInfo[0].pPrivateDriverData && pOpen->pOpenAllocationInfo[0].PrivateDriverDataSize >= sizeof(*priv)) {
    priv = (const A830_RESOURCE *)pOpen->pOpenAllocationInfo[0].pPrivateDriverData;
  } else if (pOpen->pPrivateDriverData && pOpen->PrivateDriverDataSize >= sizeof(*priv)) {
    priv = (const A830_RESOURCE *)pOpen->pPrivateDriverData;
  }
  if (!priv || priv->Version != A830_ABI_VERSION || (priv->Flags & A830_RESOURCE_UBWC) || !priv->Width || !priv->Height) {
    return E_INVALIDARG;
  }
  D3DKMT_HANDLE hAlloc = pOpen->pOpenAllocationInfo[0].hAllocation;
  if (hAlloc != 0) {
    HRESULT hrRes = MakeResident(dev, hAlloc);
    if (FAILED(hrRes)) {
      return hrRes;
    }
  }
  if (!res) {
    hp->dev = dev;
    hp->byteSize = priv->Size ? (UINT64)priv->Size : 65536ULL;
    hp->pool = D3D12DDI_MEMORY_POOL_L0;
    hp->cpuProp = D3D12DDI_CPU_PAGE_PROPERTY_NOT_AVAILABLE;
    hp->hWddmAlloc = hAlloc;
    hp->committedRes = NULL;
    return S_OK;
  }
  DXGI_FORMAT dxgiFmt = DxgiFormatFromAlloc(priv);
  UINT resourceFlags = 0x21u;
  if (pOpen->pPrivateDriverData && pOpen->PrivateDriverDataSize == sizeof(SharedTextureInfo)) {
    SharedTextureInfo meta;
    memcpy(&meta, pOpen->pPrivateDriverData, sizeof(meta));
    DXGI_FORMAT storage = TextureStorageFormat(meta.format);
    if (meta.tag != SharedTextureTag || !IsExternalStorage(storage) || D3dFormat(storage) != priv->Format ||
        memcmp(&meta.allocation, priv, sizeof(*priv)) || (meta.flags & ~0x25u)) return E_INVALIDARG;
    dxgiFmt = meta.format;
    resourceFlags = meta.flags;
  }
  ResourceDesc rd;
  memset(&rd, 0, sizeof(rd));
  rd.dimension = 3u;
  rd.width = priv->Width;
  rd.height = priv->Height;
  rd.depthOrArray = 1u;
  rd.mipLevels = 1u;
  rd.format = TextureStorageFormat(dxgiFmt);
  rd.sampleCount = 1u;
  rd.d3d12Flags = resourceFlags;
  rd.initialState = (uint32_t)pOpen->InitialResourceState;
  uint32_t outPitch;
  uint64_t outSize;
  auto vkRes = Import(dev, hAlloc, &rd, true, &outPitch, &outSize);
  if (!vkRes) return E_OUTOFMEMORY;
  if (hp) {
    hp->dev = dev;
    hp->byteSize = outSize ? outSize : (UINT64)priv->Size;
    hp->pool = D3D12DDI_MEMORY_POOL_L0;
    hp->cpuProp = D3D12DDI_CPU_PAGE_PROPERTY_NOT_AVAILABLE;
    hp->hWddmAlloc = hAlloc;
    hp->committedRes = res;
  }
  res->dev = dev;
  res->heap = hp;
  res->vkRes = vkRes;
  res->hRTResource = hRTRes;
  res->kmtAlloc = hAlloc;
  res->kmtOwned = false;
  res->kmtAssocWithRes = false;
  res->type = D3D12DDI_RT_TEXTURE2D;
  res->origLayout = D3D12DDI_TL_ROW_MAJOR;
  res->width = priv->Width;
  res->height = priv->Height;
  res->depthOrArray = 1u;
  res->mipLevels = 1u;
  res->sampleCount = 1u;
  res->format = dxgiFmt;
  res->rowPitch = outPitch ? outPitch : priv->Pitch;
  res->totalBytes = outSize ? outSize : (UINT64)priv->Size;
  res->state = pOpen->InitialResourceState;
  TrackResident(dev,res);
  return S_OK;
}
static D3D12DDI_HEAP_AND_RESOURCE_SIZES APIENTRY D12CalcOpenHeapResSizes_0043(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_OPENHEAP_0003 *pOpen,
                                                                              D3D12DDI_HPROTECTEDRESOURCESESSION_0030) {
  return D12CalcOpenHeapResSizes(hDev, pOpen);
}
static HRESULT APIENTRY D12OpenHeapAndResource_0043(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_OPENHEAP_0003 *pOpen, D3D12DDI_HHEAP hHeap,
                                                    D3D12DDI_HRTRESOURCE hRTRes, D3D12DDI_HPROTECTEDRESOURCESESSION_0030 hProt,
                                                    D3D12DDI_HRESOURCE hRes) {
  if (hProt.pDrvPrivate) return E_NOTIMPL;
  return D12OpenHeapAndResource(hDev, pOpen, hHeap, hRTRes, hRes);
}
static SIZE_T APIENTRY D12CalcQueryHeapSize(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_QUERY_HEAP_0001 *) { return sizeof(QueryHeapObj); }
static HRESULT APIENTRY D12CreateQueryHeap(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_QUERY_HEAP_0001 *pArgs, D3D12DDI_HQUERYHEAP hObj) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  QueryHeapObj *qh = (QueryHeapObj *)hObj.pDrvPrivate;
  if (!dev || !dev->vk || !qh || !pArgs) return E_INVALIDARG;
  memset(qh, 0, sizeof(*qh));
  qh->dev = dev;
  qh->vk = BackendQueryHeapCreate(dev->vk, (uint32_t)pArgs->Type, pArgs->Count);
  return qh->vk ? S_OK : E_FAIL;
}
static VOID APIENTRY D12DestroyQueryHeap(D3D12DDI_HDEVICE, D3D12DDI_HQUERYHEAP hObj) {
  QueryHeapObj *qh = (QueryHeapObj *)hObj.pDrvPrivate;
  if (qh && qh->vk) {
    BackendQueryHeapDestroy(qh->vk);
    qh->vk = NULL;
  }
}
static SIZE_T APIENTRY D12CalcCmdSigSize(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_COMMAND_SIGNATURE_0001 *) { return sizeof(CmdSigObj); }
static HRESULT APIENTRY D12CreateCmdSig(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_COMMAND_SIGNATURE_0001 *pArgs,
                                        D3D12DDI_HCOMMANDSIGNATURE hObj) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  CmdSigObj *cs = (CmdSigObj *)hObj.pDrvPrivate;
  if (!dev || !dev->vk || !cs || !pArgs || pArgs->NumArgumentDescs == 0 || !pArgs->pArgumentDescs) return E_INVALIDARG;
  memset(cs, 0, sizeof(*cs));
  cs->dev = dev;
  IndirectArgDesc *arr = (IndirectArgDesc *)calloc(pArgs->NumArgumentDescs, sizeof(*arr));
  if (!arr) return E_OUTOFMEMORY;
  for (UINT i = 0; i < pArgs->NumArgumentDescs; i++) {
    const D3D12DDI_INDIRECT_ARGUMENT_DESC &s = pArgs->pArgumentDescs[i];
    arr[i].type = (uint32_t)s.Type;
    switch (s.Type) {
    case D3D12DDI_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW:
      arr[i].slotOrParam = s.VertexBuffer.Slot;
      break;
    case D3D12DDI_INDIRECT_ARGUMENT_TYPE_CONSTANT:
      arr[i].slotOrParam = s.Constant.RootParameterIndex;
      arr[i].destOffset32 = s.Constant.DestOffsetIn32BitValues;
      arr[i].num32BitValues = s.Constant.Num32BitValuesToSet;
      break;
    case D3D12DDI_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW:
      arr[i].slotOrParam = s.ConstantBufferView.RootParameterIndex;
      break;
    case D3D12DDI_INDIRECT_ARGUMENT_TYPE_SHADER_RESOURCE_VIEW:
      arr[i].slotOrParam = s.ShaderResourceView.RootParameterIndex;
      break;
    case D3D12DDI_INDIRECT_ARGUMENT_TYPE_UNORDERED_ACCESS_VIEW:
      arr[i].slotOrParam = s.UnorderedAccessView.RootParameterIndex;
      break;
    default:
      break;
    }
  }
  RootSigObj *rs = (RootSigObj *)pArgs->hRootSignature.pDrvPrivate;
  cs->vk = BackendCmdSigCreate(dev->vk, pArgs->ByteStride, pArgs->NumArgumentDescs, arr, rs ? rs->vk : NULL);
  free(arr);
  return cs->vk ? S_OK : E_FAIL;
}
static VOID APIENTRY D12DestroyCmdSig(D3D12DDI_HDEVICE, D3D12DDI_HCOMMANDSIGNATURE hObj) {
  CmdSigObj *cs = (CmdSigObj *)hObj.pDrvPrivate;
  if (cs && cs->vk) {
    BackendCmdSigDestroy(cs->vk);
    cs->vk = NULL;
  }
}
static D3D12DDI_GPU_VIRTUAL_ADDRESS APIENTRY D12CheckResGpuVa(D3D12DDI_HDEVICE, D3D12DDI_HRESOURCE hRes) {
  Resource *r = (Resource *)hRes.pDrvPrivate;
  if (!r) return 0ULL;
  if (r->vkRes) {
    uint64_t va = BackendResGetGpuVa(r->vkRes);
    if (va) return va;
  }
  return 0;
}
static VOID APIENTRY D12CheckResAllocInfo_0022(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATERESOURCE_0003 *pRes,
                                               D3D12DDI_RESOURCE_OPTIMIZATION_FLAGS, UINT32 AlignmentRestriction, UINT,
                                               D3D12DDI_RESOURCE_ALLOCATION_INFO_0022 *pOut) {
  if (!pOut) return;
  memset(pOut, 0, sizeof(*pOut));
  Device *dev = (Device *)hDev.pDrvPrivate;
  if (pRes && pRes->ResourceType == D3D12DDI_RT_BUFFER) {
    UINT32 clamped = (AlignmentRestriction > 65536U) ? 65536U : AlignmentRestriction;
    UINT32 bufAlign = clamped ? clamped : 65536U;
    pOut->ResourceDataSize = pRes->Width;
    pOut->ResourceDataAlignment = bufAlign;
    pOut->AdditionalDataHeaderAlignment = 1U;
    pOut->AdditionalDataAlignment = 1U;
    pOut->Layout = D3D12DDI_TL_ROW_MAJOR;
    return;
  }
  uint64_t sz = 0ULL, align = 65536ULL;
  if (dev && dev->vk && pRes) {
    ResourceDesc rd;
    FillResDesc(&rd, pRes);
    rd.alignment = (uint64_t)AlignmentRestriction;
    BackendDeviceGetResAllocInfo(dev->vk, &rd, &sz, &align);
  }
  if (sz == 0ULL) {
    UINT pitch = 0;
    sz = CalcResBytes(pRes, &pitch);
  }
  pOut->ResourceDataSize = sz;
  pOut->ResourceDataAlignment = (sz == UINT64_MAX) ? (UINT32)align : (align ? (UINT32)align : 65536U);
  pOut->AdditionalDataHeaderAlignment = 1U;
  pOut->AdditionalDataAlignment = 1U;
  pOut->Layout = (pRes && pRes->Layout != D3D12DDI_TL_UNDEFINED) ? pRes->Layout : D3D12DDI_TL_ROW_MAJOR;
}
static VOID APIENTRY D12CheckResAllocInfo_0088(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATERESOURCE_0088 *pRes,
                                               D3D12DDI_RESOURCE_OPTIMIZATION_FLAGS Flags, UINT32 AlignmentRestriction, UINT NodeMask,
                                               D3D12DDI_RESOURCE_ALLOCATION_INFO_0022 *pOut) {
  D3D12DDIARG_CREATERESOURCE_0003 legacyRes;
  if (pRes) TranslateCreateRes0088(&legacyRes, pRes);
  D12CheckResAllocInfo_0022(hDev, pRes ? &legacyRes : NULL, Flags, AlignmentRestriction, NodeMask, pOut);
}
static VOID APIENTRY D12CheckSubresourceInfo(D3D12DDI_HDEVICE, D3D12DDI_HRESOURCE hRes, UINT Subresource, D3D12DDI_SUBRESOURCE_INFO *pOut) {
  if (!pOut) return;
  memset(pOut, 0, sizeof(*pOut));
  Resource *r = (Resource *)hRes.pDrvPrivate;
  if (!r) return;
  if (r->type == D3D12DDI_RT_BUFFER) {
    pOut->Offset = 0ULL;
    pOut->RowStride = r->width;
    pOut->DepthStride = r->width;
    return;
  }
  uint64_t off = 0ULL;
  uint32_t rowPitch = 0u, depthPitch = 0u;
  if (r->vkRes && BackendResGetSubresourceLayout(r->vkRes, Subresource, &off, &rowPitch, &depthPitch) == 0) {
    pOut->Offset = off;
    pOut->RowStride = rowPitch;
    pOut->DepthStride = depthPitch;
  }
}
static VOID APIENTRY D12CheckExistingResAllocInfo_0022(D3D12DDI_HDEVICE hDev, D3D12DDI_HRESOURCE hRes,
                                                       D3D12DDI_RESOURCE_ALLOCATION_INFO_0022 *pOut) {
  if (!pOut) return;
  memset(pOut, 0, sizeof(*pOut));
  Device *dev = (Device *)hDev.pDrvPrivate;
  Resource *r = (Resource *)hRes.pDrvPrivate;
  if (r && r->type == D3D12DDI_RT_BUFFER) {
    pOut->ResourceDataSize = r->width;
    pOut->ResourceDataAlignment = 65536U;
    pOut->AdditionalDataHeaderAlignment = 1U;
    pOut->AdditionalDataAlignment = 1U;
    pOut->Layout = D3D12DDI_TL_ROW_MAJOR;
    return;
  }
  uint64_t sz = r ? r->totalBytes : 4096ULL;
  uint64_t align = 65536ULL;
  if (dev && dev->vk && r && r->vkRes) {
    BackendResGetAllocInfo(dev->vk, r->vkRes, &sz, &align);
  }
  pOut->ResourceDataSize = sz;
  pOut->ResourceDataAlignment = (sz == UINT64_MAX) ? (UINT32)align : (align ? (UINT32)align : 65536U);
  pOut->AdditionalDataHeaderAlignment = 1U;
  pOut->AdditionalDataAlignment = 1U;
  pOut->Layout = (r && r->origLayout != D3D12DDI_TL_UNDEFINED) ? r->origLayout : D3D12DDI_TL_ROW_MAJOR;
  if (r && r->type != D3D12DDI_RT_BUFFER && r->vkRes && BackendResAcquireCpuPtr(r->vkRes) != NULL) pOut->Layout = D3D12DDI_TL_ROW_MAJOR;
}
static HRESULT APIENTRY D12OfferResources(D3D12DDI_HDEVICE h, const D3D12DDIARG_OFFERRESOURCES *p) {
  return PageObjects(h,p,[&](Device *d,D3DKMT_HANDLE *list,UINT count){
    D3D12DDICB_OFFERALLOCATIONS a{count,list,p->Priority};
    auto cb=d->umCallbacks.pfnOfferAllocationsCb;
    return cb ? cb(d->hRTDevice,&a) : DXGI_ERROR_UNSUPPORTED;
  });
}
static HRESULT APIENTRY D12ReclaimResources(D3D12DDI_HDEVICE h, D3D12DDIARG_RECLAIMRESOURCES_0001 *p) {
  return PageIn(h,p,[&](Device *d,D3DKMT_HANDLE *list,UINT count){
    auto cb=d->umCallbacks.pfnReclaimAllocations2Cb;
    if (!cb) return DXGI_ERROR_UNSUPPORTED;
    D3D12DDICB_RECLAIMALLOCATIONS2 a{count,list,p->pDiscarded};
    HRESULT hr=cb(d->hRTDevice,*p->pRTPagingQueue,&a);
    *p->pPagingFenceValue=a.PagingFenceValue;
    return hr;
  });
}
static UINT APIENTRY D12GetImplicitPhysAdapterMask(D3D12DDI_HDEVICE) { return 1U; }
static UINT APIENTRY D12GetPresentPrivDataSize(D3D12DDI_HDEVICE, const D3D12DDIARG_PRESENT_0001 *) { return 0U; }
static VOID APIENTRY D12QueryNodeMap(D3D12DDI_HDEVICE, UINT n, UINT *pMap) {
  if (pMap)
    for (UINT i = 0; i < n; i++)
      pMap[i] = i;
}
static HRESULT APIENTRY D12RetrieveShaderComment(D3D12DDI_HDEVICE, D3D12DDI_HPIPELINESTATE, WCHAR *, SIZE_T *pSz) {
  if (pSz) *pSz = 0;
  return S_OK;
}
static D3DKMT_HANDLE APIENTRY D12CheckResAllocHandle(D3D12DDI_HDEVICE, D3D12DDI_HRESOURCE hRes) {
  Resource *r = (Resource *)hRes.pDrvPrivate;
  return ResourceAllocation(r && r->presentShadow ? r->presentShadow : r);
}
static SIZE_T APIENTRY D12CalcPipelineLibSize_0010(D3D12DDI_HDEVICE, const D3D12DDIARG_CREATE_PIPELINE_LIBRARY_0010 *) {
  return sizeof(PipeLibObj);
}
static HRESULT APIENTRY D12CreatePipelineLib_0010(D3D12DDI_HDEVICE hDev, const D3D12DDIARG_CREATE_PIPELINE_LIBRARY_0010 *pArgs,
                                                  D3D12DDI_HPIPELINELIBRARY hLib) {
  Device *dev = (Device *)hDev.pDrvPrivate;
  PipeLibObj *lib = (PipeLibObj *)hLib.pDrvPrivate;
  if (!dev || !dev->vk || !lib || !pArgs) return E_INVALIDARG;
  memset(lib, 0, sizeof(*lib));
  lib->dev = dev;
  if (pArgs->InitialDataSize > 0) {
    if (!pArgs->pInitialData) return E_INVALIDARG;
    lib->initialBlob = malloc(pArgs->InitialDataSize);
    if (!lib->initialBlob) return E_OUTOFMEMORY;
    memcpy(lib->initialBlob, pArgs->pInitialData, pArgs->InitialDataSize);
  }
  int32_t hrLib = 0;
  lib->vkLib = BackendPipeLibCreate(dev->vk, lib->initialBlob, pArgs->InitialDataSize, &hrLib);
  if (!lib->vkLib) {
    free(lib->initialBlob);
    lib->initialBlob = NULL;
    return FAILED((HRESULT)hrLib) ? (HRESULT)hrLib : E_INVALIDARG;
  }
  return S_OK;
}
static VOID APIENTRY D12DestroyPipelineLib_0010(D3D12DDI_HDEVICE, D3D12DDI_HPIPELINELIBRARY hLib) {
  PipeLibObj *lib = (PipeLibObj *)hLib.pDrvPrivate;
  if (!lib) return;
  if (lib->vkLib) {
    BackendPipeLibDestroy(lib->vkLib);
    lib->vkLib = NULL;
  }
  free(lib->initialBlob);
  lib->initialBlob = NULL;
}
static HRESULT APIENTRY D12AddPsoToLib_0010(D3D12DDI_HDEVICE, D3D12DDI_HPIPELINELIBRARY hLib, D3D12DDI_HPIPELINESTATE hPso, UINT PipelineIndex) {
  PipeLibObj *lib = (PipeLibObj *)hLib.pDrvPrivate;
  PsoObj *pso = (PsoObj *)hPso.pDrvPrivate;
  if (!lib || !lib->vkLib || !pso || !pso->vk) return E_INVALIDARG;
  uint16_t name[9];
  FormatPipeLibName(PipelineIndex, name);
  return (HRESULT)BackendPipeLibStore(lib->vkLib, name, pso->vk);
}
static SIZE_T APIENTRY D12CalcSerializedLibSize_0010(D3D12DDI_HDEVICE, D3D12DDI_HPIPELINELIBRARY hLib) {
  PipeLibObj *lib = (PipeLibObj *)hLib.pDrvPrivate;
  if (!lib || !lib->vkLib) return 0;
  return (SIZE_T)BackendPipeLibGetSerializedSize(lib->vkLib);
}
static HRESULT APIENTRY D12SerializeLib_0010(D3D12DDI_HDEVICE, D3D12DDI_HPIPELINELIBRARY hLib, VOID *pData) {
  PipeLibObj *lib = (PipeLibObj *)hLib.pDrvPrivate;
  if (!lib || !lib->vkLib || !pData) return E_INVALIDARG;
  size_t sz = BackendPipeLibGetSerializedSize(lib->vkLib);
  return (HRESULT)BackendPipeLibSerialize(lib->vkLib, pData, sz);
}
static VOID APIENTRY D12SetBackgroundProcessingMode_0062(D3D12DDI_HDEVICE, D3D12DDI_BACKGROUND_PROCESSING_MODE_0062,
                                                         D3D12DDI_MEASUREMENTS_ACTION_0062, BOOL *pFurtherMeasurementsDesired) {
  if (pFurtherMeasurementsDesired) *pFurtherMeasurementsDesired = FALSE;
}
static HRESULT APIENTRY D12EnumerateMetaCommands(D3D12DDI_HDEVICE, UINT *pNumMetaCommands, D3D12DDIARG_META_COMMAND_DESC *) {
  if (pNumMetaCommands) *pNumMetaCommands = 0;
  return S_OK;
}
static HRESULT APIENTRY D12EnumerateMetaCommandParameters(D3D12DDI_HDEVICE, GUID, D3D12DDI_META_COMMAND_PARAMETER_STAGE, UINT *pParameterCount,
                                                          D3D12DDIARG_META_COMMAND_PARAMETER_DESC *) {
  if (pParameterCount) *pParameterCount = 0;
  return E_INVALIDARG;
}
static HRESULT APIENTRY D12GetSupportedExtFeatures(D3D12DDI_HDEVICE, UINT32 *pCount, D3D12DDI_FEATURE_0020 *) {
  if (pCount) *pCount = 0;
  return S_OK;
}
static HRESULT APIENTRY D12GetSupportedExtFeatures_0096(D3D12DDI_HDEVICE hDev, D3D12DDI_FEATURE_0020, UINT32 *pCount,
                                                        D3D12DDI_FEATURE_0020 *pFeats) {
  return D12GetSupportedExtFeatures(hDev, pCount, pFeats);
}
static HRESULT APIENTRY D12GetSupportedExtFeatureVersions(D3D12DDI_HDEVICE, D3D12DDI_FEATURE_0020, UINT32 *pCount, UINT32 *) {
  if (pCount) *pCount = 0;
  return E_INVALIDARG;
}
static HRESULT APIENTRY D12EnableExtFeature(D3D12DDI_HDEVICE, D3D12DDI_FEATURE_0020, UINT32) { return E_INVALIDARG; }
static HRESULT APIENTRY D12SetExtFeatureCallbacks(D3D12DDI_HDEVICE, D3D12DDI_TABLE_TYPE, const VOID *, SIZE_T) { return S_OK; }
static bool pinned(DXGI_DDI_HRESOURCE h) {
  auto *r=(Resource *)h;
  return r && r->heap && r->vkRes;
}
static HRESULT pinned_priority(DXGI_DDI_HRESOURCE h,UINT priority) {
  return pinned(h) ? BackendPriority(((Resource *)h)->vkRes,priority) : E_INVALIDARG;
}
static D3DKMT_HANDLE allocation(DXGI_DDI_HRESOURCE h) { return ResourceAllocation((Resource *)h); }
static auto &callbacks(DXGI_DDI_HDEVICE h) { return ((Device *)h)->ktCallbacks; }
static HANDLE runtime(DXGI_DDI_HDEVICE h) { return ((Device *)h)->hRTDevice.handle; }
static D3DKMT_HANDLE paging(DXGI_DDI_HDEVICE h) { return ((Device *)h)->pagingQueue; }
static MpoCaps mpo_caps(DXGI_DDI_HDEVICE h){auto *a=((Device *)h)->adapter;return {a->planes,a->scale};}
#include "../dxgi-memory.h"
static HRESULT APIENTRY D12DxgiPresent(DXGI_DDI_ARG_PRESENT *p) {
  auto *d=(Device *)p->hDevice;
  auto cb=d->ktCallbacks.pfnPresentCb;
  if (!cb || p->SrcSubResourceIndex || p->DstSubResourceIndex) return DXGI_ERROR_UNSUPPORTED;
  D3DDDICB_PRESENT a{};
  a.hSrcAllocation=allocation(p->hSurfaceToPresent);
  a.hDstAllocation=allocation(p->hDstResource);
  if (!a.hSrcAllocation || (p->hDstResource && !a.hDstAllocation)) return DXGI_ERROR_UNSUPPORTED;
  DeviceLock lock(d);
  if (!d->direct || !d->direct->hWddmCtx) return DXGI_ERROR_UNSUPPORTED;
  a.hContext=d->direct->hWddmCtx;
  BackendDeviceWaitIdle(d->vk);
  return cb(d->hRTDevice.handle,&a);
}
static HRESULT APIENTRY D12DxgiGetGammaCaps(DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS *) { return DXGI_ERROR_UNSUPPORTED; }
static HRESULT APIENTRY D12DxgiSetDisplayMode(DXGI_DDI_ARG_SETDISPLAYMODE *p) {
  D3DDDICB_SETDISPLAYMODE a{};
  a.hPrimaryAllocation=allocation(p->hResource);
  auto cb=callbacks(p->hDevice).pfnSetDisplayModeCb;
  if (!cb || !a.hPrimaryAllocation || p->SubResourceIndex) return DXGI_ERROR_UNSUPPORTED;
  return cb(runtime(p->hDevice),&a);
}
static HRESULT APIENTRY D12DxgiRotate(DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES *p) {
  if (!p->pResources || p->Resources<2) return E_INVALIDARG;
  auto *d=(Device *)p->hDevice;
  auto *first=(Resource *)p->pResources[0];
  DeviceLock lock(d);
  for (UINT i=0;i<p->Resources;i++) {
    auto *r=(Resource *)p->pResources[i];
    if (!r || r->dev!=d || !r->vkRes) return E_INVALIDARG;
    if (r->type!=first->type || r->width!=first->width || r->height!=first->height || r->format!=first->format ||
        r->depthOrArray!=first->depthOrArray || r->mipLevels!=first->mipLevels || r->sampleCount!=first->sampleCount ||
        r->kmtOwned!=first->kmtOwned || !!r->kmtAlloc!=!!first->kmtAlloc || !!r->heap!=!!first->heap ||
        (r->heap && (r->heap->committedRes!=r || r->heap->cpuTexMapped || r->heap->vkHeap || r->heap->spanBuf)))
      return DXGI_ERROR_UNSUPPORTED;
    for (UINT j=0;j<i;j++) if (p->pResources[j]==p->pResources[i]) return E_INVALIDARG;
  }
  BackendDeviceWaitIdle(d->vk);
  Resource saved=*first;
  for (UINT i=0;i<p->Resources;i++) {
    auto *r=(Resource *)p->pResources[i];
    auto *heap=r->heap;
    auto *next=r->nextResident;
    *r=i+1<p->Resources?*(Resource *)p->pResources[i+1]:saved;
    r->heap=heap;
    r->nextResident=next;
    if (heap && heap->hWddmAlloc) heap->hWddmAlloc=r->kmtAlloc;
  }
  return S_OK;
}
static HRESULT APIENTRY D12DxgiBlt1(DXGI_DDI_ARG_BLT1 *p) {
  auto *d=(Device *)p->hDevice;
  DeviceLock lock(d);
  if (!d->direct) return DXGI_ERROR_UNSUPPORTED;
  D3D12DDIARG_BLT b{{(void *)p->hDstResource},p->DstSubresource,p->DstLeft,p->DstTop,p->DstRight,p->DstBottom,
                    {(void *)p->hSrcResource},p->SrcSubresource,p->SrcLeft,p->SrcTop,p->SrcRight,p->SrcBottom,p->Flags,p->Rotate};
  auto *a=BackendAllocatorCreate(d->vk,CL_TYPE_DIRECT);
  if (!a) return E_OUTOFMEMORY;
  auto *cl=BackendCmdListCreate(d->vk,CL_TYPE_DIRECT);
  HRESULT hr=E_FAIL;
  if (cl && !BackendCmdListReset(cl,a,nullptr)) {
    hr=Blt(cl,b);
    if (BackendCmdListClose(cl)) hr=E_FAIL;
    if (SUCCEEDED(hr)) {
      BackendQueueExecute(d->direct->vkQueue,1,&cl);
      BackendDeviceWaitIdle(d->vk);
    }
  }
  BackendCmdListDestroy(cl);
  BackendAllocatorDestroy(a);
  return hr;
}
static HRESULT APIENTRY D12DxgiBlt(DXGI_DDI_ARG_BLT *p) {
  auto *src=(Resource *)p->hSrcResource;
  if (!src || p->SrcSubresource>=UINT(src->mipLevels)*src->depthOrArray || src->width>UINT_MAX) return E_INVALIDARG;
  UINT mip=p->SrcSubresource%src->mipLevels;
  UINT width=UINT(src->width>>mip),height=src->height>>mip;
  DXGI_DDI_ARG_BLT1 b{p->hDevice,p->hDstResource,p->DstSubresource,p->DstLeft,p->DstTop,p->DstRight,p->DstBottom,
                      p->hSrcResource,p->SrcSubresource,0,0,width?width:1,height?height:1,p->Flags,p->Rotate};
  return D12DxgiBlt1(&b);
}
static HRESULT APIENTRY D12DxgiResolveShared(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *p) {
  auto *r=(Resource *)p->hResource;
  if (!r || r->dev!=(Device *)p->hDevice || !r->vkRes) return E_INVALIDARG;
  if (!ResourceAllocation(r) && !r->presentShadow) return DXGI_ERROR_UNSUPPORTED;
  BackendDeviceWaitIdle(r->dev->vk);
  return S_OK;
}
template<class T>
static HRESULT APIENTRY D12DxgiPresentMpo(T *p) {
  auto *d=(Device *)p->hDevice;
  auto cb=d->ktCallbacks.pfnPresentMultiPlaneOverlayCb;
  UINT planes=d->adapter->planes;
  if (!cb || !planes || p->VidPnSourceId || p->PresentPlaneCount>planes) return DXGI_ERROR_UNSUPPORTED;
  if (p->PresentPlaneCount && !p->pPresentPlanes) return E_INVALIDARG;
  D3DDDICB_PRESENTMULTIPLANEOVERLAY a{};
  UINT seen=0;
  for (UINT i=0;i<p->PresentPlaneCount;i++) {
    auto &plane=p->pPresentPlanes[i];
    if (plane.LayerIndex>=planes || (seen & (1u<<plane.LayerIndex))) return E_INVALIDARG;
    seen|=1u<<plane.LayerIndex;
    if (!plane.Enabled) continue;
    auto *r=(Resource *)plane.hResource;
    if (!r || r->dev!=d || plane.SubResourceIndex) return E_INVALIDARG;
    auto handle=ResourceAllocation(r);
    if (!handle) return DXGI_ERROR_UNSUPPORTED;
    a.AllocationInfo[a.AllocationInfoCount++]={handle,0};
  }
  DeviceLock lock(d);
  if (!d->direct || !d->direct->hWddmCtx) return DXGI_ERROR_UNSUPPORTED;
  a.hContext=d->direct->hWddmCtx;
  BackendDeviceWaitIdle(d->vk);
  return cb(d->hRTDevice.handle,&a);
}
static HRESULT APIENTRY D12DxgiPresent1(DXGI_DDI_ARG_PRESENT1 *p) {
  if (!p->SurfacesToPresent || !p->phSurfacesToPresent || (p->SurfacesToPresent>1 && p->hDstResource)) return E_INVALIDARG;
  auto &s=p->phSurfacesToPresent[p->SurfacesToPresent-1];
  DXGI_DDI_ARG_PRESENT a{p->hDevice,s.hSurface,s.SubResourceIndex,p->hDstResource,p->DstSubResourceIndex,p->pDXGIContext,p->Flags,p->FlipInterval};
  p->BackBufferMultiplicity=1;
  return D12DxgiPresent(&a);
}
static HRESULT APIENTRY D12DxgiTrimResidency(DXGI_DDI_ARG_TRIMRESIDENCYSET *p) {
  auto *d=(Device *)p->hDevice;
  DeviceLock lock(d);
  UINT64 remaining=p->NumBytesToTrim;
  BackendReapRetired(d->vk,0);
  for (auto *r=d->residents;r;r=r->nextResident) {
    if (!r->managed && (r->heap || !r->kmtOwned)) continue;
    bool idle=(!r->recentlyUsed || r->managed) && !r->trimmed;
    if (p->TrimFlags.RestartPeriodicTrim || p->TrimFlags.PeriodicTrim) r->recentlyUsed=false;
    if (!idle || (!p->TrimFlags.PeriodicTrim && !(p->TrimFlags.TrimToBudget && remaining))) continue;
    auto cb=d->ktCallbacks.pfnEvictCb;
    if (!cb) return DXGI_ERROR_UNSUPPORTED;
    D3DDDICB_EVICT a{1,&r->kmtAlloc};
    HRESULT hr=cb(d->hRTDevice.handle,&a);
    if (FAILED(hr)) return hr;
    r->trimmed=true;
    remaining=remaining>r->totalBytes?remaining-r->totalBytes:0;
  }
  return S_OK;
}
static SIZE_T APIENTRY D12CalcPrivateDeviceSize(D3D12DDI_HADAPTER, const D3D12DDIARG_CALCPRIVATEDEVICESIZE *) { return sizeof(Device); }
static HRESULT APIENTRY D12CreateDevice(D3D12DDI_HADAPTER hAdapter, const D3D12DDIARG_CREATEDEVICE_0003 *pArgs) {
  if (!hAdapter.pDrvPrivate || !pArgs || !pArgs->hDrvDevice.pDrvPrivate) return E_INVALIDARG;
  Device *dev = (Device *)pArgs->hDrvDevice.pDrvPrivate;
  memset(dev, 0, sizeof(*dev));
  dev->adapter = (Adapter *)hAdapter.pDrvPrivate;
  dev->hRTDevice = pArgs->hRTDevice;
  if (pArgs->pKTCallbacks) {
    dev->ktCallbacks = *pArgs->pKTCallbacks;
    dev->hasKtCallbacks = true;
  }
  if (pArgs->p12UMCallbacks) {
    dev->umCallbacks = *pArgs->p12UMCallbacks;
    dev->hasUmCallbacks = true;
  }
  if (pArgs->p12UMCallbacks_0022) {
    dev->umCallbacks0022 = *pArgs->p12UMCallbacks_0022;
    dev->hasUmCallbacks0022 = true;
  }
  dev->interfaceVer = pArgs->Interface;
  dev->ddiVersion = pArgs->Version;
  InitializeCriticalSection(&dev->lock);
  InitializeSRWLock(&dev->mappedTexLock);
  dev->vk = BackendDeviceCreate();
  if (!dev->vk) {
    DeleteCriticalSection(&dev->lock);
    return E_FAIL;
  }
  if (dev->hasKtCallbacks && dev->ktCallbacks.pfnCreatePagingQueueCb) {
    D3DDDICB_CREATEPAGINGQUEUE pq;
    memset(&pq, 0, sizeof(pq));
    pq.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
    pq.PhysicalAdapterIndex = 0;
    HRESULT hrPq = dev->ktCallbacks.pfnCreatePagingQueueCb(dev->hRTDevice.handle, &pq);
    if (SUCCEEDED(hrPq)) {
      dev->pagingQueue = pq.hPagingQueue;
      dev->pagingSyncObj = pq.hSyncObject;
    }
  }
  return S_OK;
}
static VOID APIENTRY D12DestroyDevice(D3D12DDI_HDEVICE hDevice) {
  Device *dev = (Device *)hDevice.pDrvPrivate;
  if (!dev) return;
  if (dev->vk) {
    BackendDeviceDestroy(dev->vk);
    dev->vk = NULL;
  }
  if (dev->pagingQueue && dev->hasKtCallbacks && dev->ktCallbacks.pfnDestroyPagingQueueCb) {
    D3DDDI_DESTROYPAGINGQUEUE dpq;
    memset(&dpq, 0, sizeof(dpq));
    dpq.hPagingQueue = dev->pagingQueue;
    dev->ktCallbacks.pfnDestroyPagingQueueCb(dev->hRTDevice.handle, &dpq);
    dev->pagingQueue = 0;
    dev->pagingSyncObj = 0;
  }
  DeleteCriticalSection(&dev->lock);
}
static HRESULT APIENTRY D12CloseAdapter(D3D12DDI_HADAPTER hAdapter) {
  Adapter *a = (Adapter *)hAdapter.pDrvPrivate;
  if (a) free(a);
  return S_OK;
}
static const UINT64 g_SupportedVersions[] = {
    D3D12DDI_SUPPORTED_0098,
    D3D12DDI_SUPPORTED_0041,
};
static HRESULT APIENTRY D12GetSupportedVersions(D3D12DDI_HADAPTER, UINT32 *puEntries, UINT64 *pSupported) {
  if (!puEntries) return E_INVALIDARG;
  const UINT32 cnt = (UINT32)(sizeof(g_SupportedVersions) / sizeof(g_SupportedVersions[0]));
  if (pSupported) {
    UINT32 n = (*puEntries < cnt) ? *puEntries : cnt;
    for (UINT32 i = 0; i < n; i++)
      pSupported[i] = g_SupportedVersions[i];
  }
  *puEntries = cnt;
  return S_OK;
}

static HRESULT D12CapsAnswer(const D3D12DDIARG_GETCAPS *pCaps, const void *src, size_t srcSz) {
  size_t n = (pCaps->DataSize < srcSz) ? pCaps->DataSize : srcSz;
  memcpy(pCaps->pData, src, n);
  if (pCaps->DataSize > srcSz) memset((uint8_t *)pCaps->pData + srcSz, 0, pCaps->DataSize - srcSz);
  return S_OK;
}
static HRESULT APIENTRY D12GetCaps(D3D12DDI_HADAPTER hAdapter, const D3D12DDIARG_GETCAPS *pCaps) {
  if (!pCaps || !pCaps->pData || pCaps->DataSize == 0) return E_INVALIDARG;
  HRESULT hr = E_INVALIDARG;
  switch ((int)pCaps->Type) {
  case D3D12DDICAPS_TYPE_3DPIPELINESUPPORT: {
    D3D12DDI_3DPIPELINELEVEL level = D3D12DDI_3DPIPELINELEVEL_12_1;
    hr = D12CapsAnswer(pCaps, &level, sizeof(level));
    break;
  }
  case D3D12DDICAPS_TYPE_0081_3DPIPELINESUPPORT1: {
    if (pCaps->DataSize < sizeof(D3D12DDI_3DPIPELINESUPPORT1_DATA_0081)) {
      hr = E_INVALIDARG;
      break;
    }
    D3D12DDI_3DPIPELINESUPPORT1_DATA_0081 *d = (D3D12DDI_3DPIPELINESUPPORT1_DATA_0081 *)pCaps->pData;
    D3D12DDI_3DPIPELINELEVEL level = D3D12DDI_3DPIPELINELEVEL_12_1;
    if (d->HighestRuntimeSupportedFeatureLevel < level) level = d->HighestRuntimeSupportedFeatureLevel;
    d->MaximumDriverSupportedFeatureLevel = level;
    hr = S_OK;
    break;
  }
  case D3D12DDICAPS_TYPE_MEMORY_ARCHITECTURE: {
    D3D12DDI_MEMORY_ARCHITECTURE_CAPS_0041 m;
    memset(&m, 0, sizeof(m));
    m.UMA = TRUE;
    m.IOCoherent = TRUE;
    m.CacheCoherent = FALSE;
    hr = D12CapsAnswer(pCaps, &m, sizeof(m));
    break;
  }
  case D3D12DDICAPS_TYPE_ARCHITECTURE_INFO: {
    D3D12DDI_ARCHITECTURE_INFO_DATA ai;
    memset(&ai, 0, sizeof(ai));
    ai.TileBasedDeferredRenderer = TRUE;
    hr = D12CapsAnswer(pCaps, &ai, sizeof(ai));
    break;
  }
  case D3D12DDICAPS_TYPE_D3D12_OPTIONS: {
    D3D12DDI_D3D12_OPTIONS_DATA_0089 o;
    memset(&o, 0, sizeof(o));
    o.ResourceBindingTier = D3D12DDI_RESOURCE_BINDING_TIER_3;
    o.ConservativeRasterizationTier = D3D12DDI_CONSERVATIVE_RASTERIZATION_TIER_2;
    o.TiledResourcesTier = D3D12DDI_TILED_RESOURCES_TIER_2;
    o.CrossNodeSharingTier = D3D12DDI_CROSS_NODE_SHARING_TIER_NOT_SUPPORTED;
    o.VPAndRTArrayIndexFromAnyShaderFeedingRasterizerSupportedWithoutGSEmulation = TRUE;
    o.OutputMergerLogicOp = TRUE;
    o.ResourceHeapTier = D3D12DDI_RESOURCE_HEAP_TIER_2;
    o.DepthBoundsTestSupported = TRUE;
    o.CopyQueueTimestampQueriesSupported = TRUE;
    o.ViewInstancingTier = D3D12DDI_VIEW_INSTANCING_TIER_3;
    o.ReservedBufferPlacementSupported = TRUE;
    o.ProgrammableSamplePositionsTier = D3D12DDI_PROGRAMMABLE_SAMPLE_POSITIONS_TIER_1;
    o.WriteBufferImmediateQueueFlags = D3D12DDI_COMMAND_QUEUE_FLAG_3D | D3D12DDI_COMMAND_QUEUE_FLAG_COMPUTE | D3D12DDI_COMMAND_QUEUE_FLAG_COPY;
    hr = D12CapsAnswer(pCaps, &o, sizeof(o));
    break;
  }
  case D3D12DDICAPS_TYPE_SHADER: {
    D3D12DDI_SHADER_CAPS_0084 sc;
    memset(&sc, 0, sizeof(sc));
    sc.MinPrecision = D3D12DDI_SHADER_MIN_PRECISION_16_BIT;
    sc.ShaderSpecifiedStencilRef = TRUE;
    sc.TypedUAVLoadAdditionalFormats = TRUE;
    sc.ROVs = TRUE;
    sc.WaveOps = TRUE;
    sc.WaveLaneCountMin = 64;
    sc.WaveLaneCountMax = 128;
    sc.TotalLaneCount = 1536;
    sc.Native16BitOps = TRUE;
    hr = D12CapsAnswer(pCaps, &sc, sizeof(sc));
    break;
  }
  case D3D12DDICAPS_TYPE_0011_SHADER_MODELS: {
    static const D3D12DDI_SHADER_MODEL models[] = {
        D3D12DDI_SHADER_MODEL_5_1_RELEASE_0011, D3D12DDI_SHADER_MODEL_6_0_RELEASE_0011, D3D12DDI_SHADER_MODEL_6_1_RELEASE_0033,
        D3D12DDI_SHADER_MODEL_6_2_RELEASE_0042, D3D12DDI_SHADER_MODEL_6_3_RELEASE_0054, D3D12DDI_SHADER_MODEL_6_4_RELEASE_0062,
        D3D12DDI_SHADER_MODEL_6_5_RELEASE_0071, D3D12DDI_SHADER_MODEL_6_6_RELEASE_0082,
    };
    if (pCaps->DataSize < sizeof(D3D12DDI_D3D12_SHADER_MODELS_DATA_0011)) {
      hr = E_INVALIDARG;
      break;
    }
    const D3D12DDI_D3D12_SHADER_MODELS_DATA_0011 *sm = (const D3D12DDI_D3D12_SHADER_MODELS_DATA_0011 *)pCaps->pData;
    if (!sm->pNumShaderModelsSupported) {
      hr = E_INVALIDARG;
      break;
    }
    const UINT cnt = (UINT)(sizeof(models) / sizeof(models[0]));
    if (sm->pShaderModelsSupported) {
      UINT n = (*sm->pNumShaderModelsSupported < cnt) ? *sm->pNumShaderModelsSupported : cnt;
      memcpy(sm->pShaderModelsSupported, models, n * sizeof(models[0]));
    }
    *sm->pNumShaderModelsSupported = cnt;
    hr = S_OK;
    break;
  }
  case D3D12DDICAPS_TYPE_GPUVA_CAPS: {
    D3D12DDI_GPUVA_CAPS_0004 gv;
    memset(&gv, 0, sizeof(gv));
    gv.MaxGPUVirtualAddressBitsPerResource = 39;
    hr = D12CapsAnswer(pCaps, &gv, sizeof(gv));
    break;
  }
  case D3D12DDICAPS_TYPE_TEXTURE_LAYOUT:
  case D3D12DDICAPS_TYPE_TEXTURE_LAYOUT1:
  case D3D12DDICAPS_TYPE_0022_TEXTURE_LAYOUT: {
    if (pCaps->pInfo) {
      hr = E_INVALIDARG;
      break;
    }
    D3D12DDI_TEXTURE_LAYOUT_CAPS_0026 tl;
    memset(&tl, 0, sizeof(tl));
    hr = D12CapsAnswer(pCaps, &tl, sizeof(tl));
    break;
  }
  case D3D12DDICAPS_TYPE_TEXTURE_LAYOUT_SETS: {
    const UINT *info = (const UINT *)pCaps->pInfo;
    if (!info || info[0] != D3D12DDI_TL_ROW_MAJOR || info[1] != D3D12DDI_FUNCUNIT_COMBINED) {
      hr = E_UNEXPECTED;
      break;
    }
    D3D12DDI_ROW_MAJOR_LAYOUT_CAPS rm;
    memset(&rm, 0, sizeof(rm));
    for (int i = 0; i < 2; i++) {
      rm.SubCaps[i].MaxElementSize = 16;
      rm.SubCaps[i].BaseOffsetAlignment = DEFAULT_OFFSET_ALIGN;
      rm.SubCaps[i].PitchAlignment = DEFAULT_PITCH_ALIGN;
      rm.SubCaps[i].DepthPitchAlignment = DEFAULT_PITCH_ALIGN;
    }
    hr = D12CapsAnswer(pCaps, &rm, sizeof(rm));
    break;
  }
  case D3D12DDICAPS_TYPE_0022_CPU_PAGE_TABLE_FALSE_POSITIVES: {
    D3D12DDI_COMMAND_QUEUE_FLAGS none = D3D12DDI_COMMAND_QUEUE_FLAG_NONE;
    hr = D12CapsAnswer(pCaps, &none, sizeof(none));
    break;
  }
  case D3D12DDICAPS_TYPE_0023_UMD_BASED_COMMAND_QUEUE_PRIORITY: {
    D3D12DDICAPS_UMD_BASED_COMMAND_QUEUE_PRIORITY_DATA_0023 pr;
    memset(&pr, 0, sizeof(pr));
    hr = D12CapsAnswer(pCaps, &pr, sizeof(pr));
    break;
  }
  case D3D12DDICAPS_TYPE_0050_HARDWARE_SCHEDULING_CAPS: {
    D3D12DDICAPS_HARDWARE_SCHEDULING_CAPS_0050 hs;
    memset(&hs, 0, sizeof(hs));
    hr = D12CapsAnswer(pCaps, &hs, sizeof(hs));
    break;
  }
  case D3D12DDICAPS_TYPE_EXECUTECOMMANDLISTS_PARALLELISM: {
    BOOL yes = TRUE;
    hr = D12CapsAnswer(pCaps, &yes, sizeof(yes));
    break;
  }
  case D3D12DDICAPS_TYPE_0033_ADAPTER_COMPUTE_ONLY:
  case D3D12DDICAPS_TYPE_0073_SUPPORT_BATCHED_MARKERS: {
    BOOL no = FALSE;
    hr = D12CapsAnswer(pCaps, &no, sizeof(no));
    break;
  }
  case D3D12DDICAPS_TYPE_OPTIONS_0090: {
    D3D12DDI_OPTIONS_DATA_0090 o90;
    memset(&o90, 0, sizeof(o90));
    o90.RelaxedFormatCastingSupported = FALSE;
    hr = D12CapsAnswer(pCaps, &o90, sizeof(o90));
    break;
  }
  case D3D12DDICAPS_TYPE_OPTIONS_0091: {
    D3D12DDI_OPTIONS_DATA_0091 o91;
    memset(&o91, 0, sizeof(o91));
    o91.UnrestrictedBufferTextureCopyPitchSupported = TRUE;
    o91.UnrestrictedVertexElementAlignmentSupported = TRUE;
    o91.InvertedViewportHeightFlipsYSupported = TRUE;
    o91.InvertedViewportDepthFlipsZSupported = TRUE;
    hr = D12CapsAnswer(pCaps, &o91, sizeof(o91));
    break;
  }
  case D3D12DDICAPS_TYPE_OPTIONS_0093: {
    D3D12DDI_OPTIONS_DATA_0093 o93;
    memset(&o93, 0, sizeof(o93));

    hr = D12CapsAnswer(pCaps, &o93, sizeof(o93));
    break;
  }
  case D3D12DDICAPS_TYPE_OPTIONS_0098: {
    D3D12DDI_OPTIONS_DATA_0098 o98;
    memset(&o98, 0, sizeof(o98));
    o98.L1MemoryFullyCpuAccessible = TRUE;

    hr = D12CapsAnswer(pCaps, &o98, sizeof(o98));
    break;
  }
  case D3D12DDICAPS_TYPE_OPTIONS_0101: {
    D3D12DDI_OPTIONS_DATA_0101 o101;
    memset(&o101, 0, sizeof(o101));
    hr = D12CapsAnswer(pCaps, &o101, sizeof(o101));
    break;
  }
  case D3D12DDICAPS_TYPE_OPTIONS_0109: {
    D3D12DDI_OPTIONS_DATA_0109 o109;
    memset(&o109, 0, sizeof(o109));
    o109.RecreateAtTier = D3D12DDI_RECREATE_AT_TIER_NOT_SUPPORTED;
    hr = D12CapsAnswer(pCaps, &o109, sizeof(o109));
    break;
  }
  case D3D12DDICAPS_TYPE_0030_PROTECTED_RESOURCE_SESSION_SUPPORT:
  case D3D12DDICAPS_TYPE_0074_PROTECTED_RESOURCE_SESSION_TYPE_COUNT:
  case D3D12DDICAPS_TYPE_SAMPLER_FEEDBACK_0073:
  case D3D12DDICAPS_TYPE_0103_WAVE_MMA:
  case D3D12DDICAPS_TYPE_SHADER_MODEL_6_8_OPTIONS_0110: {
    static const UINT zero[8] = {0};
    hr = D12CapsAnswer(pCaps, zero, sizeof(zero));
    break;
  }
  case D3D12DDICAPS_TYPE_OPTIONS1_0103: {
    D3D12DDI_OPTIONS_DATA_0103 o103;
    memset(&o103, 0, sizeof(o103));
    o103.WorkGraphsTier = D3D12DDI_WORK_GRAPHS_TIER_NOT_SUPPORTED;
    hr = D12CapsAnswer(pCaps, &o103, sizeof(o103));
    break;
  }
  case D3D12DDICAPS_TYPE_OPTIONS_0110: {
    D3D12DDI_OPTIONS_DATA_0110 o110;
    memset(&o110, 0, sizeof(o110));
    o110.ExecuteIndirectTier = D3D12DDI_EXECUTE_INDIRECT_TIER_1_0;
    hr = D12CapsAnswer(pCaps, &o110, sizeof(o110));
    break;
  }
  default:
    hr = E_INVALIDARG;
    break;
  }
  return hr;
}
static HRESULT APIENTRY D12GetOptionalDdiTables(D3D12DDI_HADAPTER, UINT32 *puEntries, D3D12DDI_TABLE_REQUEST *) {
  if (puEntries) *puEntries = 0;
  return S_OK;
}
template<class T> static void FillCore(T *f) {
  f->pfnCheckFormatSupport = D12CheckFormatSupport;
  f->pfnCheckMultisampleQualityLevels = D12CheckMultisampleQualityLevels;
  f->pfnGetMipPacking = D12GetMipPacking;
  f->pfnCalcPrivateElementLayoutSize = D12CalcElemLayoutSize_0010;
  f->pfnCreateElementLayout = D12CreateElemLayout_0010;
  f->pfnDestroyElementLayout = D12DestroyElemLayout;
  f->pfnCalcPrivateBlendStateSize = D12CalcBlendSize_0010;
  f->pfnCreateBlendState = D12CreateBlend_0010;
  f->pfnDestroyBlendState = D12DestroyBlend;
  f->pfnDestroyDepthStencilState = D12DestroyDepthStencil;
  f->pfnCalcPrivateRasterizerStateSize = D12CalcRasterizerSize_0010;
  f->pfnCreateRasterizerState = D12CreateRasterizer_0010;
  f->pfnDestroyRasterizerState = D12DestroyRasterizer;
  f->pfnCalcPrivateShaderSize = D12CalcShaderSize_0026;
  f->pfnCreateVertexShader = D12CreateVertexShader_0026;
  f->pfnCreatePixelShader = D12CreatePixelShader_0026;
  f->pfnCreateGeometryShader = D12CreateGeometryShader_0026;
  f->pfnCreateComputeShader = D12CreateComputeShader_0026;
  f->pfnCalcPrivateGeometryShaderWithStreamOutput = D12CalcGsSoSize_0026;
  f->pfnCreateGeometryShaderWithStreamOutput = D12CreateGsSo_0026;
  f->pfnCalcPrivateTessellationShaderSize = D12CalcShaderSize_0026;
  f->pfnCreateHullShader = D12CreateHullShader_0026;
  f->pfnCreateDomainShader = D12CreateDomainShader_0026;
  f->pfnDestroyShader = D12DestroyShader;
  f->pfnDestroyCommandQueue = D12DestroyCmdQueue_0023;
  f->pfnCalcPrivateCommandPoolSize = D12CalcCmdPoolSize_0040;
  f->pfnCreateCommandPool = D12CreateCmdPool_0040;
  f->pfnDestroyCommandPool = D12DestroyCmdPool_0040;
  f->pfnResetCommandPool = D12ResetCmdPool_0040;
  f->pfnDestroyPipelineState = D12DestroyPso;
  f->pfnCalcPrivateCommandListSize = D12CalcCmdListSize_0040;
  f->pfnCreateCommandList = D12CreateCmdList_0040;
  f->pfnDestroyCommandList = D12DestroyCmdList;
  f->pfnCalcPrivateFenceSize = D12CalcFenceSize;
  f->pfnCreateFence = D12CreateFence;
  f->pfnDestroyFence = D12DestroyFence;
  f->pfnCalcPrivateDescriptorHeapSize = D12CalcDescHeapSize;
  f->pfnCreateDescriptorHeap = D12CreateDescHeap;
  f->pfnDestroyDescriptorHeap = D12DestroyDescHeap;
  f->pfnGetDescriptorSizeInBytes = D12GetDescSize;
  f->pfnGetCPUDescriptorHandleForHeapStart = D12GetCpuDescStart;
  f->pfnGetGPUDescriptorHandleForHeapStart = D12GetGpuDescStart;
  f->pfnCreateShaderResourceView = D12CreateSrv;
  f->pfnCreateConstantBufferView = D12CreateCbv;
  f->pfnCreateUnorderedAccessView = D12CreateUav;
  f->pfnCreateRenderTargetView = D12CreateRtv;
  f->pfnCreateDepthStencilView = D12CreateDsv;
  f->pfnCalcPrivateRootSignatureSize = D12CalcRootSigSize_0013;
  f->pfnCreateRootSignature = D12CreateRootSig_0013;
  f->pfnDestroyRootSignature = D12DestroyRootSig;
  f->pfnMapHeap = D12MapHeap;
  f->pfnUnmapHeap = D12UnmapHeap;
  f->pfnDestroyHeapAndResource = D12DestroyHeapAndResource;
  f->pfnMakeResident = D12MakeResident;
  f->pfnEvict = D12Evict;
  f->pfnCopyDescriptors = D12CopyDescriptors;
  f->pfnCopyDescriptorsSimple = D12CopyDescriptorsSimple;
  f->pfnCalcPrivateQueryHeapSize = D12CalcQueryHeapSize;
  f->pfnCreateQueryHeap = D12CreateQueryHeap;
  f->pfnDestroyQueryHeap = D12DestroyQueryHeap;
  f->pfnCalcPrivateCommandSignatureSize = D12CalcCmdSigSize;
  f->pfnCreateCommandSignature = D12CreateCmdSig;
  f->pfnDestroyCommandSignature = D12DestroyCmdSig;
  f->pfnCheckResourceVirtualAddress = D12CheckResGpuVa;
  f->pfnCheckSubresourceInfo = D12CheckSubresourceInfo;
  f->pfnCheckExistingResourceAllocationInfo = D12CheckExistingResAllocInfo_0022;
  f->pfnOfferResources = D12OfferResources;
  f->pfnReclaimResources = D12ReclaimResources;
  f->pfnGetImplicitPhysicalAdapterMask = D12GetImplicitPhysAdapterMask;
  f->pfnGetPresentPrivateDriverDataSize = D12GetPresentPrivDataSize;
  f->pfnQueryNodeMap = D12QueryNodeMap;
  f->pfnRetrieveShaderComment = D12RetrieveShaderComment;
  f->pfnCheckResourceAllocationHandle = D12CheckResAllocHandle;
  f->pfnCalcPrivatePipelineLibrarySize = D12CalcPipelineLibSize_0010;
  f->pfnCreatePipelineLibrary = D12CreatePipelineLib_0010;
  f->pfnDestroyPipelineLibrary = D12DestroyPipelineLib_0010;
  f->pfnAddPipelineStateToLibrary = D12AddPsoToLib_0010;
  f->pfnCalcSerializedLibrarySize = D12CalcSerializedLibSize_0010;
  f->pfnSerializeLibrary = D12SerializeLib_0010;
  f->pfnCalcPrivateCommandRecorderSize = D12CalcCmdRecorderSize_0040;
  f->pfnCreateCommandRecorder = D12CreateCmdRecorder_0040;
  f->pfnDestroyCommandRecorder = D12DestroyCmdRecorder_0040;
  f->pfnCommandRecorderSetCommandPoolAsTarget = D12SetCmdPoolTarget_0040;
  if constexpr(sizeof(T)==sizeof(D3D12DDI_DEVICE_FUNCS_CORE_0040)) {
    f->pfnCalcPrivateDepthStencilStateSize = D12CalcDepthStencilSize_0025;
    f->pfnCreateDepthStencilState = D12CreateDepthStencil_0025;
    f->pfnCalcPrivateCommandQueueSize = D12CalcCmdQueueSize_0023;
    f->pfnCreateCommandQueue = D12CreateCmdQueue_0023;
    f->pfnCalcPrivatePipelineStateSize = D12CalcPsoSize_0033;
    f->pfnCreatePipelineState = D12CreatePso_0033;
    f->pfnCreateSampler = D12CreateSampler;
    f->pfnCalcPrivateHeapAndResourceSizes = D12CalcHeapResSizes_0030;
    f->pfnCreateHeapAndResource = D12CreateHeapAndResource_0030;
    f->pfnCalcPrivateOpenedHeapAndResourceSizes = D12CalcOpenHeapResSizes;
    f->pfnOpenHeapAndResource = D12OpenHeapAndResource;
    f->pfnCheckResourceAllocationInfo = D12CheckResAllocInfo_0022;
  } else {
    f->pfnCalcPrivateDepthStencilStateSize = D12CalcDepthStencilSize_0095;
    f->pfnCreateDepthStencilState = D12CreateDepthStencil_0095;
    f->pfnCalcPrivateCommandQueueSize = D12CalcCmdQueueSize_0050;
    f->pfnCreateCommandQueue = D12CreateCmdQueue_0050;
    f->pfnCalcPrivatePipelineStateSize = D12CalcPsoSize_0075;
    f->pfnCreatePipelineState = D12CreatePso_0075;
    f->pfnCreateSampler = D12CreateSampler_0096;
    f->pfnCalcPrivateHeapAndResourceSizes = D12CalcHeapResSizes_0088;
    f->pfnCreateHeapAndResource = D12CreateHeapAndResource_0088;
    f->pfnCalcPrivateOpenedHeapAndResourceSizes = D12CalcOpenHeapResSizes_0043;
    f->pfnOpenHeapAndResource = D12OpenHeapAndResource_0043;
    f->pfnCheckResourceAllocationInfo = D12CheckResAllocInfo_0088;
    f->pfnSetBackgroundProcessingMode = D12SetBackgroundProcessingMode_0062;
    f->pfnEnumerateMetaCommands = D12EnumerateMetaCommands;
    f->pfnEnumerateMetaCommandParameters = D12EnumerateMetaCommandParameters;
  }
}
template<class T> static void FillCmdList(T *c) {
  c->pfnCloseCommandList = D12CloseCommandList;
  c->pfnResetCommandList = D12ResetCmdList_0040;
  c->pfnDrawInstanced = D12DrawInstanced;
  c->pfnDrawIndexedInstanced = D12DrawIndexedInstanced;
  c->pfnDispatch = D12Dispatch;
  c->pfnClearUnorderedAccessViewUint = D12ClearUavUint;
  c->pfnClearUnorderedAccessViewFloat = D12ClearUavFloat;
  c->pfnClearRenderTargetView = D12ClearRenderTargetView;
  c->pfnClearDepthStencilView = D12ClearDepthStencilView;
  c->pfnDiscardResource = D12DiscardResource;
  c->pfnCopyTextureRegion = D12CopyTextureRegion;
  c->pfnResourceCopy = D12ResourceCopy;
  c->pfnCopyTiles = D12CopyTiles;
  c->pfnCopyBufferRegion = D12CopyBufferRegion;
  c->pfnResourceResolveSubresource = D12ResolveSubresource;
  c->pfnExecuteBundle = D12ExecuteBundle;
  c->pfnExecuteIndirect = D12ExecuteIndirect;
  c->pfnResourceBarrier = D12ResourceBarrier_0022;
  c->pfnBlt = D12ClBlt;
  c->pfnBeginQuery = D12BeginQuery;
  c->pfnEndQuery = D12EndQuery;
  c->pfnResolveQueryData = D12ResolveQueryData;
  c->pfnSetPredication = D12SetPredication;
  c->pfnIaSetTopology = D12IaSetTopology;
  c->pfnRsSetViewports = D12RsSetViewports;
  c->pfnRsSetScissorRects = D12RsSetScissorRects;
  c->pfnOmSetBlendFactor = D12OmSetBlendFactor;
  c->pfnOmSetStencilRef = D12OmSetStencilRef;
  c->pfnSetPipelineState = D12SetPipelineState;
  c->pfnSetDescriptorHeaps = D12SetDescriptorHeaps;
  c->pfnSetComputeRootSignature = D12SetCmpRootSig;
  c->pfnSetGraphicsRootSignature = D12SetGfxRootSig;
  c->pfnSetComputeRootDescriptorTable = D12SetCmpRootDescTable;
  c->pfnSetGraphicsRootDescriptorTable = D12SetGfxRootDescTable;
  c->pfnSetComputeRoot32BitConstant = D12SetCmpRoot32BitConst;
  c->pfnSetGraphicsRoot32BitConstant = D12SetGfxRoot32BitConst;
  c->pfnSetComputeRoot32BitConstants = D12SetCmpRoot32BitConsts;
  c->pfnSetGraphicsRoot32BitConstants = D12SetGfxRoot32BitConsts;
  c->pfnSetComputeRootConstantBufferView = D12SetCmpRootCbv;
  c->pfnSetGraphicsRootConstantBufferView = D12SetGfxRootCbv;
  c->pfnSetComputeRootShaderResourceView = D12SetCmpRootSrv;
  c->pfnSetGraphicsRootShaderResourceView = D12SetGfxRootSrv;
  c->pfnSetComputeRootUnorderedAccessView = D12SetCmpRootUav;
  c->pfnSetGraphicsRootUnorderedAccessView = D12SetGfxRootUav;
  c->pfnIASetIndexBuffer = D12IaSetIndexBuffer;
  c->pfnIASetVertexBuffers = D12IaSetVertexBuffers;
  c->pfnSOSetTargets = D12SoSetTargets;
  c->pfnOMSetRenderTargets = D12OmSetRenderTargets;
  c->pfnSetMarker = D12SetMarker;
  c->pfnClearRootArguments = D12ClearRootArguments;
  c->pfnAtomicCopyBufferRegion = D12CopyBufferRegion;
  c->pfnOMSetDepthBounds = D12OmSetDepthBounds_0025;
  c->pfnSetSamplePositions = D12SetSamplePositions_0027;
  c->pfnResourceResolveSubresourceRegion = D12ResolveSubresourceRegion_0027;
  c->pfnSetProtectedResourceSession = D12SetProtectedResSession_0030;
  c->pfnWriteBufferImmediate = D12WriteBufferImmediate_0032;
  c->pfnSetViewInstanceMask = D12SetViewInstanceMask_0033;
  if constexpr(sizeof(T)==sizeof(D3D12DDI_COMMAND_LIST_FUNCS_3D_0040)) {
    c->pfnPresent = D12ClPresent_0028;
  } else {
    c->pfnPresent = D12ClPresent_0051;
    c->pfnOmSetFrontAndBackStencilRef = D12OmSetFrontAndBackStencilRef;
  }
}
static HRESULT APIENTRY D12FillDdiTable(D3D12DDI_HADAPTER hAdapter, D3D12DDI_TABLE_TYPE Type, VOID *pTable, SIZE_T TableSize, UINT Index,
                                        D3D12DDI_HRTTABLE hRTTable) {
  Adapter *a = (Adapter *)hAdapter.pDrvPrivate;
  if (!pTable || TableSize == 0) return E_INVALIDARG;
  memset(pTable, 0, TableSize);
  switch (Type) {
  case D3D12DDI_TABLE_TYPE_DEVICE_CORE: {
    if (TableSize == sizeof(D3D12DDI_DEVICE_FUNCS_CORE_0096)) {
      FillCore((D3D12DDI_DEVICE_FUNCS_CORE_0096 *)pTable);
      return S_OK;
    }
    if (TableSize == sizeof(D3D12DDI_DEVICE_FUNCS_CORE_0040)) {
      FillCore((D3D12DDI_DEVICE_FUNCS_CORE_0040 *)pTable);
      return S_OK;
    }
    return E_INVALIDARG;
  }
  case D3D12DDI_TABLE_TYPE_COMMAND_LIST_3D: {
    if (TableSize == sizeof(D3D12DDI_COMMAND_LIST_FUNCS_3D_0095)) {
      FillCmdList((D3D12DDI_COMMAND_LIST_FUNCS_3D_0095 *)pTable);
      if (a && Index < 4U) a->clTables[Index] = hRTTable;
      return S_OK;
    }
    if (TableSize == sizeof(D3D12DDI_COMMAND_LIST_FUNCS_3D_0040)) {
      FillCmdList((D3D12DDI_COMMAND_LIST_FUNCS_3D_0040 *)pTable);
      if (a && Index < 4U) a->clTables[Index] = hRTTable;
      return S_OK;
    }
    return E_INVALIDARG;
  }
  case D3D12DDI_TABLE_TYPE_COMMAND_QUEUE_3D: {
    if (TableSize < sizeof(D3D12DDI_COMMAND_QUEUE_FUNCS_CORE_0001)) return E_INVALIDARG;
    D3D12DDI_COMMAND_QUEUE_FUNCS_CORE_0001 *q = (D3D12DDI_COMMAND_QUEUE_FUNCS_CORE_0001 *)pTable;
    q->pfnExecuteCommandLists = D12ExecuteCommandLists;
    q->pfnUpdateTileMappings = D12UpdateTileMappings;
    q->pfnCopyTileMappings = D12CopyTileMappings;
    q->pfnSignalFence = D12SignalFence;
    q->pfnWaitForFence = D12WaitForFence;
    return S_OK;
  }
  case D3D12DDI_TABLE_TYPE_0020_EXTENDED_FEATURES: {
    D3D12DDI_EXTENDED_FEATURES_FUNCS_0021 ef;
    memset(&ef, 0, sizeof(ef));
    ef.pfnGetSupportedExtendedFeatures = D12GetSupportedExtFeatures;
    ef.pfnGetSupportedExtendedFeatureVersions = D12GetSupportedExtFeatureVersions;
    ef.pfnEnableExtendedFeature = D12EnableExtFeature;
    ef.pfnSetExtendedFeatureCallbacks = D12SetExtFeatureCallbacks;
    memcpy(pTable, &ef, (TableSize < sizeof(ef)) ? TableSize : sizeof(ef));
    return S_OK;
  }
  case D3D12DDI_TABLE_TYPE_0096_EXTENDED_FEATURES: {
    if (TableSize != sizeof(D3D12DDI_EXTENDED_FEATURES_FUNCS_0096)) return E_INVALIDARG;
    D3D12DDI_EXTENDED_FEATURES_FUNCS_0096 *ef = (D3D12DDI_EXTENDED_FEATURES_FUNCS_0096 *)pTable;
    ef->pfnGetSupportedExtendedFeatures = D12GetSupportedExtFeatures_0096;
    ef->pfnGetSupportedExtendedFeatureVersions = D12GetSupportedExtFeatureVersions;
    ef->pfnEnableExtendedFeature = D12EnableExtFeature;
    ef->pfnSetExtendedFeatureCallbacks = D12SetExtFeatureCallbacks;
    return S_OK;
  }
  case D3D12DDI_TABLE_TYPE_DXGI: {
    DXGI_DDI_BASE_FUNCTIONS *b = (DXGI_DDI_BASE_FUNCTIONS *)pTable;
    if (TableSize >= sizeof(DXGI_DDI_BASE_FUNCTIONS)) {
      b->pfnPresent = D12DxgiPresent;
      b->pfnGetGammaCaps = D12DxgiGetGammaCaps;
      b->pfnSetDisplayMode = D12DxgiSetDisplayMode;
      b->pfnSetResourcePriority = _SetResourcePriority;
      b->pfnQueryResourceResidency = _QueryResourceResidency;
      b->pfnRotateResourceIdentities = D12DxgiRotate;
      b->pfnBlt = D12DxgiBlt;
    }
    if (TableSize >= sizeof(DXGI1_1_DDI_BASE_FUNCTIONS)) {
      ((DXGI1_1_DDI_BASE_FUNCTIONS *)pTable)->pfnResolveSharedResource = D12DxgiResolveShared;
    }
    if (TableSize >= sizeof(DXGI1_2_DDI_BASE_FUNCTIONS)) {
      DXGI1_2_DDI_BASE_FUNCTIONS *b2 = (DXGI1_2_DDI_BASE_FUNCTIONS *)pTable;
      b2->pfnBlt1 = D12DxgiBlt1;
      b2->pfnOfferResources = _OfferResources;
      b2->pfnReclaimResources = _ReclaimResources;
      b2->pfnGetMultiplaneOverlayCaps = GetMpoCaps;
      b2->pfnPresentMultiplaneOverlay = D12DxgiPresentMpo;
    }
    if (TableSize >= sizeof(DXGI1_3_DDI_BASE_FUNCTIONS)) {
      DXGI1_3_DDI_BASE_FUNCTIONS *b3 = (DXGI1_3_DDI_BASE_FUNCTIONS *)pTable;
      b3->pfnGetMultiplaneOverlayGroupCaps = GetMpoGroupCaps;
      b3->pfnPresent1 = D12DxgiPresent1;
      b3->pfnCheckPresentDurationSupport = CheckPresentDur;
    }
    if (TableSize >= sizeof(DXGI1_4_DDI_BASE_FUNCTIONS)) {
      DXGI1_4_DDI_BASE_FUNCTIONS *b4 = (DXGI1_4_DDI_BASE_FUNCTIONS *)pTable;
      b4->pfnTrimResidencySet = D12DxgiTrimResidency;
      b4->pfnCheckMultiplaneOverlayColorSpaceSupport = CheckMpoColor;
      b4->pfnPresentMultiplaneOverlay1 = D12DxgiPresentMpo;
    }
    return S_OK;
  }
  default:
    return E_INVALIDARG;
  }
}
static bool D12IsDwmProcess(void) {
  WCHAR path[MAX_PATH];
  DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return false;
  const WCHAR *base = wcsrchr(path, L'\\');
  return _wcsicmp(base ? base + 1 : path, L"dwm.exe") == 0;
}
static void D12PinSelfModuleOnce(void) {
  static volatile LONG s_Pinned = 0;
  if (InterlockedCompareExchange(&s_Pinned, 1, 0) == 0) {
    HMODULE selfMod = NULL;
    (void)GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&D12PinSelfModuleOnce, &selfMod);
  }
}
extern "C" __declspec(dllexport) HRESULT APIENTRY OpenAdapter12(D3D12DDIARG_OPENADAPTER *pOpen) {
  if (!pOpen || !pOpen->pAdapterFuncs) return E_INVALIDARG;
  if (D12IsDwmProcess()) {
    return (HRESULT)0x887A0004L;
  }
  D12PinSelfModuleOnce();
  Adapter *a = (Adapter *)calloc(1, sizeof(Adapter));
  if (!a) return E_OUTOFMEMORY;
  a->hRTAdapter = pOpen->hRTAdapter;
  A830_ADAPTER_INFO info{};
  D3DDDICB_QUERYADAPTERINFO query{&info,sizeof(info)};
  auto cb=pOpen->pAdapterCallbacks ? pOpen->pAdapterCallbacks->pfnQueryAdapterInfoCb : nullptr;
  if (cb && SUCCEEDED(cb(a->hRTAdapter.handle,&query)) && info.Version==A830_ABI_VERSION) {
    a->planes=(info.Flags&A830_ADAPTER_DUAL_PLANE)?2:1;
    a->scale=!!(info.Flags&A830_ADAPTER_RGB_SCALE);
  }
  pOpen->hAdapter.pDrvPrivate = a;
  pOpen->pAdapterFuncs->pfnCalcPrivateDeviceSize = D12CalcPrivateDeviceSize;
  pOpen->pAdapterFuncs->pfnCreateDevice = D12CreateDevice;
  pOpen->pAdapterFuncs->pfnCloseAdapter = D12CloseAdapter;
  pOpen->pAdapterFuncs->pfnGetSupportedVersions = D12GetSupportedVersions;
  pOpen->pAdapterFuncs->pfnGetCaps = D12GetCaps;
  pOpen->pAdapterFuncs->pfnGetOptionalDDITables = D12GetOptionalDdiTables;
  pOpen->pAdapterFuncs->pfnFillDDITable = D12FillDdiTable;
  pOpen->pAdapterFuncs->pfnDestroyDevice = D12DestroyDevice;
  return S_OK;
}
BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID reserved) {
  (void)hInst;
  (void)reason;
  (void)reserved;
  return TRUE;
}
