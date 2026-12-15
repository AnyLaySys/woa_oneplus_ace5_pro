#include "umd.h"
#include "a830_buffers.h"
#include "a830_graphics.h"

using a830::GpuRange;
using a830::ShaderProgram;

void release_graphics_batch(Device *d, Batch& batch, bool destroy) {
    for (UINT handle : batch.retired_binaries)
        a830_release_buffer(d->allocation_handle, handle);
    batch.retired_binaries.clear();
    if (destroy && batch.graphics_commands.Handle) {
        a830_release_buffer(d->allocation_handle, batch.graphics_commands.Handle);
        batch.graphics_commands = {};
    }
}

void release_native_binary(Device *d, Shader& shader) {
    if (!shader.native_binary.Handle) return;
    if (d->graphics_words) {
        d->retired_binaries.push_back(shader.native_binary.Handle);
        shader.native_binary = {};
        return;
    }
    auto& latest = d->pending.submitted >= d->submitted ? d->pending : static_cast<Batch&>(*d);
    if (latest.submitted > d->completed) latest.retired_binaries.push_back(shader.native_binary.Handle);
    else a830_release_buffer(d->allocation_handle, shader.native_binary.Handle);
    shader.native_binary = {};
}

static GpuRange binary(Device *d, Shader& shader) {
    auto& storage = shader.native_binary;
    if (!storage.Handle) {
        const auto& code = shader.native_program->binary;
        unsigned bytes = unsigned(code.size() * sizeof(code.front()));
        if (!a830_allocate_buffer(d->allocation_handle, bytes, false, &storage)) return {};
        memcpy(reinterpret_cast<void*>(uintptr_t(storage.Map)), code.data(), bytes);
    }
    return {storage.Address, storage.Size};
}

static Resource* colorSurface(View *view) {
    if (!view || !view->resource || view->level || view->layer || view->layers != 1 ||
        (view->format != DXGI_FORMAT_R8G8B8A8_UNORM && view->format != DXGI_FORMAT_B8G8R8A8_UNORM)) return nullptr;
    auto r = view->resource;
    return r->dimension == D3D10DDIRESOURCE_TEXTURE2D && r->levels == 1 && r->layers == 1 &&
           r->samples == VK_SAMPLE_COUNT_1_BIT && r->storage.size <= UINT_MAX &&
           r->format == view->format && (r->storage.surface.address || (r->storage.external && r->pitch)) ? r : nullptr;
}

static A830Surface surface(Resource *r) {
    if (r->storage.surface.address) return r->storage.surface;
    return {r->storage.address,0,r->pitch,UINT(r->storage.size),0,0,0,6,0,0};
}

static void recordImageAccess(Device *d, Resource *r, VkPipelineStageFlags stages, VkAccessFlags mask) {
    auto& s = r->storage;
    s.stages = stages;
    s.access = mask;
    s.used = d->next_submit;
    if (s.external) d->shared_access[s.address] = {stages,mask,s.used,s.initialized};
}

static GpuRange bufferRange(Device* d, Resource* r, uint64_t offset) {
    if (!r || !r->storage.buffer || offset >= r->width) return {};
    VkDeviceMemoryOpaqueCaptureAddressInfo info{VK_STRUCTURE_TYPE_DEVICE_MEMORY_OPAQUE_CAPTURE_ADDRESS_INFO};
    info.memory = r->storage.memory;
    uint64_t address = d->vk.GetDeviceMemoryOpaqueCaptureAddress(d->device, &info);
    if (address < GPU_CLIENT_VA_BASE || address >= GPU_CLIENT_VA_END || r->width > GPU_CLIENT_VA_END-address) return {};
    return {address + offset, uint32_t(r->width-offset)};
}

static bool attributes(Device *d, a830::GraphicsState& state, unsigned inputs, UINT first, UINT count) {
    if (!d->layout || d->layout->elements.size() != inputs) return false;
    unsigned enabled = 0;
    for (const auto& e : d->layout->elements) {
        if (e.InputRegister >= inputs || e.InputSlot >= d->vertices.size() ||
            e.InputSlotClass != D3D10_DDI_INPUT_PER_VERTEX_DATA || e.InstanceDataStepRate) return false;
        const auto& binding = d->vertices[e.InputSlot];
        auto range = bufferRange(d,binding.resource,uint64_t(binding.stride)*first+binding.offset);
        if (!state.attribute(e.InputRegister,e.InputSlot,e.Format,e.AlignedByteOffset,range,binding.stride,count)) return false;
        enabled |= 1u << e.InputRegister;
    }
    return enabled == (1u << inputs)-1;
}

static constexpr unsigned commandOffset = 128;
static std::span<const uint32_t> batchEnd(bool tile) {
    static const auto linearEnd = a830::GraphicsState::finishTriangles();
    if (!tile) return linearEnd;
    static const auto tileEnd = [] {
        a830::GraphicsState state;
        state.storeColorTile();
        return state.data();
    }();
    return tileEnd;
}

bool submit_graphics_batch(Device *d) {
    auto& storage = d->graphics_commands;
    auto mapped = reinterpret_cast<uint32_t*>(uintptr_t(storage.Map));
    auto tail = mapped + commandOffset / 4 + d->graphics_words;
    const auto finish = batchEnd(d->graphics_tile);
    std::copy(finish.begin(),finish.end(),tail);
    MemoryBarrier();
    GPU_SUBMIT entry{storage.Handle,commandOffset,d->graphics_words+unsigned(finish.size()),0};
    if (!check(d,d->submit_graphics(d->queue,&entry,&d->native_fence))) return false;
    d->graphics_words = 0;
    d->submitted = d->next_submit++;
    std::swap(static_cast<Batch&>(*d), d->pending);
    return true;
}

bool draw_native_graphics(Device *d, UINT count, UINT first, bool& handled) {
    handled = false;
    bool strip = d->topology == D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    if ((!strip && d->topology != D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST) ||
        d->shaders[Geometry] || d->shaders[Hull] || d->shaders[Domain] || d->depth_view ||
        !d->active_queries.empty() || d->viewport_count != 1 || d->target_count != 1) return true;
    Resource* target = colorSurface(d->targets[0]);
    Shader* vs = d->shaders[Vertex] ? d->shaders[Vertex]->owner : nullptr;
    Shader* ps = d->shaders[Fragment] ? d->shaders[Fragment]->owner : nullptr;
    if (!target || !vs || !ps) return true;
    auto raster = d->raster ? &d->raster->desc : nullptr;
    if (raster && (raster->FillMode != D3D10_DDI_FILL_SOLID || raster->DepthBias ||
                   raster->SlopeScaledDepthBias || raster->DepthBiasClamp || !raster->DepthClipEnable)) return true;
    D3D11_RENDER_TARGET_BLEND_DESC blend{};
    blend.RenderTargetWriteMask = 15;
    if (d->blend) {
        const auto& rt = d->blend->desc.RenderTarget[0];
        if (d->blend->desc.AlphaToCoverageEnable || rt.LogicOpEnable) return true;
        blend = {rt.BlendEnable, D3D11_BLEND(rt.SrcBlend), D3D11_BLEND(rt.DestBlend), D3D11_BLEND_OP(rt.BlendOp),
                 D3D11_BLEND(rt.SrcBlendAlpha), D3D11_BLEND(rt.DestBlendAlpha), D3D11_BLEND_OP(rt.BlendOpAlpha),
                 rt.RenderTargetWriteMask};
    }
    const auto* vertex = vs->native_program.get();
    const auto* pixel = ps->native_program.get();
    if (!vertex || !pixel || !vertex->inputMask) return true;
    const auto& vp = d->viewports[0];
    a830::Scissor clip{0,0,target->width,target->height};
    if (raster && raster->ScissorEnable) {
        if (d->scissor_count != 1) return true;
        auto sc = d->scissors[0];
        clip = {unsigned(std::max(0L,sc.left)),unsigned(std::max(0L,sc.top)),
                std::min(target->width,unsigned(std::max(0L,sc.right))),
                std::min(target->height,unsigned(std::max(0L,sc.bottom)))};
        if (clip.right <= clip.left || clip.bottom <= clip.top) { handled = true; return true; }
    }
    Resource* image = nullptr;
    Sampler* sampler = nullptr;
    if (pixel->samplesTexture) {
        image = colorSurface(d->textures[Fragment][0]);
        sampler = d->samplers[Fragment][0];
        if (!image || !sampler || !sampler->native_clamp || surface(image).address == surface(target).address ||
            d->textures[Fragment][0]->resource->min_lod > 0) return true;
    }
    if (!d->layout || d->layout->elements.size() != (vertex->secondInputMask ? 2u : 1u)) return true;
    NativeGraphicsBindings bindings{};
    bindings.vs = vs->id;
    bindings.ps = ps->id;
    bindings.layout = d->layout->id;
    bindings.raster = d->raster ? d->raster->id : 0;
    bindings.blend = d->blend ? d->blend->id : 0;
    bindings.target = surface(target).address;
    bindings.texture = image ? surface(image).address : 0;
    bindings.target_resource = target;
    bindings.texture_resource = image;
    bindings.linear = sampler && sampler->native_linear;
    bindings.strip = strip;
    bindings.first = first;
    bindings.count = count;
    bindings.sample_mask = d->sample_mask;
    static_assert(sizeof(vp) == sizeof(bindings.viewport));
    memcpy(bindings.viewport.data(),&vp,sizeof(vp));
    memcpy(bindings.blend_color.data(),d->blend_color,sizeof(d->blend_color));
    const std::array scissor = {clip.left,clip.top,clip.right,clip.bottom};
    for (const auto& e : d->layout->elements) {
        if (e.InputRegister >= bindings.vertices.size() || e.InputSlot >= d->vertices.size()) return true;
        auto& vb = d->vertices[e.InputSlot];
        if (!vb.resource) return true;
        bindings.vertices[e.InputRegister] = {vb.resource,vb.resource->storage.buffer,vb.stride,vb.offset};
    }
    for (unsigned stage : {Vertex,Fragment}) {
        if (!(stage == Vertex ? vertex : pixel)->constantVectors) continue;
        auto cb = d->cb[stage][0];
        if (!cb) return true;
        bindings.constants[stage] = cb->storage.buffer;
        bindings.constant_resources[stage] = cb;
        bindings.constant_first[stage] = d->cb_first[stage][0];
        bindings.constant_count[stage] = d->cb_count[stage][0];
    }
    if (d->graphics_words && d->graphics_bindings == bindings) {
        bool changed = scissor != d->graphics_scissor;
        constexpr unsigned scissorWords = std::tuple_size_v<decltype(a830::GraphicsState::scissorPackets(clip))>;
        unsigned extra = (changed ? scissorWords : 0) + 4;
        if (d->graphics_words + extra + batchEnd(d->graphics_tile).size() <= (d->graphics_commands.Size-commandOffset)/4) {
            auto tail = reinterpret_cast<uint32_t*>(uintptr_t(d->graphics_commands.Map)) + commandOffset/4 + d->graphics_words;
            auto previousDraw = tail-4;
            if (changed) {
                const auto packets = a830::GraphicsState::scissorPackets(clip);
                tail = std::copy(packets.begin(),packets.end(),tail);
                d->graphics_scissor = scissor;
            }
            std::copy_n(previousDraw,4,tail);
            d->graphics_words += extra;
            handled = true;
            return true;
        }
    }
    a830::GraphicsState state;
    state.beginTriangles(d->recording || d->graphics_words || d->pending.submitted || d->submitted);
    if (!attributes(d,state,vertex->secondInputMask ? 2 : 1,first,count) ||
        !state.colorSurface(surface(target),target->width,target->height,blend.RenderTargetWriteMask,
                           target->format == DXGI_FORMAT_B8G8R8A8_UNORM) ||
        !state.raster({vp.TopLeftX,vp.TopLeftY,vp.Width,vp.Height,vp.MinDepth,vp.MaxDepth},clip,
                      raster ? D3D11_CULL_MODE(raster->CullMode) : D3D11_CULL_BACK,
                      raster && raster->FrontCounterClockwise) ||
        !state.blend(blend,{d->blend_color[0],d->blend_color[1],d->blend_color[2],d->blend_color[3]},d->sample_mask))
        return true;
    GpuRange vert = binary(d,*vs), frag = binary(d,*ps);
    if (!state.programs(*vertex,vert,*pixel,frag)) return true;
    for (unsigned stage : {Vertex,Fragment}) {
        const ShaderProgram& sh = stage == Vertex ? *vertex : *pixel;
        if (!sh.constantVectors) continue;
        auto range = bufferRange(d,d->cb[stage][0],d->cb_first[stage][0]);
        if (d->cb_count[stage][0]) range.bytes = std::min(range.bytes,d->cb_count[stage][0]);
        if (!state.constantBuffer(sh,range)) return true;
    }
    if (!target->storage.external && !target->storage.initialized)
        access(d,target->storage,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    if (image && !image->storage.external && !image->storage.initialized)
        access(d,image->storage,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
    if (!acquire_graphics_batch(d)) return false;
    auto& storage = d->graphics_commands;
    if (!storage.Handle && !a830_allocate_buffer(d->allocation_handle,16384,false,&storage)) return true;
    auto mapped = reinterpret_cast<uint32_t*>(uintptr_t(storage.Map));
    if (image && !state.texture2D(surface(image),image->width,image->height,
                                  sampler->native_linear,{storage.Address,commandOffset},
                                  {mapped,commandOffset/4},image->format == DXGI_FORMAT_B8G8R8A8_UNORM)) return true;
    bool tile = target->storage.surface.flagsAddress && state.loadColorTile(surface(target),target->width,target->height,
                                                                          target->format == DXGI_FORMAT_B8G8R8A8_UNORM);
    state.drawTriangles(count,strip);
    auto& words = state.data();
    if ((words.size()+batchEnd(tile).size())*4 > storage.Size-commandOffset) return true;
    memcpy(mapped+commandOffset/4,words.data(),words.size()*4);
    d->graphics_words = unsigned(words.size());
    d->graphics_tile = tile;
    d->graphics_bindings = bindings;
    d->graphics_scissor = scissor;
    auto serial = d->next_submit;
    for (const auto& e : d->layout->elements) d->vertices[e.InputSlot].resource->storage.used = serial;
    if (vertex->constantVectors) d->cb[Vertex][0]->storage.used = serial;
    if (pixel->constantVectors) d->cb[Fragment][0]->storage.used = serial;
    if (image) recordImageAccess(d,image,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
    recordImageAccess(d,target,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    target->storage.discarded = 0;
    handled = true;
    return true;
}
