#include "umd.h"
#include "module.h"
#include "a830_completion.h"

#include <cstdio>
void error(Device *d, HRESULT hr) {
 if (!d || SUCCEEDED(hr)) return;
 d->failure=hr;
 if(d->errors.pfnSetErrorCb)d->errors.pfnSetErrorCb(d->core,hr);
}
static bool out_of_memory(VkResult result) {
 return result==VK_ERROR_OUT_OF_DEVICE_MEMORY || result==VK_ERROR_OUT_OF_HOST_MEMORY;
}
static VkResult allocate_storage(Device *d,const VkMemoryAllocateInfo &ai,VkDeviceMemory &memory,bool texture=false) {
 VkDeviceMemory allocation=VK_NULL_HANDLE;
 VkResult result=d->vk.AllocateMemory(d->device,&ai,nullptr,&allocation);
 if(out_of_memory(result)) {
   if(texture && d->next_submit>1 && !flush(d,true))return VK_ERROR_DEVICE_LOST;
   trim_cache(d);
   allocation=VK_NULL_HANDLE;
   result=d->vk.AllocateMemory(d->device,&ai,nullptr,&allocation);
 }
 if(result==VK_SUCCESS)memory=allocation;
 return result;
}
bool check(Device *d,VkResult result) {
 if(result==VK_SUCCESS)return true;
 HRESULT hr=out_of_memory(result)?E_OUTOFMEMORY:result==VK_ERROR_DEVICE_LOST?DXGI_ERROR_DEVICE_REMOVED:E_FAIL;
 error(d,hr);return false;
}
bool block_compressed(DXGI_FORMAT f) {
 return (f>=DXGI_FORMAT_BC1_TYPELESS && f<=DXGI_FORMAT_BC5_SNORM) || (f>=DXGI_FORMAT_BC6H_TYPELESS && f<=DXGI_FORMAT_BC7_UNORM_SRGB);
}
bool typeless(DXGI_FORMAT f) {
 switch(f) {
 case DXGI_FORMAT_R32G32B32A32_TYPELESS: case DXGI_FORMAT_R32G32B32_TYPELESS:
 case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R32G32_TYPELESS:
 case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
 case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R16G16_TYPELESS:
 case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_R24G8_TYPELESS:
 case DXGI_FORMAT_R8G8_TYPELESS: case DXGI_FORMAT_R16_TYPELESS:
 case DXGI_FORMAT_R8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
 case DXGI_FORMAT_B8G8R8X8_TYPELESS: case DXGI_FORMAT_BC1_TYPELESS:
 case DXGI_FORMAT_BC2_TYPELESS: case DXGI_FORMAT_BC3_TYPELESS:
 case DXGI_FORMAT_BC4_TYPELESS: case DXGI_FORMAT_BC5_TYPELESS:
 case DXGI_FORMAT_BC6H_TYPELESS: case DXGI_FORMAT_BC7_TYPELESS:
   return true;
 default: return false;
 }
}
VkFormat format(DXGI_FORMAT f) {
 switch(f) {
 case DXGI_FORMAT_NV12:return VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
 case DXGI_FORMAT_P010:return VK_FORMAT_G16_B16R16_2PLANE_420_UNORM;
 case DXGI_FORMAT_R32G32B32A32_TYPELESS:
 case DXGI_FORMAT_R32G32B32A32_FLOAT:return VK_FORMAT_R32G32B32A32_SFLOAT;
 case DXGI_FORMAT_R32G32B32A32_UINT:return VK_FORMAT_R32G32B32A32_UINT;
 case DXGI_FORMAT_R32G32B32A32_SINT:return VK_FORMAT_R32G32B32A32_SINT;
 case DXGI_FORMAT_R32G32B32_TYPELESS:
 case DXGI_FORMAT_R32G32B32_FLOAT:return VK_FORMAT_R32G32B32_SFLOAT;
 case DXGI_FORMAT_R32G32B32_UINT:return VK_FORMAT_R32G32B32_UINT;
 case DXGI_FORMAT_R32G32B32_SINT:return VK_FORMAT_R32G32B32_SINT;
 case DXGI_FORMAT_R16G16B16A16_TYPELESS:
 case DXGI_FORMAT_R16G16B16A16_FLOAT:return VK_FORMAT_R16G16B16A16_SFLOAT;
 case DXGI_FORMAT_R16G16B16A16_UNORM:return VK_FORMAT_R16G16B16A16_UNORM;
 case DXGI_FORMAT_R16G16B16A16_SNORM:return VK_FORMAT_R16G16B16A16_SNORM;
 case DXGI_FORMAT_R16G16B16A16_UINT:return VK_FORMAT_R16G16B16A16_UINT;
 case DXGI_FORMAT_R16G16B16A16_SINT:return VK_FORMAT_R16G16B16A16_SINT;
 case DXGI_FORMAT_R32G32_TYPELESS:
 case DXGI_FORMAT_R32G32_FLOAT:return VK_FORMAT_R32G32_SFLOAT;
 case DXGI_FORMAT_R32G32_UINT:return VK_FORMAT_R32G32_UINT;
 case DXGI_FORMAT_R32G32_SINT:return VK_FORMAT_R32G32_SINT;
 case DXGI_FORMAT_R32G8X24_TYPELESS:
 case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
 case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
 case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:return VK_FORMAT_D32_SFLOAT_S8_UINT;
 case DXGI_FORMAT_R10G10B10A2_TYPELESS:
 case DXGI_FORMAT_R10G10B10A2_UNORM:return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
 case DXGI_FORMAT_R10G10B10A2_UINT:return VK_FORMAT_A2B10G10R10_UINT_PACK32;
 case DXGI_FORMAT_R11G11B10_FLOAT:return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
 case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
 case DXGI_FORMAT_R8G8B8A8_TYPELESS:
 case DXGI_FORMAT_R8G8B8A8_UNORM:return VK_FORMAT_R8G8B8A8_UNORM;
 case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:return VK_FORMAT_R8G8B8A8_SRGB;
 case DXGI_FORMAT_R8G8B8A8_UINT:return VK_FORMAT_R8G8B8A8_UINT;
 case DXGI_FORMAT_R8G8B8A8_SNORM:return VK_FORMAT_R8G8B8A8_SNORM;
 case DXGI_FORMAT_R8G8B8A8_SINT:return VK_FORMAT_R8G8B8A8_SINT;
 case DXGI_FORMAT_B8G8R8A8_TYPELESS:
 case DXGI_FORMAT_B8G8R8A8_UNORM:return VK_FORMAT_B8G8R8A8_UNORM;
 case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:return VK_FORMAT_B8G8R8A8_SRGB;
 case DXGI_FORMAT_B8G8R8X8_TYPELESS:
 case DXGI_FORMAT_B8G8R8X8_UNORM:return VK_FORMAT_B8G8R8A8_UNORM;
 case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:return VK_FORMAT_B8G8R8A8_SRGB;
 case DXGI_FORMAT_B5G6R5_UNORM:return VK_FORMAT_R5G6B5_UNORM_PACK16;
 case DXGI_FORMAT_B5G5R5A1_UNORM:return VK_FORMAT_A1R5G5B5_UNORM_PACK16;
 case DXGI_FORMAT_B4G4R4A4_UNORM:return VK_FORMAT_A4R4G4B4_UNORM_PACK16;
 case DXGI_FORMAT_R16G16_TYPELESS:
 case DXGI_FORMAT_R16G16_FLOAT:return VK_FORMAT_R16G16_SFLOAT;
 case DXGI_FORMAT_R16G16_UNORM:return VK_FORMAT_R16G16_UNORM;
 case DXGI_FORMAT_R16G16_UINT:return VK_FORMAT_R16G16_UINT;
 case DXGI_FORMAT_R16G16_SNORM:return VK_FORMAT_R16G16_SNORM;
 case DXGI_FORMAT_R16G16_SINT:return VK_FORMAT_R16G16_SINT;
 case DXGI_FORMAT_R24G8_TYPELESS:
 case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
 case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
 case DXGI_FORMAT_D24_UNORM_S8_UINT:return VK_FORMAT_D24_UNORM_S8_UINT;
 case DXGI_FORMAT_R32_TYPELESS:
 case DXGI_FORMAT_R32_FLOAT:return VK_FORMAT_R32_SFLOAT;
 case DXGI_FORMAT_R32_UINT:return VK_FORMAT_R32_UINT;
 case DXGI_FORMAT_R32_SINT:return VK_FORMAT_R32_SINT;
 case DXGI_FORMAT_R8G8_TYPELESS:
 case DXGI_FORMAT_R8G8_UNORM:return VK_FORMAT_R8G8_UNORM;
 case DXGI_FORMAT_R8G8_UINT:return VK_FORMAT_R8G8_UINT;
 case DXGI_FORMAT_R8G8_SNORM:return VK_FORMAT_R8G8_SNORM;
 case DXGI_FORMAT_R8G8_SINT:return VK_FORMAT_R8G8_SINT;
 case DXGI_FORMAT_R16_TYPELESS:
 case DXGI_FORMAT_R16_UNORM:return VK_FORMAT_R16_UNORM;
 case DXGI_FORMAT_R16_FLOAT:return VK_FORMAT_R16_SFLOAT;
 case DXGI_FORMAT_R16_UINT:return VK_FORMAT_R16_UINT;
 case DXGI_FORMAT_R16_SNORM:return VK_FORMAT_R16_SNORM;
 case DXGI_FORMAT_R16_SINT:return VK_FORMAT_R16_SINT;
 case DXGI_FORMAT_R8_TYPELESS:
 case DXGI_FORMAT_R8_UNORM:return VK_FORMAT_R8_UNORM;
 case DXGI_FORMAT_A8_UNORM:return VK_FORMAT_A8_UNORM_KHR;
 case DXGI_FORMAT_R8_UINT:return VK_FORMAT_R8_UINT;
 case DXGI_FORMAT_R8_SNORM:return VK_FORMAT_R8_SNORM;
 case DXGI_FORMAT_R8_SINT:return VK_FORMAT_R8_SINT;
 case DXGI_FORMAT_D16_UNORM:return VK_FORMAT_D16_UNORM;
 case DXGI_FORMAT_D32_FLOAT:return VK_FORMAT_D32_SFLOAT;
 case DXGI_FORMAT_BC1_TYPELESS:
 case DXGI_FORMAT_BC1_UNORM:return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
 case DXGI_FORMAT_BC1_UNORM_SRGB:return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
 case DXGI_FORMAT_BC2_TYPELESS:
 case DXGI_FORMAT_BC2_UNORM:return VK_FORMAT_BC2_UNORM_BLOCK;
 case DXGI_FORMAT_BC2_UNORM_SRGB:return VK_FORMAT_BC2_SRGB_BLOCK;
 case DXGI_FORMAT_BC3_TYPELESS:
 case DXGI_FORMAT_BC3_UNORM:return VK_FORMAT_BC3_UNORM_BLOCK;
 case DXGI_FORMAT_BC3_UNORM_SRGB:return VK_FORMAT_BC3_SRGB_BLOCK;
 case DXGI_FORMAT_BC4_TYPELESS:
 case DXGI_FORMAT_BC4_UNORM:return VK_FORMAT_BC4_UNORM_BLOCK;
 case DXGI_FORMAT_BC4_SNORM:return VK_FORMAT_BC4_SNORM_BLOCK;
 case DXGI_FORMAT_BC5_TYPELESS:
 case DXGI_FORMAT_BC5_UNORM:return VK_FORMAT_BC5_UNORM_BLOCK;
 case DXGI_FORMAT_BC5_SNORM:return VK_FORMAT_BC5_SNORM_BLOCK;
 case DXGI_FORMAT_BC6H_TYPELESS:
 case DXGI_FORMAT_BC6H_UF16:return VK_FORMAT_BC6H_UFLOAT_BLOCK;
 case DXGI_FORMAT_BC6H_SF16:return VK_FORMAT_BC6H_SFLOAT_BLOCK;
 case DXGI_FORMAT_BC7_TYPELESS:
 case DXGI_FORMAT_BC7_UNORM:return VK_FORMAT_BC7_UNORM_BLOCK;
 case DXGI_FORMAT_BC7_UNORM_SRGB:return VK_FORMAT_BC7_SRGB_BLOCK;
 default:return VK_FORMAT_UNDEFINED;
 }
}
unsigned pixel_bytes(DXGI_FORMAT f) {
 if(f==DXGI_FORMAT_NV12)return 1;
 if(f==DXGI_FORMAT_P010)return 2;
 if(f>=DXGI_FORMAT_BC1_TYPELESS && f<=DXGI_FORMAT_BC1_UNORM_SRGB)return 8;
 if(f>=DXGI_FORMAT_BC4_TYPELESS && f<=DXGI_FORMAT_BC4_SNORM)return 8;
 if(block_compressed(f))return 16;
 if(f==DXGI_FORMAT_B5G6R5_UNORM || f==DXGI_FORMAT_B5G5R5A1_UNORM || f==DXGI_FORMAT_B4G4R4A4_UNORM)return 2;
 if(f>=DXGI_FORMAT_R32G32B32A32_TYPELESS && f<=DXGI_FORMAT_R32G32B32A32_SINT)return 16;
 if(f>=DXGI_FORMAT_R32G32B32_TYPELESS && f<=DXGI_FORMAT_R32G32B32_SINT)return 12;
 if(f>=DXGI_FORMAT_R16G16B16A16_TYPELESS && f<=DXGI_FORMAT_X32_TYPELESS_G8X24_UINT)return 8;
 if(f>=DXGI_FORMAT_R8G8_TYPELESS && f<=DXGI_FORMAT_R16_SINT)return 2;
 if(f>=DXGI_FORMAT_R8_TYPELESS && f<=DXGI_FORMAT_A8_UNORM)return 1;
 return 4;
}
VkImageAspectFlags aspects(DXGI_FORMAT f) {
 if(f==DXGI_FORMAT_D16_UNORM || f==DXGI_FORMAT_D32_FLOAT || f==DXGI_FORMAT_R24_UNORM_X8_TYPELESS || f==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS)return VK_IMAGE_ASPECT_DEPTH_BIT;
 if(f==DXGI_FORMAT_X24_TYPELESS_G8_UINT || f==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT)return VK_IMAGE_ASPECT_STENCIL_BIT;
 if(f==DXGI_FORMAT_D24_UNORM_S8_UINT || f==DXGI_FORMAT_D32_FLOAT_S8X24_UINT || f==DXGI_FORMAT_R24G8_TYPELESS || f==DXGI_FORMAT_R32G8X24_TYPELESS)return VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT;
 return VK_IMAGE_ASPECT_COLOR_BIT;
}
static UINT memory_type(Device *d,UINT bits,VkMemoryPropertyFlags wanted) {
 for(UINT i=0;i<d->memory.memoryTypeCount;i++)if((bits&(1u<<i)) && (d->memory.memoryTypes[i].propertyFlags&wanted)==wanted)return i;
 return ~0u;
}
bool buffer_create(Device *d,Storage &s,VkDeviceSize size,VkBufferUsageFlags usage,bool readback,bool host_visible) {
 VkBufferUsageFlags required=usage|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
 auto best=d->buffer_order.end();
 auto first=std::lower_bound(d->buffer_order.begin(),d->buffer_order.end(),std::max<VkDeviceSize>(size,256),[&](uint16_t slot,VkDeviceSize capacity){return d->buffer_cache[slot].capacity<capacity;});
 for(auto it=first;it!=d->buffer_order.end() && d->buffer_cache[*it].capacity<=std::max<VkDeviceSize>(4096,size*2);++it) {
   auto &entry=d->buffer_cache[*it];
   if(entry.size>std::max<VkDeviceSize>(4096,size*2) || (entry.usage&required)!=required || entry.readback!=readback || entry.host_visible!=host_visible)continue;
   if(best==d->buffer_order.end() || entry.size<d->buffer_cache[*best].size)best=it;
 }
 if(best!=d->buffer_order.end()) {
   UINT slot=*best;s=std::move(d->buffer_cache[slot]);d->buffer_cache[slot]={};d->buffer_cache_bytes-=s.size;d->buffer_order.erase(best);d->buffer_free[d->buffer_free_count++]=(uint16_t)slot;return true;
 }

 VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};ci.size=std::max<VkDeviceSize>(size,256);ci.usage=usage|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
 if(!check(d,d->vk.CreateBuffer(d->device,&ci,nullptr,&s.buffer)))return false;
 VkMemoryRequirements req;d->vk.GetBufferMemoryRequirements(d->device,s.buffer,&req);
 UINT type=~0u;
 if(host_visible) {
   type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|(readback?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));
   if(type==~0u)type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
   if(type==~0u)type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
 } else {
   type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
   if(type==~0u)type=memory_type(d,req.memoryTypeBits,0);
 }
 if(type==~0u){error(d,E_OUTOFMEMORY);return false;}
 VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=req.size;ai.memoryTypeIndex=type;
 s.size=req.size;s.capacity=ci.size;s.usage=ci.usage;s.memory_type=type;s.readback=readback;s.host_visible=host_visible;
 s.coherent=!!(d->memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
 if(!check(d,allocate_storage(d,ai,s.memory)) ||
    !check(d,d->vk.BindBufferMemory(d->device,s.buffer,s.memory,0)))return false;
 if(d->vk.GetDeviceMemoryOpaqueCaptureAddress){
   VkDeviceMemoryOpaqueCaptureAddressInfo info{VK_STRUCTURE_TYPE_DEVICE_MEMORY_OPAQUE_CAPTURE_ADDRESS_INFO};
   info.memory=s.memory;
   s.address=d->vk.GetDeviceMemoryOpaqueCaptureAddress(d->device,&info);
 }
 return !host_visible || check(d,d->vk.MapMemory(d->device,s.memory,0,VK_WHOLE_SIZE,0,&s.map));
}
static Batch *inflight_batch(Device *d,uint64_t serial) {
 if((d->recording || d->graphics_words) && serial==d->next_submit)return d;
 if(ready(d,serial))return nullptr;
 if(d->submitted==serial)return d;
 for(auto &b:d->pending)if(b.submitted==serial)return &b;
 return latest_batch(d).submitted>d->completed?&latest_batch(d):nullptr;
}
bool buffer_rename(Device *d,Resource *r) {
 Batch *batch=inflight_batch(d,r->storage.used);
 if(!batch){if(FAILED(d->failure))return false;if(r->storage.used<=d->completed)return true;if(!begin(d))return false;batch=d;}
 Storage next;
 if(!buffer_create(d,next,r->width,r->storage.usage,r->storage.readback,r->storage.host_visible)){storage_destroy(d,next);return false;}
 batch->transient_bytes+=r->storage.size;batch->renamed.push_back(std::move(r->storage));r->storage=std::move(next);r->generation++;resource_changed(d,r);return true;
}
void storage_destroy(Device *d,Storage &s) {
 if(s.map)d->vk.UnmapMemory(d->device,s.memory);
 if(s.buffer)d->vk.DestroyBuffer(d->device,s.buffer,nullptr);
 if(s.image)d->vk.DestroyImage(d->device,s.image,nullptr);
 if(s.memory)d->vk.FreeMemory(d->device,s.memory,nullptr);
 s={};
}
void buffer_recycle(Device *d,Storage &s) {
 if(s.buffer && s.size<=16777216 && d->buffer_cache_bytes+s.size<=67108864 && d->buffer_order.size()<384) {
   s.used=0;s.stages=0;s.access=0;d->buffer_cache_bytes+=s.size;UINT slot=d->buffer_free_count?d->buffer_free[--d->buffer_free_count]:d->buffer_next++;auto position=std::lower_bound(d->buffer_order.begin(),d->buffer_order.end(),s.capacity,[&](uint16_t index,VkDeviceSize capacity){return d->buffer_cache[index].capacity<capacity;});d->buffer_cache[slot]=std::move(s);d->buffer_order.insert(position,(uint16_t)slot);s={};
 } else storage_destroy(d,s);
}
void storage_recycle(Device *d,Storage &s) {
 if(Batch *batch=inflight_batch(d,s.used)){batch->temporary.push_back(std::move(s));s={};return;}
 if(s.used>d->completed && begin(d)){d->temporary.push_back(std::move(s));s={};return;}
 if(s.disposable){storage_destroy(d,s);return;}
 if(s.image && !s.external && s.memory && s.size<=33554432 && d->image_cache_bytes+s.size<=100663296 && d->image_cache.size()<64) {
   if(s.map){d->vk.UnmapMemory(d->device,s.memory);s.map=nullptr;}
   d->vk.DestroyImage(d->device,s.image,nullptr);s.image=VK_NULL_HANDLE;s.initialized=false;s.used=0;s.subresources=std::vector<AccessState>{};s.discarded=0;
   d->image_cache_bytes+=s.size;d->image_cache.push_back(std::move(s));s={};
 } else buffer_recycle(d,s);
}
bool sync_memory(Device *d,Storage &s,bool read,VkDeviceSize offset,VkDeviceSize size) {
 if(s.coherent)return true;
 VkDeviceSize atom=d->properties.limits.nonCoherentAtomSize,end=size==VK_WHOLE_SIZE?s.size:std::min(s.size,((offset+size+atom-1)/atom)*atom);
 offset=offset/atom*atom;
 VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};range.memory=s.memory;range.offset=offset;range.size=end-offset;
 return check(d,read?d->vk.InvalidateMappedMemoryRanges(d->device,1,&range):d->vk.FlushMappedMemoryRanges(d->device,1,&range));
}
Storage *upload_space(Device *d,VkDeviceSize size,VkDeviceSize &offset) {
 if(!begin(d))return nullptr;
 VkDeviceSize alignment=std::max<VkDeviceSize>(4,std::max(d->properties.limits.optimalBufferCopyOffsetAlignment,d->properties.limits.nonCoherentAtomSize));
 offset=(d->upload_offset+alignment-1)/alignment*alignment;
 if(!d->upload.buffer || offset+size>d->upload.capacity) {
   if(d->upload.buffer){d->transient_bytes+=d->upload.size;d->temporary.push_back(std::move(d->upload));}d->upload={};
   if(!buffer_create(d,d->upload,std::max<VkDeviceSize>(1048576,size),0))return nullptr;offset=0;
 }
 d->upload_offset=offset+size;return &d->upload;
}
bool ready(Device *d,uint64_t serial) {
 if(serial<=d->completed)return true;
 auto poll=[&](Batch &b) {
   if(b.submitted<=d->completed)return true;
   VkResult result=d->native_completion(d->device,b.native_fence,0);
   if(result==VK_SUCCESS)d->completed=std::max(d->completed,b.submitted);
   else if(result!=VK_NOT_READY){check(d,result);return false;}
   return true;
 };
 if(!poll(*d))return false;
 for(auto &b:d->pending)if(!poll(b))return false;
 return serial<=d->completed;
}
static bool retire(Device *d,Batch &b) {
 if(!b.submitted)return true;
 if(b.submitted>d->completed) {
   if(!check(d,d->native_completion(d->device,b.native_fence,10000000000ull)))return false;
 }
 d->completed=std::max(d->completed,b.submitted);b.submitted=0;b.native_fence=0;
 release_graphics_batch(d,b,false);
 for(auto f:b.retired_framebuffers)d->vk.DestroyFramebuffer(d->device,f,nullptr);b.retired_framebuffers.clear();
 for(auto &v:b.retired_views){if(v.image)d->vk.DestroyImageView(d->device,v.image,nullptr);if(v.buffer)d->vk.DestroyBufferView(d->device,v.buffer,nullptr);}b.retired_views.clear();
 for(auto sampler:b.retired_samplers)d->vk.DestroySampler(d->device,sampler,nullptr);b.retired_samplers.clear();
 for(auto query:b.retired_queries)d->vk.DestroyQueryPool(d->device,query,nullptr);b.retired_queries.clear();
 for(auto &s:b.renamed)buffer_recycle(d,s);b.renamed.clear();
 for(auto &s:b.temporary)storage_recycle(d,s);b.temporary.clear();
 for(auto pipeline:b.retired_pipelines)d->vk.DestroyPipeline(d->device,pipeline,nullptr);
 b.retired_pipelines.clear();
 for(auto &cache:b.descriptor_cache)cache.clear();
 b.allocated_descriptor_sets=0;
 b.upload_offset=0;b.transient_bytes=0;b.constants_offset=0;b.upload.used=0;b.upload.stages=0;b.upload.access=0;
 b.blit_constants.storage.used=0;b.blit_constants.storage.stages=0;b.blit_constants.storage.access=0;
 if(!b.vk_recorded)return true;
 b.vk_recorded=false;
 return check(d,d->vk.ResetCommandPool(d->device,b.commands,0)) && check(d,d->vk.ResetDescriptorPool(d->device,b.descriptors,0));
}
void drop_pending_clear(Device *d,Storage *s) {
 if(!s)return;
 s->clear_pending=0;
 s->clear_resource=nullptr;
 auto &v=d->pending_clears;
 v.erase(std::remove(v.begin(),v.end(),s),v.end());
}
void flush_pending_clear(Device *d,Storage &s) {
 if(!s.clear_pending)return;
 VkImageAspectFlags mask=s.clear_pending;
 VkClearValue value=s.clear_value;
 UINT lv=s.clear_level,ly=s.clear_layer,lys=s.clear_layers;
 Resource *cr=s.clear_resource;
 drop_pending_clear(d,&s);
 if(mask==VK_IMAGE_ASPECT_COLOR_BIT && !lv && !ly && lys==1 && cr && !d->recording &&
    clear_native_surface(d,cr,value.color.float32,nullptr,0))return;
 access(d,s,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,lv,1,ly,lys);
 VkImageSubresourceRange range{mask,lv,1,ly,lys};
 if(mask&VK_IMAGE_ASPECT_COLOR_BIT)
   d->vk.CmdClearColorImage(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,&value.color,1,&range);
 else
   d->vk.CmdClearDepthStencilImage(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,&value.depthStencil,1,&range);
}
void flush_all_clears(Device *d) {
 while(!d->pending_clears.empty()) {
   Storage *s=d->pending_clears.back();
   d->pending_clears.pop_back();
   if(s->clear_pending)flush_pending_clear(d,*s);
 }
}
bool acquire_graphics_batch(Device *d) {
 if(d->recording && !flush(d))return false;
 if(d->graphics_words && !submit_graphics_batch(d))return false;
 if(!check(d,d->native_completion(d->device,0,0)))return false;
 if(d->submitted>d->completed) {
   VkResult result=d->native_completion(d->device,d->native_fence,0);
   if(result==VK_SUCCESS)d->completed=d->submitted;
   else if(result==VK_NOT_READY) {
     for(auto &b:d->pending)if(b.submitted<=d->completed) {
       std::swap(static_cast<Batch &>(*d),b);
       break;
     }
   } else return check(d,result);
 }
 return retire(d,*d);
}
bool begin(Device *d) {
 if(FAILED(d->failure) || (d->graphics_words && !submit_graphics_batch(d)))return false;
 if(d->recording)return true;
 if(any_submitted(d)) {
   ready(d,latest_batch(d).submitted);
   if(FAILED(d->failure))return false;
   for(auto &b:d->pending)if(b.submitted && b.submitted<=d->completed && !retire(d,b))return false;
 }
 if(!check(d,d->native_completion(d->device,0,0)) || !retire(d,*d))return false;
 d->bound_pipeline=VK_NULL_HANDLE;d->bound_sets={};d->bound_offsets={};d->bound={};
 VkCommandBufferBeginInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};ci.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
 d->recording=check(d,d->vk.BeginCommandBuffer(d->cmd,&ci));d->vk_recorded=d->recording;return d->recording;
}
void end_pass(Device *d) {
 if(!d->render_pass)return;
 d->vk.CmdEndRenderPass(d->cmd);d->render_pass=false;d->bound.repeat_indexed=false;d->pass_views.clear();
}
void access(Device *d,Storage &s,VkPipelineStageFlags stages,VkAccessFlags mask,bool attachment,UINT level,UINT levels,UINT layer,UINT layers) {
 if(s.clear_pending && (!attachment || s.clear_level!=level || s.clear_layer!=layer || s.clear_layers!=layers))
   flush_pending_clear(d,s);
 if(!begin(d))return;
 if(stages&VK_PIPELINE_STAGE_TRANSFER_BIT)end_pass(d);
 const VkAccessFlags writes=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT|VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
 auto &barriers=d->image_barriers;barriers.clear();VkPipelineStageFlags sources=0;
 auto barrier=[&](AccessState &state,const VkImageSubresourceRange &range,bool external) {
   VkPipelineStageFlags source=state.stages;VkAccessFlags previous=state.mask;
   if(external){source|=VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT;previous|=writes;}
   bool transition=s.image && !state.initialized;
   bool hazard=external || ((previous && ((previous|mask)&writes)) && !(attachment && d->render_pass && previous==mask && source==stages));
   if(transition || hazard) {
     end_pass(d);
     if(s.image) {
       VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.srcAccessMask=previous;b.dstAccessMask=mask;
       b.oldLayout=transition?(s.address || s.map?VK_IMAGE_LAYOUT_PREINITIALIZED:VK_IMAGE_LAYOUT_UNDEFINED):VK_IMAGE_LAYOUT_GENERAL;b.newLayout=VK_IMAGE_LAYOUT_GENERAL;
       b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=s.image;b.subresourceRange=range;
       barriers.push_back(b);sources|=source?source:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;state.initialized=true;
     } else {
       VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};b.srcAccessMask=previous;b.dstAccessMask=mask;
       b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.buffer=s.buffer;b.size=VK_WHOLE_SIZE;
       d->vk.CmdPipelineBarrier(d->cmd,source?source:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,stages,0,0,nullptr,1,&b,0,nullptr);
     }
     source=0;previous=0;
   }
   state.stages=source|stages;state.mask=previous|mask;state.used=d->next_submit;
 };
 if(!s.subresources.empty()) {
   UINT count=(UINT)s.subresources.size()/s.levels;
   levels=std::min(levels,s.levels-level);layers=std::min(layers,count-layer);
   for(UINT a=layer;a<layer+layers;a++)for(UINT m=level;m<level+levels;m++)barrier(s.subresources[a*s.levels+m],{s.aspects,m,1,a,1},false);
   s.stages|=stages;s.access|=mask;
 } else {
   AccessState state{s.stages,s.access,s.used,s.initialized};AccessState *shared=s.external?&d->shared_access[s.address]:nullptr;
   if(shared){state.stages=shared->stages;state.mask=shared->mask;state.used=shared->used;}
   barrier(state,{s.aspects,0,VK_REMAINING_MIP_LEVELS,0,VK_REMAINING_ARRAY_LAYERS},shared && (shared->used!=d->next_submit || (s.aspects&VK_IMAGE_ASPECT_PLANE_0_BIT)));
   s.stages=state.stages;s.access=state.mask;s.initialized=state.initialized;if(shared)*shared=state;
 }
 if(!barriers.empty())d->vk.CmdPipelineBarrier(d->cmd,sources,stages,0,0,nullptr,0,nullptr,(UINT)barriers.size(),barriers.data());
 s.used=d->next_submit;if(!attachment)s.discarded=0;
 if((s.map || s.external) && (mask&writes)){d->export_stages|=stages;d->export_access|=mask&writes;}
}
bool flush(Device *d,bool wait) {
 if(!d->pending_clears.empty())flush_all_clears(d);
 if(FAILED(d->failure) || (d->graphics_words && !submit_graphics_batch(d)))return false;
 if(d->recording) {
   end_pass(d);
   if(d->export_stages) {
     VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};b.srcAccessMask=d->export_access;b.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
     d->vk.CmdPipelineBarrier(d->cmd,d->export_stages,VK_PIPELINE_STAGE_HOST_BIT,0,1,&b,0,nullptr,0,nullptr);d->export_stages=0;d->export_access=0;
   }
   if(!check(d,d->vk.EndCommandBuffer(d->cmd)))return false;
   d->recording=false;
   if(!check(d,d->native_submit(d->queue,d->cmd,&d->native_fence)))return false;
   d->submitted=d->next_submit++;
   advance_batch(d);
 }
 if(!wait)return true;
 Batch &last=latest_batch(d);
 if(last.submitted>d->completed) {
   if(!check(d,d->native_completion(d->device,last.native_fence,10000000000ull)))return false;
   d->completed=last.submitted;
 }
 for(int i=(int)d->pending.size()-1;i>=0;i--)if(!retire(d,d->pending[i]))return false;
 return retire(d,*d);
}
bool wddm_sync(Device *d) {
 return !d->sync_wddm || check(d,d->sync_wddm(d->device));
}
bool wait_for(Device *d,uint64_t serial,bool wait) {
 if(FAILED(d->failure))return false;
 if(serial==d->next_submit && !flush(d))return false;
 if(ready(d,serial))return true;
 if(FAILED(d->failure))return false;
 if(wait) {
   if(d->submitted==serial)return retire(d,*d);
   for(auto &b:d->pending)if(b.submitted==serial)return retire(d,b);
 }
 d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return false;
}
static VkImageCreateInfo image_info(Resource *r,bool linear) {
 VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
 ci.imageType=r->dimension==D3D10DDIRESOURCE_TEXTURE1D?VK_IMAGE_TYPE_1D:r->dimension==D3D10DDIRESOURCE_TEXTURE3D?VK_IMAGE_TYPE_3D:VK_IMAGE_TYPE_2D;
 ci.format=r->vkformat;ci.extent={r->width,r->height,r->depth};ci.mipLevels=r->levels;ci.arrayLayers=r->layers;ci.samples=r->samples;
 ci.tiling=linear?VK_IMAGE_TILING_LINEAR:VK_IMAGE_TILING_OPTIMAL;
 ci.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
 if(planar(r->format)) {
   ci.flags|=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT|VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
   if(r->bind&D3D10_DDI_BIND_RENDER_TARGET)ci.usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
 }
 else if(r->bind&D3D10_DDI_BIND_RENDER_TARGET)ci.usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
 if(r->bind&D3D10_DDI_BIND_DEPTH_STENCIL)ci.usage|=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
 if(r->bind&D3D11_DDI_BIND_UNORDERED_ACCESS)ci.usage|=VK_IMAGE_USAGE_STORAGE_BIT;
 ci.initialLayout=linear?VK_IMAGE_LAYOUT_PREINITIALIZED:VK_IMAGE_LAYOUT_UNDEFINED;
 if(typeless(r->format) || linear || ((r->bind&D3D10_DDI_BIND_DEPTH_STENCIL) && (r->bind&D3D10_DDI_BIND_SHADER_RESOURCE)))ci.flags|=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
 if(r->dimension==D3D10DDIRESOURCE_TEXTURECUBE)ci.flags|=VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
 if(r->dimension==D3D10DDIRESOURCE_TEXTURE3D && (r->bind&D3D10_DDI_BIND_RENDER_TARGET))ci.flags|=VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
 return ci;
}
bool ubwc_image(Device *d,Resource *r,const A830_RESOURCE &layout) {
 if(!d->image_surface || !A830UbwcLayout(&layout))return false;
 auto ci=image_info(r,false);
 ci.initialLayout=VK_IMAGE_LAYOUT_PREINITIALIZED;
 VkImage image{};
 if(d->vk.CreateImage(d->device,&ci,nullptr,&image)!=VK_SUCCESS)return false;
 VkMemoryRequirements req{};
 d->vk.GetImageMemoryRequirements(d->device,image,&req);
 A830Surface s{};
 if(req.size==layout.Size && req.alignment<=4096 && d->image_surface(image,&s) && s.tileMode==3 &&
    !s.flagsAddress && s.flagsPitch==A830MetaPitch(layout.Width) && s.flagsBytes==A830MetaBytes(layout.Width,layout.Height) &&
    s.address==s.flagsBytes && s.pitch==layout.Pitch && s.layerBytes==layout.Size-s.flagsBytes) {
   r->storage.image=image;
   return true;
 }
 d->vk.DestroyImage(d->device,image,nullptr);
 return false;
}
bool image_layout(Device *d,Resource *r,UINT *pitch,UINT *size) {
 auto ci=image_info(r,true);
 ImageLayoutKey key{ci.flags,ci.imageType,ci.format,ci.extent.width,ci.extent.height,ci.extent.depth,ci.mipLevels,ci.arrayLayers,ci.usage,(VkImageAspectFlags)(planar(r->format)?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_COLOR_BIT)};
 auto found=d->image_layouts.find(key);if(found!=d->image_layouts.end()){*pitch=found->second[0];*size=found->second[1];return true;}
 VkImage image=VK_NULL_HANDLE;
 if(!check(d,d->vk.CreateImage(d->device,&ci,nullptr,&image)))return false;
 VkMemoryRequirements req{};d->vk.GetImageMemoryRequirements(d->device,image,&req);
 VkImageSubresource sub{};sub.aspectMask=planar(r->format)?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_COLOR_BIT;
 VkSubresourceLayout layout{};d->vk.GetImageSubresourceLayout(d->device,image,&sub,&layout);
 d->vk.DestroyImage(d->device,image,nullptr);
 if(req.size>(r->format==DXGI_FORMAT_P010?0x8000000u:0x4000000u) || layout.rowPitch>UINT_MAX || layout.offset){error(d,E_OUTOFMEMORY);return false;}
 *pitch=(UINT)layout.rowPitch;*size=(UINT)req.size;d->image_layouts.emplace(key,std::array<UINT,2>{*pitch,*size});return true;
}
bool image_create(Device *d,Resource *r,uint64_t address,unsigned size) {
 bool ubwc=r->storage.image!=VK_NULL_HANDLE;
 bool decoder=(r->bind&D3D11_DDI_BIND_DECODER)!=0;
 auto ci=image_info(r,(address && !ubwc) || decoder);
 if(r->samples!=VK_SAMPLE_COUNT_1_BIT) {
   VkImageFormatProperties properties{};
   if(d->vk.GetPhysicalDeviceImageFormatProperties(d->physical,ci.format,ci.imageType,ci.tiling,ci.usage,ci.flags,&properties)!=VK_SUCCESS ||
      !(properties.sampleCounts&r->samples)) {
     error(d,DXGI_ERROR_UNSUPPORTED);
     return false;
   }
 }
 bool mapped=false;
 if(!address && r->cpu_access && r->dimension==D3D10DDIRESOURCE_TEXTURE2D && r->levels==1 && r->layers==1 && !planar(r->format) && aspects(r->format)==VK_IMAGE_ASPECT_COLOR_BIT && r->vkformat!=VK_FORMAT_UNDEFINED) {
   VkImageFormatProperties props{};
   mapped=d->vk.GetPhysicalDeviceImageFormatProperties(d->physical,ci.format,ci.imageType,VK_IMAGE_TILING_LINEAR,ci.usage,ci.flags,&props)==VK_SUCCESS && r->width<=props.maxExtent.width && r->height<=props.maxExtent.height;
   if(mapped){ci.tiling=VK_IMAGE_TILING_LINEAR;ci.initialLayout=VK_IMAGE_LAYOUT_PREINITIALIZED;}
 }
 if(!ubwc && !check(d,d->vk.CreateImage(d->device,&ci,nullptr,&r->storage.image)))return false;
 VkMemoryRequirements req;d->vk.GetImageMemoryRequirements(d->device,r->storage.image,&req);
 bool readback=mapped && (r->cpu_access&D3D10_DDI_CPU_ACCESS_READ);
 UINT type=memory_type(d,req.memoryTypeBits,mapped?VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|(readback?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:VK_MEMORY_PROPERTY_HOST_COHERENT_BIT):VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
 if(type==~0u)type=memory_type(d,req.memoryTypeBits,mapped?VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT:0);
 if(type==~0u || (address && req.size>size)){error(d,E_OUTOFMEMORY);return false;}
 VkMemoryOpaqueCaptureAddressAllocateInfo replay{VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO};replay.opaqueCaptureAddress=address;
 VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};dedicated.image=r->storage.image;dedicated.pNext=address?&replay:nullptr;
 VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.pNext=address?&dedicated:nullptr;ai.allocationSize=address?size:req.size;ai.memoryTypeIndex=type;
 r->storage.levels=r->levels;if(!address && r->levels*r->layers>1)r->storage.subresources.resize((size_t)r->levels*r->layers);
 r->storage.size=ai.allocationSize;r->storage.memory_type=type;r->storage.external=address!=0;r->storage.address=address;r->storage.aspects=aspects(r->format);
 if(!address) {
   auto best=d->image_cache.end();
   for(auto it=d->image_cache.begin();it!=d->image_cache.end();++it) {
     if(it->memory_type!=type || it->size<req.size || it->size>std::max<VkDeviceSize>(1048576,req.size*2))continue;
     if(best==d->image_cache.end() || it->size<best->size)best=it;
   }
   if(best!=d->image_cache.end()){r->storage.memory=best->memory;r->storage.size=best->size;d->image_cache_bytes-=best->size;d->image_cache.erase(best);}
 }
 if(!r->storage.memory && !check(d,allocate_storage(d,ai,r->storage.memory,!address)))return false;
 if(!check(d,d->vk.BindImageMemory(d->device,r->storage.image,r->storage.memory,0)))return false;
 if(d->image_surface)d->image_surface(r->storage.image,&r->storage.surface);
 if(mapped) {
   r->storage.coherent=!!(d->memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
   if(!check(d,d->vk.MapMemory(d->device,r->storage.memory,0,VK_WHOLE_SIZE,0,&r->storage.map)))return false;
 }
 if(decoder && !address) {
   VkDeviceMemoryOpaqueCaptureAddressInfo info{VK_STRUCTURE_TYPE_DEVICE_MEMORY_OPAQUE_CAPTURE_ADDRESS_INFO};info.memory=r->storage.memory;
   r->storage.address=d->vk.GetDeviceMemoryOpaqueCaptureAddress(d->device,&info);
 }
 if(ubwc) {
   const auto &s=r->storage.surface;
   if(!address || s.flagsAddress!=address || s.address!=address+s.flagsBytes || s.pitch!=r->pitch ||
      uint64_t(s.flagsBytes)+s.layerBytes>size){error(d,E_INVALIDARG);return false;}
 } else if(address) {
   VkImageSubresource sub{};sub.aspectMask=planar(r->format)?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_COLOR_BIT;VkSubresourceLayout layout{};
   d->vk.GetImageSubresourceLayout(d->device,r->storage.image,&sub,&layout);
   if(layout.rowPitch!=r->pitch || layout.offset){error(d,E_INVALIDARG);return false;}
 }
 return true;
}
void resource_changed(Device *d,Resource *r) {
 d->bound.repeat_indexed=false;
 for(UINT stage=0;stage<ShaderStageCount;stage++)if(auto shader=d->shaders[stage]) {
   for(UINT i:shader->data->cb)if(d->cb[stage][i]==r)d->descriptor_dirty[stage]=true;
   for(UINT i:shader->data->textures) {
     View *v=d->textures[stage][i];if(!v)v=&d->dummy_view;
     if(v->resource==r)d->descriptor_dirty[stage]=true;
   }
 }
 for(UINT i=0;i<d->target_count;i++)if(d->targets[i] && d->targets[i]->resource==r)d->targets_dirty=true;
 if(d->depth_view && d->depth_view->resource==r)d->targets_dirty=true;
}
void view_changed(Device *d,View *v) {
 for(UINT stage=0;stage<ShaderStageCount;stage++)if(auto shader=d->shaders[stage])
   for(UINT i:shader->data->textures)if((d->textures[stage][i]?d->textures[stage][i]:&d->dummy_view)==v)d->descriptor_dirty[stage]=true;
 if(d->depth_view==v)d->targets_dirty=true;
 for(UINT i=0;i<d->target_count;i++)if(d->targets[i]==v)d->targets_dirty=true;
}
void view_destroy(Device *d,View *v) {
 if(v->image && v->resource && v->resource->pageable) {
   if(v->generation<=v->resource->retired_generation)v->image=VK_NULL_HANDLE;
   else std::erase(v->resource->resident_views,v->image);
 }
 if(v->image || v->buffer) {
   while(auto framebuffer=d->framebuffers.first_using(v->image)) {
      auto it=d->framebuffers.find(*framebuffer->key);
      if(begin(d))d->retired_framebuffers.push_back(it->second.handle);else d->vk.DestroyFramebuffer(d->device,it->second.handle,nullptr);
     d->framebuffers.erase(it);
   }
   if((d->recording || any_submitted(d)) && begin(d))d->retired_views.push_back({v->image,v->buffer});
   else {if(v->image)d->vk.DestroyImageView(d->device,v->image,nullptr);if(v->buffer)d->vk.DestroyBufferView(d->device,v->buffer,nullptr);}
 }
 v->image=VK_NULL_HANDLE;v->buffer=VK_NULL_HANDLE;v->generation=0;view_changed(d,v);
}
View *blit_view(Device *d,Resource *r,UINT sub,bool sampled) {
 auto &views=sampled?r->blit_sources:r->blit_targets;
 UINT level=sub%r->levels,layer=sub/r->levels;
 for(auto &v:views)if(v.level==level && v.layer==layer && v.format==r->format)return view_create(d,&v,sampled)?&v:nullptr;
 View v;v.resource=r;v.format=r->format;v.level=level;v.layer=layer;
 views.push_back(v);auto *out=&views.back();return view_create(d,out,sampled)?out:nullptr;
}
bool view_create(Device *d,View *v,bool sampled,bool flat) {
 if(!v || !v->resource)return false;
 if(!restore_image(d,v->resource))return false;
 if(v->generation==v->resource->generation && (v->image||v->buffer))return true;
 if(v->image||v->buffer)view_destroy(d,v);
 Resource *r=v->resource;
 if(r->storage.buffer) {
   bool structured=r->stride && v->format==DXGI_FORMAT_UNKNOWN;
   VkDeviceSize stride=structured?r->stride:pixel_bytes(v->format);
   VkBufferUsageFlags2CreateInfo usage{VK_STRUCTURE_TYPE_BUFFER_USAGE_FLAGS_2_CREATE_INFO};
   usage.usage=v->unordered?VK_BUFFER_USAGE_2_STORAGE_TEXEL_BUFFER_BIT:VK_BUFFER_USAGE_2_UNIFORM_TEXEL_BUFFER_BIT;
   VkBufferViewCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO,&usage};
   ci.buffer=r->storage.buffer;ci.format=structured?VK_FORMAT_R32_UINT:format(v->format);
   ci.offset=v->first*stride;ci.range=v->count?v->count*stride:VK_WHOLE_SIZE;
   const auto &alignment=d->texel_alignment;
   VkDeviceSize required=v->unordered?alignment.storageTexelBufferOffsetAlignmentBytes:alignment.uniformTexelBufferOffsetAlignmentBytes;
   if(v->unordered?alignment.storageTexelBufferOffsetSingleTexelAlignment:alignment.uniformTexelBufferOffsetSingleTexelAlignment)
     required=std::min(required,structured?VkDeviceSize{4}:stride==3 || stride==6 || stride==12?stride/3:stride);
   if(ci.format==VK_FORMAT_UNDEFINED || !required || ci.offset%required || ci.offset>=r->width ||
      (ci.range!=VK_WHOLE_SIZE && ci.range>r->width-ci.offset)) {
     error(d,E_INVALIDARG);
     return false;
   }
   if(!check(d,d->vk.CreateBufferView(d->device,&ci,nullptr,&v->buffer)))return false;
 } else {
   VkImageViewMinLodCreateInfoEXT min_lod{VK_STRUCTURE_TYPE_IMAGE_VIEW_MIN_LOD_CREATE_INFO_EXT};
   min_lod.minLod=r->min_lod;
   VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
   if(sampled && d->min_lod && r->min_lod>0.0f)ci.pNext=&min_lod;
   ci.image=r->storage.image;ci.format=format(v->format);
   ci.viewType=r->dimension==D3D10DDIRESOURCE_TEXTURE1D?(r->layers>1?VK_IMAGE_VIEW_TYPE_1D_ARRAY:VK_IMAGE_VIEW_TYPE_1D):r->dimension==D3D10DDIRESOURCE_TEXTURE3D?(!sampled && !v->unordered?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_3D):r->layers>1?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D;
   if(sampled && v->cube_array)ci.viewType=VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
   else if(sampled && (v->cube || r->dimension==D3D10DDIRESOURCE_TEXTURECUBE))ci.viewType=VK_IMAGE_VIEW_TYPE_CUBE;
   if(flat)ci.viewType=VK_IMAGE_VIEW_TYPE_2D;
   VkImageAspectFlags aspect=aspects(v->format);
   if(sampled && (r->bind&D3D10_DDI_BIND_DEPTH_STENCIL)) {
     if(v->format==DXGI_FORMAT_X24_TYPELESS_G8_UINT || v->format==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT) {
       ci.format=r->vkformat;aspect=VK_IMAGE_ASPECT_STENCIL_BIT;
     } else if(v->format==DXGI_FORMAT_R32_FLOAT || v->format==DXGI_FORMAT_R16_UNORM ||
               v->format==DXGI_FORMAT_R24_UNORM_X8_TYPELESS || v->format==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS) {
       ci.format=r->vkformat;aspect=VK_IMAGE_ASPECT_DEPTH_BIT;
     }
   }
   ci.subresourceRange={aspect,v->level,v->levels,v->layer,v->layers};
   if(planar(r->format)) {
     DXGI_FORMAT y=r->format==DXGI_FORMAT_P010?DXGI_FORMAT_R16_UNORM:DXGI_FORMAT_R8_UNORM,uv=r->format==DXGI_FORMAT_P010?DXGI_FORMAT_R16G16_UNORM:DXGI_FORMAT_R8G8_UNORM;
     if(v->format!=y && v->format!=uv){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
     ci.subresourceRange.aspectMask=v->format==y?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_PLANE_1_BIT;
   }
   if(!check(d,d->vk.CreateImageView(d->device,&ci,nullptr,&v->image)))return false;
   v->mip={};
   if(sampled && r->levels>1 && v->levels==1 && d->image_mip && r->layers==1)
     d->image_mip(r->storage.image,v->level,&v->mip);
   if(r->pageable)r->resident_views.push_back(v->image);
 }
 v->generation=r->generation;view_changed(d,v);return true;
}
static HRESULT WINAPI host_create(void *user,HANDLE event,HANDLE *context,void **page,void **waiter) {
 Device *d=(Device *)user;A830_CONTEXT_DATA data={A830_ABI_VERSION,0,(GPU_U64)(uintptr_t)event,0};
 D3DDDICB_CREATECONTEXT c{};c.EngineAffinity=1;c.pPrivateDriverData=&data;c.PrivateDriverDataSize=sizeof(data);
 HRESULT hr=d->callbacks.pfnCreateContextCb(d->runtime,&c);if(FAILED(hr))return hr;
 d->allocation_list=c.pAllocationList;d->allocation_capacity=c.AllocationListSize;
 d->context=c.hContext;*context=c.hContext;d->command_buffer=c.pCommandBuffer;d->command_buffer_size=c.CommandBufferSize;
 if(!data.CompletionPage) {
   A830_CONTEXT_QUERY q={A830_ABI_VERSION,0,0};D3DDDICB_ESCAPE e{};e.hDevice=d->runtime;e.hContext=d->context;e.pPrivateDriverData=&q;e.PrivateDriverDataSize=sizeof(q);
   hr=d->callbacks.pfnEscapeCb(d->adapter,&e);if(FAILED(hr))return hr;data.CompletionPage=q.CompletionPage;
 }
 *page=(void *)(uintptr_t)data.CompletionPage;
 if(waiter) {
   *waiter=nullptr;
   A830_CONTEXT_QUERY wq={A830_ABI_VERSION,1,0};D3DDDICB_ESCAPE we{};we.hDevice=d->runtime;we.hContext=d->context;we.pPrivateDriverData=&wq;we.PrivateDriverDataSize=sizeof(wq);
   if(SUCCEEDED(d->callbacks.pfnEscapeCb(d->adapter,&we)) && wq.CompletionPage)*waiter=(void *)(uintptr_t)wq.CompletionPage;
 }
 A830_COMPLETION status;
 return a830_read_completion((volatile A830_COMPLETION *)*page,&status) && !status.Status?S_OK:DXGI_ERROR_DEVICE_REMOVED;
}
static HRESULT WINAPI host_begin_render(void *user,UINT size,void **commands) {
 Device *d=(Device *)user;EnterCriticalSection(&d->lock);
 if(!d->command_buffer || size>d->command_buffer_size){LeaveCriticalSection(&d->lock);return E_INVALIDARG;}
 *commands=d->command_buffer;return S_OK;
}
static HRESULT WINAPI host_end_render(void *user,UINT size) {
 Device *d=(Device *)user;
 if(!size){LeaveCriticalSection(&d->lock);return E_INVALIDARG;}
 D3DDDICB_RENDER r{};r.hContext=d->context;r.CommandLength=size;
 if(d->present_write) {
   if(!d->allocation_list || !d->allocation_capacity){LeaveCriticalSection(&d->lock);return E_FAIL;}
   auto &entry=d->allocation_list[0];
   entry={};entry.hAllocation=d->present_write;entry.WriteOperation=1;
   r.NumAllocations=1;
 }
 HRESULT hr=d->callbacks.pfnRenderCb(d->runtime,&r);
 if(SUCCEEDED(hr)) {
   d->allocation_list=r.pNewAllocationList;d->allocation_capacity=r.NewAllocationListSize;
   d->command_buffer=r.pNewCommandBuffer;d->command_buffer_size=r.NewCommandBufferSize;
 }
 LeaveCriticalSection(&d->lock);return hr;
}
static void WINAPI host_destroy(void *user) {
 Device *d=(Device *)user;if(d->context){D3DDDICB_DESTROYCONTEXT c={d->context};d->callbacks.pfnDestroyContextCb(d->runtime,&c);d->context=nullptr;}
}
static HRESULT WINAPI host_synchronize(void *user,unsigned object,uint64_t value,BOOL signal) {
 Device *d=(Device *)user;EnterCriticalSection(&d->lock);HRESULT hr=E_NOINTERFACE;
 if(signal && d->callbacks.pfnSignalSynchronizationObject2Cb) {
   D3DDDICB_SIGNALSYNCHRONIZATIONOBJECT2 p{};p.hContext=d->context;p.ObjectCount=1;p.ObjectHandleArray[0]=object;p.FenceValue=value;
   hr=d->callbacks.pfnSignalSynchronizationObject2Cb(d->runtime,&p);
 } else if(!signal && d->callbacks.pfnWaitForSynchronizationObject2Cb) {
   D3DDDICB_WAITFORSYNCHRONIZATIONOBJECT2 p{};p.hContext=d->context;p.ObjectCount=1;p.ObjectHandleArray[0]=object;p.FenceValue=value;
   hr=d->callbacks.pfnWaitForSynchronizationObject2Cb(d->runtime,&p);
 }
 LeaveCriticalSection(&d->lock);return hr;
}
bool initialize(Device *d) {
 d->desktop_compositor=GetModuleHandleW(L"dwmcore.dll")!=nullptr;
 d->basic_ui=!d->desktop_compositor && (GetModuleHandleW(L"Windows.UI.Xaml.dll") || GetModuleHandleW(L"Microsoft.UI.Xaml.dll"));
 HMODULE self=nullptr;WCHAR path[MAX_PATH];
 if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)(uintptr_t)initialize,&self) || !GetModuleFileNameW(self,path,MAX_PATH))return false;
 WCHAR *tail=wcsrchr(path,L'\\');if(!tail)return false;tail[1]=0;wcscat(path,A830_MODULE(L"vulkan_freedreno"));
 d->module=LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);if(!d->module){error(d,E_FAIL);return false;}
 auto set=(A830_SET_HOST)GetProcAddress(d->module,"A830SetHost");
 d->graphics_pipeline=reinterpret_cast<Device::GraphicsPipeline>(GetProcAddress(d->module,"A830GraphicsPipeline"));
 d->shader_stage_key=reinterpret_cast<Device::ShaderStageKey>(GetProcAddress(d->module,"A830ShaderStageKey"));
 d->native_submit=reinterpret_cast<Device::Submit>(GetProcAddress(d->module,"A830Submit"));
 d->native_completion=reinterpret_cast<Device::Completion>(GetProcAddress(d->module,"A830Completion"));
 d->sync_wddm=reinterpret_cast<Device::SyncWddm>(GetProcAddress(d->module,"A830SyncWddm"));
 auto gpa=(PFN_vkGetInstanceProcAddr)GetProcAddress(d->module,"vk_icdGetInstanceProcAddr");
 if(!gpa)gpa=(PFN_vkGetInstanceProcAddr)GetProcAddress(d->module,"vkGetInstanceProcAddr");
 if(!set || !gpa || !d->graphics_pipeline || !d->shader_stage_key || !d->native_submit || !d->native_completion){error(d,E_FAIL);return false;}
 auto create=(PFN_vkCreateInstance)gpa(nullptr,"vkCreateInstance");
 VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.pApplicationName="A830 Direct DDI";app.apiVersion=VK_API_VERSION_1_3;
 VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ici.pApplicationInfo=&app;
 if(!create || !check(d,create(&ici,nullptr,&d->instance)))return false;
#define LOAD_INSTANCE(name) d->vk.name=(PFN_vk##name)gpa(d->instance,"vk" #name);
 VK_FUNCTIONS(LOAD_INSTANCE)
#undef LOAD_INSTANCE
 UINT count=0;if(!check(d,d->vk.EnumeratePhysicalDevices(d->instance,&count,nullptr))||!count)return false;
 std::vector<VkPhysicalDevice> devices(count);d->vk.EnumeratePhysicalDevices(d->instance,&count,devices.data());d->physical=devices[0];
 d->texel_alignment.pNext=&d->xfb_properties;
 d->xfb_properties.pNext=&d->divisor_properties;
 VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&d->texel_alignment};
 d->vk.GetPhysicalDeviceProperties2(d->physical,&properties);d->properties=properties.properties;
 if((d->properties.deviceID & 0xfffffffeu)==0x44050000u)
   d->draw_triangles=reinterpret_cast<Device::DrawTriangles>(GetProcAddress(d->module,"A830DrawTris"));
 d->vk.GetPhysicalDeviceMemoryProperties(d->physical,&d->memory);
 VkPhysicalDeviceVertexAttributeDivisorFeaturesKHR divisor_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_KHR};
 VkPhysicalDeviceImageViewMinLodFeaturesEXT min_lod_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_VIEW_MIN_LOD_FEATURES_EXT,&divisor_feat};
 VkPhysicalDeviceTransformFeedbackFeaturesEXT xfb_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT,&min_lod_feat};
 VkPhysicalDeviceRobustness2FeaturesEXT robustness{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT,&xfb_feat};
 VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,&robustness};
 VkPhysicalDeviceFeatures2 features2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};features2.pNext=&ycbcr;d->vk.GetPhysicalDeviceFeatures2(d->physical,&features2);
 const auto &supported=features2.features;
 d->null_descriptors=robustness.nullDescriptor;
 d->transform_feedback=xfb_feat.transformFeedback;
 d->min_lod=min_lod_feat.minLod;
 d->instance_divisor=d->divisor_properties.supportsNonZeroFirstInstance && divisor_feat.vertexAttributeInstanceRateDivisor;
 d->instance_zero_divisor=d->instance_divisor && divisor_feat.vertexAttributeInstanceRateZeroDivisor;
 void *next_feat=nullptr;
 if(d->instance_divisor){divisor_feat.pNext=next_feat;next_feat=&divisor_feat;}
 if(d->min_lod){min_lod_feat.pNext=next_feat;next_feat=&min_lod_feat;}
 if(d->transform_feedback){xfb_feat.pNext=next_feat;next_feat=&xfb_feat;}
 if(d->null_descriptors){robustness.pNext=next_feat;next_feat=&robustness;}
 VkPhysicalDeviceMaintenance5FeaturesKHR maintenance{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR,next_feat,VK_TRUE};ycbcr.pNext=&maintenance;
 VkPhysicalDeviceFeatures features{};features.robustBufferAccess=supported.robustBufferAccess;features.independentBlend=supported.independentBlend;features.dualSrcBlend=supported.dualSrcBlend;features.geometryShader=supported.geometryShader;features.samplerAnisotropy=supported.samplerAnisotropy;features.depthClamp=supported.depthClamp;features.fillModeNonSolid=supported.fillModeNonSolid;features.occlusionQueryPrecise=supported.occlusionQueryPrecise;
 features.sampleRateShading=supported.sampleRateShading;
 features.tessellationShader=supported.tessellationShader;
 features.drawIndirectFirstInstance=supported.drawIndirectFirstInstance;
 features.multiViewport=supported.multiViewport;
 features.imageCubeArray=supported.imageCubeArray;
 features.logicOp=supported.logicOp;
 features.pipelineStatisticsQuery=supported.pipelineStatisticsQuery;
 features.textureCompressionBC=supported.textureCompressionBC;
 features.shaderTessellationAndGeometryPointSize=supported.shaderTessellationAndGeometryPointSize;
 features.vertexPipelineStoresAndAtomics=supported.vertexPipelineStoresAndAtomics;
 features.shaderStorageImageReadWithoutFormat=supported.shaderStorageImageReadWithoutFormat;
 features.shaderStorageImageWriteWithoutFormat=supported.shaderStorageImageWriteWithoutFormat;
 features.shaderStorageImageExtendedFormats=supported.shaderStorageImageExtendedFormats;
 features.fragmentStoresAndAtomics=supported.fragmentStoresAndAtomics;
 features.shaderInt64=supported.shaderInt64;
 d->fragment_uavs=d->null_descriptors && features.fragmentStoresAndAtomics;
 d->tessellation=features.tessellationShader;
 d->indirect_first_instance=features.drawIndirectFirstInstance;
 d->multi_viewport=features.multiViewport;
 d->logic_op=features.logicOp;
 d->pipeline_stats=features.pipelineStatisticsQuery;
 UINT family_count=0;d->vk.GetPhysicalDeviceQueueFamilyProperties(d->physical,&family_count,nullptr);std::vector<VkQueueFamilyProperties> families(family_count);d->vk.GetPhysicalDeviceQueueFamilyProperties(d->physical,&family_count,families.data());
 constexpr VkQueueFlags queues=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
 UINT family=0;while(family<family_count && (families[family].queueFlags&queues)!=queues)family++;if(family==family_count)return false;
 float priority=1;VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qci.queueFamilyIndex=family;qci.queueCount=1;qci.pQueuePriorities=&priority;
 const char *extensions[5];UINT ext_count=0;
 extensions[ext_count++]=VK_KHR_MAINTENANCE_5_EXTENSION_NAME;
 if(d->null_descriptors)extensions[ext_count++]=VK_EXT_ROBUSTNESS_2_EXTENSION_NAME;
 if(d->transform_feedback)extensions[ext_count++]=VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME;
 if(d->min_lod)extensions[ext_count++]=VK_EXT_IMAGE_VIEW_MIN_LOD_EXTENSION_NAME;
 if(d->instance_divisor)extensions[ext_count++]=VK_KHR_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME;
 VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};dci.pNext=&ycbcr;dci.queueCreateInfoCount=1;dci.pQueueCreateInfos=&qci;dci.pEnabledFeatures=&features;dci.enabledExtensionCount=ext_count;dci.ppEnabledExtensionNames=extensions;
 A830_HOST host={A830_HOST_VERSION,sizeof(A830_HOST),d,host_create,host_begin_render,host_end_render,host_destroy,host_synchronize,open_present_image,query_present_image,close_present_image};set(&host);VkResult result=d->vk.CreateDevice(d->physical,&dci,nullptr,&d->device);set(nullptr);
 if(!check(d,result))return false;
#define LOAD_DEVICE(name) {auto p=d->vk.GetDeviceProcAddr(d->device,"vk" #name);if(p)d->vk.name=(PFN_vk##name)p;}
 VK_FUNCTIONS(LOAD_DEVICE)
#undef LOAD_DEVICE
 d->vk.GetDeviceQueue(d->device,family,0,&d->queue);
 std::array<VkDescriptorSetLayoutBinding,UavCounterBinding+UavSlots> bindings;
 for(UINT i=0;i<288;i++)bindings[i]={i,i<16?(i?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC):i<32?VK_DESCRIPTOR_TYPE_SAMPLER:i<160?VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,1,0,nullptr};
 for(UINT stage=0;stage<ShaderStageCount;stage++) {
   if(stage==Compute && !d->null_descriptors)continue;
   VkShaderStageFlags visibility=stage==Compute?VK_SHADER_STAGE_COMPUTE_BIT:graphics_stages[stage];
   for(UINT i=0;i<UavImageBinding;i++)bindings[i].stageFlags=visibility;
   bool uavs=stage==Compute || (stage==Fragment && d->fragment_uavs);
   if(uavs)for(UINT i=UavImageBinding;i<bindings.size();i++) {
     auto type=i<UavBufferBinding?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
     bindings[i]={i,type,1,visibility,nullptr};
   }
   VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};ci.bindingCount=uavs?(UINT)bindings.size():UavImageBinding;ci.pBindings=bindings.data();
   if(!check(d,d->vk.CreateDescriptorSetLayout(d->device,&ci,nullptr,&d->sets[stage])))return false;
 }
 VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};lci.setLayoutCount=GraphicsStageCount;lci.pSetLayouts=d->sets;
 if(!check(d,d->vk.CreatePipelineLayout(d->device,&lci,nullptr,&d->pipeline_layout)))return false;
 if(d->null_descriptors) {
   lci.setLayoutCount=1;lci.pSetLayouts=&d->sets[Compute];
   if(!check(d,d->vk.CreatePipelineLayout(d->device,&lci,nullptr,&d->compute_layout)))return false;
 }
 constexpr UINT max_sets=1536;
 VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,max_sets},{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,max_sets*15},{VK_DESCRIPTOR_TYPE_SAMPLER,max_sets*16},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,max_sets*128},{VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,max_sets*128},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,max_sets*UavSlots},{VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,max_sets*2*UavSlots}};
 VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=max_sets;pool.poolSizeCount=(UINT)std::size(sizes);pool.pPoolSizes=sizes;
 auto init_batch=[&](Batch &b) {
   VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pci.queueFamilyIndex=family;
   if(!check(d,d->vk.CreateCommandPool(d->device,&pci,nullptr,&b.commands)))return false;
   VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};cai.commandPool=b.commands;cai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;cai.commandBufferCount=1;
   if(!check(d,d->vk.AllocateCommandBuffers(d->device,&cai,&b.cmd)))return false;
   if(!check(d,d->vk.CreateDescriptorPool(d->device,&pool,nullptr,&b.descriptors)))return false;
   return true;
 };
 if(!init_batch(*d))return false;
 for(auto &b:d->pending)if(!init_batch(b))return false;
 std::vector<uint8_t> cache_blob;
 {
   WCHAR dir[MAX_PATH];
   DWORD len=GetEnvironmentVariableW(L"LOCALAPPDATA",dir,MAX_PATH-48);
   if(len && len<MAX_PATH-48) {
     wcscat(dir,L"\\QcomGpu\\d3d11_pso.bin");
     HANDLE f=CreateFileW(dir,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
     if(f!=INVALID_HANDLE_VALUE) {
       LARGE_INTEGER sz{};
       if(GetFileSizeEx(f,&sz) && sz.QuadPart>0 && sz.QuadPart<=33554432) {
         cache_blob.resize((size_t)sz.QuadPart);
         DWORD got=0;
         if(!ReadFile(f,cache_blob.data(),(DWORD)cache_blob.size(),&got,nullptr) || got!=cache_blob.size())cache_blob.clear();
       }
       CloseHandle(f);
     }
   }
 }
 d->loaded_cache_size=cache_blob.size();
 VkPipelineCacheCreateInfo cache{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
 cache.initialDataSize=cache_blob.size();cache.pInitialData=cache_blob.empty()?nullptr:cache_blob.data();
 if(d->vk.CreatePipelineCache(d->device,&cache,nullptr,&d->pipeline_cache)!=VK_SUCCESS && !cache_blob.empty()) {
   cache.initialDataSize=0;cache.pInitialData=nullptr;d->loaded_cache_size=0;
   d->vk.CreatePipelineCache(d->device,&cache,nullptr,&d->pipeline_cache);
 }
 if(!buffer_create(d,d->dummy_buffer,65536,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT))return false;
 if(d->transform_feedback && !buffer_create(d,d->dummy_xfb_buffer,256,VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT))return false;
 d->dummy_image.width=d->dummy_image.height=1;d->dummy_image.dimension=D3D10DDIRESOURCE_TEXTURE2D;d->dummy_image.format=DXGI_FORMAT_R8G8B8A8_UNORM;d->dummy_image.vkformat=VK_FORMAT_R8G8B8A8_UNORM;
 if(!image_create(d,&d->dummy_image) || !begin(d))return false;
 access(d,d->dummy_image.storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 VkClearColorValue zero{};VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};d->vk.CmdClearColorImage(d->cmd,d->dummy_image.storage.image,VK_IMAGE_LAYOUT_GENERAL,&zero,1,&range);
 d->dummy_view.resource=&d->dummy_image;d->dummy_view.format=d->dummy_image.format;if(!view_create(d,&d->dummy_view,true))return false;
 VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;sampler.maxLod=1000;
 if(!check(d,d->vk.CreateSampler(d->device,&sampler,nullptr,&d->dummy_sampler.handle)))return false;
 using AllocationHandle=HANDLE (VKAPI_PTR *)(VkDevice);
 auto get_handle=reinterpret_cast<AllocationHandle>(GetProcAddress(d->module,"A830GraphicsAllocationHandle"));
 d->submit_graphics=reinterpret_cast<Device::SubmitGraphics>(GetProcAddress(d->module,"A830SubmitGraphics"));
 d->image_mip=reinterpret_cast<Device::ImageMip>(GetProcAddress(d->module,"A830ImageMip"));
 d->image_surface=reinterpret_cast<Device::ImageSurface>(GetProcAddress(d->module,"A830ImageSurface"));
 if(get_handle && d->submit_graphics)d->allocation_handle=get_handle(d->device);
 return flush(d,true);
}
void trim_cache(Device *d) {
 for(auto slot:d->buffer_order)storage_destroy(d,d->buffer_cache[slot]);
 for(auto &s:d->image_cache)storage_destroy(d,s);
 d->buffer_order.clear();d->image_cache.clear();
 d->buffer_free_count=d->buffer_next=0;
 d->buffer_cache_bytes=d->image_cache_bytes=0;
}
void destroy(Device *d) {
 if(d->device) {
   if(!flush(d,true)) {
     uint64_t last=d->native_fence;
     for(auto &b:d->pending)last=std::max(last,b.native_fence);
     if(last)d->native_completion(d->device,last,10000000000ull);
   }
   if(d->pipeline_cache && d->vk.GetPipelineCacheData) {
     size_t sz=0;
     if(d->vk.GetPipelineCacheData(d->device,d->pipeline_cache,&sz,nullptr)==VK_SUCCESS && sz>d->loaded_cache_size && sz<=33554432) {
       WCHAR dir[MAX_PATH],dst[MAX_PATH],tmp[MAX_PATH];
       DWORD len=GetEnvironmentVariableW(L"LOCALAPPDATA",dir,MAX_PATH-64);
       if(len && len<MAX_PATH-64) {
         wcscat(dir,L"\\QcomGpu");
         CreateDirectoryW(dir,nullptr);
         swprintf_s(dst,L"%ls\\d3d11_pso.bin",dir);
         swprintf_s(tmp,L"%ls\\d3d11_pso.%lu.tmp",dir,(unsigned long)GetCurrentProcessId());
         std::vector<uint8_t> blob(sz);
         if(d->vk.GetPipelineCacheData(d->device,d->pipeline_cache,&sz,blob.data())==VK_SUCCESS && sz) {
           HANDLE f=CreateFileW(tmp,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
           if(f!=INVALID_HANDLE_VALUE) {
             DWORD wrote=0;
             BOOL ok=WriteFile(f,blob.data(),(DWORD)sz,&wrote,nullptr) && wrote==sz;
             CloseHandle(f);
             if(!ok || !MoveFileExW(tmp,dst,MOVEFILE_REPLACE_EXISTING))DeleteFileW(tmp);
           }
         }
       }
     }
   }
   release_native_binary(d,d->stencil_shader);
   for(auto &p:d->shader_cache){auto &s=p.second;release_native_binary(d,s);if(s.compute)d->vk.DestroyPipeline(d->device,s.compute,nullptr);}
   d->so_shaders.clear();
   for(auto &p:d->render_passes)d->vk.DestroyRenderPass(d->device,p.second,nullptr);
   for(auto &p:d->pipelines){d->vk.DestroyPipeline(d->device,p.second.handle,nullptr);}
   auto destroy_batch=[&](Batch &b) {
     release_graphics_batch(d,b,true);
     for(auto f:b.retired_framebuffers)d->vk.DestroyFramebuffer(d->device,f,nullptr);
     for(auto pipeline:b.retired_pipelines)d->vk.DestroyPipeline(d->device,pipeline,nullptr);
     for(auto &s:b.temporary)storage_destroy(d,s);
     for(auto &s:b.renamed)storage_destroy(d,s);
     storage_destroy(d,b.upload);storage_destroy(d,b.blit_constants.storage);
     for(auto &v:b.retired_views){if(v.image)d->vk.DestroyImageView(d->device,v.image,nullptr);if(v.buffer)d->vk.DestroyBufferView(d->device,v.buffer,nullptr);}
     for(auto sampler:b.retired_samplers)d->vk.DestroySampler(d->device,sampler,nullptr);
     for(auto query:b.retired_queries)d->vk.DestroyQueryPool(d->device,query,nullptr);
     if(b.descriptors)d->vk.DestroyDescriptorPool(d->device,b.descriptors,nullptr);
     if(b.commands)d->vk.DestroyCommandPool(d->device,b.commands,nullptr);
   };
   destroy_batch(*d);
   for(auto &b:d->pending)destroy_batch(b);
   for(auto &f:d->framebuffers)d->vk.DestroyFramebuffer(d->device,f.second.handle,nullptr);d->framebuffers.clear();
   trim_cache(d);
   storage_destroy(d,d->readback_image);
   view_destroy(d,&d->dummy_view);storage_destroy(d,d->dummy_buffer);storage_destroy(d,d->dummy_xfb_buffer);storage_destroy(d,d->dummy_image.storage);
   if(d->dummy_sampler.handle)d->vk.DestroySampler(d->device,d->dummy_sampler.handle,nullptr);
   if(d->pipeline_cache)d->vk.DestroyPipelineCache(d->device,d->pipeline_cache,nullptr);
   if(d->pipeline_layout)d->vk.DestroyPipelineLayout(d->device,d->pipeline_layout,nullptr);
   if(d->compute_layout)d->vk.DestroyPipelineLayout(d->device,d->compute_layout,nullptr);
   for(auto layout:d->sets)if(layout)d->vk.DestroyDescriptorSetLayout(d->device,layout,nullptr);
   d->vk.DestroyDevice(d->device,nullptr);
 }
 if(d->paging_queue && d->callbacks.pfnDestroyPagingQueueCb) {
   D3DDDI_DESTROYPAGINGQUEUE pq{d->paging_queue};
   d->callbacks.pfnDestroyPagingQueueCb(d->runtime,&pq);
   d->paging_queue=0;d->paging_sync=0;d->paging_fence=nullptr;
 }
 if(d->instance)d->vk.DestroyInstance(d->instance,nullptr);
 if(d->module)FreeLibrary(d->module);
 DeleteCriticalSection(&d->lock);
}
