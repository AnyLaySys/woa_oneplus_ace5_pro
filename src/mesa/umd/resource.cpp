#include "umd.h"

static void update_subresource(Device *,Resource *,UINT,const D3D10_DDI_BOX *,const void *,UINT,UINT);

HRESULT paging_queue(Device *d) {
 if(!d->callbacks.pfnCreatePagingQueueCb)return DXGI_ERROR_UNSUPPORTED;
 EnterCriticalSection(&d->lock);
 if(!d->paging_queue) {
   D3DDDICB_CREATEPAGINGQUEUE pq{};pq.Priority=D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
   HRESULT hr=d->callbacks.pfnCreatePagingQueueCb(d->runtime,&pq);
   if(FAILED(hr)){LeaveCriticalSection(&d->lock);return hr;}
   d->paging_queue=pq.hPagingQueue;d->paging_sync=pq.hSyncObject;
   d->paging_fence=(const volatile UINT64 *)pq.FenceValueCPUVirtualAddress;
 }
 LeaveCriticalSection(&d->lock);
 return S_OK;
}
HRESULT paging_result(Device *d,HRESULT hr,UINT64 value) {
 if(hr!=E_PENDING && (FAILED(hr) || !value || (d->paging_fence && *d->paging_fence>=value)))return hr;
 if(!d->paging_sync || !d->callbacks.pfnWaitForSynchronizationObjectFromCpuCb)return E_FAIL;
 D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMCPU wait{};
 wait.ObjectCount=1;wait.ObjectHandleArray=&d->paging_sync;wait.FenceValueArray=&value;
 return d->callbacks.pfnWaitForSynchronizationObjectFromCpuCb(d->runtime,&wait);
}
bool make_resident(Device *d,Resource *r) {
 if(!r || !r->allocation || r->resident)return true;
 if(!d->callbacks.pfnCreatePagingQueueCb || !d->callbacks.pfnMakeResidentCb)return true;
 HRESULT hr=paging_queue(d);
 if(FAILED(hr)){error(d,hr);return false;}
 D3DDDI_MAKERESIDENT mr{};mr.hPagingQueue=d->paging_queue;mr.NumAllocations=1;mr.AllocationList=&r->allocation;
 mr.Flags.CantTrimFurther=1;
 hr=d->callbacks.pfnMakeResidentCb(d->runtime,&mr);
 hr=paging_result(d,hr,mr.PagingFenceValue);
 if(FAILED(hr)){error(d,hr);return false;}
 r->resident=true;return true;
}
static bool imported_image(Device *d,Resource *r) {
 A830_ALLOCATION_ADDRESS a={A830_ABI_VERSION,r->allocation,0,0,0,0,r->storage.image?A830_RESOURCE_UBWC:0u};D3DDDICB_ESCAPE e{};e.hDevice=d->runtime;e.hContext=d->context;e.pPrivateDriverData=&a;e.PrivateDriverDataSize=sizeof(a);
 HRESULT hr=d->callbacks.pfnEscapeCb(d->adapter,&e);if(FAILED(hr)){error(d,hr);return false;}
 r->pitch=a.Pitch;return image_create(d,r,a.Address,a.Size);
}
static UINT image_copies(Resource *r,UINT sub,UINT x,UINT y,UINT z,UINT width,UINT height,UINT depth,VkBufferImageCopy (&copies)[2]) {
 copies[0].imageSubresource={aspects(r->format),sub%r->levels,sub/r->levels,1};copies[0].imageOffset={(INT)x,(INT)y,(INT)z};copies[0].imageExtent={width,height,depth};
 if(!planar(r->format))return 1;
 copies[0].imageSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_0_BIT;copies[1]=copies[0];
 copies[1].bufferOffset=(VkDeviceSize)width*height*pixel_bytes(r->format);copies[1].imageSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_1_BIT;
 copies[1].imageOffset.x/=2;copies[1].imageOffset.y/=2;copies[1].imageExtent.width/=2;copies[1].imageExtent.height/=2;return 2;
}
static VkSubresourceLayout mapped_layout(Device *d,Resource *r) {
 VkImageSubresource sub{VK_IMAGE_ASPECT_COLOR_BIT,0,0};VkSubresourceLayout layout{};
 d->vk.GetImageSubresourceLayout(d->device,r->storage.image,&sub,&layout);return layout;
}
static void image_written(Device *d,Storage &s) {
 if(sync_memory(d,s,false)){s.stages=VK_PIPELINE_STAGE_HOST_BIT;s.access=VK_ACCESS_HOST_WRITE_BIT;}
}
SIZE_T APIENTRY CalcPrivateResourceSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATERESOURCE *) {return sizeof(Resource);}
SIZE_T APIENTRY CalcPrivateOpenedResourceSize(D3D10DDI_HDEVICE,const D3D10DDIARG_OPENRESOURCE *) {return sizeof(Resource);}
static bool image_bound(Device *d,Resource *r) {
 for(auto *v:d->targets)if(v && v->resource==r)return true;
 for(auto &stage:d->textures)for(auto *v:stage)if(v && v->resource==r)return true;
 return false;
}
static bool page_out_image(Device *d,Resource *r) {
 auto &s=r->storage;
 const size_t bytes=(size_t)r->width*r->height*4;
 std::unique_ptr<unsigned char[]> copy(new(std::nothrow) unsigned char[bytes]);
 if(!copy)return false;
 if(!flush(d,true))return false;
 if(s.initialized && !s.discarded) {
   auto &b=d->readback_image;
   if(b.capacity<bytes) {
     storage_destroy(d,b);
     if(!buffer_create(d,b,bytes,0,true)){storage_destroy(d,b);return false;}
   }
   if(!begin(d))return false;
   access(d,s,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
   access(d,b,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
   VkBufferImageCopy region{};
   region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
   region.imageExtent={r->width,r->height,1};
   d->vk.CmdCopyImageToBuffer(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,b.buffer,1,&region);
   if(!flush(d,true) || !sync_memory(d,b,true))return false;
   memcpy(copy.get(),b.map,bytes);
 } else memset(copy.get(),0,bytes);
 for(auto image:r->resident_views) {
   while(auto framebuffer=d->framebuffers.first_using(image)) {
     auto it=d->framebuffers.find(*framebuffer->key);
     d->vk.DestroyFramebuffer(d->device,it->second.handle,nullptr);
     d->framebuffers.erase(it);
   }
   d->vk.DestroyImageView(d->device,image,nullptr);
 }
 r->resident_views.clear();
 r->retired_generation=r->generation++;
 storage_destroy(d,s);
 r->backing=std::move(copy);
 resource_changed(d,r);
 return true;
}
static void limit_render_images(Device *d) {
 VkDeviceSize total=0;
 for(auto *r:d->render_images)total+=r->storage.size;
 if(total<(1536ull<<20))return;
 Resource *oldest=nullptr;
 for(auto *r:d->render_images) {
   if(!r->storage.image || r->storage.clear_pending || r->storage.used>=d->next_submit || image_bound(d,r))continue;
   if(!oldest || r->storage.used<oldest->storage.used)oldest=r;
 }
 if(oldest)page_out_image(d,oldest);
}
bool restore_image(Device *d,Resource *r) {
 if(!r->backing)return true;
 if(!image_create(d,r)){storage_destroy(d,r->storage);return false;}
 image_upload(d,r,0,nullptr,r->backing.get(),r->width*4,0,nullptr);
 if(FAILED(d->failure))return false;
 r->backing.reset();
 resource_changed(d,r);
 return true;
}
void create_resource(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATERESOURCE *p,D3D10DDI_HRESOURCE hr,D3D10DDI_HRTRESOURCE rt,UINT stride) {
 Device *d=dev(h);
 struct CreationStatus {
   Device *device;
   HRESULT previous;
   ~CreationStatus(){if(device->failure==E_OUTOFMEMORY)device->failure=previous;}
 } status{d,d->failure};
 auto *r=new(hr.pDrvPrivate) Resource{};r->format=p->Format;r->vkformat=format(p->Format);r->dimension=p->ResourceDimension;r->bind=p->BindFlags;r->cpu_access=p->MapFlags;r->runtime=rt.handle;
 r->levels=std::max(1u,p->MipLevels);r->layers=std::max(1u,p->ArraySize);r->width=p->pMipInfoList[0].TexelWidth;r->height=p->pMipInfoList[0].TexelHeight;r->depth=p->pMipInfoList[0].TexelDepth;
 if(p->pPrimaryDesc)p->pPrimaryDesc->DriverFlags=0;
 if(!r->width){error(d,E_INVALIDARG);return;}
 if(planar(r->format) && (((r->width|r->height)&1) || r->dimension!=D3D10DDIRESOURCE_TEXTURE2D || r->levels!=1 || r->depth>1)){error(d,E_INVALIDARG);return;}
 if(r->dimension==D3D10DDIRESOURCE_BUFFER) {
   r->height=r->depth=1;r->layers=r->levels=1;
   r->stride=stride;
   VkBufferUsageFlags usage=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;
   if(p->MiscFlags&D3D11_DDI_RESOURCE_MISC_DRAWINDIRECT_ARGS)usage|=VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
   if(p->BindFlags&D3D11_DDI_BIND_UNORDERED_ACCESS)usage|=VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;
   if(d->transform_feedback && (p->BindFlags&D3D10_DDI_BIND_STREAM_OUTPUT))usage|=VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT;
   bool host_visible=(p->MapFlags!=0) || (p->Usage==D3D10_DDI_USAGE_DYNAMIC) || (p->Usage==D3D10_DDI_USAGE_STAGING);
   if(!buffer_create(d,r->storage,r->width,usage,!!(p->MapFlags&D3D10_DDI_CPU_ACCESS_READ),host_visible)){storage_destroy(d,r->storage);return;}
 } else {
   r->height=std::max(1u,r->height);r->depth=std::max(1u,r->depth);
   if(p->BindFlags&D3D10_DDI_BIND_DEPTH_STENCIL) {
     if(p->Format==DXGI_FORMAT_R24G8_TYPELESS)r->format=DXGI_FORMAT_D24_UNORM_S8_UINT;
     if(p->Format==DXGI_FORMAT_R32G8X24_TYPELESS)r->format=DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
     if(p->Format==DXGI_FORMAT_R32_TYPELESS)r->format=DXGI_FORMAT_D32_FLOAT;
     if(p->Format==DXGI_FORMAT_R16_TYPELESS)r->format=DXGI_FORMAT_D16_UNORM;r->vkformat=format(r->format);
   }
   bool shared=(p->MiscFlags&D3D10_DDI_RESOURCE_MISC_SHARED)||(p->BindFlags&(D3D10_DDI_BIND_PRESENT|D3D11_DDI_BIND_CAPTURE));
   if(p->SampleDesc.Count>1) {
     UINT count=p->SampleDesc.Count;
     if((count!=2 && count!=4 && count!=8) ||
        (p->SampleDesc.Quality != 0 && p->SampleDesc.Quality != static_cast<UINT>(D3D10_1_DDIARG_STANDARD_MULTISAMPLE_PATTERN)) ||
        shared ||
        r->dimension!=D3D10DDIRESOURCE_TEXTURE2D || r->levels!=1 || r->cpu_access ||
        p->pInitialDataUP || (r->bind&D3D11_DDI_BIND_DECODER)) {
       error(d,DXGI_ERROR_UNSUPPORTED);
       return;
     }
     r->samples=static_cast<VkSampleCountFlagBits>(count);
   }
   if(shared) {
     unsigned native=0;
     switch(r->format) {
     case DXGI_FORMAT_A8_UNORM: native=D3DDDIFMT_A8; break;
     case DXGI_FORMAT_NV12: native=A830_FORMAT_NV12; break;
     case DXGI_FORMAT_P010: native=A830_FORMAT_P010; break;
     case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
     case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8X8_TYPELESS:
       native=D3DDDIFMT_A8R8G8B8; break;
     case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
       native=D3DDDIFMT_A8B8G8R8; break;
     case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
       native=D3DDDIFMT_A2B10G10R10; break;
     case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS:
       native=D3DDDIFMT_A16B16G16R16F; break;
     default: break;
     }
     unsigned bytes=A830PixelBytes(native);
     if(!bytes || r->dimension!=D3D10DDIRESOURCE_TEXTURE2D || r->layers*r->levels!=1 || r->width>(UINT_MAX-255)/bytes){error(d,DXGI_ERROR_UNSUPPORTED);return;}
     DXGI_DDI_PRIMARY_DESC *primary=p->pPrimaryDesc;
     if(primary && !(primary->Flags&DXGI_DDI_PRIMARY_INDIRECT) &&
        (!A830ScanoutFormat(native) || (primary->Flags&DXGI_DDI_PRIMARY_STEREO))) {
       if(!(primary->Flags&DXGI_DDI_PRIMARY_OPTIONAL)){
         d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_UNSUPPORTED);
         return;
       }
       primary->DriverFlags=DXGI_DDI_PRIMARY_DRIVER_FLAG_NO_SCANOUT;
       primary=nullptr;
     }
     A830_PRIMARY_RESOURCE payload{};
     A830_RESOURCE &data=payload.Resource;
     data={A830_ABI_VERSION,0,r->width,r->height,(r->width*bytes+255)&~255u,native,A830_RESOURCE_OWNED|(primary?A830_RESOURCE_PRIMARY:0u)};
     if(d->planes>1 && (primary || (r->bind&D3D10_DDI_BIND_PRESENT)) &&
        A830ScanoutFormat(native))
       data.Flags|=A830_RESOURCE_OVERLAY;
     data.Rotation=D3DDDI_ROTATION_IDENTITY;
     if(primary) {
       if(primary->ModeDesc.Rotation && !(primary->Flags&DXGI_DDI_PRIMARY_NONPREROTATED))
         data.Rotation=(unsigned)primary->ModeDesc.Rotation;
       payload.RefreshRate={primary->ModeDesc.RefreshRate.Numerator,primary->ModeDesc.RefreshRate.Denominator};
       payload.VidPnSourceId=primary->VidPnSourceId;
       payload.Flags=primary->Flags;
     }
     UINT rows=data.Height+(planar(r->format)?data.Height/2:0);
     if(rows>(r->format==DXGI_FORMAT_P010?0x8000000u:0x4000000u)/data.Pitch){error(d,E_OUTOFMEMORY);return;}data.Size=data.Pitch*rows;
     if(d->overlay_scale && !primary && r->format==DXGI_FORMAT_R8G8B8A8_UNORM && !r->cpu_access &&
        (r->bind&D3D10_DDI_BIND_PRESENT) && !(r->bind&~(D3D10_DDI_BIND_PRESENT|D3D10_DDI_BIND_RENDER_TARGET|D3D10_DDI_BIND_SHADER_RESOURCE)) &&
        !(p->MiscFlags&~(D3D10_DDI_RESOURCE_MISC_DISCARD_ON_PRESENT|D3DWDDM2_0DDI_RESOURCE_MISC_DISPLAYABLE_SURFACE))) {
       A830_RESOURCE tiled=data;
       tiled.Flags|=A830_RESOURCE_UBWC;
       tiled.Size+=A830MetaBytes(data.Width,data.Height);
       if(ubwc_image(d,r,tiled))data=tiled;
     }
     if(!r->storage.image && !image_layout(d,r,&data.Pitch,&data.Size))return;
     UINT data_size=primary?sizeof(payload):sizeof(data);
     D3DDDI_ALLOCATIONINFO info{};info.pPrivateDriverData=&payload;info.PrivateDriverDataSize=data_size;
     if(primary) {
       info.VidPnSourceId=primary->VidPnSourceId;
       info.Flags.Primary=TRUE;
       info.Flags.Stereo=(primary->Flags&DXGI_DDI_PRIMARY_STEREO)!=0;
     }
     D3DDDICB_ALLOCATE a{};a.pPrivateDriverData=&payload;a.PrivateDriverDataSize=data_size;a.hResource=rt.handle;a.NumAllocations=1;a.pAllocationInfo=&info;
     HRESULT result=d->callbacks.pfnAllocateCb(d->runtime,&a);
     if(FAILED(result)) {
       if(r->storage.image){d->vk.DestroyImage(d->device,r->storage.image,nullptr);r->storage.image=VK_NULL_HANDLE;}
       if(result==D3DDDIERR_OUTOFVIDEOMEMORY || result==E_OUTOFMEMORY)d->errors.pfnSetErrorCb(d->core,E_OUTOFMEMORY);
       else error(d,result);
       return;
     }
     r->allocation=info.hAllocation;r->kmresource=a.hKMResource;r->pitch=data.Pitch;
     if(primary && !(primary->Flags&DXGI_DDI_PRIMARY_INDIRECT)) {
       r->vidpn_source=primary->VidPnSourceId;
       r->scanout_format=native;
       r->scanout_rotation=(D3DDDI_ROTATION)data.Rotation;
     }
     if(!imported_image(d,r))return;
   } else {
     bool eligible=r->dimension==D3D10DDIRESOURCE_TEXTURE2D && r->levels==1 && r->layers==1 &&
       r->samples==VK_SAMPLE_COUNT_1_BIT && !r->cpu_access && r->bind==(D3D10_DDI_BIND_RENDER_TARGET|D3D10_DDI_BIND_SHADER_RESOURCE) &&
       (r->format==DXGI_FORMAT_R8G8B8A8_UNORM || r->format==DXGI_FORMAT_B8G8R8A8_UNORM) &&
       (uint64_t)r->width*r->height>=2097152;
     if(eligible)limit_render_images(d);
     if(FAILED(d->failure) || !image_create(d,r)){storage_destroy(d,r->storage);return;}
     if(eligible){r->pageable=true;d->render_images.push_back(r);}
   }
 }
 if(p->pInitialDataUP)for(UINT i=0;i<r->levels*r->layers;i++) {
   auto &data=p->pInitialDataUP[i];update_subresource(d,r,i,nullptr,data.pSysMem,data.SysMemPitch,data.SysMemSlicePitch);
 }
}
void APIENTRY CreateResource(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATERESOURCE *p,D3D10DDI_HRESOURCE hr,D3D10DDI_HRTRESOURCE rt){create_resource(h,p,hr,rt,0);}
void APIENTRY OpenResource(D3D10DDI_HDEVICE h,const D3D10DDIARG_OPENRESOURCE *p,D3D10DDI_HRESOURCE hr,D3D10DDI_HRTRESOURCE rt) {
 Device *d=dev(h);auto *r=new(hr.pDrvPrivate) Resource{};
 if(p->NumAllocations!=1 || (p->PrivateDriverDataSize!=sizeof(A830_RESOURCE) &&
    p->PrivateDriverDataSize!=sizeof(A830_PRIMARY_RESOURCE)) || !p->pPrivateDriverData){error(d,E_INVALIDARG);return;}
 auto *a=(const A830_RESOURCE *)p->pPrivateDriverData;
 if(a->Version!=A830_ABI_VERSION || !a->Width || !a->Height || !(a->Flags&A830_RESOURCE_OWNED)){error(d,E_INVALIDARG);return;}
 r->format=a->Format==D3DDDIFMT_A8?DXGI_FORMAT_A8_UNORM:a->Format==A830_FORMAT_NV12?DXGI_FORMAT_NV12:a->Format==A830_FORMAT_P010?DXGI_FORMAT_P010:a->Format==D3DDDIFMT_A8R8G8B8 || a->Format==D3DDDIFMT_X8R8G8B8?DXGI_FORMAT_B8G8R8A8_UNORM:
   a->Format==D3DDDIFMT_A8B8G8R8?DXGI_FORMAT_R8G8B8A8_UNORM:
   a->Format==D3DDDIFMT_A2B10G10R10?DXGI_FORMAT_R10G10B10A2_UNORM:
   a->Format==D3DDDIFMT_A16B16G16R16F?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_UNKNOWN;
 if(r->format==DXGI_FORMAT_UNKNOWN){error(d,DXGI_ERROR_UNSUPPORTED);return;}
 r->vkformat=format(r->format);r->width=a->Width;r->height=a->Height;r->pitch=a->Pitch;r->dimension=D3D10DDIRESOURCE_TEXTURE2D;r->bind=D3D10_DDI_BIND_RENDER_TARGET|D3D10_DDI_BIND_SHADER_RESOURCE;
 if(p->PrivateDriverDataSize==sizeof(A830_PRIMARY_RESOURCE) && (a->Flags&A830_RESOURCE_PRIMARY) &&
    A830ScanoutFormat(a->Format)) {
   auto *mode=(const A830_PRIMARY_RESOURCE *)p->pPrivateDriverData;
   if(!(mode->Flags&(DXGI_DDI_PRIMARY_INDIRECT|DXGI_DDI_PRIMARY_STEREO))) {
     r->vidpn_source=mode->VidPnSourceId;
     r->scanout_format=a->Format;
     r->scanout_rotation=(D3DDDI_ROTATION)a->Rotation;
   }
 }
 if((a->Flags&A830_RESOURCE_UBWC) && !ubwc_image(d,r,*a)){error(d,DXGI_ERROR_UNSUPPORTED);return;}
 r->allocation=p->pOpenAllocationInfo[0].hAllocation;r->kmresource=p->hKMResource.handle;r->runtime=rt.handle;imported_image(d,r);
}
void APIENTRY DestroyResource(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr) {
 Device *d=dev(h);Resource *r=res(hr);
 if(r->pageable)std::erase(d->render_images,r);
 drop_pending_clear(d,&r->storage);
 for(auto &slot:d->so_targets)if(slot==r)slot=nullptr;
 if(r->allocation)flush(d,false);
 for(auto *views:{&r->blit_sources,&r->blit_targets})for(auto &v:*views)view_destroy(d,&v);
 if(r->storage.external)d->shared_access.erase(r->storage.address);
 uint64_t used=std::max(std::max(r->storage.used,r->mapping.staging.used),r->so_counter.used);
 Batch *batch=d->recording?d:nullptr;
 if(!batch && used>d->completed) {
   batch=&latest_batch(d);
   for(auto &b:d->pending)if(b.submitted==used){batch=&b;break;}
   if(d->submitted==used)batch=static_cast<Batch *>(d);
 }
 if(batch){batch->temporary.push_back(std::move(r->mapping.staging));batch->temporary.push_back(std::move(r->storage));if(r->so_counter.buffer)batch->temporary.push_back(std::move(r->so_counter));r->mapping.staging={};r->storage={};r->so_counter={};}
 else {storage_recycle(d,r->mapping.staging);storage_recycle(d,r->storage);if(r->so_counter.buffer)storage_recycle(d,r->so_counter);}
 if(r->resident && r->allocation && d->callbacks.pfnEvictCb) {
   D3DDDICB_EVICT ev{};ev.NumAllocations=1;ev.AllocationList=&r->allocation;
   d->callbacks.pfnEvictCb(d->runtime,&ev);r->resident=false;
 }
 if(r->allocation) {
   const UINT count=r->runtime?0:1;
   const D3DKMT_HANDLE *handles=r->runtime?nullptr:&r->allocation;
   if(d->callbacks.pfnDeallocate2Cb) {
     const D3DDDICB_DEALLOCATE2 deallocate{r->runtime,count,handles,{}};
     d->callbacks.pfnDeallocate2Cb(d->runtime,&deallocate);
   } else {
     const D3DDDICB_DEALLOCATE deallocate{r->runtime,count,handles};
     d->callbacks.pfnDeallocateCb(d->runtime,&deallocate);
   }
 }
 r->~Resource();
}
void APIENTRY ResourceMap(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr,UINT sub,D3D10_DDI_MAP mode,UINT flags,D3D10DDI_MAPPED_SUBRESOURCE *out) {
 Device *d=dev(h);Resource *r=res(hr);memset(out,0,sizeof(*out));bool wait=!(flags&D3D10_DDI_MAP_FLAG_DONOTWAIT);
 if(r->samples!=VK_SAMPLE_COUNT_1_BIT){error(d,E_INVALIDARG);return;}
 if(r->storage.buffer) {
   if(!r->storage.map){error(d,E_INVALIDARG);return;}
   if(mode==D3D10_DDI_MAP_WRITE_DISCARD){if(!buffer_rename(d,r))return;}
   else if(mode!=D3D10_DDI_MAP_WRITE_NOOVERWRITE && !wait_for(d,r->storage.used,wait))return;
   if((mode==D3D10_DDI_MAP_READ || mode==D3D10_DDI_MAP_READWRITE) && !sync_memory(d,r->storage,true))return;
   out->pData=r->storage.map;out->RowPitch=out->DepthPitch=r->width;r->mapping.mode=mode;return;
 }
 if(r->storage.clear_pending)flush_pending_clear(d,r->storage);
 if(sub>=r->levels*r->layers){error(d,E_INVALIDARG);return;}
 Mapping &m=r->mapping;
 if(m.pending) {
   if(!wait_for(d,m.pending,wait))return;
   if(m.sub==sub && m.mode==(UINT)mode && r->storage.used==m.pending) {
     if(!sync_memory(d,m.staging,true))return;m.pending=0;out->pData=m.staging.map;out->RowPitch=m.row;out->DepthPitch=m.slice;return;
   }
   m.pending=0;
 }
 bool read=mode==D3D10_DDI_MAP_READ || mode==D3D10_DDI_MAP_READWRITE;
 if(r->storage.map && (read || r->storage.used<=d->completed)) {
   if(!wait_for(d,r->storage.used,wait) || (read && !sync_memory(d,r->storage,true)))return;
   buffer_recycle(d,m.staging);auto layout=mapped_layout(d,r);m.mode=mode;
   out->pData=(char *)r->storage.map+layout.offset;out->RowPitch=(UINT)layout.rowPitch;out->DepthPitch=out->RowPitch*r->height;return;
 }
 if(read && !wait && !wait_for(d,r->storage.used,false))return;
 UINT level=sub%r->levels,width=std::max(1u,r->width>>level),height=std::max(1u,r->height>>level),depth=std::max(1u,r->depth>>level);
 buffer_recycle(d,m.staging);m.sub=sub;m.mode=mode;
 bool bc=block_compressed(r->format);
 m.row=(bc?(width+3)/4:width)*pixel_bytes(r->format);
 m.slice=m.row*(bc?(height+3)/4:(height+(planar(r->format)?height/2:0)));
 if(!buffer_create(d,m.staging,(VkDeviceSize)m.slice*depth,0,read))return;
 if(read) {
   access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,level,1,sub/r->levels,1);access(d,m.staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);VkBufferImageCopy copies[2]{};UINT count=image_copies(r,sub,0,0,0,width,height,depth,copies);
   d->vk.CmdCopyImageToBuffer(d->cmd,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,m.staging.buffer,count,copies);m.pending=d->next_submit;
   if(!wait_for(d,m.pending,wait) || !sync_memory(d,m.staging,true))return;m.pending=0;
 }
 out->pData=m.staging.map;out->RowPitch=m.row;out->DepthPitch=m.slice;
}
void APIENTRY ResourceUnmap(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr,UINT) {
 Device *d=dev(h);Resource *r=res(hr);Mapping &m=r->mapping;
 if(r->storage.buffer) {
   if(m.mode!=D3D10_DDI_MAP_READ)sync_memory(d,r->storage,false);return;
 }
 if(!m.staging.buffer){if(r->storage.map && m.mode!=D3D10_DDI_MAP_READ)image_written(d,r->storage);return;}
 if(m.mode!=D3D10_DDI_MAP_READ) {
   if(!sync_memory(d,m.staging,false))return;
   UINT level=m.sub%r->levels;access(d,m.staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,level,1,m.sub/r->levels,1);VkBufferImageCopy copies[2]{};UINT count=image_copies(r,m.sub,0,0,0,std::max(1u,r->width>>level),std::max(1u,r->height>>level),std::max(1u,r->depth>>level),copies);
   d->vk.CmdCopyBufferToImage(d->cmd,m.staging.buffer,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,count,copies);d->temporary.push_back(std::move(m.staging));m.staging={};
 } else buffer_recycle(d,m.staging);
}
static void update_subresource(Device *d,Resource *r,UINT sub,const D3D10_DDI_BOX *box,const void *data,UINT pitch,UINT slice) {
 if(!data || !restore_image(d,r))return;
 if(r->storage.buffer) {
   UINT x=box?box->left:0,size=box?box->right-box->left:r->width;
   if(x>r->width || size>r->width-x){error(d,E_INVALIDARG);return;}
   if(!size)return;
   if(!r->storage.map) {
     if(!((x|size)&3) && size<=65536) {
       access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);d->vk.CmdUpdateBuffer(d->cmd,r->storage.buffer,x,size,data);return;
     }
     VkDeviceSize offset;Storage *staging=upload_space(d,size,offset);if(!staging)return;
     memcpy((char *)staging->map+offset,data,size);if(!sync_memory(d,*staging,false,offset,size))return;
     access(d,*staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
     VkBufferCopy copy{offset,x,size};d->vk.CmdCopyBuffer(d->cmd,staging->buffer,r->storage.buffer,1,&copy);
     if(d->transient_bytes>=67108864)flush(d);
     return;
   }
   if(!x && size==r->width){if(!buffer_rename(d,r))return;}
   else if((r->storage.used>d->completed) && !((x|size)&3) && size<=65536) {
     access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);d->vk.CmdUpdateBuffer(d->cmd,r->storage.buffer,x,size,data);return;
   } else if(r->storage.used>d->completed) {
     if(!((x|size)&3)) {
       VkDeviceSize offset;Storage *staging=upload_space(d,size,offset);if(!staging)return;
       memcpy((char *)staging->map+offset,data,size);if(!sync_memory(d,*staging,false,offset,size))return;
       access(d,*staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
       VkBufferCopy copy{offset,x,size};d->vk.CmdCopyBuffer(d->cmd,staging->buffer,r->storage.buffer,1,&copy);return;
     }
     if(!wait_for(d,r->storage.used,true))return;
   }
   memcpy((char *)r->storage.map+x,data,size);sync_memory(d,r->storage,false);return;
 }
 image_upload(d,r,sub,box,data,pitch,slice,nullptr);
}
void APIENTRY ResourceUpdateSubResourceUP(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr,UINT sub,const D3D10_DDI_BOX *box,const void *data,UINT pitch,UINT slice) {
 Device *d=dev(h);if(predicate_allows(d))update_subresource(d,res(hr),sub,box,data,pitch,slice);
}
void image_upload(Device *d,Resource *r,UINT sub,const D3D10_DDI_BOX *box,const void *data,UINT pitch,UINT slice,const uint16_t *clear) {
 if(r->samples!=VK_SAMPLE_COUNT_1_BIT){error(d,E_INVALIDARG);return;}
 UINT level=sub%r->levels;
 UINT x=box?box->left:0,y=box?box->top:0,z=box?box->front:0;
 UINT w=box?box->right-x:std::max(1u,r->width>>level),height=box?box->bottom-y:std::max(1u,r->height>>level),depth=box?box->back-z:std::max(1u,r->depth>>level);
 if(sub>=r->levels*r->layers || x>r->width || w>r->width-x || y>r->height || height>r->height-y || z>r->depth || depth>r->depth-z ||
    (planar(r->format) && ((x|y|w|height)&1))){error(d,E_INVALIDARG);return;}
 bool bc=block_compressed(r->format);
 UINT rows=bc?(height+3)/4:(height+(planar(r->format)?height/2:0));
 UINT row=(bc?(w+3)/4:w)*pixel_bytes(r->format);if(!pitch)pitch=row;if(!slice)slice=pitch*rows;
 if(pitch<row){error(d,E_INVALIDARG);return;}
 if(r->storage.clear_pending)flush_pending_clear(d,r->storage);
 VkDeviceSize size=(VkDeviceSize)row*rows*depth,offset=0;Storage *staging=nullptr;
 bool direct=r->storage.map && r->storage.used<=d->completed;
 VkDeviceSize target_pitch=row,target_slice=(VkDeviceSize)row*rows;char *mapped;
 if(direct) {
   auto layout=mapped_layout(d,r);target_pitch=layout.rowPitch;target_slice=target_pitch*r->height;
   mapped=(char *)r->storage.map+layout.offset+(VkDeviceSize)y*target_pitch+(VkDeviceSize)x*pixel_bytes(r->format);
 } else {
   staging=upload_space(d,size,offset);if(!staging)return;mapped=(char *)staging->map+offset;
 }
 if(clear) {
   UINT luma=w*height;
   if(r->format==DXGI_FORMAT_P010){auto *p=(uint16_t *)mapped;std::fill_n(p,luma,clear[0]);for(UINT i=0;i<luma/2;i+=2){p[luma+i]=clear[1];p[luma+i+1]=clear[2];}}
   else {auto *p=(uint8_t *)mapped;memset(p,clear[0],luma);for(UINT i=0;i<luma/2;i+=2){p[luma+i]=(uint8_t)clear[1];p[luma+i+1]=(uint8_t)clear[2];}}
 } else if(pitch==row && target_pitch==row && (depth==1 || slice==target_slice))memcpy(mapped,data,(size_t)size);
 else for(UINT iz=0;iz<depth;iz++)for(UINT iy=0;iy<rows;iy++)memcpy(mapped+(size_t)iz*target_slice+(size_t)iy*target_pitch,(const char *)data+(size_t)iz*slice+(size_t)iy*pitch,row);
 if(direct){image_written(d,r->storage);return;}
 if(!sync_memory(d,*staging,false,offset,size))return;
 access(d,*staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,level,1,sub/r->levels,1);
 VkBufferImageCopy copies[2]{};UINT count=image_copies(r,sub,x,y,z,w,height,depth,copies);for(UINT i=0;i<count;i++)copies[i].bufferOffset+=offset;
 d->vk.CmdCopyBufferToImage(d->cmd,staging->buffer,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,count,copies);
 if(d->transient_bytes>=67108864)flush(d);
}
void copy_region(Device *d,Resource *dst,UINT ds,UINT x,UINT y,UINT z,Resource *src,UINT ss,const D3D10_DDI_BOX *box) {
 if(src->samples!=dst->samples ||
    (src->samples!=VK_SAMPLE_COUNT_1_BIT && (x || y || z || box || src->width!=dst->width || src->height!=dst->height))) {
   error(d,E_INVALIDARG);
   return;
 }
 if(!restore_image(d,src) || !restore_image(d,dst))return;
 if(capture_present_image(d,src))return;
 bool same=dst==src || (src->storage.external && src->storage.address==dst->storage.address);
 if(same && ds==ss && x==(box?box->left:0u) && y==(box?box->top:0u) && z==(box?box->front:0u))return;
 access(d,src->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,ss%src->levels,1,ss/src->levels,1);access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,ds%dst->levels,1,ds/dst->levels,1);
 if(dst->storage.buffer && src->storage.buffer) {
   VkBufferCopy copy{box?(VkDeviceSize)box->left:0,x,box?(VkDeviceSize)(box->right-box->left):src->width};d->vk.CmdCopyBuffer(d->cmd,src->storage.buffer,dst->storage.buffer,1,&copy);
 } else if(dst->storage.image && src->storage.image) {
   UINT level=ss%src->levels,sx=box?box->left:0,sy=box?box->top:0,sz=box?box->front:0;
   VkImageCopy copy{};copy.srcSubresource={aspects(src->format),level,ss/src->levels,1};copy.dstSubresource={aspects(dst->format),ds%dst->levels,ds/dst->levels,1};copy.srcOffset={(INT)sx,(INT)sy,(INT)sz};copy.dstOffset={(INT)x,(INT)y,(INT)z};
   copy.extent={box?box->right-sx:std::max(1u,src->width>>level),box?box->bottom-sy:std::max(1u,src->height>>level),box?box->back-sz:std::max(1u,src->depth>>level)};
   if(planar(src->format) || planar(dst->format)) {
     if(src->format!=dst->format || ((sx|sy|x|y|copy.extent.width|copy.extent.height)&1)){error(d,E_INVALIDARG);return;}
     copy.srcSubresource.aspectMask=copy.dstSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_0_BIT;
     d->vk.CmdCopyImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
     copy.srcSubresource.aspectMask=copy.dstSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_1_BIT;
     copy.srcOffset.x/=2;copy.srcOffset.y/=2;copy.dstOffset.x/=2;copy.dstOffset.y/=2;copy.extent.width/=2;copy.extent.height/=2;
   } else if(copy.srcSubresource.aspectMask==(VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT) &&
             copy.dstSubresource.aspectMask==copy.srcSubresource.aspectMask) {
     copy.srcSubresource.aspectMask=copy.dstSubresource.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;
     d->vk.CmdCopyImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
     copy.srcSubresource.aspectMask=copy.dstSubresource.aspectMask=VK_IMAGE_ASPECT_STENCIL_BIT;
   }
   d->vk.CmdCopyImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
 } else {error(d,DXGI_ERROR_UNSUPPORTED);return;}

}
void APIENTRY ResourceCopyRegion(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE dst,UINT ds,UINT x,UINT y,UINT z,D3D10DDI_HRESOURCE src,UINT ss,const D3D10_DDI_BOX *box) {
 Device *d=dev(h);if(predicate_allows(d))copy_region(d,res(dst),ds,x,y,z,res(src),ss,box);
}
void APIENTRY ResourceCopy(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE dst,D3D10DDI_HRESOURCE src) {
 Device *d=dev(h);if(!predicate_allows(d))return;
 Resource *r=res(src);for(UINT i=0;i<r->levels*r->layers;i++)copy_region(d,res(dst),i,0,0,0,r,i,nullptr);
}
BOOL APIENTRY ResourceIsStagingBusy(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr){Resource *r=res(hr);return !ready(dev(h),std::max(r->storage.used,r->mapping.pending));}
void APIENTRY ResourceReadAfterWriteHazard(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr){Resource *r=res(hr);if(r && restore_image(dev(h),r))access(dev(h),r->storage,VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,r->storage.image?VK_ACCESS_SHADER_READ_BIT:VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_UNIFORM_READ_BIT|VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDEX_READ_BIT);}
void APIENTRY ShaderResourceViewReadAfterWriteHazard(D3D10DDI_HDEVICE h,D3D10DDI_HSHADERRESOURCEVIEW hv,D3D10DDI_HRESOURCE hr){View *v=object<View>(hv);Resource *r=res(hr);if(v && r && restore_image(dev(h),r))access(dev(h),r->storage,VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,VK_ACCESS_SHADER_READ_BIT,false,v->level,v->levels,v->layer,v->layers);}
void APIENTRY ResourceResolveSubResource(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hd,UINT ds,D3D10DDI_HRESOURCE hs,UINT ss,DXGI_FORMAT f) {
 if(!predicate_allows(dev(h)))return;
 Device *d=dev(h);Resource *dst=res(hd),*src=res(hs);
 if(!restore_image(d,dst))return;
 VkFormat typed=format(f);
 if(!src->storage.image || !dst->storage.image || src->samples==VK_SAMPLE_COUNT_1_BIT ||
    dst->samples!=VK_SAMPLE_COUNT_1_BIT || src->vkformat!=typed || dst->vkformat!=typed ||
    aspects(f)!=VK_IMAGE_ASPECT_COLOR_BIT || planar(f)) {
   error(d,DXGI_ERROR_UNSUPPORTED);
   return;
 }
 UINT sl=ss%src->levels,dl=ds%dst->levels;
 VkImageResolve resolve{};
 resolve.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,sl,ss/src->levels,1};
 resolve.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,dl,ds/dst->levels,1};
 resolve.extent={std::max(1u,src->width>>sl),std::max(1u,src->height>>sl),1};
 if(!begin(d))return;
 access(d,src->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,sl,1,resolve.srcSubresource.baseArrayLayer,1);
 access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,dl,1,resolve.dstSubresource.baseArrayLayer,1);
 d->vk.CmdResolveImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&resolve);
}

SIZE_T APIENTRY CalcPrivateRenderTargetViewSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATERENDERTARGETVIEW *){return sizeof(View);}
SIZE_T APIENTRY CalcPrivateDepthStencilViewSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATEDEPTHSTENCILVIEW *){return sizeof(View);}
SIZE_T APIENTRY CalcPrivateShaderResourceViewSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATESHADERRESOURCEVIEW *){return sizeof(View);}
void APIENTRY CreateRenderTargetView(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATERENDERTARGETVIEW *p,D3D10DDI_HRENDERTARGETVIEW hv,D3D10DDI_HRTRENDERTARGETVIEW) {
 auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;
 if(p->ResourceDimension==D3D10DDIRESOURCE_BUFFER){v->first=p->Buffer.FirstElement;v->count=p->Buffer.NumElements;}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE3D){v->level=p->Tex3D.MipSlice;v->layer=p->Tex3D.FirstW;UINT max_w=std::max(1u,v->resource->depth>>v->level);v->layers=p->Tex3D.WSize==~0u?(max_w>v->layer?max_w-v->layer:1):std::max(1u,p->Tex3D.WSize);}
 else {v->level=p->Tex2D.MipSlice;v->layer=p->Tex2D.FirstArraySlice;v->layers=std::max(1u,p->Tex2D.ArraySize);}view_create(dev(h),v);
}
void APIENTRY CreateDepthStencilView(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATEDEPTHSTENCILVIEW *p,D3D10DDI_HDEPTHSTENCILVIEW hv,D3D10DDI_HRTDEPTHSTENCILVIEW) {
 auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;v->level=p->Tex2D.MipSlice;v->layer=p->Tex2D.FirstArraySlice;v->layers=std::max(1u,p->Tex2D.ArraySize);view_create(dev(h),v);
}
void APIENTRY CreateShaderResourceView(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATESHADERRESOURCEVIEW *p,D3D10DDI_HSHADERRESOURCEVIEW hv,D3D10DDI_HRTSHADERRESOURCEVIEW) {
 auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;
 if(p->ResourceDimension==D3D10DDIRESOURCE_BUFFER){v->first=p->Buffer.FirstElement;v->count=p->Buffer.NumElements;}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURECUBE){v->cube=true;v->level=p->TexCube.MostDetailedMip;v->levels=p->TexCube.MipLevels;v->layer=0;v->layers=6;if(v->levels==~0u)v->levels=v->resource->levels-v->level;}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE3D){v->level=p->Tex3D.MostDetailedMip;v->levels=p->Tex3D.MipLevels;v->layer=0;v->layers=1;if(v->levels==~0u)v->levels=v->resource->levels-v->level;}
 else {v->level=p->Tex2D.MostDetailedMip;v->levels=p->Tex2D.MipLevels;v->layer=p->Tex2D.FirstArraySlice;v->layers=std::max(1u,p->Tex2D.ArraySize);if(v->levels==~0u)v->levels=v->resource->levels-v->level;}
 view_create(dev(h),v,true);
}
void APIENTRY DestroyRenderTargetView(D3D10DDI_HDEVICE h,D3D10DDI_HRENDERTARGETVIEW hv){Device *d=dev(h);View *v=object<View>(hv);view_destroy(d,v);v->~View();}
void APIENTRY DestroyDepthStencilView(D3D10DDI_HDEVICE h,D3D10DDI_HDEPTHSTENCILVIEW hv){Device *d=dev(h);View *v=object<View>(hv);view_destroy(d,v);v->~View();}
void APIENTRY DestroyShaderResourceView(D3D10DDI_HDEVICE h,D3D10DDI_HSHADERRESOURCEVIEW hv){Device *d=dev(h);View *v=object<View>(hv);view_destroy(d,v);v->~View();}
bool clear_attachment(Device *d,View *v,const VkClearAttachment &value) {
 if(!d->render_pass || v->layers!=1)return false;
 VkClearAttachment clear=value;bool found=false;
 if(clear.aspectMask==VK_IMAGE_ASPECT_COLOR_BIT) {
   UINT position=0;
   for(UINT i=0;i<d->pass_targets;i++)if(d->pass_formats[i]!=VK_FORMAT_UNDEFINED) {
     if(d->pass_views[position++]==v->image){clear.colorAttachment=i;found=true;break;}
   }
 } else found=d->pass_formats[8]!=VK_FORMAT_UNDEFINED && d->pass_views.back()==v->image;
 if(!found)return false;
 VkClearRect rect{{{0,0},{std::max(1u,v->resource->width>>v->level),std::max(1u,v->resource->height>>v->level)}},0,1};
 d->vk.CmdClearAttachments(d->cmd,1,&clear,1,&rect);v->resource->storage.discarded=0;return true;
}
void APIENTRY ClearRenderTargetView(D3D10DDI_HDEVICE h,D3D10DDI_HRENDERTARGETVIEW hv,FLOAT color[4]) {
 if(!predicate_allows(dev(h)))return;
 Device *d=dev(h);View *v=object<View>(hv);if(!view_create(d,v))return;
 VkClearAttachment clear{};clear.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;memcpy(clear.clearValue.color.float32,color,16);
 if(clear_attachment(d,v,clear))return;
 Storage &s=v->resource->storage;
 if(!d->render_pass && s.image && v->layers==1 && format(v->format)==v->resource->vkformat && !planar(v->resource->format)) {
   if(s.clear_pending && (s.clear_level!=v->level || s.clear_layer!=v->layer || s.clear_layers!=v->layers))flush_pending_clear(d,s);
   if(!s.clear_pending)d->pending_clears.push_back(&s);
   s.clear_pending=VK_IMAGE_ASPECT_COLOR_BIT;
   memcpy(s.clear_value.color.float32,color,16);
   s.clear_level=v->level;s.clear_layer=v->layer;s.clear_layers=v->layers;s.discarded=0;
   return;
 }
 drop_pending_clear(d,&s);
 access(d,s,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,v->level,1,v->layer,v->layers);
 VkClearColorValue c;memcpy(c.float32,color,sizeof(c.float32));VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,v->level,1,v->layer,v->layers};
 d->vk.CmdClearColorImage(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,&c,1,&range);
}
void APIENTRY ClearDepthStencilView(D3D10DDI_HDEVICE h,D3D10DDI_HDEPTHSTENCILVIEW hv,UINT flags,FLOAT depth,UINT8 stencil) {
 if(!predicate_allows(dev(h)))return;
 Device *d=dev(h);View *v=object<View>(hv);if(!view_create(d,v))return;
 VkImageAspectFlags mask=(flags&D3D10_DDI_CLEAR_DEPTH?VK_IMAGE_ASPECT_DEPTH_BIT:0u)|(flags&D3D10_DDI_CLEAR_STENCIL?VK_IMAGE_ASPECT_STENCIL_BIT:0u);
 if(!mask)return;
 VkClearAttachment clear{};clear.aspectMask=mask;clear.clearValue.depthStencil={depth,stencil};
 if(clear_attachment(d,v,clear))return;
 Storage &s=v->resource->storage;
 if(!d->render_pass && s.image && v->layers==1) {
   if(s.clear_pending && (s.clear_level!=v->level || s.clear_layer!=v->layer || s.clear_layers!=v->layers))flush_pending_clear(d,s);
   if(!s.clear_pending)d->pending_clears.push_back(&s);
   s.clear_pending|=mask;
   if(mask&VK_IMAGE_ASPECT_DEPTH_BIT)s.clear_value.depthStencil.depth=depth;
   if(mask&VK_IMAGE_ASPECT_STENCIL_BIT)s.clear_value.depthStencil.stencil=stencil;
   s.clear_level=v->level;s.clear_layer=v->layer;s.clear_layers=v->layers;s.discarded&=~mask;
   return;
 }
 if(s.clear_pending)flush_pending_clear(d,s);
 access(d,s,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,v->level,1,v->layer,v->layers);
 VkClearDepthStencilValue value{depth,stencil};VkImageSubresourceRange range{mask,v->level,1,v->layer,v->layers};
 d->vk.CmdClearDepthStencilImage(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,&value,1,&range);
}
