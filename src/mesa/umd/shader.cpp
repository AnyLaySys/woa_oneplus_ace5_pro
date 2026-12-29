#include "umd.h"

#include "../signature.h"

static void shader_bind(Shader *out,Shader &entry) {
 out->id=entry.id;
 out->data=entry.data;out->owner=&entry;
 out->has_so=entry.has_so;out->so_passthrough=entry.so_passthrough;out->so_rasterized_stream=entry.so_rasterized_stream;
}
using Signature=std::vector<D3D11_1DDIARG_SIGNATURE_ENTRY2>;
template<class Entry> static Signature copy_signature(const Entry *entries,UINT count) {
 Signature signature;
 if(entries) {
   signature.reserve(count);
   for(UINT i=0;i<count;i++) {
     D3D11_1DDIARG_SIGNATURE_ENTRY2 e{};
     e.SystemValue=entries[i].SystemValue;
     e.Register=entries[i].Register;
     e.Mask=entries[i].Mask;
     e.RegisterComponentType=D3D10_SB_REGISTER_COMPONENT_FLOAT32;
     if constexpr(requires { entries[i].RegisterComponentType; }) {
       if(entries[i].RegisterComponentType)e.RegisterComponentType=entries[i].RegisterComponentType;
     }
     signature.push_back(e);
   }
 }
 return signature;
}
static void append_signature(Signature &signature,UINT reg,UINT mask,UINT sys) {
 for(const auto &entry:signature)if(entry.Register==reg)mask&=~entry.Mask;
 if(!mask)return;
 D3D11_1DDIARG_SIGNATURE_ENTRY2 entry{};
 entry.SystemValue=(D3D10_SB_NAME)sys;
 entry.Register=reg;
 entry.Mask=(UINT8)mask;
 entry.RegisterComponentType=sys>=4 && sys<=10?D3D10_SB_REGISTER_COMPONENT_UINT32:D3D10_SB_REGISTER_COMPONENT_FLOAT32;
 signature.push_back(entry);
}
static void read_geometry_signature(const UINT *code,Signature *inputs,Signature &outputs) {
 UINT total=code[1];
 for(UINT pos=2;pos<total;) {
   UINT token=code[pos],opcode=token&0x7ffu,len=(token>>24)&0x7fu;
   if(opcode==0x35 && pos+1<total)len=code[pos+1];
   if(!len || len>total-pos)break;
   UINT idx=pos+1,end=pos+len;
   pos=end;
   bool input=opcode>=0x5f && opcode<=0x61;
   if(input?!inputs:opcode<0x65 || opcode>0x67)continue;
   while(idx<end && (token&0x80000000u))token=code[idx++];
   if(idx==end)continue;
   UINT operand=code[idx++],type=(operand>>12)&0xffu,dimensions=(operand>>20)&3u,components=operand&3u;
   UINT mask=components==1?1u:components==2 && !(operand&0xcu)?(operand>>4)&0xfu:0xfu;
   if(input?(type!=1 || dimensions!=2):(type!=2 || dimensions!=1))continue;
   UINT extension=operand;
   while(idx<end && (extension&0x80000000u))extension=code[idx++];
   if(dimensions>end-idx || ((operand>>22)&(input?0x3fu:7u)))continue;
   UINT reg=code[idx+dimensions-1];
   idx+=dimensions;
   UINT sys=(input?opcode!=0x5f:opcode!=0x65) && idx<end?code[idx]:0;
   append_signature(input?*inputs:outputs,reg,mask,sys);
 }
}
static bool compile_translated(Device *d,Shader *s,unsigned stage,const vkd3d_shader_dxbc_section_desc *sections,
    UINT section_count,const std::vector<ShaderOutputInfo>& outputs,const StreamOutputDecl *so,bool dual) {
 vkd3d_shader_code dxbc{},spirv{};
 int result=vkd3d_shader_serialize_dxbc(section_count,sections,&dxbc,nullptr);
 if(result<0){error(d,E_FAIL);return false;}
 const vkd3d_shader_compile_option options[]={
   {VKD3D_SHADER_COMPILE_OPTION_TYPED_UAV,VKD3D_SHADER_COMPILE_OPTION_TYPED_UAV_READ_FORMAT_UNKNOWN},
   {VKD3D_SHADER_COMPILE_OPTION_STRIP_DEBUG,1}
 };
 vkd3d_shader_scan_descriptor_info scan{};scan.type=VKD3D_SHADER_STRUCTURE_TYPE_SCAN_DESCRIPTOR_INFO;
 vkd3d_shader_compile_info ci{};ci.type=VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;ci.next=&scan;ci.source=dxbc;ci.source_type=VKD3D_SHADER_SOURCE_DXBC_TPF;ci.target_type=VKD3D_SHADER_TARGET_SPIRV_BINARY;ci.options=options;ci.option_count=std::size(options);ci.log_level=VKD3D_SHADER_LOG_NONE;
 result=vkd3d_shader_scan(&ci,nullptr);
 std::vector<vkd3d_shader_resource_binding> bindings;
 std::vector<vkd3d_shader_uav_counter_binding> counters;
 if(result>=0) {
   size_t count=0;
   for(UINT i=0;i<scan.descriptor_count;i++) {
     const auto &r=scan.descriptors[i];UINT limit=r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_CBV || r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER?16:r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SRV?128:
       r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_UAV && (stage==Compute || (stage==Fragment && d->fragment_uavs))?UavSlots:0;
     if(r.count && (!limit || r.register_index>=limit || r.count>limit-r.register_index || r.count>UINT_MAX-count)){error(d,DXGI_ERROR_UNSUPPORTED);result=-1;break;}
     count+=r.count;
   }
   if(result>=0)bindings.reserve(count);
 }
 if(result>=0)for(UINT i=0;i<scan.descriptor_count;i++) {
   const auto &r=scan.descriptors[i];
   for(UINT n=0;n<r.count;n++) {
     UINT reg=r.register_index+n,binding=0;bool image=r.resource_type!=VKD3D_SHADER_RESOURCE_BUFFER;
     if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_CBV && reg<16){s->data->cb.push_back(reg);binding=reg;}
     else if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER && reg<16){s->data->samplers.push_back(reg);binding=16+reg;}
     else if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SRV && reg<128){s->data->textures.push_back(reg);s->data->texel[reg]=!image;binding=(image?32:160)+reg;}
     else if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_UAV && reg<UavSlots) {
       binding=(image?UavImageBinding:UavBufferBinding)+reg;
       s->data->uavs|=1u<<reg;
       if(!image)s->data->uav_buffers|=1u<<reg;
       if(r.flags&(VKD3D_SHADER_DESCRIPTOR_INFO_FLAG_UAV_READ|VKD3D_SHADER_DESCRIPTOR_INFO_FLAG_UAV_ATOMICS))s->data->uav_reads|=1u<<reg;
       if(r.flags&VKD3D_SHADER_DESCRIPTOR_INFO_FLAG_UAV_COUNTER) {
         s->data->uav_counters|=1u<<reg;
         counters.push_back({r.register_space,reg,VKD3D_SHADER_VISIBILITY_ALL,{stage==Compute?0:stage,UavCounterBinding+reg,1},0});
       }
     }
     else {error(d,DXGI_ERROR_UNSUPPORTED);result=-1;break;}
     vkd3d_shader_resource_binding b{};b.type=r.type;b.register_space=r.register_space;b.register_index=reg;b.shader_visibility=VKD3D_SHADER_VISIBILITY_ALL;
     b.flags=r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER?(VKD3D_SHADER_BINDING_FLAG_IMAGE|VKD3D_SHADER_BINDING_FLAG_BUFFER):image?VKD3D_SHADER_BINDING_FLAG_IMAGE:VKD3D_SHADER_BINDING_FLAG_BUFFER;
     if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_CBV)b.flags=VKD3D_SHADER_BINDING_FLAG_BUFFER;
     b.binding={stage==Compute?0:stage,binding,1};bindings.push_back(b);
   }
 }
 vkd3d_shader_interface_info binding_info{};binding_info.type=VKD3D_SHADER_STRUCTURE_TYPE_INTERFACE_INFO;binding_info.bindings=bindings.data();binding_info.binding_count=(UINT)bindings.size();
 binding_info.uav_counters=counters.data();binding_info.uav_counter_count=(UINT)counters.size();
 vkd3d_shader_spirv_target_info target{};target.type=VKD3D_SHADER_STRUCTURE_TYPE_SPIRV_TARGET_INFO;target.environment=VKD3D_SHADER_SPIRV_ENVIRONMENT_VULKAN_1_1;binding_info.next=&target;ci.next=&binding_info;
 if(result>=0)result=vkd3d_shader_compile(&ci,&spirv,nullptr);
 vkd3d_shader_free_scan_descriptor_info(&scan);
 if(result<0){vkd3d_shader_free_shader_code(&dxbc);error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 std::vector<uint32_t> words((const uint32_t *)spirv.code,(const uint32_t *)spirv.code+spirv.size/4);
 vkd3d_shader_free_shader_code(&spirv);
 if(stage==Vertex || stage==Domain) {
   if(so && so->active())s->spirv=words;
   s->outputs=outputs;
 }
 if(so && so->active()) {
   if(!d->transform_feedback ||
      !Spirv::apply_xfb(words,stage==Geometry,outputs,*so,d->xfb_properties.maxTransformFeedbackBuffers,
                        d->xfb_properties.maxTransformFeedbackStreams,d->xfb_properties.maxTransformFeedbackBufferDataStride)) {
     vkd3d_shader_free_shader_code(&dxbc);error(d,DXGI_ERROR_UNSUPPORTED);return false;
   }
   s->has_so=true;
   s->so_rasterized_stream=so->rasterized_stream;
 }
 if(stage==Geometry && !Spirv::expand_geometry(words,d->properties.limits.maxGeometryOutputVertices,d->properties.limits.maxGeometryShaderInvocations)) {
   vkd3d_shader_free_shader_code(&dxbc);error(d,DXGI_ERROR_UNSUPPORTED);return false;
 }
 s->code.words=std::move(words);
 if(dual) {
   target.dual_source_blending=true;spirv={};
   result=vkd3d_shader_compile(&ci,&spirv,nullptr);
   if(result>=0) {
     const auto *begin=static_cast<const uint32_t *>(spirv.code);
     s->dual_code.words.assign(begin,begin+spirv.size/sizeof(uint32_t));
   }
   vkd3d_shader_free_shader_code(&spirv);
 }
 vkd3d_shader_free_shader_code(&dxbc);
 if(result<0){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 for(auto *slots:{&s->data->cb,&s->data->samplers,&s->data->textures}){std::sort(slots->begin(),slots->end());slots->erase(std::unique(slots->begin(),slots->end()),slots->end());}
 for(UINT slot:s->data->cb)s->data->cb_mask|=1u<<slot;
 for(UINT slot:s->data->samplers)s->data->sampler_mask|=1u<<slot;
 for(UINT slot:s->data->textures)s->data->texture_mask[slot/64]|=1ull<<(slot%64);
 return true;
}

bool shader_compatibility_code(Device *d,Shader& owner,unsigned stage) {
 if(!owner.native_program || !owner.code.words.empty())return true;
 const uint32_t tags[]={0x4e475349,0x4e47534f,owner.native_code_tag};
 vkd3d_shader_dxbc_section_desc sections[3]{};
 for(unsigned i=0;i<3;i++) {
   const auto& part=owner.native_sections[i];
   sections[i]={tags[i],{owner.key->bytes.data()+part.first,part.second}};
 }
 Shader translated;
 ShaderData data;
 translated.data=&data;
 if(!compile_translated(d,&translated,stage,sections,3,owner.outputs,nullptr,owner.native_program->secondary!=0))return false;
 owner.code=std::move(translated.code);
 owner.dual_code=std::move(translated.dual_code);
 *owner.data=std::move(data);
 d->descriptor_dirty[stage]=true;
 return true;
}

static bool basic_ui_shader(std::span<const uint32_t> tokens,const a830::ShaderProgram& p) {
 using Op=a830::dxbc::Opcode;
 if(p.constantVectors>64 || p.lengths[1] || p.secondary || p.stencilOnly || p.linear || p.flatMask ||
    p.fragXY || p.textureSlot || p.texelPair || p.twoTextures || p.inputCount>2 ||
    (p.stage==a830::Stage::vertex && p.inputMask!=1 && p.inputMask!=3) ||
    (p.stage==a830::Stage::pixel && p.inputMask>15))return false;
 for(unsigned i=2;i<p.varyings.size();++i)if(p.varyings[i])return false;
 for(size_t i=2;i<tokens.size();) {
   unsigned length=(tokens[i]>>24)&127;
   if(!length || length>tokens.size()-i)return false;
   switch(Op(tokens[i]&0x7ff)) {
   case Op::add:case Op::dp2:case Op::dp3:case Op::dp4:case Op::mad:case Op::min:case Op::max:
   case Op::mov:case Op::mul:case Op::ret:case Op::sample:case Op::resource:case Op::sampler:
   case Op::input:case Op::pixelInput:case Op::output:case Op::systemOutput:case Op::temps:case Op::flags:break;
   case Op::constantBuffer:if(tokens[i]&0xfff800)return false;break;
   default:return false;
   }
   i+=length;
 }
 return true;
}
static bool compile_shader(Device *d,Shader *s,const UINT *code,unsigned stage,const StreamOutputDecl *so,
                           Signature in_entries,Signature out_entries,std::vector<uint32_t> patch) {
 if(stage==Geometry || (stage!=Fragment && so && so->active())) {
   read_geometry_signature(code,stage==Geometry?&in_entries:nullptr,out_entries);
   if(so)for(const auto &entry:so->entries)if(entry.reg!=~0u)
     append_signature(out_entries,entry.reg,entry.mask&0xfu,0);
 }
 auto input=A830Signature(in_entries.data(),(UINT)in_entries.size(),stage==1,false);
 auto output=A830Signature(out_entries.data(),(UINT)out_entries.size(),stage==1,true);
 std::vector<ShaderOutputInfo> outputs;
 if(!out_entries.empty() && (stage==Vertex || stage==Domain || stage==Geometry)) {
   outputs.reserve(out_entries.size());
   for(const auto &e:out_entries)
     outputs.push_back({e.Register,(uint32_t)e.SystemValue,e.Mask});
 }
 std::string so_key;
 if(so && so->active()) {
   so_key.append((const char *)&so->rasterized_stream,sizeof(so->rasterized_stream));
   so_key.append((const char *)so->strides.data(),sizeof(so->strides));
   if(!so->entries.empty())so_key.append((const char *)so->entries.data(),so->entries.size()*sizeof(StreamOutputEntry));
 }
 UINT input_size=(UINT)input.size(),output_size=(UINT)output.size();
 bool dual=stage==Fragment && out_entries.size()==2 && std::any_of(out_entries.begin(),out_entries.end(),[](const auto &e){return e.Register==1 && (!e.SystemValue || e.SystemValue==64);});
 ShaderLookup lookup{{std::string_view((const char *)code,(size_t)code[1]*4),std::string_view((const char *)&stage,sizeof(stage)),std::string_view((const char *)&input_size,sizeof(input_size)),std::string_view((const char *)input.data(),input.size()*4),std::string_view((const char *)&output_size,sizeof(output_size)),std::string_view((const char *)output.data(),output.size()*4),std::string_view((const char *)&dual,sizeof(dual)),{},{}}};
 if(!patch.empty())lookup.parts[7]=std::string_view((const char *)patch.data(),patch.size()*4);
 if(!so_key.empty())lookup.parts[8]=so_key;
 lookup.digest=lookup.hash();auto cached=d->shader_cache.find(lookup);
 if(cached!=d->shader_cache.end()) {
   auto &entry=cached->second;
   if(!entry.references){if(entry.previous)entry.previous->next=entry.next;else d->evictable=entry.next;if(entry.next)entry.next->previous=entry.previous;entry.previous=entry.next=nullptr;}
   entry.references++;shader_bind(s,entry);return true;
 }
 s->owned_data=std::make_unique<ShaderData>();s->data=s->owned_data.get();
 uint32_t code_tag=((code[0]>>4)&0xfu)>=5?0x58454853u:0x52444853u;
 vkd3d_shader_dxbc_section_desc sections[]={
   {0x4e475349,{input.data(),input.size()*4}},{0x4e47534f,{output.data(),output.size()*4}},
   {code_tag,{code,(size_t)code[1]*4}},{0x47534350,{patch.data(),patch.size()*4}}
 };
 bool native_eligible=d->allocation_handle && (stage==Vertex || stage==Fragment) &&
     (code[0]>>16)==(stage==Vertex?1u:0u) && (!so || !so->active()) &&
     std::all_of(out_entries.begin(),out_entries.end(),[stage](const auto& e){
         return (stage==Vertex || e.RegisterComponentType==D3D10_SB_REGISTER_COMPONENT_FLOAT32) &&
                (!e.SystemValue || (stage==Vertex ? e.SystemValue==1 : e.SystemValue==64));
     });
 a830::ShaderProgram native;
 if(native_eligible && a830::compileShader({code,code[1]},native) && dual==bool(native.secondary) &&
    (!d->basic_ui || basic_ui_shader({code,code[1]},native)) &&
    std::all_of(in_entries.begin(),in_entries.end(),[stage,&native](const auto& e){
      if(stage==Vertex)return !e.SystemValue || (e.SystemValue==D3D10_SB_NAME_VERTEX_ID && e.Register<native.inputs.size() && e.Register*4==native.vertexIdReg);
      if(e.RegisterComponentType!=D3D10_SB_REGISTER_COMPONENT_FLOAT32 && !native.texelPair)return false;
      return !e.SystemValue || (stage==Fragment && e.SystemValue==D3D10_SB_NAME_POSITION &&
             (native.fragXY || e.Register>=native.inputs.size() || !(native.inputs[e.Register]&e.Mask)));
    })) {
   s->native_program=std::make_unique<a830::ShaderProgram>(std::move(native));
   s->native_code_tag=code_tag;
   for(UINT i=0;i<s->native_program->lengths.size();++i)if(s->native_program->lengths[i]){
     s->data->cb.push_back(i);s->data->cb_mask|=1u<<i;
   }
   if(s->native_program->texelPair){
     s->data->textures={0,1};s->data->texel[0]=true;s->data->texture_mask[0]=3;
   }
   if(s->native_program->samplesTexture){
     UINT slot=s->native_program->textureSlot;
     s->data->samplers={slot};s->data->sampler_mask=1u<<slot;
     s->data->textures={slot};s->data->texture_mask[0]=1ull<<slot;
     if(s->native_program->twoTextures){
       s->data->textures.push_back(1);s->data->texture_mask[0]=3;
       s->data->samplers.push_back(1);s->data->sampler_mask=3;
     }
   }
   s->outputs=std::move(outputs);
 } else if(!compile_translated(d,s,stage,sections,patch.empty()?3u:4u,outputs,so,dual))return false;
 if(d->shader_cache.size()>=512 && d->evictable) {
   Shader *old=d->evictable;d->evictable=old->next;if(d->evictable)d->evictable->previous=nullptr;
   if(old->compute) {
     if((d->recording || any_submitted(d)) && begin(d))d->retired_pipelines.push_back(old->compute);
     else d->vk.DestroyPipeline(d->device,old->compute,nullptr);
   }
   release_native_binary(d,*old);
   d->shader_cache.erase(*old->key);
 }
 ShaderKey key{{},lookup.digest};size_t bytes=0;for(auto part:lookup.parts)bytes+=part.size();key.bytes.reserve(bytes);
 for(unsigned i=0;i<lookup.parts.size();++i) {
   auto part=lookup.parts[i];
   if(s->native_program && (i==0 || i==3 || i==5)) {
     auto index=i==0?2:i==3?0:1;
     s->native_sections[index]={unsigned(key.bytes.size()),unsigned(part.size())};
   }
   key.bytes.append(part);
 }
 s->id=d->next_shader++;s->references=1;auto entry=d->shader_cache.emplace(std::move(key),std::move(*s));entry.first->second.key=&entry.first->first;shader_bind(s,entry.first->second);return true;
}
bool shader_create_so_passthrough(Device *d,Shader *s,const StreamOutputDecl &so) {
 if(!d->transform_feedback || !so.active()){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 s->id=d->next_shader++;
 s->has_so=true;s->so_passthrough=true;s->so_rasterized_stream=so.rasterized_stream;
 s->so_decl=std::make_unique<StreamOutputDecl>(so);
 return true;
}
ShaderBytecode *shader_xfb_code(Device *d,Shader *base,Shader *so_shader) {
 if(!base || !base->owner || !so_shader || !so_shader->so_decl){error(d,DXGI_ERROR_UNSUPPORTED);return nullptr;}
 uint64_t key=(base->id<<32)|(so_shader->id&0xffffffffull);
 auto found=d->so_shaders.find(key);
 if(found!=d->so_shaders.end())return &found->second;
 std::vector<uint32_t> words=base->owner->spirv.empty()?base->owner->code.words:base->owner->spirv;
 if(!Spirv::apply_xfb(words,false,base->owner->outputs,*so_shader->so_decl,
                      d->xfb_properties.maxTransformFeedbackBuffers,
                      d->xfb_properties.maxTransformFeedbackStreams,
                      d->xfb_properties.maxTransformFeedbackBufferDataStride)) {
   error(d,DXGI_ERROR_UNSUPPORTED);return nullptr;
 }
 return &d->so_shaders.emplace(key,ShaderBytecode{std::move(words)}).first->second;
}
void shader_release(Device *d,Shader *s) {
 if(s->owner && !--s->owner->references){auto entry=s->owner;entry->previous=nullptr;entry->next=d->evictable;if(d->evictable)d->evictable->previous=entry;d->evictable=entry;}
}
template<class IO> bool shader_create(Device *d,Shader *s,const UINT *code,const IO *io,unsigned stage,const StreamOutputDecl *so) {
 if(!code || code[1]<2 || code[1]>1048576){error(d,E_INVALIDARG);return false;}
 auto in_entries=copy_signature(io?io->pInputSignature:nullptr,io?io->NumInputSignatureEntries:0);
 auto out_entries=copy_signature(io?io->pOutputSignature:nullptr,io?io->NumOutputSignatureEntries:0);
 std::vector<uint32_t> patch;
 if constexpr(std::is_same_v<IO,D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES>) {
   patch=A830Signature(io?io->pPatchConstantSignature:nullptr,io?io->NumPatchConstantSignatureEntries:0,false,stage==Hull);
 }
 return compile_shader(d,s,code,stage,so,std::move(in_entries),std::move(out_entries),std::move(patch));
}
template bool shader_create(Device *,Shader *,const UINT *,const D3D10DDIARG_STAGE_IO_SIGNATURES *,unsigned,const StreamOutputDecl *);
template bool shader_create(Device *,Shader *,const UINT *,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *,unsigned,const StreamOutputDecl *);
template bool shader_create(Device *,Shader *,const UINT *,const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *,unsigned,const StreamOutputDecl *);
