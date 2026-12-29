#pragma once

#include "a830_shader.h"
#include "a830_surface.h"
#include "../context-protocol.h"
#include <bit>
#include <memory_resource>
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

inline bool validSurface(const A830Surface& s, unsigned width, unsigned height, unsigned cpp = 4) {
    if (!width || !height || width > 16384 || height > 16384 ||
        (s.tileMode != 0 && s.tileMode != 3) || s.pitchAlignment < 6 || s.pitchAlignment > 15 ||
        s.pitch < width * (cpp?cpp:1) || s.pitch >= (1u << 21) || (s.pitch & ((1u << s.pitchAlignment) - 1)) ||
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
    uint32_t local[512];
    std::pmr::monotonic_buffer_resource arena;
    std::pmr::vector<uint32_t> words;
public:
    explicit GraphicsState(uint32_t* dst = nullptr, size_t capacity = 0)
        : arena(dst ? dst : local, dst ? capacity * sizeof(uint32_t) : sizeof(local)), words(&arena) {
        words.reserve(dst ? capacity : std::size(local));
    }
    const auto& data() const { return words; }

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

    void prepareCaches(bool previousGpuWrites, bool colorFlushed) {
        if (previousGpuWrites) {
            if (!colorFlushed) command(0x46, {0x21});
            command(0x46, {0x31});
            command(0x26, {});
        }
        command(0x46,{0x19});
        command(0x46,{0x33});
        command(0x26,{});
    }

    void beginTriangles(bool previousGpuWrites = false, bool colorFlushed = false) {
        words.reserve(words.size() + 192);
        command(0x17,{1});
        command(0x63,{0});
        command(0x43,{0x40000,0,0});
        prepareCaches(previousGpuWrites, colorFlushed);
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

    bool loadColorTile(const A830Surface& surface, unsigned width, unsigned height, bool bgra,
                       const uint32_t* clearRgba = nullptr) {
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
        if (clearRgba) registers(0x88df,{*clearRgba,0,0,0});
        registers(0x88d0,{0});
        registers(0x88e3,{clearRgba ? 0xf2u : 3u});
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

    static std::array<uint32_t, 2> vertexOffsetPackets(uint32_t offset) {
        return {registerHeader(0xa00e, 1), offset};
    }

    static std::array<uint32_t, 4> drawAutoPackets(unsigned count, bool strip, unsigned instances = 1) {
        return {GpuContextPacket(0x38, 3), strip ? 0x86u : 0x84u, instances, count};
    }

    static std::array<uint32_t, 8> drawIndexedPackets(unsigned count, unsigned first, GpuRange indices,
                                                      unsigned indexBytes, bool strip, unsigned instances = 1) {
        unsigned sizeCode = indexBytes == 2 ? 1u : 2u;
        unsigned initiator = (strip ? 6u : 4u) | (sizeCode << 10);
        return {GpuContextPacket(0x38, 7), initiator, instances, count, first,
                uint32_t(indices.address), uint32_t(indices.address >> 32), indices.bytes / indexBytes};
    }

    void setVertexOffset(uint32_t offset) {
        const auto packets = vertexOffsetPackets(offset);
        words.insert(words.end(), packets.begin(), packets.end());
    }

    void samples(unsigned count) {
        unsigned mode=std::countr_zero(count);
        for (unsigned reg : {0xb300,0x8232,0x8802}) registers(reg,{mode,mode?mode:4u});
    }

    void stencilTarget(unsigned width,unsigned height) {
        registers(0x8820,{0,0,0,0,0,0,0,0});
        registers(0xaa04,{0});
        registers(0xa996,{0});
        uint32_t br=(width-1)|((height-1)<<16);
        registers(0x8235,{0,br});
        registers(0x8507,{0,br});
        registers(0x88d1,{0,br});
    }

    void finishStencil() {
        command(0x46,{0x1c});
        command(0x46,{0x1d});
        command(0x26,{});
        samples(1);
        registers(0x8087,{0});
        registers(0x808d,{0});
        registers(0x8880,{0,0});
        registers(0x8872,{0,0,0,0,0,0});
    }

    void stencilSurface(const A830Surface& s, unsigned control, unsigned ref, unsigned read, unsigned write) {
        command(0x46,{0x20});
        command(0x26,{});
        command(0x46,{0x18});
        command(0x26,{});
        registers(0x808d,{2});
        registers(0x8872,{0x62u | (unsigned(s.flagsAddress!=0)<<7),s.pitch>>6,s.layerBytes>>6,
                          uint32_t(s.address),uint32_t(s.address>>32),0});
        registers(0x8900,{uint32_t(s.flagsAddress),uint32_t(s.flagsAddress>>32),
                          (s.flagsPitch>>6) | ((s.flagsBytes>>7)<<11)});
        registers(0x8880,{control,0});
        registers(0x8087,{1});
        registers(0x8887,{(ref&255u)*257u,read*257u,write*257u});
    }

    void setPrimitiveRestart(bool restart, unsigned indexBytes) {
        uint32_t cntl = 2u | unsigned(restart);
        registers(0x9b01, {cntl});
        registers(0x930f, {cntl});
        if (restart) registers(0x9b15, {indexBytes == 2 ? 0xffffu : 0xffffffffu});
    }

    void drawTriangles(unsigned count, bool strip, unsigned instances = 1) {
        const auto packets = drawAutoPackets(count, strip, instances);
        words.insert(words.end(), packets.begin(), packets.end());
    }

    bool drawIndexed(unsigned count, unsigned first, GpuRange indices, unsigned indexBytes, bool strip, unsigned instances = 1) {
        if (!count || (indexBytes != 2 && indexBytes != 4) ||
            !indices.contains((uint64_t(first) + count) * indexBytes, indexBytes)) return false;
        const auto packets = drawIndexedPackets(count, first, indices, indexBytes, strip, instances);
        words.insert(words.end(), packets.begin(), packets.end());
        return true;
    }

    bool programs(const ShaderProgram& vs, GpuRange vertexCode, const ShaderProgram& ps, GpuRange pixelCode) {
        if (vs.stage != Stage::vertex || ps.stage != Stage::pixel) return false;
        for (unsigned i = 1; i < ps.inputCount; ++i)
            if (ps.inputs[i] & ~vs.varyings[i]) return false;
        size_t start = words.size();
        if (shader(vs, vertexCode,ps) && shader(ps, pixelCode,ps)) return true;
        words.resize(start);
        return false;
    }

    bool shader(const ShaderProgram& p, GpuRange code, const ShaderProgram& ps) {
        if (!code.contains(p.binary.size() * sizeof(uint64_t), 128) ||
            !p.fullRegisters || p.fullRegisters > 48 || (p.outputReg & 3) ||
            p.outputReg >= p.fullRegisters * 4 || !p.outputMask || p.outputMask > 15 ||
            !p.instructionGroups || p.instructionGroups > 0x7fff ||
            p.binary.size() < p.instructionGroups * 16) return false;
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
            unsigned varyingSize = 0, count = 0;
            std::array<uint32_t,5> outputs{};
            std::array<uint32_t,3> locations{};
            auto link = [&](unsigned reg, unsigned mask) {
                outputs[count / 2] |= (reg | (mask << 8)) << ((count % 2) * 16);
                locations[count / 4] |= varyingSize << ((count % 4) * 8);
                ++count;
            };
            for (unsigned i = 1; i < ps.inputCount; ++i) {
                if (!ps.inputs[i]) continue;
                link(p.varyingRegs[i],ps.inputs[i]);
                varyingSize += std::popcount(ps.inputs[i]);
            }
            link(p.outputReg,p.outputMask);
            registers(0xa802, {count});
            unsigned pairs = (count + 1) / 2, quads = (count + 3) / 4;
            words.push_back(registerHeader(0xa803,pairs));
            words.insert(words.end(),outputs.begin(),outputs.begin()+pairs);
            words.push_back(registerHeader(0xa813,quads));
            words.insert(words.end(),locations.begin(),locations.begin()+quads);
            registers(0x9300, {0xff0000u | (varyingSize << 8) | (4 + varyingSize)});
            registers(0x9b02, {4 + varyingSize});
            registers(0xa000, {p.inputCount * 0x101u});
            registers(0x9b0c, {p.inputCount});
            registers(0xa001, {0xfcfcfc00u | p.vertexIdReg});
            for (unsigned i=0; i<p.inputCount; ++i) {
                if (!(p.inputMask & (1u<<i))) registers(0xa090+2*i,{0,0});
                registers(0xa0d0+i,{(p.inputMask & (1u<<i)) ? (i<<6) | p.inputs[i] : 0xfc0u});
            }
        } else {
            unsigned interpolate = unsigned(p.inputMask != 0);
            unsigned ij = (p.linear ? 8u : interpolate) | (p.fragXY ? 0xc0u : 0u);
            unsigned sampled = p.twoTextures ? 2u : unsigned(p.samplesTexture || p.texelPair);
            unsigned textures = p.texelPair ? 2u : sampled;
            registers(0xab03, {constConfig, 0x100u | (textures << 9) | (sampled << 17), p.instructionGroups});
            registers(0x881f, {unsigned(p.samplesTexture || p.derivatives)});
            registers(0xa980, {footprint | (1u << 31) | (1u << 24) | (interpolate << 22) | (unsigned(p.samplesTexture || p.derivatives) << 26)});
            registers(0xa982, {0, uint32_t(code.address), uint32_t(code.address >> 32), 0, 0, 0, 0});
            registers(0xa9a9, {0});
            registers(0xaa01, {0, 0, 0});
            unsigned dual = unsigned(p.secondary!=0);
            unsigned mask = p.stencilOnly ? 0 : p.outputMask | (p.secondary<<4);
            registers(0xa98b, {mask, 0xfcfcfc00u | dual, unsigned(!p.stencilOnly), p.outputReg});
            if (dual) registers(0xa98f,{p.varyingRegs[1]});
            registers(0x880b, {dual, unsigned(!p.stencilOnly), mask});
            registers(0xa9ae, {0x300u | (interpolate * 2) | (unsigned(p.fragXY) << 2)});
            registers(0x9252, {~p.inputMask, 0xffffffff, 0xffffffff, 0xffffffff});
            registers(0x9303, {0xff00ff00u | (interpolate << 16) | std::bit_width(p.inputMask)});
            uint64_t interp = 0;
            for (unsigned mask=p.flatMask; mask; mask &= mask-1)
                interp |= 1ull << (2 * std::countr_zero(mask));
            registers(0x9240, {uint32_t(interp),uint32_t(interp>>32)});
            registers(0x9248, {0,0});
            registers(0x8080, {ij});
            registers(0x8809, {(interpolate << 10) | ij, 0});
            registers(0xa9c6, {interpolate << 1, 7, 0xfcfcfcfcu, p.linear ? 0xfcfc00fcu : interpolate ? 0xfcfcfc00u : 0xfcfcfcfcu, p.fragXY ? 0x1e1cfcfcu : 0xfcfcfcfcu, 0xfcfcu});
            registers(0x8866, {7});
        }
        return true;
    }

    bool constantBuffer(const ShaderProgram& shader, const std::array<GpuRange,2>& constants) {
        bool vertex = shader.stage == Stage::vertex;
        for (unsigned i=0; i<shader.lengths.size(); ++i) {
            unsigned length = shader.lengths[i];
            if (!length) continue;
            if (!constants[i].contains(length*16,16)) return false;
            unsigned load = (length << 22) | ((vertex ? 8u : 12u) << 18) | 0x24000 | shader.bases[i];
            command(vertex ? 0x32u : 0x34u,{load,uint32_t(constants[i].address),uint32_t(constants[i].address >> 32)});
        }
        return true;
    }

    static std::array<uint32_t, 6> scissorPackets(Scissor scissor) {
        uint32_t tl = scissor.left | (scissor.top << 16);
        uint32_t br = (scissor.right - 1) | ((scissor.bottom - 1) << 16);
        return {registerHeader(0x8240, 2), tl, br, registerHeader(0x8270, 2), tl, br};
    }

    void setScissor(Scissor scissor) {
        const auto packets = scissorPackets(scissor);
        words.insert(words.end(), packets.begin(), packets.end());
    }

    bool raster(const Viewport& vp, Scissor scissor, D3D11_CULL_MODE cull = D3D11_CULL_NONE,
                bool frontCounterClockwise = false, bool depthClip = true) {
        if (!(vp.width > 0 && vp.height > 0 && std::isfinite(vp.x + vp.width) &&
              std::isfinite(vp.y + vp.height) && vp.minDepth >= 0 && vp.minDepth <= 1 &&
              vp.maxDepth >= 0 && vp.maxDepth <= 1) ||
            scissor.left >= scissor.right || scissor.top >= scissor.bottom ||
            scissor.right > 16384 || scissor.bottom > 16384 || cull < D3D11_CULL_NONE || cull > D3D11_CULL_BACK) return false;
        float hw = vp.width * 0.5f, hh = vp.height * 0.5f;
        auto guard = [](float center, float radius) {
            float room = std::min(32767.0f-center,32768.0f+center);
            if (room <= radius) return 0u;
            float limit = room/radius;
            if (limit >= 255.0f) return 511u;
            unsigned bits = std::bit_cast<unsigned>(limit);
            return (bits - 0x3f800000u) >> 17;
        };
        registers(0x8205,{guard(vp.x+hw,hw) | (guard(vp.y+hh,hh)<<10)});
        registers(0x82d0, {std::bit_cast<uint32_t>(vp.x + hw), std::bit_cast<uint32_t>(hw),
                           std::bit_cast<uint32_t>(vp.y + hh), std::bit_cast<uint32_t>(-hh),
                           std::bit_cast<uint32_t>(vp.minDepth), std::bit_cast<uint32_t>(vp.maxDepth - vp.minDepth)});
        setScissor(scissor);
        registers(0x8200, {(1u << 6) | (depthClip ? 0u : 6u)});
        registers(0x8209, {unsigned(cull - D3D11_CULL_NONE) | (unsigned(!frontCounterClockwise) << 2)});
        return true;
    }

    bool colorSurface(const A830Surface& s, unsigned width, unsigned height, unsigned mask, bool bgra, bool red = false, bool alpha = false) {
        if (mask > 15 || !validSurface(s,width,height,red?1:4)) return false;
        unsigned swap = bgra && (!s.tileMode || s.mutableFormat);
        unsigned fmt = alpha ? 2u : red ? 3u : 0x30u;
        unsigned format = fmt | (swap << 13) | (s.tileMode << 8) |
                          (unsigned(s.flagsAddress != 0) << 11) | ((s.tileMode ? s.mutableFormat : 0) << 16);
        registers(0x8820, {mask << 7, 0, format, s.pitch >> 6, s.layerBytes >> 6,
                           uint32_t(s.address), uint32_t(s.address >> 32), 0});
        if (s.flagsAddress) registers(0x8903, {uint32_t(s.flagsAddress),uint32_t(s.flagsAddress >> 32),
                                              (s.flagsPitch >> 6) | ((s.flagsBytes >> 7) << 11)});
        registers(0xaa04, {mask << 7});
        registers(0xa996, {fmt});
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
            case D3D11_BLEND_SRC1_COLOR: return 20;
            case D3D11_BLEND_INV_SRC1_COLOR: return 21;
            case D3D11_BLEND_SRC1_ALPHA: return 22;
            case D3D11_BLEND_INV_SRC1_ALPHA: return 23;
            default: return ~0u;
            }
        };
        unsigned equation = 0, dual = 0;
        if (desc.BlendEnable) {
            unsigned src = factor(desc.SrcBlend, false), dst = factor(desc.DestBlend, false);
            unsigned srcAlpha = factor(desc.SrcBlendAlpha, true), dstAlpha = factor(desc.DestBlendAlpha, true);
            if ((src | dst | srcAlpha | dstAlpha) > 31 || desc.BlendOp < D3D11_BLEND_OP_ADD ||
                desc.BlendOp > D3D11_BLEND_OP_MAX || desc.BlendOpAlpha < D3D11_BLEND_OP_ADD ||
                desc.BlendOpAlpha > D3D11_BLEND_OP_MAX) return false;
            if (src>=20 || dst>=20 || srcAlpha>=20 || dstAlpha>=20) dual=1u<<9;
            equation = src | (unsigned(desc.BlendOp - 1) << 5) | (dst << 8) |
                       (srcAlpha << 16) | (unsigned(desc.BlendOpAlpha - 1) << 21) | (dstAlpha << 24);
        }
        unsigned enabled = desc.BlendEnable != 0;
        unsigned control = (unsigned(desc.RenderTargetWriteMask) << 7) | (enabled * 3);
        registers(0x8820, {control, equation});
        registers(0xaa04, {control});
        registers(0xa989, {enabled | dual});
        registers(0x8865, {(sampleMask << 16) | enabled | dual});
        if (desc.BlendEnable)
            registers(0x8860, {std::bit_cast<uint32_t>(constant[0]), std::bit_cast<uint32_t>(constant[1]),
                               std::bit_cast<uint32_t>(constant[2]), std::bit_cast<uint32_t>(constant[3])});
        return true;
    }

    static constexpr uint32_t defaultSamplerWord(bool linear) {
        return 2u | (1u << 6) | (1u << 9) | (1u << 12) | (linear ? 0x14u : 0u);
    }

    static void writeImage(std::span<uint32_t> d,const A830Surface& s,unsigned width,unsigned height,bool bgra,unsigned cpp) {
        std::fill(d.begin(), d.end(), 0);
        d[0] = uint32_t(s.address);
        d[1] = uint32_t(s.address >> 32) | (1u << 17);
        d[2] = width | (height << 15);
        unsigned swap = bgra && (!s.tileMode || s.mutableFormat);
        d[3] = cpp == 0 ? 0x02u | (1u<<10) | (1u<<13) | (1u<<16) | (6u<<19) :
               cpp == 1 ? 0x03u | (3u << 10) | (1u << 13) | (1u << 16) | (2u << 19) :
               cpp == 2 ? 0x0eu | (3u << 10) | (4u << 13) | (5u << 16) | (2u << 19) :
               0x30u | (swap << 8) | (3u << 10) | (4u << 13) | (5u << 16) | (6u << 19);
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
    }

    bool pairImages(const A830Surface& a, unsigned aw, unsigned ah, bool ab, unsigned ac, uint32_t as,
                    const A830Surface& b, unsigned bw, unsigned bh, bool bb, unsigned bc, uint32_t bs,
                    GpuRange descriptors, std::span<uint32_t> data) {
        if (!validSurface(a,aw,ah,ac) || !validSurface(b,bw,bh,bc) ||
            !descriptors.contains(160,64) || data.size()<40) return false;
        writeImage(data.first(16),a,aw,ah,ab,ac);
        writeImage(data.subspan(16,16),b,bw,bh,bb,bc);
        std::fill(data.begin()+32,data.begin()+40,0);
        data[32]=as;data[34]=1;data[36]=bs;data[38]=1;
        uint64_t sampler = descriptors.address + 128;
        registers(0xa9e0,{uint32_t(sampler),uint32_t(sampler>>32)});
        registers(0xa9e4,{uint32_t(descriptors.address),uint32_t(descriptors.address>>32)});
        registers(0xa9a7,{2});
        command(0x34,{0x920000,uint32_t(sampler),uint32_t(sampler>>32)});
        command(0x34,{0x924000,uint32_t(descriptors.address),uint32_t(descriptors.address>>32)});
        return true;
    }

    bool texture2D(GpuRange image, unsigned width, unsigned height, unsigned pitch, bool linear,
                   GpuRange descriptors, std::span<uint32_t> mappedDescriptors, bool bgra = false) {
        uint64_t bytes = uint64_t(pitch) * height;
        if (!image.contains(bytes,64)) return false;
        return texture2D({image.address,0,pitch,uint32_t(bytes),0,0,0,6,0,0},width,height,defaultSamplerWord(linear),
                         descriptors,mappedDescriptors,bgra);
    }

    bool texture2D(const A830Surface& s, unsigned width, unsigned height, bool linear,
                   GpuRange descriptors, std::span<uint32_t> mappedDescriptors, bool bgra) {
        return texture2D(s, width, height, defaultSamplerWord(linear), descriptors, mappedDescriptors, bgra);
    }

    bool texture2D(const A830Surface& s, unsigned width, unsigned height, uint32_t samplerWord,
                   GpuRange descriptors, std::span<uint32_t> mappedDescriptors, bool bgra, unsigned cpp = 4, GpuRange table = {}) {
        constexpr unsigned descriptorWords = 16;
        constexpr unsigned samplerWords = 4;
        bool paired = table.address!=0;
        if (paired && (!table.contains(1,1) || !descriptors.contains(144,64) || mappedDescriptors.size()<36)) return false;
        if (!validSurface(s,width,height,cpp) ||
            !descriptors.contains(4 * (descriptorWords + samplerWords), 64) ||
            mappedDescriptors.size() < descriptorWords + samplerWords) return false;
        if (paired) {
            auto b=mappedDescriptors.first(16);
            std::fill(b.begin(),b.end(),0);
            b[0]=uint32_t(table.address);
            b[1]=uint32_t(table.address>>32) | (4u<<17) | (1u<<20);
            b[2]=table.bytes;
            b[3]=5u | (3u<<10) | (1u<<13) | (1u<<16) | (2u<<19);
        }
        auto d = mappedDescriptors.subspan(paired?16:0,descriptorWords + samplerWords);
        writeImage(d,s,width,height,bgra,cpp);
        d[descriptorWords] = samplerWord;
        d[descriptorWords+2] = 1;
        uint64_t sampler = descriptors.address + descriptorWords * (paired?8:4);
        registers(0xa9e0, {uint32_t(sampler), uint32_t(sampler >> 32)});
        registers(0xa9e4, {uint32_t(descriptors.address), uint32_t(descriptors.address >> 32)});
        registers(0xa9a7, {paired?2u:1u});
        command(0x34, {0x520000, uint32_t(sampler), uint32_t(sampler >> 32)});
        command(0x34, {paired?0x924000u:0x524000u, uint32_t(descriptors.address), uint32_t(descriptors.address >> 32)});
        return true;
    }

    bool attribute(unsigned input, unsigned binding, DXGI_FORMAT format, unsigned offset,
                   GpuRange vertices, unsigned stride, uint64_t minVertices, bool instanced, unsigned divisor) {
        unsigned encoding, elementSize, swap = 0, flags = 0xc0000000u;
        switch (format) {
        case DXGI_FORMAT_R16G16_FLOAT: encoding = 0x45; elementSize = 4; break;
        case DXGI_FORMAT_R16G16_UINT: encoding = 0x46; elementSize = 4; flags = 0x40000000u; break;
        case DXGI_FORMAT_R16G16_SINT: encoding = 0x47; elementSize = 4; flags = 0x40000000u; break;
        case DXGI_FORMAT_R16G16_UNORM: encoding = 0x43; elementSize = 4; break;
        case DXGI_FORMAT_R16G16_SNORM: encoding = 0x44; elementSize = 4; break;
        case DXGI_FORMAT_R32_UINT: encoding = 0x4b; elementSize = 4; flags = 0x40000000u; break;
        case DXGI_FORMAT_R32_SINT: encoding = 0x4c; elementSize = 4; flags = 0x40000000u; break;
        case DXGI_FORMAT_R32G32_UINT: encoding = 0x68; elementSize = 8; flags = 0x40000000u; break;
        case DXGI_FORMAT_R32G32_SINT: encoding = 0x69; elementSize = 8; flags = 0x40000000u; break;
        case DXGI_FORMAT_R16G16B16A16_FLOAT: encoding = 0x62; elementSize = 8; break;
        case DXGI_FORMAT_R8G8B8A8_UINT: encoding = 0x33; elementSize = 4; flags = 0x40000000u; break;
        case DXGI_FORMAT_R16_SINT: encoding = 0x19; elementSize = 2; flags = 0x40000000u; break;
        case DXGI_FORMAT_R16_UINT: encoding = 0x18; elementSize = 2; flags = 0x40000000u; break;
        case DXGI_FORMAT_R32_FLOAT: encoding = 0x4a; elementSize = 4; break;
        case DXGI_FORMAT_R32G32_FLOAT: encoding = 0x67; elementSize = 8; break;
        case DXGI_FORMAT_R32G32B32_FLOAT: encoding = 0x74; elementSize = 12; break;
        case DXGI_FORMAT_R32G32B32A32_FLOAT: encoding = 0x82; elementSize = 16; break;
        case DXGI_FORMAT_R8G8B8A8_UNORM: encoding = 0x30; elementSize = 4; break;
        case DXGI_FORMAT_B8G8R8A8_UNORM: encoding = 0x30; elementSize = 4; swap = 1u << 28; break;
        default: return false;
        }
        if (input >= 12 || binding >= 32 || offset > 4095 || stride > 4095 || !minVertices ||
            !vertices.contains(uint64_t(stride) * (minVertices - 1) + offset + elementSize, 4)) return false;
        registers(0xa010 + 4 * binding,
                  {uint32_t(vertices.address), uint32_t(vertices.address >> 32), vertices.bytes, stride});
        registers(0xa090 + 2 * input, {flags | swap | (encoding << 20) | (offset << 5) | (unsigned(instanced) << 17) | binding, instanced ? divisor : 1u});
        return true;
    }

    bool blit2D(const A830Surface& dst, unsigned dstWidth, unsigned dstHeight, bool dstBgra,
                const A830Surface* src, unsigned srcWidth, unsigned srcHeight, bool srcBgra,
                std::span<const Scissor> dstRects, std::span<const Scissor> srcRects,
                uint32_t rgba, bool previousGpuWrites, bool appendFinish) {
        if (dstRects.empty() || !validSurface(dst, dstWidth, dstHeight)) return false;
        if (src) {
            if (srcRects.size() != dstRects.size() || !validSurface(*src, srcWidth, srcHeight)) return false;
            auto overlaps = [](uint64_t a, uint64_t aLen, uint64_t b, uint64_t bLen) {
                return aLen && bLen && a < b + bLen && b < a + aLen;
            };
            if (overlaps(src->address, src->layerBytes, dst.address, dst.layerBytes) ||
                overlaps(src->address, src->layerBytes, dst.flagsAddress, dst.flagsBytes) ||
                overlaps(src->flagsAddress, src->flagsBytes, dst.address, dst.layerBytes) ||
                overlaps(src->flagsAddress, src->flagsBytes, dst.flagsAddress, dst.flagsBytes)) return false;
        }
        for (size_t i = 0; i < dstRects.size(); ++i) {
            const auto& d = dstRects[i];
            if (d.left >= d.right || d.top >= d.bottom || d.right > dstWidth || d.bottom > dstHeight) return false;
            if (src) {
                const auto& s = srcRects[i];
                if (s.left >= s.right || s.top >= s.bottom || s.right > srcWidth || s.bottom > srcHeight) return false;
            }
        }
        words.reserve(words.size() + 48 + dstRects.size() * 10);
        command(0x17, {1});
        prepareCaches(previousGpuWrites, false);
        registers(0x88e5, {0x087009f0});
        constexpr uint32_t rgba8 = 0x30;
        uint32_t control = (15u << 20) | (rgba8 << 8) | (src ? 0u : (1u << 7));
        registers(0x8c00, {control, 0});
        registers(0x8500, {control});
        registers(0xb2d1, {0, 1u << 29});
        registers(0xa9bf, {(15u << 12) | (rgba8 << 3)});
        unsigned dstSwap = dstBgra && (!dst.tileMode || dst.mutableFormat);
        uint32_t dstInfo = rgba8 | (dst.tileMode << 8) | (dstSwap << 10) |
                           (unsigned(dst.flagsAddress != 0) << 12) |
                           ((dst.tileMode ? dst.mutableFormat : 0u) << 17);
        registers(0x8c17, {dstInfo, uint32_t(dst.address), uint32_t(dst.address >> 32), dst.pitch >> 6});
        if (dst.flagsAddress)
            registers(0x8c20, {uint32_t(dst.flagsAddress), uint32_t(dst.flagsAddress >> 32),
                               (dst.flagsPitch >> 6) | ((dst.flagsBytes >> 7) << 11)});
        if (src) {
            unsigned srcSwap = srcBgra && (!src->tileMode || src->mutableFormat);
            uint32_t srcInfo = rgba8 | (src->tileMode << 8) | (srcSwap << 10) |
                               (unsigned(src->flagsAddress != 0) << 12) | 0x500000u |
                               ((src->tileMode ? src->mutableFormat : 0u) << 29);
            registers(0xb2c0, {srcInfo, srcWidth | (srcHeight << 15),
                               uint32_t(src->address), uint32_t(src->address >> 32), src->pitch << 3});
            if (src->flagsAddress)
                registers(0xb2ca, {uint32_t(src->flagsAddress), uint32_t(src->flagsAddress >> 32),
                                   (src->flagsPitch >> 6) | ((src->flagsBytes >> 7) << 11)});
        } else {
            registers(0x8c2c, {rgba & 255u, (rgba >> 8) & 255u, (rgba >> 16) & 255u, (rgba >> 24) & 255u});
        }
        for (size_t i = 0; i < dstRects.size(); ++i) {
            const auto& d = dstRects[i];
            uint32_t tl = d.left | (d.top << 16);
            uint32_t br = (d.right - 1) | ((d.bottom - 1) << 16);
            if (src) {
                const auto& s = srcRects[i];
                registers(0x8501, {s.left << 8, (s.right - 1) << 8, s.top << 8, (s.bottom - 1) << 8, tl, br});
            } else {
                registers(0x8505, {tl, br});
            }
            command(0x2c, {3});
        }
        if (appendFinish) {
            const auto tail = finishTriangles();
            words.insert(words.end(), tail.begin(), tail.end());
        }
        return true;
    }
};

}
