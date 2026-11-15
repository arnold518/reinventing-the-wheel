#include "rv32f/RV32FInstruction.hpp"
#include "fp/FloatReference.hpp"
#include <cctype>
#include <stdexcept>

namespace rv32f {
namespace {
using circuit::fp::FP32;
using circuit::fp::Rounding;

int32_t signExtend(uint32_t value, unsigned bits) {
    const uint32_t m = 1u << (bits - 1);
    return int32_t((value ^ m) - m);
}
} // namespace

const char* name(FOperation op) {
    static const char* names[] = {"FLW", "FSW", "FMADD.S", "FMSUB.S", "FNMSUB.S", "FNMADD.S", "FADD.S", "FSUB.S", "FMUL.S",
                                  "FDIV.S", "FSQRT.S", "FSGNJ.S", "FSGNJN.S", "FSGNJX.S", "FMIN.S", "FMAX.S", "FCVT.W.S",
                                  "FCVT.WU.S", "FMV.X.W", "FEQ.S", "FLT.S", "FLE.S", "FCLASS.S", "FCVT.S.W", "FCVT.S.WU",
                                  "FMV.W.X", "CSRRW", "CSRRS", "CSRRC", "CSRRWI", "CSRRSI", "CSRRCI"};
    return names[size_t(op)];
}

std::optional<Decoded> decode(uint32_t raw) {
    const uint32_t opcode = raw & 0x7f, funct3 = (raw >> 12) & 7, funct7 = raw >> 25, rs2 = (raw >> 20) & 31;
    Decoded d{FOperation::FLW};
    d.rd = uint8_t((raw >> 7) & 31); d.rs1 = uint8_t((raw >> 15) & 31); d.rs2 = uint8_t(rs2); d.rs3 = uint8_t(raw >> 27);
    d.rm = uint8_t(funct3);
    const auto with = [&](FOperation op) { d.op = op; return std::optional<Decoded>(d); };
    switch (opcode) {
    case 0x07:
        if (funct3 != 2) return std::nullopt;
        d.imm = signExtend(raw >> 20, 12);
        return with(FOperation::FLW);
    case 0x27:
        if (funct3 != 2) return std::nullopt;
        d.imm = signExtend(((raw >> 25) << 5) | ((raw >> 7) & 31), 12);
        return with(FOperation::FSW);
    case 0x43: case 0x47: case 0x4b: case 0x4f:
        if (((raw >> 25) & 3) != 0) return std::nullopt;   // fmt S only
        return with(opcode == 0x43 ? FOperation::FMADD : opcode == 0x47 ? FOperation::FMSUB
                    : opcode == 0x4b ? FOperation::FNMSUB : FOperation::FNMADD);
    case 0x53:
        switch (funct7) {
        case 0x00: return with(FOperation::FADD);
        case 0x04: return with(FOperation::FSUB);
        case 0x08: return with(FOperation::FMUL);
        case 0x0c: return with(FOperation::FDIV);
        case 0x2c: if (rs2) return std::nullopt; return with(FOperation::FSQRT);
        case 0x10: if (funct3 > 2) return std::nullopt;
            return with(funct3 == 0 ? FOperation::FSGNJ : funct3 == 1 ? FOperation::FSGNJN : FOperation::FSGNJX);
        case 0x14: if (funct3 > 1) return std::nullopt; return with(funct3 == 0 ? FOperation::FMIN : FOperation::FMAX);
        case 0x60: if (rs2 > 1) return std::nullopt; return with(rs2 == 0 ? FOperation::FCVT_W_S : FOperation::FCVT_WU_S);
        case 0x70: if (rs2 || funct3 > 1) return std::nullopt; return with(funct3 == 0 ? FOperation::FMV_X_W : FOperation::FCLASS);
        case 0x50: if (funct3 > 2) return std::nullopt;
            return with(funct3 == 2 ? FOperation::FEQ : funct3 == 1 ? FOperation::FLT : FOperation::FLE);
        case 0x68: if (rs2 > 1) return std::nullopt; return with(rs2 == 0 ? FOperation::FCVT_S_W : FOperation::FCVT_S_WU);
        case 0x78: if (rs2 || funct3) return std::nullopt; return with(FOperation::FMV_W_X);
        default: return std::nullopt;
        }
    case 0x73: {
        if (funct3 == 0 || funct3 == 4) return std::nullopt;   // ECALL/EBREAK and the reserved funct3
        d.csr = uint16_t(raw >> 20);
        static const FOperation csr_ops[] = {FOperation::CSRRW, FOperation::CSRRW, FOperation::CSRRS, FOperation::CSRRC,
                                              FOperation::CSRRW, FOperation::CSRRWI, FOperation::CSRRSI, FOperation::CSRRCI};
        return with(csr_ops[funct3]);
    }
    default: return std::nullopt;
    }
}

std::string disassemble(uint32_t raw, uint32_t pc) {
    const auto d = decode(raw);
    if (!d) return rv32im::disassemble(raw, pc);
    std::string n = name(d->op);
    for (auto& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
    const auto f = [](unsigned r) { return "f" + std::to_string(r); };
    const auto x = [](unsigned r) { return "x" + std::to_string(r); };
    switch (d->op) {
    case FOperation::FLW: return n + " " + f(d->rd) + ", " + std::to_string(d->imm) + "(" + x(d->rs1) + ")";
    case FOperation::FSW: return n + " " + f(d->rs2) + ", " + std::to_string(d->imm) + "(" + x(d->rs1) + ")";
    case FOperation::FMADD: case FOperation::FMSUB: case FOperation::FNMSUB: case FOperation::FNMADD:
        return n + " " + f(d->rd) + ", " + f(d->rs1) + ", " + f(d->rs2) + ", " + f(d->rs3);
    case FOperation::FSQRT: return n + " " + f(d->rd) + ", " + f(d->rs1);
    case FOperation::FCVT_W_S: case FOperation::FCVT_WU_S: case FOperation::FMV_X_W: case FOperation::FCLASS:
        return n + " " + x(d->rd) + ", " + f(d->rs1);
    case FOperation::FEQ: case FOperation::FLT: case FOperation::FLE:
        return n + " " + x(d->rd) + ", " + f(d->rs1) + ", " + f(d->rs2);
    case FOperation::FCVT_S_W: case FOperation::FCVT_S_WU: case FOperation::FMV_W_X:
        return n + " " + f(d->rd) + ", " + x(d->rs1);
    case FOperation::CSRRW: case FOperation::CSRRS: case FOperation::CSRRC:
        return n + " " + x(d->rd) + ", " + std::to_string(d->csr) + ", " + x(d->rs1);
    case FOperation::CSRRWI: case FOperation::CSRRSI: case FOperation::CSRRCI:
        return n + " " + x(d->rd) + ", " + std::to_string(d->csr) + ", " + std::to_string(d->rs1);
    default: return n + " " + f(d->rd) + ", " + f(d->rs1) + ", " + f(d->rs2);
    }
}

InstructionTrace step(rv32i::RV32IState& s, FloatState& fs, rv32i::RV32IFunctionalMemory& im, rv32i::RV32IFunctionalMemory& dm) {
    if (s.halted || s.trapped || (s.pc & 3u) || !im.canAccess(s.pc, 4)) {
        const auto t = rv32im::step(s, im, dm);
        return {t.base, t.m, {}};
    }
    const uint32_t raw = im.readU32(s.pc);
    const auto d = decode(raw);
    if (!d) {
        const auto t = rv32im::step(s, im, dm);
        return {t.base, t.m, {}};
    }
    InstructionTrace t;
    t.f = d->op;
    auto& x = t.base;
    x.instruction_index = s.instruction_count;
    x.pc_before = s.pc; x.raw_instruction = raw;
    x.decoded = rv32i::RV32IDecoder::decode(raw);
    x.rs1 = d->rs1; x.rs2 = d->rs2; x.rd = d->rd;
    x.rs1_value = s.readRegister(d->rs1); x.rs2_value = s.readRegister(d->rs2);
    const auto trap = [&](rv32i::RV32IExecutionTrapCause cause) {
        s.trapped = true; s.trap_cause = cause;
        x.trapped = true; x.trap_cause = cause; x.pc_after = s.pc;
        return t;
    };
    // The rounding mode: the instruction's, or frm for 7 (dynamic).
    const auto rounding = [&](bool& ok) {
        const uint32_t rm = d->rm == 7 ? fs.frm() : d->rm;
        ok = rm <= 4;
        return Rounding(ok ? rm : 0);
    };
    const auto writeFloat = [&](uint32_t value) { fs.f[d->rd] = value; t.float_write = true; t.float_rd = d->rd; t.float_value = value; };
    const auto writeInt = [&](uint32_t value) { s.writeRegister(d->rd, value); x.writeback = {true, d->rd, value, d->rd == 0}; x.alu_result = value; };
    const auto raise = [&](uint8_t flags) { t.flags = flags; fs.fcsr |= flags; };
    const uint32_t a = fs.f[d->rs1], b = fs.f[d->rs2], c = fs.f[d->rs3];
    bool ok = true;
    using circuit::fp::Result;
    switch (d->op) {
    case FOperation::FLW: case FOperation::FSW: {
        const bool load = d->op == FOperation::FLW;
        const uint32_t address = x.rs1_value + uint32_t(d->imm);
        x.memory.kind = load ? rv32i::RV32IMemoryAccessKind::Read : rv32i::RV32IMemoryAccessKind::Write;
        x.memory.size = rv32i::RV32IMemorySize::Word;
        x.memory.address = address;
        if (address & 3)
            return trap(load ? rv32i::RV32IExecutionTrapCause::LoadAddressMisaligned : rv32i::RV32IExecutionTrapCause::StoreAddressMisaligned);
        if (!dm.canAccess(address, 4)) {
            x.memory.fault = true;
            return trap(load ? rv32i::RV32IExecutionTrapCause::LoadAccessFault : rv32i::RV32IExecutionTrapCause::StoreAccessFault);
        }
        if (load) { x.memory.read_data = dm.readU32(address); writeFloat(x.memory.read_data); }
        else { x.memory.write_data = b; dm.writeU32(address, b); }
        break;
    }
    case FOperation::FMADD: case FOperation::FMSUB: case FOperation::FNMSUB: case FOperation::FNMADD: {
        const auto mode = rounding(ok);
        if (!ok) return trap(rv32i::RV32IExecutionTrapCause::IllegalInstruction);
        const bool negate_product = d->op == FOperation::FNMSUB || d->op == FOperation::FNMADD;
        const bool negate_addend = d->op == FOperation::FMSUB || d->op == FOperation::FNMADD;
        const Result r = circuit::fp::fusedMultiplyAdd(FP32, a, b, c, mode, negate_product, negate_addend);
        writeFloat(uint32_t(r.bits)); raise(r.flags);
        break;
    }
    case FOperation::FADD: case FOperation::FSUB: case FOperation::FMUL: case FOperation::FDIV: case FOperation::FSQRT: {
        const auto mode = rounding(ok);
        if (!ok) return trap(rv32i::RV32IExecutionTrapCause::IllegalInstruction);
        const Result r = d->op == FOperation::FADD ? circuit::fp::add(FP32, a, b, mode)
                       : d->op == FOperation::FSUB ? circuit::fp::subtract(FP32, a, b, mode)
                       : d->op == FOperation::FMUL ? circuit::fp::multiply(FP32, a, b, mode)
                       : d->op == FOperation::FDIV ? circuit::fp::divide(FP32, a, b, mode)
                                                   : circuit::fp::squareRoot(FP32, a, mode);
        writeFloat(uint32_t(r.bits)); raise(r.flags);
        break;
    }
    case FOperation::FSGNJ: writeFloat((a & 0x7fffffffu) | (b & 0x80000000u)); break;
    case FOperation::FSGNJN: writeFloat((a & 0x7fffffffu) | (~b & 0x80000000u)); break;
    case FOperation::FSGNJX: writeFloat(a ^ (b & 0x80000000u)); break;
    case FOperation::FMIN: case FOperation::FMAX: {
        const Result r = d->op == FOperation::FMIN ? circuit::fp::minimum(FP32, a, b) : circuit::fp::maximum(FP32, a, b);
        writeFloat(uint32_t(r.bits)); raise(r.flags);
        break;
    }
    case FOperation::FCVT_W_S: case FOperation::FCVT_WU_S: {
        const auto mode = rounding(ok);
        if (!ok) return trap(rv32i::RV32IExecutionTrapCause::IllegalInstruction);
        const Result r = d->op == FOperation::FCVT_W_S ? circuit::fp::toInt32(FP32, a, mode) : circuit::fp::toUint32(FP32, a, mode);
        writeInt(uint32_t(r.bits)); raise(r.flags);
        break;
    }
    case FOperation::FMV_X_W: writeInt(a); break;
    case FOperation::FCLASS: writeInt(circuit::fp::classify(FP32, a)); break;
    case FOperation::FEQ: case FOperation::FLT: case FOperation::FLE: {
        const Result r = d->op == FOperation::FEQ ? circuit::fp::equal(FP32, a, b)
                       : d->op == FOperation::FLT ? circuit::fp::less(FP32, a, b) : circuit::fp::lessOrEqual(FP32, a, b);
        writeInt(uint32_t(r.bits)); raise(r.flags);
        break;
    }
    case FOperation::FCVT_S_W: case FOperation::FCVT_S_WU: {
        const auto mode = rounding(ok);
        if (!ok) return trap(rv32i::RV32IExecutionTrapCause::IllegalInstruction);
        const Result r = d->op == FOperation::FCVT_S_W ? circuit::fp::fromInt32(FP32, int32_t(x.rs1_value), mode)
                                                       : circuit::fp::fromUint32(FP32, x.rs1_value, mode);
        writeFloat(uint32_t(r.bits)); raise(r.flags);
        break;
    }
    case FOperation::FMV_W_X: writeFloat(x.rs1_value); break;
    case FOperation::CSRRW: case FOperation::CSRRS: case FOperation::CSRRC:
    case FOperation::CSRRWI: case FOperation::CSRRSI: case FOperation::CSRRCI: {
        if (d->csr < 1 || d->csr > 3) return trap(rv32i::RV32IExecutionTrapCause::IllegalInstruction);
        const uint32_t shift = d->csr == 2 ? 5 : 0, mask = d->csr == 1 ? 31 : d->csr == 2 ? 7 : 0xff;
        const uint32_t old = (fs.fcsr >> shift) & mask;
        const bool immediate = d->op == FOperation::CSRRWI || d->op == FOperation::CSRRSI || d->op == FOperation::CSRRCI;
        const uint32_t operand = immediate ? d->rs1 : x.rs1_value;
        uint32_t next = old;
        if (d->op == FOperation::CSRRW || d->op == FOperation::CSRRWI) next = operand & mask;
        else if (d->op == FOperation::CSRRS || d->op == FOperation::CSRRSI) next = old | (operand & mask);
        else next = old & ~operand & mask;
        fs.fcsr = (fs.fcsr & ~(mask << shift)) | (next << shift);
        writeInt(old);
        break;
    }
    }
    s.pc += 4; ++s.instruction_count; s.forceX0();
    x.pc_after = s.pc;
    return t;
}

} // namespace rv32f
