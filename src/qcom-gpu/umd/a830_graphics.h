#pragma once

#include "a830_shader.h"
#include "a830_surface.h"
#include "../context-protocol.h"
#include <bit>
#include <cmath>
#include <initializer_list>
#include <d3d11.h>

namespace a830 {

struct GpuRange {
    uint64_t address{};
    uint32_t bytes{};

    bool contains(uint64_t count, unsigned alignment) const {
        bool client = address >= GPU_CLIENT_VA_BASE && address < GPU_CLIENT_VA_END &&
                      bytes <= GPU_CLIENT_VA_END - address;
        bool shared = address >= GPU_SHARED_VA_BASE && address < GPU_VA_END && bytes <= GPU_VA_END - address;
        return (client || shared) && count && count <= bytes && !(address & (alignment - 1));
    }
};

struct Viewport {
    float x, y, width, height, minDepth, maxDepth;
};

struct Scissor {
    unsigned left, top, right, bottom;
};

inline bool validSurface(const A830Surface& s, unsigned width, unsigned height) {
    if (!width || !height || width > 16384 || height > 16384 ||
        (s.tileMode != 0 && s.tileMode != 3) || s.pitchAlignment < 6 || s.pitchAlignment > 15 ||
        s.pitch < width * 4 || s.pitch >= (1u << 21) || (s.pitch & ((1u << s.pitchAlignment) - 1)) ||
        s.tileAll > 1 || s.mutableFormat > 1) return false;
    unsigned rows = s.tileMode ? (height + 15) & ~15u : height;
    if ((s.layerBytes & 63) || !GpuRange{s.address,s.layerBytes}.contains(uint64_t(s.pitch)*rows,s.tileMode ? 4096 : 64)) return false;
    if (!s.flagsAddress) return !s.flagsPitch && !s.flagsBytes;
    unsigned flagRows = ((height + 3) / 4 + 15) & ~15u;
    return s.tileMode == 3 && s.flagsPitch >= (width + 15) / 16 && !(s.flagsPitch & 63) &&
           s.flagsPitch <= 255 * 64 && !(s.flagsBytes & 4095) && s.flagsBytes <= 0x7fffu * 4096 &&
           GpuRange{s.flagsAddress,s.flagsBytes}.contains(uint64_t(s.flagsPitch)*flagRows,4096) &&
           (s.flagsAddress+s.flagsBytes <= s.address || s.address+s.layerBytes <= s.flagsAddress);
}

class GraphicsState {
    std::vector<uint32_t> words;
public:
    const std::vector<uint32_t>& data() const { return words; }

    void command(unsigned opcode, std::initializer_list<uint32_t> payload) {
        words.push_back(GpuContextPacket(opcode, unsigned(payload.size())));
        words.insert(words.end(), payload.begin(), payload.end());
    }

    static uint32_t registerHeader(unsigned first, unsigned count) {
        unsigned parity = (std::popcount(count) & 1) ^ 1;
        return (GpuContextRegisterPacket(first) & ~0xffu) | (parity << 7) | count;
    }

    void registers(unsigned first, std::initializer_list<uint32_t> values) {
        words.push_back(registerHeader(first, unsigned(values.size())));
        words.insert(words.end(), values.begin(), values.end());
    }

    void beginTriangles(bool previousGpuWrites = false) {
        words.reserve(words.size() + 192);
        command(0x17,{1});
        command(0x63,{0});
        command(0x43,{0x40000,0,0});
        if (previousGpuWrites) {
            command(0x46, {0x21});
            command(0x46, {0x31});
            command(0x26, {});
        }
        command(0x46,{0x19});
        command(0x46,{0x33});
        command(0x26,{});
        command(0x64,{1});
        registers(0x88e5,{0x087009f0});
        registers(0x8812,{0x3ff});
        registers(0x8800,{0x20000000,0,0,4,0});
        registers(0xab1f,{0x3f});
        registers(0xa83b,{0});
        registers(0xa863,{0});
        registers(0xa894,{0});
        registers(0xa83f,{0});
        registers(0xa867,{0});
        registers(0xa898,{0});
        registers(0xab00,{5});
        registers(0xb309,{0x10a2});
        registers(0xa001,{0xfcfcfcfc,0xfcfc,0xfcfcfcfc,0xfc,0xfcfc,0,0,0,3});
        registers(0x9b09,{0});
        registers(0xa00e,{0,0});
        registers(0x9306,{3,0x00ffff00});
        registers(0x930a,{0x00ffffff});
        registers(0xa99e,{0x01ff7fc8});
        registers(0xa9aa,{0});
        registers(0x8201,{0});
        registers(0x8205,{0x7fdff});
        registers(0x8230,{0,0x20004000,0,4});
        registers(0x8211,{3,0,2});
        registers(0x820e,{0});
        registers(0x9b06,{0});
        registers(0x9b01,{2});
        registers(0x930e,{3,2});
        registers(0x9812,{3});
        registers(0x8864,{0,0xffff0000});
        registers(0xa989,{0,0});
        registers(0x8871,{0});
        registers(0x8880,{0});
        registers(0x880e,{0,0,0});
        registers(0x8102,{0});
        registers(0x8109,{0});
        registers(0x8086,{0,0});
        registers(0xb300,{0,4});
        registers(0x8814,{0});
        registers(0x8898,{0});
        registers(0xaa0c,{0});
        registers(0x8237,{0});
    }

    static std::array<uint32_t, 4> finishTriangles() {
        return {GpuContextPacket(0x46, 1), 0x21, GpuContextPacket(0x17, 1), 3};
    }

    bool loadColorTile(const A830Surface& surface, unsigned width, unsigned height, bool bgra) {
        if (!validSurface(surface,width,height) || (width & 15) || (height & 3)) return false;
        unsigned tileWidth = ((width + 95) / 96) * 96;
        unsigned tileHeight = (height + 31) & ~31u;
        if (uint64_t(tileWidth) * tileHeight * 4 > 8 * 1024 * 1024) return false;
        unsigned size = (tileWidth >> 5) | ((tileHeight >> 4) << 16);
        unsigned dimension = tileWidth | (tileHeight << 16);
        for (unsigned event : {0x21,0x20,0x19,0x18}) command(0x46,{event});
        command(0x26,{});
        registers(0x88e5,{0x09cccb4c});
        command(0x17,{3});
        command(0x5c,{0x9314,0xc000,0x9315,0xb88000,0x9b16,0xc000,
                      0x9316,0x6000,0x9317,0xb64000,0x9b17,0x6000,
                      0x9319,0xbd0000,0x9318,0x8000,0x9b18,0x8000});
        command(0x17,{0x08000001});
        command(0x65,{0x84});
        registers(0x8812,{0});
        registers(0x88e4,{1});
        registers(0x8231,{size | 0x20000000});
        registers(0x8800,{size | 0x20000000});
        for (unsigned reg : {0xb304,0xb2d6,0xab06,0x88d3}) registers(reg,{size});
        registers(0x8930,{dimension});
        registers(0x8815,{dimension});
        for (unsigned reg : {0x8890,0xb307,0xab07,0x88d4,0xb2d1}) registers(reg,{0});
        unsigned swap = bgra && (!surface.tileMode || surface.mutableFormat);
        unsigned format = (0x30u << 7) | (swap << 5) | surface.tileMode |
                          (unsigned(surface.flagsAddress != 0) << 2) | ((surface.tileMode ? surface.mutableFormat : 0) << 16);
        registers(0x88d5,{0,0,format,uint32_t(surface.address),uint32_t(surface.address >> 32),surface.pitch >> 6});
        registers(0x88dc,{uint32_t(surface.flagsAddress),uint32_t(surface.flagsAddress >> 32),
                          (surface.flagsPitch >> 6) | ((surface.flagsBytes >> 7) << 11)});
        registers(0x88d0,{0});
        registers(0x88e3,{3});
        command(0x46,{0x1e});
        command(0x46,{0x1f});
        command(0x26,{});
        return true;
    }

    void storeColorTile() {
        command(0x1d,{0});
        command(0x26,{});
        command(0x65,{0x86});
        registers(0x88e3,{0});
        command(0x46,{0x1e});
        command(0x46,{0x1f});
        command(0x26,{});
        command(0x65,{7});
        command(0x46,{0x26});
        command(0x46,{0x09040001,5,0,0});
        command(0x46,{0x1a});
        command(0x26,{});
        for (unsigned event : {0x21,0x20,0x19,0x18,0x33}) command(0x46,{event});
        command(0x26,{});
        registers(0x88e5,{0x087009f0});
        command(0x17,{3});
        command(0x5c,{0x9314,0x20000,0x9315,0xb10000,0x9b16,0x20000,
                      0x9316,0x10000,0x9317,0xab0000,0x9b17,0x10000,
                      0x9319,0xbd0000,0x9318,0x8000,0x9b18,0x8000});
        command(0x17,{0x08000001});
        registers(0x8812,{0x3ff});
        registers(0x88e4,{0});
        command(0x65,{1});
        const auto end = finishTriangles();
        words.insert(words.end(),end.begin(),end.end());
    }

    void drawTriangles(unsigned count, bool strip) {
        command(0x38, {strip ? 0x85u : 0x84u, 1, count});
    }

    void endTriangles(unsigned count, bool strip = false) {
        drawTriangles(count, strip);
        const auto tail = finishTriangles();
        words.insert(words.end(), tail.begin(), tail.end());
    }

    bool programs(const ShaderProgram& vs, GpuRange vertexCode, const ShaderProgram& ps, GpuRange pixelCode) {
        if (vs.stage != Stage::vertex || ps.stage != Stage::pixel ||
            (ps.inputMask && (ps.pixelInputIndex != 1 || (ps.inputMask & ~vs.varyingMask)))) return false;
        size_t start = words.size();
        if (shader(vs, vertexCode) && shader(ps, pixelCode)) return true;
        words.resize(start);
        return false;
    }

    bool shader(const ShaderProgram& p, GpuRange code) {
        if (!code.contains(p.binary.size() * sizeof(uint64_t), 128) ||
            !p.fullRegisters || p.fullRegisters > 48 || (p.outputReg & 3) ||
            p.outputReg >= p.fullRegisters * 4 || !p.outputMask || p.outputMask > 15 ||
            !p.instructionGroups || p.instructionGroups > 0x7fff ||
            p.binary.size() < p.instructionGroups * 16 || p.inputMask > 15) return false;
        unsigned constConfig = 0x100 | ((p.constantVectors + 3) / 4);
        uint32_t footprint = p.fullRegisters << 7;
        if (p.stage == Stage::vertex) {
            if (p.outputMask != 15) return false;
            registers(0xa823, {0x100, p.instructionGroups});
            registers(0xa827, {constConfig});
            registers(0xa800, {footprint | (1u << 20)});
            registers(0xa81b, {0, uint32_t(code.address), uint32_t(code.address >> 32), 0, 0, 0, 0});
            registers(0xa825, {0});
            registers(0xa82d, {0});
            unsigned varyingSize = std::bit_width(p.varyingMask);
            unsigned position = (p.outputMask << 8) | p.outputReg;
            unsigned outputs = position;
            if (varyingSize) outputs = (position << 16) | (p.varyingMask << 8) | p.varyingReg;
            registers(0xa802, {1u + unsigned(varyingSize != 0), outputs});
            registers(0xa813, {varyingSize << 8});
            registers(0x9300, {0xff0000u | (varyingSize << 8) | (4 + varyingSize)});
            registers(0x9b02, {4 + varyingSize});
            unsigned inputCount = unsigned(p.inputMask != 0) + unsigned(p.secondInputMask != 0);
            registers(0xa000, {inputCount * 0x101u});
            registers(0x9b0c, {inputCount});
            if (p.inputMask) registers(0xa0d0, {p.inputMask});
            if (p.secondInputMask) registers(0xa0d1, {0x40u | p.secondInputMask});
        } else {
            unsigned interpolate = unsigned(p.inputMask != 0);
            unsigned sampled = unsigned(p.samplesTexture);
            registers(0xab03, {constConfig, 0x100u | (sampled << 9) | (sampled << 17), p.instructionGroups});
            registers(0x881f, {sampled});
            registers(0xa980, {footprint | (1u << 31) | (1u << 24) | (interpolate << 22) | (sampled << 26)});
            registers(0xa982, {0, uint32_t(code.address), uint32_t(code.address >> 32), 0, 0, 0, 0});
            registers(0xa9a9, {0});
            registers(0xaa01, {0, 0, 0});
            registers(0xa98b, {p.outputMask, 0xfcfcfc00u, 1, p.outputReg});
            registers(0x880b, {0, 1, p.outputMask});
            registers(0xa9ae, {0x300u | (interpolate * 2)});
            registers(0x9252, {~p.inputMask, 0xffffffff, 0xffffffff, 0xffffffff});
            registers(0x9303, {0xff00ff00u | (interpolate << 16) | std::bit_width(p.inputMask)});
            registers(0x9240, {0});
            registers(0x9248, {0});
            registers(0x8080, {interpolate});
            registers(0x8809, {interpolate * 0x401u, 0});
            registers(0xa9c6, {interpolate << 1, 7, 0xfcfcfcfcu, interpolate ? 0xfcfcfc00u : 0xfcfcfcfcu, 0xfcfcfcfcu, 0xfcfcu});
            registers(0x8866, {7});
        }
        return true;
    }

    bool constantBuffer(const ShaderProgram& shader, GpuRange constants) {
        if (!shader.constantVectors || shader.constantVectors > 64 ||
            !constants.contains(shader.constantVectors * 16, 16)) return false;
        bool vertex = shader.stage == Stage::vertex;
        unsigned load = (shader.constantVectors << 22) | ((vertex ? 8u : 12u) << 18) | 0x24000;
        command(vertex ? 0x32u : 0x34u, {load, uint32_t(constants.address), uint32_t(constants.address >> 32)});
        return true;
    }

    static std::array<uint32_t, 6> scissorPackets(Scissor scissor) {
        uint32_t tl = scissor.left | (scissor.top << 16);
        uint32_t br = (scissor.right - 1) | ((scissor.bottom - 1) << 16);
        return {registerHeader(0x8240, 2), tl, br, registerHeader(0x8270, 2), tl, br};
    }

    bool raster(const Viewport& vp, Scissor scissor, D3D11_CULL_MODE cull = D3D11_CULL_NONE,
                bool frontCounterClockwise = false, bool depthClip = true) {
        if (!(vp.width > 0 && vp.height > 0 && std::isfinite(vp.x + vp.width) &&
              std::isfinite(vp.y + vp.height) && vp.minDepth >= 0 && vp.minDepth <= 1 &&
              vp.maxDepth >= 0 && vp.maxDepth <= 1) ||
            scissor.left >= scissor.right || scissor.top >= scissor.bottom ||
            scissor.right > 16384 || scissor.bottom > 16384 || cull < D3D11_CULL_NONE || cull > D3D11_CULL_BACK) return false;
        float hw = vp.width * 0.5f, hh = vp.height * 0.5f;
        registers(0x82d0, {std::bit_cast<uint32_t>(vp.x + hw), std::bit_cast<uint32_t>(hw),
                           std::bit_cast<uint32_t>(vp.y + hh), std::bit_cast<uint32_t>(-hh),
                           std::bit_cast<uint32_t>(vp.minDepth), std::bit_cast<uint32_t>(vp.maxDepth - vp.minDepth)});
        const auto packets = scissorPackets(scissor);
        words.insert(words.end(), packets.begin(), packets.end());
        registers(0x8200, {(1u << 6) | (depthClip ? 0u : 6u)});
        registers(0x8209, {unsigned(cull - D3D11_CULL_NONE) | (unsigned(!frontCounterClockwise) << 2)});
        return true;
    }

    bool colorTarget(GpuRange target, unsigned width, unsigned height, unsigned pitch, unsigned mask, bool bgra = false) {
        uint64_t bytes = uint64_t(pitch) * height;
        if (!width || !height || width > 16384 || height > 16384 || pitch < width * 4 ||
            (pitch & 63) || (pitch >> 6) > 0xffff || mask > 15 || !target.contains(bytes, 64)) return false;
        return colorSurface({target.address,0,pitch,uint32_t(bytes),0,0,0,6,0,0},width,height,mask,bgra);
    }

    bool colorSurface(const A830Surface& s, unsigned width, unsigned height, unsigned mask, bool bgra) {
        if (mask > 15 || !validSurface(s,width,height)) return false;
        unsigned swap = bgra && (!s.tileMode || s.mutableFormat);
        unsigned format = 0x30u | (swap << 13) | (s.tileMode << 8) |
                          (unsigned(s.flagsAddress != 0) << 11) | ((s.tileMode ? s.mutableFormat : 0) << 16);
        registers(0x8820, {mask << 7, 0, format, s.pitch >> 6, s.layerBytes >> 6,
                           uint32_t(s.address), uint32_t(s.address >> 32), 0});
        if (s.flagsAddress) registers(0x8903, {uint32_t(s.flagsAddress),uint32_t(s.flagsAddress >> 32),
                                              (s.flagsPitch >> 6) | ((s.flagsBytes >> 7) << 11)});
        registers(0xaa04, {mask << 7});
        registers(0xa996, {0x30});
        uint32_t br = (width - 1) | ((height - 1) << 16);
        registers(0x8235, {0, br});
        registers(0x8507, {0, br});
        registers(0x88d1, {0, br});
        return true;
    }

    bool blend(const D3D11_RENDER_TARGET_BLEND_DESC& desc, const std::array<float, 4>& constant,
               unsigned sampleMask) {
        if (desc.RenderTargetWriteMask > 15) return false;
        auto factor = [](D3D11_BLEND value, bool alpha) -> unsigned {
            switch (value) {
            case D3D11_BLEND_ZERO: return 0;
            case D3D11_BLEND_ONE: return 1;
            case D3D11_BLEND_SRC_COLOR: return 4;
            case D3D11_BLEND_INV_SRC_COLOR: return 5;
            case D3D11_BLEND_SRC_ALPHA: return 6;
            case D3D11_BLEND_INV_SRC_ALPHA: return 7;
            case D3D11_BLEND_DEST_COLOR: return 8;
            case D3D11_BLEND_INV_DEST_COLOR: return 9;
            case D3D11_BLEND_DEST_ALPHA: return 10;
            case D3D11_BLEND_INV_DEST_ALPHA: return 11;
            case D3D11_BLEND_BLEND_FACTOR: return alpha ? 14 : 12;
            case D3D11_BLEND_INV_BLEND_FACTOR: return alpha ? 15 : 13;
            case D3D11_BLEND_SRC_ALPHA_SAT: return 16;
            default: return ~0u;
            }
        };
        unsigned equation = 0;
        if (desc.BlendEnable) {
            unsigned src = factor(desc.SrcBlend, false), dst = factor(desc.DestBlend, false);
            unsigned srcAlpha = factor(desc.SrcBlendAlpha, true), dstAlpha = factor(desc.DestBlendAlpha, true);
            if ((src | dst | srcAlpha | dstAlpha) > 31 || desc.BlendOp < D3D11_BLEND_OP_ADD ||
                desc.BlendOp > D3D11_BLEND_OP_MAX || desc.BlendOpAlpha < D3D11_BLEND_OP_ADD ||
                desc.BlendOpAlpha > D3D11_BLEND_OP_MAX) return false;
            equation = src | (unsigned(desc.BlendOp - 1) << 5) | (dst << 8) |
                       (srcAlpha << 16) | (unsigned(desc.BlendOpAlpha - 1) << 21) | (dstAlpha << 24);
        }
        unsigned enabled = desc.BlendEnable != 0;
        unsigned control = (unsigned(desc.RenderTargetWriteMask) << 7) | (enabled * 3);
        registers(0x8820, {control, equation});
        registers(0xaa04, {control});
        registers(0xa989, {enabled});
        registers(0x8865, {(sampleMask << 16) | enabled});
        if (desc.BlendEnable)
            registers(0x8860, {std::bit_cast<uint32_t>(constant[0]), std::bit_cast<uint32_t>(constant[1]),
                               std::bit_cast<uint32_t>(constant[2]), std::bit_cast<uint32_t>(constant[3])});
        return true;
    }

    bool texture2D(GpuRange image, unsigned width, unsigned height, unsigned pitch, bool linear,
                   GpuRange descriptors, std::span<uint32_t> mappedDescriptors, bool bgra = false) {
        uint64_t bytes = uint64_t(pitch) * height;
        if (!image.contains(bytes,64)) return false;
        return texture2D({image.address,0,pitch,uint32_t(bytes),0,0,0,6,0,0},width,height,linear,
                         descriptors,mappedDescriptors,bgra);
    }

    bool texture2D(const A830Surface& s, unsigned width, unsigned height, bool linear,
                   GpuRange descriptors, std::span<uint32_t> mappedDescriptors, bool bgra) {
        constexpr unsigned descriptorWords = 16;
        constexpr unsigned samplerWords = 4;
        if (!validSurface(s,width,height) ||
            !descriptors.contains(4 * (descriptorWords + samplerWords), 64) ||
            mappedDescriptors.size() < descriptorWords + samplerWords) return false;
        auto d = mappedDescriptors.first(descriptorWords + samplerWords);
        std::fill(d.begin(), d.end(), 0);
        d[0] = uint32_t(s.address);
        d[1] = uint32_t(s.address >> 32) | (1u << 17);
        d[2] = width | (height << 15);
        unsigned swap = bgra && (!s.tileMode || s.mutableFormat);
        d[3] = 0x30 | (swap << 8) | (3u << 10) | (4u << 13) | (5u << 16) | (6u << 19);
        d[4] = s.tileMode | (s.tileAll << 4);
        d[5] = (s.tileMode ? s.mutableFormat : 0) << 31;
        d[6] = s.pitch * 8 | ((s.pitchAlignment - 6) << 24);
        d[7] = s.layerBytes >> 12;
        if (s.flagsAddress) {
            d[4] |= uint32_t(s.flagsAddress) | 4;
            d[5] |= uint32_t(s.flagsAddress >> 32) | ((s.flagsPitch >> 6) << 17);
            d[8] = (s.flagsBytes >> 12) | (std::bit_width((width - 1) / 16) << 24) |
                   (std::bit_width((height - 1) / 4) << 28);
        }
        d[descriptorWords] = 2 | (1u << 6) | (1u << 9) | (1u << 12) | (linear ? 0x14u : 0);
        uint64_t sampler = descriptors.address + descriptorWords * 4;
        registers(0xa9e0, {uint32_t(sampler), uint32_t(sampler >> 32)});
        registers(0xa9e4, {uint32_t(descriptors.address), uint32_t(descriptors.address >> 32)});
        registers(0xa9a7, {1});
        command(0x34, {0x520000, uint32_t(sampler), uint32_t(sampler >> 32)});
        command(0x34, {0x524000, uint32_t(descriptors.address), uint32_t(descriptors.address >> 32)});
        return true;
    }

    bool attribute(unsigned input, unsigned binding, DXGI_FORMAT format, unsigned offset,
                   GpuRange vertices, unsigned stride, unsigned count) {
        unsigned encoding, elementSize;
        switch (format) {
        case DXGI_FORMAT_R32_FLOAT: encoding = 0x4a; elementSize = 4; break;
        case DXGI_FORMAT_R32G32_FLOAT: encoding = 0x67; elementSize = 8; break;
        case DXGI_FORMAT_R32G32B32_FLOAT: encoding = 0x74; elementSize = 12; break;
        case DXGI_FORMAT_R32G32B32A32_FLOAT: encoding = 0x82; elementSize = 16; break;
        case DXGI_FORMAT_R8G8B8A8_UNORM: encoding = 0x30; elementSize = 4; break;
        default: return false;
        }
        if (input > 1 || binding >= 32 || offset > 4095 || stride > 4095 || !count ||
            !vertices.contains(uint64_t(stride) * (count - 1) + offset + elementSize, 4)) return false;
        registers(0xa010 + 4 * binding,
                  {uint32_t(vertices.address), uint32_t(vertices.address >> 32), vertices.bytes, stride});
        registers(0xa090 + 2 * input, {0xc0000000u | (encoding << 20) | (offset << 5) | binding, 1});
        return true;
    }
};

}
