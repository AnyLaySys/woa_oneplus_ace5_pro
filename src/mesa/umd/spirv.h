#pragma once
#include <spirv/unified1/spirv.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <unordered_map>
#include <vector>

struct ShaderOutputInfo {
 uint32_t reg = 0;
 uint32_t sys = 0;
 uint8_t mask = 0;
};

struct StreamOutputEntry {
 uint32_t stream = 0;
 uint32_t slot = 0;
 uint32_t reg = 0;
 uint8_t mask = 0;
};

struct StreamOutputDecl {
 std::vector<StreamOutputEntry> entries;
 std::array<uint32_t,4> strides{};
 uint32_t rasterized_stream = 0;
 bool active() const { return !entries.empty(); }
};

namespace Spirv {

struct Instruction {
 uint16_t op = 0;
 std::vector<uint32_t> words;
};

struct Module {
 std::array<uint32_t,5> header{};
 std::vector<Instruction> caps, exts, imports, memory, entry_points, exec_modes, annotations, globals, functions;
 uint32_t bound = 1;

 bool parse(std::span<const uint32_t> src) {
   if(src.size()<5 || src[0]!=SpvMagicNumber)return false;
   memcpy(header.data(),src.data(),20);
   bound=header[3];
   size_t pos=5;
   bool in_functions=false;
   while(pos<src.size()) {
     uint32_t w0=src[pos];
     uint32_t count=w0>>16;
     uint16_t op=(uint16_t)(w0&0xffffu);
     if(!count || pos+count>src.size())return false;
     Instruction ins{op,{src.begin()+pos,src.begin()+pos+count}};
     pos+=count;
     if(op==SpvOpLine || op==SpvOpNoLine)continue;
     if(in_functions || op==SpvOpFunction){in_functions=true;functions.push_back(std::move(ins));continue;}
     switch(op) {
     case SpvOpCapability: caps.push_back(std::move(ins)); break;
     case SpvOpExtension: exts.push_back(std::move(ins)); break;
     case SpvOpExtInstImport: imports.push_back(std::move(ins)); break;
     case SpvOpMemoryModel: memory.push_back(std::move(ins)); break;
     case SpvOpEntryPoint: entry_points.push_back(std::move(ins)); break;
     case SpvOpExecutionMode:
     case SpvOpExecutionModeId: exec_modes.push_back(std::move(ins)); break;
     case SpvOpSourceContinued: case SpvOpSource: case SpvOpSourceExtension:
     case SpvOpName: case SpvOpMemberName: case SpvOpString:
     case SpvOpModuleProcessed: break;
     case SpvOpDecorate: case SpvOpMemberDecorate: case SpvOpDecorationGroup:
     case SpvOpGroupDecorate: case SpvOpGroupMemberDecorate: case SpvOpDecorateId:
     case SpvOpDecorateString: case SpvOpMemberDecorateString:
       annotations.push_back(std::move(ins)); break;
     default: globals.push_back(std::move(ins)); break;
     }
   }
   return !entry_points.empty();
 }

 std::vector<uint32_t> serialize() const {
   std::vector<uint32_t> out;
   size_t total=5;
   const auto sections={&caps,&exts,&imports,&memory,&entry_points,&exec_modes,&annotations,&globals,&functions};
   for(const auto *v:sections)for(const auto &i:*v)total+=i.words.size();
   out.reserve(total);
   out.insert(out.end(),header.begin(),header.end());
   out[3]=bound;
   for(const auto *v:sections)
     for(const auto &i:*v)out.insert(out.end(),i.words.begin(),i.words.end());
   return out;
 }

 uint32_t alloc_id() { return bound++; }

 static Instruction make(uint16_t op,std::initializer_list<uint32_t> args={}) {
   Instruction ins{op,{}};
   ins.words.reserve(1+args.size());
   ins.words.push_back((((uint32_t)(1+args.size()))<<16)|op);
   ins.words.insert(ins.words.end(),args.begin(),args.end());
   return ins;
 }

 void ensure_capability(uint32_t cap) {
   for(const auto &i:caps)if(i.words.size()>=2 && i.words[1]==cap)return;
   caps.push_back(make(SpvOpCapability,{cap}));
 }

 void ensure_exec_mode(uint32_t entry,uint32_t mode) {
   for(const auto &i:exec_modes)if(i.op==SpvOpExecutionMode && i.words.size()>=3 && i.words[1]==entry && i.words[2]==mode)return;
   exec_modes.push_back(make(SpvOpExecutionMode,{entry,mode}));
 }

 void add_entry_interface(uint32_t var_id) {
   auto &ep=entry_points[0];
   ep.words.push_back(var_id);
   ep.words[0]=((uint32_t)ep.words.size()<<16)|SpvOpEntryPoint;
 }

 uint32_t entry_id() const { return entry_points[0].words[2]; }
};

struct TypeTable {
 uint32_t void_t = 0, bool_t = 0, u32_t = 0, i32_t = 0, f32_t = 0, fn_void_t = 0;
 std::unordered_map<uint32_t,Instruction> defs;
 std::unordered_map<uint64_t,uint32_t> ptr_types; // ((uint64_t)storage<<32)|pointee -> id
 std::unordered_map<uint64_t,uint32_t> vec_types; // ((uint64_t)elem<<32)|count -> id
 std::unordered_map<uint64_t,uint32_t> u32_consts;

 void scan(const Module &m) {
   for(const auto &i:m.globals) {
     switch(i.op) {
     case SpvOpTypeVoid: void_t=i.words[1]; defs[i.words[1]]=i; break;
     case SpvOpTypeBool: bool_t=i.words[1]; defs[i.words[1]]=i; break;
     case SpvOpTypeInt:
       defs[i.words[1]]=i;
       if(i.words[2]==32 && i.words[3]==0)u32_t=i.words[1];
       if(i.words[2]==32 && i.words[3]==1)i32_t=i.words[1];
       break;
     case SpvOpTypeFloat:
       defs[i.words[1]]=i;
       if(i.words[2]==32)f32_t=i.words[1];
       break;
     case SpvOpTypeVector:
       defs[i.words[1]]=i;
       vec_types[((uint64_t)i.words[2]<<32)|i.words[3]]=i.words[1];
       break;
     case SpvOpTypeArray:
     case SpvOpTypeStruct:
     case SpvOpTypeMatrix:
       defs[i.words[1]]=i;
       break;
     case SpvOpTypePointer:
       defs[i.words[1]]=i;
       ptr_types[((uint64_t)i.words[2]<<32)|i.words[3]]=i.words[1];
       break;
     case SpvOpTypeFunction:
       defs[i.words[1]]=i;
       if(i.words.size()==3 && i.words[2]==void_t)fn_void_t=i.words[1];
       break;
     case SpvOpConstant:
       if(i.words.size()==4 && i.words[1]==u32_t)u32_consts[i.words[3]]=i.words[2];
       break;
     default: break;
     }
   }
 }

 uint32_t get_void(Module &m) {
   if(!void_t){void_t=m.alloc_id();auto ins=Module::make(SpvOpTypeVoid,{void_t});defs[void_t]=ins;m.globals.push_back(std::move(ins));}
   return void_t;
 }
 uint32_t get_bool(Module &m) {
   if(!bool_t){bool_t=m.alloc_id();auto ins=Module::make(SpvOpTypeBool,{bool_t});defs[bool_t]=ins;m.globals.push_back(std::move(ins));}
   return bool_t;
 }
 uint32_t get_u32(Module &m) {
   if(!u32_t){u32_t=m.alloc_id();auto ins=Module::make(SpvOpTypeInt,{u32_t,32,0});defs[u32_t]=ins;m.globals.push_back(std::move(ins));}
   return u32_t;
 }
 uint32_t get_i32(Module &m) {
   if(!i32_t){i32_t=m.alloc_id();auto ins=Module::make(SpvOpTypeInt,{i32_t,32,1});defs[i32_t]=ins;m.globals.push_back(std::move(ins));}
   return i32_t;
 }
 uint32_t get_fn_void(Module &m) {
   if(!fn_void_t){uint32_t v=get_void(m);fn_void_t=m.alloc_id();auto ins=Module::make(SpvOpTypeFunction,{fn_void_t,v});defs[fn_void_t]=ins;m.globals.push_back(std::move(ins));}
   return fn_void_t;
 }
 uint32_t get_vec(Module &m,uint32_t elem,uint32_t count) {
   if(count==1)return elem;
   uint64_t k=((uint64_t)elem<<32)|count;
   auto it=vec_types.find(k);if(it!=vec_types.end())return it->second;
   uint32_t id=m.alloc_id();
   auto ins=Module::make(SpvOpTypeVector,{id,elem,count});
   defs[id]=ins;vec_types[k]=id;m.globals.push_back(std::move(ins));
   return id;
 }
 uint32_t get_ptr(Module &m,uint32_t storage,uint32_t pointee) {
   uint64_t k=((uint64_t)storage<<32)|pointee;
   auto it=ptr_types.find(k);if(it!=ptr_types.end())return it->second;
   uint32_t id=m.alloc_id();
   auto ins=Module::make(SpvOpTypePointer,{id,storage,pointee});
   defs[id]=ins;ptr_types[k]=id;m.globals.push_back(std::move(ins));
   return id;
 }
 uint32_t get_u32_const(Module &m,uint32_t value) {
   uint32_t t=get_u32(m);
   auto it=u32_consts.find(value);if(it!=u32_consts.end())return it->second;
   uint32_t id=m.alloc_id();
   m.globals.push_back(Module::make(SpvOpConstant,{t,id,value}));
   u32_consts[value]=id;
   return id;
 }
};

struct OutputVar {
 uint32_t id = 0;
 uint32_t pointee_type = 0;
 uint32_t elem_type = 0;
 uint32_t comp_count = 0;
 bool is_array = false;
 uint32_t location = ~0u;
 uint32_t component = 0;
 uint32_t builtin = ~0u;
};

inline std::vector<OutputVar> collect_outputs(const Module &m,const TypeTable &types,uint32_t &max_location) {
 std::vector<OutputVar> vars;
 std::unordered_map<uint32_t,size_t> by_id;
 max_location=0;
 for(const auto &i:m.globals) {
   if(i.op!=SpvOpVariable || i.words.size()<4 || i.words[3]!=SpvStorageClassOutput)continue;
   auto pt=types.defs.find(i.words[1]);if(pt==types.defs.end() || pt->second.op!=SpvOpTypePointer)continue;
   uint32_t pointee=pt->second.words[3];
   OutputVar v{i.words[2],pointee};
   auto dt=types.defs.find(pointee);
   if(dt!=types.defs.end()) {
     if(dt->second.op==SpvOpTypeVector){v.elem_type=dt->second.words[2];v.comp_count=dt->second.words[3];}
     else if(dt->second.op==SpvOpTypeFloat || dt->second.op==SpvOpTypeInt){v.elem_type=pointee;v.comp_count=1;}
     else if(dt->second.op==SpvOpTypeArray){v.elem_type=dt->second.words[2];v.is_array=true;}
   }
   by_id[v.id]=vars.size();
   vars.push_back(v);
 }
 for(const auto &i:m.annotations) {
   if(i.op!=SpvOpDecorate || i.words.size()<4)continue;
   auto it=by_id.find(i.words[1]);if(it==by_id.end())continue;
   auto &v=vars[it->second];
   if(i.words[2]==SpvDecorationLocation){v.location=i.words[3];max_location=std::max(max_location,v.location+1);}
   else if(i.words[2]==SpvDecorationComponent)v.component=i.words[3];
   else if(i.words[2]==SpvDecorationBuiltIn)v.builtin=i.words[3];
 }
 return vars;
}

inline bool apply_xfb(std::vector<uint32_t> &words,bool geometry,std::span<const ShaderOutputInfo> outputs,
                      const StreamOutputDecl &so,uint32_t max_buffers,uint32_t max_streams,uint32_t max_stride) {
 if(!so.active())return true;
 Module m;
 if(!m.parse(words))return false;
 TypeTable types;types.scan(m);
 uint32_t max_location=0;
 auto out_vars=collect_outputs(m,types,max_location);

 std::array<uint32_t,4> offsets{};
 std::array<uint32_t,4> strides=so.strides;
 for(const auto &e:so.entries) {
   if(e.slot>=max_buffers || e.stream>=max_streams)return false;
   if(e.stream>0 && !geometry)return false;
   uint32_t cnt=(uint32_t)std::popcount((unsigned)(e.mask&0xfu));
   offsets[e.slot]+=cnt*4;
 }
 for(uint32_t s=0;s<4;s++) {
   if(!strides[s])strides[s]=offsets[s];
   if(strides[s]>max_stride || (strides[s]&3) || offsets[s]>strides[s])return false;
 }

 // Count how many SO entries reference each OutputVar
 auto find_var=[&](uint32_t reg,uint8_t mask) -> const OutputVar * {
   uint32_t sys=0;
   for(const auto &o:outputs)if(o.reg==reg && (o.mask&mask)){sys=o.sys;break;}
   uint32_t want_builtin=~0u;
   if(sys==1)want_builtin=SpvBuiltInPosition;
   else if(sys==2)want_builtin=SpvBuiltInClipDistance;
   else if(sys==3)want_builtin=SpvBuiltInCullDistance;
   else if(sys==4)want_builtin=SpvBuiltInLayer;
   else if(sys==5)want_builtin=SpvBuiltInViewportIndex;
   uint32_t start=(uint32_t)std::countr_zero((unsigned)(mask&0xfu));
   for(const auto &v:out_vars) {
     if(want_builtin!=~0u) {
       if(v.builtin==want_builtin)return &v;
     } else if(v.location==reg && start>=v.component && (!v.comp_count || start<v.component+v.comp_count)) {
       return &v;
     }
   }
   return nullptr;
 };

 std::unordered_map<uint32_t,uint32_t> ref_count;
 for(const auto &e:so.entries) {
   if(e.reg==~0u || !(e.mask&0xfu))continue;
   const OutputVar *v=find_var(e.reg,e.mask);
   if(!v)return false;
   ref_count[v->id]++;
 }

 struct CopyStep {
   uint32_t src_var,src_type,src_elem,src_comps;
   bool src_array;
   uint32_t start_comp,count;
   uint32_t dst_var,dst_type;
 };
 std::vector<CopyStep> copies;
 offsets={};
 bool multi_stream=false;
 for(const auto &e:so.entries) {
   uint32_t mask=e.mask&0xfu;
   uint32_t cnt=(uint32_t)std::popcount(mask);
   if(!cnt)continue;
   uint32_t byte_off=offsets[e.slot];
   offsets[e.slot]+=cnt*4;
   if(e.reg==~0u)continue;
   if(e.stream>0)multi_stream=true;
   uint32_t start=(uint32_t)std::countr_zero(mask);
   if(((mask>>start)&((1u<<cnt)-1u))!=((1u<<cnt)-1u))return false;
   const OutputVar *v=find_var(e.reg,e.mask);
   if(!v || !v->elem_type)return false;
   uint32_t rel_start=v->is_array?start:(start-v->component);
   bool direct=!v->is_array && rel_start==0 && cnt==v->comp_count && ref_count[v->id]==1;
   uint32_t target_id=v->id;
   if(!direct) {
     uint32_t dst_type=types.get_vec(m,v->elem_type,cnt);
     uint32_t dst_ptr=types.get_ptr(m,SpvStorageClassOutput,dst_type);
     target_id=m.alloc_id();
     m.globals.push_back(Module::make(SpvOpVariable,{dst_ptr,target_id,SpvStorageClassOutput}));
     m.add_entry_interface(target_id);
     m.annotations.push_back(Module::make(SpvOpDecorate,{target_id,SpvDecorationLocation,max_location++}));
     copies.push_back({v->id,v->pointee_type,v->elem_type,v->comp_count,v->is_array,rel_start,cnt,target_id,dst_type});
   }
   m.annotations.push_back(Module::make(SpvOpDecorate,{target_id,SpvDecorationXfbBuffer,e.slot}));
   m.annotations.push_back(Module::make(SpvOpDecorate,{target_id,SpvDecorationXfbStride,strides[e.slot]}));
   m.annotations.push_back(Module::make(SpvOpDecorate,{target_id,SpvDecorationOffset,byte_off}));
   if(geometry)m.annotations.push_back(Module::make(SpvOpDecorate,{target_id,SpvDecorationStream,e.stream}));
 }

 m.ensure_capability(SpvCapabilityTransformFeedback);
 if(multi_stream)m.ensure_capability(SpvCapabilityGeometryStreams);
 m.ensure_exec_mode(m.entry_id(),SpvExecutionModeXfb);

 if(!copies.empty()) {
   uint32_t void_t=types.get_void(m),fn_t=types.get_fn_void(m);
   uint32_t copy_fn=m.alloc_id(),entry_lbl=m.alloc_id();
   std::vector<Instruction> helper;
   helper.push_back(Module::make(SpvOpFunction,{void_t,copy_fn,SpvFunctionControlMaskNone,fn_t}));
   helper.push_back(Module::make(SpvOpLabel,{entry_lbl}));
   for(const auto &c:copies) {
     uint32_t loaded=m.alloc_id();
     helper.push_back(Module::make(SpvOpLoad,{c.src_type,loaded,c.src_var}));
     uint32_t out_val=loaded;
     if(c.src_array) {
       if(c.count==1) {
         out_val=m.alloc_id();
         helper.push_back(Module::make(SpvOpCompositeExtract,{c.src_elem,out_val,loaded,c.start_comp}));
       } else {
         std::vector<uint32_t> comps;
         for(uint32_t k=0;k<c.count;k++) {
           uint32_t cid=m.alloc_id();
           helper.push_back(Module::make(SpvOpCompositeExtract,{c.src_elem,cid,loaded,c.start_comp+k}));
           comps.push_back(cid);
         }
         out_val=m.alloc_id();
         Instruction cc{SpvOpCompositeConstruct,{0,c.dst_type,out_val}};
         cc.words.insert(cc.words.end(),comps.begin(),comps.end());
         cc.words[0]=((uint32_t)cc.words.size()<<16)|SpvOpCompositeConstruct;
         helper.push_back(std::move(cc));
       }
     } else if(c.src_comps==1) {
       out_val=loaded;
     } else if(c.count==1) {
       out_val=m.alloc_id();
       helper.push_back(Module::make(SpvOpCompositeExtract,{c.src_elem,out_val,loaded,c.start_comp}));
     } else if(c.start_comp!=0 || c.count!=c.src_comps) {
       out_val=m.alloc_id();
       Instruction sh{SpvOpVectorShuffle,{0,c.dst_type,out_val,loaded,loaded}};
       for(uint32_t k=0;k<c.count;k++)sh.words.push_back(c.start_comp+k);
       sh.words[0]=((uint32_t)sh.words.size()<<16)|SpvOpVectorShuffle;
       helper.push_back(std::move(sh));
     }
     helper.push_back(Module::make(SpvOpStore,{c.dst_var,out_val}));
   }
   helper.push_back(Module::make(SpvOpReturn));
   helper.push_back(Module::make(SpvOpFunctionEnd));

   std::vector<Instruction> rewritten;
   rewritten.reserve(m.functions.size()+helper.size()+8);
   uint32_t current_fn=0;
   for(auto &ins:m.functions) {
     if(ins.op==SpvOpFunction)current_fn=ins.words[2];
     if(geometry && (ins.op==SpvOpEmitVertex || ins.op==SpvOpEmitStreamVertex)) {
       rewritten.push_back(Module::make(SpvOpFunctionCall,{void_t,m.alloc_id(),copy_fn}));
     } else if(!geometry && current_fn==m.entry_id() && ins.op==SpvOpReturn) {
       rewritten.push_back(Module::make(SpvOpFunctionCall,{void_t,m.alloc_id(),copy_fn}));
     }
     rewritten.push_back(std::move(ins));
   }
   rewritten.insert(rewritten.end(),std::make_move_iterator(helper.begin()),std::make_move_iterator(helper.end()));
   m.functions=std::move(rewritten);
 }

 words=m.serialize();
 return true;
}

inline bool expand_geometry(std::vector<uint32_t> &words,uint32_t max_vertices,uint32_t max_invocations) {
 if(!max_vertices || !max_invocations)return false;
 Module m;
 if(!m.parse(words))return false;
 uint32_t entry=m.entry_id();
 uint32_t out_vertices=0,invocations=1,out_topo=0;
 size_t out_vertices_idx=SIZE_MAX,invocations_idx=SIZE_MAX;
 for(size_t i=0;i<m.exec_modes.size();i++) {
   const auto &ins=m.exec_modes[i];
   if(ins.op!=SpvOpExecutionMode || ins.words.size()<3 || ins.words[1]!=entry)continue;
   if(ins.words[2]==SpvExecutionModeOutputVertices && ins.words.size()>=4){out_vertices=ins.words[3];out_vertices_idx=i;}
   else if(ins.words[2]==SpvExecutionModeInvocations && ins.words.size()>=4){invocations=std::max(1u,ins.words[3]);invocations_idx=i;}
   else if(ins.words[2]==SpvExecutionModeOutputPoints || ins.words[2]==SpvExecutionModeOutputLineStrip || ins.words[2]==SpvExecutionModeOutputTriangleStrip)out_topo=ins.words[2];
 }
 if(out_vertices<=max_vertices)return true;
 if(!out_topo || max_vertices<6)return false;

 uint32_t step=out_topo==SpvExecutionModeOutputPoints?max_vertices:
               out_topo==SpvExecutionModeOutputLineStrip?(max_vertices-1):(max_vertices-4);
 uint32_t chunks=(out_vertices+step-1)/step;
 if(!chunks || invocations>max_invocations/chunks)return false;
 uint32_t total_invocations=invocations*chunks;

 m.exec_modes[out_vertices_idx].words[3]=max_vertices;
 if(invocations_idx!=SIZE_MAX)m.exec_modes[invocations_idx].words[3]=total_invocations;
 else m.exec_modes.push_back(Module::make(SpvOpExecutionMode,{entry,SpvExecutionModeInvocations,total_invocations}));

 TypeTable types;types.scan(m);
 uint32_t void_t=types.get_void(m),bool_t=types.get_bool(m),u32_t=types.get_u32(m),i32_t=types.get_i32(m),fn_t=types.get_fn_void(m);

 // Find existing InvocationId input variable, or create one
 uint32_t inv_var=0,inv_val_type=0;
 bool had_inv_var=false;
 for(const auto &i:m.annotations) {
   if(i.op==SpvOpDecorate && i.words.size()>=4 && i.words[2]==SpvDecorationBuiltIn && i.words[3]==SpvBuiltInInvocationId) {
     inv_var=i.words[1];had_inv_var=true;break;
   }
 }
 if(had_inv_var) {
   for(const auto &i:m.globals)if(i.op==SpvOpVariable && i.words[2]==inv_var) {
     auto pt=types.defs.find(i.words[1]);if(pt!=types.defs.end())inv_val_type=pt->second.words[3];
     break;
   }
   if(!inv_val_type)return false;
 } else {
   inv_val_type=i32_t;
   uint32_t ptr_in=types.get_ptr(m,SpvStorageClassInput,i32_t);
   inv_var=m.alloc_id();
   m.globals.push_back(Module::make(SpvOpVariable,{ptr_in,inv_var,SpvStorageClassInput}));
   m.annotations.push_back(Module::make(SpvOpDecorate,{inv_var,SpvDecorationBuiltIn,SpvBuiltInInvocationId}));
   m.add_entry_interface(inv_var);
 }

 uint32_t max_loc=0;
 auto out_vars=collect_outputs(m,types,max_loc);

 // Allocate Private state variables
 uint32_t ptr_priv_u32=types.get_ptr(m,SpvStorageClassPrivate,u32_t);
 uint32_t v_my_chunk=m.alloc_id(),v_cur_chunk=m.alloc_id(),v_chunk_verts=m.alloc_id(),v_strip_len=0;
 m.globals.push_back(Module::make(SpvOpVariable,{ptr_priv_u32,v_my_chunk,SpvStorageClassPrivate}));
 m.globals.push_back(Module::make(SpvOpVariable,{ptr_priv_u32,v_cur_chunk,SpvStorageClassPrivate}));
 m.globals.push_back(Module::make(SpvOpVariable,{ptr_priv_u32,v_chunk_verts,SpvStorageClassPrivate}));
 bool is_line=out_topo==SpvExecutionModeOutputLineStrip;
 bool is_tri=out_topo==SpvExecutionModeOutputTriangleStrip;
 if(is_line || is_tri) {
   v_strip_len=m.alloc_id();
   m.globals.push_back(Module::make(SpvOpVariable,{ptr_priv_u32,v_strip_len,SpvStorageClassPrivate}));
 }

 struct Shadow { uint32_t out_id, type_id, prev0, prev1, cur; };
 std::vector<Shadow> shadows;
 if(is_line || is_tri) {
   shadows.reserve(out_vars.size());
   for(const auto &v:out_vars) {
     uint32_t ptype=types.get_ptr(m,SpvStorageClassPrivate,v.pointee_type);
     uint32_t p0=m.alloc_id(),p1=is_tri?m.alloc_id():0,cur=m.alloc_id();
     m.globals.push_back(Module::make(SpvOpVariable,{ptype,p0,SpvStorageClassPrivate}));
     if(p1)m.globals.push_back(Module::make(SpvOpVariable,{ptype,p1,SpvStorageClassPrivate}));
     m.globals.push_back(Module::make(SpvOpVariable,{ptype,cur,SpvStorageClassPrivate}));
     shadows.push_back({v.id,v.pointee_type,p0,p1,cur});
   }
 }

 uint32_t c_0=types.get_u32_const(m,0),c_1=types.get_u32_const(m,1),c_2=types.get_u32_const(m,2),c_3=types.get_u32_const(m,3);
 uint32_t c_chunks=types.get_u32_const(m,chunks),c_max=types.get_u32_const(m,max_vertices);
 uint32_t c_chunks_inv=c_chunks;
 if(had_inv_var && inv_val_type!=u32_t) {
   c_chunks_inv=m.alloc_id();
   m.globals.push_back(Module::make(SpvOpConstant,{inv_val_type,c_chunks_inv,chunks}));
 }

 // Helper builders for emit_vertex_fn and end_primitive_fn
 uint32_t emit_fn=m.alloc_id(),end_fn=m.alloc_id();
 std::vector<Instruction> helpers;

 auto copy_list=[&](auto get_dst,auto get_src) {
   for(const auto &s:shadows) {
     uint32_t val=m.alloc_id();
     helpers.push_back(Module::make(SpvOpLoad,{s.type_id,val,get_src(s)}));
     helpers.push_back(Module::make(SpvOpStore,{get_dst(s),val}));
   }
 };
 auto emit_if_my_chunk=[&](auto body) {
   uint32_t cc=m.alloc_id(),mc=m.alloc_id(),eq=m.alloc_id();
   uint32_t then_l=m.alloc_id(),merge_l=m.alloc_id();
   helpers.push_back(Module::make(SpvOpLoad,{u32_t,cc,v_cur_chunk}));
   helpers.push_back(Module::make(SpvOpLoad,{u32_t,mc,v_my_chunk}));
   helpers.push_back(Module::make(SpvOpIEqual,{bool_t,eq,cc,mc}));
   helpers.push_back(Module::make(SpvOpSelectionMerge,{merge_l,SpvSelectionControlMaskNone}));
   helpers.push_back(Module::make(SpvOpBranchConditional,{eq,then_l,merge_l}));
   helpers.push_back(Module::make(SpvOpLabel,{then_l}));
   body();
   helpers.push_back(Module::make(SpvOpBranch,{merge_l}));
   helpers.push_back(Module::make(SpvOpLabel,{merge_l}));
 };

 // Build end_primitive_fn
 {
   uint32_t lbl=m.alloc_id();
   helpers.push_back(Module::make(SpvOpFunction,{void_t,end_fn,SpvFunctionControlMaskNone,fn_t}));
   helpers.push_back(Module::make(SpvOpLabel,{lbl}));
   if(is_line || is_tri) {
     uint32_t sl=m.alloc_id(),ge=m.alloc_id(),then_l=m.alloc_id(),merge_l=m.alloc_id();
     helpers.push_back(Module::make(SpvOpLoad,{u32_t,sl,v_strip_len}));
     helpers.push_back(Module::make(SpvOpUGreaterThanEqual,{bool_t,ge,sl,is_tri?c_3:c_2}));
     helpers.push_back(Module::make(SpvOpSelectionMerge,{merge_l,SpvSelectionControlMaskNone}));
     helpers.push_back(Module::make(SpvOpBranchConditional,{ge,then_l,merge_l}));
     helpers.push_back(Module::make(SpvOpLabel,{then_l}));
     emit_if_my_chunk([&]{ helpers.push_back(Module::make(SpvOpEndPrimitive)); });
     helpers.push_back(Module::make(SpvOpBranch,{merge_l}));
     helpers.push_back(Module::make(SpvOpLabel,{merge_l}));
     helpers.push_back(Module::make(SpvOpStore,{v_strip_len,c_0}));
   }
   helpers.push_back(Module::make(SpvOpReturn));
   helpers.push_back(Module::make(SpvOpFunctionEnd));
 }

 // Build emit_vertex_fn
 {
   uint32_t lbl=m.alloc_id();
   helpers.push_back(Module::make(SpvOpFunction,{void_t,emit_fn,SpvFunctionControlMaskNone,fn_t}));
   helpers.push_back(Module::make(SpvOpLabel,{lbl}));
   if(!is_line && !is_tri) {
     // OutputPoints: if (chunk_verts >= max_vertices) { cur_chunk++; chunk_verts = 0; }
     uint32_t cv=m.alloc_id(),ov=m.alloc_id(),roll_l=m.alloc_id(),after_roll=m.alloc_id();
     helpers.push_back(Module::make(SpvOpLoad,{u32_t,cv,v_chunk_verts}));
     helpers.push_back(Module::make(SpvOpUGreaterThanEqual,{bool_t,ov,cv,c_max}));
     helpers.push_back(Module::make(SpvOpSelectionMerge,{after_roll,SpvSelectionControlMaskNone}));
     helpers.push_back(Module::make(SpvOpBranchConditional,{ov,roll_l,after_roll}));
     helpers.push_back(Module::make(SpvOpLabel,{roll_l}));
     uint32_t cc=m.alloc_id(),cc1=m.alloc_id();
     helpers.push_back(Module::make(SpvOpLoad,{u32_t,cc,v_cur_chunk}));
     helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cc1,cc,c_1}));
     helpers.push_back(Module::make(SpvOpStore,{v_cur_chunk,cc1}));
     helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,c_0}));
     helpers.push_back(Module::make(SpvOpBranch,{after_roll}));
     helpers.push_back(Module::make(SpvOpLabel,{after_roll}));
     emit_if_my_chunk([&]{ helpers.push_back(Module::make(SpvOpEmitVertex)); });
     uint32_t cv2=m.alloc_id(),cv3=m.alloc_id();
     helpers.push_back(Module::make(SpvOpLoad,{u32_t,cv2,v_chunk_verts}));
     helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cv3,cv2,c_1}));
     helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,cv3}));
   } else if(is_line) {
     // Snapshot current outputs into cur[]
     copy_list([](const Shadow &s){return s.cur;},[](const Shadow &s){return s.out_id;});
     uint32_t sl=m.alloc_id(),is0=m.alloc_id(),b0=m.alloc_id(),b_gt0=m.alloc_id(),m_done=m.alloc_id();
     helpers.push_back(Module::make(SpvOpLoad,{u32_t,sl,v_strip_len}));
     helpers.push_back(Module::make(SpvOpIEqual,{bool_t,is0,sl,c_0}));
     helpers.push_back(Module::make(SpvOpSelectionMerge,{m_done,SpvSelectionControlMaskNone}));
     helpers.push_back(Module::make(SpvOpBranchConditional,{is0,b0,b_gt0}));
     // strip_len == 0: buffer prev0, strip_len = 1
     helpers.push_back(Module::make(SpvOpLabel,{b0}));
     copy_list([](const Shadow &s){return s.prev0;},[](const Shadow &s){return s.cur;});
     helpers.push_back(Module::make(SpvOpStore,{v_strip_len,c_1}));
     helpers.push_back(Module::make(SpvOpBranch,{m_done}));
     // strip_len >= 1
     helpers.push_back(Module::make(SpvOpLabel,{b_gt0}));
     uint32_t is1=m.alloc_id(),b1=m.alloc_id(),b_cont=m.alloc_id(),m_emit=m.alloc_id();
     helpers.push_back(Module::make(SpvOpIEqual,{bool_t,is1,sl,c_1}));
     helpers.push_back(Module::make(SpvOpSelectionMerge,{m_emit,SpvSelectionControlMaskNone}));
     helpers.push_back(Module::make(SpvOpBranchConditional,{is1,b1,b_cont}));
     // strip_len == 1: need 2 slots (prev0, cur)
     helpers.push_back(Module::make(SpvOpLabel,{b1}));
     {
       uint32_t cv=m.alloc_id(),cv2=m.alloc_id(),ov=m.alloc_id(),roll=m.alloc_id(),mr=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cv,v_chunk_verts}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cv2,cv,c_2}));
       helpers.push_back(Module::make(SpvOpUGreaterThan,{bool_t,ov,cv2,c_max}));
       helpers.push_back(Module::make(SpvOpSelectionMerge,{mr,SpvSelectionControlMaskNone}));
       helpers.push_back(Module::make(SpvOpBranchConditional,{ov,roll,mr}));
       helpers.push_back(Module::make(SpvOpLabel,{roll}));
       uint32_t cc=m.alloc_id(),cc1=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cc,v_cur_chunk}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cc1,cc,c_1}));
       helpers.push_back(Module::make(SpvOpStore,{v_cur_chunk,cc1}));
       helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,c_0}));
       helpers.push_back(Module::make(SpvOpBranch,{mr}));
       helpers.push_back(Module::make(SpvOpLabel,{mr}));
       emit_if_my_chunk([&]{
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.prev0;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.cur;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
       });
       uint32_t cv3=m.alloc_id(),cv4=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cv3,v_chunk_verts}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cv4,cv3,c_2}));
       helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,cv4}));
     }
     helpers.push_back(Module::make(SpvOpBranch,{m_emit}));
     // strip_len >= 2: continuing strip
     helpers.push_back(Module::make(SpvOpLabel,{b_cont}));
     {
       uint32_t cv=m.alloc_id(),cv1=m.alloc_id(),ov=m.alloc_id(),roll=m.alloc_id(),stay=m.alloc_id(),mr=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cv,v_chunk_verts}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cv1,cv,c_1}));
       helpers.push_back(Module::make(SpvOpUGreaterThan,{bool_t,ov,cv1,c_max}));
       helpers.push_back(Module::make(SpvOpSelectionMerge,{mr,SpvSelectionControlMaskNone}));
       helpers.push_back(Module::make(SpvOpBranchConditional,{ov,roll,stay}));
       helpers.push_back(Module::make(SpvOpLabel,{roll}));
       emit_if_my_chunk([&]{ helpers.push_back(Module::make(SpvOpEndPrimitive)); });
       uint32_t cc=m.alloc_id(),cc1=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cc,v_cur_chunk}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cc1,cc,c_1}));
       helpers.push_back(Module::make(SpvOpStore,{v_cur_chunk,cc1}));
       helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,c_2}));
       emit_if_my_chunk([&]{
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.prev0;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.cur;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
       });
       helpers.push_back(Module::make(SpvOpBranch,{mr}));
       helpers.push_back(Module::make(SpvOpLabel,{stay}));
       emit_if_my_chunk([&]{
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.cur;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
       });
       helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,cv1}));
       helpers.push_back(Module::make(SpvOpBranch,{mr}));
       helpers.push_back(Module::make(SpvOpLabel,{mr}));
     }
     helpers.push_back(Module::make(SpvOpBranch,{m_emit}));
     helpers.push_back(Module::make(SpvOpLabel,{m_emit}));
     copy_list([](const Shadow &s){return s.prev0;},[](const Shadow &s){return s.cur;});
     uint32_t sl1=m.alloc_id();
     helpers.push_back(Module::make(SpvOpIAdd,{u32_t,sl1,sl,c_1}));
     helpers.push_back(Module::make(SpvOpStore,{v_strip_len,sl1}));
     helpers.push_back(Module::make(SpvOpBranch,{m_done}));
     helpers.push_back(Module::make(SpvOpLabel,{m_done}));
   } else {
     // OutputTriangleStrip
     copy_list([](const Shadow &s){return s.cur;},[](const Shadow &s){return s.out_id;});
     uint32_t sl=m.alloc_id(),is0=m.alloc_id(),b0=m.alloc_id(),b_gt0=m.alloc_id(),m_done=m.alloc_id();
     helpers.push_back(Module::make(SpvOpLoad,{u32_t,sl,v_strip_len}));
     helpers.push_back(Module::make(SpvOpIEqual,{bool_t,is0,sl,c_0}));
     helpers.push_back(Module::make(SpvOpSelectionMerge,{m_done,SpvSelectionControlMaskNone}));
     helpers.push_back(Module::make(SpvOpBranchConditional,{is0,b0,b_gt0}));
     // strip_len == 0: prev1 = cur, strip_len = 1
     helpers.push_back(Module::make(SpvOpLabel,{b0}));
     copy_list([](const Shadow &s){return s.prev1;},[](const Shadow &s){return s.cur;});
     helpers.push_back(Module::make(SpvOpStore,{v_strip_len,c_1}));
     helpers.push_back(Module::make(SpvOpBranch,{m_done}));
     // strip_len >= 1
     helpers.push_back(Module::make(SpvOpLabel,{b_gt0}));
     uint32_t is1=m.alloc_id(),b1=m.alloc_id(),b_ge2=m.alloc_id(),m1=m.alloc_id();
     helpers.push_back(Module::make(SpvOpIEqual,{bool_t,is1,sl,c_1}));
     helpers.push_back(Module::make(SpvOpSelectionMerge,{m1,SpvSelectionControlMaskNone}));
     helpers.push_back(Module::make(SpvOpBranchConditional,{is1,b1,b_ge2}));
     // strip_len == 1: prev0 = cur, strip_len = 2
     helpers.push_back(Module::make(SpvOpLabel,{b1}));
     copy_list([](const Shadow &s){return s.prev0;},[](const Shadow &s){return s.cur;});
     helpers.push_back(Module::make(SpvOpStore,{v_strip_len,c_2}));
     helpers.push_back(Module::make(SpvOpBranch,{m1}));
     // strip_len >= 2
     helpers.push_back(Module::make(SpvOpLabel,{b_ge2}));
     uint32_t is2=m.alloc_id(),b2=m.alloc_id(),b_gt2=m.alloc_id(),m_emit=m.alloc_id();
     helpers.push_back(Module::make(SpvOpIEqual,{bool_t,is2,sl,c_2}));
     helpers.push_back(Module::make(SpvOpSelectionMerge,{m_emit,SpvSelectionControlMaskNone}));
     helpers.push_back(Module::make(SpvOpBranchConditional,{is2,b2,b_gt2}));
     // strip_len == 2: first real triangle (prev1, prev0, cur), needs 3 slots
     helpers.push_back(Module::make(SpvOpLabel,{b2}));
     {
       uint32_t cv=m.alloc_id(),cv3=m.alloc_id(),ov=m.alloc_id(),roll=m.alloc_id(),mr=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cv,v_chunk_verts}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cv3,cv,c_3}));
       helpers.push_back(Module::make(SpvOpUGreaterThan,{bool_t,ov,cv3,c_max}));
       helpers.push_back(Module::make(SpvOpSelectionMerge,{mr,SpvSelectionControlMaskNone}));
       helpers.push_back(Module::make(SpvOpBranchConditional,{ov,roll,mr}));
       helpers.push_back(Module::make(SpvOpLabel,{roll}));
       uint32_t cc=m.alloc_id(),cc1=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cc,v_cur_chunk}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cc1,cc,c_1}));
       helpers.push_back(Module::make(SpvOpStore,{v_cur_chunk,cc1}));
       helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,c_0}));
       helpers.push_back(Module::make(SpvOpBranch,{mr}));
       helpers.push_back(Module::make(SpvOpLabel,{mr}));
       emit_if_my_chunk([&]{
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.prev1;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.prev0;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.cur;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
       });
       uint32_t cv_a=m.alloc_id(),cv_b=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cv_a,v_chunk_verts}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cv_b,cv_a,c_3}));
       helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,cv_b}));
     }
     helpers.push_back(Module::make(SpvOpBranch,{m_emit}));
     // strip_len > 2: split only when even and chunk_verts + 2 > max_vertices
     helpers.push_back(Module::make(SpvOpLabel,{b_gt2}));
     {
       uint32_t bit0=m.alloc_id(),even=m.alloc_id(),cv=m.alloc_id(),cv2=m.alloc_id(),ov=m.alloc_id(),do_roll=m.alloc_id();
       uint32_t roll=m.alloc_id(),stay=m.alloc_id(),mr=m.alloc_id();
       helpers.push_back(Module::make(SpvOpBitwiseAnd,{u32_t,bit0,sl,c_1}));
       helpers.push_back(Module::make(SpvOpIEqual,{bool_t,even,bit0,c_0}));
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cv,v_chunk_verts}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cv2,cv,c_2}));
       helpers.push_back(Module::make(SpvOpUGreaterThan,{bool_t,ov,cv2,c_max}));
       helpers.push_back(Module::make(SpvOpLogicalAnd,{bool_t,do_roll,even,ov}));
       helpers.push_back(Module::make(SpvOpSelectionMerge,{mr,SpvSelectionControlMaskNone}));
       helpers.push_back(Module::make(SpvOpBranchConditional,{do_roll,roll,stay}));
       helpers.push_back(Module::make(SpvOpLabel,{roll}));
       emit_if_my_chunk([&]{ helpers.push_back(Module::make(SpvOpEndPrimitive)); });
       uint32_t cc=m.alloc_id(),cc1=m.alloc_id();
       helpers.push_back(Module::make(SpvOpLoad,{u32_t,cc,v_cur_chunk}));
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cc1,cc,c_1}));
       helpers.push_back(Module::make(SpvOpStore,{v_cur_chunk,cc1}));
       helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,c_3}));
       emit_if_my_chunk([&]{
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.prev1;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.prev0;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.cur;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
       });
       helpers.push_back(Module::make(SpvOpBranch,{mr}));
       helpers.push_back(Module::make(SpvOpLabel,{stay}));
       emit_if_my_chunk([&]{
         copy_list([](const Shadow &s){return s.out_id;},[](const Shadow &s){return s.cur;});
         helpers.push_back(Module::make(SpvOpEmitVertex));
       });
       uint32_t cv1=m.alloc_id();
       helpers.push_back(Module::make(SpvOpIAdd,{u32_t,cv1,cv,c_1}));
       helpers.push_back(Module::make(SpvOpStore,{v_chunk_verts,cv1}));
       helpers.push_back(Module::make(SpvOpBranch,{mr}));
       helpers.push_back(Module::make(SpvOpLabel,{mr}));
     }
     helpers.push_back(Module::make(SpvOpBranch,{m_emit}));
     helpers.push_back(Module::make(SpvOpLabel,{m_emit}));
     copy_list([](const Shadow &s){return s.prev1;},[](const Shadow &s){return s.prev0;});
     copy_list([](const Shadow &s){return s.prev0;},[](const Shadow &s){return s.cur;});
     uint32_t sl1=m.alloc_id();
     helpers.push_back(Module::make(SpvOpIAdd,{u32_t,sl1,sl,c_1}));
     helpers.push_back(Module::make(SpvOpStore,{v_strip_len,sl1}));
     helpers.push_back(Module::make(SpvOpBranch,{m1}));
     helpers.push_back(Module::make(SpvOpLabel,{m1}));
     helpers.push_back(Module::make(SpvOpBranch,{m_done}));
     helpers.push_back(Module::make(SpvOpLabel,{m_done}));
   }
   helpers.push_back(Module::make(SpvOpReturn));
   helpers.push_back(Module::make(SpvOpFunctionEnd));
 }

 // Rewrite functions: init state at entry of main, remap InvocationId loads, replace EmitVertex/EndPrimitive
 std::vector<Instruction> rewritten;
 rewritten.reserve(m.functions.size()+helpers.size()+16);
 uint32_t current_fn=0;
 bool in_entry_vars=false,init_done=false;
 auto emit_init=[&]() {
   if(init_done)return;
   init_done=true;
   uint32_t raw=m.alloc_id();
   rewritten.push_back(Module::make(SpvOpLoad,{inv_val_type,raw,inv_var}));
   uint32_t uinv=raw;
   if(inv_val_type!=u32_t){uinv=m.alloc_id();rewritten.push_back(Module::make(SpvOpBitcast,{u32_t,uinv,raw}));}
   uint32_t chunk=m.alloc_id();
   rewritten.push_back(Module::make(SpvOpUMod,{u32_t,chunk,uinv,c_chunks}));
   rewritten.push_back(Module::make(SpvOpStore,{v_my_chunk,chunk}));
   rewritten.push_back(Module::make(SpvOpStore,{v_cur_chunk,c_0}));
   rewritten.push_back(Module::make(SpvOpStore,{v_chunk_verts,c_0}));
   if(v_strip_len)rewritten.push_back(Module::make(SpvOpStore,{v_strip_len,c_0}));
 };
 for(auto &ins:m.functions) {
   if(ins.op==SpvOpFunction){current_fn=ins.words[2];rewritten.push_back(std::move(ins));continue;}
   if(current_fn==entry && ins.op==SpvOpLabel && !init_done){in_entry_vars=true;rewritten.push_back(std::move(ins));continue;}
   if(in_entry_vars) {
     if(ins.op==SpvOpVariable){rewritten.push_back(std::move(ins));continue;}
     in_entry_vars=false;
     emit_init();
   }
   if(ins.op==SpvOpEmitVertex) {
     rewritten.push_back(Module::make(SpvOpFunctionCall,{void_t,m.alloc_id(),emit_fn}));
   } else if(ins.op==SpvOpEndPrimitive) {
     rewritten.push_back(Module::make(SpvOpFunctionCall,{void_t,m.alloc_id(),end_fn}));
   } else if(had_inv_var && ins.op==SpvOpLoad && ins.words.size()>=4 && ins.words[3]==inv_var) {
     uint32_t orig_res=ins.words[2],raw_id=m.alloc_id();
     ins.words[2]=raw_id;
     rewritten.push_back(std::move(ins));
     rewritten.push_back(Module::make(inv_val_type==u32_t?(uint16_t)SpvOpUDiv:(uint16_t)SpvOpSDiv,{inv_val_type,orig_res,raw_id,c_chunks_inv}));
   } else {
     rewritten.push_back(std::move(ins));
   }
 }
 rewritten.insert(rewritten.end(),std::make_move_iterator(helpers.begin()),std::make_move_iterator(helpers.end()));
 m.functions=std::move(rewritten);
 words=m.serialize();
 return true;
}

} // namespace Spirv
