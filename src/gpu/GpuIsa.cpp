#include "gpu/GpuIsa.hpp"

#include <map>
#include <sstream>

namespace circuit::gpu {
namespace {

using G = ModifierGroup;

constexpr std::array<int8_t, 3> NO_NEG{-1, -1, -1};
constexpr std::array<int8_t, 2> NO_ABS{-1, -1};
constexpr uint8_t RIC = B_REG | B_IMM | B_CONST;

G rounding(uint8_t offset) { return {offset, 2, {"RN", "RM", "RP", "RZ"}, 0, false}; }
G flag(uint8_t offset, const char *name) { return {offset, 1, {"", name}, 0, false}; }
G size(uint8_t offset) { return {offset, 3, {"U8", "S8", "U16", "S16", "32", "64", "128"}, 4, false}; }
G atomOp(uint8_t offset) {
    return {offset, 4, {"ADD", "MIN", "MAX", "INC", "DEC", "AND", "OR", "XOR", "EXCH", "CAS"}, -1, true};
}
G atomType(uint8_t offset) { return {offset, 3, {"U32", "S32", "U64", "F32"}, 0, true}; }
G intType(uint8_t offset, int deflt) { return {offset, 3, {"S8", "U8", "S16", "U16", "S32", "U32"}, deflt, false}; }

std::vector<OpInfo> buildTable() {
    std::vector<OpInfo> t;
    auto add = [&](OpInfo info) { t.push_back(std::move(info)); };
    using F = Format;
    using Bn = Binary;
    // Fixed latencies are the instructions Jia et al. 2018 Table 4.1 measured
    // at 4, 5 and 6 cycles, and LEA, IMNMX, FSEL and PLOP3 at 4 from their
    // general statement ("most integer and single-precision instructions have
    // a latency of 4 cycles", §4.1; owner, 2026-11-21); every other
    // instruction uses a dependency barrier.
    add({Op::FADD, "FADD", F::RdRaB, Bn::Both, 4, RIC, {rounding(0), flag(2, "FTZ"), flag(3, "SAT")}, {4, 5, -1}, {7, 8}, -1, 0, true});
    add({Op::FMUL, "FMUL", F::RdRaB, Bn::Both, 4, RIC, {rounding(0), flag(2, "FTZ"), flag(3, "SAT")}, {4, 5, -1}, NO_ABS, -1, 0, true});
    add({Op::FFMA, "FFMA", F::RdRaBRc, Bn::Both, 4, RIC, {rounding(0), flag(2, "FTZ"), flag(3, "SAT")}, {4, 5, 6}, NO_ABS, -1, 0, true});
    add({Op::FMNMX, "FMNMX", F::RdRaBPs, Bn::Both, 5, RIC, {flag(2, "FTZ")}, {4, 5, -1}, {7, 8}, -1, 0, true});
    add({Op::FSETP, "FSETP", F::SetP, Bn::Both, 4, RIC,
         {{0, 4, {"F", "LT", "EQ", "LE", "GT", "NE", "GE", "NUM", "NAN", "LTU", "EQU", "LEU", "GTU", "NEU", "GEU", "T"}, -1, true},
          {4, 2, {"AND", "OR", "XOR"}, -1, true},
          flag(6, "FTZ")},
         {7, 8, -1}, {9, 10}, -1, 0, true});
    add({Op::FSEL, "FSEL", F::RdRaBPs, Bn::Both, 4, RIC, {}, NO_NEG, NO_ABS, -1, 0, true});
    add({Op::MUFU, "MUFU", F::RdB, Bn::Both, 0, RIC, {{0, 4, {"COS", "SIN", "EX2", "LG2", "RCP", "RSQ", "", "", "SQRT"}, -1, true}}, {-1, 5, -1}, {-1, 6}, -1, 0, true});
    add({Op::FDIV, "FDIV", F::RdRaB, Bn::Both, 0, RIC, {rounding(0)}, {4, 5, -1}, NO_ABS, -1, 0, true});
    add({Op::FSQRT, "FSQRT", F::RdB, Bn::Both, 0, RIC, {rounding(0)}, NO_NEG, NO_ABS, -1, 0, true});
    // HMMA.Tq Rd, Ra, Rb, Rc: C/D register q of a 16 x 16 x 16 multiply plus
    // one k chunk of A and B (the stage 11 record's fragment layout).
    add({Op::HMMA, "HMMA", F::RdRaBRc, Bn::Both, 0, B_REG, {{0, 3, {"T0", "T1", "T2", "T3", "T4", "T5", "T6", "T7"}, -1, true}}, NO_NEG, NO_ABS});

    add({Op::IADD3, "IADD3", F::RdRaBRc, Bn::Both, 4, RIC, {}, {0, 1, 2}, NO_ABS});
    add({Op::IMAD, "IMAD", F::RdRaBRc, Bn::Both, 5, RIC, {flag(0, "HI"), flag(1, "U32")}, NO_NEG, NO_ABS});
    add({Op::LEA, "LEA", F::RdRaB, Bn::Both, 4, RIC, {}, NO_NEG, NO_ABS, 0, 5});
    add({Op::LOP3, "LOP3", F::RdRaBRc, Bn::Both, 4, RIC, {{8, 1, {"LUT"}, 0, true}}, NO_NEG, NO_ABS, 0, 8});
    add({Op::SHF, "SHF", F::RdRaBRc, Bn::Both, 4, RIC,
         {{0, 1, {"L", "R"}, -1, true}, {1, 2, {"U32", "S32", "U64", "S64"}, 0, true}, flag(3, "HI")}, NO_NEG, NO_ABS});
    add({Op::ISETP, "ISETP", F::SetP, Bn::Both, 4, RIC,
         {{0, 3, {"F", "LT", "EQ", "LE", "GT", "NE", "GE", "T"}, -1, true}, flag(3, "U32"), {4, 2, {"AND", "OR", "XOR"}, -1, true}},
         NO_NEG, NO_ABS});
    add({Op::IMNMX, "IMNMX", F::RdRaBPs, Bn::Both, 4, RIC, {flag(0, "U32")}, NO_NEG, NO_ABS});
    add({Op::POPC, "POPC", F::RdB, Bn::Both, 0, RIC, {}, NO_NEG, NO_ABS});
    add({Op::FLO, "FLO", F::RdB, Bn::Both, 0, RIC, {{0, 1, {"U32", "S32"}, 0, true}, flag(1, "SH")}, NO_NEG, NO_ABS});

    add({Op::I2F, "I2F", F::RdB, Bn::Both, 0, RIC, {intType(0, 4), rounding(3)}, NO_NEG, NO_ABS});
    add({Op::F2I, "F2I", F::RdB, Bn::Both, 0, RIC,
         {intType(0, 4), {3, 2, {"RN", "RM", "RP", "TRUNC"}, 0, false}, flag(5, "FTZ")}, NO_NEG, NO_ABS, -1, 0, true});

    add({Op::MOV, "MOV", F::RdB, Bn::Both, 4, RIC, {}, NO_NEG, NO_ABS});
    add({Op::SEL, "SEL", F::RdRaBPs, Bn::Both, 4, RIC, {}, NO_NEG, NO_ABS});
    add({Op::SHFL, "SHFL", F::Shfl, Bn::Both, 0, B_REG | B_IMM, {{0, 2, {"IDX", "UP", "DOWN", "BFLY"}, -1, true}}, NO_NEG, NO_ABS, 2, 13});
    add({Op::PLOP3, "PLOP3", F::PLop3, Bn::Both, 4, B_NONE, {{16, 1, {"LUT"}, 0, true}}, NO_NEG, NO_ABS, 8, 8});

    for (auto [op, name] : {std::pair{Op::LDG, "LDG"}, {Op::LDS, "LDS"}, {Op::LDL, "LDL"}, {Op::LD, "LD"}})
        add({op, name, F::Load, Bn::Both, 0, B_IMM, {size(0)}, NO_NEG, NO_ABS});
    add({Op::LDC, "LDC", F::LoadConst, Bn::Both, 0, B_CONST, {size(0)}, NO_NEG, NO_ABS});
    for (auto [op, name] : {std::pair{Op::STG, "STG"}, {Op::STS, "STS"}, {Op::STL, "STL"}, {Op::ST, "ST"}})
        add({op, name, F::Store, Bn::Both, 0, B_IMM, {size(0)}, NO_NEG, NO_ABS});
    add({Op::ATOMG, "ATOMG", F::Atom, Bn::Both, 0, B_IMM, {atomOp(0), atomType(4)}, NO_NEG, NO_ABS});
    add({Op::ATOMS, "ATOMS", F::Atom, Bn::Both, 0, B_IMM, {atomOp(0), atomType(4)}, NO_NEG, NO_ABS});
    add({Op::RED, "RED", F::Red, Bn::Both, 0, B_IMM, {atomOp(0), atomType(4)}, NO_NEG, NO_ABS});
    add({Op::MEMBAR, "MEMBAR", F::None, Bn::Both, 0, B_NONE, {{0, 2, {"CTA", "GPU", "SYS"}, -1, true}}, NO_NEG, NO_ABS});

    add({Op::BRA, "BRA", F::Target, Bn::Both, 0, B_IMM, {}, NO_NEG, NO_ABS});
    add({Op::EXIT, "EXIT", F::None, Bn::Both, 0, B_NONE, {}, NO_NEG, NO_ABS});
    add({Op::SSY, "SSY", F::Target, Bn::Pascal, 0, B_IMM, {}, NO_NEG, NO_ABS});
    add({Op::SYNC, "SYNC", F::None, Bn::Pascal, 0, B_NONE, {}, NO_NEG, NO_ABS});
    add({Op::PBK, "PBK", F::Target, Bn::Pascal, 0, B_IMM, {}, NO_NEG, NO_ABS});
    add({Op::BRK, "BRK", F::None, Bn::Pascal, 0, B_NONE, {}, NO_NEG, NO_ABS});
    add({Op::BSSY, "BSSY", F::Bssy, Bn::Volta, 0, B_IMM, {}, NO_NEG, NO_ABS});
    add({Op::BSYNC, "BSYNC", F::Barrier, Bn::Volta, 0, B_NONE, {}, NO_NEG, NO_ABS});
    add({Op::BREAK, "BREAK", F::Barrier, Bn::Volta, 0, B_NONE, {}, NO_NEG, NO_ABS});
    add({Op::WARPSYNC, "WARPSYNC", F::BOnly, Bn::Volta, 0, B_REG | B_IMM, {}, NO_NEG, NO_ABS});

    add({Op::S2R, "S2R", F::S2R, Bn::Both, 0, B_NONE, {}, NO_NEG, NO_ABS});
    add({Op::BAR, "BAR", F::BOnly, Bn::Both, 0, B_IMM, {{0, 2, {"SYNC", "ARV", "RED"}, -1, true}}, NO_NEG, NO_ABS});
    add({Op::VOTE, "VOTE", F::Vote, Bn::Both, 0, B_NONE, {{0, 2, {"ALL", "ANY", "EQ"}, -1, true}}, NO_NEG, NO_ABS});
    add({Op::NOP, "NOP", F::None, Bn::Both, 0, B_NONE, {}, NO_NEG, NO_ABS});
    return t;
}

enum Field : uint8_t { RD = 1, RA = 2, RC = 4, BF = 8, PD = 16, PD2 = 32, PS = 64 };

uint8_t usedFields(Format f) {
    switch (f) {
    case Format::RdRaBRc: return RD | RA | BF | RC;
    case Format::RdRaB: return RD | RA | BF;
    case Format::RdRaBPs: return RD | RA | BF | PS;
    case Format::RdB: return RD | BF;
    case Format::SetP: return PD | PD2 | RA | BF | PS;
    case Format::PLop3: return PD | PD2 | PS;
    case Format::Load: return RD | RA | BF;
    case Format::LoadConst: return RD | RA | BF;
    case Format::Store: return RA | BF | RC;
    case Format::Atom: return RD | RA | BF | RC;
    case Format::Red: return RA | BF | RC;
    case Format::Shfl: return PD | RD | RA | BF;
    case Format::Vote: return RD | PD | PS;
    case Format::S2R: return RD;
    case Format::Target: return BF;
    case Format::Bssy: return BF;
    case Format::Barrier: return 0;
    case Format::BOnly: return BF;
    case Format::None: return 0;
    }
    return 0;
}

// Modifier bits a format uses itself (not through groups or operand prefixes).
uint32_t formatModifierMask(Format f) {
    switch (f) {
    case Format::S2R: return 0xFF;      // special register index
    case Format::Bssy:
    case Format::Barrier: return 0xF;   // convergence barrier index
    case Format::PLop3: return 0xFF;    // Pq, Pr (index and negate each)
    default: return 0;
    }
}

uint32_t mask(unsigned width) { return width >= 32 ? 0xFFFFFFFFu : (1u << width) - 1; }

uint32_t usedModifierMask(const OpInfo &info) {
    uint32_t m = formatModifierMask(info.format);
    for (const auto &g : info.groups) m |= mask(g.width) << g.offset;
    for (int8_t bit : info.negBits) if (bit >= 0) m |= 1u << bit;
    for (int8_t bit : info.absBits) if (bit >= 0) m |= 1u << bit;
    if (info.trailOffset >= 0) m |= mask(info.trailWidth) << info.trailOffset;
    return m;
}

[[noreturn]] void fail(const OpInfo *info, const std::string &what) {
    throw EncodingError(std::string(info ? info->name : "?") + ": " + what);
}

void put(uint64_t &word, unsigned offset, unsigned width, uint64_t value) {
    word |= (value & ((uint64_t(1) << width) - 1)) << offset;
}
uint64_t get(uint64_t word, unsigned offset, unsigned width) { return (word >> offset) & ((uint64_t(1) << width) - 1); }

} // namespace

const std::vector<OpInfo> &opTable() {
    static const std::vector<OpInfo> table = buildTable();
    return table;
}

const OpInfo *findOp(Op op) {
    static const std::map<Op, const OpInfo *> byOp = [] {
        std::map<Op, const OpInfo *> m;
        for (const auto &i : opTable()) m[i.op] = &i;
        return m;
    }();
    auto it = byOp.find(op);
    return it == byOp.end() ? nullptr : it->second;
}

const OpInfo *findOp(const std::string &name) {
    static const std::map<std::string, const OpInfo *> byName = [] {
        std::map<std::string, const OpInfo *> m;
        for (const auto &i : opTable()) m[i.name] = &i;
        return m;
    }();
    auto it = byName.find(name);
    return it == byName.end() ? nullptr : it->second;
}

uint32_t modifierBits(uint32_t modifiers, unsigned offset, unsigned width) { return (modifiers >> offset) & mask(width); }

// Layout (bit numbers of the 128-bit word; lo = bits 0-63, hi = bits 64-127).
// Volta's positions, from the FFMA word in Jia et al. 2018 §2: opcode 0-11,
// guard 12-15, Rd 16-23, Ra 24-31, Rb 32-39, Rc 64-71, control 105-125.
// Ours: B form 72-73, Pd 74-76, Pd2 77-79, Ps 80-83, modifiers 86-104.
Word128 encode(const Instruction &in) {
    const OpInfo *info = findOp(in.op);
    if (!info) fail(nullptr, "unknown opcode " + std::to_string(unsigned(in.op)));
    const uint8_t used = usedFields(info->format);

    if (!(info->allowedBForms & (1u << unsigned(in.bForm)))) fail(info, "operand B form not allowed");
    if (!(used & BF) && in.bForm != BForm::None) fail(info, "takes no operand B");
    switch (in.bForm) {
    case BForm::Register: if (in.b > 255) fail(info, "B register out of range"); break;
    case BForm::Constant: if ((in.b >> 16) > 31) fail(info, "constant bank out of range"); break;
    case BForm::None: if (in.b != 0) fail(info, "B value without operand B"); break;
    case BForm::Immediate: break;
    }
    if (!(used & RD) && in.rd != RZ) fail(info, "Rd not used by this format");
    if (!(used & RA) && in.ra != RZ) fail(info, "Ra not used by this format");
    if (!(used & RC) && in.rc != RZ) fail(info, "Rc not used by this format");
    if (in.guard > 7 || in.pd > 7 || in.pd2 > 7 || in.ps > 7) fail(info, "predicate index out of range");
    if (!(used & PD) && in.pd != PT) fail(info, "Pd not used by this format");
    if (!(used & PD2) && in.pd2 != PT) fail(info, "Pd2 not used by this format");
    if (!(used & PS) && (in.ps != PT || in.psNegated)) fail(info, "Ps not used by this format");

    if (in.modifiers >> MODIFIER_BITS) fail(info, "modifiers wider than 19 bits");
    if (in.modifiers & ~usedModifierMask(*info)) fail(info, "modifier bits this opcode does not use");
    for (const auto &g : info->groups) {
        const uint32_t v = modifierBits(in.modifiers, g.offset, g.width);
        if (v >= g.names.size() || (g.names[v].empty() && int(v) != g.defaultValue))
            fail(info, "invalid modifier value " + std::to_string(v));
    }
    const bool bTakesSign = in.bForm == BForm::Register || in.bForm == BForm::Constant;
    for (int8_t bit : {info->negBits[1], info->absBits[1]})
        if (bit >= 0 && (in.modifiers >> bit & 1) && !bTakesSign) fail(info, "'-' or '|..|' on an immediate");
    if (info->format == Format::S2R && !specialRegisterName(modifierBits(in.modifiers, 0, 8)))
        fail(info, "unknown special register");

    const Control &c = in.control;
    if (c.stall > 15) fail(info, "stall above 15");
    auto barrierOk = [](uint8_t b) { return b < NUM_DEPENDENCY_BARRIERS || b == NO_BARRIER; };
    if (!barrierOk(c.writeBarrier) || !barrierOk(c.readBarrier)) fail(info, "dependency barrier out of range");
    if (c.waitMask >> NUM_DEPENDENCY_BARRIERS) fail(info, "wait mask out of range");
    if (c.reuse >> 4) fail(info, "reuse flags out of range");

    Word128 w;
    put(w.lo, 0, 12, uint16_t(in.op));
    put(w.lo, 12, 3, in.guard);
    put(w.lo, 15, 1, in.guardNegated);
    if (used & RD) put(w.lo, 16, 8, in.rd);
    if (used & RA) put(w.lo, 24, 8, in.ra);
    if (in.bForm == BForm::Constant) {
        put(w.lo, 32, 16, in.b & 0xFFFF);
        put(w.lo, 48, 5, in.b >> 16);
    } else {
        put(w.lo, 32, 32, in.b);
    }
    if (used & RC) put(w.hi, 0, 8, in.rc);
    if (used & BF) put(w.hi, 8, 2, uint8_t(in.bForm));
    if (used & PD) put(w.hi, 10, 3, in.pd);
    if (used & PD2) put(w.hi, 13, 3, in.pd2);
    if (used & PS) {
        put(w.hi, 16, 3, in.ps);
        put(w.hi, 19, 1, in.psNegated);
    }
    put(w.hi, 22, MODIFIER_BITS, in.modifiers);
    put(w.hi, 41, 4, c.stall);
    put(w.hi, 45, 1, c.yieldBit);
    put(w.hi, 46, 3, c.writeBarrier);
    put(w.hi, 49, 3, c.readBarrier);
    put(w.hi, 52, 6, c.waitMask);
    put(w.hi, 58, 4, c.reuse);
    return w;
}

Instruction decode(const Word128 &w) {
    const OpInfo *info = findOp(Op(get(w.lo, 0, 12)));
    if (!info) {
        std::ostringstream s;
        s << "unknown opcode 0x" << std::hex << get(w.lo, 0, 12);
        throw EncodingError(s.str());
    }
    const uint8_t used = usedFields(info->format);
    Instruction in;
    in.op = info->op;
    in.guard = uint8_t(get(w.lo, 12, 3));
    in.guardNegated = get(w.lo, 15, 1);
    if (used & RD) in.rd = uint8_t(get(w.lo, 16, 8));
    if (used & RA) in.ra = uint8_t(get(w.lo, 24, 8));
    if (used & BF) {
        in.bForm = BForm(get(w.hi, 8, 2));
        if (in.bForm == BForm::Constant)
            in.b = uint32_t(get(w.lo, 48, 5) << 16 | get(w.lo, 32, 16));
        else
            in.b = uint32_t(get(w.lo, 32, 32));
    }
    if (used & RC) in.rc = uint8_t(get(w.hi, 0, 8));
    if (used & PD) in.pd = uint8_t(get(w.hi, 10, 3));
    if (used & PD2) in.pd2 = uint8_t(get(w.hi, 13, 3));
    if (used & PS) {
        in.ps = uint8_t(get(w.hi, 16, 3));
        in.psNegated = get(w.hi, 19, 1);
    }
    in.modifiers = uint32_t(get(w.hi, 22, MODIFIER_BITS));
    in.control.stall = uint8_t(get(w.hi, 41, 4));
    in.control.yieldBit = get(w.hi, 45, 1);
    in.control.writeBarrier = uint8_t(get(w.hi, 46, 3));
    in.control.readBarrier = uint8_t(get(w.hi, 49, 3));
    in.control.waitMask = uint8_t(get(w.hi, 52, 6));
    in.control.reuse = uint8_t(get(w.hi, 58, 4));
    // Every bit must be one encode() would produce from these fields.
    if (encode(in) != w) throw EncodingError(std::string(info->name) + ": bits outside its fields");
    return in;
}

const char *specialRegisterName(uint32_t index) {
    static const char *names[NUM_SPECIAL_REGISTERS] = {"SR_LANEID",  "SR_TID.X",   "SR_TID.Y",   "SR_TID.Z",
                                                       "SR_CTAID.X", "SR_CTAID.Y", "SR_CTAID.Z", "SR_CLOCKLO"};
    return index < NUM_SPECIAL_REGISTERS ? names[index] : nullptr;
}

std::optional<uint32_t> specialRegisterIndex(const std::string &name) {
    for (uint32_t i = 0; i < NUM_SPECIAL_REGISTERS; ++i)
        if (name == specialRegisterName(i)) return i;
    return std::nullopt;
}

} // namespace circuit::gpu
