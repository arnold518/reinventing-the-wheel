// Assembler and disassembler for the GPU's machine code
// (docs/reference/gpu-instruction-set.md). One line is one instruction:
//
//   label:  [B01----:R-:W2:Y:S04] @!P0 FFMA.FTZ R1, -R2.reuse, c[0x0][0x160], R3 ;  // comment
//
// - The control prefix is optional (default: no waits or barriers, no yield,
//   stall 1). B: the barriers waited on (digit at its position, '-' if not);
//   R and W: read and write barrier (digit or '-'); Y: yield to another warp
//   (yield bit clear) or '-'; S: stall cycles, two digits.
// - Registers R0-R254, RZ; predicates P0-P6, PT, '!' negates; convergence
//   barriers B0-B15; constants c[bank][offset]; immediates in decimal or
//   0x hex, and float literals (1.5, -2e3) for FP32 operands.
// - '-R' negates and '|R|' takes the absolute value where the opcode allows;
//   '.reuse' sets the reuse flag of operand slot 0 (Ra), 1 (B) or 2 (Rc).
// - Branch targets are labels or absolute addresses; they are encoded
//   relative to the next instruction.
#pragma once

#include "gpu/GpuIsa.hpp"

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace circuit::gpu {

struct AssemblyError : std::runtime_error {
    AssemblyError(int line, const std::string &message);
    int line;
};

struct Program {
    std::vector<Instruction> instructions; // instruction i is at byte address 16 * i
    std::map<std::string, uint32_t> labels; // name -> byte address
    std::vector<Word128> words() const;
};

// Throws AssemblyError naming the line.
Program assemble(const std::string &text);

// One instruction as text. A branch target is printed as a label when
// `labels` names its address, else as an absolute address.
std::string disassemble(const Instruction &instruction, uint32_t address,
                        const std::map<uint32_t, std::string> &labels = {});
// A whole program, with its labels.
std::string disassemble(const Program &program);
// Operand slots (bit 0 Ra, 1 B, 2 Rc) that hold a register in this
// instruction's text, so may carry ".reuse".
uint8_t reuseSlotsWithRegisters(const Instruction &instruction);

// Decoded words (throws EncodingError for a word that is not an instruction).
Program decodeProgram(const std::vector<Word128> &words);

} // namespace circuit::gpu
