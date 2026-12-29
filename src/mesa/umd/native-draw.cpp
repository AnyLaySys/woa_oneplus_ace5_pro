#include "umd.h"
#include "a830_buffers.h"
#include "a830_graphics.h"

using a830::GpuRange;
using a830::ShaderProgram;

static constexpr unsigned maxDescriptors = 64;
static constexpr unsigned descriptorStride = 256;
static constexpr unsigned commandOffset = maxDescriptors * descriptorStride;
static constexpr unsigned batchBytes = 65536;
static constexpr unsigned maxCommandWords = (batchBytes - commandOffset) / 4;

void release_graphics_batch(Device *d, Batch& batch, bool destroy) {
    for (UINT handle : batch.retired_binaries)
        a830_release_buffer(d->allocation_handle, handle);
    batch.retired_binaries.clear();
    batch.graphics_words = 0;
    batch.graphics_descriptors = 0;
    batch.graphics_open = false;
    batch.graphics_tile = false;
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
    auto& latest = latest_batch(d);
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

static bool hasNativeSurface(const Resource *r) {
    return r && r->dimension == D3D10DDIRESOURCE_TEXTURE2D && r->levels == 1 && r->layers == 1 &&
           r->samples == VK_SAMPLE_COUNT_1_BIT && r->storage.size <= UINT_MAX &&
           (r->storage.surface.address || (r->storage.external && r->pitch));
}

static Resource* colorSurface(View *view,bool sampled=false) {
    if (!view || !view->resource || view->level || view->layer || view->layers != 1 ||
        (view->format != DXGI_FORMAT_R8G8B8A8_UNORM && view->format != DXGI_FORMAT_B8G8R8A8_UNORM &&
         view->format != DXGI_FORMAT_R8_UNORM && view->format != DXGI_FORMAT_A8_UNORM && !(sampled && view->format == DXGI_FORMAT_B5G6R5_UNORM))) return nullptr;
    auto r = view->resource;
    return hasNativeSurface(r) && format(view->format) == r->vkformat ? r : nullptr;
}

static A830Surface surface(Resource *r) {
    if (r->storage.surface.address) return r->storage.surface;
    return {r->storage.address,0,r->pitch,UINT(r->storage.size),0,0,0,6,0,0};
}

static uint32_t packRgba(const FLOAT color[4]) {
    auto unorm8 = [](float v) -> uint32_t {
        if (!(v > 0.0f)) return 0;
        if (v >= 1.0f) return 255;
        return uint32_t(v * 255.0f + 0.5f);
    };
    return unorm8(color[0]) | (unorm8(color[1]) << 8) | (unorm8(color[2]) << 16) | (unorm8(color[3]) << 24);
}

static void recordImageAccess(Device *d, Resource *r, VkPipelineStageFlags stages, VkAccessFlags mask) {
    auto& s = r->storage;
    s.stages = stages;
    s.access = mask;
    s.used = d->next_submit;
    if (s.external) d->shared_access[s.address] = {stages,mask,s.used,s.initialized};
}

static GpuRange bufferRange(Resource* r, uint64_t offset) {
    if (!r || !r->storage.buffer || offset >= r->width) return {};
    uint64_t address = r->storage.address;
    if (address < GPU_CLIENT_VA_BASE || address >= GPU_CLIENT_VA_END || r->width > GPU_CLIENT_VA_END-address) return {};
    return {address + offset, uint32_t(r->width-offset)};
}

static unsigned attributeElementBytes(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R16G16_FLOAT: return 4;
    case DXGI_FORMAT_R16G16_UINT: return 4;
    case DXGI_FORMAT_R16G16_SINT: return 4;
    case DXGI_FORMAT_R16G16_UNORM: return 4;
    case DXGI_FORMAT_R16G16_SNORM: return 4;
    case DXGI_FORMAT_R32_UINT: return 4;
    case DXGI_FORMAT_R32_SINT: return 4;
    case DXGI_FORMAT_R32G32_UINT: return 8;
    case DXGI_FORMAT_R32G32_SINT: return 8;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8;
    case DXGI_FORMAT_R8G8B8A8_UINT: return 4;
    case DXGI_FORMAT_R16_SINT: return 2;
    case DXGI_FORMAT_R16_UINT: return 2;
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM: return 4;
    case DXGI_FORMAT_R32G32_FLOAT: return 8;
    case DXGI_FORMAT_R32G32B32_FLOAT: return 12;
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
    default: return 0;
    }
}

static bool attributesFit(const Device *d, uint64_t minVertices) {
    for (const auto& e : d->layout->elements) {
        unsigned elemBytes = attributeElementBytes(e.Format);
        const auto& vb = d->vertices[e.InputSlot];
        if (!elemBytes || !vb.resource || vb.offset >= vb.resource->width) return false;
        uint64_t available = vb.resource->width - vb.offset;
        uint64_t needed = uint64_t(vb.stride) * (minVertices - 1) + e.AlignedByteOffset + elemBytes;
        if (needed > available) return false;
    }
    return true;
}

static bool attributes(Device *d, a830::GraphicsState& state, unsigned inputs, unsigned mask, uint64_t minVertices, unsigned instances, const NativeGraphicsBindings& bindings) {
    if (!d->layout) return false;
    unsigned enabled = 0;
    for (const auto& e : d->layout->elements) {
        if (e.InputRegister>=inputs || !(mask & (1u<<e.InputRegister)))continue;
        if (e.InputSlot >= d->vertices.size() ||
            (e.InputSlotClass != D3D10_DDI_INPUT_PER_VERTEX_DATA && e.InputSlotClass != D3D10_DDI_INPUT_PER_INSTANCE_DATA)) return false;
        const auto& binding = d->vertices[e.InputSlot];
        auto range = bufferRange(binding.resource,bindings.vertices[e.InputRegister].offset);
        bool instanced = e.InputSlotClass == D3D10_DDI_INPUT_PER_INSTANCE_DATA;
        uint64_t elements = minVertices;
        if (instanced) elements = e.InstanceDataStepRate ? (instances-1)/e.InstanceDataStepRate+1 : 1;
        if (!state.attribute(e.InputRegister,e.InputSlot,e.Format,e.AlignedByteOffset,range,binding.stride,
                             elements,instanced,e.InstanceDataStepRate)) return false;
        enabled |= 1u << e.InputRegister;
    }
    return enabled == mask;
}

static std::span<const uint32_t> batchEnd(bool tile) {
    static const auto linearEnd = a830::GraphicsState::finishTriangles();
    if (!tile) return linearEnd;
    static const auto tileEnd = [] {
        a830::GraphicsState state;
        state.storeColorTile();
        return std::vector<uint32_t>(state.data().begin(),state.data().end());
    }();
    return tileEnd;
}

static void close_graphics_pass(Device *d) {
    if (!d->graphics_open) return;
    auto mapped = reinterpret_cast<uint32_t*>(uintptr_t(d->graphics_commands.Map));
    const auto finish = batchEnd(d->graphics_tile);
    std::copy(finish.begin(),finish.end(),mapped + commandOffset / 4 + d->graphics_words);
    d->graphics_words += unsigned(finish.size());
    d->graphics_open = false;
    d->graphics_tile = false;
}

bool submit_graphics_batch(Device *d) {
    close_graphics_pass(d);
    auto& storage = d->graphics_commands;
    MemoryBarrier();
    GPU_SUBMIT entry{storage.Handle,commandOffset,d->graphics_words,0};
    if (!check(d,d->submit_graphics(d->queue,&entry,&d->native_fence))) return false;
    d->graphics_words = 0;
    d->graphics_descriptors = 0;
    d->submitted = d->next_submit++;
    advance_batch(d);
    return true;
}

static bool append_native_commands(Device *d, std::span<const uint32_t> words) {
    if (words.empty() || words.size() > maxCommandWords) return false;
    unsigned closeWords = d->graphics_open ? unsigned(batchEnd(d->graphics_tile).size()) : 0;
    if (d->graphics_words && d->graphics_words + closeWords + words.size() > maxCommandWords) {
        if (!submit_graphics_batch(d)) return false;
        closeWords = 0;
    }
    if (!d->graphics_words) {
        if (!acquire_graphics_batch(d)) return false;
        if (!d->graphics_commands.Handle &&
            !a830_allocate_buffer(d->allocation_handle,batchBytes,false,&d->graphics_commands))
            return false;
    }
    close_graphics_pass(d);
    auto mapped = reinterpret_cast<uint32_t*>(uintptr_t(d->graphics_commands.Map));
    memcpy(mapped + commandOffset / 4 + d->graphics_words,words.data(),words.size() * 4);
    d->graphics_words += unsigned(words.size());
    return true;
}

template<class Visit>
static void drawBuffers(Device *d, const ShaderProgram& vertex, const ShaderProgram& pixel, bool indexed, Visit visit) {
    unsigned seen = 0;
    for (const auto& e : d->layout->elements) {
        if (e.InputSlot >= 32 || (seen & (1u << e.InputSlot))) continue;
        seen |= 1u << e.InputSlot;
        visit(d->vertices[e.InputSlot].resource->storage,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
    }
    if (indexed) visit(d->indices->storage,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_INDEX_READ_BIT);
    if (pixel.texelPair) visit(d->textures[Fragment][0]->resource->storage,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
    for (unsigned i=0; i<vertex.lengths.size(); ++i) {
        if (vertex.lengths[i]) visit(d->cb[Vertex][i]->storage,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,VK_ACCESS_UNIFORM_READ_BIT);
        if (pixel.lengths[i]) visit(d->cb[Fragment][i]->storage,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_UNIFORM_READ_BIT);
    }
}

static void recordDrawResources(Device *d, const ShaderProgram& vertex, const ShaderProgram& pixel,
                                Resource *target, Resource *image, bool indexed) {
    auto serial = d->next_submit;
    drawBuffers(d,vertex,pixel,indexed,[serial](Storage& s,VkPipelineStageFlags stage,VkAccessFlags mask) {
        s.used=serial;
        s.stages|=stage;
        s.access|=mask;
    });
    if (image && image->levels>1) {
        auto& storage=image->storage;
        unsigned level=d->textures[Fragment][pixel.textureSlot]->level;
        auto& accessState=storage.subresources[level];
        accessState.stages=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        accessState.mask=VK_ACCESS_SHADER_READ_BIT;
        storage.used=accessState.used=serial;
        storage.stages|=accessState.stages;
        storage.access|=accessState.mask;
        image=nullptr;
    }
    if (pixel.twoTextures) recordImageAccess(d,d->textures[Fragment][1]->resource,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
    if (image) recordImageAccess(d,image,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
    if (!target) return;
    recordImageAccess(d,target,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    target->storage.discarded = 0;
}

bool draw_native_graphics(Device *d, UINT count, UINT first, INT bias, bool indexed, UINT instances, UINT firstInstance, bool& handled) {
    handled = false;
    if (d->basic_ui) {
        if (d->depth_view || instances!=1 || firstInstance || !d->layout || d->layout->elements.size()>2) return true;
        for (const auto& e:d->layout->elements) {
            if (e.InputSlotClass!=D3D10_DDI_INPUT_PER_VERTEX_DATA || e.InstanceDataStepRate) return true;
            switch (e.Format) {
            case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32G32_FLOAT:
            case DXGI_FORMAT_R32G32B32_FLOAT: case DXGI_FORMAT_R32G32B32A32_FLOAT:
            case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM: break;
            default: return true;
            }
        }
    }
    bool only=!d->target_count && d->depth_view && d->depth && d->depth->desc.StencilEnable;
    bool strip = d->topology == D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    if ((!strip && d->topology != D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST) ||
        d->shaders[Geometry] || d->shaders[Hull] || d->shaders[Domain] ||
        (d->depth_view && (!d->depth || d->depth->desc.DepthEnable)) ||
        !d->active_queries.empty() || d->viewport_count != 1 || (!only && d->target_count != 1)) return true;
    Resource* target = only ? d->depth_view->resource : colorSurface(d->targets[0]);
    A830Surface maskSurface{};
    if (!only && !target && d->depth_view && d->depth->desc.StencilEnable && d->targets[0]) {
        auto view=d->targets[0];
        auto r=view->resource;
        if (!r || view->format!=DXGI_FORMAT_R8_UNORM || view->level || view->layer || view->layers!=1 ||
            (r->samples!=VK_SAMPLE_COUNT_4_BIT && r->samples!=VK_SAMPLE_COUNT_8_BIT) ||
            r->vkformat!=VK_FORMAT_R8_UNORM || r->layers!=1 || r->levels!=1 || r->storage.external ||
            r->backing || !r->storage.image || !d->image_mip || !d->image_mip(r->storage.image,0,&maskSurface) ||
            maskSurface.tileMode!=3 || !a830::validSurface(maskSurface,r->width,r->height,unsigned(r->samples))) return true;
        target=r;
    }
    Shader* vs = d->shaders[Vertex] ? d->shaders[Vertex]->owner : nullptr;
    Shader* ps = d->shaders[Fragment] ? d->shaders[Fragment]->owner : nullptr;
    if (only && !d->shaders[Fragment]) {
        ps=&d->stencil_shader;
        if (!ps->native_program) {
            constexpr uint32_t code[]={0x50,3,0x0100003e};
            auto empty=std::make_unique<a830::ShaderProgram>();
            if (!a830::compileShader(code,*empty)) return true;
            ps->native_program=std::move(empty);
        }
    }
    if (!target || !vs || !ps) return true;
    Resource* stencil=nullptr;
    A830Surface zs{};
    if (d->depth_view && d->depth->desc.StencilEnable) {
        auto view=d->depth_view;
        stencil=view->resource;
        if (!stencil || (!only && stencil==target) || !d->image_mip || !stencil->storage.image || stencil->storage.external ||
            stencil->backing || view->layer || view->level || view->layers!=1 || stencil->levels!=1 ||
            view->format!=DXGI_FORMAT_D24_UNORM_S8_UINT || stencil->vkformat!=VK_FORMAT_D24_UNORM_S8_UINT ||
            stencil->samples!=target->samples || stencil->width!=target->width || stencil->height!=target->height ||
            !d->image_mip(stencil->storage.image,0,&zs) || zs.tileMode!=3 ||
            !a830::validSurface(zs,stencil->width,stencil->height,4*unsigned(stencil->samples)) || zs.pitch>=1u<<20 ||
            zs.flagsPitch>=8192 || zs.flagsBytes>=1u<<24) return true;
    }
    if (!only && target->storage.clear_pending &&
        (target->storage.clear_pending != VK_IMAGE_ASPECT_COLOR_BIT || target->storage.clear_level ||
         target->storage.clear_layer || target->storage.clear_layers != 1)) return true;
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
    if (!vertex || !pixel || !vertex->inputMask || only!=pixel->stencilOnly) return true;
    if (only) blend={};
    if (bool(pixel->secondary)!=bool(d->blend && d->blend->dual)) return true;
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
    if (!(vp.Width > 0 && vp.Height > 0 && std::isfinite(vp.TopLeftX) && std::isfinite(vp.TopLeftY) &&
          std::isfinite(vp.Width) && std::isfinite(vp.Height))) return true;
    if (vp.TopLeftX != 0 || vp.TopLeftY != 0 || vp.Width != target->width || vp.Height != target->height) {
        auto bound = [](float value, unsigned limit) {
            return unsigned(std::clamp(value,0.0f,float(limit)));
        };
        a830::Scissor area{
            std::max(clip.left,bound(vp.TopLeftX,target->width)),
            std::max(clip.top,bound(vp.TopLeftY,target->height)),
            std::min(clip.right,bound(std::ceil(vp.TopLeftX+vp.Width),target->width)),
            std::min(clip.bottom,bound(std::ceil(vp.TopLeftY+vp.Height),target->height))
        };
        if (area.right <= area.left || area.bottom <= area.top) { handled = true; return true; }
        clip=area;
    }
    A830Surface dstSurface = only ? zs : maskSurface.address ? maskSurface : surface(target);
    bool alpha = target->vkformat == VK_FORMAT_A8_UNORM_KHR;
    bool red = alpha || target->vkformat == VK_FORMAT_R8_UNORM;
    if (!only && !maskSurface.address && !a830::validSurface(dstSurface,target->width,target->height,red?1:4)) return true;
    if (red) blend.RenderTargetWriteMask &= alpha ? 8 : 1;
    if (red && target->storage.clear_pending) {
        flush_pending_clear(d,target->storage);
        if (FAILED(d->failure)) return false;
    }
    Resource* image = nullptr;
    Sampler* sampler = nullptr;
    A830Surface texSurface{};
    unsigned cpp = 4;
    unsigned imageWidth=0,imageHeight=0;
    GpuRange table{};
    uint32_t samplerWord=0;
    if (pixel->texelPair) {
        auto t=d->textures[Fragment][0];
        if (!t || !t->resource || t->format!=DXGI_FORMAT_R8_UINT) return true;
        table=bufferRange(t->resource,t->first);
        if (!table.contains(t->count?t->count:1,1)) return true;
        if (t->count) table.bytes=t->count;
    }
    auto acceptsSampler = [&](const Sampler* s, unsigned slot) {
        if (!s || !s->native_valid) return false;
        return !(pixel->biasMask & (1u<<slot)) || ((s->native_word>>2)&3u)==((s->native_word>>4)&3u);
    };
    if (pixel->samplesTexture || pixel->texelPair) {
        View* view=d->textures[Fragment][pixel->texelPair?1:pixel->textureSlot];
        image = colorSurface(view,true);
        bool mip = !image && view && view->resource && view->resource->levels>1 && view->level<32 &&
                   view->level<view->resource->storage.subresources.size() && view->levels==1 && view->layers==1 &&
                   !view->layer && view->resource->storage.subresources[view->level].initialized &&
                   !view->resource->storage.clear_pending && !view->resource->backing && !pixel->texelPair &&
                   view->resource->generation==view->generation && view->mip.address &&
                   format(view->format)==view->resource->vkformat;
        if (mip) image=view->resource;
        sampler = d->samplers[Fragment][pixel->textureSlot];
        if (!image || image->min_lod > 0) return true;
        if (pixel->samplesTexture && !acceptsSampler(sampler,0)) return true;
        samplerWord=pixel->texelPair?a830::GraphicsState::defaultSamplerWord(false):sampler->native_word;
        cpp = image->vkformat == VK_FORMAT_A8_UNORM_KHR ? 0 : image->vkformat == VK_FORMAT_R8_UNORM ? 1 : image->vkformat == VK_FORMAT_R5G6B5_UNORM_PACK16 ? 2 : 4;
        imageWidth=std::max(1u,image->width>>view->level);
        imageHeight=std::max(1u,image->height>>view->level);
        texSurface = mip ? view->mip : surface(image);
        if (texSurface.address == dstSurface.address || !a830::validSurface(texSurface,imageWidth,imageHeight,cpp)) return true;
    }
    Resource* second=nullptr;
    A830Surface secondSurface{};
    unsigned secondCpp=4, secondSampler=0;
    if (pixel->twoTextures) {
        second=colorSurface(d->textures[Fragment][1],true);
        auto ss=d->samplers[Fragment][1];
        if (!second || !acceptsSampler(ss,1) || second->min_lod>0) return true;
        secondSurface=surface(second);
        secondCpp=second->vkformat==VK_FORMAT_A8_UNORM_KHR?0:second->vkformat==VK_FORMAT_R8_UNORM?1:second->vkformat==VK_FORMAT_R5G6B5_UNORM_PACK16?2:4;
        if (secondSurface.address==dstSurface.address || !a830::validSurface(secondSurface,second->width,second->height,secondCpp)) return true;
        secondSampler=ss->native_word;
    }
    const bool sharedInput = (image && image->storage.external) || (second && second->storage.external);
    if (d->desktop_compositor && (sharedInput || target->storage.external)) return true;
    if (d->basic_ui && (red || d->layout->elements.size()!=vertex->inputCount ||
        (image && (image->levels!=1 || cpp!=4)))) return true;
    if (!d->layout) return true;
    GpuRange indexRange{};
    if (indexed) {
        if (!d->indices || (d->index_size != 2 && d->index_size != 4)) return true;
        indexRange = bufferRange(d->indices,d->index_offset);
        if (!indexRange.contains((uint64_t(first) + count) * d->index_size,d->index_size)) return true;
    }
    NativeGraphicsBindings bindings{};
    bindings.vs = vs->id;
    bindings.ps = ps->id;
    bindings.layout = d->layout->id;
    bindings.raster = d->raster ? d->raster->id : 0;
    bindings.blend = d->blend ? d->blend->id : 0;
    bindings.target = dstSurface.address;
    bindings.texture = image ? texSurface.address : 0;
    bindings.target_resource = target;
    bindings.texture_resource = image;
    bindings.sampler_word = samplerWord;
    bindings.strip = strip;
    bindings.indexed = indexed;
    bindings.sample_mask = d->sample_mask;
    if (indexed) bindings.indices = {d->indices,d->indices->storage.buffer,d->index_offset,d->index_size};
    static_assert(sizeof(vp) == sizeof(bindings.viewport));
    memcpy(bindings.viewport.data(),&vp,sizeof(vp));
    memcpy(bindings.blend_color.data(),d->blend_color,sizeof(d->blend_color));
    const std::array scissor = {clip.left,clip.top,clip.right,clip.bottom};
    for (const auto& e : d->layout->elements) {
        if (e.InputRegister >= bindings.vertices.size() || e.InputSlot >= d->vertices.size()) return true;
        auto& vb = d->vertices[e.InputSlot];
        if (!vb.resource) return true;
        uint64_t offset=vb.offset;
        if (firstInstance && e.InputSlotClass==D3D10_DDI_INPUT_PER_INSTANCE_DATA) {
            if (e.InstanceDataStepRate!=1) return true;
            offset+=uint64_t(firstInstance)*vb.stride;
            if (offset>=vb.resource->width) return true;
        }
        bindings.vertices[e.InputRegister] = {vb.resource,vb.resource->storage.buffer,vb.stride,UINT(offset)};
    }
    std::array<std::array<GpuRange,2>,2> cbRanges{};
    for (unsigned stage : {Vertex,Fragment}) {
        const ShaderProgram& sh = stage == Vertex ? *vertex : *pixel;
        for (unsigned i=0; i<sh.lengths.size(); ++i) {
            if (!sh.lengths[i]) continue;
            auto cb = d->cb[stage][i];
            auto range = bufferRange(cb,d->cb_first[stage][i]);
            if (d->cb_count[stage][i]) range.bytes = std::min(range.bytes,d->cb_count[stage][i]);
            if (!range.contains(sh.lengths[i]*16,16)) return true;
            cbRanges[stage][i] = range;
            bindings.constants[stage][i] = cb->storage.buffer;
            bindings.constant_resources[stage][i] = cb;
            bindings.constant_first[stage][i] = d->cb_first[stage][i];
            bindings.constant_count[stage][i] = d->cb_count[stage][i];
        }
    }
    uint32_t vertexOffset = indexed ? uint32_t(bias) : first;
    uint64_t minVertices = indexed ? 1ull : uint64_t(first) + count;
    if (stencil) {
        if (stencil->storage.clear_pending) flush_pending_clear(d,stencil->storage);
        if (!stencil->storage.initialized)
            access(d,stencil->storage,VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                   VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    }
    if (second && second->storage.clear_pending) flush_pending_clear(d,second->storage);
    if (image && image->storage.clear_pending) {
        flush_pending_clear(d,image->storage);
        if (FAILED(d->failure)) return false;
    }
    bool clearTarget = !only && (target->storage.clear_pending & VK_IMAGE_ASPECT_COLOR_BIT) != 0;
    uint32_t clearRgba = clearTarget ? packRgba(target->storage.clear_value.color.float32) : 0;
    if (!only && !clearTarget && !target->storage.external && !target->storage.initialized)
        access(d,target->storage,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    bool uploaded = false;
    auto prepareTexture = [&](Resource *r, unsigned level) {
        if (!r || r->storage.external || FAILED(d->failure)) return;
        auto& s = r->storage;
        auto previous = s.subresources.empty() ? s.access : s.subresources[level].mask;
        bool written = (previous & (VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT)) != 0;
        if (!written && (r->levels != 1 || s.initialized)) return;
        access(d,s,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,false,level,1,0,1);
        uploaded |= written;
    };
    prepareTexture(second,0);
    prepareTexture(image,image && image->levels>1 ? d->textures[Fragment][pixel->textureSlot]->level : 0);
    drawBuffers(d,*vertex,*pixel,indexed,[&](Storage& s,VkPipelineStageFlags,VkAccessFlags) {
        constexpr VkAccessFlags writes=VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT |
            VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
        if (!(s.access & writes) || FAILED(d->failure)) return;
        access(d,s,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
               VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
               VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
        uploaded = true;
    });
    if (FAILED(d->failure)) return false;
    const bool sharedChange = sharedInput && (!d->graphics_open || second ||
        d->graphics_bindings.texture != bindings.texture ||
        d->graphics_bindings.texture_resource != bindings.texture_resource ||
        d->graphics_bindings.target != bindings.target ||
        d->graphics_bindings.target_resource != target);
    if (!sharedChange && !stencil && !clearTarget && !second && !pixel->texelPair && !firstInstance && instances==1 && d->graphics_open &&
        d->graphics_bindings.samePipeline(bindings) && attributesFit(d,minVertices)) {
        bool texChanged = image && (d->graphics_bindings.texture != bindings.texture ||
                                    d->graphics_bindings.texture_resource != bindings.texture_resource ||
                                    d->graphics_bindings.sampler_word != bindings.sampler_word);
        bool cbChanged[2]{};
        for (unsigned stage : {Vertex,Fragment}) {
            const ShaderProgram& sh = stage == Vertex ? *vertex : *pixel;
            cbChanged[stage] = sh.constantVectors &&
                (d->graphics_bindings.constants[stage] != bindings.constants[stage] ||
                 d->graphics_bindings.constant_resources[stage] != bindings.constant_resources[stage] ||
                 d->graphics_bindings.constant_first[stage] != bindings.constant_first[stage] ||
                 d->graphics_bindings.constant_count[stage] != bindings.constant_count[stage]);
        }
        unsigned finishWords = unsigned(batchEnd(d->graphics_tile).size());
        auto mapped = reinterpret_cast<uint32_t*>(uintptr_t(d->graphics_commands.Map));
        bool vbChanged = d->graphics_bindings.vertices != bindings.vertices;
        if (!vbChanged && !texChanged && !cbChanged[0] && !cbChanged[1]) {
            bool scChanged = scissor != d->graphics_scissor;
            bool voChanged = vertexOffset != d->graphics_vertex_offset;
            unsigned drawWords = indexed ? 8u : 4u;
            unsigned extra = (scChanged ? 6u : 0u) + (voChanged ? 2u : 0u) + drawWords;
            if (d->graphics_words + extra + finishWords <= maxCommandWords) {
                auto tail = mapped + commandOffset / 4 + d->graphics_words;
                if (scChanged) {
                    const auto packets = a830::GraphicsState::scissorPackets(clip);
                    tail = std::copy(packets.begin(),packets.end(),tail);
                    d->graphics_scissor = scissor;
                }
                if (voChanged) {
                    const auto packets = a830::GraphicsState::vertexOffsetPackets(vertexOffset);
                    tail = std::copy(packets.begin(),packets.end(),tail);
                    d->graphics_vertex_offset = vertexOffset;
                }
                if (indexed) {
                    const auto packets = a830::GraphicsState::drawIndexedPackets(count,first,indexRange,d->index_size,strip);
                    std::copy(packets.begin(),packets.end(),tail);
                } else {
                    const auto packets = a830::GraphicsState::drawAutoPackets(count,strip);
                    std::copy(packets.begin(),packets.end(),tail);
                }
                d->graphics_words += extra;
                recordDrawResources(d,*vertex,*pixel,target,image,indexed);
                handled = true;
                return d->transient_bytes < 67108864 || submit_graphics_batch(d);
            }
        } else if (!texChanged || d->graphics_descriptors < maxDescriptors) {
            auto& storage = d->graphics_commands;
            auto tail = mapped + commandOffset / 4 + d->graphics_words;
            unsigned available = maxCommandWords - d->graphics_words - finishWords;
            a830::GraphicsState patch(available >= 256 ? tail : nullptr,256);
            bool patchOk = !vbChanged || attributes(d,patch,vertex->inputCount,vertex->inputMask,minVertices,instances,bindings);
            if (patchOk && texChanged) {
                unsigned slotOffset = d->graphics_descriptors * descriptorStride;
                patchOk = patch.texture2D(texSurface,imageWidth,imageHeight,samplerWord,
                                          {storage.Address + slotOffset,descriptorStride},
                                          {mapped + slotOffset / 4,descriptorStride / 4},
                                          image->vkformat == VK_FORMAT_B8G8R8A8_UNORM,cpp,table);
            }
            for (unsigned stage : {Vertex,Fragment}) {
                if (patchOk && cbChanged[stage])
                    patchOk = patch.constantBuffer(stage == Vertex ? *vertex : *pixel,cbRanges[stage]);
            }
            if (patchOk) {
                if (scissor != d->graphics_scissor) patch.setScissor(clip);
                if (vertexOffset != d->graphics_vertex_offset) patch.setVertexOffset(vertexOffset);
                if (indexed) patchOk = patch.drawIndexed(count,first,indexRange,d->index_size,strip);
                else patch.drawTriangles(count,strip);
            }
            const auto& words = patch.data();
            if (patchOk && d->graphics_words + words.size() + finishWords <= maxCommandWords) {
                if (tail != words.data()) memcpy(tail,words.data(),words.size() * 4);
                d->graphics_words += unsigned(words.size());
                if (texChanged) d->graphics_descriptors++;
                d->graphics_bindings = bindings;
                d->graphics_scissor = scissor;
                d->graphics_vertex_offset = vertexOffset;
                recordDrawResources(d,*vertex,*pixel,target,image,indexed);
                handled = true;
                return d->transient_bytes < 67108864 || submit_graphics_batch(d);
            }
        }
    }
    GpuRange vert = binary(d,*vs), frag = binary(d,*ps);
    bool targetBgra = target->vkformat == VK_FORMAT_B8G8R8A8_UNORM;
    a830::GraphicsState checkState;
    if (!attributes(d,checkState,vertex->inputCount,vertex->inputMask,minVertices,instances,bindings) ||
        (!only && !checkState.colorSurface(dstSurface,target->width,target->height,blend.RenderTargetWriteMask,targetBgra,red,alpha)) ||
        !checkState.raster({vp.TopLeftX,vp.TopLeftY,vp.Width,vp.Height,vp.MinDepth,vp.MaxDepth},clip,
                           raster ? D3D11_CULL_MODE(raster->CullMode) : D3D11_CULL_BACK,
                           raster && raster->FrontCounterClockwise) ||
        !checkState.blend(blend,{d->blend_color[0],d->blend_color[1],d->blend_color[2],d->blend_color[3]},d->sample_mask) ||
        !checkState.programs(*vertex,vert,*pixel,frag))
        return true;

    unsigned closeWords = d->graphics_open ? unsigned(batchEnd(d->graphics_tile).size()) : 0;
    if (d->graphics_words && ((image && d->graphics_descriptors >= maxDescriptors) ||
                              d->graphics_words + closeWords + 600 > maxCommandWords)) {
        if (!submit_graphics_batch(d)) return false;
    }
    if (!d->graphics_words) {
        if (!acquire_graphics_batch(d)) return false;
        if (!d->graphics_commands.Handle &&
            !a830_allocate_buffer(d->allocation_handle,batchBytes,false,&d->graphics_commands))
            return true;
    }
    bool colorFlushed = d->graphics_open && !d->graphics_tile;
    close_graphics_pass(d);
    auto& storage = d->graphics_commands;
    auto mapped = reinterpret_cast<uint32_t*>(uintptr_t(storage.Map));
    bool canTile = !stencil && !red && dstSurface.flagsAddress && !(target->width & 15) && !(target->height & 3) &&
                   uint64_t(((target->width + 95) / 96) * 96) * ((target->height + 31) & ~31u) * 4 <= 8 * 1024 * 1024;
    bool hadGpuWrites = d->recording || d->graphics_words || any_submitted(d);
    a830::GraphicsState state(mapped + commandOffset / 4 + d->graphics_words,512);
    if (uploaded || sharedInput) {
        state.command(0x12,{});
        state.command(0x26,{});
        state.command(0x13,{});
    }
    if (clearTarget && !canTile) {
        a830::Scissor full{0,0,target->width,target->height};
        if (!state.blit2D(dstSurface,target->width,target->height,targetBgra,nullptr,0,0,false,
                          {&full,1},{},clearRgba,hadGpuWrites,false))
            return true;
        hadGpuWrites = true;
    }
    state.beginTriangles(hadGpuWrites || sharedInput,colorFlushed && !(clearTarget && !canTile));
    if (uploaded || sharedInput) state.command(0x13,{});
    const auto& body = checkState.data();
    for (unsigned stage : {Vertex,Fragment}) {
        const ShaderProgram& sh = stage == Vertex ? *vertex : *pixel;
        if (sh.constantVectors && !checkState.constantBuffer(sh,cbRanges[stage])) return true;
    }
    if (stencil) {
        if (only) checkState.stencilTarget(target->width,target->height);
        checkState.samples(unsigned(target->samples));
        const auto& z=d->depth->desc;
        auto encode=[](const D3D10_DDI_DEPTH_STENCILOP_DESC& f) {
            return (unsigned(f.StencilFunc)-1) | ((unsigned(f.StencilFailOp)-1)<<3) |
                   ((unsigned(f.StencilPassOp)-1)<<6) | ((unsigned(f.StencilDepthFailOp)-1)<<9);
        };
        unsigned control=7u | (encode(z.FrontFace)<<8) | (encode(z.BackFace)<<20);
        unsigned write=(d->depth_view->flags&D3D11_DDI_CREATE_DSV_READ_ONLY_STENCIL)?0u:z.StencilWriteMask;
        checkState.stencilSurface(zs,control,d->stencil_ref,z.StencilReadMask,write);
    }
    checkState.setPrimitiveRestart(indexed && strip,d->index_size);
    if (vertexOffset) checkState.setVertexOffset(vertexOffset);
    if (image) {
        unsigned slotOffset = d->graphics_descriptors * descriptorStride;
        if (second) {
            if (!checkState.pairImages(texSurface,imageWidth,imageHeight,image->vkformat==VK_FORMAT_B8G8R8A8_UNORM,cpp,samplerWord,
                                       secondSurface,second->width,second->height,second->vkformat==VK_FORMAT_B8G8R8A8_UNORM,secondCpp,secondSampler,
                                       {storage.Address+slotOffset,descriptorStride},{mapped+slotOffset/4,descriptorStride/4})) return true;
        } else if (!checkState.texture2D(texSurface,imageWidth,imageHeight,samplerWord,
                                  {storage.Address + slotOffset,descriptorStride},
                                  {mapped + slotOffset / 4,descriptorStride / 4},
                                  image->vkformat == VK_FORMAT_B8G8R8A8_UNORM,cpp,table))
            return true;
    }
    bool tile = canTile && checkState.loadColorTile(dstSurface,target->width,target->height,targetBgra,
                                                    clearTarget ? &clearRgba : nullptr);
    if (indexed) {
        if (!checkState.drawIndexed(count,first,indexRange,d->index_size,strip,instances)) return true;
    } else {
        checkState.drawTriangles(count,strip,instances);
    }
    if (stencil) checkState.finishStencil();
    unsigned totalWords = unsigned(state.data().size() + body.size());
    if (d->graphics_words + totalWords + batchEnd(tile).size() > maxCommandWords) return true;
    if (clearTarget) drop_pending_clear(d,&target->storage);
    auto dst = mapped + commandOffset / 4 + d->graphics_words;
    if (!state.data().empty()) {
        if (dst != state.data().data()) memcpy(dst,state.data().data(),state.data().size() * 4);
        dst += state.data().size();
    }
    memcpy(dst,body.data(),body.size() * 4);
    d->graphics_words += totalWords;
    if (image) d->graphics_descriptors++;
    d->graphics_tile = tile;
    d->graphics_open = true;
    d->graphics_bindings = bindings;
    d->graphics_scissor = scissor;
    d->graphics_vertex_offset = vertexOffset;
    if (clearTarget) target->storage.initialized = true;
    recordDrawResources(d,*vertex,*pixel,only?nullptr:target,image,indexed);
    if (stencil) {
        recordImageAccess(d,stencil,VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        stencil->storage.discarded=0;
        close_graphics_pass(d);
    }
    handled = true;
    return d->transient_bytes < 67108864 || submit_graphics_batch(d);
}

bool clear_native_surface(Device *d, Resource *r, const FLOAT color[4], const D3D10_DDI_RECT *rects, UINT count) {
    if (!d->allocation_handle || d->recording || !r) return false;
    if (r->backing && !restore_image(d,r)) return false;
    if (!hasNativeSurface(r) ||
        (r->vkformat != VK_FORMAT_R8G8B8A8_UNORM && r->vkformat != VK_FORMAT_B8G8R8A8_UNORM))
        return false;
    A830Surface dstSurface = surface(r);
    if (!a830::validSurface(dstSurface,r->width,r->height)) return false;
    a830::Scissor localAreas[16];
    std::pmr::monotonic_buffer_resource areaPool(localAreas,sizeof(localAreas));
    std::pmr::vector<a830::Scissor> areas(&areaPool);
    if (rects && count) {
        areas.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            unsigned left = unsigned(std::max(0L,rects[i].left));
            unsigned top = unsigned(std::max(0L,rects[i].top));
            unsigned right = std::min(r->width,unsigned(std::max(0L,rects[i].right)));
            unsigned bottom = std::min(r->height,unsigned(std::max(0L,rects[i].bottom)));
            if (right > left && bottom > top) areas.push_back({left,top,right,bottom});
        }
        if (areas.empty()) return true;
    } else {
        areas.push_back({0,0,r->width,r->height});
    }
    bool full = areas.size() == 1 && !areas[0].left && !areas[0].top &&
                areas[0].right == r->width && areas[0].bottom == r->height;
    if (!full && !r->storage.external && !r->storage.initialized && !r->storage.clear_pending)
        return false;
    if (r->storage.clear_pending) {
        if (full) {
            drop_pending_clear(d,&r->storage);
        } else if (r->storage.clear_pending == VK_IMAGE_ASPECT_COLOR_BIT && !r->storage.clear_level &&
                   !r->storage.clear_layer && r->storage.clear_layers == 1) {
            FLOAT pending[4];
            memcpy(pending,r->storage.clear_value.color.float32,sizeof(pending));
            drop_pending_clear(d,&r->storage);
            if (!clear_native_surface(d,r,pending,nullptr,0)) return false;
        } else {
            return false;
        }
    }
    a830::GraphicsState state;
    bool hadGpuWrites = d->graphics_words || any_submitted(d);
    if (!state.blit2D(dstSurface,r->width,r->height,r->vkformat == VK_FORMAT_B8G8R8A8_UNORM,
                      nullptr,0,0,false,areas,{},packRgba(color),hadGpuWrites,true))
        return false;
    if (!append_native_commands(d,state.data())) return false;
    if (full) r->storage.initialized = true;
    r->storage.discarded = 0;
    recordImageAccess(d,r,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
    return true;
}

static bool copyFormat(DXGI_FORMAT f, bool& bgra) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        bgra = false;
        return true;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:
        bgra = true;
        return true;
    default:
        return false;
    }
}

bool copy_native_surface(Device *d, Resource *dst, UINT x, UINT y, Resource *src, const D3D10_DDI_BOX *box) {
    if (!d->allocation_handle || d->recording || !hasNativeSurface(dst) || !hasNativeSurface(src)) return false;
    bool srcBgra = false, dstBgra = false;
    if (!copyFormat(src->format,srcBgra) || !copyFormat(dst->format,dstBgra)) return false;
    if ((typeless(src->format) || typeless(dst->format)) && srcBgra != dstBgra) return false;
    if (box && (box->front != 0 || box->back != 1 || box->left >= box->right || box->top >= box->bottom))
        return false;
    UINT sx = box ? box->left : 0, sy = box ? box->top : 0;
    UINT w = box ? box->right - sx : src->width, h = box ? box->bottom - sy : src->height;
    if (!w || !h || sx > src->width || w > src->width - sx || sy > src->height || h > src->height - sy ||
        x > dst->width || w > dst->width - x || y > dst->height || h > dst->height - y)
        return false;
    A830Surface srcSurface = surface(src), dstSurface = surface(dst);
    if (!a830::validSurface(srcSurface,src->width,src->height) ||
        !a830::validSurface(dstSurface,dst->width,dst->height))
        return false;
    bool fullDst = !x && !y && w == dst->width && h == dst->height;
    if (!src->storage.external && !src->storage.initialized && !src->storage.clear_pending) return false;
    if (!fullDst && !dst->storage.external && !dst->storage.initialized && !dst->storage.clear_pending) return false;
    if (src->storage.clear_pending) {
        flush_pending_clear(d,src->storage);
        if (FAILED(d->failure) || d->recording) return false;
    }
    if (dst->storage.clear_pending) {
        if (fullDst) {
            drop_pending_clear(d,&dst->storage);
        } else {
            flush_pending_clear(d,dst->storage);
            if (FAILED(d->failure) || d->recording) return false;
        }
    }
    a830::Scissor sRect{sx,sy,sx + w,sy + h}, dRect{x,y,x + w,y + h};
    a830::GraphicsState state;
    bool hadGpuWrites = d->graphics_words || any_submitted(d);
    if (!state.blit2D(dstSurface,dst->width,dst->height,dstBgra,&srcSurface,src->width,src->height,srcBgra,
                      {&dRect,1},{&sRect,1},0,hadGpuWrites,true))
        return false;
    if (!append_native_commands(d,state.data())) return false;
    if (fullDst) dst->storage.initialized = true;
    dst->storage.discarded = 0;
    recordImageAccess(d,src,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
    recordImageAccess(d,dst,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
    return true;
}
