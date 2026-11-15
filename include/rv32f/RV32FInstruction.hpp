#pragma once
// RV32F (single-precision float) and the Zicsr instructions that reach the
// float CSRs, as an independent instruction-level reference for the RV32IMF
// core (Part II, stage 5e). Float arithmetic comes from the bit-exact
// reference (include/fp/FloatReference.hpp); everything else is delegated to
// the RV32IM reference. Never called by a circuit implementation.
//
// CSRs: fflags (0x001, the five sticky flags), frm (0x002, the dynamic
// rounding mode) and fcsr (0x003, frm << 5 | fflags). Any other CSR number
// is an illegal instruction, as are the reserved rounding modes 5 and 6 in
// an instruction, and the dynamic mode (7) while frm holds 5, 6 or 7.
#include "rv32im/RV32IMInstruction.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace rv32f {

enum class FOperation : uint8_t {
    FLW, FSW,
    FMADD, FMSUB, FNMSUB, FNMADD,
    FADD, FSUB, FMUL, FDIV, FSQRT,
    FSGNJ, FSGNJN, FSGNJX, FMIN, FMAX,
    FCVT_W_S, FCVT_WU_S, FMV_X_W, FEQ, FLT, FLE, FCLASS,
    FCVT_S_W, FCVT_S_WU, FMV_W_X,
    CSRRW, CSRRS, CSRRC, CSRRWI, CSRRSI, CSRRCI,
};
const char* name(FOperation);

struct FloatState {
    std::array<uint32_t, 32> f{};
    uint32_t fcsr = 0;   // bits 7:5 frm, 4:0 fflags
    uint32_t frm() const { return (fcsr >> 5) & 7; }
    uint32_t fflags() const { return fcsr & 31; }
};

struct Decoded {
    FOperation op;
    uint8_t rd = 0, rs1 = 0, rs2 = 0, rs3 = 0;
    uint8_t rm = 0;          // the instruction's rounding-mode field
    int32_t imm = 0;         // FLW/FSW offset
    uint16_t csr = 0;        // CSR instructions
};
// The F or CSR instruction this word encodes, if any (legal encodings only).
std::optional<Decoded> decode(uint32_t raw);
std::string disassemble(uint32_t raw, uint32_t pc = 0);

struct InstructionTrace {
    rv32i::RV32IInstructionTrace base;
    std::optional<rv32im::MOperation> m;
    std::optional<FOperation> f;
    // Float register written (if any) and the flags the instruction raised.
    bool float_write = false;
    uint8_t float_rd = 0;
    uint32_t float_value = 0;
    uint8_t flags = 0;
};

// One instruction: F and CSR here, everything else by rv32im::step.
InstructionTrace step(rv32i::RV32IState&, FloatState&, rv32i::RV32IFunctionalMemory& instructions,
                      rv32i::RV32IFunctionalMemory& data);

} // namespace rv32f
