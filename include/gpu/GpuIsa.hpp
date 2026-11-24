// The GPU's machine instructions: opcodes, fields and the 128-bit encoding.
// Contract: docs/reference/gpu-instruction-set.md (Volta's rules; Volta's
// field positions where known, ours elsewhere). This is the reference
// model's view; the hardware decodes the same words.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace circuit::gpu {

inline constexpr uint8_t RZ = 255;     // reads 0, ignores writes
inline constexpr uint8_t PT = 7;       // always-true predicate; "none" in predicate fields
inline constexpr uint8_t NO_BARRIER = 7;
inline constexpr unsigned NUM_DEPENDENCY_BARRIERS = 6;
inline constexpr unsigned NUM_CONVERGENCE_BARRIERS = 16;
inline constexpr unsigned INSTRUCTION_BYTES = 16;
inline constexpr unsigned MODIFIER_BITS = 19;

// Opcode numbers (12 bits): Volta's (Jia et al. 2018, appendix) where
// listed, ours (0xFxx) otherwise.
enum class Op : uint16_t {
    // FP32
    FADD = 0x221, FMUL = 0x220, FFMA = 0x223, FMNMX = 0x209, FSETP = 0x20b, FSEL = 0x208,
    MUFU = 0x308, FDIV = 0xF01, FSQRT = 0xF02,
    // FP16 / tensor: one step of a warp's 16 x 16 x 16 multiply (32-thread warps; the stage 11 record)
    HMMA = 0x236,
    // integer
    IADD3 = 0x210, IMAD = 0x224, LEA = 0x211, LOP3 = 0x212, SHF = 0x219, ISETP = 0x20c,
    IMNMX = 0xF03, POPC = 0x309, FLO = 0x300,
    // conversion
    I2F = 0xF04, F2I = 0xF05,
    // movement
    MOV = 0x202, SEL = 0x207, SHFL = 0x989,
    // predicate
    PLOP3 = 0xF06,
    // load/store
    LDG = 0x381, STG = 0x386, LDS = 0x984, STS = 0x388, LDL = 0x983, STL = 0x387, LDC = 0xb82,
    LD = 0x980, ST = 0x385, ATOMG = 0x3a8, ATOMS = 0x38c, RED = 0x98e, MEMBAR = 0x992,
    // control
    BRA = 0x947, EXIT = 0x94d,
    SSY = 0xF10, SYNC = 0xF11, PBK = 0xF12, BRK = 0xF13,         // Pascal-style binary
    BSSY = 0x945, BSYNC = 0x941, BREAK = 0x942, WARPSYNC = 0x348, // Volta-style binary
    // other
    S2R = 0x919, BAR = 0x31d, VOTE = 0x806, NOP = 0x918,
};

// How the assembly operands of an opcode map to fields.
enum class Format : uint8_t {
    RdRaBRc,   // Rd, Ra, B, Rc                      FFMA, IMAD, IADD3, LOP3 (+lut), SHF
    RdRaB,     // Rd, Ra, B                          FADD, FMUL, FDIV, LEA (+shift)
    RdRaBPs,   // Rd, Ra, B, Ps                      SEL, FSEL, FMNMX, IMNMX
    RdB,       // Rd, B                              MOV, MUFU, FSQRT, POPC, FLO, I2F, F2I
    SetP,      // Pd, Pd2, Ra, B, Ps                 ISETP, FSETP
    PLop3,     // Pd, Pd2, Ps, Pq, Pr, lut           PLOP3
    Load,      // Rd, [Ra+off]                       LDG, LDS, LDL, LD
    LoadConst, // Rd, c[bank][Ra+off]                LDC
    Store,     // [Ra+off], Rc                       STG, STS, STL, ST
    Atom,      // Rd, [Ra+off], Rc                   ATOMG, ATOMS
    Red,       // [Ra+off], Rc                       RED
    Shfl,      // Pd, Rd, Ra, B, clamp               SHFL
    Vote,      // Rd, Pd, Ps                         VOTE
    S2R,       // Rd, SR_name                        S2R
    Target,    // label                              BRA, SSY, PBK
    Bssy,      // Bn, label                          BSSY
    Barrier,   // Bn                                 BSYNC, BREAK
    BOnly,     // B                                  WARPSYNC, BAR
    None,      //                                    EXIT, SYNC, BRK, NOP, MEMBAR
};

enum class BForm : uint8_t { Register = 0, Immediate = 1, Constant = 2, None = 3 };
inline constexpr uint8_t B_REG = 1, B_IMM = 2, B_CONST = 4, B_NONE = 8;
enum class Binary : uint8_t { Both, Pascal, Volta };

// A dot-suffix group: names[i] is value i at bits [offset, offset + width)
// of the modifier field. An empty name cannot be written; it is allowed only
// as the default (a flag that is absent).
struct ModifierGroup {
    uint8_t offset;
    uint8_t width;
    std::vector<std::string> names;
    int defaultValue;   // -1: required
    bool printDefault;  // print the default's name when disassembling
};

struct OpInfo {
    Op op;
    const char *name;
    Format format;
    Binary binary;
    uint8_t fixedLatency;          // cycles; 0 = variable latency (uses a dependency barrier)
    uint8_t allowedBForms;         // B_REG | B_IMM | B_CONST | B_NONE
    std::vector<ModifierGroup> groups;
    std::array<int8_t, 3> negBits; // modifier bit negating Ra, B, Rc (-1: not allowed)
    std::array<int8_t, 2> absBits; // modifier bit taking |Ra|, |B| (-1: not allowed)
    int8_t trailOffset = -1;       // a trailing immediate (lut, shift, clamp) in the modifiers
    uint8_t trailWidth = 0;
    bool floatImmediate = false;   // an immediate B written as a float literal is FP32
};

const std::vector<OpInfo> &opTable();
const OpInfo *findOp(Op op);
const OpInfo *findOp(const std::string &name);

// Control bits, as Volta's (Jia et al. 2018 §2.1).
struct Control {
    uint8_t stall = 1;                 // 0-15 cycles before this warp's next instruction
    bool yieldBit = true;              // set: prefer to stay on this warp; clear: prefer another (written 'Y')
    uint8_t writeBarrier = NO_BARRIER; // released when the result is written
    uint8_t readBarrier = NO_BARRIER;  // released when the sources have been read
    uint8_t waitMask = 0;              // barriers waited on before issue
    uint8_t reuse = 0;                 // operand slots 0-3 kept in the reuse cache
    bool operator==(const Control &) const = default;
};

// One instruction. Fields the opcode's format does not use keep their
// defaults here and are zero in the encoding.
struct Instruction {
    Op op = Op::NOP;
    uint8_t rd = RZ, ra = RZ, rc = RZ;
    BForm bForm = BForm::None;
    uint32_t b = 0;            // Register: index; Immediate: value; Constant: bank << 16 | offset
    uint8_t guard = PT;        // predicate index (PT: always)
    bool guardNegated = false;
    uint8_t pd = PT, pd2 = PT; // destination predicates
    uint8_t ps = PT;           // source predicate
    bool psNegated = false;
    uint32_t modifiers = 0;    // MODIFIER_BITS bits, per opcode
    Control control;
    bool operator==(const Instruction &) const = default;
};

struct Word128 {
    uint64_t lo = 0, hi = 0;
    bool operator==(const Word128 &) const = default;
};

struct EncodingError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Throws EncodingError for a field out of range, a form the opcode does not
// take, or a field its format does not use that is not at its default.
Word128 encode(const Instruction &instruction);
// Throws EncodingError for an unknown opcode or any bit encode() would not produce.
Instruction decode(const Word128 &word);

uint32_t modifierBits(uint32_t modifiers, unsigned offset, unsigned width);

// Special registers read by S2R (our numbering).
enum class SpecialRegister : uint8_t {
    LaneId = 0, TidX = 1, TidY = 2, TidZ = 3, CtaIdX = 4, CtaIdY = 5, CtaIdZ = 6, ClockLo = 7,
};
inline constexpr unsigned NUM_SPECIAL_REGISTERS = 8;
const char *specialRegisterName(uint32_t index); // nullptr if unknown
std::optional<uint32_t> specialRegisterIndex(const std::string &name);

} // namespace circuit::gpu
