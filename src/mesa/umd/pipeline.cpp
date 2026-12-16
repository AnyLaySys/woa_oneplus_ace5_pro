#include "umd.h"
#include <cmath>

static VkBlendFactor blend_factor(D3D10_DDI_BLEND b) {
 switch(b){
 case D3D10_DDI_BLEND_ZERO:return VK_BLEND_FACTOR_ZERO;case D3D10_DDI_BLEND_ONE:return VK_BLEND_FACTOR_ONE;
 case D3D10_DDI_BLEND_SRC_COLOR:return VK_BLEND_FACTOR_SRC_COLOR;case D3D10_DDI_BLEND_INV_SRC_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
 case D3D10_DDI_BLEND_SRC_ALPHA:return VK_BLEND_FACTOR_SRC_ALPHA;case D3D10_DDI_BLEND_INV_SRC_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
 case D3D10_DDI_BLEND_DEST_ALPHA:return VK_BLEND_FACTOR_DST_ALPHA;case D3D10_DDI_BLEND_INV_DEST_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
 case D3D10_DDI_BLEND_DEST_COLOR:return VK_BLEND_FACTOR_DST_COLOR;case D3D10_DDI_BLEND_INV_DEST_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
 case D3D10_DDI_BLEND_SRC_ALPHASAT:return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
 case D3D10_DDI_BLEND_BLEND_FACTOR:return VK_BLEND_FACTOR_CONSTANT_COLOR;case D3D10_DDI_BLEND_INVBLEND_FACTOR:return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
 case D3D10_DDI_BLEND_SRC1_COLOR:return VK_BLEND_FACTOR_SRC1_COLOR;case D3D10_DDI_BLEND_INV_SRC1_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
 case D3D10_DDI_BLEND_SRC1_ALPHA:return VK_BLEND_FACTOR_SRC1_ALPHA;case D3D10_DDI_BLEND_INV_SRC1_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
 default:return VK_BLEND_FACTOR_ONE;}
}
static VkStencilOp stencil_op(D3D10_DDI_STENCIL_OP o) {
 static const VkStencilOp ops[]={VK_STENCIL_OP_KEEP,VK_STENCIL_OP_KEEP,VK_STENCIL_OP_ZERO,VK_STENCIL_OP_REPLACE,VK_STENCIL_OP_INCREMENT_AND_CLAMP,VK_STENCIL_OP_DECREMENT_AND_CLAMP,VK_STENCIL_OP_INVERT,VK_STENCIL_OP_INCREMENT_AND_WRAP,VK_STENCIL_OP_DECREMENT_AND_WRAP};
 return (unsigned)o<9?ops[o]:VK_STENCIL_OP_KEEP;
}
static VkStencilOpState stencil(const D3D10_DDI_DEPTH_STENCILOP_DESC &s,UINT read,UINT write) {
 return {stencil_op(s.StencilFailOp),stencil_op(s.StencilPassOp),stencil_op(s.StencilDepthFailOp),(VkCompareOp)(s.StencilFunc-1),read,write,0};
}
static VkLogicOp logic_op(D3D11_1_DDI_LOGIC_OP o) {
 switch(o) {
 case D3D11_1_DDI_LOGIC_OP_CLEAR:return VK_LOGIC_OP_CLEAR;
 case D3D11_1_DDI_LOGIC_OP_SET:return VK_LOGIC_OP_SET;
 case D3D11_1_DDI_LOGIC_OP_COPY:return VK_LOGIC_OP_COPY;
 case D3D11_1_DDI_LOGIC_OP_COPY_INVERTED:return VK_LOGIC_OP_COPY_INVERTED;
 case D3D11_1_DDI_LOGIC_OP_NOOP:return VK_LOGIC_OP_NO_OP;
 case D3D11_1_DDI_LOGIC_OP_INVERT:return VK_LOGIC_OP_INVERT;
 case D3D11_1_DDI_LOGIC_OP_AND:return VK_LOGIC_OP_AND;
 case D3D11_1_DDI_LOGIC_OP_NAND:return VK_LOGIC_OP_NAND;
 case D3D11_1_DDI_LOGIC_OP_OR:return VK_LOGIC_OP_OR;
 case D3D11_1_DDI_LOGIC_OP_NOR:return VK_LOGIC_OP_NOR;
 case D3D11_1_DDI_LOGIC_OP_XOR:return VK_LOGIC_OP_XOR;
 case D3D11_1_DDI_LOGIC_OP_EQUIV:return VK_LOGIC_OP_EQUIVALENT;
 case D3D11_1_DDI_LOGIC_OP_AND_REVERSE:return VK_LOGIC_OP_AND_REVERSE;
 case D3D11_1_DDI_LOGIC_OP_AND_INVERTED:return VK_LOGIC_OP_AND_INVERTED;
 case D3D11_1_DDI_LOGIC_OP_OR_REVERSE:return VK_LOGIC_OP_OR_REVERSE;
 case D3D11_1_DDI_LOGIC_OP_OR_INVERTED:return VK_LOGIC_OP_OR_INVERTED;
 default:return VK_LOGIC_OP_COPY;
 }
}
static VkPrimitiveTopology topology(D3D10_DDI_PRIMITIVE_TOPOLOGY t) {
 switch(t){case D3D10_DDI_PRIMITIVE_TOPOLOGY_POINTLIST:return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINELIST:return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINESTRIP:return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINELIST_ADJ:return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ:return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
 default:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;}
}
template<class T> static void key_append(std::string &key,const T &v){key.append((const char *)&v,sizeof(v));}
VkRenderPass render_pass(Device *d,const std::array<VkFormat,9> &formats,UINT targets,VkSampleCountFlagBits samples,const std::array<VkImageAspectFlags,9> &discarded,const std::array<VkImageAspectFlags,9> &cleared) {
 if(targets>8){error(d,E_INVALIDARG);return VK_NULL_HANDLE;}
 RenderPassKey key{formats,discarded,cleared,targets,samples};
 auto found=d->render_passes.find(key);if(found!=d->render_passes.end())return found->second;
 std::array<VkAttachmentDescription,9> attachments;std::array<VkAttachmentReference,8> colors;UINT attachment_count=0;
 for(UINT i=0;i<targets;i++) {
   VkAttachmentReference ref{VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_GENERAL};
   if(formats[i]!=VK_FORMAT_UNDEFINED){ref.attachment=attachment_count;VkAttachmentLoadOp op=cleared[i]?VK_ATTACHMENT_LOAD_OP_CLEAR:discarded[i]?VK_ATTACHMENT_LOAD_OP_DONT_CARE:VK_ATTACHMENT_LOAD_OP_LOAD;attachments[attachment_count++]={0,formats[i],samples,op,VK_ATTACHMENT_STORE_OP_STORE,VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_DONT_CARE,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL};}
   colors[i]=ref;
 }
 VkAttachmentReference depth{VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_GENERAL};bool has_depth=formats[8]!=VK_FORMAT_UNDEFINED;
 if(has_depth){depth.attachment=attachment_count;VkAttachmentLoadOp dop=cleared[8]&VK_IMAGE_ASPECT_DEPTH_BIT?VK_ATTACHMENT_LOAD_OP_CLEAR:discarded[8]&VK_IMAGE_ASPECT_DEPTH_BIT?VK_ATTACHMENT_LOAD_OP_DONT_CARE:VK_ATTACHMENT_LOAD_OP_LOAD;VkAttachmentLoadOp sop=cleared[8]&VK_IMAGE_ASPECT_STENCIL_BIT?VK_ATTACHMENT_LOAD_OP_CLEAR:discarded[8]&VK_IMAGE_ASPECT_STENCIL_BIT?VK_ATTACHMENT_LOAD_OP_DONT_CARE:VK_ATTACHMENT_LOAD_OP_LOAD;attachments[attachment_count++]={0,formats[8],samples,dop,VK_ATTACHMENT_STORE_OP_STORE,sop,VK_ATTACHMENT_STORE_OP_STORE,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL};}
 VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=targets;sub.pColorAttachments=colors.data();sub.pDepthStencilAttachment=has_depth?&depth:nullptr;
 VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};ci.attachmentCount=attachment_count;ci.pAttachments=attachments.data();ci.subpassCount=1;ci.pSubpasses=&sub;
 VkRenderPass pass=VK_NULL_HANDLE;if(!check(d,d->vk.CreateRenderPass(d->device,&ci,nullptr,&pass)))return VK_NULL_HANDLE;
 d->render_passes.emplace(key,pass);return pass;
}
bool begin_pass(Device *d,VkRenderPass pass,std::span<const VkImageView> views,const std::array<VkFormat,9> &formats,UINT width,UINT height,UINT layers,UINT targets,VkSampleCountFlagBits samples,const VkClearValue *clear_values,UINT clear_count) {
 if(d->render_pass) {
   if(!clear_count && d->pass_targets==targets && d->pass_layers==layers && d->pass_samples==samples && d->pass_formats==formats &&
      std::equal(d->pass_views.begin(),d->pass_views.end(),views.begin(),views.end()))return true;
   end_pass(d);
 }
 FramebufferKey key;key.count=(UINT)views.size();key.formats=formats;key.width=width;key.height=height;key.layers=layers;key.targets=targets;key.samples=samples;
 if(key.count>key.views.size()){error(d,E_INVALIDARG);return false;}
 std::copy(views.begin(),views.end(),key.views.begin());
 auto found=d->framebuffers.find(key);
 VkFramebuffer fb=found==d->framebuffers.end()?VK_NULL_HANDLE:found->second.handle;
 if(!fb) {
   VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fci.renderPass=pass;fci.attachmentCount=(UINT)views.size();fci.pAttachments=views.data();fci.width=width;fci.height=height;fci.layers=layers;
   if(!check(d,d->vk.CreateFramebuffer(d->device,&fci,nullptr,&fb)))return false;
   if(d->framebuffers.size()>=256){auto old=d->framebuffers.find(*d->framebuffers.front().key);d->retired_framebuffers.push_back(old->second.handle);d->framebuffers.erase(old);}
   d->framebuffers.insert(key,fb);
 }
 VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};rp.renderPass=pass;rp.framebuffer=fb;rp.renderArea.extent={width,height};rp.clearValueCount=clear_count;rp.pClearValues=clear_values;
 d->vk.CmdBeginRenderPass(d->cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);d->render_pass=true;d->pass_views.assign(views.begin(),views.end());d->pass_formats=formats;d->pass_targets=targets;d->pass_layers=layers;d->pass_samples=samples;return true;
}
static View *sampled_view(Device *d,UINT stage,UINT slot,bool texel) {
 View *view=d->textures[stage][slot];
 if(view || texel || d->null_descriptors)return view;
 return &d->dummy_view;
}

static __declspec(noinline) bool allocate_descriptors(Device *d,UINT stage,const ShaderData *data,
                                                     const VkDescriptorBufferInfo *constants,VkDescriptorSet &set) {
 const auto &uavs=stage==Compute?d->compute_uavs:d->pixel_uavs;
 VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
 dai.descriptorPool=d->descriptors;dai.descriptorSetCount=1;dai.pSetLayouts=d->sets+stage;
 if(!check(d,d->vk.AllocateDescriptorSets(d->device,&dai,&set)))return false;

 d->allocated_descriptor_sets++;
 VkWriteDescriptorSet writes[160+2*UavSlots];
 VkDescriptorImageInfo images[144+UavSlots];
 VkBufferView texel_views[128+2*UavSlots];
 UINT pending=0;
 auto write=[&](UINT binding,VkDescriptorType type) -> VkWriteDescriptorSet & {
   auto &w=writes[pending++];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
   w.dstSet=set;w.dstBinding=binding;w.descriptorCount=1;w.descriptorType=type;
   return w;
 };
 for(UINT i:data->cb)write(i,i?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC).pBufferInfo=&constants[i];
 for(UINT i:data->samplers) {
   images[i]={d->samplers[stage][i]?d->samplers[stage][i]->handle:d->dummy_sampler.handle,VK_NULL_HANDLE,VK_IMAGE_LAYOUT_UNDEFINED};
   write(16+i,VK_DESCRIPTOR_TYPE_SAMPLER).pImageInfo=&images[i];
 }
 for(UINT i:data->textures) {
   bool texel=data->texel[i];
   View *v=sampled_view(d,stage,i,texel);
   if(texel) {
     if(!v && !d->null_descriptors){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
     texel_views[i]=v?v->buffer:VK_NULL_HANDLE;
     write(160+i,VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER).pTexelBufferView=&texel_views[i];
   } else {
     images[16+i]={VK_NULL_HANDLE,v?v->image:VK_NULL_HANDLE,VK_IMAGE_LAYOUT_GENERAL};
     write(32+i,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo=&images[16+i];
   }
 }
 for(UINT bits=data->uavs;bits;bits&=bits-1) {
   UINT slot=(UINT)std::countr_zero(bits),bit=1u<<slot;
   UnorderedView *u=uavs[slot];
   if(data->uav_buffers&bit) {
     texel_views[128+slot]=u?u->view.buffer:VK_NULL_HANDLE;
     write(UavBufferBinding+slot,VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER).pTexelBufferView=&texel_views[128+slot];
   } else {
     images[144+slot]={VK_NULL_HANDLE,u?u->view.image:VK_NULL_HANDLE,VK_IMAGE_LAYOUT_GENERAL};
     write(UavImageBinding+slot,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).pImageInfo=&images[144+slot];
   }
   if(data->uav_counters&bit) {
     texel_views[128+UavSlots+slot]=u?u->counter_view:VK_NULL_HANDLE;
     write(UavCounterBinding+slot,VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER).pTexelBufferView=&texel_views[128+UavSlots+slot];
   }
 }
 if(pending)d->vk.UpdateDescriptorSets(d->device,pending,writes,0,nullptr);
 d->descriptor_cache[stage].insert(d->descriptor_key,set);
 return true;
}

static inline void draw_access(Device *d,Storage &s,VkPipelineStageFlags stages,VkAccessFlags mask,
                               bool attachment=false,UINT level=0,UINT levels=VK_REMAINING_MIP_LEVELS,
                               UINT layer=0,UINT layers=VK_REMAINING_ARRAY_LAYERS) {
 if(s.used==d->next_submit && !s.external && s.subresources.empty() && !s.clear_pending && s.stages==stages && s.access==mask &&
    (!s.image || s.initialized) && (attachment ? d->render_pass : !s.discarded))return;
 access(d,s,stages,mask,attachment,level,levels,layer,layers);
}

static bool stage_descriptors(Device *d,UINT stage,VkDescriptorSet &set,UINT &dynamic_offset) {
 VkPipelineStageFlags scope=stage==Compute?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:graphics_pipeline_stages[stage];
 Shader *shader=d->shaders[stage];
 ShaderData *data=shader?shader->data:&empty_shader_data;
 const auto &uavs=stage==Compute?d->compute_uavs:d->pixel_uavs;
 for(UINT i:data->cb)draw_access(d,d->cb[stage][i]?d->cb[stage][i]->storage:d->dummy_buffer,scope,VK_ACCESS_UNIFORM_READ_BIT);
 for(UINT i:data->textures) {
   View *v=sampled_view(d,stage,i,data->texel[i]);
   if(!v)continue;
   if(!view_create(d,v,true))return false;
   draw_access(d,v->resource->storage,scope,VK_ACCESS_SHADER_READ_BIT,false,v->level,v->levels,v->layer,v->layers);
 }

 if(!data->uavs && d->bound_sets[stage] && !d->descriptor_dirty[stage]) {
   set=d->bound_sets[stage];
   dynamic_offset=d->bound_offsets[stage];
   return true;
 }
 std::array<VkDescriptorBufferInfo,16> constants;
 for(UINT i:data->cb) {
   Resource *r=d->cb[stage][i];
   VkDeviceSize offset=r?d->cb_first[stage][i]:0,size=r?r->width:65536;
   if(offset>=size){r=nullptr;offset=0;size=65536;}else size-=offset;
   if(r && d->cb_count[stage][i])size=std::min(size,(VkDeviceSize)d->cb_count[stage][i]);
   constants[i]={r?r->storage.buffer:d->dummy_buffer.buffer,i?offset:0,size};
   if(!i)dynamic_offset=(UINT)offset;
 }
 auto &key=d->descriptor_key;key.clear();key_append(key,shader?shader->id:0ull);
 for(UINT i:data->cb)key_append(key,constants[i]);
 for(UINT i:data->samplers)key_append(key,d->samplers[stage][i]?d->samplers[stage][i]->handle:d->dummy_sampler.handle);
 for(UINT i:data->textures) {
   View *v=sampled_view(d,stage,i,data->texel[i]);
   key_append(key,v?v->image:VK_NULL_HANDLE);
   key_append(key,v?v->buffer:VK_NULL_HANDLE);
 }
 for(UINT bits=data->uavs;bits;bits&=bits-1) {
   UINT slot=(UINT)std::countr_zero(bits),bit=1u<<slot;
   UnorderedView *u=uavs[slot];
   if(u) {
     View *v=&u->view;
     if(!view_create(d,v))return false;
     if((bool)v->buffer!=!!(data->uav_buffers&bit)){error(d,E_INVALIDARG);return false;}
     VkAccessFlags mask=VK_ACCESS_SHADER_WRITE_BIT;
     if(data->uav_reads&bit)mask|=VK_ACCESS_SHADER_READ_BIT;
     access(d,v->resource->storage,scope,mask,false,v->level,v->levels,v->layer,v->layers);
     if((data->uav_counters&bit) && u->counter_view)
       access(d,u->counter,scope,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
   }
   key_append(key,u?u->view.image:VK_NULL_HANDLE);
   key_append(key,u?u->view.buffer:VK_NULL_HANDLE);
   if(data->uav_counters&bit)key_append(key,u?u->counter_view:VK_NULL_HANDLE);
 }
 auto &cache=d->descriptor_cache[stage].entries;
 auto found=cache.find(key);
 d->descriptor_dirty[stage]=false;
 if(found!=cache.end()){set=found->second;return true;}
 return allocate_descriptors(d,stage,data,constants.data(),set);
}

static VkShaderModuleCreateInfo inline_shader(const std::vector<uint32_t> &code) {
 VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
 info.codeSize=code.size()*sizeof(uint32_t);
 info.pCode=code.data();
 return info;
}

bool dispatch(Device *d,UINT x,UINT y,UINT z,Resource *args,UINT offset) {
 if(d->predicate && !predicate_allows(d))return SUCCEEDED(d->failure);
 Shader *shader=d->shaders[Compute];
 if(!shader)return true;
 if(!d->compute_layout || !shader->owner){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 if(args) {
   if(!(args->storage.usage&VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT) ||
      (offset&3) || offset>args->width || sizeof(VkDispatchIndirectCommand)>args->width-offset) {
     error(d,E_INVALIDARG);return false;
   }
 } else {
   if(!x || !y || !z)return true;
   const auto &max=d->properties.limits.maxComputeWorkGroupCount;
   if(x>max[0] || y>max[1] || z>max[2]){error(d,E_INVALIDARG);return false;}
 }
 VkPipeline &pipeline=shader->owner->compute;
 if(!pipeline) {
   VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
   auto module=inline_shader(shader->owner->code.words);
   ci.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,&module,0,VK_SHADER_STAGE_COMPUTE_BIT,VK_NULL_HANDLE,"main",nullptr};
   ci.layout=d->compute_layout;
   if(!check(d,d->vk.CreateComputePipelines(d->device,d->pipeline_cache,1,&ci,nullptr,&pipeline)))return false;
 }
 if((!d->active_queries.empty() && !prepare_queries(d,true)) || !begin(d))return false;
 end_pass(d);
 if(args)access(d,args->storage,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
 VkDescriptorSet set=VK_NULL_HANDLE;
 UINT dynamic_offset=0;
 if(!stage_descriptors(d,Compute,set,dynamic_offset))return false;
 d->vk.CmdBindPipeline(d->cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
 d->vk.CmdBindDescriptorSets(d->cmd,VK_PIPELINE_BIND_POINT_COMPUTE,d->compute_layout,0,1,&set,1,&dynamic_offset);
 d->bound_sets[Compute]=set;
 d->bound_offsets[Compute]=dynamic_offset;
 for(auto *q:d->active_queries)if(q->vktype==VK_QUERY_TYPE_PIPELINE_STATISTICS)d->vk.CmdBeginQuery(d->cmd,q->pool,q->count,0);
 if(args)d->vk.CmdDispatchIndirect(d->cmd,args->storage.buffer,offset);
 else d->vk.CmdDispatch(d->cmd,x,y,z);
 for(auto *q:d->active_queries)if(q->vktype==VK_QUERY_TYPE_PIPELINE_STATISTICS){d->vk.CmdEndQuery(d->cmd,q->pool,q->count);q->count++;q->serial=d->next_submit;}
 return d->allocated_descriptor_sets<1500 || flush(d);
}

static void trace_draw(Device *d,const wchar_t *path,UINT count,UINT instances,bool indexed) {
 auto shader_hash=[d](UINT stage)->size_t {
   const Shader *s=d->shaders[stage];
   return s && s->owner && s->owner->key?s->owner->key->hash:0;
 };
 const Shader *fragment=d->shaders[Fragment];
 WCHAR event[256];
 swprintf_s(event,L"path=%ls indexed=%u topology=%u count=%u instances=%u vs=%016llx ps=%016llx rt=%u textures=%u blend=%u",
   path,(UINT)indexed,(UINT)d->topology,count,instances,(unsigned long long)shader_hash(Vertex),
   (unsigned long long)shader_hash(Fragment),d->targets[0]?(UINT)d->targets[0]->format:0u,
   fragment?(UINT)fragment->data->textures.size():0u,
   d->blend?(UINT)d->blend->desc.RenderTarget[0].BlendEnable:0u);
 EventWriteString(d->draw_provider,4,1,event);
}

static void set_dynamic_state(Device *d,UINT vp_count) {
 const UINT width=d->draw_width,height=d->draw_height;
 std::array<VkViewport,16> vps;
 std::array<VkRect2D,16> scs;
 for(UINT i=0;i<vp_count;i++) {
   const auto &dv=d->viewports[i];
   VkViewport vp{dv.TopLeftX,dv.TopLeftY+dv.Height,dv.Width,-dv.Height,dv.MinDepth,dv.MaxDepth};
   if(!vp.width || !vp.height)vp={0,(float)height,(float)width,-(float)height,0,1};
   vps[i]=vp;
   VkRect2D sc{{0,0},{width,height}};
   if(d->raster && d->raster->desc.ScissorEnable && i<d->scissor_count) {
     const auto &ds=d->scissors[i];
     LONG x=std::max<LONG>(0,ds.left),y=std::max<LONG>(0,ds.top);
     LONG right=std::min<LONG>(width,ds.right),bottom=std::min<LONG>(height,ds.bottom);
     sc={{x,y},{(UINT)std::max<LONG>(0,right-x),(UINT)std::max<LONG>(0,bottom-y)}};
   }
   scs[i]=sc;
 }
 const bool count_changed=d->bound.viewport_count!=vp_count;
 if(count_changed || memcmp(d->bound.viewports.data(),vps.data(),vp_count*sizeof(VkViewport))) {
   d->vk.CmdSetViewport(d->cmd,0,vp_count,vps.data());
   std::copy_n(vps.begin(),vp_count,d->bound.viewports.begin());
 }
 if(count_changed || memcmp(d->bound.scissors.data(),scs.data(),vp_count*sizeof(VkRect2D))) {
   d->vk.CmdSetScissor(d->cmd,0,vp_count,scs.data());
   std::copy_n(scs.begin(),vp_count,d->bound.scissors.begin());
 }
 if(!d->bound.viewport_count || memcmp(d->bound.blend.data(),d->blend_color,16)){d->vk.CmdSetBlendConstants(d->cmd,d->blend_color);memcpy(d->bound.blend.data(),d->blend_color,16);}
 if(!d->bound.viewport_count || d->bound.stencil!=d->stencil_ref){d->vk.CmdSetStencilReference(d->cmd,VK_STENCIL_FACE_FRONT_AND_BACK,d->stencil_ref);d->bound.stencil=d->stencil_ref;}
 d->bound.viewport_count=vp_count;
}

bool draw(Device *d,UINT count,UINT first,INT bias,UINT instances,UINT first_instance,bool indexed,Resource *args,UINT args_offset,bool draw_auto) {
 if(d->predicate && !predicate_allows(d))return SUCCEEDED(d->failure);
 Resource *auto_vb=nullptr;
 if(draw_auto) {
   if(!d->transform_feedback || !d->xfb_properties.transformFeedbackDraw){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
   auto_vb=d->vertices[0].resource;
   if(!auto_vb || !auto_vb->so_counter.buffer || !d->vertices[0].stride)return true;
 } else if(args) {
   UINT bytes=indexed?sizeof(VkDrawIndexedIndirectCommand):sizeof(VkDrawIndirectCommand);
   if(!d->indirect_first_instance || !(args->storage.usage&VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT) ||
      (args_offset&3) || args_offset>args->width || bytes>args->width-args_offset) {
     error(d,E_INVALIDARG);
     return false;
   }
 } else if(!count || !instances)return true;
 if(d->allocation_handle && !indexed && !args && !draw_auto && instances==1 && !first_instance) {
   bool handled=false;
   if(!draw_native_graphics(d,count,first,handled))return false;
   if(handled){
     if(ReadAcquire(&d->trace_draws))trace_draw(d,L"adreno-batch",count,instances,indexed);
     return true;
   }
 }
 if(d->bound.repeat_indexed && indexed && !args && !draw_auto && instances==1 && !first_instance &&
    !d->pipeline_dirty && !d->targets_dirty && d->active_queries.empty() &&
    !d->descriptor_dirty[Vertex] && !d->descriptor_dirty[Fragment] && SUCCEEDED(d->failure)) {
   set_dynamic_state(d,std::max(1u,d->viewport_count));
   d->draw_triangles(d->cmd,true,d->topology==D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP,count,first,bias);
   if(ReadAcquire(&d->trace_draws))trace_draw(d,L"adreno-turnip",count,instances,true);
   return true;
 }
 d->bound.repeat_indexed=false;
 UINT patch_points=0;
 if(d->topology>=D3D11_DDI_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST &&
    d->topology<=D3D11_DDI_PRIMITIVE_TOPOLOGY_32_CONTROL_POINT_PATCHLIST)
   patch_points=d->topology-D3D11_DDI_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST+1;
 if(patch_points && (!d->tessellation || !d->shaders[Hull] || !d->shaders[Domain] ||
                     patch_points>d->properties.limits.maxTessellationPatchSize)) {
   error(d,E_INVALIDARG);
   return false;
 }
 if((!d->active_queries.empty() && !prepare_queries(d,false)) || !begin(d))return false;
 if(!d->shaders[Vertex]){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 Shader *gs=d->shaders[Geometry];
 bool so_active=gs && gs->has_so;
 bool raster_discard=(so_active && gs->so_rasterized_stream==~0u) || (!d->shaders[Fragment] && !d->depth_view && so_active);
 UINT vp_count=std::max(1u,d->viewport_count);
 auto &views=d->draw_views;auto &formats=d->draw_formats;
 if(d->targets_dirty || (views.empty() && ((d->shaders[Fragment] && d->shaders[Fragment]->data->uavs) || so_active))) {
  UINT width=~0u,height=~0u,layers=~0u;
  VkSampleCountFlagBits samples{};
  const auto old_formats=formats;
  formats={};views.clear();
  auto add_attachment=[&](View *v,UINT slot,UINT level) {
    Resource *r=v->resource;
    if(samples && samples!=r->samples){error(d,E_INVALIDARG);return false;}
    if(!view_create(d,v))return false;
    formats[slot]=format(v->format);
    views.push_back(v->image);
    width=std::min(width,std::max(1u,r->width>>level));
    height=std::min(height,std::max(1u,r->height>>level));
    layers=std::min(layers,v->layers);
    samples=r->samples;
    return true;
  };
  for(UINT i=0;i<d->target_count;i++) {
    View *v=d->targets[i];if(!v){formats[i]=VK_FORMAT_UNDEFINED;continue;}
    UINT shift=v->level+(planar(v->resource->format) && (v->format==DXGI_FORMAT_R8G8_UNORM || v->format==DXGI_FORMAT_R16G16_UNORM));
    if(!add_attachment(v,i,shift))return false;
  }
  if(d->depth_view && !add_attachment(d->depth_view,8,d->depth_view->level))return false;
  if(views.empty() && d->shaders[Fragment] && d->shaders[Fragment]->data->uavs) {
    const auto &v=d->viewports[0];
    const auto &limits=d->properties.limits;
    width=(UINT)std::clamp(std::ceil(v.TopLeftX+v.Width),1.0f,(float)limits.maxFramebufferWidth);
    height=(UINT)std::clamp(std::ceil(v.TopLeftY+v.Height),1.0f,(float)limits.maxFramebufferHeight);
    layers=1;samples=VK_SAMPLE_COUNT_1_BIT;
  } else if(views.empty() && (so_active || !d->shaders[Fragment])) {
    width=1;height=1;layers=1;samples=VK_SAMPLE_COUNT_1_BIT;
  }
  if(width==~0u || !width || !height){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
  d->pipeline_dirty|=d->draw_samples!=samples || old_formats!=formats;
  d->draw_width=width;d->draw_height=height;d->draw_layers=layers;d->draw_samples=samples;d->targets_dirty=false;
 }
 UINT width=d->draw_width,height=d->draw_height;
 if(d->render_pass && (d->pass_views!=views || d->pass_formats!=formats || d->pass_targets!=d->target_count ||
                       d->pass_layers!=d->draw_layers || d->pass_samples!=d->draw_samples))end_pass(d);
 UINT dsv_flags=d->depth_view?d->depth_view->flags:0;
 Pipeline pipeline=d->current_pipeline;
 if(d->pipeline_dirty || d->pipeline_indexed!=indexed) {
   PipelineKey key;for(UINT i=0;i<GraphicsStageCount;i++)key.objects[i]=d->shaders[i]?d->shaders[i]->id:0;
   key.objects[GraphicsStageCount]=d->layout?d->layout->id:0;key.objects[GraphicsStageCount+1]=d->blend?d->blend->id:0;key.objects[GraphicsStageCount+2]=d->depth?d->depth->id:0;key.objects[GraphicsStageCount+3]=d->raster?d->raster->id:0;
   key.indexed=indexed;key.topology=d->topology;key.sample_mask=d->sample_mask;key.targets=d->target_count;key.formats=formats;key.samples=d->draw_samples;key.viewports=vp_count;key.dsv_flags=dsv_flags;
   key.slots=d->layout?d->layout->slots:0;
   for(UINT slots=key.slots;slots;slots&=slots-1){UINT slot=(UINT)std::countr_zero(slots);key.strides[slot]=d->vertices[slot].stride;}
   auto found=d->pipelines.find(key);
   bool dual=d->blend && d->blend->dual && d->shaders[Fragment] && !raster_discard;
   if(dual && (d->target_count!=1 || d->shaders[Fragment]->owner->dual_code.words.empty())){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
   if(found==d->pipelines.end()) {
     pipeline.pass=render_pass(d,formats,d->target_count,d->draw_samples);if(!pipeline.pass)return false;
     std::array<const uint8_t *,GraphicsStageCount> keys;
     std::array<VkShaderModuleCreateInfo,GraphicsStageCount> modules;
     std::array<VkPipelineShaderStageCreateInfo,GraphicsStageCount> stages;UINT stage_count=0;
     UINT xfb_stage=patch_points?Domain:Vertex;
     for(UINT i=0;i<GraphicsStageCount;i++) {
       if(!d->shaders[i])continue;
       if(i>=Hull && !patch_points)continue;
       if(i==Fragment && raster_discard)continue;
       if(i==Geometry && gs->so_passthrough)continue;
       auto &owner=*d->shaders[i]->owner;
       if(!shader_compatibility_code(d,owner,i))return false;
       auto *code=i==Fragment && dual?&owner.dual_code:&owner.code;
       if(gs && gs->so_passthrough && i==xfb_stage) {
         code=shader_xfb_code(d,d->shaders[i],gs);
         if(!code)return false;
       }
       modules[stage_count]=inline_shader(code->words);
       VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,&modules[stage_count]};st.stage=graphics_stages[i];st.pName="main";
       if(!code->keyed){d->shader_stage_key(&st,code->stage_key.data());code->keyed=true;}
       keys[stage_count]=code->stage_key.data();
       stages[stage_count++]=st;
     }
     std::array<VkVertexInputBindingDescription,32> bindings;std::array<VkVertexInputAttributeDescription,32> attributes;UINT binding_count=0,attribute_count=0;
     std::array<VkVertexInputBindingDivisorDescriptionKHR,32> divisors;
     UINT divisor_count=0;
     if(d->layout && d->layout->elements.size()>attributes.size()){error(d,E_INVALIDARG);return false;}
     std::array<bool,32> used{};
     if(d->layout)for(const auto &e:d->layout->elements){
       if(e.InputSlot>=32){error(d,E_INVALIDARG);return false;}
       if(!used[e.InputSlot]) {
         const bool instanced=e.InputSlotClass==D3D10_DDI_INPUT_PER_INSTANCE_DATA;
         bindings[binding_count++]={e.InputSlot,d->vertices[e.InputSlot].stride,instanced?VK_VERTEX_INPUT_RATE_INSTANCE:VK_VERTEX_INPUT_RATE_VERTEX};
         used[e.InputSlot]=true;
         if(instanced && e.InstanceDataStepRate!=1) {
           if(!d->instance_divisor || (!e.InstanceDataStepRate && !d->instance_zero_divisor) || e.InstanceDataStepRate>d->divisor_properties.maxVertexAttribDivisor) {
             error(d,DXGI_ERROR_UNSUPPORTED);return false;
           }
           divisors[divisor_count++]={e.InputSlot,e.InstanceDataStepRate};
         }
       }
       attributes[attribute_count++]={e.InputRegister,e.InputSlot,format(e.Format),e.AlignedByteOffset};
     }
     VkPipelineVertexInputDivisorStateCreateInfoKHR divisor_state{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_KHR};
     divisor_state.vertexBindingDivisorCount=divisor_count;divisor_state.pVertexBindingDivisors=divisors.data();
     VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,divisor_count?&divisor_state:nullptr};vertex.vertexBindingDescriptionCount=binding_count;vertex.pVertexBindingDescriptions=bindings.data();vertex.vertexAttributeDescriptionCount=attribute_count;vertex.pVertexAttributeDescriptions=attributes.data();
     VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};assembly.topology=patch_points?VK_PRIMITIVE_TOPOLOGY_PATCH_LIST:topology(d->topology);assembly.primitiveRestartEnable=indexed && (assembly.topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || assembly.topology==VK_PRIMITIVE_TOPOLOGY_LINE_STRIP || assembly.topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY || assembly.topology==VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY);
     VkPipelineTessellationStateCreateInfo tessellation{VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};tessellation.patchControlPoints=patch_points;
     VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};viewport.viewportCount=viewport.scissorCount=vp_count;
     VkPipelineRasterizationStateStreamCreateInfoEXT raster_stream{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_STREAM_CREATE_INFO_EXT};
     VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};raster.polygonMode=VK_POLYGON_MODE_FILL;raster.cullMode=VK_CULL_MODE_BACK_BIT;raster.frontFace=VK_FRONT_FACE_CLOCKWISE;raster.lineWidth=1;
     raster.rasterizerDiscardEnable=raster_discard?VK_TRUE:VK_FALSE;
     if(so_active && !raster_discard && gs->so_rasterized_stream>0 && gs->so_rasterized_stream<4 && d->xfb_properties.transformFeedbackRasterizationStreamSelect) {
       raster_stream.rasterizationStream=gs->so_rasterized_stream;
       raster.pNext=&raster_stream;
     }
     if(d->raster){auto &r=d->raster->desc;raster.polygonMode=r.FillMode==D3D10_DDI_FILL_WIREFRAME?VK_POLYGON_MODE_LINE:VK_POLYGON_MODE_FILL;raster.cullMode=r.CullMode==D3D10_DDI_CULL_NONE?VK_CULL_MODE_NONE:r.CullMode==D3D10_DDI_CULL_FRONT?VK_CULL_MODE_FRONT_BIT:VK_CULL_MODE_BACK_BIT;raster.frontFace=r.FrontCounterClockwise?VK_FRONT_FACE_COUNTER_CLOCKWISE:VK_FRONT_FACE_CLOCKWISE;raster.depthClampEnable=!r.DepthClipEnable;raster.depthBiasEnable=r.DepthBias || r.SlopeScaledDepthBias;raster.depthBiasConstantFactor=(float)r.DepthBias;raster.depthBiasSlopeFactor=r.SlopeScaledDepthBias;raster.depthBiasClamp=r.DepthBiasClamp;}
     VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};ms.rasterizationSamples=d->draw_samples;ms.pSampleMask=&d->sample_mask;ms.alphaToCoverageEnable=d->blend && d->blend->desc.AlphaToCoverageEnable;
     VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};depth.depthCompareOp=VK_COMPARE_OP_LESS;
     if(d->depth_view){depth.depthTestEnable=true;depth.depthWriteEnable=!(dsv_flags&D3D11_DDI_CREATE_DSV_READ_ONLY_DEPTH);if(d->depth){auto &s=d->depth->desc;depth.depthTestEnable=s.DepthEnable;depth.depthWriteEnable=(s.DepthWriteMask==D3D10_DDI_DEPTH_WRITE_MASK_ALL) && !(dsv_flags&D3D11_DDI_CREATE_DSV_READ_ONLY_DEPTH);depth.depthCompareOp=(VkCompareOp)(s.DepthFunc-1);depth.stencilTestEnable=s.StencilEnable;UINT sw=dsv_flags&D3D11_DDI_CREATE_DSV_READ_ONLY_STENCIL?0u:(UINT)s.StencilWriteMask;depth.front=stencil(s.FrontFace,s.StencilReadMask,sw);depth.back=stencil(s.BackFace,s.StencilReadMask,sw);}}
     std::array<VkPipelineColorBlendAttachmentState,8> blend;
     bool use_logic_op=d->blend && d->blend->desc.RenderTarget[0].LogicOpEnable;
     for(UINT i=0;i<d->target_count;i++){VkPipelineColorBlendAttachmentState b{};b.colorWriteMask=15;if(d->blend){const auto &s=d->blend->desc;const auto &rt=s.RenderTarget[s.IndependentBlendEnable?i:0];b.blendEnable=rt.BlendEnable;b.srcColorBlendFactor=blend_factor(rt.SrcBlend);b.dstColorBlendFactor=blend_factor(rt.DestBlend);b.colorBlendOp=(VkBlendOp)(rt.BlendOp-1);b.srcAlphaBlendFactor=blend_factor(rt.SrcBlendAlpha);b.dstAlphaBlendFactor=blend_factor(rt.DestBlendAlpha);b.alphaBlendOp=(VkBlendOp)(rt.BlendOpAlpha-1);b.colorWriteMask=rt.RenderTargetWriteMask;}blend[i]=b;}
     VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};cb.attachmentCount=d->target_count;cb.pAttachments=blend.data();
     if(use_logic_op){cb.logicOpEnable=VK_TRUE;cb.logicOp=logic_op(d->blend->desc.RenderTarget[0].LogicOp);}
     VkDynamicState states[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_BLEND_CONSTANTS,VK_DYNAMIC_STATE_STENCIL_REFERENCE};VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dynamic.dynamicStateCount=4;dynamic.pDynamicStates=states;
     VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};ci.stageCount=stage_count;ci.pStages=stages.data();ci.pVertexInputState=&vertex;ci.pInputAssemblyState=&assembly;ci.pTessellationState=patch_points?&tessellation:nullptr;ci.pViewportState=&viewport;ci.pRasterizationState=&raster;ci.pMultisampleState=&ms;ci.pDepthStencilState=&depth;ci.pColorBlendState=&cb;ci.pDynamicState=&dynamic;ci.layout=d->pipeline_layout;ci.renderPass=pipeline.pass;
     if(!check(d,d->graphics_pipeline(d->device,d->pipeline_cache,&ci,keys.data(),&pipeline.handle)))return false;
     d->pipelines.emplace(key,pipeline);
   } else pipeline=found->second;
   d->current_pipeline=pipeline;d->pipeline_dirty=false;d->pipeline_indexed=indexed;
 }
 std::array<VkDescriptorSet,GraphicsStageCount> sets{};std::array<UINT,GraphicsStageCount> offsets{};
 const UINT set_count=patch_points ? GraphicsStageCount : (gs ? Geometry : Fragment)+1;
 for(UINT stage=0;stage<set_count;stage++)
   if(!stage_descriptors(d,stage,sets[stage],offsets[stage]))return false;
 if(draw_auto)access(d,auto_vb->so_counter,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
 if(args)access(d,args->storage,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
 if(so_active) {
   for(UINT i=0;i<4;i++)if(Resource *so_r=d->so_targets[i]) {
     access(d,so_r->storage,VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT,VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT);
     access(d,so_r->so_counter,VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT,VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_READ_BIT_EXT|VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT);
   }
 }
 UINT vertex_slots=d->vertex_mask&(d->layout?d->layout->slots:0);
 if(draw_auto && d->vertices[0].resource)vertex_slots|=1u;
 for(UINT slots=vertex_slots;slots;slots&=slots-1){auto &v=d->vertices[(UINT)std::countr_zero(slots)];draw_access(d,v.resource->storage,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);}
 if(indexed){if(!d->indices){end_pass(d);error(d,E_INVALIDARG);return false;}draw_access(d,d->indices->storage,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_INDEX_READ_BIT);}
 for(UINT i=0;i<d->target_count;i++)if(d->targets[i])draw_access(d,d->targets[i]->resource->storage,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true,d->targets[i]->level,1,d->targets[i]->layer,d->targets[i]->layers);
 if(d->depth_view)draw_access(d,d->depth_view->resource->storage,VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,true,d->depth_view->level,1,d->depth_view->layer,d->depth_view->layers);
 std::array<VkImageAspectFlags,9> discarded{},cleared{};std::array<VkClearValue,9> clear_values{};bool special=false;UINT att=0;
 for(UINT i=0;i<d->target_count;i++)if(d->targets[i]) {
   Storage &s=d->targets[i]->resource->storage;
   if((s.clear_pending&VK_IMAGE_ASPECT_COLOR_BIT) && s.clear_level==d->targets[i]->level && s.clear_layer==d->targets[i]->layer && s.clear_layers==d->targets[i]->layers) {
     cleared[i]=VK_IMAGE_ASPECT_COLOR_BIT;clear_values[att]=s.clear_value;drop_pending_clear(d,&s);special=true;
   } else {
     discarded[i]=s.discarded&VK_IMAGE_ASPECT_COLOR_BIT;special|=discarded[i]!=0;
   }
   att++;
 }
 if(d->depth_view) {
   Storage &s=d->depth_view->resource->storage;
   if(s.clear_pending && s.clear_level==d->depth_view->level && s.clear_layer==d->depth_view->layer && s.clear_layers==d->depth_view->layers) {
     cleared[8]=s.clear_pending;clear_values[att]=s.clear_value;drop_pending_clear(d,&s);special=true;
   }
   discarded[8]=s.discarded&~cleared[8];special|=discarded[8]!=0;
   att++;
 }
 VkRenderPass pass=pipeline.pass;
 if(special){pass=render_pass(d,formats,d->target_count,d->draw_samples,discarded,cleared);if(!pass)return false;end_pass(d);}
 if(!d->render_pass && !begin_pass(d,pass,views,formats,width,height,d->draw_layers,d->target_count,d->draw_samples,special?clear_values.data():nullptr,special?att:0))return false;
 for(UINT i=0;i<d->target_count;i++)if(d->targets[i])d->targets[i]->resource->storage.discarded=0;
 if(d->depth_view)d->depth_view->resource->storage.discarded=0;
 if(d->bound_pipeline!=pipeline.handle){d->vk.CmdBindPipeline(d->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline.handle);d->bound_pipeline=pipeline.handle;}
 if(!std::equal(sets.begin(),sets.end(),d->bound_sets.begin()) || !std::equal(offsets.begin(),offsets.end(),d->bound_offsets.begin())) {
   d->vk.CmdBindDescriptorSets(d->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,d->pipeline_layout,0,set_count,sets.data(),set_count,offsets.data());
   std::copy(sets.begin(),sets.end(),d->bound_sets.begin());
   std::copy(offsets.begin(),offsets.end(),d->bound_offsets.begin());
 }
 set_dynamic_state(d,vp_count);
 for(UINT slots=vertex_slots;slots;slots&=slots-1){UINT i=(UINT)std::countr_zero(slots);VkBuffer b=d->vertices[i].resource->storage.buffer;VkDeviceSize offset=d->vertices[i].offset;if(d->bound.vertices[i]!=b || d->bound.offsets[i]!=offset){d->vk.CmdBindVertexBuffers(d->cmd,i,1,&b,&offset);d->bound.vertices[i]=b;d->bound.offsets[i]=offset;}}
 for(auto *q:d->active_queries) {
   if(q->vktype==VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT)d->vk.CmdBeginQueryIndexedEXT(d->cmd,q->pool,q->count,0,q->stream);
   else d->vk.CmdBeginQuery(d->cmd,q->pool,q->count,q->vktype==VK_QUERY_TYPE_OCCLUSION?VK_QUERY_CONTROL_PRECISE_BIT:0);
 }
 VkBuffer cnt_bufs[4];
 if(so_active) {
   VkBuffer xfb_bufs[4];
   VkDeviceSize xfb_sizes[4],xfb_offs[4]{};
   for(UINT i=0;i<4;i++) {
     if(Resource *so_r=d->so_targets[i]){xfb_bufs[i]=so_r->storage.buffer;xfb_sizes[i]=so_r->width;cnt_bufs[i]=so_r->so_counter.buffer;}
     else {xfb_bufs[i]=d->dummy_xfb_buffer.buffer;xfb_sizes[i]=256;cnt_bufs[i]=VK_NULL_HANDLE;}
   }
   d->vk.CmdBindTransformFeedbackBuffersEXT(d->cmd,0,4,xfb_bufs,xfb_offs,xfb_sizes);
   d->vk.CmdBeginTransformFeedbackEXT(d->cmd,0,4,cnt_bufs,nullptr);
 }
 bool native_draw=false;
 if(draw_auto) {
   d->vk.CmdDrawIndirectByteCountEXT(d->cmd,1,0,auto_vb->so_counter.buffer,0,d->vertices[0].offset,d->vertices[0].stride);
 } else {
   if(indexed){VkBuffer b=d->indices->storage.buffer;VkIndexType type=d->index_size==2?VK_INDEX_TYPE_UINT16:VK_INDEX_TYPE_UINT32;if(d->bound.index!=b || d->bound.index_offset!=d->index_offset || d->bound.index_type!=type){d->vk.CmdBindIndexBuffer(d->cmd,b,d->index_offset,type);d->bound.index=b;d->bound.index_offset=d->index_offset;d->bound.index_type=type;}}
   bool strip=d->topology==D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
   native_draw=d->draw_triangles && !args && instances==1 && first_instance==0 &&
      (strip || d->topology==D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST) &&
      !gs && !d->shaders[Hull] && !d->shaders[Domain] && d->shaders[Fragment] &&
      !d->depth_view && d->target_count==1 && d->targets[0] && !d->shaders[Fragment]->data->uavs &&
      d->draw_samples==VK_SAMPLE_COUNT_1_BIT;
   if(native_draw)d->draw_triangles(d->cmd,indexed,strip,count,first,bias);
   else if(indexed && args)d->vk.CmdDrawIndexedIndirect(d->cmd,args->storage.buffer,args_offset,1,sizeof(VkDrawIndexedIndirectCommand));
   else if(indexed)d->vk.CmdDrawIndexed(d->cmd,count,instances,first,bias,first_instance);
   else if(args)d->vk.CmdDrawIndirect(d->cmd,args->storage.buffer,args_offset,1,sizeof(VkDrawIndirectCommand));
   else d->vk.CmdDraw(d->cmd,count,instances,first,first_instance);
 }
 if(ReadAcquire(&d->trace_draws))trace_draw(d,native_draw?L"adreno-turnip":L"vulkan",count,instances,indexed);
 if(so_active)d->vk.CmdEndTransformFeedbackEXT(d->cmd,0,4,cnt_bufs,nullptr);
 for(auto *q:d->active_queries) {
   if(q->vktype==VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT)d->vk.CmdEndQueryIndexedEXT(d->cmd,q->pool,q->count,q->stream);
   else d->vk.CmdEndQuery(d->cmd,q->pool,q->count);
   q->count++;
   q->serial=d->next_submit;
 }

 if(d->transient_bytes>=67108864 || d->retired_framebuffers.size()>=400 || d->allocated_descriptor_sets>=1500)return flush(d);
 if(native_draw && indexed && d->active_queries.empty()) {
   for(UINT stage:{Vertex,Fragment})for(UINT slot:d->shaders[stage]->data->textures) {
     View *v=d->textures[stage][slot];
     if(v && v->resource->storage.external)return true;
   }
   d->bound.repeat_indexed=true;
 }
 return true;
}
