// The GPU instruction encoding, assembler and disassembler
// (include/gpu/GpuIsa.hpp, include/gpu/GpuAssembler.hpp).
//
// 1. Volta's real FFMA word from Jia et al. 2018 §2 encodes bit for bit.
// 2. A program using every opcode assembles; each instruction survives
//    encode -> decode and disassemble -> assemble unchanged.
// 3. 200 random valid instructions per opcode survive the same round trips.
// 4. The reference page's examples assemble (SAXPY; if/else in both binaries).
// 5. Malformed text and malformed words are rejected with an error.
#include "gpu/GpuAssembler.hpp"

#include <cstdio>
#include <functional>
#include <iostream>
#include <random>
#include <set>

using namespace circuit::gpu;

namespace {

int failures = 0;

void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cout << "FAIL: " << what << "\n";
    }
}

std::string hex128(const Word128 &w) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%016llx_%016llx", (unsigned long long)w.hi, (unsigned long long)w.lo);
    return buf;
}

// Disassemble, assemble again, compare words; decode each word, compare instructions.
void roundTrip(const Program &program, const std::string &what) {
    const auto words = program.words();
    for (size_t i = 0; i < words.size(); ++i) {
        try {
            check(decode(words[i]) == program.instructions[i], what + ": decode(encode) differs at " + std::to_string(i));
        } catch (const std::exception &e) {
            check(false, what + ": decode threw at " + std::to_string(i) + ": " + e.what());
        }
    }
    const std::string text = disassemble(program);
    try {
        const Program again = assemble(text);
        const auto words2 = again.words();
        check(words2.size() == words.size(), what + ": instruction count changed");
        for (size_t i = 0; i < std::min(words.size(), words2.size()); ++i)
            if (words[i] != words2[i]) {
                check(false, what + ": text round trip differs at " + std::to_string(i) + ": " +
                                 disassemble(program.instructions[i], uint32_t(i * 16)) + " -> " + hex128(words2[i]));
                break;
            }
    } catch (const std::exception &e) {
        check(false, what + ": reassembly threw: " + e.what() + "\n" + text);
    }
}

void expectAssemblyError(const std::string &text, const std::string &what) {
    try {
        assemble(text);
        check(false, "accepted " + what + ": " + text);
    } catch (const AssemblyError &) {
    }
}

void expectDecodeError(const Word128 &w, const std::string &what) {
    try {
        decode(w);
        check(false, "decoded " + what + ": " + hex128(w));
    } catch (const EncodingError &) {
    }
}

Instruction randomInstruction(const OpInfo &info, std::mt19937 &rng, size_t index, size_t count) {
    auto r = [&](uint32_t n) { return uint32_t(std::uniform_int_distribution<uint32_t>(0, n - 1)(rng)); };
    Instruction in;
    in.op = info.op;
    in.guard = uint8_t(r(8));
    in.guardNegated = r(2);
    auto pickB = [&]() {
        std::vector<BForm> forms;
        for (BForm f : {BForm::Register, BForm::Immediate, BForm::Constant})
            if (info.allowedBForms & (1u << unsigned(f))) forms.push_back(f);
        in.bForm = forms[r(uint32_t(forms.size()))];
        if (in.bForm == BForm::Register) in.b = r(256);
        else if (in.bForm == BForm::Constant) in.b = r(32) << 16 | r(0x10000);
        else in.b = uint32_t(rng());
    };
    auto reg = [&]() { return uint8_t(r(256)); };
    auto pred = [&]() { return uint8_t(r(8)); };
    switch (info.format) {
    case Format::RdRaBRc: in.rd = reg(); in.ra = reg(); pickB(); in.rc = reg(); break;
    case Format::RdRaB: in.rd = reg(); in.ra = reg(); pickB(); break;
    case Format::RdRaBPs: in.rd = reg(); in.ra = reg(); pickB(); in.ps = pred(); in.psNegated = r(2); break;
    case Format::RdB: in.rd = reg(); pickB(); break;
    case Format::SetP: in.pd = pred(); in.pd2 = pred(); in.ra = reg(); pickB(); in.ps = pred(); in.psNegated = r(2); break;
    case Format::PLop3: in.pd = pred(); in.pd2 = pred(); in.ps = pred(); in.psNegated = r(2); in.modifiers |= r(256); break;
    case Format::Load: in.rd = reg(); in.ra = reg(); in.bForm = BForm::Immediate; in.b = uint32_t(rng()); break;
    case Format::LoadConst: in.rd = reg(); in.ra = reg(); in.bForm = BForm::Constant; in.b = r(32) << 16 | r(0x10000); break;
    case Format::Store: in.ra = reg(); in.bForm = BForm::Immediate; in.b = uint32_t(rng()); in.rc = reg(); break;
    case Format::Atom: in.rd = reg(); in.ra = reg(); in.bForm = BForm::Immediate; in.b = uint32_t(rng()); in.rc = reg(); break;
    case Format::Red: in.ra = reg(); in.bForm = BForm::Immediate; in.b = uint32_t(rng()); in.rc = reg(); break;
    case Format::Shfl: in.pd = pred(); in.rd = reg(); in.ra = reg(); pickB(); break;
    case Format::Vote: in.rd = reg(); in.pd = pred(); in.ps = pred(); in.psNegated = r(2); break;
    case Format::S2R: in.rd = reg(); in.modifiers |= r(NUM_SPECIAL_REGISTERS); break;
    case Format::Target:
    case Format::Bssy:
        in.bForm = BForm::Immediate;
        in.b = uint32_t(int32_t(r(uint32_t(count + 1)) * 16) - int32_t((index + 1) * 16));
        if (info.format == Format::Bssy) in.modifiers |= r(NUM_CONVERGENCE_BARRIERS);
        break;
    case Format::Barrier: in.modifiers |= r(NUM_CONVERGENCE_BARRIERS); break;
    case Format::BOnly: pickB(); break;
    case Format::None: break;
    }
    for (const auto &g : info.groups) {
        std::vector<uint32_t> ok;
        for (uint32_t v = 0; v < g.names.size(); ++v)
            if (!g.names[v].empty() || int(v) == g.defaultValue) ok.push_back(v);
        in.modifiers |= ok[r(uint32_t(ok.size()))] << g.offset;
    }
    const bool bSign = in.bForm == BForm::Register || in.bForm == BForm::Constant;
    for (int k = 0; k < 3; ++k)
        if (info.negBits[k] >= 0 && r(2) && (k != 1 || bSign)) in.modifiers |= 1u << info.negBits[k];
    for (int k = 0; k < 2; ++k)
        if (info.absBits[k] >= 0 && r(2) && (k != 1 || bSign)) in.modifiers |= 1u << info.absBits[k];
    if (info.trailOffset >= 0) in.modifiers |= r(1u << info.trailWidth) << info.trailOffset;
    in.control.stall = uint8_t(r(16));
    in.control.yieldBit = r(2);
    in.control.writeBarrier = r(2) ? NO_BARRIER : uint8_t(r(6));
    in.control.readBarrier = r(2) ? NO_BARRIER : uint8_t(r(6));
    in.control.waitMask = uint8_t(r(64));
    in.control.reuse = uint8_t(r(16)) & reuseSlotsWithRegisters(in);
    return in;
}

} // namespace

int main() {
    // 1. Jia et al. 2018 §2: "FFMA R140, R11, R4, R142" = 0x000000040b8c7223, 0x000fc4000000008e
    //    (stall 2, yield bit clear, no barriers).
    {
        const Program p = assemble("[B------:R-:W-:Y:S02] FFMA R140, R11, R4, R142 ;");
        const Word128 w = p.words().at(0);
        check(w.lo == 0x000000040b8c7223ull && w.hi == 0x000fc4000000008eull, "Volta FFMA word: got " + hex128(w));
        const std::string text = disassemble(decode({0x000000040b8c7223ull, 0x000fc4000000008eull}), 0);
        check(text == "[B------:R-:W-:Y:S02] FFMA R140, R11, R4, R142 ;", "Volta FFMA word disassembles: " + text);
    }

    // 2. Every opcode at least once.
    const std::string everyOp = R"(
start:
        [B------:R-:W-:-:S04] FADD.FTZ R1, -R2, |R3| ;
        FMUL.RZ R1, R2.reuse, 0.5 ;
        FFMA R1, R2, c[0x0][0x160], -R3 ;
        FMNMX R1, R2, R3, !PT ;
        FSETP.GTU.OR.FTZ P0, P1, -|R2|, -c[0x2][0x10], !P3 ;
        FSEL R1, R2, 1.0, P0 ;
        [B0-----:R-:W1:Y:S01] MUFU.RCP R1, -R2 ;
        FDIV R1, R2, R3 ;
        FSQRT.RZ R1, R2 ;
        HMMA.T5 R8, R2, R4, R8 ;
        IADD3 R1, -R2, -0x1, RZ ;
        IMAD.HI.U32 R1, R2, 0x3, R4 ;
        LEA R2, R0, c[0x0][0x164], 0x2 ;
        LOP3.LUT R1, R2, R3, R4, 0xc0 ;
        SHF.R.S32.HI R2, RZ, 0x1, R2 ;
        ISETP.GE.U32.AND P0, PT, R0, c[0x0][0x16c], PT ;
        IMNMX.U32 R1, R2, R3, P1 ;
        POPC R1, R2 ;
        FLO.S32.SH R1, R2 ;
        I2F.U32.RZ R1, R2 ;
        F2I.S32.TRUNC.FTZ R1, R2 ;
        MOV R1, 0x7fffffff ;
        SEL R1, R2, R3, !P2 ;
        SHFL.DOWN P0, R3, R2, 0x10, 0x1f ;
        PLOP3.LUT P0, PT, P1, !P2, PT, 0x80 ;
        LDG.U8 R2, [R4+0x4] ;
        LDS R2, [R4-0x8] ;
        LDL.64 R2, [0x10] ;
        LD R2, [R4] ;
        LDC R1, c[0x0][R2+0x10] ;
        STG [R4], R5 ;
        STS.U16 [R4+0x2], R5 ;
        STL [R1+0x8], R5 ;
        ST.128 [R8], R4 ;
        ATOMG.ADD.U32 R2, [R4], R5 ;
        ATOMS.MAX.S32 R2, [R4+0x4], R5 ;
        RED.ADD.F32 [R4], R5 ;
        MEMBAR.GPU ;
        @!P0 BRA start ;
        SSY end ;
        SYNC ;
        PBK end ;
        @P1 BRK ;
        BSSY B3, end ;
        BSYNC B3 ;
        @P2 BREAK B3 ;
        WARPSYNC 0xffffffff ;
        S2R R0, SR_TID.X ;
        BAR.SYNC 0x0 ;
        VOTE.ANY R5, PT, P0 ;
        NOP ;
end:    EXIT ;
)";
    try {
        const Program p = assemble(everyOp);
        std::set<Op> seen;
        for (const auto &in : p.instructions) seen.insert(in.op);
        for (const auto &info : opTable()) check(seen.count(info.op) == 1, std::string("every-opcode program misses ") + info.name);
        roundTrip(p, "every-opcode program");
        // Spot checks of meaning.
        check(p.instructions[1].bForm == BForm::Immediate && p.instructions[1].b == 0x3f000000u, "FMUL 0.5 immediate");
        check(p.instructions[1].control.reuse == 1, "Ra .reuse is slot 0");
        check(int32_t(p.instructions[10].b) == -1, "IADD3 -0x1 immediate");
        check(p.instructions[38].b == uint32_t(-int32_t(39 * 16)), "BRA start is relative to the next instruction");
    } catch (const std::exception &e) {
        check(false, std::string("every-opcode program: ") + e.what());
    }

    // 3. Random instructions, per opcode.
    std::mt19937 rng(20261120);
    for (const auto &info : opTable()) {
        Program p;
        const size_t n = 200;
        for (size_t i = 0; i < n; ++i) p.instructions.push_back(randomInstruction(info, rng, i, n));
        roundTrip(p, std::string("random ") + info.name);
    }

    // 4. The reference page's examples (docs/reference/gpu-instruction-set.md).
    const char *examples[] = {
        R"(
        MOV   R1, c[0x0][0x28] ;
        [B------:R-:W0:-:S01] S2R R0, SR_CTAID.X ;
        [B------:R-:W1:-:S01] S2R R3, SR_TID.X ;
        [B01----:R-:W-:-:S05] IMAD R0, R0, c[0x0][0x0], R3 ;
        [B------:R-:W-:-:S04] ISETP.GE.AND P0, PT, R0, c[0x0][0x16c], PT ;
        @P0 EXIT ;
        LEA   R2, R0, c[0x0][0x164], 0x2 ;
        [B------:R-:W-:-:S04] LEA R4, R0, c[0x0][0x168], 0x2 ;
        [B------:R-:W2:-:S01] LDG R2, [R2] ;
        [B------:R-:W3:-:S01] LDG R5, [R4] ;
        [B--23--:R-:W-:-:S04] FFMA R5, R2, c[0x0][0x160], R5 ;
        STG [R4], R5 ;
        EXIT ;
)",
        R"(
        SSY   L_join
  @P0   BRA   L_odd
        SHF.R.S32.HI R2, RZ, 0x1, R2
        SYNC
L_odd:  LEA   R2, R2, R2, 0x1
        IADD3 R2, R2, 0x1, RZ
        SYNC
L_join: STG [R4], R2
)",
        R"(
        BSSY  B0, L_join
  @P0   BRA   L_odd
        SHF.R.S32.HI R2, RZ, 0x1, R2
        BSYNC B0
L_odd:  LEA   R2, R2, R2, 0x1
        IADD3 R2, R2, 0x1, RZ
        BSYNC B0
L_join: STG [R4], R2
)"};
    for (const char *e : examples) {
        try {
            roundTrip(assemble(e), "reference example");
        } catch (const std::exception &ex) {
            check(false, std::string("reference example: ") + ex.what());
        }
    }

    // 5. Errors.
    expectAssemblyError("FOO R1, R2", "an unknown opcode");
    expectAssemblyError("FADD R1, R2", "too few operands");
    expectAssemblyError("IMAD R1, -R2, R3, R4", "'-' where the opcode has no negation");
    expectAssemblyError("FMUL R1, |R2|, R3", "'|..|' where the opcode has no absolute value");
    expectAssemblyError("[B------:R-:W6:-:S01] NOP", "barrier 6");
    expectAssemblyError("[B------:R-:W-:-:S16] NOP", "stall 16");
    expectAssemblyError("[B1-----:R-:W-:-:S01] NOP", "a wait digit at the wrong position");
    expectAssemblyError("BRA nowhere", "an unknown label");
    expectAssemblyError("LDG R1, [R2.reuse]", "'.reuse' inside an address");
    expectAssemblyError("ISETP.GE P0, PT, R1, R2, PT", "a missing required modifier");
    expectAssemblyError("ISETP.GE.LT.AND P0, PT, R1, R2, PT", "a modifier group given twice");
    expectAssemblyError("LDG R1, c[0x0][0x10]", "a constant where an address is required");
    expectAssemblyError("S2R R1, SR_NOPE", "an unknown special register");
    expectAssemblyError("BSSY B16, x\nx: NOP", "convergence barrier 16");
    expectAssemblyError("x: NOP\nx: NOP", "a label defined twice");
    expectAssemblyError("MUFU R1, R2", "MUFU without its function");
    expectAssemblyError("ISETP.GE.AND !P0, PT, R1, R2, PT", "a negated destination predicate");
    expectDecodeError({0x0000000000000fffull, 0}, "an unknown opcode");
    {
        const Word128 ok = assemble("FADD R1, R2, R3").words()[0];
        expectDecodeError({ok.lo, ok.hi | (1ull << 63)}, "bit 127 set");
        expectDecodeError({ok.lo, ok.hi | (1ull << 20)}, "bit 84 set");
        expectDecodeError({ok.lo, ok.hi | (1ull << 12)}, "a Pd field FADD does not have");
        const Word128 nop = assemble("NOP").words()[0];
        expectDecodeError({nop.lo | (1ull << 20), nop.hi}, "an Rd field NOP does not have");
    }

    if (failures) {
        std::cout << failures << " failure(s)\nGpuAssemblerTest failed\n";
        return 1;
    }
    std::cout << opTable().size() << " opcodes; every-opcode program, " << 200 * opTable().size()
              << " random instructions, Volta's FFMA word and the reference examples round-trip.\nGpuAssemblerTest passed\n";
    return 0;
}
