#include "umd.h"

static uint64_t state_id(Device *d,std::string key){auto [entry,inserted]=d->state_keys.emplace(std::move(key),d->state_keys.size()+1);return entry->second;}
template<class T> static void append_state(std::string &key,const T &value){key.append((const char *)&value,sizeof(value));}

void set_constant_buffers(Device *d,UINT stage,UINT start,UINT count,const D3D10DDI_HRESOURCE *resources,const UINT *first,const UINT *sizes) {
 if(start>16 || count>16-start){error(d,E_INVALIDARG);return;}
 for(UINT i=0;i<count;i++) {
   UINT slot=start+i,offset=first?first[i]*16:0,size=sizes?sizes[i]*16:0;Resource *r=res(resources[i]);
   if(d->shaders[stage] && (d->shaders[stage]->data->cb_mask&(1u<<slot)))
     d->descriptor_dirty[stage]|=d->cb[stage][slot]!=r || d->cb_first[stage][slot]!=offset || d->cb_count[stage][slot]!=size;
   d->cb[stage][slot]=r;d->cb_first[stage][slot]=offset;d->cb_count[stage][slot]=size;
 }
}
#define STAGE(name,index) \
void APIENTRY name##SetShader(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s){Device *d=dev(h);Shader *p=object<Shader>(s);if(index!=Compute)d->pipeline_dirty|=d->shaders[index]!=p;d->descriptor_dirty[index]|=d->shaders[index]!=p;d->shaders[index]=p;} \
void APIENTRY name##SetSamplers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSAMPLER *s){Device *d=dev(h);if(start>16 || count>16-start){error(d,E_INVALIDARG);return;}Shader *shader=d->shaders[index];for(UINT i=0;i<count;i++){UINT slot=start+i;Sampler *p=object<Sampler>(s[i]);if(shader && (shader->data->sampler_mask&(1u<<slot)))d->descriptor_dirty[index]|=d->samplers[index][slot]!=p;d->samplers[index][slot]=p;}} \
void APIENTRY name##SetShaderResources(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSHADERRESOURCEVIEW *v){Device *d=dev(h);if(start>128 || count>128-start){error(d,E_INVALIDARG);return;}Shader *shader=d->shaders[index];for(UINT i=0;i<count;i++){UINT slot=start+i;View *p=object<View>(v[i]);if(shader && (shader->data->texture_mask[slot/64]&(1ull<<(slot%64))))d->descriptor_dirty[index]|=d->textures[index][slot]!=p;d->textures[index][slot]=p;}}
STAGE(Vs,0)
STAGE(Ps,1)
STAGE(Gs,2)
STAGE(Hs,Hull)
STAGE(Ds,Domain)
STAGE(Cs,Compute)
#undef STAGE

#define CONSTANTS(name,index) \
void APIENTRY name##SetConstantBuffers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HRESOURCE *r){set_constant_buffers(dev(h),index,start,count,r);}
CONSTANTS(Vs,Vertex)
CONSTANTS(Ps,Fragment)
CONSTANTS(Gs,Geometry)
#undef CONSTANTS

SIZE_T APIENTRY CalcPrivateShaderSize(D3D10DDI_HDEVICE,const UINT *,const D3D10DDIARG_STAGE_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateVertexShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D10DDIARG_STAGE_IO_SIGNATURES *io){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,io,0);}
void APIENTRY CreatePixelShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D10DDIARG_STAGE_IO_SIGNATURES *io){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,io,1);}
void APIENTRY CreateGeometryShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D10DDIARG_STAGE_IO_SIGNATURES *io){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,io,2);}
void APIENTRY DestroyShader(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s){Shader *p=object<Shader>(s);shader_release(dev(h),p);p->~Shader();}
SIZE_T APIENTRY CalcPrivateGeometryShaderWithStreamOutput(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *,const D3D10DDIARG_STAGE_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateGeometryShaderWithStreamOutput(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *p,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D10DDIARG_STAGE_IO_SIGNATURES *io) {
 Device *d=dev(h);auto *shader=new(s.pDrvPrivate) Shader{};
 StreamOutputDecl so{};so.rasterized_stream=0;
 if(p->StreamOutputStrideInBytes)so.strides[0]=p->StreamOutputStrideInBytes;
 so.entries.reserve(p->NumEntries);
 for(UINT i=0;i<p->NumEntries;i++)so.entries.push_back({0,p->pOutputStreamDecl[i].OutputSlot,p->pOutputStreamDecl[i].RegisterIndex,p->pOutputStreamDecl[i].RegisterMask});
 if(!p->pShaderCode){shader_create_so_passthrough(d,shader,so);return;}
 shader_create(d,shader,p->pShaderCode,io,Geometry,so.active()?&so:nullptr);
}
void APIENTRY SoSetTargets(D3D10DDI_HDEVICE h,UINT count,UINT clear,const D3D10DDI_HRESOURCE *r,const UINT *offsets) {
 Device *d=dev(h);
 if(count>4 || clear>4-count){error(d,E_INVALIDARG);return;}
 for(UINT i=0;i<count;i++) {
   Resource *p=res(r[i]);
   d->so_targets[i]=p;
   if(!p)continue;
   if(!d->transform_feedback || !(p->storage.usage&VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT)){error(d,DXGI_ERROR_UNSUPPORTED);return;}
   bool created=false;
   if(!p->so_counter.buffer) {
     if(!buffer_create(d,p->so_counter,sizeof(UINT),VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT))return;
     created=true;
   }
   UINT off=offsets?offsets[i]:0;
   if(off!=~0u || created) {
     UINT val=off==~0u?0u:off;
     if(val>p->width || (val&3)){error(d,E_INVALIDARG);return;}
     if(!begin(d))return;
     access(d,p->so_counter,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
     d->vk.CmdFillBuffer(d->cmd,p->so_counter.buffer,0,sizeof(UINT),val);
   }
 }
 for(UINT i=0;i<clear;i++)d->so_targets[count+i]=nullptr;
}
SIZE_T APIENTRY CalcPrivateSamplerSize(D3D10DDI_HDEVICE,const D3D10_DDI_SAMPLER_DESC *){return sizeof(Sampler);}
static VkSamplerAddressMode address(D3D10_DDI_TEXTURE_ADDRESS_MODE m){switch(m){case D3D10_DDI_TEXTURE_ADDRESS_WRAP:return VK_SAMPLER_ADDRESS_MODE_REPEAT;case D3D10_DDI_TEXTURE_ADDRESS_MIRROR:return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;case D3D10_DDI_TEXTURE_ADDRESS_BORDER:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;case D3D10_DDI_TEXTURE_ADDRESS_MIRRORONCE:return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;default:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;}}
void APIENTRY CreateSampler(D3D10DDI_HDEVICE h,const D3D10_DDI_SAMPLER_DESC *p,D3D10DDI_HSAMPLER hs,D3D10DDI_HRTSAMPLER) {
 Device *d=dev(h);auto *s=new(hs.pDrvPrivate) Sampler{};VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
 ci.magFilter=D3D10_DDI_DECODE_MAG_FILTER(p->Filter)==D3D10_DDI_FILTER_TYPE_LINEAR?VK_FILTER_LINEAR:VK_FILTER_NEAREST;ci.minFilter=D3D10_DDI_DECODE_MIN_FILTER(p->Filter)==D3D10_DDI_FILTER_TYPE_LINEAR?VK_FILTER_LINEAR:VK_FILTER_NEAREST;
 ci.mipmapMode=D3D10_DDI_DECODE_MIP_FILTER(p->Filter)==D3D10_DDI_FILTER_TYPE_LINEAR?VK_SAMPLER_MIPMAP_MODE_LINEAR:VK_SAMPLER_MIPMAP_MODE_NEAREST;ci.addressModeU=address(p->AddressU);ci.addressModeV=address(p->AddressV);ci.addressModeW=address(p->AddressW);
 ci.mipLodBias=p->MipLODBias;ci.anisotropyEnable=D3D10_DDI_DECODE_IS_ANISOTROPIC_FILTER(p->Filter);ci.maxAnisotropy=(float)p->MaxAnisotropy;ci.compareEnable=D3D10_DDI_DECODE_IS_COMPARISON_FILTER(p->Filter);ci.compareOp=(VkCompareOp)(p->ComparisonFunc-1);ci.minLod=p->MinLOD;ci.maxLod=p->MaxLOD;
 ci.borderColor=p->BorderColor[3]==0?VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK:p->BorderColor[0]==1?VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE:VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
 s->native_linear=p->Filter==D3D10_DDI_FILTER_MIN_MAG_LINEAR_MIP_POINT || p->Filter==D3D10_DDI_FILTER_MIN_MAG_MIP_LINEAR;
 s->native_clamp=(s->native_linear || p->Filter==D3D10_DDI_FILTER_MIN_MAG_MIP_POINT) &&
     p->AddressU==D3D10_DDI_TEXTURE_ADDRESS_CLAMP && p->AddressV==D3D10_DDI_TEXTURE_ADDRESS_CLAMP &&
     p->MinLOD<=0 && p->MaxLOD>=0 && p->MipLODBias==0;
 check(d,d->vk.CreateSampler(d->device,&ci,nullptr,&s->handle));
}
void APIENTRY DestroySampler(D3D10DDI_HDEVICE h,D3D10DDI_HSAMPLER hs){Device *d=dev(h);Sampler *s=object<Sampler>(hs);if(s->handle){if((d->recording || d->submitted || d->pending.submitted) && begin(d))d->retired_samplers.push_back(s->handle);else d->vk.DestroySampler(d->device,s->handle,nullptr);}s->~Sampler();}

SIZE_T APIENTRY CalcPrivateElementLayoutSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATEELEMENTLAYOUT *){return sizeof(Layout);}
void APIENTRY CreateElementLayout(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATEELEMENTLAYOUT *p,D3D10DDI_HELEMENTLAYOUT hl,D3D10DDI_HRTELEMENTLAYOUT){auto *l=new(hl.pDrvPrivate) Layout{};l->elements.assign(p->pVertexElements,p->pVertexElements+p->NumElements);std::string key(1,0);append_state(key,p->NumElements);for(const auto &e:l->elements){if(e.InputSlot<32)l->slots|=1u<<e.InputSlot;append_state(key,e.InputSlot);append_state(key,e.AlignedByteOffset);append_state(key,e.Format);append_state(key,e.InputSlotClass);append_state(key,e.InstanceDataStepRate);append_state(key,e.InputRegister);}l->id=state_id(dev(h),std::move(key));}
void APIENTRY DestroyElementLayout(D3D10DDI_HDEVICE,D3D10DDI_HELEMENTLAYOUT l){object<Layout>(l)->~Layout();}
void APIENTRY IaSetInputLayout(D3D10DDI_HDEVICE h,D3D10DDI_HELEMENTLAYOUT l){Device *d=dev(h);Layout *p=object<Layout>(l);d->pipeline_dirty|=d->layout!=p;d->layout=p;}
void APIENTRY IaSetTopology(D3D10DDI_HDEVICE h,D3D10_DDI_PRIMITIVE_TOPOLOGY t){Device *d=dev(h);d->pipeline_dirty|=d->topology!=t;d->topology=t;}
void APIENTRY IaSetVertexBuffers(D3D10DDI_HDEVICE h,UINT first,UINT count,const D3D10DDI_HRESOURCE *r,const UINT *strides,const UINT *offsets){Device *d=dev(h);d->bound.repeat_indexed=false;if(first>32 || count>32-first){error(d,E_INVALIDARG);return;}for(UINT i=0;i<count;i++){UINT slot=first+i;Resource *p=res(r[i]);d->pipeline_dirty|=d->layout && (d->layout->slots&(1u<<slot)) && d->vertices[slot].stride!=strides[i];d->vertices[slot]={p,strides[i],offsets[i]};if(p)d->vertex_mask|=1u<<slot;else d->vertex_mask&=~(1u<<slot);}}
void APIENTRY IaSetIndexBuffer(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE r,DXGI_FORMAT f,UINT offset){Device *d=dev(h);d->bound.repeat_indexed=false;d->indices=res(r);d->index_size=f==DXGI_FORMAT_R16_UINT?2:4;d->index_offset=offset;}
void APIENTRY Draw(D3D10DDI_HDEVICE h,UINT count,UINT first){draw(dev(h),count,first,0,1,0,false);}
void APIENTRY DrawIndexed(D3D10DDI_HDEVICE h,UINT count,UINT first,INT bias){draw(dev(h),count,first,bias,1,0,true);}
void APIENTRY DrawInstanced(D3D10DDI_HDEVICE h,UINT count,UINT instances,UINT first,UINT first_instance){draw(dev(h),count,first,0,instances,first_instance,false);}
void APIENTRY DrawIndexedInstanced(D3D10DDI_HDEVICE h,UINT count,UINT instances,UINT first,INT bias,UINT first_instance){draw(dev(h),count,first,bias,instances,first_instance,true);}
void APIENTRY DrawAuto(D3D10DDI_HDEVICE h){draw(dev(h),0,0,0,1,0,false,nullptr,0,true);}

SIZE_T APIENTRY CalcPrivateBlendStateSize(D3D10DDI_HDEVICE,const D3D10_DDI_BLEND_DESC *){return sizeof(Blend);}
void create_blend_state(Device *d,const D3D11_1_DDI_BLEND_DESC *p,D3D10DDI_HBLENDSTATE hs) {
 auto *s=new(hs.pDrvPrivate) Blend{};s->desc=*p;
 for(UINT i=0;i<8;i++) {
   const auto &rt=p->RenderTarget[p->IndependentBlendEnable?i:0];
   if(rt.LogicOpEnable && !d->logic_op){error(d,DXGI_ERROR_UNSUPPORTED);return;}
   if(rt.BlendEnable)for(auto factor:{rt.SrcBlend,rt.DestBlend,rt.SrcBlendAlpha,rt.DestBlendAlpha})
     s->dual|=factor>=D3D10_DDI_BLEND_SRC1_COLOR && factor<=D3D10_DDI_BLEND_INV_SRC1_ALPHA;
 }
 std::string key(1,1);append_state(key,*p);s->id=state_id(d,std::move(key));
}
void APIENTRY CreateBlendState(D3D10DDI_HDEVICE h,const D3D10_DDI_BLEND_DESC *p,D3D10DDI_HBLENDSTATE hs,D3D10DDI_HRTBLENDSTATE) {
 D3D11_1_DDI_BLEND_DESC desc{};desc.AlphaToCoverageEnable=p->AlphaToCoverageEnable;desc.IndependentBlendEnable=TRUE;
 for(UINT i=0;i<8;i++) {
   auto &rt=desc.RenderTarget[i];rt.BlendEnable=p->BlendEnable[i];rt.RenderTargetWriteMask=p->RenderTargetWriteMask[i];
   rt.SrcBlend=p->SrcBlend;rt.DestBlend=p->DestBlend;rt.BlendOp=p->BlendOp;
   rt.SrcBlendAlpha=p->SrcBlendAlpha;rt.DestBlendAlpha=p->DestBlendAlpha;rt.BlendOpAlpha=p->BlendOpAlpha;
 }
 create_blend_state(dev(h),&desc,hs);
}
void APIENTRY DestroyBlendState(D3D10DDI_HDEVICE,D3D10DDI_HBLENDSTATE hs){object<Blend>(hs)->~Blend();}
void APIENTRY SetBlendState(D3D10DDI_HDEVICE h,D3D10DDI_HBLENDSTATE hs,const FLOAT color[4],UINT mask){Device *d=dev(h);Blend *p=object<Blend>(hs);d->pipeline_dirty|=d->blend!=p || d->sample_mask!=mask;d->blend=p;memcpy(d->blend_color,color,16);d->sample_mask=mask;}
SIZE_T APIENTRY CalcPrivateDepthStencilStateSize(D3D10DDI_HDEVICE,const D3D10_DDI_DEPTH_STENCIL_DESC *){return sizeof(Depth);}
void APIENTRY CreateDepthStencilState(D3D10DDI_HDEVICE h,const D3D10_DDI_DEPTH_STENCIL_DESC *p,D3D10DDI_HDEPTHSTENCILSTATE hs,D3D10DDI_HRTDEPTHSTENCILSTATE){auto *s=new(hs.pDrvPrivate) Depth{};s->desc=*p;std::string key(1,2);append_state(key,*p);s->id=state_id(dev(h),std::move(key));}
void APIENTRY DestroyDepthStencilState(D3D10DDI_HDEVICE,D3D10DDI_HDEPTHSTENCILSTATE hs){object<Depth>(hs)->~Depth();}
void APIENTRY SetDepthStencilState(D3D10DDI_HDEVICE h,D3D10DDI_HDEPTHSTENCILSTATE hs,UINT ref){Device *d=dev(h);Depth *p=object<Depth>(hs);d->pipeline_dirty|=d->depth!=p;d->depth=p;d->stencil_ref=ref;}
SIZE_T APIENTRY CalcPrivateRasterizerStateSize(D3D10DDI_HDEVICE,const D3D10_DDI_RASTERIZER_DESC *){return sizeof(Raster);}
void APIENTRY CreateRasterizerState(D3D10DDI_HDEVICE h,const D3D10_DDI_RASTERIZER_DESC *p,D3D10DDI_HRASTERIZERSTATE hs,D3D10DDI_HRTRASTERIZERSTATE){auto *s=new(hs.pDrvPrivate) Raster{};s->desc=*p;std::string key(1,3);append_state(key,*p);s->id=state_id(dev(h),std::move(key));}
void APIENTRY DestroyRasterizerState(D3D10DDI_HDEVICE,D3D10DDI_HRASTERIZERSTATE hs){object<Raster>(hs)->~Raster();}
void APIENTRY SetRasterizerState(D3D10DDI_HDEVICE h,D3D10DDI_HRASTERIZERSTATE hs){Device *d=dev(h);Raster *p=object<Raster>(hs);d->pipeline_dirty|=d->raster!=p;d->raster=p;}
void APIENTRY SetViewports(D3D10DDI_HDEVICE h,UINT count,UINT clear,const D3D10_DDI_VIEWPORT *v) {
 Device *d=dev(h);
 UINT limit=d->multi_viewport?16u:1u;
 if(count>limit || clear>16-count){error(d,count>limit?DXGI_ERROR_UNSUPPORTED:E_INVALIDARG);return;}
 UINT old_count=std::max(1u,d->viewport_count),new_count=std::max(1u,count);
 d->pipeline_dirty|=old_count!=new_count;
 d->viewport_count=count;
 for(UINT i=0;i<count;i++)d->viewports[i]=v[i];
 for(UINT i=0;i<clear;i++)d->viewports[count+i]={};
 if(d->draw_views.empty()){end_pass(d);d->targets_dirty=true;}
}
void APIENTRY SetScissorRects(D3D10DDI_HDEVICE h,UINT count,UINT clear,const D3D10_DDI_RECT *r) {
 Device *d=dev(h);
 UINT limit=d->multi_viewport?16u:1u;
 if(count>limit || clear>16-count){error(d,count>limit?DXGI_ERROR_UNSUPPORTED:E_INVALIDARG);return;}
 d->scissor_count=count;
 for(UINT i=0;i<count;i++)d->scissors[i]=r[i];
 for(UINT i=0;i<clear;i++)d->scissors[count+i]={};
}
void APIENTRY SetRenderTargets(D3D10DDI_HDEVICE h,const D3D10DDI_HRENDERTARGETVIEW *views,UINT count,UINT clear,D3D10DDI_HDEPTHSTENCILVIEW depth){Device *d=dev(h);if(count>8 || clear>8-count){error(d,E_INVALIDARG);return;}View *dv=object<View>(depth);d->pipeline_dirty|=d->target_count!=count || (d->depth_view?d->depth_view->flags:0u)!=(dv?dv->flags:0u);d->targets_dirty|=d->target_count!=count || d->depth_view!=dv;for(UINT i=0;i<count;i++){View *v=object<View>(views[i]);d->targets_dirty|=d->targets[i]!=v;d->targets[i]=v;}for(UINT i=0;i<clear;i++)d->targets[count+i]=nullptr;d->target_count=count;d->depth_view=dv;}
void APIENTRY GenMips(D3D10DDI_HDEVICE h,D3D10DDI_HSHADERRESOURCEVIEW hv) {
 if(!predicate_allows(dev(h)))return;
 Device *d=dev(h);View *v=object<View>(hv);Resource *r=v->resource;
 for(UINT i=v->level+1;i<v->level+v->levels;i++) {
   access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,i-1,1,v->layer,v->layers);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,i,1,v->layer,v->layers);VkImageBlit b{};b.srcSubresource={aspects(v->format),i-1,v->layer,v->layers};b.dstSubresource={aspects(v->format),i,v->layer,v->layers};b.srcOffsets[1]={(INT)std::max(1u,r->width>>(i-1)),(INT)std::max(1u,r->height>>(i-1)),(INT)std::max(1u,r->depth>>(i-1))};b.dstOffsets[1]={(INT)std::max(1u,r->width>>i),(INT)std::max(1u,r->height>>i),(INT)std::max(1u,r->depth>>i)};
   d->vk.CmdBlitImage(d->cmd,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_LINEAR);
 }
}
