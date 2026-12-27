#include "umd.h"
#include <DirectXPackedVector.h>
#include <cmath>

SIZE_T APIENTRY CalcPrivateResourceSize(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATERESOURCE *){return sizeof(Resource);}
void APIENTRY CreateResource(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATERESOURCE *p,D3D10DDI_HRESOURCE r,D3D10DDI_HRTRESOURCE rt) {
 D3D10DDIARG_CREATERESOURCE desc{};
 desc.pMipInfoList=p->pMipInfoList;desc.pInitialDataUP=p->pInitialDataUP;desc.ResourceDimension=p->ResourceDimension;
 desc.Usage=p->Usage;desc.BindFlags=p->BindFlags;desc.MapFlags=p->MapFlags;desc.MiscFlags=p->MiscFlags;
 desc.Format=p->Format;desc.SampleDesc=p->SampleDesc;desc.MipLevels=p->MipLevels;desc.ArraySize=p->ArraySize;desc.pPrimaryDesc=p->pPrimaryDesc;
 create_resource(h,&desc,r,rt,p->MiscFlags&D3D11_DDI_RESOURCE_MISC_BUFFER_STRUCTURED?p->ByteStride:0);
}
SIZE_T APIENTRY CalcPrivateShaderResourceViewSize(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATESHADERRESOURCEVIEW *){return sizeof(View);}
void APIENTRY CreateShaderResourceView(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATESHADERRESOURCEVIEW *p,D3D10DDI_HSHADERRESOURCEVIEW v,D3D10DDI_HRTSHADERRESOURCEVIEW rt) {
 if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURECUBE) {
   auto *view=new(v.pDrvPrivate) View{};view->resource=res(p->hDrvResource);view->format=p->Format;
   UINT cubes=std::max(1u,p->TexCube.NumCubes);
   view->cube=true;view->cube_array=cubes>1 || p->TexCube.First2DArrayFace>0;
   view->level=p->TexCube.MostDetailedMip;view->levels=p->TexCube.MipLevels;
   view->layer=p->TexCube.First2DArrayFace;view->layers=cubes*6;
   if(view->levels==~0u)view->levels=view->resource->levels-view->level;
   view_create(dev(h),view,true);return;
 }
 D3D10DDIARG_CREATESHADERRESOURCEVIEW desc{};desc.hDrvResource=p->hDrvResource;desc.Format=p->Format;desc.ResourceDimension=p->ResourceDimension;
 memcpy(&desc.Buffer,&p->Buffer,sizeof(desc.Buffer)>sizeof(desc.Tex2D)?sizeof(desc.Buffer):sizeof(desc.Tex2D));
 if(p->ResourceDimension==D3D11DDIRESOURCE_BUFFEREX) {
   desc.ResourceDimension=D3D10DDIRESOURCE_BUFFER;
   desc.Buffer.FirstElement=p->BufferEx.FirstElement;desc.Buffer.NumElements=p->BufferEx.NumElements;
   if(p->BufferEx.Flags&D3D11_DDI_BUFFEREX_SRV_FLAG_RAW)desc.Format=DXGI_FORMAT_R32_UINT;
 }
 CreateShaderResourceView(h,&desc,v,rt);
}
SIZE_T APIENTRY CalcPrivateDepthStencilViewSize(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATEDEPTHSTENCILVIEW *){return sizeof(View);}
void APIENTRY CreateDepthStencilView(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATEDEPTHSTENCILVIEW *p,D3D10DDI_HDEPTHSTENCILVIEW v,D3D10DDI_HRTDEPTHSTENCILVIEW rt) {
 D3D10DDIARG_CREATEDEPTHSTENCILVIEW desc{};desc.hDrvResource=p->hDrvResource;desc.Format=p->Format;desc.ResourceDimension=p->ResourceDimension;desc.Tex2D=p->Tex2D;
 CreateDepthStencilView(h,&desc,v,rt);
 object<View>(v)->flags=p->Flags;
}
void APIENTRY ResourceCopyRegion(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE dst,UINT ds,UINT x,UINT y,UINT z,D3D10DDI_HRESOURCE src,UINT ss,const D3D10_DDI_BOX *box,UINT){ResourceCopyRegion(h,dst,ds,x,y,z,src,ss,box);}
void APIENTRY ResourceUpdateSubResourceUP(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE r,UINT sub,const D3D10_DDI_BOX *box,const void *data,UINT pitch,UINT slice,UINT){ResourceUpdateSubResourceUP(h,r,sub,box,data,pitch,slice);}
static void set_uavs(Device *,std::array<UnorderedView *,UavSlots> &,UINT,UINT,const D3D11DDI_HUNORDEREDACCESSVIEW *,const UINT *);
void APIENTRY SetRenderTargets(D3D10DDI_HDEVICE h,const D3D10DDI_HRENDERTARGETVIEW *v,UINT count,UINT clear,D3D10DDI_HDEPTHSTENCILVIEW depth,const D3D11DDI_HUNORDEREDACCESSVIEW *views,const UINT *initial,UINT start,UINT uavs,UINT range_start,UINT range_size) {
 Device *d=dev(h);
 if(uavs && (!d->fragment_uavs || start>UavSlots || uavs>UavSlots-start)) {
   error(d,DXGI_ERROR_UNSUPPORTED);
   return;
 }
 SetRenderTargets(h,v,count,clear,depth);
 if(range_start<UavSlots)
   std::fill_n(d->pixel_uavs.begin()+range_start,std::min(range_size,UavSlots-range_start),nullptr);
 if(uavs)set_uavs(d,d->pixel_uavs,start,uavs,views,initial);
}
#define CONSTANTS(stage,index) \
void APIENTRY stage##SetConstantBuffers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HRESOURCE *r,const UINT *first,const UINT *sizes) { \
 set_constant_buffers(dev(h),index,start,count,r,first,sizes); \
}
CONSTANTS(Vs,0)
CONSTANTS(Ps,1)
CONSTANTS(Gs,2)
CONSTANTS(Hs,Hull)
CONSTANTS(Ds,Domain)
CONSTANTS(Cs,Compute)
#undef CONSTANTS
SIZE_T APIENTRY CalcPrivateBlendStateSize(D3D10DDI_HDEVICE,const D3D11_1_DDI_BLEND_DESC *){return sizeof(Blend);}
void APIENTRY CreateBlendState(D3D10DDI_HDEVICE h,const D3D11_1_DDI_BLEND_DESC *p,D3D10DDI_HBLENDSTATE s,D3D10DDI_HRTBLENDSTATE) {
 create_blend_state(dev(h),p,s);
}
SIZE_T APIENTRY CalcPrivateRasterizerStateSize(D3D10DDI_HDEVICE,const D3D11_1_DDI_RASTERIZER_DESC *){return sizeof(Raster);}
void APIENTRY CreateRasterizerState(D3D10DDI_HDEVICE h,const D3D11_1_DDI_RASTERIZER_DESC *p,D3D10DDI_HRASTERIZERSTATE s,D3D10DDI_HRTRASTERIZERSTATE rt) {
 D3D10_DDI_RASTERIZER_DESC desc{};desc.FillMode=p->FillMode;desc.CullMode=p->CullMode;desc.FrontCounterClockwise=p->FrontCounterClockwise;
 desc.DepthBias=p->DepthBias;desc.DepthBiasClamp=p->DepthBiasClamp;desc.SlopeScaledDepthBias=p->SlopeScaledDepthBias;desc.DepthClipEnable=p->DepthClipEnable;
 desc.ScissorEnable=p->ScissorEnable;desc.MultisampleEnable=p->MultisampleEnable;desc.AntialiasedLineEnable=p->AntialiasedLineEnable;CreateRasterizerState(h,&desc,s,rt);
}
SIZE_T APIENTRY CalcPrivateShaderSize(D3D10DDI_HDEVICE,const UINT *,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateVertexShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *p){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,p,0);}
void APIENTRY CreatePixelShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *p){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,p,1);}
void APIENTRY CreateGeometryShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *p){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,p,2);}
SIZE_T APIENTRY CalcPrivateTessellationShaderSize(D3D10DDI_HDEVICE,const UINT *,const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateHullShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *p){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,p,Hull);}
void APIENTRY CreateDomainShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *p){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,p,Domain);}
void APIENTRY DrawIndexedInstancedIndirect(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE arguments,UINT offset){draw(dev(h),0,0,0,0,0,true,res(arguments),offset);}
void APIENTRY DrawInstancedIndirect(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE arguments,UINT offset){draw(dev(h),0,0,0,0,0,false,res(arguments),offset);}
void APIENTRY CreateComputeShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER) {
 auto *shader=new(s.pDrvPrivate) Shader{};
 shader_create(dev(h),shader,code,static_cast<const D3D11_1DDIARG_STAGE_IO_SIGNATURES *>(nullptr),Compute);
}
void APIENTRY Dispatch(D3D10DDI_HDEVICE h,UINT x,UINT y,UINT z){dispatch(dev(h),x,y,z);}
void APIENTRY DispatchIndirect(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE arguments,UINT offset){dispatch(dev(h),0,0,0,res(arguments),offset);}
SIZE_T APIENTRY CalcPrivateUnorderedAccessViewSize(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *){return sizeof(UnorderedView);}
void APIENTRY CreateUnorderedAccessView(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *p,D3D11DDI_HUNORDEREDACCESSVIEW handle,D3D11DDI_HRTUNORDEREDACCESSVIEW) {
 Device *d=dev(h);auto *u=new(handle.pDrvPrivate) UnorderedView{};
 View &v=u->view;v.resource=res(p->hDrvResource);v.format=p->Format;v.unordered=true;
 if(p->ResourceDimension==D3D10DDIRESOURCE_BUFFER) {
   v.first=p->Buffer.FirstElement;v.count=p->Buffer.NumElements;
   if(p->Buffer.Flags&D3D11_DDI_BUFFER_UAV_FLAG_RAW)v.format=DXGI_FORMAT_R32_UINT;
 } else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE3D) {
   v.level=p->Tex3D.MipSlice;
   if(p->Tex3D.FirstW || (p->Tex3D.WSize!=~0u && p->Tex3D.WSize!=std::max(1u,v.resource->depth>>v.level))) {
     error(d,DXGI_ERROR_UNSUPPORTED);return;
   }
 } else {
   v.level=p->Tex2D.MipSlice;v.layer=p->Tex2D.FirstArraySlice;v.layers=p->Tex2D.ArraySize;
 }
 if(!view_create(d,&v))return;
 if(p->ResourceDimension==D3D10DDIRESOURCE_BUFFER && (p->Buffer.Flags&(D3D11_DDI_BUFFER_UAV_FLAG_APPEND|D3D11_DDI_BUFFER_UAV_FLAG_COUNTER))) {
   if(!buffer_create(d,u->counter,sizeof(UINT),VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT))return;
   VkBufferViewCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
   ci.buffer=u->counter.buffer;ci.format=VK_FORMAT_R32_UINT;ci.range=sizeof(UINT);
   if(!check(d,d->vk.CreateBufferView(d->device,&ci,nullptr,&u->counter_view)) || !begin(d))return;
   access(d,u->counter,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
   d->vk.CmdFillBuffer(d->cmd,u->counter.buffer,0,sizeof(UINT),0);
 }
}
void APIENTRY DestroyUnorderedAccessView(D3D10DDI_HDEVICE h,D3D11DDI_HUNORDEREDACCESSVIEW handle) {
 Device *d=dev(h);auto *u=object<UnorderedView>(handle);
 for(auto &bound:d->compute_uavs)if(bound==u)bound=nullptr;
 for(auto &bound:d->pixel_uavs)if(bound==u)bound=nullptr;
 view_destroy(d,&u->view);
 if(u->counter.buffer) {
   if((d->recording || any_submitted(d)) && begin(d)) {
     if(u->counter_view)d->retired_views.push_back({VK_NULL_HANDLE,u->counter_view});
     d->temporary.push_back(std::move(u->counter));
   } else {
     if(u->counter_view)d->vk.DestroyBufferView(d->device,u->counter_view,nullptr);
     storage_destroy(d,u->counter);
   }
 }
 u->~UnorderedView();
}
static void set_uavs(Device *d,std::array<UnorderedView *,UavSlots> &slots,UINT start,UINT count,const D3D11DDI_HUNORDEREDACCESSVIEW *handles,const UINT *initial) {
 if(start>UavSlots || count>UavSlots-start){error(d,E_INVALIDARG);return;}
 for(UINT i=0;i<count;i++) {
   auto *u=object<UnorderedView>(handles[i]);
   slots[start+i]=u;
   if(!u || !u->counter_view || !initial || initial[i]==~0u)continue;
   if(!begin(d))return;
   access(d,u->counter,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
   d->vk.CmdFillBuffer(d->cmd,u->counter.buffer,0,sizeof(UINT),initial[i]);
 }
}
void APIENTRY CsSetUnorderedAccessViews(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D11DDI_HUNORDEREDACCESSVIEW *handles,const UINT *initial) {
 Device *d=dev(h);set_uavs(d,d->compute_uavs,start,count,handles,initial);
}
void APIENTRY CopyStructureCount(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE destination,UINT offset,D3D11DDI_HUNORDEREDACCESSVIEW view) {
 Device *d=dev(h);Resource *dst=res(destination);auto *u=object<UnorderedView>(view);
 if(!u->counter_view || !dst->storage.buffer || (offset&3) || offset>dst->width || sizeof(UINT)>dst->width-offset) {
   error(d,E_INVALIDARG);return;
 }
 if(!begin(d))return;
 access(d,u->counter,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
 access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 VkBufferCopy copy{0,offset,sizeof(UINT)};
 d->vk.CmdCopyBuffer(d->cmd,u->counter.buffer,dst->storage.buffer,1,&copy);
}
static std::array<UINT,4> clear_channel_widths(DXGI_FORMAT f) {
 if(f>=DXGI_FORMAT_R32G32B32A32_FLOAT && f<=DXGI_FORMAT_R32G32B32A32_SINT)return {32,32,32,32};
 if(f>=DXGI_FORMAT_R32G32B32_FLOAT && f<=DXGI_FORMAT_R32G32B32_SINT)return {32,32,32,0};
 if(f>=DXGI_FORMAT_R16G16B16A16_FLOAT && f<=DXGI_FORMAT_R16G16B16A16_SINT)return {16,16,16,16};
 if(f>=DXGI_FORMAT_R32G32_FLOAT && f<=DXGI_FORMAT_R32G32_SINT)return {32,32,0,0};
 if(f>=DXGI_FORMAT_R16G16_FLOAT && f<=DXGI_FORMAT_R16G16_SINT)return {16,16,0,0};
 if(f>=DXGI_FORMAT_R32_FLOAT && f<=DXGI_FORMAT_R32_SINT)return {32,0,0,0};
 if(f>=DXGI_FORMAT_R16_FLOAT && f<=DXGI_FORMAT_R16_SINT && f!=DXGI_FORMAT_D16_UNORM)return {16,0,0,0};
 if(f>=DXGI_FORMAT_R8G8B8A8_UNORM && f<=DXGI_FORMAT_R8G8B8A8_SINT)return {8,8,8,8};
 if(f>=DXGI_FORMAT_R8G8_UNORM && f<=DXGI_FORMAT_R8G8_SINT)return {8,8,0,0};
 if(f>=DXGI_FORMAT_R8_UNORM && f<=DXGI_FORMAT_R8_SINT)return {8,0,0,0};
 switch(f) {
 case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_UINT:return {10,10,10,2};
 case DXGI_FORMAT_R11G11B10_FLOAT:return {11,11,10,0};
 case DXGI_FORMAT_B8G8R8A8_UNORM:return {8,8,8,8};
 default:return {};
 }
}
static UINT norm_clear(float value,UINT bits,bool snorm) {
 if(std::isnan(value))return 0;
 const UINT scale=(1u<<(bits-snorm))-1;
 return static_cast<UINT>(static_cast<INT>(std::round(std::clamp(value,snorm?-1.0f:0.0f,1.0f)*scale)));
}
static UINT pack_uav_clear(DXGI_FORMAT format,const VkClearColorValue &color,bool integer,std::array<UINT,4> &packed) {
 const auto widths=clear_channel_widths(format);
 if(!widths[0])return 0;
 using namespace DirectX;
 using namespace DirectX::PackedVector;
 if(!integer && format==DXGI_FORMAT_R11G11B10_FLOAT) {
   XMFLOAT3PK bits;
   XMStoreFloat3PK(&bits,XMVectorSet(color.float32[0],color.float32[1],color.float32[2],0));
   packed[0]=bits.v;return 4;
 }
 const bool fp16=format==DXGI_FORMAT_R16_FLOAT || format==DXGI_FORMAT_R16G16_FLOAT || format==DXGI_FORMAT_R16G16B16A16_FLOAT;
 const bool snorm=format==DXGI_FORMAT_R8_SNORM || format==DXGI_FORMAT_R8G8_SNORM || format==DXGI_FORMAT_R8G8B8A8_SNORM ||
   format==DXGI_FORMAT_R16_SNORM || format==DXGI_FORMAT_R16G16_SNORM || format==DXGI_FORMAT_R16G16B16A16_SNORM;
 UINT offset=0;
 for(UINT channel=0;channel<widths.size() && widths[channel];channel++) {
   const UINT bits=widths[channel];
   const UINT component=format==DXGI_FORMAT_B8G8R8A8_UNORM && (channel==0 || channel==2)?2-channel:channel;
   UINT value=color.uint32[component];
   if(!integer && bits!=32)
     value=fp16?XMConvertFloatToHalf(color.float32[component]):norm_clear(color.float32[component],bits,snorm);
   packed[offset/32]|=(bits==32?value:value&((1u<<bits)-1))<<(offset%32);
   offset+=bits;
 }
 return offset/8;
}
static Storage *upload_clear_pattern(Device *d,const void *element,UINT stride,UINT count,VkDeviceSize &offset) {
 const VkDeviceSize size=(VkDeviceSize)stride*count;
 Storage *upload=upload_space(d,size+stride-1,offset);if(!upload)return nullptr;
 offset+=(stride-offset%stride)%stride;
 auto *dst=static_cast<char *>(upload->map)+offset;
 memcpy(dst,element,stride);
 for(VkDeviceSize filled=stride;filled<size;) {
   const auto copy=std::min(filled,size-filled);
   memcpy(dst+filled,dst,copy);filled+=copy;
 }
 if(!sync_memory(d,*upload,false,offset,size))return nullptr;
 access(d,*upload,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
 return upload;
}
static void clear_uav(Device *d,UnorderedView *u,const VkClearColorValue &value,bool integer) {
 if(!predicate_allows(d) || !begin(d))return;
 const View &v=u->view;Resource *r=v.resource;
 const bool buffer=!!r->storage.buffer;
 if(!buffer && !integer && format(v.format)==r->vkformat) {
   access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,v.level,1,v.layer,v.layers);
   VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,v.level,1,v.layer,v.layers};
   d->vk.CmdClearColorImage(d->cmd,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,&value,1,&range);
   return;
 }
 std::array<UINT,4> packed{};
 const bool structured=buffer && r->stride && v.format==DXGI_FORMAT_UNKNOWN;
 const UINT stride=structured?r->stride:pack_uav_clear(v.format,value,integer,packed);
 if(!stride){error(d,DXGI_ERROR_UNSUPPORTED);return;}
 if(buffer) {
   const VkDeviceSize offset=(VkDeviceSize)v.first*stride;
   const VkDeviceSize size=(VkDeviceSize)v.count*stride;
   if(!size)return;
   if(stride==sizeof(UINT) || structured) {
     access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
     d->vk.CmdFillBuffer(d->cmd,r->storage.buffer,offset,size,structured?value.uint32[0]:packed[0]);
     return;
   }
   const UINT chunk=std::min(v.count,65536u/stride);
   VkDeviceSize source;Storage *upload=upload_clear_pattern(d,packed.data(),stride,chunk,source);
   if(!upload)return;
   access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
   for(UINT i=0;i<v.count;) {
     const UINT count=std::min(chunk,v.count-i);
     VkBufferCopy copy{source,offset+(VkDeviceSize)i*stride,(VkDeviceSize)count*stride};
     d->vk.CmdCopyBuffer(d->cmd,upload->buffer,r->storage.buffer,1,&copy);i+=count;
   }
   return;
 }
 const UINT width=std::max(1u,r->width>>v.level),height=std::max(1u,r->height>>v.level);
 const UINT depth=std::max(1u,r->depth>>v.level);
 const UINT rows=std::min(height,std::max(1u,262144u/(width*stride)));
 VkDeviceSize source;Storage *upload=upload_clear_pattern(d,packed.data(),stride,width*rows,source);
 if(!upload)return;
 access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,v.level,1,v.layer,v.layers);
 for(UINT layer=v.layer;layer<v.layer+v.layers;layer++)for(UINT z=0;z<depth;z++)for(UINT y=0;y<height;y+=rows) {
   VkBufferImageCopy region{};
   region.bufferOffset=source;
   region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,v.level,layer,1};
   region.imageOffset={0,(INT)y,(INT)z};region.imageExtent={width,std::min(rows,height-y),1};
   d->vk.CmdCopyBufferToImage(d->cmd,upload->buffer,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&region);
 }
}
void APIENTRY ClearUnorderedAccessViewUint(D3D10DDI_HDEVICE h,D3D11DDI_HUNORDEREDACCESSVIEW view,const UINT value[4]) {
 VkClearColorValue color{};memcpy(color.uint32,value,sizeof(color.uint32));clear_uav(dev(h),object<UnorderedView>(view),color,true);
}
void APIENTRY ClearUnorderedAccessViewFloat(D3D10DDI_HDEVICE h,D3D11DDI_HUNORDEREDACCESSVIEW view,const FLOAT value[4]) {
 VkClearColorValue color{};memcpy(color.float32,value,sizeof(color.float32));clear_uav(dev(h),object<UnorderedView>(view),color,false);
}
SIZE_T APIENTRY CalcPrivateGeometryShaderWithStreamOutput(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateGeometryShaderWithStreamOutput(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *p,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *io) {
 Device *d=dev(h);auto *shader=new(s.pDrvPrivate) Shader{};
 StreamOutputDecl so{};so.rasterized_stream=p->RasterizedStream;
 for(UINT i=0;i<std::min(p->NumStrides,4u);i++)so.strides[i]=p->BufferStridesInBytes[i];
 so.entries.reserve(p->NumEntries);
 for(UINT i=0;i<p->NumEntries;i++)so.entries.push_back({p->pOutputStreamDecl[i].Stream,p->pOutputStreamDecl[i].OutputSlot,p->pOutputStreamDecl[i].RegisterIndex,p->pOutputStreamDecl[i].RegisterMask});
 if(!p->pShaderCode){shader_create_so_passthrough(d,shader,so);return;}
 shader_create(d,shader,p->pShaderCode,io,Geometry,so.active()?&so:nullptr);
}
static void APIENTRY Discard(D3D10DDI_HDEVICE h,D3D11DDI_HANDLETYPE type,void *handle,const D3D10_DDI_RECT *,UINT count) {
 if(count || !handle)return;Resource *r=nullptr;
 if(type==D3D10DDI_HT_RESOURCE)r=(Resource *)handle;
 else if(type==D3D10DDI_HT_RENDERTARGETVIEW || type==D3D10DDI_HT_DEPTHSTENCILVIEW || type==D3D10DDI_HT_SHADERRESOURCEVIEW)r=((View *)handle)->resource;
 if(r && r->levels==1 && r->layers==1 && r->storage.image){end_pass(dev(h));drop_pending_clear(dev(h),&r->storage);r->storage.discarded=r->storage.aspects;}
}
static void APIENTRY CheckDirectFlipSupport(D3D10DDI_HDEVICE,D3D10DDI_HRESOURCE app,D3D10DDI_HRESOURCE desktop,UINT flags,BOOL *supported) {
 Resource *a=res(app),*b=res(desktop);
 *supported=!flags && a && b && a->allocation && b->allocation && a->scanout_format &&
   a->vidpn_source==0 && a->vidpn_source==b->vidpn_source && a->scanout_format==b->scanout_format &&
   a->scanout_rotation==b->scanout_rotation && a->width==b->width && a->height==b->height && a->pitch==b->pitch;
}
static void APIENTRY SetResourceMinLOD(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr,FLOAT lod) {
 Device *d=dev(h);Resource *r=res(hr);
 if(!r || r->min_lod==lod)return;
 if(lod>0.0f && !d->min_lod){error(d,DXGI_ERROR_UNSUPPORTED);return;}
 r->min_lod=std::max(0.0f,lod);r->generation++;resource_changed(d,r);
}
#define SHADER(stage) \
void APIENTRY stage##SetShaderWithIfaces(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s,UINT count,const UINT *,const D3D11DDIARG_POINTERDATA *){if(count){error(dev(h),DXGI_ERROR_UNSUPPORTED);return;}stage##SetShader(h,s);}
SHADER(Vs)
SHADER(Ps)
SHADER(Gs)
SHADER(Hs)
SHADER(Ds)
SHADER(Cs)
#undef SHADER
static void APIENTRY ClearView(D3D10DDI_HDEVICE h,D3D11DDI_HANDLETYPE type,void *handle,const FLOAT color[4],const D3D10_DDI_RECT *rects,UINT count) {
 if(type==D3D11_1DDI_HT_VIDEODECODEROUTPUTVIEW){VideoDecode::Clear(dev(h),handle,color,rects,count);return;}
 if(type!=D3D10DDI_HT_RENDERTARGETVIEW){error(dev(h),DXGI_ERROR_UNSUPPORTED);return;}
 D3D10DDI_HRENDERTARGETVIEW hv{handle};if(!count){FLOAT value[4];memcpy(value,color,sizeof(value));ClearRenderTargetView(h,hv,value);return;}
 Device *d=dev(h);if(!predicate_allows(d))return;auto *v=(View *)handle;Resource *r=v->resource;
 UINT width=std::max(1u,r->width>>v->level),height=std::max(1u,r->height>>v->level);auto &areas=d->clear_rects;areas.clear();areas.reserve(count);
 for(UINT i=0;i<count;i++) {
   LONG left=std::max(0L,rects[i].left),top=std::max(0L,rects[i].top),right=std::min((LONG)width,rects[i].right),bottom=std::min((LONG)height,rects[i].bottom);
   if(right>left && bottom>top)areas.push_back({{{left,top},{(UINT)(right-left),(UINT)(bottom-top)}},0,v->layers});
 }
 if(areas.empty() || !view_create(d,v) || !begin(d))return;
 if(!v->image){error(d,DXGI_ERROR_UNSUPPORTED);return;}
 if(r->storage.clear_pending)flush_pending_clear(d,r->storage);
 if(FAILED(d->failure))return;
 std::array<VkImageView,1> views{v->image};std::array<VkFormat,9> formats{};formats[0]=format(v->format);
 VkRenderPass pass=render_pass(d,formats,1,r->samples);if(!pass)return;
 if(!std::equal(d->pass_views.begin(),d->pass_views.end(),views.begin(),views.end()) || d->pass_formats!=formats || d->pass_targets!=1)end_pass(d);
 access(d,r->storage,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true,v->level,1,v->layer,v->layers);
 if(!begin_pass(d,pass,views,formats,width,height,v->layers,1,r->samples))return;
 VkClearAttachment clear{};clear.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
 memcpy(clear.clearValue.color.float32,color,sizeof(clear.clearValue.color.float32));
 d->vk.CmdClearAttachments(d->cmd,1,&clear,(UINT)areas.size(),areas.data());
}
template<class T> static void set_d3d11_functions(T *f) {
#define DDI(slot,name)
#define DXGI(slot,name)
#define DDI11(slot,name) if constexpr(requires { static_cast<decltype(f->slot)>(name); })f->slot=name;
#include "callbacks.inc"
#undef DDI11
#undef DXGI
#undef DDI
 f->pfnResourceConvert=ResourceCopy;f->pfnResourceConvertRegion=ResourceCopyRegion;
 f->pfnVsSetShaderWithIfaces=VsSetShaderWithIfaces;f->pfnPsSetShaderWithIfaces=PsSetShaderWithIfaces;f->pfnGsSetShaderWithIfaces=GsSetShaderWithIfaces;
 f->pfnSetResourceMinLOD=SetResourceMinLOD;f->pfnDiscard=Discard;f->pfnAssignDebugBinary=nullptr;
 f->pfnDynamicConstantBufferMapNoOverwrite=ResourceMap;f->pfnCheckDirectFlipSupport=CheckDirectFlipSupport;f->pfnClearView=ClearView;
}
void d3d11_functions(D3D11_1DDI_DEVICEFUNCS *f){set_d3d11_functions(f);}
void d3d11_functions(D3DWDDM2_2DDI_DEVICEFUNCS *f){set_d3d11_functions(f);}
