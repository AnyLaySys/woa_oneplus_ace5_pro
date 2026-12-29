#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

namespace a830 {

enum class Stage { pixel, vertex };

struct ShaderProgram {
    Stage stage{};
    bool stencilOnly{};
    unsigned inputMask{}, inputCount{}, outputMask{}, outputReg{}, fullRegisters{}, instructionGroups{};
    std::array<unsigned,12> inputs{};
    std::array<unsigned,8> varyings{}, varyingRegs{};
    std::array<unsigned,2> lengths{}, bases{};
    unsigned constantVectors{}, secondary{}, vertexIdReg = 0xfc, flatMask{};
    bool samplesTexture{}, linear{}, derivatives{}, fragXY{}, texelPair{}, twoTextures{};
    unsigned textureSlot{}, biasMask{};
    std::vector<uint64_t> binary;
};

namespace dxbc {

enum class Opcode : unsigned {
    exponent = 25, logarithm = 47, ceil = 66, ieq = 32, otherwise = 18, merge = 21, ilt = 34, branch = 31, fraction = 26, ddx = 11, ddy = 12, ult = 79, ige = 33, loop = 48, endloop = 22, floor = 65, swapc = 142, vertexId = 96,
    ftoi = 27, imad = 35, ishr = 42, load = 45, bitAnd = 1, div = 14, eq = 24, ge = 29,
    iadd = 30, itof = 43, lt = 49, movc = 55,
    ne = 57, bitOr = 60, rsq = 68, sampleBias = 74, sqrt = 75, utof = 86, dx = 122, dy = 124, rcp = 129,
    add = 0, dp2 = 15, dp3 = 16, dp4 = 17, mad = 50, min = 51, max = 52, mov = 54, mul = 56,
    ret = 62, sample = 69, resource = 88, constantBuffer = 89, sampler = 90, input = 95, pixelInput = 98, systemInput = 100, output = 101,
    systemOutput = 103, temps = 104, flags = 106
};

enum class Kind { undefined, immediate, constant, reg };

struct Value {
    Kind kind{};
    uint32_t bits{};
    unsigned modifier{};
};

using Vector = std::array<Value, 4>;

struct Operand {
    unsigned type{}, index{}, mask{}, vectorOffset{}, modifier{};
    bool relative{};
    unsigned temp{}, component{};
    std::array<unsigned, 4> lanes{};
    Vector literals{};
};

static inline uint32_t applyFloatModifier(uint32_t bits, unsigned modifier) {
    if (modifier & 2) bits &= 0x7fffffffu;
    if (modifier & 1) bits ^= 0x80000000u;
    return bits;
}

inline bool operand(std::span<const uint32_t>& tokens, bool destination, Operand& out) {
    if (tokens.empty()) return false;
    uint32_t word = tokens.front();
    tokens = tokens.subspan(1);
    bool extended = (word & 0x80000000u) != 0;
    word &= ~0x80000000u;
    if (extended) {
        if (tokens.empty()) return false;
        uint32_t ext = tokens.front();
        tokens = tokens.subspan(1);
        if ((ext & ~0x1c0c0u) != 1 || ((ext >> 14) & 7) > 2 || (destination && (ext & 0xc0))) return false;
        out.modifier = (ext >> 6) & 0xffu;
        if (out.modifier > 3) return false;
    }
    unsigned components = word & 3;
    out.type = (word >> 12) & 255;
    if (out.type == 4) {
        if (destination || (word != 0x4001 && word != 0x4002)) return false;
        unsigned count = components == 1 ? 1 : 4;
        if (tokens.size() < count) return false;
        for (unsigned i = 0; i < 4; ++i)
            out.literals[i] = {Kind::immediate, applyFloatModifier(tokens[count == 1 ? 0 : i], out.modifier), 0};
        tokens = tokens.subspan(count);
        return true;
    }
    bool cb = out.type == 8 && !destination;
    if (cb && ((word >> 20) == 0x42 || (word >> 20) == 0x62)) {
        if (components!=2) return false;
        out.relative = true;
        bool offset = (word >> 20) == 0x62;
        if (tokens.size() < (offset ? 4u : 3u)) return false;
        out.index = tokens.front();
        tokens = tokens.subspan(1);
        if (offset) { out.vectorOffset = tokens.front(); tokens = tokens.subspan(1); }
        if ((tokens.front() & ~0x30u) != 0x10000au) return false;
        out.component = (tokens.front() >> 4) & 3;
        out.temp = tokens[1];
        tokens = tokens.subspan(2);
    } else {
        if ((!cb && out.type > 2) || components != 2 || (word >> 20) != (cb ? 2u : 1u) ||
            tokens.size() < (cb ? 2u : 1u)) return false;
        out.index = tokens.front();
        tokens = tokens.subspan(1);
        if (cb) {
            out.vectorOffset = tokens.front();
            tokens = tokens.subspan(1);
        }
    }
    unsigned mode = (word >> 2) & 3;
    unsigned selection = (word >> 4) & 255;
    if (destination) {
        out.mask = selection;
        return mode == 0 && selection && selection <= 15;
    }
    if (mode != 1 && (mode != 2 || selection > 3)) return false;
    for (unsigned i = 0; i < 4; ++i)
        out.lanes[i] = mode == 2 ? selection : (selection >> (2 * i)) & 3;
    return true;
}

class Compiler {
    static constexpr unsigned scalarLimit = 48 * 4;
    ShaderProgram program;
    std::array<Vector,12> inputs{};
    std::array<Vector,8> varyings{};
    Vector output{};
    bool pendingSs{};
    unsigned baryCount{};
    std::vector<Vector> temporaries;
    std::array<bool, scalarLimit> used{};
    std::array<unsigned, scalarLimit> ready{};
    std::array<bool, scalarLimit> needSy{}, pendingTextureRead{};
    unsigned footprint{}, cycles{};
    unsigned textureMask{}, samplerMask{};
    bool bufferDeclared{}, executable{}, declaredTemps{}, declaredFlags{}, anySy{};

    struct Fork {
        Value condition;
        std::vector<Vector> before, taken;
        bool nonzero;
    };
    std::vector<Fork> forks;

    void reserve(Value value) {
        if (value.kind == Kind::reg) used[value.bits] = true;
    }

    void collect() {
        used.fill(false);
        for (const auto& f:forks) {
            reserve(f.condition);
            for (const auto& v:f.before) for (Value x:v) reserve(x);
            for (const auto& v:f.taken) for (Value x:v) reserve(x);
        }
        for (const auto& v : inputs) for (Value value : v) reserve(value);
        for (const auto& v : varyings) for (Value value : v) reserve(value);
        for (Value value : output) reserve(value);
        for (const Vector& temp : temporaries)
            for (Value value : temp) reserve(value);
    }

    unsigned allocate(unsigned size) {
        unsigned fallback = scalarLimit;
        for (unsigned first = 0; first + size <= scalarLimit; first += size) {
            if (std::find(used.begin() + first, used.begin() + first + size, true) != used.begin() + first + size)
                continue;
            if (fallback != scalarLimit && first + size > footprint) break;
            if (anySy && first + size <= footprint) {
                bool busy = false;
                for (unsigned i = first; i < first + size; ++i) busy |= needSy[i] || pendingTextureRead[i];
                if (busy) {
                    if (fallback == scalarLimit) fallback = first;
                    continue;
                }
            }
            std::fill_n(used.begin() + first, size, true);
            footprint = std::max(footprint, first + size);
            return first;
        }
        if (fallback != scalarLimit) std::fill_n(used.begin() + fallback, size, true);
        return fallback;
    }

    uint64_t consumeSy(std::initializer_list<unsigned> regs, bool writing = false) {
        if (!anySy) return 0;
        for (unsigned r : regs) {
            if (r < scalarLimit && (needSy[r] || (writing && pendingTextureRead[r]))) {
                needSy.fill(false);
                pendingTextureRead.fill(false);
                anySy = false;
                return 1ull << 60;
            }
        }
        return 0;
    }

    void padTo(unsigned earliest) {
        while (cycles < earliest) {
            unsigned gap = earliest - cycles;
            unsigned count = gap > 8 ? 8 : gap;
            program.binary.push_back(uint64_t(count - 1) << 40);
            cycles += count;
        }
    }

    void emit(uint64_t encoding, unsigned dst, unsigned earliest, uint64_t sy = 0) {
        padTo(earliest);
        sy |= consumeSy({dst}, true);
        if (pendingSs) {
            if ((encoding >> 61) == 5) { program.binary.push_back(1ull << 44); ++cycles; }
            else encoding |= 1ull << 44;
            pendingSs = false;
        }
        program.binary.push_back(encoding | sy | (uint64_t(dst) << 32));
        cycles++;
        ready[dst] = cycles + 3;
    }

    void move(unsigned dst, Value value) {
        constexpr uint64_t mov32 = (1ull << 61) | (3ull << 50) | (3ull << 46);
        uint64_t source = value.kind == Kind::immediate ? 2 : value.kind == Kind::constant ? 1 : 0;
        uint64_t sy = source ? 0 : consumeSy({value.bits});
        emit(mov32 | (source << 53) | value.bits, dst, source ? 0 : ready[value.bits], sy);
    }

    bool unary(Value a, bool sat, Value& result) {
        unsigned mod = a.modifier;
        a.modifier = 0;
        if (!materialize(a)) return false;
        unsigned reg = allocate(1);
        if (reg == scalarLimit) return false;
        uint64_t sy = consumeSy({a.bits});
        uint64_t instruction = (2ull << 61) | (6ull << 53) | (1ull << 52) |
                               (uint64_t(sat) << 42) | (uint64_t(mod) << 14) | a.bits;
        emit(instruction, reg, ready[a.bits], sy);
        result = {Kind::reg, reg, 0};
        return true;
    }

    bool materialize(Value& value) {
        if (value.kind == Kind::undefined) return false;
        if (value.kind != Kind::reg) {
            unsigned reg = allocate(1);
            if (reg == scalarLimit) return false;
            move(reg, value);
            value = {Kind::reg, reg, value.modifier};
        }
        if (value.modifier) return unary(value, false, value);
        return true;
    }

    Vector* location(const Operand& op) {
        if (op.type == 0) return op.index < temporaries.size() ? &temporaries[op.index] : nullptr;
        if (op.index >= inputs.size()) return nullptr;
        if (op.type == 1 && program.inputs[op.index]) return &inputs[op.index];
        if (op.type == 2 && !op.index && program.outputMask) return &output;
        if (op.type == 2 && op.index < varyings.size() && program.varyings[op.index]) return &varyings[op.index];
        return nullptr;
    }

    bool indexedConstant(const Operand& op,Vector& result) {
        if (program.stage != Stage::vertex || op.temp >= temporaries.size()) return false;
        Value index = temporaries[op.temp][op.component];
        Value limit{Kind::immediate,program.lengths[op.index]-op.vectorOffset},zero{Kind::immediate,0},valid{},bounded{},scaled{};
        if (!binary(20,index,limit,valid,false,0) || !ternaryMad(index,valid,zero,bounded,false,9) ||
            !binary(54,bounded,{Kind::immediate,2},scaled)) return false;
        unsigned offset = (program.bases[op.index]+op.vectorOffset)*4;
        if (offset > 508) return false;
        unsigned tmp = allocate(1);
        if (tmp >= scalarLimit / 2) return false;
        emit((1ull<<61) | (3ull<<50) | (4ull<<46) | scaled.bits, tmp*2, ready[scaled.bits]);
        padTo(ready[tmp*2]);
        program.binary.push_back(0x201100f400000000ull | (tmp*2));
        ++cycles;
        padTo(cycles+6);
        unsigned dst = allocate(4);
        if (dst == scalarLimit) return false;
        for (unsigned i=0; i<4; ++i)
            emit((1ull<<61) | (3ull<<50) | (3ull<<46) | (uint64_t(i==3)<<45) | 0xc00 | (offset+i),dst+i,0);
        for (unsigned i=0; i<4; ++i) {
            if (!ternaryMad({Kind::reg,dst+op.lanes[i]},valid,zero,result[i],false,9)) return false;
            result[i].modifier = op.modifier;
        }
        return true;
    }

    bool read(std::span<const uint32_t>& body, Vector& result) {
        Operand op{};
        if (!operand(body, false, op)) return false;
        if (op.type == 4) {
            result = op.literals;
            return true;
        }
        if (op.type == 8) {
            if (op.index >= program.lengths.size() || op.vectorOffset >= program.lengths[op.index]) return false;
            if (op.relative) {
                if (op.temp>=temporaries.size()) return false;
                auto index=temporaries[op.temp][op.component];
                if (index.kind!=Kind::immediate) return indexedConstant(op,result);
                if (index.bits>=program.lengths[op.index]-op.vectorOffset) return false;
                op.vectorOffset+=index.bits;
            }
            for (unsigned i = 0; i < 4; ++i)
                result[i] = {Kind::constant, (program.bases[op.index] + op.vectorOffset) * 4 + op.lanes[i], op.modifier};
            return true;
        }
        Vector* source = location(op);
        if (!source) return false;
        for (unsigned i = 0; i < 4; ++i) {
            Value v = (*source)[op.lanes[i]];
            if (v.kind == Kind::immediate) v.bits = applyFloatModifier(v.bits, op.modifier);
            else v.modifier = op.modifier;
            result[i] = v;
        }
        return true;
    }

    bool declaration(Opcode opcode, unsigned controls, std::span<const uint32_t> body) {
        if (executable) return false;
        if (opcode == Opcode::flags) {
            if (declaredFlags || (controls & ~0x10800u) || !body.empty()) return false;
            declaredFlags = true;
            return true;
        }
        if (opcode == Opcode::constantBuffer) {
            program.constantVectors = (program.constantVectors + 3u) & ~3u;
            if ((controls & ~0x800u) || body.size() != 3 || body[0] != 0x208e46 || body[1] >= program.lengths.size() ||
                program.lengths[body[1]] || !body[2] || body[2] > 256 - program.constantVectors) return false;
            program.bases[body[1]] = program.constantVectors;
            program.lengths[body[1]] = body[2];
            program.constantVectors += body[2];
            return true;
        }
        if (opcode == Opcode::resource) {
            if (program.stage!=Stage::pixel || body.size()!=3 || body[0]!=0x107000 || body[1]>1) return false;
            if (!bufferDeclared && !textureMask && !samplerMask && controls==0x800 && !body[1] && body[2]==0x4444) {
                bufferDeclared=true;
                return true;
            }
            if (controls!=0x1800 || body[2]!=0x5555 || (textureMask & (1u<<body[1])) ||
                (bufferDeclared && !body[1])) return false;
            textureMask |= 1u<<body[1];
            return true;
        }
        if (opcode == Opcode::sampler) {
            if (program.stage!=Stage::pixel || bufferDeclared || controls || body.size()!=2 ||
                body[0]!=0x106000 || body[1]>1 || (samplerMask & (1u<<body[1]))) return false;
            samplerMask |= 1u<<body[1];
            return true;
        }
        if (opcode == Opcode::systemInput) {
            Operand pos{};
            if (program.stage != Stage::pixel || program.inputs[0] || controls != 0x2000 ||
                !operand(body,true,pos) || pos.index || pos.type != 1 || !pos.mask ||
                body.size() != 1 || body[0] != 1) return false;
            if (pos.mask & ~3u) return true;
            program.inputs[0] = pos.mask;
            program.fragXY = true;
            inputs[0][0] = {Kind::reg,28};
            inputs[0][1] = {Kind::reg,29};
            return true;
        }
        if (opcode == Opcode::pixelInput ? controls != 0x1000u && controls != 0x2000u && controls != 0x800u : controls != 0) return false;
        if (opcode == Opcode::temps) {
            if (declaredTemps || body.size() != 1 || body.front() > 128) return false;
            declaredTemps = true;
            temporaries.resize(body.front());
            return true;
        }
        Operand op{};
        if (!operand(body, true, op)) return false;
        if (op.index >= inputs.size() || ((opcode == Opcode::pixelInput || opcode == Opcode::output ||
            opcode == Opcode::systemOutput) && op.index >= varyings.size())) return false;
        if (opcode == Opcode::pixelInput) {
            bool flat = controls == 0x800u;
            if (program.stage != Stage::pixel || op.type != 1 || !body.empty() ||
                (baryCount && !flat && program.linear != (controls == 0x2000u)) || (flat && !baryCount) ||
                (baryCount && op.index < program.inputCount - 1)) return false;
            auto& mask = program.inputs[op.index];
            if ((op.mask & mask) || (mask && std::countr_zero(op.mask)<int(std::bit_width(mask)))) return false;
            if (!op.index) return false;
            if (!flat) program.linear = controls == 0x2000u;
            program.inputCount = op.index + 1;
            mask |= op.mask;
            for (unsigned i = 0; i < 4; ++i) {
                if (!(op.mask & (1u << i))) continue;
                if (baryCount >= 24) return false;
                inputs[op.index][i] = {Kind::reg,4 + baryCount};
                uint64_t bary = (2ull << 61) | (57ull << 53) | (1ull << 52) | 0x2000 | baryCount;
                if (flat) {
                    program.flatMask |= 1u << baryCount;
                    bary |= (1ull << 50) | (uint64_t(0x2000u | baryCount) << 16);
                }
                emit(bary,4 + baryCount,0);
                program.inputMask |= 1u << baryCount++;
            }
            footprint = 4 + baryCount;
            return true;
        }
        if (opcode == Opcode::vertexId) {
            if (program.stage!=Stage::vertex || op.type!=1 || program.inputs[op.index] ||
                op.mask!=1 || body.size()!=1 || body.front()!=6 || program.vertexIdReg!=0xfc) return false;
            program.vertexIdReg=op.index*4;
            program.inputs[op.index]=1;
            inputs[op.index][0]={Kind::reg,program.vertexIdReg};
            footprint=std::max(footprint,program.vertexIdReg+1);
            return true;
        }
        if (opcode == Opcode::input) {
            if (program.stage != Stage::vertex || op.type != 1 || program.inputs[op.index] || !body.empty()) return false;
            program.inputs[op.index] = op.mask;
            program.inputCount = std::max(program.inputCount,op.index + 1);
            program.inputMask |= 1u << op.index;
            for (unsigned i = 0; i < 4; ++i)
                if (op.mask & (1u << i)) inputs[op.index][i] = {Kind::reg,op.index * 4 + i};
            footprint = std::max(footprint,op.index * 4 + 4);
            return true;
        }
        if (op.index) {
            if ((program.stage == Stage::pixel && op.index != 1) || opcode != Opcode::output || op.type != 2 ||
                (program.varyings[op.index] & op.mask) || !body.empty()) return false;
            program.varyings[op.index] |= op.mask;
            return true;
        }
        if (op.type != 2 || program.outputMask) return false;
        if (program.stage == Stage::vertex) {
            if (opcode != Opcode::systemOutput || body.size() != 1 || body.front() != 1 || op.mask != 15) return false;
        } else if (opcode != Opcode::output || !body.empty()) return false;
        program.outputMask = op.mask;
        return true;
    }

    bool binary(unsigned op, Value a, Value b, Value& result, bool sat = false, unsigned condition = 0) {
        if (!materialize(a) || !materialize(b)) return false;
        unsigned reg = allocate(1);
        if (reg == scalarLimit) return false;
        uint64_t sy = consumeSy({a.bits, b.bits});
        uint64_t instruction = (2ull << 61) | (1ull << 52) | (uint64_t(op) << 53) | (uint64_t(condition) << 48) |
                               (uint64_t(sat) << 42) | (uint64_t(b.bits) << 16) | a.bits;
        emit(instruction, reg, std::max(ready[a.bits], ready[b.bits]), sy);
        result = {Kind::reg, reg, 0};
        return true;
    }

    bool ternaryMad(Value a, Value b, Value c, Value& result, bool sat = false, unsigned op = 7) {
        if (!materialize(a) || !materialize(b) || !materialize(c)) return false;
        unsigned reg = allocate(1);
        if (reg == scalarLimit) return false;
        uint64_t sy = consumeSy({a.bits, b.bits, c.bits});
        uint64_t instruction = (3ull << 61) | (uint64_t(op) << 55) | (uint64_t(b.bits) << 47) |
                               (uint64_t(sat) << 42) | (uint64_t(c.bits) << 16) | a.bits;
        emit(instruction, reg, std::max(ready[a.bits], std::max(ready[b.bits], ready[c.bits])), sy);
        result = {Kind::reg, reg, 0};
        return true;
    }

    bool extendedAlu(Opcode op, Value a, Value b, Value c, Value& out, bool sat) {
        Value zero{Kind::immediate,0},tmp{};
        if (op == Opcode::fraction) {
            if (!materialize(a) || !extendedAlu(Opcode::floor,a,{},{},tmp,false)) return false;
            tmp.modifier=1;
            return binary(0,a,tmp,out,sat);
        }
        if (op == Opcode::floor || op == Opcode::ceil) {
            if (!materialize(a)) return false;
            unsigned reg=allocate(1);
            if (reg==scalarLimit) return false;
            emit((2ull<<61) | ((op==Opcode::ceil?10ull:9ull)<<53) | (1ull<<52) | (uint64_t(sat)<<42) | a.bits,reg,ready[a.bits],consumeSy({a.bits}));
            out={Kind::reg,reg};
            return true;
        }
        if (op == Opcode::ishr)
            return !sat && b.kind == Kind::immediate && b.bits < 32 && !a.modifier && binary(56,a,b,out);
        if (op == Opcode::imad) {
            if (sat || a.modifier || b.modifier || c.modifier) return false;
            Value product{}, cross{}, high{};
            return binary(50,a,b,product) && ternaryMad(a,b,product,cross,false,3) &&
                   ternaryMad(b,a,cross,high,false,3) && binary(16,high,c,out);
        }
        if (op == Opcode::movc) {
            if (a.modifier || !binary(20,a,zero,tmp,false,5)) return false;
            return ternaryMad(b,tmp,c,out,sat,9);
        }
        if (op==Opcode::ieq)
            return !sat && !a.modifier && !b.modifier && binary(20,a,b,tmp,false,4) && binary(18,zero,tmp,out);
        if (op == Opcode::ult || op == Opcode::ilt)
            return !sat && !a.modifier && !b.modifier && binary(op==Opcode::ilt?21:20,a,b,tmp,false,0) && binary(18,zero,tmp,out);
        if (op == Opcode::lt || op == Opcode::ge || op == Opcode::ne || op == Opcode::eq) {
            unsigned cond = op == Opcode::lt ? 0 : op == Opcode::ge ? 3 : op == Opcode::eq ? 4 : 5;
            return !sat && binary(5,a,b,tmp,false,cond) && binary(18,zero,tmp,out);
        }
        if (op == Opcode::bitAnd || op == Opcode::bitOr)
            return !sat && !a.modifier && !b.modifier && binary(op == Opcode::bitAnd ? 28 : 29,a,b,out);
        if (op == Opcode::iadd) {
            if (a.kind==Kind::immediate && b.kind==Kind::immediate && !sat) {
                out={Kind::immediate,a.bits+b.bits};
                return true;
            }
            if (sat || a.modifier > 1 || b.modifier > 1 || (a.modifier && b.modifier)) return false;
            if (a.modifier) std::swap(a,b);
            unsigned fn = b.modifier ? 18 : 16;
            b.modifier = 0;
            return binary(fn,a,b,out);
        }
        bool divide = op == Opcode::div;
        Value v = divide ? b : a;
        bool convert = op == Opcode::itof || op == Opcode::utof || op == Opcode::ftoi;
        if (convert && v.modifier) return false;
        if (!materialize(v)) return false;
        unsigned reg = allocate(1);
        if (reg == scalarLimit) return false;
        auto sy = consumeSy({v.bits});
        if (convert) {
            unsigned type = op == Opcode::ftoi ? 1 : op == Opcode::itof ? 5 : 3;
            unsigned to = op == Opcode::ftoi ? 5 : 1;
            emit((1ull<<61) | (uint64_t(type)<<50) | (uint64_t(to)<<46) | v.bits,reg,ready[v.bits],sy);
        } else if (op == Opcode::dx || op == Opcode::dy) {
            if (program.stage != Stage::pixel) return false;
            program.derivatives = true;
            unsigned fn = op == Opcode::dx ? 14 : 15;
            emit((5ull<<61) | (uint64_t(fn)<<54) | (1ull<<44) | (1ull<<40) | (uint64_t(v.bits)<<1) | 1,
                 reg,ready[v.bits]+3,sy);
            needSy[reg] = anySy = true;
        } else {
            unsigned fn = op == Opcode::rsq ? 1 : op == Opcode::sqrt ? 6 : op==Opcode::exponent ? 3 : op==Opcode::logarithm ? 2 : 0;
            emit((4ull<<61) | (uint64_t(fn)<<53) | (1ull<<52) | v.bits,reg,ready[v.bits]+3,sy);
            pendingSs = true;
        }
        tmp = {Kind::reg,reg};
        if (divide) return binary(3,a,tmp,out,sat);
        if (sat) return unary(tmp,true,out);
        out = tmp;
        return true;
    }

    bool arithmetic(Opcode opcode, bool sat, std::span<const uint32_t> body) {
        Operand dst{};
        Vector a{}, b{}, c{};
        collect();
        if (!operand(body, true, dst) || dst.type == 1 || !read(body, a)) return false;
        if (!forks.empty() && dst.type!=0) return false;
        Vector* target = location(dst);
        if (!target || (dst.type == 2 && (dst.mask & ~(dst.index ? program.varyings[dst.index] : program.outputMask)))) return false;
        bool single = opcode==Opcode::ceil || opcode==Opcode::logarithm || opcode==Opcode::exponent || opcode == Opcode::fraction || opcode == Opcode::floor || opcode == Opcode::ftoi || opcode == Opcode::mov ||
                      opcode == Opcode::itof || opcode == Opcode::utof ||
                      opcode == Opcode::rcp || opcode == Opcode::sqrt || opcode == Opcode::rsq ||
                      opcode == Opcode::dx || opcode == Opcode::dy;
        if (!single && !read(body, b)) return false;
        if ((opcode == Opcode::imad || opcode == Opcode::mad || opcode == Opcode::movc) && !read(body, c)) return false;
        if (!body.empty()) return false;
        if (opcode >= Opcode::dp2 && opcode <= Opcode::dp4) {
            unsigned width = unsigned(opcode) - unsigned(Opcode::dp2) + 2;
            for (unsigned i = 0; i < width; ++i)
                if (!materialize(a[i]) || !materialize(b[i])) return false;
            Value sum{};
            if (width == 4) {
                Value p0{}, p1{};
                if (!binary(3, a[0], b[0], p0) || !binary(3, a[1], b[1], p1)) return false;
                if (!ternaryMad(a[2], b[2], p0, p0) || !ternaryMad(a[3], b[3], p1, p1)) return false;
                if (!binary(0, p0, p1, sum, sat)) return false;
            } else {
                if (!binary(3, a[0], b[0], sum)) return false;
                for (unsigned i = 1; i < width; ++i)
                    if (!ternaryMad(a[i], b[i], sum, sum, sat && i + 1 == width)) return false;
            }
            for (unsigned i = 0; i < 4; ++i)
                if (dst.mask & (1u << i)) (*target)[i] = sum;
            return true;
        }
        if (opcode != Opcode::mov && opcode != Opcode::add && opcode != Opcode::mad &&
            opcode != Opcode::min && opcode != Opcode::max && opcode != Opcode::mul) {
            for (unsigned i=0; i<4; ++i)
                if ((dst.mask & (1u << i)) && !extendedAlu(opcode,a[i],b[i],c[i],(*target)[i],sat)) return false;
            return true;
        }
        if (opcode == Opcode::mov) {
            for (unsigned i = 0; i < 4; ++i) {
                if (!(dst.mask & (1u << i))) continue;
                if (a[i].kind == Kind::undefined) return false;
                if (sat || a[i].modifier) {
                    if (!unary(a[i], sat, (*target)[i])) return false;
                } else {
                    (*target)[i] = a[i];
                }
            }
            return true;
        }
        for (unsigned i = 0; i < 4; ++i) {
            if (!(dst.mask & (1u << i))) continue;
            if (!materialize(a[i]) || !materialize(b[i])) return false;
            if (opcode == Opcode::mad && !materialize(c[i])) return false;
        }
        unsigned operation = opcode == Opcode::min ? 1 : opcode == Opcode::max ? 2 : opcode == Opcode::mul ? 3 : 0;
        for (unsigned i = 0; i < 4; ++i) {
            if (!(dst.mask & (1u << i))) continue;
            if (opcode == Opcode::mad) {
                if (!ternaryMad(a[i], b[i], c[i], (*target)[i], sat)) return false;
            } else if (!binary(operation, a[i], b[i], (*target)[i], sat)) return false;
        }
        return true;
    }

    bool load(std::span<const uint32_t> body) {
        Operand dst{};
        Vector coord{};
        collect();
        if (!bufferDeclared || textureMask!=2 || samplerMask || !operand(body,true,dst) ||
            dst.type == 1 || !read(body,coord) || body.size()!=2 || body[0]!=0x107e46 || body[1]>1) return false;
        Vector *target=location(dst);
        if (!target || (dst.type==2 && dst.index)) return false;
        bool buffer=body[1]==0;
        if (!buffer && (coord[3].kind!=Kind::immediate || coord[3].bits)) return false;
        unsigned uv=allocate(2),result=allocate(4);
        if (uv==scalarLimit || result==scalarLimit) return false;
        for (unsigned i=0;i<2;++i) {
            if (buffer && i) coord[i]={Kind::immediate,0};
            if (coord[i].kind==Kind::undefined || coord[i].modifier) return false;
            move(uv+i,coord[i]);
        }
        uint64_t isam=(5ull<<61) | (uint64_t(buffer?3:1)<<44) | (15ull<<40) |
                      (uint64_t(body[1])<<25) | (uint64_t(buffer)<<18) | (uint64_t(uv)<<1) | 1;
        emit(isam,result,ready[uv+1]+3,consumeSy({result,result+1,result+2,result+3}, true));
        for (unsigned i=0;i<4;++i) {
            ready[result+i]=cycles;
            needSy[result+i]=true;
            if (dst.mask & (1u<<i)) (*target)[i]={Kind::reg,result+i};
        }
        pendingTextureRead[uv] = pendingTextureRead[uv + 1] = true;
        anySy=true;
        program.texelPair=true;
        return true;
    }

    bool conditionalSample(std::span<const uint32_t> test, bool nonzero, std::span<const uint32_t>& tokens) {
        if (program.stage!=Stage::pixel || test.size()!=2 || (test[0]&~0x30u)!=0x10000a ||
            test[1]>=temporaries.size() || tokens.empty()) return false;
        Value condition=temporaries[test[1]][(test[0]>>4)&3];
        uint32_t word=tokens.front();
        bool bias=(word&0x7ff)==unsigned(Opcode::sampleBias);
        if ((word&0xffffffu)!=(bias?unsigned(Opcode::sampleBias):unsigned(Opcode::sample))) return false;
        unsigned size=(word>>24)&127;
        if (size<5 || tokens.size()<size+7 || tokens[size]!=0x01000012 ||
            (tokens[size+1]!=0x05000036 && tokens[size+1]!=0x08000036)) return false;
        unsigned end=size+1+(tokens[size+1]>>24);
        if (end>=tokens.size() || tokens[end]!=0x01000015) return false;
        auto literal=tokens.subspan(size+4,end-size-4);
        Operand fallback{};
        if (!operand(literal,false,fallback) || fallback.type!=4 || !literal.empty()) return false;
        auto args=tokens.subspan(1,size-1);
        if (word>>31) {
            if (args[0]!=0x800000c2 || args[1]!=0x155543) return false;
            args=args.subspan(2);
        }
        auto dest=args;
        Operand dst{};
        if (args[0]!=tokens[size+2] || args[1]!=tokens[size+3] || !operand(dest,true,dst) ||
            dst.type || dst.index>=temporaries.size() || !sample(args,bias)) return false;
        for (unsigned i=0;i<4;++i) if (dst.mask&(1u<<i)) {
            Value& v=temporaries[dst.index][i];
            if (!extendedAlu(Opcode::movc,condition,nonzero?v:fallback.literals[i],nonzero?fallback.literals[i]:v,v,false)) return false;
        }
        tokens=tokens.subspan(end+1);
        return true;
    }

    bool sample(std::span<const uint32_t> body, bool bias) {
        Operand dst{};
        Vector coord{};
        collect();
        if (!textureMask || !samplerMask || !operand(body, true, dst) ||
            dst.type == 1 || !read(body, coord) || body.size() != (bias ? 6u : 4u) ||
            (body[0] & ~0xff0u) != 0x107006 || body[1]>1 || !(textureMask & (1u<<body[1])) || body[2] != 0x106000 ||
            body[3]!=body[1] || !(samplerMask & (1u<<body[3]))) return false;
        program.textureSlot = textureMask==2 ? 1u : 0u;
        unsigned slot = body[1]-program.textureSlot;
        program.twoTextures |= slot!=0;
        if (bias) program.biasMask |= 1u << slot;
        if (bias && (body[4] != 0x4001 || (body[5] & 0x7f800000u) == 0x7f800000u)) return false;

        Vector* target = location(dst);
        if (!target || (dst.type == 2 && (dst.mask & ~program.outputMask)) ||
            coord[0].kind == Kind::undefined || coord[1].kind == Kind::undefined) return false;
        if ((coord[0].modifier && !materialize(coord[0])) ||
            (coord[1].modifier && !materialize(coord[1]))) return false;
        unsigned uv = coord[0].bits;
        if (coord[0].kind != Kind::reg || coord[1].kind != Kind::reg || coord[1].bits != uv + 1) {
            uv = allocate(2);
            if (uv == scalarLimit) return false;
            move(uv, coord[0]);
            move(uv + 1, coord[1]);
        }
        unsigned result = allocate(4);
        if (result == scalarLimit) return false;
        unsigned earliest = std::max(ready[uv], ready[uv + 1]);
        if (earliest) earliest += 3;
        uint64_t sy = consumeSy({uv, uv + 1});
        uint64_t sam = (5ull << 61) | (3ull << 54) | (1ull << 44) |
                       (15ull << 40) | (uint64_t(uv) << 1) | 1;
        sy |= consumeSy({result,result+1,result+2,result+3}, true);
        sam |= (uint64_t(slot) << 25) | (uint64_t(slot) << 21);
        emit(sam, result, earliest, sy);
        for (unsigned i = 0; i < 4; ++i) {
            ready[result + i] = cycles;
            needSy[result + i] = true;
            unsigned channel = (body[0] >> (4+2*i)) & 3;
            if (dst.mask & (1u << i)) (*target)[i] = {Kind::reg, result + channel};
        }
        pendingTextureRead[uv] = pendingTextureRead[uv + 1] = true;
        anySy = true;
        program.samplesTexture = true;
        return true;
    }

    bool packOutput(const Vector& lanes, unsigned mask, unsigned& outputReg) {
        unsigned base = scalarLimit;
        bool contiguous = true;
        for (unsigned i = 0; i < 4; ++i) {
            if (!(mask & (1u << i))) continue;
            Value value = lanes[i];
            if (value.kind == Kind::undefined) return false;
            reserve(value);
            if (value.kind != Kind::reg || value.bits % 4 != i) contiguous = false;
            else if (base == scalarLimit) base = value.bits - i;
            else if (base != value.bits - i) contiguous = false;
        }
        if (!contiguous) {
            base = allocate(4);
            if (base == scalarLimit) return false;
            unsigned remaining = mask & 15;
            while (remaining) {
                unsigned next = std::countr_zero(remaining);
                for (unsigned i = next; i < 4; ++i) {
                    if (!(remaining & (1u << i))) continue;
                    auto v = lanes[i];
                    if (v.kind != Kind::reg || (ready[v.bits] <= cycles && !needSy[v.bits])) {
                        next = i;
                        break;
                    }
                }
                move(base + next, lanes[next]);
                remaining &= ~(1u << next);
            }
        }
        outputReg = base;
        return true;
    }

    bool finish() {
        if (!program.outputMask || (program.texelPair && program.samplesTexture)) return false;

        if (baryCount) program.binary[baryCount-1] |= 1ull << 47;
        used.fill(false);
        for (Value value : output) reserve(value);
        for (const auto& v : varyings) for (Value value : v) reserve(value);
        if (!packOutput(output, program.outputMask, program.outputReg)) return false;
        for (unsigned i = 1; i < varyings.size(); ++i)
            if (program.varyings[i] && !packOutput(varyings[i],program.varyings[i],program.varyingRegs[i])) return false;
        if (program.stage == Stage::pixel) program.secondary = program.varyings[1];
        uint64_t endSy = anySy ? (1ull << 60) : 0;
        program.binary.push_back((6ull << 55) | endSy | (uint64_t(pendingSs) << 44));
        program.fullRegisters = (footprint + 3) / 4;
        program.instructionGroups = unsigned((program.binary.size() + 15) / 16);
        program.binary.resize(std::max(size_t(program.instructionGroups) * 16, program.binary.size() + 4), 0);
        return true;
    }

public:
    bool compile(std::span<const uint32_t> tokens, ShaderProgram& result) {
        if (tokens.size() < 3 || tokens.size() > 65536 || tokens.size() != tokens[1]) return false;
        unsigned version = tokens[0] & 0xffff, stage = tokens[0] >> 16;
        if (stage > 1 || (version != 0x40 && version != 0x41 && version != 0x50)) return false;
        program.stage = stage ? Stage::vertex : Stage::pixel;
        tokens = tokens.subspan(2);
        std::span<const uint32_t> repeat{};
        unsigned iterations=0, budget=4096;
        while (!tokens.empty()) {
            if (!budget-- || program.binary.size()>4096) return false;
            unsigned word = tokens.front(), length = (word >> 24) & 127;
            if (!length || length > tokens.size()) return false;
            Opcode opcode = Opcode(word & 0x7ff);
            if (opcode==Opcode::ddx) opcode=Opcode::dx;
            if (opcode==Opcode::ddy) opcode=Opcode::dy;
            unsigned controls = word & 0xfff800;
            auto body = tokens.subspan(1, length - 1);
            tokens = tokens.subspan(length);
            if (word & 0x80000000u) {
                if (body.size()<2) return false;
                if (opcode==Opcode::load) {
                    if (body.size()<7 || (body.back()==0 ? body[0]!=0x80000042 || body[1]!=0x111103 :
                                                         body[0]!=0x800000c2 || body[1]!=0x155543)) return false;
                } else if ((opcode!=Opcode::sample && opcode!=Opcode::sampleBias) ||
                           body[0]!=0x800000c2 || body[1]!=0x155543) return false;
                body = body.subspan(2);
            }
            if (!executable && program.fragXY && opcode != Opcode::pixelInput && opcode != Opcode::systemInput &&
                opcode != Opcode::temps && opcode != Opcode::output) {
                if (!baryCount || !program.linear) return false;
                footprint = std::max(footprint,32u);
                collect();
                for (unsigned i=0; i<2; ++i) {
                    Value f{};
                    if (!extendedAlu(Opcode::utof,inputs[0][i],{},{},f,false) ||
                        !binary(3,f,{Kind::immediate,0x3d800000u},inputs[0][i])) return false;
                }
                executable = true;
            }
            switch (opcode) {
            case Opcode::branch: {
                if (controls&~0x40000u) return false;
                if (program.stage==Stage::pixel) {
                    if (!conditionalSample(body,controls!=0,tokens)) return false;
                } else {
                    Vector test{};
                    collect();
                    if (forks.size()>=4 || !repeat.empty() || !read(body,test) || !body.empty() ||
                        test[0].kind==Kind::undefined || test[0].modifier || temporaries.empty()) return false;
                    forks.push_back({test[0],temporaries,{},controls!=0});
                }
                executable=true;
                break;
            }
            case Opcode::otherwise:
                if (word!=0x01000012 || forks.empty() || !forks.back().taken.empty()) return false;
                forks.back().taken=temporaries;
                temporaries=forks.back().before;
                break;
            case Opcode::merge: {
                if (word!=0x01000015 || forks.empty()) return false;
                auto& f=forks.back();
                auto& other=f.taken.empty()?f.before:f.taken;
                if (other.size()!=temporaries.size()) return false;
                collect();
                for (unsigned j=0;j<other.size();++j) for (unsigned k=0;k<4;++k) {
                    auto& dst=temporaries[j][k];
                    auto a=other[j][k], b=dst;
                    if (a.kind==b.kind && a.bits==b.bits && a.modifier==b.modifier) continue;
                    if (a.kind==Kind::undefined || b.kind==Kind::undefined) { dst={}; continue; }
                    bool takenWhenNonzero=f.taken.empty()?!f.nonzero:f.nonzero;
                    if (!takenWhenNonzero) std::swap(a,b);
                    if (!extendedAlu(Opcode::movc,f.condition,a,b,dst,false)) return false;
                }
                forks.pop_back();
                break;
            }
            case Opcode::ieq:
            case Opcode::logarithm:
            case Opcode::exponent:
            case Opcode::ceil:
                if ((controls&~0x2000u) || !arithmetic(opcode,controls!=0,body)) return false;
                executable=true;
                break;
            case Opcode::loop:
                if (!forks.empty() || word!=0x01000030 || !executable || !repeat.empty()) return false;
                repeat=tokens;
                iterations=0;
                break;
            case Opcode::endloop:
                if (word!=0x01000016 || repeat.empty() || ++iterations>16) return false;
                tokens=repeat;
                break;
            case Opcode::ige: {
                if (repeat.empty() || tokens.data()!=repeat.data()+length || word!=0x07000021 ||
                    body[4]!=0x4001 || body[5]>16 || tokens.size()<3 || tokens[0]!=0x03040003 ||
                    tokens[2]!=body[1] || (tokens[1]&~0x30u)!=0x10000a ||
                    body[0]!=(0x100002u|(16u<<((tokens[1]>>4)&3))) || body[1]>=temporaries.size() ||
                    (body[2]&~0x30u)!=0x10000a || body[3]>=temporaries.size()) return false;
                auto idx=temporaries[body[3]][(body[2]>>4)&3];
                if (idx.kind!=Kind::immediate || idx.bits!=iterations) return false;
                bool done=iterations==body[5];
                temporaries[body[1]][(tokens[1]>>4)&3]={Kind::immediate,done?~0u:0u};
                tokens=tokens.subspan(3);
                if (done) {
                    while(!tokens.empty() && tokens.front()!=0x01000016) {
                        unsigned size=(tokens.front()>>24)&127;
                        if (!size || size>tokens.size() || (tokens.front()&2047)==48) return false;
                        tokens=tokens.subspan(size);
                    }
                    if (tokens.empty()) return false;
                    tokens=tokens.subspan(1);
                    repeat={};
                }
                break;
            }
            case Opcode::swapc: {
                Operand a{},b{};
                Vector test{},x{},y{};
                collect();
                if (!forks.empty() || controls || !operand(body,true,a) || !operand(body,true,b) || a.type || b.type ||
                    a.mask!=b.mask || a.index>=temporaries.size() || b.index>=temporaries.size() ||
                    !read(body,test) || !read(body,x) || !read(body,y) || !body.empty()) return false;
                for(unsigned i=0;i<4;++i) if(a.mask&(1u<<i)){
                    if (!extendedAlu(Opcode::movc,test[i],y[i],x[i],temporaries[a.index][i],false) ||
                        !extendedAlu(Opcode::movc,test[i],x[i],y[i],temporaries[b.index][i],false)) return false;
                }
                executable=true;
                break;
            }
            case Opcode::load:
                executable=true;
                if (controls || !load(body)) return false;
                break;
            case Opcode::sampleBias:
            case Opcode::sample:
                executable = true;
                if (controls || !sample(body,opcode == Opcode::sampleBias)) return false;
                break;
            case Opcode::ret:
                if (controls || !body.empty() || !tokens.empty() || !repeat.empty() || !forks.empty()) return false;
                if (!executable && program.stage==Stage::pixel && !program.outputMask && !program.inputCount &&
                    !program.constantVectors && !textureMask && !samplerMask && !bufferDeclared && !program.varyings[1]) {
                    program.stencilOnly=true;
                    program.outputMask=1;
                    output[0]={Kind::immediate,0};
                }
                if (!finish()) return false;
                result = std::move(program);
                return true;
            case Opcode::fraction:
            case Opcode::floor:
            case Opcode::ftoi:
            case Opcode::ishr:
            case Opcode::imad:
            case Opcode::bitAnd:
            case Opcode::div:
            case Opcode::eq:
            case Opcode::ge:
            case Opcode::iadd:
            case Opcode::itof:
            case Opcode::ilt:
            case Opcode::ult:
            case Opcode::lt:
            case Opcode::movc:
            case Opcode::ne:
            case Opcode::bitOr:
            case Opcode::rsq:
            case Opcode::sqrt:
            case Opcode::utof:
            case Opcode::dx:
            case Opcode::dy:
            case Opcode::rcp:
            case Opcode::mov:
            case Opcode::add:
            case Opcode::dp2:
            case Opcode::dp3:
            case Opcode::dp4:
            case Opcode::mad:
            case Opcode::min:
            case Opcode::max:
            case Opcode::mul:
                executable = true;
                if ((controls & ~0x2000u) || !arithmetic(opcode, (controls & 0x2000u) != 0, body)) return false;
                break;
            case Opcode::vertexId:
            case Opcode::input:
            case Opcode::constantBuffer:
            case Opcode::resource:
            case Opcode::sampler:
            case Opcode::systemInput:
            case Opcode::pixelInput:
            case Opcode::output:
            case Opcode::systemOutput:
            case Opcode::temps:
            case Opcode::flags:
                if (!declaration(opcode, controls, body)) return false;
                break;
            default: return false;
            }
        }
        return false;
    }
};

}

inline bool compileShader(std::span<const uint32_t> tokens, ShaderProgram& program) {
    return dxbc::Compiler{}.compile(tokens, program);
}

}
