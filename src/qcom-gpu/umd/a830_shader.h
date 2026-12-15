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
    unsigned inputMask{}, secondInputMask{}, varyingMask{}, varyingReg{}, pixelInputIndex{}, outputMask{}, outputReg{}, fullRegisters{}, instructionGroups{};
    unsigned constantVectors{};
    bool samplesTexture{};
    std::vector<uint64_t> binary;
};

namespace dxbc {

enum class Opcode : unsigned {
    add = 0, dp2 = 15, dp3 = 16, dp4 = 17, mad = 50, min = 51, max = 52, mov = 54, mul = 56,
    ret = 62, sample = 69, resource = 88, constantBuffer = 89, sampler = 90, input = 95, pixelInput = 98, output = 101,
    systemOutput = 103, temps = 104, flags = 106
};

enum class Kind { undefined, immediate, constant, reg };

struct Value {
    Kind kind{};
    uint32_t bits{};
};

using Vector = std::array<Value, 4>;

struct Operand {
    unsigned type{}, index{}, mask{}, vectorOffset{};
    std::array<unsigned, 4> lanes{};
    Vector literals{};
};

inline bool operand(std::span<const uint32_t>& tokens, bool destination, Operand& out) {
    if (tokens.empty()) return false;
    uint32_t word = tokens.front();
    tokens = tokens.subspan(1);
    unsigned components = word & 3;
    out.type = (word >> 12) & 255;
    if (out.type == 4) {
        if (destination || (word != 0x4001 && word != 0x4002)) return false;
        unsigned count = components == 1 ? 1 : 4;
        if (tokens.size() < count) return false;
        for (unsigned i = 0; i < 4; ++i)
            out.literals[i] = {Kind::immediate, tokens[count == 1 ? 0 : i]};
        tokens = tokens.subspan(count);
        return true;
    }
    bool cb = out.type == 8 && !destination;
    if ((!cb && out.type > 2) || components != 2 || (word >> 20) != (cb ? 2u : 1u) ||
        tokens.size() < (cb ? 2u : 1u)) return false;
    out.index = tokens.front();
    tokens = tokens.subspan(1);
    if (cb) {
        out.vectorOffset = tokens.front();
        tokens = tokens.subspan(1);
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
    Vector input{}, secondInput{}, output{}, varying{};
    std::vector<Vector> temporaries;
    std::array<bool, scalarLimit> used{};
    std::array<unsigned, scalarLimit> ready{};
    std::array<bool, scalarLimit> needSy{};
    unsigned footprint{}, cycles{};
    bool executable{}, declaredTemps{}, declaredFlags{}, textureDeclared{}, samplerDeclared{}, anySy{};

    void reserve(Value value) {
        if (value.kind == Kind::reg) used[value.bits] = true;
    }

    void collect() {
        used.fill(false);
        for (Value value : input) reserve(value);
        for (Value value : secondInput) reserve(value);
        for (Value value : varying) reserve(value);
        for (Value value : output) reserve(value);
        for (const Vector& temp : temporaries)
            for (Value value : temp) reserve(value);
    }

    unsigned allocate(unsigned size) {
        for (unsigned first = 0; first + size <= scalarLimit; first += size) {
            if (std::find(used.begin() + first, used.begin() + first + size, true) != used.begin() + first + size)
                continue;
            std::fill_n(used.begin() + first, size, true);
            footprint = std::max(footprint, first + size);
            return first;
        }
        return scalarLimit;
    }

    uint64_t consumeSy(std::initializer_list<unsigned> regs) {
        if (!anySy) return 0;
        for (unsigned r : regs) {
            if (r < scalarLimit && needSy[r]) {
                needSy.fill(false);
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

    bool materialize(Value& value) {
        if (value.kind == Kind::reg) return true;
        unsigned reg = allocate(1);
        if (value.kind == Kind::undefined || reg == scalarLimit) return false;
        move(reg, value);
        value = {Kind::reg, reg};
        return true;
    }

    Vector* location(const Operand& op) {
        if (op.type == 0 && op.index < temporaries.size()) return &temporaries[op.index];
        if (op.type == 1 && program.stage == Stage::pixel)
            return program.inputMask && op.index == program.pixelInputIndex ? &input : nullptr;
        if (op.index == 1 && op.type == 1 && program.secondInputMask) return &secondInput;
        if (op.index == 1 && op.type == 2 && program.varyingMask) return &varying;
        if (op.index != 0) return nullptr;
        if (op.type == 1 && program.inputMask) return &input;
        if (op.type == 2 && program.outputMask) return &output;
        return nullptr;
    }

    bool read(std::span<const uint32_t>& body, Vector& result) {
        Operand op{};
        if (!operand(body, false, op)) return false;
        if (op.type == 4) {
            result = op.literals;
            return true;
        }
        if (op.type == 8) {
            if (op.index != 0 || op.vectorOffset >= program.constantVectors) return false;
            for (unsigned i = 0; i < 4; ++i)
                result[i] = {Kind::constant, op.vectorOffset * 4 + op.lanes[i]};
            return true;
        }
        Vector* source = location(op);
        if (!source) return false;
        for (unsigned i = 0; i < 4; ++i) result[i] = (*source)[op.lanes[i]];
        return true;
    }

    bool declaration(Opcode opcode, unsigned controls, std::span<const uint32_t> body) {
        if (executable) return false;
        if (opcode == Opcode::flags) {
            if (declaredFlags || (controls & ~0x800u) || !body.empty()) return false;
            declaredFlags = true;
            return true;
        }
        if (opcode == Opcode::constantBuffer) {
            if (program.constantVectors || controls || body.size() != 3 ||
                body[0] != 0x208e46 || body[1] || !body[2] || body[2] > 64) return false;
            program.constantVectors = body[2];
            return true;
        }
        if (opcode == Opcode::resource) {
            if (program.stage != Stage::pixel || textureDeclared || controls != 0x1800 ||
                body.size() != 3 || body[0] != 0x107000 || body[1] != 0 || body[2] != 0x5555) return false;
            textureDeclared = true;
            return true;
        }
        if (opcode == Opcode::sampler) {
            if (program.stage != Stage::pixel || samplerDeclared || controls ||
                body.size() != 2 || body[0] != 0x106000 || body[1] != 0) return false;
            samplerDeclared = true;
            return true;
        }
        if (controls != (opcode == Opcode::pixelInput ? 0x1000u : 0u)) return false;
        if (opcode == Opcode::temps) {
            if (declaredTemps || body.size() != 1 || body.front() > 4096) return false;
            declaredTemps = true;
            temporaries.resize(body.front());
            return true;
        }
        Operand op{};
        if (!operand(body, true, op)) return false;
        if (opcode == Opcode::pixelInput) {
            if (program.stage != Stage::pixel || program.inputMask || op.index >= 32 || op.type != 1 ||
                (op.mask & (op.mask + 1)) || !body.empty()) return false;
            program.inputMask = op.mask;
            program.pixelInputIndex = op.index;
            unsigned lanes = std::bit_width(op.mask);
            for (unsigned i = 0; i < lanes; ++i) {
                input[i] = {Kind::reg, 4 + i};
                uint64_t bary = (2ull << 61) | (57ull << 53) | (1ull << 52) |
                                (uint64_t(i + 1 == lanes) << 47) | 0x2000 | i;
                emit(bary, 4 + i, 0);
            }
            footprint = 4 + lanes;
            return true;
        }
        if (op.index > 1) return false;
        if (opcode == Opcode::input) {
            unsigned& mask = op.index ? program.secondInputMask : program.inputMask;
            Vector& lanes = op.index ? secondInput : input;
            if (program.stage != Stage::vertex || op.type != 1 || mask || !body.empty()) return false;
            mask = op.mask;
            for (unsigned i = 0; i < 4; ++i)
                if (op.mask & (1u << i)) lanes[i] = {Kind::reg, op.index * 4 + i};
            footprint = std::max(footprint, op.index * 4 + 4);
            return true;
        }
        if (op.index) {
            if (program.stage != Stage::vertex || opcode != Opcode::output || op.type != 2 ||
                program.varyingMask || (op.mask & (op.mask + 1)) || !body.empty()) return false;
            program.varyingMask = op.mask;
            return true;
        }
        if (op.type != 2 || program.outputMask) return false;
        if (program.stage == Stage::vertex) {
            if (opcode != Opcode::systemOutput || body.size() != 1 || body.front() != 1 || op.mask != 15) return false;
        } else if (opcode != Opcode::output || !body.empty()) return false;
        program.outputMask = op.mask;
        return true;
    }

    bool binary(unsigned op, Value a, Value b, Value& result) {
        if (!materialize(a) || !materialize(b)) return false;
        unsigned reg = allocate(1);
        if (reg == scalarLimit) return false;
        uint64_t sy = consumeSy({a.bits, b.bits});
        uint64_t instruction = (2ull << 61) | (1ull << 52) | (uint64_t(op) << 53) |
                               (uint64_t(b.bits) << 16) | a.bits;
        emit(instruction, reg, std::max(ready[a.bits], ready[b.bits]), sy);
        result = {Kind::reg, reg};
        return true;
    }

    bool ternaryMad(Value a, Value b, Value c, Value& result) {
        if (!materialize(a) || !materialize(b) || !materialize(c)) return false;
        unsigned reg = allocate(1);
        if (reg == scalarLimit) return false;
        uint64_t sy = consumeSy({a.bits, b.bits, c.bits});
        uint64_t instruction = (3ull << 61) | (7ull << 55) | (uint64_t(b.bits) << 47) |
                               (uint64_t(c.bits) << 16) | a.bits;
        emit(instruction, reg, std::max(ready[a.bits], std::max(ready[b.bits], ready[c.bits])), sy);
        result = {Kind::reg, reg};
        return true;
    }

    bool arithmetic(Opcode opcode, std::span<const uint32_t> body) {
        Operand dst{};
        Vector a{}, b{}, c{};
        if (!operand(body, true, dst) || dst.type == 1 || !read(body, a)) return false;
        Vector* target = location(dst);
        if (!target || (dst.type == 2 && (dst.mask & ~(dst.index ? program.varyingMask : program.outputMask)))) return false;
        if (opcode != Opcode::mov && !read(body, b)) return false;
        if (opcode == Opcode::mad && !read(body, c)) return false;
        if (!body.empty()) return false;
        collect();
        if (opcode >= Opcode::dp2 && opcode <= Opcode::dp4) {
            unsigned width = unsigned(opcode) - unsigned(Opcode::dp2) + 2;
            for (unsigned i = 0; i < width; ++i)
                if (!materialize(a[i]) || !materialize(b[i])) return false;
            Value sum{};
            if (width == 4) {
                Value p0{}, p1{};
                if (!binary(3, a[0], b[0], p0) || !binary(3, a[1], b[1], p1)) return false;
                if (!ternaryMad(a[2], b[2], p0, p0) || !ternaryMad(a[3], b[3], p1, p1)) return false;
                if (!binary(0, p0, p1, sum)) return false;
            } else {
                if (!binary(3, a[0], b[0], sum)) return false;
                for (unsigned i = 1; i < width; ++i)
                    if (!ternaryMad(a[i], b[i], sum, sum)) return false;
            }
            for (unsigned i = 0; i < 4; ++i)
                if (dst.mask & (1u << i)) (*target)[i] = sum;
            return true;
        }
        if (opcode == Opcode::mov) {
            for (unsigned i = 0; i < 4; ++i) {
                if (!(dst.mask & (1u << i))) continue;
                if (a[i].kind == Kind::undefined) return false;
                (*target)[i] = a[i];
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
                if (!ternaryMad(a[i], b[i], c[i], (*target)[i])) return false;
            } else if (!binary(operation, a[i], b[i], (*target)[i])) return false;
        }
        return true;
    }

    bool sample(std::span<const uint32_t> body) {
        Operand dst{};
        Vector coord{};
        if (!textureDeclared || !samplerDeclared || !operand(body, true, dst) ||
            dst.type == 1 || !read(body, coord) || body.size() != 4 ||
            body[0] != 0x107e46 || body[1] || body[2] != 0x106000 || body[3]) return false;
        Vector* target = location(dst);
        if (!target || (dst.type == 2 && (dst.mask & ~program.outputMask)) ||
            coord[0].kind == Kind::undefined || coord[1].kind == Kind::undefined) return false;
        collect();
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
        emit(sam, result, earliest, sy);
        for (unsigned i = 0; i < 4; ++i) {
            ready[result + i] = cycles;
            needSy[result + i] = true;
            if (dst.mask & (1u << i)) (*target)[i] = {Kind::reg, result + i};
        }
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
            for (unsigned i = 0; i < 4; ++i)
                if (mask & (1u << i)) move(base + i, lanes[i]);
        }
        outputReg = base;
        return true;
    }

    bool finish() {
        if (!program.outputMask || (program.secondInputMask && !program.inputMask)) return false;
        used.fill(false);
        for (Value value : output) reserve(value);
        for (Value value : varying) reserve(value);
        if (!packOutput(output, program.outputMask, program.outputReg)) return false;
        if (program.varyingMask && !packOutput(varying, program.varyingMask, program.varyingReg)) return false;
        uint64_t endSy = anySy ? (1ull << 60) : 0;
        program.binary.push_back((6ull << 55) | endSy);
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
        while (!tokens.empty()) {
            unsigned word = tokens.front(), length = (word >> 24) & 127;
            if (!length || length > tokens.size()) return false;
            Opcode opcode = Opcode(word & 0x7ff);
            unsigned controls = word & 0xfff800;
            auto body = tokens.subspan(1, length - 1);
            tokens = tokens.subspan(length);
            if (word & 0x80000000u) {
                if (opcode != Opcode::sample || body.size() < 2 ||
                    body[0] != 0x800000c2 || body[1] != 0x155543) return false;
                body = body.subspan(2);
            }
            switch (opcode) {
            case Opcode::sample:
                executable = true;
                if (controls || !sample(body)) return false;
                break;
            case Opcode::ret:
                if (controls || !body.empty() || !tokens.empty() || !finish()) return false;
                result = std::move(program);
                return true;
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
                if (controls || !arithmetic(opcode, body)) return false;
                break;
            case Opcode::input:
            case Opcode::constantBuffer:
            case Opcode::resource:
            case Opcode::sampler:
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
