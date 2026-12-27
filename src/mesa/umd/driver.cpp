#include "umd.h"
#include "../dxgi-overlay.h"
#include "rotation.h"
#include "batch-trace.h"

void APIENTRY DestroyDevice(D3D10DDI_HDEVICE h){Device *d=dev(h);destroy(d);d->~Device();}
template<class T> static void device_functions(T *f) {
#define DDI(slot,name) if constexpr(requires { static_cast<decltype(f->slot)>(name); })f->slot=name;
#define DXGI(slot,name)
#include "callbacks.inc"
#undef DXGI
#undef DDI
}
void APIENTRY RelocateDeviceFuncs(D3D10DDI_HDEVICE,D3D10DDI_DEVICEFUNCS *f){device_functions(f);}
void APIENTRY RelocateDeviceFuncs(D3D10DDI_HDEVICE,D3D11_1DDI_DEVICEFUNCS *f){device_functions(f);d3d11_functions(f);}
static void process(Device *d){if(d->amortized && !d->processing){d->processing=true;d->amortized(d->core);d->processing=false;}}
BOOL APIENTRY Flush(D3D10DDI_HDEVICE h,UINT){Device *d=dev(h);BOOL result=flush(d);if(result)process(d);return result;}
void APIENTRY Flush(D3D10DDI_HDEVICE h){Device *d=dev(h);if(flush(d))process(d);}
static VkSampleCountFlags attachment_samples(Device *d,VkFormat format,VkFormatFeatureFlags features) {
 VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
 if(features&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
 else if(features&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)usage|=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
 else return 0;

 VkImageFormatProperties properties{};
 if(d->vk.GetPhysicalDeviceImageFormatProperties(d->physical,format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,0,&properties)!=VK_SUCCESS)return 0;
 return properties.sampleCounts&(VK_SAMPLE_COUNT_2_BIT|VK_SAMPLE_COUNT_4_BIT|VK_SAMPLE_COUNT_8_BIT);
}
static bool depth_format(DXGI_FORMAT f) {
 return f==DXGI_FORMAT_D32_FLOAT_S8X24_UINT || f==DXGI_FORMAT_D32_FLOAT ||
        f==DXGI_FORMAT_D24_UNORM_S8_UINT || f==DXGI_FORMAT_D16_UNORM;
}
static bool depth_srv_format(DXGI_FORMAT f) {
 return f==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS || f==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT ||
        f==DXGI_FORMAT_R24_UNORM_X8_TYPELESS || f==DXGI_FORMAT_X24_TYPELESS_G8_UINT;
}
static bool integer_format(DXGI_FORMAT f) {
 switch(f) {
 case DXGI_FORMAT_R32G32B32A32_UINT: case DXGI_FORMAT_R32G32B32A32_SINT:
 case DXGI_FORMAT_R32G32B32_UINT: case DXGI_FORMAT_R32G32B32_SINT:
 case DXGI_FORMAT_R16G16B16A16_UINT: case DXGI_FORMAT_R16G16B16A16_SINT:
 case DXGI_FORMAT_R32G32_UINT: case DXGI_FORMAT_R32G32_SINT:
 case DXGI_FORMAT_R10G10B10A2_UINT:
 case DXGI_FORMAT_R8G8B8A8_UINT: case DXGI_FORMAT_R8G8B8A8_SINT:
 case DXGI_FORMAT_R16G16_UINT: case DXGI_FORMAT_R16G16_SINT:
 case DXGI_FORMAT_R32_UINT: case DXGI_FORMAT_R32_SINT:
 case DXGI_FORMAT_R8G8_UINT: case DXGI_FORMAT_R8G8_SINT:
 case DXGI_FORMAT_R16_UINT: case DXGI_FORMAT_R16_SINT:
 case DXGI_FORMAT_R8_UINT: case DXGI_FORMAT_R8_SINT:
   return true;
 default: return false;
 }
}
static bool srgb_format(DXGI_FORMAT f) {
 return f==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
        f==DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f==DXGI_FORMAT_BC1_UNORM_SRGB ||
        f==DXGI_FORMAT_BC2_UNORM_SRGB || f==DXGI_FORMAT_BC3_UNORM_SRGB ||
        f==DXGI_FORMAT_BC7_UNORM_SRGB;
}
static bool logic_op_format(DXGI_FORMAT f) {
 if(integer_format(f))return true;
 switch(f) {
 case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R10G10B10A2_UNORM:
 case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM:
 case DXGI_FORMAT_R16G16_UNORM: case DXGI_FORMAT_R8G8_UNORM:
 case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_A8_UNORM:
 case DXGI_FORMAT_B5G6R5_UNORM: case DXGI_FORMAT_B5G5R5A1_UNORM: case DXGI_FORMAT_B4G4R4A4_UNORM:
   return true;
 default: return false;
 }
}
void APIENTRY CheckFormatSupport(D3D10DDI_HDEVICE h,DXGI_FORMAT f,UINT *caps) {
 *caps=0;VkFormat vk=format(f);if(vk==VK_FORMAT_UNDEFINED){*caps=D3D10_DDI_FORMAT_SUPPORT_NOT_SUPPORTED;return;}
 if(typeless(f))return;
 if(f==DXGI_FORMAT_P010){*caps=D3D11_1DDI_FORMAT_SUPPORT_DECODER_OUTPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT|D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE;return;}
 if(f==DXGI_FORMAT_NV12){*caps=D3D11_1DDI_FORMAT_SUPPORT_DECODER_OUTPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT|D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET|D3D11_1DDI_FORMAT_SUPPORT_CAPTURE;return;}
 Device *d=dev(h);VkFormatProperties properties{};d->vk.GetPhysicalDeviceFormatProperties(d->physical,vk,&properties);
 VkSampleCountFlags msaa=attachment_samples(d,vk,properties.optimalTilingFeatures);
 if(depth_format(f)) {
   if(msaa)*caps|=D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;
   return;
 }
 if(depth_srv_format(f)) {
   if(msaa)*caps|=D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
   if(f==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS || f==DXGI_FORMAT_R24_UNORM_X8_TYPELESS)
     *caps|=D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE|D3D11_1DDI_FORMAT_SUPPORT_SHADER_GATHER;
   return;
 }
 if(block_compressed(f) || f==DXGI_FORMAT_R9G9B9E5_SHAREDEXP) {
   if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)
     *caps|=D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE|D3D11_1DDI_FORMAT_SUPPORT_SHADER_GATHER;
   return;
 }
 bool is_int=integer_format(f),is_srgb=srgb_format(f),no_uav=is_srgb || f==DXGI_FORMAT_B8G8R8X8_UNORM;
 if(f==DXGI_FORMAT_B8G8R8A8_UNORM || f==DXGI_FORMAT_R8G8B8A8_UNORM)*caps|=D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT|D3D11_1DDI_FORMAT_SUPPORT_CAPTURE;
 if(f==DXGI_FORMAT_B8G8R8A8_UNORM || f==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f==DXGI_FORMAT_B8G8R8X8_UNORM ||
    f==DXGI_FORMAT_R8G8B8A8_UNORM || f==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
    f==DXGI_FORMAT_R10G10B10A2_UNORM || f==DXGI_FORMAT_R16G16B16A16_FLOAT)
   *caps|=D3D11_1DDI_FORMAT_SUPPORT_DISPLAY;
 if(mpo_format(f,d->planes))*caps|=D3D11_1DDI_FORMAT_SUPPORT_MULTIPLANE_OVERLAY;
 if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) {
   *caps|=D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET;
   if(d->logic_op && logic_op_format(f))*caps|=D3D11_1DDI_FORMAT_SUPPORT_OUTPUT_MERGER_LOGIC_OP;
 }
 if(!is_int && (properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT))*caps|=D3D10_DDI_FORMAT_SUPPORT_BLENDABLE;
 if(!is_int && (properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))*caps|=D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE|D3D11_1DDI_FORMAT_SUPPORT_SHADER_GATHER;
 if(!is_srgb && (properties.bufferFeatures&VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT))*caps|=D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER;
 if(!is_srgb && (properties.bufferFeatures&VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT))*caps|=D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
 if(!no_uav && ((properties.optimalTilingFeatures&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) || (properties.bufferFeatures&VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT)))
   *caps|=D3D11_1DDI_FORMAT_SUPPORT_UAV_WRITES;
 if(msaa)
   *caps|=D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET|D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
}
void APIENTRY CheckMultisampleQualityLevels(D3D10DDI_HDEVICE h,DXGI_FORMAT f,UINT count,UINT *levels) {
 *levels=0;
 VkFormat vk=format(f);
 if(vk==VK_FORMAT_UNDEFINED)return;
 if(count==1){*levels=1;return;}
 if(count!=2 && count!=4 && count!=8)return;
 if(depth_srv_format(f) || block_compressed(f) || f==DXGI_FORMAT_NV12 || f==DXGI_FORMAT_P010 || f==DXGI_FORMAT_R9G9B9E5_SHAREDEXP)return;
 Device *d=dev(h);
 VkFormatProperties properties{};
 d->vk.GetPhysicalDeviceFormatProperties(d->physical,vk,&properties);
 *levels=(attachment_samples(d,vk,properties.optimalTilingFeatures)&count)!=0;
}
void APIENTRY SetTextFilterSize(D3D10DDI_HDEVICE h,UINT w,UINT height){if(w||height)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
SIZE_T APIENTRY CalcPrivateDeviceSize(D3D10DDI_HADAPTER,const D3D10DDIARG_CALCPRIVATEDEVICESIZE *){return sizeof(Device);}
static HRESULT APIENTRY _Blt1(DXGI_DDI_ARG_BLT1 *);
static bool pinned(DXGI_DDI_HRESOURCE h){return h && res(h)->storage.memory;}
static HRESULT pinned_priority(DXGI_DDI_HRESOURCE h,UINT priority){
 if(!h)return E_INVALIDARG;
 res(h)->storage.disposable=priority<DXGI_RESOURCE_PRIORITY_NORMAL;
 return S_OK;
}
static D3DKMT_HANDLE allocation(DXGI_DDI_HRESOURCE h){return h?res(h)->allocation:0;}
static auto &callbacks(DXGI_DDI_HDEVICE h){return dev(h)->callbacks;}
static HANDLE runtime(DXGI_DDI_HDEVICE h){return dev(h)->runtime;}
static D3DKMT_HANDLE paging(DXGI_DDI_HDEVICE h){return SUCCEEDED(paging_queue(dev(h)))?dev(h)->paging_queue:0;}
static MpoCaps mpo_caps(DXGI_DDI_HDEVICE h){auto *d=dev(h);return {d->planes,d->overlay_scale};}
#include "../dxgi-memory.h"
static HRESULT APIENTRY _OverlayCaps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS *);
static HRESULT APIENTRY _OverlayFilterRange(void *);
static HRESULT APIENTRY _CheckOverlay(DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYSUPPORT *);
static HRESULT APIENTRY _PresentOverlay(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY *);
static void modern_dxgi_functions(DXGI1_6_1_DDI_BASE_FUNCTIONS *);
static void APIENTRY RelocateModernDeviceFuncs(D3D10DDI_HDEVICE,D3DWDDM2_2DDI_DEVICEFUNCS *);
static void APIENTRY ResourceLayout(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr,UINT count,D3DKMT_HANDLE *allocation,
 D3DWDDM2_0DDI_TEXTURE_LAYOUT *layout,UINT *transition,D3DWDDM2_0DDI_SUBRESOURCE_LAYOUT *subresources) {
 Device *d=dev(h);Resource *r=res(hr);
 *allocation=r->allocation;*layout=D3DWDDM2_0DDI_TL_UNDEFINED;*transition=0;
 if(!r->allocation || !r->storage.image || r->storage.surface.flagsAddress || planar(r->format))return;
 *layout=D3DWDDM2_0DDI_TL_ROW_MAJOR;*transition=r->levels;
 if(!subresources)return;
 for(UINT i=0;i<count && i<r->levels*r->layers;i++) {
   VkImageSubresource sub{VK_IMAGE_ASPECT_COLOR_BIT,i%r->levels,i/r->levels};
   VkSubresourceLayout result{};
   d->vk.GetImageSubresourceLayout(d->device,r->storage.image,&sub,&result);
   subresources[i]={result.offset,{},result.rowPitch,result.depthPitch};
 }
}
static void resource_token(Device *d,HANDLE token,PFND3DDDI_SYNCTOKENCB cb,bool acquire) {
 if(!token || !cb)return;
 BatchTrace trace(acquire?L"acquire":L"release");
 if(!flush(d,d->synchronous_handoff) || !wddm_sync(d))return;
 D3DDDICB_SYNCTOKEN data{token,1,&d->context};
 HRESULT hr=cb(d->runtime,&data);
 if(FAILED(hr))error(d,hr);
}
static void APIENTRY RelocateModernDeviceFuncs(D3D10DDI_HDEVICE,D3DWDDM2_2DDI_DEVICEFUNCS *f) {
 device_functions(f);d3d11_functions(f);
 f->pfnRelocateDeviceFuncs=RelocateModernDeviceFuncs;
 f->pfnFlush=[](D3D10DDI_HDEVICE h,UINT,UINT flags){return Flush(h,flags);};
 f->pfnCheckMultisampleQualityLevels=[](D3D10DDI_HDEVICE h,DXGI_FORMAT fmt,UINT n,UINT,UINT *levels){
   CheckMultisampleQualityLevels(h,fmt,n,levels);
 };
 f->pfnCalcPrivateShaderResourceViewSize=[](D3D10DDI_HDEVICE,const D3DWDDM2_0DDIARG_CREATESHADERRESOURCEVIEW *)->SIZE_T{return sizeof(View);};
 f->pfnCreateShaderResourceView=[](D3D10DDI_HDEVICE h,const D3DWDDM2_0DDIARG_CREATESHADERRESOURCEVIEW *p,D3D10DDI_HSHADERRESOURCEVIEW view,D3D10DDI_HRTSHADERRESOURCEVIEW rt){
   D3D11DDIARG_CREATESHADERRESOURCEVIEW desc{p->hDrvResource,p->Format,p->ResourceDimension};
   if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE2D)
     desc.Tex2D={p->Tex2D.MostDetailedMip,p->Tex2D.FirstArraySlice,p->Tex2D.MipLevels,p->Tex2D.ArraySize};
   else memcpy(&desc.Buffer,&p->Buffer,sizeof(desc)-offsetof(D3D11DDIARG_CREATESHADERRESOURCEVIEW,Buffer));
   CreateShaderResourceView(h,&desc,view,rt);
 };
 f->pfnCalcPrivateRenderTargetViewSize=[](D3D10DDI_HDEVICE,const D3DWDDM2_0DDIARG_CREATERENDERTARGETVIEW *)->SIZE_T{return sizeof(View);};
 f->pfnCreateRenderTargetView=[](D3D10DDI_HDEVICE h,const D3DWDDM2_0DDIARG_CREATERENDERTARGETVIEW *p,D3D10DDI_HRENDERTARGETVIEW view,D3D10DDI_HRTRENDERTARGETVIEW rt){
   D3D10DDIARG_CREATERENDERTARGETVIEW desc{p->hDrvResource,p->Format,p->ResourceDimension};
   if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE2D)
     desc.Tex2D={p->Tex2D.MipSlice,p->Tex2D.FirstArraySlice,p->Tex2D.ArraySize};
   else memcpy(&desc.Buffer,&p->Buffer,sizeof(desc)-offsetof(D3D10DDIARG_CREATERENDERTARGETVIEW,Buffer));
   CreateRenderTargetView(h,&desc,view,rt);
 };
 f->pfnCalcPrivateUnorderedAccessViewSize=[](D3D10DDI_HDEVICE,const D3DWDDM2_0DDIARG_CREATEUNORDEREDACCESSVIEW *)->SIZE_T{return sizeof(UnorderedView);};
 f->pfnCreateUnorderedAccessView=[](D3D10DDI_HDEVICE h,const D3DWDDM2_0DDIARG_CREATEUNORDEREDACCESSVIEW *p,D3D11DDI_HUNORDEREDACCESSVIEW view,D3D11DDI_HRTUNORDEREDACCESSVIEW rt){
   D3D11DDIARG_CREATEUNORDEREDACCESSVIEW desc{p->hDrvResource,p->Format,p->ResourceDimension};
   if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE2D)
     desc.Tex2D={p->Tex2D.MipSlice,p->Tex2D.FirstArraySlice,p->Tex2D.ArraySize};
   else memcpy(&desc.Buffer,&p->Buffer,sizeof(desc)-offsetof(D3D11DDIARG_CREATEUNORDEREDACCESSVIEW,Buffer));
   CreateUnorderedAccessView(h,&desc,view,rt);
 };
 f->pfnCalcPrivateRasterizerStateSize=[](D3D10DDI_HDEVICE,const D3DWDDM2_0DDI_RASTERIZER_DESC *)->SIZE_T{return sizeof(Raster);};
 f->pfnCreateRasterizerState=[](D3D10DDI_HDEVICE h,const D3DWDDM2_0DDI_RASTERIZER_DESC *p,D3D10DDI_HRASTERIZERSTATE s,D3D10DDI_HRTRASTERIZERSTATE rt){
   D3D11_1_DDI_RASTERIZER_DESC desc{p->FillMode,p->CullMode,p->FrontCounterClockwise,p->DepthBias,p->DepthBiasClamp,
     p->SlopeScaledDepthBias,p->DepthClipEnable,p->ScissorEnable,p->MultisampleEnable,p->AntialiasedLineEnable,p->ForcedSampleCount};
   CreateRasterizerState(h,&desc,s,rt);
 };
 f->pfnCalcPrivateQuerySize=[](D3D10DDI_HDEVICE,const D3DWDDM2_0DDIARG_CREATEQUERY *)->SIZE_T{return sizeof(Query);};
 f->pfnCreateQuery=[](D3D10DDI_HDEVICE h,const D3DWDDM2_0DDIARG_CREATEQUERY *p,D3D10DDI_HQUERY q,D3D10DDI_HRTQUERY rt){
   D3D10DDIARG_CREATEQUERY desc{p->Query,p->MiscFlags};CreateQuery(h,&desc,q,rt);
 };
 f->pfnGetResourceLayout=ResourceLayout;
 f->pfnAcquireResource=[](D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE,HANDLE token){auto *d=dev(h);resource_token(d,token,d->callbacks.pfnAcquireResourceCb,true);};
 f->pfnReleaseResource=[](D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE,HANDLE token){auto *d=dev(h);resource_token(d,token,d->callbacks.pfnReleaseResourceCb,false);};
}
HRESULT APIENTRY CreateDevice(D3D10DDI_HADAPTER ha,D3D10DDIARG_CREATEDEVICE *p) {
 const bool modern=p->Interface==D3DWDDM2_2_DDI_INTERFACE_VERSION &&
   IS_DXGI1_6_1_BASE_FUNCTIONS(p->Interface,p->Version);
 if(!modern && p->Interface!=D3D10_0_DDI_INTERFACE_VERSION && p->Interface!=D3D10_0_x_DDI_INTERFACE_VERSION && p->Interface!=D3D10_0_7_DDI_INTERFACE_VERSION && p->Interface!=D3D11_1_DDI_INTERFACE_VERSION)return E_NOINTERFACE;
 auto *a=object<Adapter>(ha);auto *d=new(p->hDrvDevice.pDrvPrivate) Device{};
 d->overlay_scale=a->overlay_scale;d->planes=a->planes;d->runtime=p->hRTDevice.handle;d->adapter=a->runtime;d->core=p->hRTCoreLayer;d->callbacks=*p->pKTCallbacks;d->errors=*p->pUMCallbacks;d->present=p->DXGIBaseDDI.pDXGIBaseCallbacks;
 if(modern)d->amortized=p->pWDDM2_2UMCallbacks->pfnPerformAmortizedProcessingCb;
 else if(p->Interface==D3D11_1_DDI_INTERFACE_VERSION)d->amortized=p->p11UMCallbacks->pfnPerformAmortizedProcessingCb;
 InitializeCriticalSection(&d->lock);
 if(!initialize(d)){HRESULT hr=FAILED(d->failure)?d->failure:E_FAIL;destroy(d);d->~Device();return hr;}
 if(modern) {
   RelocateModernDeviceFuncs(p->hDrvDevice,p->pWDDM2_2DeviceFuncs);
   if(p->ppfnRetrieveSubObject)*p->ppfnRetrieveSubObject=retrieve_video;
   modern_dxgi_functions(p->DXGIBaseDDI.pDXGIDDIBaseFunctions6_1);
   return S_OK;
 } else if(p->Interface==D3D11_1_DDI_INTERFACE_VERSION) {
   device_functions(p->p11_1DeviceFuncs);d3d11_functions(p->p11_1DeviceFuncs);
   *p->ppfnRetrieveSubObject=retrieve_video;
 } else device_functions(p->pDeviceFuncs);
#define DDI(slot,name)
#define DXGI(slot,name) p->DXGIBaseDDI.pDXGIDDIBaseFunctions->slot=name;
#include "callbacks.inc"
#undef DXGI
#undef DDI
 if(p->Interface==D3D10_0_7_DDI_INTERFACE_VERSION || p->Interface==D3D11_1_DDI_INTERFACE_VERSION)p->DXGIBaseDDI.pDXGIDDIBaseFunctions2->pfnResolveSharedResource=_ResolveSharedResource;
 if(p->Interface==D3D11_1_DDI_INTERFACE_VERSION) {
   auto *f=p->DXGIBaseDDI.pDXGIDDIBaseFunctions3;
   f->pfnBlt1=_Blt1;f->pfnOfferResources=_OfferResources;f->pfnReclaimResources=_ReclaimResources;
   if(IS_DXGI_MULTIPLANE_OVERLAY_FUNCTIONS(p->Interface,p->Version)) {
     f->pfnGetMultiplaneOverlayCaps=_OverlayCaps;
     f->pfnGetMultiplaneOverlayFilterRange=_OverlayFilterRange;
     f->pfnCheckMultiplaneOverlaySupport=_CheckOverlay;
     f->pfnPresentMultiplaneOverlay=_PresentOverlay;
   }
 }
 return S_OK;
}
static HRESULT APIENTRY CloseAdapter(D3D10DDI_HADAPTER h){delete object<Adapter>(h);return S_OK;}
static HRESULT open_adapter(D3D10DDIARG_OPENADAPTER *p) {
 A830_ADAPTER_INFO info{};D3DDDICB_QUERYADAPTERINFO query{&info,sizeof(info)};
 if(!p->pAdapterCallbacks || !p->pAdapterCallbacks->pfnQueryAdapterInfoCb)return E_INVALIDARG;
 HRESULT hr=p->pAdapterCallbacks->pfnQueryAdapterInfoCb(p->hRTAdapter.handle,&query);
 if(FAILED(hr) || info.Version!=A830_ABI_VERSION || !(info.Flags&2))return DXGI_ERROR_UNSUPPORTED;
 auto *a=new(std::nothrow) Adapter{p->hRTAdapter.handle,(info.Flags&A830_ADAPTER_DUAL_PLANE)?2u:1u,!!(info.Flags&A830_ADAPTER_RGB_SCALE)};if(!a)return E_OUTOFMEMORY;
 p->hAdapter.pDrvPrivate=a;p->pAdapterFuncs->pfnCalcPrivateDeviceSize=CalcPrivateDeviceSize;p->pAdapterFuncs->pfnCreateDevice=CreateDevice;p->pAdapterFuncs->pfnCloseAdapter=CloseAdapter;
 return S_OK;
}
extern "C" HRESULT APIENTRY OpenAdapter10(D3D10DDIARG_OPENADAPTER *p){return open_adapter(p);}
static HRESULT APIENTRY versions(D3D10DDI_HADAPTER,UINT32 *count,UINT64 *values) {
 const UINT64 supported[]={D3DWDDM2_2_DDI_SUPPORTED,D3D11_1_DDI_SUPPORTED,
   D3D10_0_DDI_SUPPORTED,D3D10_0_x_DDI_SUPPORTED,D3D10_0_7_DDI_SUPPORTED};
 if(values && *count<std::size(supported))return E_OUTOFMEMORY;*count=(UINT32)std::size(supported);if(values)memcpy(values,supported,sizeof(supported));return S_OK;
}
static HRESULT APIENTRY caps(D3D10DDI_HADAPTER,const D3D10_2DDIARG_GETCAPS *p) {
 if(!p->pData)return E_INVALIDARG;memset(p->pData,0,p->DataSize);
 if(p->Type==D3D11DDICAPS_3DPIPELINESUPPORT) {
   if(p->DataSize!=sizeof(D3D11DDI_3DPIPELINESUPPORT_CAPS))return E_INVALIDARG;
   ((D3D11DDI_3DPIPELINESUPPORT_CAPS *)p->pData)->Caps=
     D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_0)|
     D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_1)|
     D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_11_0);
 } else if(p->Type==D3D11DDICAPS_SHADER) {
   if(p->DataSize!=sizeof(D3D11DDI_SHADER_CAPS))return E_INVALIDARG;
   ((D3D11DDI_SHADER_CAPS *)p->pData)->Caps=D3D11DDICAPS_SHADER_COMPUTE_PLUS_RAW_AND_STRUCTURED_BUFFERS_IN_SHADER_4_X;
 } else if(p->Type==D3D11_1DDICAPS_D3D11_OPTIONS) {
   if(p->DataSize!=sizeof(D3D11_1DDI_D3D11_OPTIONS_DATA))return E_INVALIDARG;
   ((D3D11_1DDI_D3D11_OPTIONS_DATA *)p->pData)->OutputMergerLogicOp=TRUE;
 } else if(p->Type==D3D11_1DDICAPS_ARCHITECTURE_INFO) {
   if(p->DataSize!=sizeof(D3D11_1DDI_ARCHITECTURE_INFO_DATA))return E_INVALIDARG;
   ((D3D11_1DDI_ARCHITECTURE_INFO_DATA *)p->pData)->TileBasedDeferredRenderer=TRUE;
 } else if(p->Type==D3DWDDM2_0DDICAPS_GPUVA_CAPS) {
   if(p->DataSize!=sizeof(D3DWDDM2_0DDI_GPUVA_CAPS_DATA))return E_INVALIDARG;
   static_cast<D3DWDDM2_0DDI_GPUVA_CAPS_DATA *>(p->pData)->MaxGPUVirtualAddressBitsPerResource=std::bit_width(GPU_MAX_BUFFER_SIZE);
 }
 return S_OK;
}
extern "C" HRESULT APIENTRY OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *p){HRESULT hr=open_adapter(p);if(SUCCEEDED(hr)){p->pAdapterFuncs_2->pfnGetSupportedVersions=versions;p->pAdapterFuncs_2->pfnGetCaps=caps;}return hr;}
static void sync_display_rotation(Device *d) {
 ULONGLONG now=GetTickCount64();
 if(!d->last_rotation || now-d->rotation_check>=500) {
   d->rotation_check=now;DEVMODEW mode{};mode.dmSize=sizeof(mode);
   if(EnumDisplaySettingsW(nullptr,ENUM_CURRENT_SETTINGS,&mode) && (mode.dmFields&DM_DISPLAYORIENTATION) &&
      mode.dmDisplayOrientation<=DMDO_270 && mode.dmDisplayOrientation+1!=d->last_rotation) {
     A830_DISPLAY_ROTATION rotation={A830_ABI_VERSION,mode.dmDisplayOrientation+1};D3DDDICB_ESCAPE e{};
     e.hDevice=d->runtime;e.pPrivateDriverData=&rotation;e.PrivateDriverDataSize=sizeof(rotation);
     if(SUCCEEDED(d->callbacks.pfnEscapeCb(d->adapter,&e)))d->last_rotation=rotation.Rotation;
   }
 }
}
HRESULT APIENTRY _Present(DXGI_DDI_ARG_PRESENT *p) {
 Device *d=dev(p->hDevice);Resource *r=res(p->hSurfaceToPresent);if(!r || !r->allocation)return E_INVALIDARG;
 Resource *dst=p->hDstResource?res(p->hDstResource):nullptr;
 if(!make_resident(d,r) || (dst && !make_resident(d,dst)))return FAILED(d->failure)?d->failure:E_FAIL;

 d->present_write=r->allocation;
 bool flushed=flush(d);
 d->present_write=0;
 if(!flushed || !wddm_sync(d))return FAILED(d->failure)?d->failure:E_FAIL;
 DXGIDDICB_PRESENT present{};present.hSrcAllocation=r->allocation;if(dst)present.hDstAllocation=dst->allocation;present.hContext=d->context;present.pDXGIContext=p->pDXGIContext;
 EnterCriticalSection(&d->lock);HRESULT hr=d->present->pfnPresentCb(d->runtime,&present);LeaveCriticalSection(&d->lock);
 if(SUCCEEDED(hr))sync_display_rotation(d);
 return hr;
}
static HRESULT APIENTRY _OverlayCaps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS *p) {
 p->MultiplaneOverlayCaps={p->VidPnSourceId==0?1u:0u,0};
 return S_OK;
}
static HRESULT APIENTRY _OverlayFilterRange(void *){return DXGI_ERROR_UNSUPPORTED;}
static HRESULT APIENTRY _CheckOverlay(DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYSUPPORT *p) {
 p->Supported=FALSE;
 if(p->VidPnSourceId || p->NumPlaneInfo!=1 || !p->pPlaneInfo)return S_OK;
 const auto &plane=p->pPlaneInfo[0];
 Resource *r=res(plane.hResource);
 if(!r || !r->allocation || !r->scanout_format || r->vidpn_source!=p->VidPnSourceId || plane.SubResourceIndex)return S_OK;
 const auto &a=plane.PlaneAttributes;
 auto full=[r](const RECT &rect){return !rect.left && !rect.top && rect.right==(LONG)r->width && rect.bottom==(LONG)r->height;};
 p->Supported=!(a.Flags&(DXGI_DDI_MULTIPLANE_OVERLAY_FLAG_VERTICAL_FLIP|DXGI_DDI_MULTIPLANE_OVERLAY_FLAG_HORIZONTAL_FLIP)) &&
   a.Rotation<=DXGI_DDI_MODE_ROTATION_IDENTITY && a.Blend==DXGI_DDI_MULTIPLANE_OVERLAY_BLEND_OPAQUE &&
   a.VideoFrameFormat==DXGI_DDI_MULIIPLANE_OVERLAY_VIDEO_FRAME_FORMAT_PROGRESSIVE &&
   a.StereoFormat==DXGI_DDI_MULTIPLANE_OVERLAY_STEREO_FORMAT_MONO && full(a.SrcRect) && full(a.DstRect);
 return S_OK;
}
static HRESULT APIENTRY _PresentOverlay(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY *p) {
 Device *d=dev(p->hDevice);
 if(p->VidPnSourceId || p->PresentPlaneCount>1 || (p->PresentPlaneCount && !p->pPresentPlanes))return E_INVALIDARG;
 const auto callback=d->present->pfnPresentMultiplaneOverlayCb;
 if(!callback)return DXGI_ERROR_UNSUPPORTED;
 DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY present{};
 present.pDXGIContext=p->pDXGIContext;present.hContext=d->context;
 if(p->PresentPlaneCount) {
   const auto &plane=p->pPresentPlanes[0];
   if(plane.LayerIndex)return E_INVALIDARG;
   if(plane.Enabled) {
     Resource *r=res(plane.hResource);
     if(!r || !r->allocation || plane.SubResourceIndex)return E_INVALIDARG;
     if(!make_resident(d,r) || !flush(d) || !wddm_sync(d))return FAILED(d->failure)?d->failure:E_FAIL;
     present.AllocationInfoCount=1;
     present.AllocationInfo[0]={r->allocation,plane.SubResourceIndex};
   }
 }
 EnterCriticalSection(&d->lock);
 HRESULT hr=callback(d->runtime,&present);
 LeaveCriticalSection(&d->lock);
 return hr;
}
HRESULT APIENTRY _ResolveSharedResource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *p){
 Device *d=dev(p->hDevice);Resource *r=res(p->hResource);
 BatchTrace trace(L"resolve");
 if(d->synchronous_handoff || !r || !r->allocation || !r->storage.external || !r->storage.address)
   return flush(d,true)?S_OK:d->failure;
 if(!flush(d))return d->failure;
 auto shared=d->shared_access.find(r->storage.address);
 if(shared==d->shared_access.end())return flush(d,true)?S_OK:d->failure;
 uint64_t serial=std::max(r->storage.used,shared->second.used);
 return wait_for(d,serial,true)?S_OK:d->failure;
}
HRESULT APIENTRY _SetDisplayMode(DXGI_DDI_ARG_SETDISPLAYMODE *p) {
 Device *d=dev(p->hDevice);Resource *r=res(p->hResource);
 if(!r || !r->allocation || p->SubResourceIndex)return E_INVALIDARG;
 if(!make_resident(d,r))return FAILED(d->failure)?d->failure:E_FAIL;
 D3DDDICB_SETDISPLAYMODE mode{};mode.hPrimaryAllocation=r->allocation;
 EnterCriticalSection(&d->lock);
 HRESULT hr=d->callbacks.pfnSetDisplayModeCb(d->runtime,&mode);
 LeaveCriticalSection(&d->lock);
 return hr;
}
HRESULT APIENTRY _GetGammaCaps(DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS *){return DXGI_ERROR_UNSUPPORTED;}
HRESULT APIENTRY _RotateResourceIdentities(DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES *p) {
 Device *d=dev(p->hDevice);if(p->Resources<2)return S_OK;if(!flush(d))return d->failure;
 EnterCriticalSection(&d->lock);
 for(UINT i=0;i<p->Resources;i++)if(!res(p->pResources[i])){LeaveCriticalSection(&d->lock);return E_INVALIDARG;}
 for(UINT i=1;i<p->Resources;i++) {
   Resource *dst=res(p->pResources[i-1]),*src=res(p->pResources[i]);
   std::swap(dst->storage,src->storage);
   std::swap(dst->allocation,src->allocation);
   std::swap(dst->kmresource,src->kmresource);
   std::swap(dst->resident,src->resident);
   std::swap(dst->pitch,src->pitch);
   std::swap(dst->vidpn_source,src->vidpn_source);
   std::swap(dst->scanout_format,src->scanout_format);
   std::swap(dst->scanout_rotation,src->scanout_rotation);
 }
 for(UINT i=0;i<p->Resources;i++) {
   Resource *r=res(p->pResources[i]);r->generation++;resource_changed(d,r);
 }
 LeaveCriticalSection(&d->lock);
 return S_OK;
}
HRESULT blit(Device *d,View *target,const std::array<View *,2> &inputs,Shader *pixel,const float *values,UINT size,const RECT &rect) {
 if(!d->blit_vertex.id && !shader_create(d,&d->blit_vertex,rotation_vs_code,&rotation_vs_io,0))return d->failure;
 if(!begin(d))return d->failure;
 UINT alignment=(UINT)std::max(d->properties.limits.minUniformBufferOffsetAlignment,d->properties.limits.nonCoherentAtomSize);
 UINT offset=(d->constants_offset+alignment-1)/alignment*alignment;
 if(!d->blit_constants.storage.buffer || offset+128>d->blit_constants.width) {
   if(d->blit_constants.storage.buffer){d->transient_bytes+=d->blit_constants.storage.size;d->temporary.push_back(std::move(d->blit_constants.storage));}d->blit_constants={};
   d->blit_constants.dimension=D3D10DDIRESOURCE_BUFFER;d->blit_constants.width=65536;
   if(!buffer_create(d,d->blit_constants.storage,65536,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT))return d->failure;offset=0;resource_changed(d,&d->blit_constants);
 }
 d->constants_offset=offset+128;
 memcpy((char *)d->blit_constants.storage.map+offset,values,size);if(!sync_memory(d,d->blit_constants.storage,false,offset,size))return d->failure;
 Raster raster{};raster.id=UINT64_MAX;raster.desc.FillMode=D3D10_DDI_FILL_SOLID;raster.desc.CullMode=D3D10_DDI_CULL_NONE;raster.desc.DepthClipEnable=TRUE;
 auto shaders=d->shaders;
 Resource *cb[2]={d->cb[0][0],d->cb[1][0]};UINT cb_first[2]={d->cb_first[0][0],d->cb_first[1][0]},cb_count[2]={d->cb_count[0][0],d->cb_count[1][0]};
 Sampler *sampler=d->samplers[1][0];View *textures[2]={d->textures[1][0],d->textures[1][1]},*old_target=d->targets[0];
 Layout *layout=d->layout;Blend *blend=d->blend;Depth *depth=d->depth;Raster *old_raster=d->raster;View *depth_view=d->depth_view;
 UINT target_count=d->target_count,sample_mask=d->sample_mask,vertex_mask=d->vertex_mask,vp_count=d->viewport_count;auto topology=d->topology;auto viewport=d->viewports[0];
 end_pass(d);d->shaders={&d->blit_vertex,pixel,nullptr,nullptr,nullptr,d->shaders[Compute]};d->cb[0][0]=d->cb[1][0]=&d->blit_constants;d->cb_first[0][0]=d->cb_first[1][0]=offset;d->cb_count[0][0]=d->cb_count[1][0]=128;d->pipeline_dirty=true;d->descriptor_dirty.fill(true);
 d->samplers[1][0]=nullptr;d->textures[1][0]=inputs[0];d->textures[1][1]=inputs[1];d->vertex_mask=0;
 d->targets[0]=target;d->target_count=1;d->depth_view=nullptr;d->targets_dirty=true;d->layout=nullptr;d->blend=nullptr;d->depth=nullptr;d->raster=&raster;d->sample_mask=~0u;
 d->topology=D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST;d->viewport_count=1;d->viewports[0]={(FLOAT)rect.left,(FLOAT)rect.top,(FLOAT)(rect.right-rect.left),(FLOAT)(rect.bottom-rect.top),0,1};
 bool okay=draw(d,3,0,0,1,0,false);end_pass(d);
 d->shaders=shaders;for(UINT i=0;i<2;i++){d->cb[i][0]=cb[i];d->cb_first[i][0]=cb_first[i];d->cb_count[i][0]=cb_count[i];}
 d->samplers[1][0]=sampler;d->textures[1][0]=textures[0];d->textures[1][1]=textures[1];d->vertex_mask=vertex_mask;d->targets[0]=old_target;d->targets_dirty=true;
 d->layout=layout;d->blend=blend;d->depth=depth;d->raster=old_raster;d->depth_view=depth_view;d->target_count=target_count;d->sample_mask=sample_mask;d->topology=topology;d->viewport_count=vp_count;d->viewports[0]=viewport;d->pipeline_dirty=true;d->descriptor_dirty.fill(true);
 return okay?S_OK:FAILED(d->failure)?d->failure:E_FAIL;
}
static HRESULT rotated_blt(Device *d,DXGI_DDI_ARG_BLT *p) {
 Resource *src=res(p->hSrcResource),*dst=res(p->hDstResource);
 if(!src || !dst || src==dst || p->SrcSubresource>=src->levels*src->layers || p->DstSubresource>=dst->levels*dst->layers ||
    p->DstRight<=p->DstLeft || p->DstBottom<=p->DstTop)return E_INVALIDARG;
 if(!d->rotation_pixel.id && !shader_create(d,&d->rotation_pixel,rotation_ps_code,&rotation_ps_io,1))return d->failure;
 View *source=blit_view(d,src,p->SrcSubresource,true),*target=blit_view(d,dst,p->DstSubresource,false);
 if(!source || !target)return d->failure;
 return blit(d,target,{source,nullptr},&d->rotation_pixel,blit_matrices[(UINT)p->Rotate-1],32,{(LONG)p->DstLeft,(LONG)p->DstTop,(LONG)p->DstRight,(LONG)p->DstBottom});
}
HRESULT APIENTRY _Blt(DXGI_DDI_ARG_BLT *p) {
 Device *d=dev(p->hDevice);Resource *src=res(p->hSrcResource),*dst=res(p->hDstResource);
 if(!src || !dst)return E_INVALIDARG;
 if(!restore_image(d,src) || !restore_image(d,dst))return d->failure;
 if(src->samples!=VK_SAMPLE_COUNT_1_BIT || dst->samples!=VK_SAMPLE_COUNT_1_BIT)return DXGI_ERROR_UNSUPPORTED;
 if(p->Rotate>=DXGI_DDI_MODE_ROTATION_ROTATE90 && p->Rotate<=DXGI_DDI_MODE_ROTATION_ROTATE270)return rotated_blt(d,p);
 if(p->Rotate!=DXGI_DDI_MODE_ROTATION_IDENTITY && p->Rotate!=DXGI_DDI_MODE_ROTATION_UNSPECIFIED)return DXGI_ERROR_UNSUPPORTED;
 UINT sl=p->SrcSubresource%src->levels,dl=p->DstSubresource%dst->levels;
 if(src->format==dst->format && (src==dst || (src->storage.external && src->storage.address==dst->storage.address)) && p->SrcSubresource==p->DstSubresource && !p->DstLeft && !p->DstTop && p->DstRight==std::max(1u,src->width>>sl) && p->DstBottom==std::max(1u,src->height>>sl))return S_OK;
 if(src->format==dst->format && p->DstRight-p->DstLeft==std::max(1u,src->width>>sl) && p->DstBottom-p->DstTop==std::max(1u,src->height>>sl)) {
   copy_region(d,dst,p->DstSubresource,p->DstLeft,p->DstTop,0,src,p->SrcSubresource,nullptr);return d->failure;
 }
 access(d,src->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,sl,1,p->SrcSubresource/src->levels,1);access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,dl,1,p->DstSubresource/dst->levels,1);
 VkImageBlit b{};b.srcSubresource={aspects(src->format),sl,p->SrcSubresource/src->levels,1};b.dstSubresource={aspects(dst->format),dl,p->DstSubresource/dst->levels,1};b.srcOffsets[1]={(INT)std::max(1u,src->width>>sl),(INT)std::max(1u,src->height>>sl),1};b.dstOffsets[0]={(INT)p->DstLeft,(INT)p->DstTop,0};b.dstOffsets[1]={(INT)p->DstRight,(INT)p->DstBottom,1};
 d->vk.CmdBlitImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_NEAREST);return S_OK;
}
static HRESULT APIENTRY _Blt1(DXGI_DDI_ARG_BLT1 *p) {
 Device *d=dev(p->hDevice);Resource *src=res(p->hSrcResource),*dst=res(p->hDstResource);
 if(!src || !dst)return E_INVALIDARG;
 if(!restore_image(d,src) || !restore_image(d,dst))return d->failure;
 UINT sl=p->SrcSubresource%src->levels,sw=std::max(1u,src->width>>sl),sh=std::max(1u,src->height>>sl);
 if(!p->SrcLeft && !p->SrcTop && p->SrcRight==sw && p->SrcBottom==sh) {
   DXGI_DDI_ARG_BLT b{p->hDevice,p->hDstResource,p->DstSubresource,p->DstLeft,p->DstTop,p->DstRight,p->DstBottom,p->hSrcResource,p->SrcSubresource,p->Flags,p->Rotate};
   return _Blt(&b);
 }
 if(src->samples!=VK_SAMPLE_COUNT_1_BIT || dst->samples!=VK_SAMPLE_COUNT_1_BIT)return DXGI_ERROR_UNSUPPORTED;
 if(p->Rotate!=DXGI_DDI_MODE_ROTATION_IDENTITY && p->Rotate!=DXGI_DDI_MODE_ROTATION_UNSPECIFIED)return DXGI_ERROR_UNSUPPORTED;
 UINT dl=p->DstSubresource%dst->levels;
 access(d,src->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,sl,1,p->SrcSubresource/src->levels,1);
 access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,dl,1,p->DstSubresource/dst->levels,1);
 VkImageBlit b{};b.srcSubresource={aspects(src->format),sl,p->SrcSubresource/src->levels,1};b.dstSubresource={aspects(dst->format),dl,p->DstSubresource/dst->levels,1};
 b.srcOffsets[0]={(INT)p->SrcLeft,(INT)p->SrcTop,0};b.srcOffsets[1]={(INT)p->SrcRight,(INT)p->SrcBottom,1};
 b.dstOffsets[0]={(INT)p->DstLeft,(INT)p->DstTop,0};b.dstOffsets[1]={(INT)p->DstRight,(INT)p->DstBottom,1};
 d->vk.CmdBlitImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_NEAREST);
 return S_OK;
}
static HRESULT APIENTRY _PresentModern(DXGI1_6_1_DDI_ARG_PRESENT *p) {
 if(!p->SurfacesToPresent || !p->phSurfacesToPresent ||
    (p->SurfacesToPresent>1 && p->hDstResource))return E_INVALIDARG;
 const auto &surface=p->phSurfacesToPresent[p->SurfacesToPresent-1];
 DXGI_DDI_ARG_PRESENT present{p->hDevice,surface.hSurface,surface.SubResourceIndex,
   p->hDstResource,p->DstSubResourceIndex,p->pDXGIContext,p->Flags,p->FlipInterval};
 p->BackBufferMultiplicity=1;
 return _Present(&present);
}
static HRESULT APIENTRY _PresentOverlayModern(DXGI1_6_1_DDI_ARG_PRESENTMULTIPLANEOVERLAY *p) {
 Device *d=dev(p->hDevice);
 if(p->VidPnSourceId || p->PresentPlaneCount>d->planes || (p->PresentPlaneCount && !p->pPresentPlanes))return E_INVALIDARG;
 const auto callback=d->present->pfnPresentMultiplaneOverlay1Cb;
 if(!callback)return DXGI_ERROR_UNSUPPORTED;
 DXGIDDI_MULTIPLANE_OVERLAY_PLANE_INFO info[2]{};
 DXGIDDI_MULTIPLANE_OVERLAY_PLANE_INFO *planeInfo[2]{};
 D3DKMT_HANDLE allocations[2]{};
 HANDLE context=d->context;
 UINT seen=0;
 for(UINT i=0;i<p->PresentPlaneCount;i++){
   const auto &plane=p->pPresentPlanes[i];
   if(plane.LayerIndex>=d->planes || (seen&(1u<<plane.LayerIndex)))return E_INVALIDARG;
   seen|=1u<<plane.LayerIndex;planeInfo[i]=&info[i];
   if(!plane.Enabled)continue;
   Resource *r=res(plane.hResource);
   if(!r || !r->allocation || plane.SubResourceIndex)return E_INVALIDARG;
   if(!make_resident(d,r))return FAILED(d->failure)?d->failure:E_FAIL;
   allocations[i]=r->allocation;
   info[i].ContextCount=1;info[i].pContextList=&context;info[i].pAllocationList=&allocations[i];
 }
 if(p->PresentPlaneCount && (!flush(d) || !wddm_sync(d)))return FAILED(d->failure)?d->failure:E_FAIL;
 DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY1 present{p->pDXGIContext,p->PresentPlaneCount,
   p->PresentPlaneCount?planeInfo:nullptr};
 EnterCriticalSection(&d->lock);
 HRESULT hr=callback(d->runtime,&present);
 LeaveCriticalSection(&d->lock);
 return hr;
}
static void modern_dxgi_functions(DXGI1_6_1_DDI_BASE_FUNCTIONS *f) {
#define DDI(slot,name)
#define DXGI(slot,name) f->slot=name;
#include "callbacks.inc"
#undef DXGI
#undef DDI
 f->pfnResolveSharedResource=_ResolveSharedResource;
 f->pfnBlt1=_Blt1;
 f->pfnOfferResources1=[](DXGI_DDI_ARG_OFFERRESOURCES1 *p){
   Device *d=dev(p->hDevice);
   auto cb=d->callbacks.pfnOfferAllocations2Cb;
   if(!cb)return DXGI_ERROR_UNSUPPORTED;
   return allocations(p->Resources,p->pResources,(BOOL *)nullptr,[&](UINT count,D3DKMT_HANDLE *list){
     D3DDDICB_OFFERALLOCATIONS2 args{nullptr,list,count,p->Priority,p->Flags};
     return cb(d->runtime,&args);
   });
 };
 f->pfnReclaimResources=_ReclaimResources;
 f->pfnReclaimResources1=[](DXGI_DDI_ARG_RECLAIMRESOURCES1 *p){
   Device *d=dev(p->hDevice);
   auto cb=d->callbacks.pfnReclaimAllocations3Cb;
   if(!cb)return DXGI_ERROR_UNSUPPORTED;
   HRESULT hr=paging_queue(d);
   if(FAILED(hr))return hr;
   return allocations(p->Resources,p->pResources,p->pResults,[&](UINT count,D3DKMT_HANDLE *list){
     D3DDDICB_RECLAIMALLOCATIONS3 args{d->paging_queue,count,nullptr,list,p->pResults};
     HRESULT result=cb(d->runtime,&args);
     return paging_result(d,result,args.PagingFenceValue);
   });
 };
 f->pfnGetMultiplaneOverlayCaps=GetMpoCaps;
 f->pfnGetMultiplaneOverlayGroupCaps=GetMpoGroupCaps;
 f->pfnPresentMultiplaneOverlay=_PresentOverlay;
 f->pfnPresent1=_PresentModern;
 f->pfnPresentMultiplaneOverlay1=_PresentOverlayModern;
 f->pfnCheckPresentDurationSupport=CheckPresentDur;
 f->pfnTrimResidencySet=[](DXGI_DDI_ARG_TRIMRESIDENCYSET *p){
   Device *d=dev(p->hDevice);
   if(!flush(d,true))return d->failure;
   trim_cache(d);
   return S_OK;
 };
 f->pfnCheckMultiplaneOverlayColorSpaceSupport=CheckMpoColor;
}
