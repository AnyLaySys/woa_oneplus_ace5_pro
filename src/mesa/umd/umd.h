#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define D3D10DDI_MINOR_HEADER_VERSION 2
#define VK_NO_PROTOTYPES
#include <windows.h>
#include <winternl.h>
#include <d3d10_1.h>
#include <d3d10umddi.h>
#include <d3dkmthk.h>
#include <vulkan/vulkan.h>
#include <algorithm>
#include <array>
#include <bit>
#include <vector>
#include <string>
#include <unordered_map>
#include <new>
#include <cstring>
#include <cstdint>
#include <type_traits>
#include <memory>
#include <span>
#include <string_view>
#include "a830_host.h"
#include "a830_shader.h"
#include "a830_surface.h"
#include "abi.h"
#include "vkd3d_shader.h"
#include "spirv.h"

#define VK_FUNCTIONS(X) \
 X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties2) \
 X(GetPhysicalDeviceFeatures2) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties) \
 X(GetPhysicalDeviceFormatProperties) X(GetPhysicalDeviceImageFormatProperties) X(CreateDevice) X(GetDeviceProcAddr) \
 X(DestroyDevice) X(GetDeviceQueue) \
 X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) \
 X(BeginCommandBuffer) X(EndCommandBuffer) \
 X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(GetImageSubresourceLayout) \
 X(AllocateMemory) X(FreeMemory) X(MapMemory) X(UnmapMemory) X(FlushMappedMemoryRanges) X(InvalidateMappedMemoryRanges) X(GetDeviceMemoryOpaqueCaptureAddress) \
 X(CreateImageView) X(DestroyImageView) X(CreateBufferView) X(DestroyBufferView) \
 X(CreateSampler) X(DestroySampler) \
 X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
 X(CreateDescriptorPool) X(DestroyDescriptorPool) X(ResetDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) \
 X(CreateComputePipelines) X(DestroyPipeline) X(CreatePipelineCache) X(DestroyPipelineCache) X(GetPipelineCacheData) \
 X(CmdPipelineBarrier) X(CmdCopyBuffer) X(CmdUpdateBuffer) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdCopyImage) X(CmdBlitImage) X(CmdResolveImage) \
 X(CmdClearColorImage) X(CmdClearDepthStencilImage) X(CmdClearAttachments) X(CmdBeginRenderPass) X(CmdEndRenderPass) \
 X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) \
 X(CmdSetViewport) X(CmdSetScissor) X(CmdSetBlendConstants) X(CmdSetStencilReference) \
 X(CmdDraw) X(CmdDrawIndexed) X(CmdDrawIndirect) X(CmdDrawIndexedIndirect) X(CmdDispatch) X(CmdDispatchIndirect) X(CmdFillBuffer) \
 X(CmdBindTransformFeedbackBuffersEXT) X(CmdBeginTransformFeedbackEXT) X(CmdEndTransformFeedbackEXT) X(CmdDrawIndirectByteCountEXT) \
 X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) \
 X(CmdBeginQuery) X(CmdEndQuery) X(CmdBeginQueryIndexedEXT) X(CmdEndQueryIndexedEXT) X(CmdWriteTimestamp) X(GetQueryPoolResults)

struct Dispatch {
#define DECLARE(name) PFN_vk##name name = nullptr;
 VK_FUNCTIONS(DECLARE)
#undef DECLARE
};

struct Adapter { HANDLE runtime; bool overlay_scale; };
enum GraphicsStage { Vertex, Fragment, Geometry, Hull, Domain, GraphicsStageCount };
inline constexpr UINT Compute=GraphicsStageCount,ShaderStageCount=Compute+1;
inline constexpr UINT UavSlots=8,UavImageBinding=288,UavBufferBinding=UavImageBinding+UavSlots,UavCounterBinding=UavBufferBinding+UavSlots;
inline constexpr VkShaderStageFlagBits graphics_stages[]={
 VK_SHADER_STAGE_VERTEX_BIT,VK_SHADER_STAGE_FRAGMENT_BIT,VK_SHADER_STAGE_GEOMETRY_BIT,
 VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT
};
inline constexpr VkPipelineStageFlagBits graphics_pipeline_stages[]={
 VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT,
 VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT,VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT
};
struct Device;
struct PresentImage;
struct Resource;
struct AccessState { VkPipelineStageFlags stages = 0; VkAccessFlags mask = 0; uint64_t used = 0; bool initialized = false; };
struct Storage {
 A830Surface surface{};
 VkBuffer buffer = VK_NULL_HANDLE;
 VkImage image = VK_NULL_HANDLE;
 VkDeviceMemory memory = VK_NULL_HANDLE;
 VkDeviceSize size = 0;
 VkDeviceSize capacity = 0;
 void *map = nullptr;
 bool disposable = false;
 bool coherent = false;
 bool readback = false;
 bool host_visible = true;
 bool initialized = false;
 uint64_t used = 0;
 VkBufferUsageFlags usage = 0;
 UINT memory_type = ~0u;
 uint64_t address = 0;
 VkPipelineStageFlags stages = 0;
 VkAccessFlags access = 0;
 VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;
 bool external = false;
 UINT levels = 1;
 std::vector<AccessState> subresources;
 VkImageAspectFlags discarded = 0;
 VkImageAspectFlags clear_pending = 0;
 VkClearValue clear_value{};
 UINT clear_level = 0, clear_layer = 0, clear_layers = 0;
 Resource *clear_resource = nullptr;
};
struct Mapping { Storage staging; UINT sub = 0, mode = 0, row = 0, slice = 0; uint64_t pending = 0; };
struct View;
struct Resource {
 Storage storage;
 Storage so_counter;
 DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
 VkFormat vkformat = VK_FORMAT_UNDEFINED;
 UINT width = 0, height = 1, depth = 1, levels = 1, layers = 1;
 VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
 UINT bind = 0, dimension = 0, pitch = 0, cpu_access = 0;
 UINT stride = 0;
 float min_lod = 0.0f;
 D3DKMT_HANDLE allocation = 0, kmresource = 0;
 D3DDDI_VIDEO_PRESENT_SOURCE_ID vidpn_source = D3DDDI_ID_UNINITIALIZED;
 unsigned scanout_format = 0;
 D3DDDI_ROTATION scanout_rotation = D3DDDI_ROTATION_IDENTITY;
 HANDLE runtime = nullptr;
 bool resident = false;
 uint64_t generation = 1;
 Mapping mapping;
 bool pageable=false;
 uint64_t retired_generation=0;
 std::vector<VkImageView> resident_views;
 std::unique_ptr<unsigned char[]> backing;
 std::vector<View> blit_sources,blit_targets;
};
struct View {
 A830Surface mip{};
 Resource *resource = nullptr;
 DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
 UINT level = 0, levels = 1, layer = 0, layers = 1, first = 0, count = 0, flags = 0;
 VkImageView image = VK_NULL_HANDLE;
 VkBufferView buffer = VK_NULL_HANDLE;
 uint64_t generation = 0;
 bool unordered = false, cube = false, cube_array = false;
};
struct UnorderedView {
 View view;
 Storage counter;
 VkBufferView counter_view = VK_NULL_HANDLE;
};
struct ShaderData {
 std::vector<UINT> cb,samplers,textures;
 UINT cb_mask = 0, sampler_mask = 0;
 std::array<uint64_t,2> texture_mask{};
 std::array<bool,128> texel{};
 UINT uavs = 0,uav_buffers = 0,uav_counters = 0,uav_reads = 0;
};
inline ShaderData empty_shader_data;
struct ShaderKey { std::string bytes; size_t hash; };
struct ShaderLookup {
 std::array<std::string_view,9> parts;
 size_t digest = 0;
 size_t hash() const {
   size_t value=1469598103934665603ull;
   for(auto part:parts)for(unsigned char byte:part)value=(value^byte)*1099511628211ull;
   return value;
 }
};
struct ShaderHash {
 using is_transparent=void;
 size_t operator()(const ShaderKey &key) const{return key.hash;}
 size_t operator()(const ShaderLookup &key) const{return key.digest;}
};
struct ShaderEqual {
 using is_transparent=void;
 bool operator()(const ShaderKey &a,const ShaderKey &b) const{return a.bytes==b.bytes;}
 bool operator()(const ShaderKey &a,const ShaderLookup &b) const {
   size_t offset=0;
   for(auto part:b.parts){if(part.size()>a.bytes.size()-offset || (part.size() && memcmp(a.bytes.data()+offset,part.data(),part.size())))return false;offset+=part.size();}
   return offset==a.bytes.size();
 }
 bool operator()(const ShaderLookup &a,const ShaderKey &b) const{return (*this)(b,a);}
};
struct ShaderBytecode {
 std::vector<uint32_t> words;
 std::array<uint8_t,32> stage_key{};
 bool keyed=false;
};
struct Shader {
 VkPipeline compute = VK_NULL_HANDLE;
 uint64_t id = 0;
 Shader *owner = nullptr,*previous = nullptr,*next = nullptr;
 const ShaderKey *key = nullptr;
 UINT references = 0;
 ShaderData *data=&empty_shader_data;
 std::unique_ptr<ShaderData> owned_data;
 bool has_so = false, so_passthrough = false;
 UINT so_rasterized_stream = 0;
 std::unique_ptr<StreamOutputDecl> so_decl;
 std::vector<uint32_t> spirv;
 ShaderBytecode code,dual_code;
 UINT native_code_tag=0;
 std::array<std::pair<UINT,UINT>,3> native_sections{};
 std::unique_ptr<a830::ShaderProgram> native_program;
 GPU_ALLOCATION native_binary{};
 std::vector<ShaderOutputInfo> outputs;
};
struct Layout { std::vector<D3D10DDIARG_INPUT_ELEMENT_DESC> elements; UINT slots = 0; uint64_t id = 0; };
struct Blend { D3D11_1_DDI_BLEND_DESC desc{}; uint64_t id = 0; bool dual = false; };
struct Depth { D3D10_DDI_DEPTH_STENCIL_DESC desc{}; uint64_t id = 0; };
struct Raster { D3D10_DDI_RASTERIZER_DESC desc{}; uint64_t id = 0; };
struct PipelineKey {
 std::array<uint64_t,GraphicsStageCount+4> objects{};
 std::array<UINT,32> strides{};
 std::array<VkFormat,9> formats{};
 UINT topology=0,sample_mask=0,targets=0,slots=0,viewports=1,dsv_flags=0;bool indexed=false;
 VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
 bool operator==(const PipelineKey &) const = default;
};
struct PipelineHash {
 size_t operator()(const PipelineKey &key) const {
   size_t hash=0;auto add=[&](size_t value){hash^=value+0x9e3779b9u+(hash<<6)+(hash>>2);};
   for(auto value:key.objects)add(value);add(key.slots);for(UINT slots=key.slots;slots;slots&=slots-1)add(key.strides[(UINT)std::countr_zero(slots)]);for(auto value:key.formats)add(value);
   add(key.topology);add(key.sample_mask);add(key.targets);add(key.viewports);add(key.dsv_flags);add(key.indexed);add(key.samples);return hash;
 }
};
struct ImageLayoutKey {
 VkImageCreateFlags flags;VkImageType type;VkFormat format;
 UINT width,height,depth,levels,layers;VkImageUsageFlags usage;VkImageAspectFlags aspect;
 bool operator==(const ImageLayoutKey &) const = default;
};
struct ImageLayoutHash {
 size_t operator()(const ImageLayoutKey &key) const {
   size_t hash=0;for(size_t value:{(size_t)key.flags,(size_t)key.type,(size_t)key.format,(size_t)key.width,(size_t)key.height,(size_t)key.depth,(size_t)key.levels,(size_t)key.layers,(size_t)key.usage,(size_t)key.aspect})hash^=value+0x9e3779b9u+(hash<<6)+(hash>>2);
   return hash;
 }
};
struct Sampler { VkSampler handle = VK_NULL_HANDLE; uint32_t native_word = 0; bool native_valid = false; };
struct Query { static constexpr UINT PoolSize=256; std::array<UINT64,11> totals{}; D3D10DDI_QUERY type{}; VkQueryType vktype = VK_QUERY_TYPE_OCCLUSION; UINT stream = 0; VkQueryPool pool = VK_NULL_HANDLE; bool ended = false, active = false, initialized = false; UINT count = 0; uint64_t serial = 0; };
struct VertexBinding { Resource *resource = nullptr; UINT stride = 0, offset = 0; };
struct Pipeline { VkPipeline handle; VkRenderPass pass; };
struct RenderPassKey {
 std::array<VkFormat,9> formats;
 std::array<VkImageAspectFlags,9> discarded;
 std::array<VkImageAspectFlags,9> cleared;
 UINT targets;
 VkSampleCountFlagBits samples;
 bool operator==(const RenderPassKey &) const = default;
};
struct RenderPassHash {
 size_t operator()(const RenderPassKey &key) const {
   size_t hash=key.targets^(key.samples<<8);
   auto add=[&](size_t value){hash^=value+0x9e3779b9u+(hash<<6)+(hash>>2);};
   for(auto value:key.formats)add((size_t)value);
   for(auto value:key.discarded)add((size_t)value);
   for(auto value:key.cleared)add((size_t)value);
   return hash;
 }
};
struct FramebufferKey {
 std::array<VkImageView,9> views{};
 std::array<VkFormat,9> formats{};
 UINT count = 0,width = 0,height = 0,layers = 1,targets = 0;
 VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
 bool operator==(const FramebufferKey &) const = default;
};
struct FramebufferHash {
 size_t operator()(const FramebufferKey &key) const {
   size_t hash=0;
   auto add=[&](size_t value){hash^=value+0x9e3779b9u+(hash<<6)+(hash>>2);};
   for(UINT i=0;i<key.count;i++)add(std::hash<VkImageView>{}(key.views[i]));
   for(auto value:key.formats)add((size_t)value);
   add(key.count);add(key.width);add(key.height);add(key.layers);add(key.targets);add(key.samples);return hash;
 }
};
struct Framebuffer;
struct FramebufferAttachment {
 Framebuffer *owner = nullptr;
 FramebufferAttachment *previous = nullptr,*next = nullptr;
};
struct Framebuffer {
 VkFramebuffer handle;
 const FramebufferKey *key = nullptr;
 Framebuffer *previous = nullptr,*next = nullptr;
 std::array<FramebufferAttachment,9> attachments{};
};
struct FramebufferCache {
 using Map=std::unordered_map<FramebufferKey,Framebuffer,FramebufferHash>;
 Map entries;
 std::unordered_map<VkImageView,FramebufferAttachment *> views;
 Framebuffer *first = nullptr,*last = nullptr;
 auto begin(){return entries.begin();}
 auto end(){return entries.end();}
 auto find(const FramebufferKey &key){return entries.find(key);}
 size_t size() const{return entries.size();}
 Framebuffer &front(){return *first;}
 Framebuffer *first_using(VkImageView view) {
   if(!view)return nullptr;
   auto found=views.find(view);return found==views.end()?nullptr:found->second->owner;
 }
 void insert(const FramebufferKey &key,VkFramebuffer handle) {
   auto [entry,inserted]=entries.emplace(key,Framebuffer{handle});if(!inserted)return;
   auto &value=entry->second;
   value.key=&entry->first;value.previous=last;
   if(last)last->next=&value;else first=&value;last=&value;
   for(UINT i=0;i<key.count;i++) {
     auto &attachment=value.attachments[i];auto &head=views[key.views[i]];
     attachment.owner=&value;attachment.next=head;if(head)head->previous=&attachment;head=&attachment;
   }
 }
 auto erase(Map::iterator entry) {
   auto &value=entry->second;
   for(UINT i=0;i<entry->first.count;i++) {
     auto &attachment=value.attachments[i];
     if(attachment.next)attachment.next->previous=attachment.previous;
     if(attachment.previous)attachment.previous->next=attachment.next;
     else {
       auto head=views.find(entry->first.views[i]);
       if(attachment.next)head->second=attachment.next;else views.erase(head);
     }
   }
   if(value.previous)value.previous->next=value.next;else first=value.next;
   if(value.next)value.next->previous=value.previous;else last=value.previous;
   return entries.erase(entry);
 }
 void clear(){views.clear();entries.clear();first=last=nullptr;}
};
struct BoundState {
 bool repeat_indexed=false;
 std::array<VkViewport,16> viewports{}; UINT viewport_count = 0;
 std::array<VkRect2D,16> scissors{};
 std::array<float,4> blend{}; UINT stencil = 0;
 std::array<VkBuffer,32> vertices{}; std::array<VkDeviceSize,32> offsets{};
 VkBuffer index = VK_NULL_HANDLE; VkDeviceSize index_offset = 0; VkIndexType index_type = VK_INDEX_TYPE_UINT16;
};
struct RetiredView { VkImageView image; VkBufferView buffer; };
struct DescriptorCache {
 using Map=std::unordered_map<std::string,VkDescriptorSet>;
 Map entries;
 std::vector<Map::node_type> spare;
 void clear() {
   while(!entries.empty())spare.push_back(entries.extract(entries.begin()));
 }
 void insert(const std::string &key,VkDescriptorSet value) {
   if(spare.empty()){entries.emplace(key,value);return;}
   auto node=std::move(spare.back());spare.pop_back();
   node.key()=key;node.mapped()=value;entries.insert(std::move(node));
 }
};
struct NativeVertexBinding {
 Resource *resource{};
 VkBuffer buffer{};
 UINT stride{},offset{};
 bool operator==(const NativeVertexBinding&) const = default;
};
struct NativeIndexBinding {
 Resource *resource{};
 VkBuffer buffer{};
 UINT offset{},size{};
 bool operator==(const NativeIndexBinding&) const = default;
};
struct NativeGraphicsBindings {
 uint64_t vs{},ps{},layout{},raster{},blend{},target{},texture{};
 Resource *target_resource{}, *texture_resource{};
 std::array<NativeVertexBinding,12> vertices{};
 NativeIndexBinding indices{};
 std::array<std::array<VkBuffer,2>,2> constants{};
 std::array<std::array<Resource*,2>,2> constant_resources{};
 std::array<std::array<UINT,2>,2> constant_first{},constant_count{};
 std::array<uint32_t,6> viewport{};
 std::array<uint32_t,4> blend_color{};
 UINT sample_mask{},sampler_word{};
 bool strip{},indexed{};
 bool operator==(const NativeGraphicsBindings&) const = default;
 bool samePipeline(const NativeGraphicsBindings& other) const {
   return vs == other.vs && ps == other.ps && layout == other.layout &&
          raster == other.raster && blend == other.blend && target == other.target &&
          target_resource == other.target_resource &&
          (!indexed || !strip || indices.size == other.indices.size) && viewport == other.viewport &&
          blend_color == other.blend_color && sample_mask == other.sample_mask &&
          strip == other.strip && indexed == other.indexed;
 }
};
struct Batch {
 VkCommandPool commands = VK_NULL_HANDLE;
 VkCommandBuffer cmd = VK_NULL_HANDLE;
 VkDescriptorPool descriptors = VK_NULL_HANDLE;
 uint64_t submitted = 0;
 uint64_t native_fence = 0;
 GPU_ALLOCATION graphics_commands{};
 unsigned graphics_words=0;
 unsigned graphics_descriptors=0;
 uint32_t graphics_vertex_offset=0;
 bool graphics_tile=false;
 bool graphics_open=false;
 bool vk_recorded=false;
 NativeGraphicsBindings graphics_bindings{};
 std::array<unsigned,4> graphics_scissor{};
 std::vector<UINT> retired_binaries;
 UINT allocated_descriptor_sets = 0;
 std::vector<Storage> temporary,renamed;
 std::vector<RetiredView> retired_views;
 std::vector<VkSampler> retired_samplers;
 std::vector<VkQueryPool> retired_queries;
 std::vector<VkFramebuffer> retired_framebuffers;
 std::vector<VkPipeline> retired_pipelines;
 DescriptorCache descriptor_cache[ShaderStageCount];
 Storage upload;
 VkDeviceSize upload_offset = 0,transient_bytes = 0;
 Resource blit_constants;
 UINT constants_offset = 0;
};
struct Device : Batch {
 Shader stencil_shader;
 bool basic_ui=false;
 bool desktop_compositor=false;
 bool overlay_scale=false;
 using SubmitGraphics=VkResult (VKAPI_PTR *)(VkQueue,const GPU_SUBMIT *,uint64_t *);
 SubmitGraphics submit_graphics=nullptr;
 using ImageSurface=bool (VKAPI_PTR *)(VkImage,A830Surface *);
 ImageSurface image_surface=nullptr;
 using ImageMip=bool (VKAPI_PTR *)(VkImage,uint32_t,A830Surface *);
 ImageMip image_mip=nullptr;
 HANDLE allocation_handle=nullptr;
 using DrawTriangles=void (VKAPI_PTR *)(VkCommandBuffer,bool,bool,UINT,UINT,INT);
 DrawTriangles draw_triangles=nullptr;
 using GraphicsPipeline=VkResult (VKAPI_PTR *)(VkDevice,VkPipelineCache,const VkGraphicsPipelineCreateInfo *,const uint8_t *const *,VkPipeline *);
 using ShaderStageKey=void (VKAPI_PTR *)(const VkPipelineShaderStageCreateInfo *,uint8_t *);
 GraphicsPipeline graphics_pipeline=nullptr;
 ShaderStageKey shader_stage_key=nullptr;
 using Submit=VkResult (VKAPI_PTR *)(VkQueue,VkCommandBuffer,uint64_t *);
 using Completion=VkResult (VKAPI_PTR *)(VkDevice,uint64_t,uint64_t);
 using SyncWddm=VkResult (VKAPI_PTR *)(VkDevice);
 Submit native_submit=nullptr;
 Completion native_completion=nullptr;
 SyncWddm sync_wddm=nullptr;
 std::array<Batch,5> pending;
 UINT batch_cursor=0;
 size_t loaded_cache_size=0;
 std::vector<Storage *> pending_clears;
 uint64_t next_submit = 1,completed = 0;
 VkPipeline bound_pipeline = VK_NULL_HANDLE;
 std::array<VkDescriptorSet,ShaderStageCount> bound_sets{};
 std::string descriptor_key;
 std::array<bool,ShaderStageCount> descriptor_dirty{};
 std::array<UINT,ShaderStageCount> bound_offsets{};
 uint64_t next_shader = 1;
 bool pipeline_dirty = true,pipeline_indexed = false;
 Pipeline current_pipeline{};
 BoundState bound;
 VkPipelineStageFlags export_stages = 0; VkAccessFlags export_access = 0;
 FramebufferCache framebuffers;
 std::unordered_map<uint64_t,AccessState> shared_access;
 std::unordered_map<void *,PresentImage *> present_images;
 HANDLE runtime = nullptr, adapter = nullptr, context = nullptr;
 D3DKMT_HANDLE paging_queue = 0, paging_sync = 0;
 const volatile UINT64 *paging_fence = nullptr;
 D3D10DDI_HRTCORELAYER core{};
 D3DDDI_DEVICECALLBACKS callbacks{};
 D3D10DDI_CORELAYER_DEVICECALLBACKS errors{};
 PFND3D11DDI_PERFORM_AMORTIZED_PROCESSING_CB amortized = nullptr;
 bool processing = false;
 DXGI_DDI_BASE_CALLBACKS *present = nullptr;
 CRITICAL_SECTION lock{};
 void *command_buffer = nullptr;
 UINT command_buffer_size = 0;
 D3DDDI_ALLOCATIONLIST *allocation_list = nullptr;
 UINT allocation_capacity = 0;
 D3DKMT_HANDLE present_write = 0;
 HMODULE module = nullptr;
 Dispatch vk;
 VkInstance instance = VK_NULL_HANDLE;
 VkPhysicalDevice physical = VK_NULL_HANDLE;
 VkDevice device = VK_NULL_HANDLE;
 VkQueue queue = VK_NULL_HANDLE;
 VkPhysicalDeviceMemoryProperties memory{};
 VkPhysicalDeviceProperties properties{};
 VkPhysicalDeviceTexelBufferAlignmentProperties texel_alignment{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TEXEL_BUFFER_ALIGNMENT_PROPERTIES};
 VkPhysicalDeviceTransformFeedbackPropertiesEXT xfb_properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_PROPERTIES_EXT};
 VkPhysicalDeviceVertexAttributeDivisorPropertiesKHR divisor_properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_PROPERTIES_KHR};
 bool instance_divisor=false,instance_zero_divisor=false;
 VkDescriptorSetLayout sets[ShaderStageCount]{};
 bool tessellation = false, indirect_first_instance = false, null_descriptors = false, fragment_uavs = false;
 bool transform_feedback = false, multi_viewport = false, logic_op = false, pipeline_stats = false, min_lod = false;
 VkPipelineLayout pipeline_layout = VK_NULL_HANDLE,compute_layout = VK_NULL_HANDLE;
 VkPipelineCache pipeline_cache = VK_NULL_HANDLE;
 std::array<Storage,384> buffer_cache;
 std::vector<uint16_t> buffer_order;
 std::array<uint16_t,384> buffer_free;
 UINT buffer_next=0,buffer_free_count=0;
 VkDeviceSize buffer_cache_bytes = 0;
 std::vector<Storage> image_cache;
 VkDeviceSize image_cache_bytes = 0;
 std::vector<VkImageView> pass_views,draw_views;
 std::vector<VkImageMemoryBarrier> image_barriers;
 std::array<VkFormat,9> pass_formats{};
 bool render_pass = false;
 UINT pass_targets = 0,pass_layers = 1;
 VkSampleCountFlagBits pass_samples = VK_SAMPLE_COUNT_1_BIT;
 std::unordered_map<PipelineKey,Pipeline,PipelineHash> pipelines;
 std::unordered_map<std::string,uint64_t> state_keys;
 std::unordered_map<ImageLayoutKey,std::array<UINT,2>,ImageLayoutHash> image_layouts;
 std::vector<VkClearRect> clear_rects;
 std::unordered_map<ShaderKey,Shader,ShaderHash,ShaderEqual> shader_cache;
 std::unordered_map<uint64_t,ShaderBytecode> so_shaders;
 Shader *evictable=nullptr;
 std::unordered_map<RenderPassKey,VkRenderPass,RenderPassHash> render_passes;
 std::array<Shader *,ShaderStageCount> shaders{};
 std::array<std::array<Resource *,16>,ShaderStageCount> cb{};
 std::array<std::array<UINT,16>,ShaderStageCount> cb_first{},cb_count{};
 std::array<std::array<Sampler *,16>,ShaderStageCount> samplers{};
 std::array<std::array<View *,128>,ShaderStageCount> textures{};
 std::array<UnorderedView *,UavSlots> compute_uavs{},pixel_uavs{};
 std::array<Resource *,4> so_targets{};
 std::array<VertexBinding,32> vertices{};
 UINT vertex_mask = 0;
 Resource *indices = nullptr;
 UINT index_offset = 0, index_size = 0;
 Layout *layout = nullptr;
 Blend *blend = nullptr;
 Depth *depth = nullptr;
 Raster *raster = nullptr;
 std::array<View *,8> targets{};
 UINT target_count = 0;
 View *depth_view = nullptr;
 bool targets_dirty = true;
 std::array<VkFormat,9> draw_formats{};
 UINT draw_width = 0,draw_height = 0,draw_layers = 1;
 VkSampleCountFlagBits draw_samples = VK_SAMPLE_COUNT_1_BIT;
 D3D10_DDI_PRIMITIVE_TOPOLOGY topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
 std::array<D3D10_DDI_VIEWPORT,16> viewports{}; UINT viewport_count = 0;
 std::array<D3D10_DDI_RECT,16> scissors{}; UINT scissor_count = 0;
 float blend_color[4]{};
 UINT sample_mask = ~0u, stencil_ref = 0;
 bool recording = false;
 HRESULT failure = S_OK;
 UINT last_rotation = 0;
 ULONGLONG rotation_check = 0;
 Storage dummy_buffer;
 Storage dummy_xfb_buffer;
 Resource dummy_image;
 View dummy_view;
 Sampler dummy_sampler;
 std::vector<Query *> active_queries;
 Query *predicate=nullptr;
 bool predicate_value=false,predicate_resolved=false,predicate_pass=true;
 std::vector<Resource *> render_images;
 Storage readback_image;
 Shader blit_vertex,rotation_pixel,video_pixel;
};

template<class T, class H> static inline T *object(H h) { return static_cast<T *>(h.pDrvPrivate); }
static inline Device *dev(D3D10DDI_HDEVICE h) { return object<Device>(h); }
static inline Device *dev(DXGI_DDI_HDEVICE h) { return reinterpret_cast<Device *>(h); }
static inline Resource *res(D3D10DDI_HRESOURCE h) { return object<Resource>(h); }
static inline Resource *res(DXGI_DDI_HRESOURCE h) { return reinterpret_cast<Resource *>(h); }
static inline bool any_submitted(const Device *d) {
 if(d->submitted)return true;
 for(const auto &b:d->pending)if(b.submitted)return true;
 return false;
}
static inline Batch &latest_batch(Device *d) {
 Batch *best=static_cast<Batch *>(d);
 for(auto &b:d->pending)if(b.submitted>best->submitted)best=&b;
 return *best;
}
static inline void advance_batch(Device *d) {
 std::swap(static_cast<Batch &>(*d),d->pending[d->batch_cursor]);
 if(++d->batch_cursor==d->pending.size())d->batch_cursor=0;
}
void error(Device *, HRESULT);
bool check(Device *, VkResult);
bool flush(Device *,bool = false);
bool wddm_sync(Device *);
void flush_pending_clear(Device *,Storage &);
void flush_all_clears(Device *);
void drop_pending_clear(Device *,Storage *);
bool ready(Device *,uint64_t);
bool predicate_allows(Device *);
bool prepare_queries(Device *,bool);
void copy_region(Device *,Resource *,UINT,UINT,UINT,UINT,Resource *,UINT,const D3D10_DDI_BOX *);
bool wait_for(Device *,uint64_t,bool);
bool begin(Device *);
void end_pass(Device *);
VkRenderPass render_pass(Device *,const std::array<VkFormat,9> &,UINT,VkSampleCountFlagBits,const std::array<VkImageAspectFlags,9> & = {},const std::array<VkImageAspectFlags,9> & = {});
bool begin_pass(Device *,VkRenderPass,std::span<const VkImageView>,const std::array<VkFormat,9> &,UINT,UINT,UINT,UINT,VkSampleCountFlagBits,const VkClearValue * = nullptr,UINT = 0);
void access(Device *,Storage &,VkPipelineStageFlags,VkAccessFlags,bool = false,UINT = 0,UINT = VK_REMAINING_MIP_LEVELS,UINT = 0,UINT = VK_REMAINING_ARRAY_LAYERS);
static inline bool planar(DXGI_FORMAT f){return f==DXGI_FORMAT_NV12 || f==DXGI_FORMAT_P010;}
bool block_compressed(DXGI_FORMAT);
bool typeless(DXGI_FORMAT);
VkFormat format(DXGI_FORMAT);
unsigned pixel_bytes(DXGI_FORMAT);
VkImageAspectFlags aspects(DXGI_FORMAT);
bool buffer_create(Device *, Storage &, VkDeviceSize, VkBufferUsageFlags, bool readback = false, bool host_visible = true);
bool buffer_rename(Device *,Resource *);
void trim_cache(Device *);
void storage_destroy(Device *, Storage &);
void buffer_recycle(Device *,Storage &);
void storage_recycle(Device *,Storage &);
bool sync_memory(Device *,Storage &,bool,VkDeviceSize = 0,VkDeviceSize = VK_WHOLE_SIZE);
Storage *upload_space(Device *,VkDeviceSize,VkDeviceSize &);
bool clear_attachment(Device *,View *,const VkClearAttachment &);
bool restore_image(Device *,Resource *);
bool image_create(Device *, Resource *, uint64_t = 0, unsigned = 0);
bool image_layout(Device *,Resource *,UINT *,UINT *);
bool ubwc_image(Device *,Resource *,const A830_RESOURCE &);
void image_upload(Device *,Resource *,UINT,const D3D10_DDI_BOX *,const void *,UINT,UINT,const uint16_t *);
bool view_create(Device *, View *, bool = false, bool = false);
void view_destroy(Device *, View *);
View *blit_view(Device *,Resource *,UINT,bool);
void resource_changed(Device *,Resource *);
void view_changed(Device *,View *);
void set_constant_buffers(Device *,UINT,UINT,UINT,const D3D10DDI_HRESOURCE *,const UINT * = nullptr,const UINT * = nullptr);
bool draw(Device *, UINT, UINT, INT, UINT, UINT, bool, Resource * = nullptr, UINT = 0, bool = false);
bool dispatch(Device *,UINT,UINT,UINT,Resource * = nullptr,UINT = 0);
void create_resource(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATERESOURCE *,D3D10DDI_HRESOURCE,D3D10DDI_HRTRESOURCE,UINT);
void create_blend_state(Device *,const D3D11_1_DDI_BLEND_DESC *,D3D10DDI_HBLENDSTATE);
inline constexpr float blit_matrices[4][8]={{1,0,0,0,0,1,0,0},{0,1,0,0,-1,0,1,0},{-1,0,1,0,0,-1,1,0},{0,-1,1,0,1,0,0,0}};
HRESULT blit(Device *,View *,const std::array<View *,2> &,Shader *,const float *,UINT,const RECT &);
template<class IO> bool shader_create(Device *,Shader *,const UINT *,const IO *,unsigned,const StreamOutputDecl * = nullptr);
bool shader_create_so_passthrough(Device *, Shader *, const StreamOutputDecl &);
ShaderBytecode *shader_xfb_code(Device *, Shader *, Shader *);
void shader_release(Device *,Shader *);
bool initialize(Device *);
void destroy(Device *);
bool capture_present_image(Device *,Resource *);
HRESULT paging_queue(Device *);
HRESULT paging_result(Device *,HRESULT,UINT64);
bool make_resident(Device *,Resource *);
HRESULT WINAPI open_present_image(void *,void *,A830_IMAGE *);
HRESULT WINAPI query_present_image(void *,A830_IMAGE *);
void WINAPI close_present_image(void *,A830_IMAGE *);

#define DDI(slot,name) std::remove_pointer_t<decltype(D3D10DDI_DEVICEFUNCS::slot)> name;
#define DXGI(slot,name) std::remove_pointer_t<decltype(DXGI_DDI_BASE_FUNCTIONS::slot)> name;
#include "callbacks.inc"
#undef DXGI
#undef DDI
#define DDI(slot,name) std::remove_pointer_t<decltype(D3D11_1DDI_DEVICEFUNCS::slot)> name;
#define DDI11(slot,name) DDI(slot,name)
#define DXGI(slot,name)
#include "callbacks.inc"
#undef DXGI
#undef DDI11
#undef DDI
HRESULT APIENTRY retrieve_video(D3D10DDI_HDEVICE,UINT32,SIZE_T,void *,SIZE_T,void *);
void d3d11_functions(D3D11_1DDI_DEVICEFUNCS *);
void d3d11_functions(D3DWDDM2_2DDI_DEVICEFUNCS *);
namespace VideoDecode {void Clear(Device *,void *,const FLOAT *,const D3D10_DDI_RECT *,UINT);}
HRESULT APIENTRY _ResolveSharedResource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *);

bool shader_compatibility_code(Device *,Shader&,unsigned);
bool draw_native_graphics(Device *,UINT,UINT,INT,bool,UINT,UINT,bool&);
bool clear_native_surface(Device *,Resource *,const FLOAT[4],const D3D10_DDI_RECT *,UINT);
bool copy_native_surface(Device *,Resource *,UINT,UINT,Resource *,const D3D10_DDI_BOX *);
void release_native_binary(Device *,Shader&);
void release_graphics_batch(Device *,Batch&,bool);
bool acquire_graphics_batch(Device *);
bool submit_graphics_batch(Device *);
