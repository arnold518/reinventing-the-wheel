// The RV32IMF core (§ 7.7) and the RV32IM core as the machines build it
// (array multiplier, overlapped fetch, § 5.1) against the instruction
// reference: programs run on a core whose memory answers after random waits;
// every commit is compared with rv32f::step (PC, instruction, integer and
// float registers, terminal state), then fcsr and memory at the end.
//
// Programs: one hand-written RV32F program; random instruction streams with
// forward branches, loads, stores, CSR accesses and every F operation; three
// hand-written cases where a float instruction must be discarded (behind a
// taken branch, behind an illegal instruction, and while running when an
// older load faults); and the compiled programs of tests/fixtures/rv32f.
#include "tests/TestRegistry.hpp"
#include "tests/TestHelpers.hpp"
#include "tests/AcceleratorTests.hpp"
#include "tests/ComponentTestModel.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "modules/rv32f/RV32IMFCore.hpp"
#include "modules/rv32im/RV32IMCore.hpp"
#include "modules/rv32i/RV32IPipelineObservation.hpp"
#include "rv32f/RV32FInstruction.hpp"
#include "rv32i/RV32IElfImage.hpp"
#include "rv32i/RV32IFunctionalMemory.hpp"
#include "components/BasicComponent.hpp"
#include "simulator/Event.hpp"
#include <cstring>
#include <deque>
#include <functional>
#include <iostream>
#include <random>

namespace circuit::rv32f_test {
namespace {
#include "RV32FProgramImages.generated.inc"

void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }

uint32_t itype(uint32_t opcode, uint32_t f3, uint32_t rd, uint32_t rs1, int32_t imm) {
    return (uint32_t(imm & 0xfff) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opcode;
}
uint32_t rtype(uint32_t f7, uint32_t f3, uint32_t rd, uint32_t rs1, uint32_t rs2) {
    return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | 0x33;
}
uint32_t stype(uint32_t opcode, uint32_t f3, uint32_t rs1, uint32_t rs2, int32_t imm) {
    return (uint32_t((imm >> 5) & 0x7f) << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (uint32_t(imm & 31) << 7) | opcode;
}
uint32_t btype(uint32_t f3, uint32_t rs1, uint32_t rs2, int32_t offset) {
    const uint32_t o = uint32_t(offset);
    return (((o >> 12) & 1) << 31) | (((o >> 5) & 0x3f) << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) |
           (((o >> 1) & 0xf) << 8) | (((o >> 11) & 1) << 7) | 0x63;
}
uint32_t addi(uint32_t rd, uint32_t rs1, int32_t imm) { return itype(0x13, 0, rd, rs1, imm); }
uint32_t lw(uint32_t rd, uint32_t rs1, int32_t imm) { return itype(0x03, 2, rd, rs1, imm); }
uint32_t sw(uint32_t rs2, uint32_t rs1, int32_t imm) { return stype(0x23, 2, rs1, rs2, imm); }
uint32_t flw(uint32_t rd, uint32_t rs1, int32_t imm) { return itype(0x07, 2, rd, rs1, imm); }
uint32_t fsw(uint32_t rs2, uint32_t rs1, int32_t imm) { return stype(0x27, 2, rs1, rs2, imm); }
uint32_t opfp(uint32_t f7, uint32_t rd, uint32_t rs1, uint32_t rs2, uint32_t rm) { return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (rm << 12) | (rd << 7) | 0x53; }
uint32_t fma4(uint32_t opcode, uint32_t rd, uint32_t rs1, uint32_t rs2, uint32_t rs3, uint32_t rm) {
    return (rs3 << 27) | (rs2 << 20) | (rs1 << 15) | (rm << 12) | (rd << 7) | opcode;
}
uint32_t csr(uint32_t number, uint32_t f3, uint32_t rd, uint32_t rs1) { return (number << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | 0x73; }
uint32_t bits(float v) { uint32_t b; std::memcpy(&b, &v, 4); return b; }
constexpr uint32_t EBREAK = 0x00100073;

std::vector<uint32_t> program() {
    return {
        addi(1, 0, 0x200),
        flw(1, 1, 0), flw(2, 1, 4),
        opfp(0x00, 3, 1, 2, 0),            // fadd f3, f1, f2 (f2 just loaded: float load-use)
        opfp(0x08, 4, 3, 1, 0),            // fmul f4, f3, f1 (back to back)
        fma4(0x43, 5, 1, 2, 4, 0),         // fmadd f5 = f1*f2 + f4
        opfp(0x04, 6, 5, 3, 7),            // fsub f6 (dynamic rounding: frm 0)
        opfp(0x0c, 7, 1, 2, 0),            // fdiv f7 = f1 / f2
        opfp(0x2c, 8, 2, 0, 0),            // fsqrt f8
        opfp(0x10, 9, 1, 1, 1),            // fsgnjn f9 = -f1
        opfp(0x14, 10, 9, 2, 0),           // fmin f10
        opfp(0x60, 2, 7, 0, 1),            // fcvt.w.s x2, f7 (rtz)
        opfp(0x68, 11, 1, 0, 0),           // fcvt.s.w f11, x1
        opfp(0x70, 3, 6, 0, 0),            // fmv.x.w x3, f6
        opfp(0x78, 12, 3, 0, 0),           // fmv.w.x f12, x3
        opfp(0x50, 4, 12, 6, 2),           // feq x4
        opfp(0x50, 5, 9, 1, 1),            // flt x5
        opfp(0x70, 6, 9, 0, 1),            // fclass x6
        csr(2, 5, 7, 3),                   // csrrwi x7, frm, 3 (round up)
        opfp(0x00, 13, 1, 7, 7),           // fadd f13, f1, f7 (dynamic: up)
        opfp(0x0c, 14, 1, 0, 0),           // fdiv f14 = f1 / f0 (0: divide by zero)
        csr(1, 2, 8, 0),                   // csrrs x8, fflags, x0
        csr(3, 1, 9, 0),                   // csrrw x9, fcsr, x0 (read and clear)
        fsw(13, 1, 8), lw(10, 1, 8), flw(15, 1, 8),
        fma4(0x4f, 16, 15, 15, 15, 0),     // fnmadd f16 (three uses of a just-loaded register)
        opfp(0x60, 11, 16, 1, 0),          // fcvt.wu.s x11, f16 (negative: invalid)
        csr(1, 2, 12, 0),                  // csrrs x12, fflags, x0
        EBREAK,
    };
}

// Values a random program loads: zeros, infinities, NaNs, subnormals,
// extremes and ordinary numbers, both signs.
constexpr uint32_t SPECIALS[] = {0x00000000u, 0x80000000u, 0x7f800000u, 0xff800000u, 0x7fc00000u, 0x7f800001u,
                                 0x00000001u, 0x807fffffu, 0x00800000u, 0x7f7fffffu, 0xff7fffffu, 0x3f800000u,
                                 0xbf800000u, 0x3eaaaaabu, 0x4f000000u, 0xcf000000u};

struct Program {
    std::string name;
    std::vector<uint32_t> words;                      // hand-written, at address 0
    const std::vector<uint8_t>* elf = nullptr;        // or a compiled image
    std::vector<std::pair<uint32_t, uint32_t>> data;  // initial data words
    size_t capacity = 4096;
    bool expect_trap = false;
    bool self_check = false;                          // a compiled program returns 0 in a0
    bool expect_stall = false;
    bool expect_cancel = false;                       // the float unit is cancelled while busy
    bool fast_fetch = false;                          // instruction memory never refuses or waits
};

// A random program of `length` instructions after a prologue that loads the
// base register x1 (0x400), 32 float registers and 15 integer registers.
// Branches and jumps only go forward and land inside the program; frm is only
// ever written with a valid mode, so the dynamic rounding mode stays legal.
Program randomProgram(uint32_t seed, bool with_float, size_t length) {
    std::mt19937 rng(seed);
    const auto pick = [&](uint32_t n) { return uint32_t(rng() % n); };
    Program p;
    p.name = std::string(with_float ? "random RV32IMF" : "random RV32IM") + " seed " + std::to_string(seed);
    for (uint32_t i = 0; i < 64; ++i)
        p.data.push_back({0x400 + 4 * i, i < 16 ? SPECIALS[i] : pick(4) == 0 ? uint32_t(rng()) : bits(float(int(pick(2001)) - 1000) / float(1 + pick(64)))});
    auto& w = p.words;
    w.push_back(addi(1, 0, 0x400));
    if (with_float) for (uint32_t f = 0; f < 32; ++f) w.push_back(flw(f, 1, int32_t(4 * ((f * 7 + seed) % 64))));
    for (uint32_t x = 2; x < 16; ++x) w.push_back(lw(x, 1, int32_t(4 * pick(64))));
    const auto xd = [&] { return 2 + pick(30); };   // never x0 or the base
    const auto xs = [&] { return pick(32); };
    const auto f = [&] { return pick(32); };
    const auto rm = [&] { const uint32_t m[] = {0, 1, 2, 3, 4, 7}; return m[pick(6)]; };
    const auto offset = [&] { return int32_t(4 * pick(64)); };
    const size_t end = w.size() + length;
    while (w.size() < end) {
        const size_t left = end - w.size();
        const uint32_t kind = pick(with_float ? 20 : 8);
        if (kind == 0 && left > 4) {                  // forward branch over 1–3 instructions
            const uint32_t f3[] = {0, 1, 4, 5, 6, 7};
            w.push_back(btype(f3[pick(6)], xs(), xs(), int32_t(4 * (2 + pick(3)))));
        } else if (kind == 1 && left > 4) {
            w.push_back((uint32_t(4 * (2 + pick(2))) >> 1 & 0x3ff) << 21 | (xd() << 7) | 0x6f);   // jal forward
        } else if (kind == 2) {
            const uint32_t f3[] = {0, 1, 4, 5, 6, 7};
            w.push_back(rtype(1, f3[pick(6)], xd(), xs(), xs()));                                   // M
        } else if (kind == 3) {
            const uint32_t ops[][2] = {{0, 0}, {0x20, 0}, {0, 4}, {0, 6}, {0, 1}, {0, 2}};
            const auto& o = ops[pick(6)];
            w.push_back(rtype(o[0], o[1], xd(), xs(), xs()));
        } else if (kind == 4) {
            w.push_back(addi(xd(), xs(), int32_t(pick(4096)) - 2048));
        } else if (kind == 5) {
            w.push_back(lw(xd(), 1, offset()));
        } else if (kind == 6) {
            w.push_back(sw(xs(), 1, offset()));
        } else if (kind == 7) {
            w.push_back(rtype(1, pick(2) ? 4 : 6, xd(), xs(), xs()));                               // DIV, REM
        } else if (kind == 8) {
            const uint32_t f7[] = {0x00, 0x04, 0x08, 0x0c};
            w.push_back(opfp(f7[pick(4)], f(), f(), f(), rm()));
        } else if (kind == 9) {
            w.push_back(opfp(0x2c, f(), f(), 0, rm()));                                             // fsqrt
        } else if (kind == 10) {
            const uint32_t opcode[] = {0x43, 0x47, 0x4b, 0x4f};
            w.push_back(fma4(opcode[pick(4)], f(), f(), f(), f(), rm()));
        } else if (kind == 11) {
            w.push_back(pick(2) ? opfp(0x10, f(), f(), f(), pick(3)) : opfp(0x14, f(), f(), f(), pick(2)));
        } else if (kind == 12) {
            w.push_back(opfp(0x50, xd(), f(), f(), pick(3)));                                       // feq, flt, fle
        } else if (kind == 13) {
            w.push_back(opfp(0x70, xd(), f(), 0, pick(2)));                                         // fmv.x.w, fclass
        } else if (kind == 14) {
            w.push_back(opfp(0x60, xd(), f(), pick(2), rm()));                                      // fcvt.w(u).s
        } else if (kind == 15) {
            w.push_back(pick(2) ? opfp(0x68, f(), xs(), pick(2), rm()) : opfp(0x78, f(), xs(), 0, 0));
        } else if (kind == 16) {
            w.push_back(flw(f(), 1, offset()));
        } else if (kind == 17) {
            w.push_back(fsw(f(), 1, offset()));
        } else if (kind == 18) {
            switch (pick(4)) {
            case 0: w.push_back(csr(1, 2, xd(), 0)); break;          // read fflags
            case 1: w.push_back(csr(2, 5, xd(), pick(5))); break;    // csrrwi frm, 0–4
            case 2: w.push_back(csr(3, 1, xd(), 0)); break;          // read and clear fcsr
            default: w.push_back(csr(1, 7, xd(), pick(32))); break;  // csrrci fflags
            }
        } else if (with_float) {
            const uint32_t f7[] = {0x00, 0x08};
            w.push_back(opfp(f7[pick(2)], f(), f(), f(), rm()));
        } else {
            w.push_back(addi(xd(), xs(), int32_t(pick(64))));   // a branch or jump too close to the end
        }
    }
    w.push_back(EBREAK);
    return p;
}

struct Core {
    std::string label;
    const ComponentFamily* family;
    bool compact_children = true;
    ParameterMap parameters;
    bool has_float = true;
};

struct RunStats { size_t commits = 0, cycles = 0, stalls = 0, cancelled_busy = 0; };

std::shared_ptr<IOComponent> findPart(const std::shared_ptr<Component>& c, const std::string& name) {
    for (const auto& child : c->getChildren()) {
        if (child->getName() == name) return std::dynamic_pointer_cast<IOComponent>(child);
        if (auto found = findPart(child, name)) return found;
    }
    return nullptr;
}
bool high(const std::shared_ptr<PinBase>& p) {
    const auto v = p->getValueAsVector();
    return v.size() == 1 && v[0] == LogicValue::HIGH;
}

RunStats run(const Program& program, const Core& c, uint32_t seed, unsigned max_cycles) {
    rv32i::RV32IFunctionalMemory instructions(program.capacity), data(program.capacity), actual(program.capacity);
    if (program.elf) {
        auto elf = rv32i::RV32IElfImage::fromBytes(*program.elf);
        elf.requireFitsMemory(program.capacity);
        require(elf.entryPoint() == 0, program.name + ": reset vector");
        for (const auto& segment : elf.segments())
            for (auto* m : {&instructions, &data, &actual}) m->loadBytes(segment.address, segment.bytes);
    } else instructions.loadWords(0, program.words);
    for (const auto& [address, value] : program.data) { data.writeU32(address, value); actual.writeU32(address, value); }
    rv32i::RV32IState reference;
    rv32f::FloatState reference_f;
    circuit::accelerator::test::Rig r(*c.family, c.compact_children, c.parameters);
    auto view = std::dynamic_pointer_cast<RV32IRetirementView>(r.root);
    auto state = std::dynamic_pointer_cast<RV32IPipelineStateView>(r.root);
    auto core = std::dynamic_pointer_cast<RV32IMFFiveStageCore>(r.root);
    require(view && state && (core || !c.has_float), c.label + " lacks its observation capabilities");
    const std::string where = program.name + " on " + c.label;
    const auto float_unit = c.has_float ? findPart(r.root, "FLOAT_UNIT") : nullptr;
    require(!c.has_float || float_unit, where + ": no FLOAT_UNIT part");
    std::mt19937 rng(seed);
    struct Pending { bool valid = false; unsigned wait = 0; uint32_t status = 0, data = 0; };
    // The fetch port holds its answers in order. Normally one request at a
    // time; with fast_fetch two, accepting the next request in the cycle the
    // current answer is taken, as the pipelined bus does (§ 5.2.4).
    std::deque<Pending> iq;
    Pending dp;
    const size_t fetch_depth = program.fast_fetch ? 2 : 1;
    RunStats stats;
    BasicComponent::resetSetupViolations();
    for (unsigned cycle = 0; cycle < max_cycles; ++cycle) {
        // Each port refuses a request in a random quarter of the cycles; answers
        // come after 0–2 (fetch) or 0–5 (data) cycles.
        const bool ir = iq.size() < fetch_depth && (program.fast_fetch || rng() % 4 != 0), dr = !dp.valid && rng() % 4 != 0;
        const auto base = r.now;
        const std::map<std::string, uint64_t> external{{"RST", 0}, {"ENABLE", 1}, {"IMEM_REQ_READY", ir}, {"DMEM_REQ_READY", dr},
            {"IMEM_RSP_VALID", !iq.empty() && !iq.front().wait}, {"IMEM_RSP_STATUS", iq.empty() ? 0 : iq.front().status},
            {"IMEM_RSP_READ_DATA", iq.empty() ? 0 : iq.front().data},
            {"DMEM_RSP_VALID", dp.valid && !dp.wait}, {"DMEM_RSP_STATUS", dp.status}, {"DMEM_RSP_READ_DATA", dp.data}};
        for (const auto& [name, value] : external) r.sim.scheduleEvent(makeTestWireUpdate(base + 1, r.inputs.at(name), TestValue(value)));
        r.sim.advanceAndRecord(r.now = base + 499);
        const bool ia = r.out("IMEM_REQ_VALID") && ir, da = r.out("DMEM_REQ_VALID") && dr;
        const bool it = !iq.empty() && !iq.front().wait && r.out("IMEM_RSP_READY"), dt = dp.valid && !dp.wait && r.out("DMEM_RSP_READY");
        const auto iaddr = r.out("IMEM_REQ_ADDR"), daddr = r.out("DMEM_REQ_ADDR"), dop = r.out("DMEM_REQ_OP"), mask = r.out("DMEM_REQ_WRITE_MASK"),
                   value = r.out("DMEM_REQ_WRITE_DATA");
        const bool commit = r.out("COMMIT_VALID");
        rv32f::InstructionTrace expected;
        if (commit) {
            const auto observed = view->pendingRetirement();
            expected = rv32f::step(reference, reference_f, instructions, data);
            require(observed.pc == expected.base.pc_before && observed.instruction == expected.base.raw_instruction,
                    where + ": retirement mismatch at " + std::to_string(observed.pc) + ", core " + rv32f::disassemble(observed.instruction) +
                        ", reference " + rv32f::disassemble(expected.base.raw_instruction));
            ++stats.commits;
        }
        stats.stalls += r.out("EXECUTION_STALL");
        if (float_unit && high(float_unit->getOutputPinDynamic("BUSY")) && high(float_unit->getInputPinDynamic("CANCEL"))) ++stats.cancelled_busy;
        r.sim.scheduleEvent(makeTestWireUpdate(base + 500, r.inputs.at("CLK"), TestValue(uint64_t(1))));
        r.sim.scheduleEvent(makeTestWireUpdate(base + 1000, r.inputs.at("CLK"), TestValue(uint64_t(0))));
        r.sim.advanceAndRecord(r.now = base + 1000);
        for (auto& q : iq) if (q.wait) --q.wait;
        if (dp.wait) --dp.wait;
        if (it) iq.pop_front();
        if (dt) dp.valid = false;
        if (ia) {
            Pending ip{true, program.fast_fetch ? 0u : unsigned(rng() % 3), 0, 0};
            if ((iaddr & 3) || !instructions.canAccess(uint32_t(iaddr), 4)) ip.status = 2; else ip.data = instructions.readU32(uint32_t(iaddr));
            iq.push_back(ip);
        }
        if (da) {
            dp = {true, unsigned(rng() % 6), 0, 0};
            if ((daddr & 3) || !actual.canAccess(uint32_t(daddr), 4)) dp.status = 2;
            else if (dop == 0) dp.data = actual.readU32(uint32_t(daddr));
            else for (unsigned byte = 0; byte < 4; ++byte) if ((mask >> byte) & 1) actual.writeU8(uint32_t(daddr) + byte, uint8_t(value >> (8 * byte)));
        }
        if (commit) {
            const auto observed = state->snapshotPipelineState(reference.pc).toKnownState();
            const auto what = rv32f::disassemble(expected.base.raw_instruction);
            require(observed.x == reference.x, where + ": integer registers differ after " + what);
            require(observed.halted == reference.halted && observed.trapped == reference.trapped && observed.trap_cause == reference.trap_cause,
                    where + ": terminal state differs after " + what);
            if (c.has_float) {
                const auto fr = core->floatRegisters();
                for (size_t i = 0; i < 32; ++i)
                    require(fr[i] == reference_f.f[i], where + ": f" + std::to_string(i) + " = " + std::to_string(fr[i]) + ", reference " +
                                                           std::to_string(reference_f.f[i]) + " after " + what);
            }
        }
        if (reference.halted || reference.trapped) {
            stats.cycles = cycle;
            require(reference.trapped == program.expect_trap, where + (reference.trapped ? ": trapped in the reference" : ": did not trap"));
            if (c.has_float)
                require(core->fcsr() == reference_f.fcsr, where + ": fcsr " + std::to_string(core->fcsr()) + ", reference " + std::to_string(reference_f.fcsr));
            require(actual.readBytes(0, program.capacity) == data.readBytes(0, program.capacity), where + ": final memory differs");
            require(BasicComponent::setupViolations() == 0, where + ": setup violation");
            require(!program.self_check || reference.x[10] == 0, where + ": the program's own checks failed (a0 = " + std::to_string(reference.x[10]) + ")");
            require(!program.expect_stall || stats.stalls > 0, where + ": never waited for its execution unit");
            require(!program.expect_cancel || stats.cancelled_busy > 0, where + ": the float unit was never cancelled while busy");
            std::cout << where << ": " << stats.commits << " commits in " << cycle << " cycles, " << stats.stalls << " execution stalls"
                      << (stats.cancelled_busy ? ", float unit cancelled while busy" : "")
                      << (c.has_float ? ", fcsr " + std::to_string(reference_f.fcsr) : std::string()) << "\n";
            return stats;
        }
    }
    throw std::runtime_error(where + ": timed out after " + std::to_string(stats.commits) + " commits, reference PC " + std::to_string(reference.pc));
}

Program compiled(const std::string& name) {
    for (const auto& [n, image] : rv32fProgramImages())
        if (n == name) {
            Program p;
            p.name = name;
            p.elf = &image;
            p.capacity = 16384;
            p.self_check = true;
            return p;
        }
    throw std::runtime_error("no compiled program " + name);
}

// Three ways a float instruction is fetched and must leave no trace.
std::vector<Program> discardCases() {
    std::vector<Program> cases;
    const std::vector<std::pair<uint32_t, uint32_t>> values{{0x200, bits(1.5f)}, {0x204, 0}, {0x208, bits(-4.0f)}};
    // An older load faults (its address is past the memory) while fdiv, which
    // follows it, runs in execute: the divide is cancelled, so neither f3 nor
    // the divide-by-zero flag changes. The load and fdiv must enter memory
    // and execute together: after any stall the fetch stage holds only one
    // instruction, so they follow a few no-ops that keep the stream flowing.
    Program cancel;
    cancel.name = "fdiv cancelled by an older faulting load";
    cancel.words = {addi(1, 0, 0x200), flw(1, 1, 0), flw(2, 1, 4), flw(4, 1, 8), itype(0x37, 0, 5, 0, 0) | (0x10u << 12),   // lui x5, 0x10
                    addi(0, 0, 0), addi(0, 0, 0), addi(0, 0, 0), addi(0, 0, 0),
                    lw(6, 5, 0), opfp(0x0c, 3, 1, 2, 0), opfp(0x2c, 7, 4, 0, 0), EBREAK};
    cancel.data = values;
    cancel.expect_trap = true;
    cancel.expect_cancel = true;
    cancel.fast_fetch = true;
    cases.push_back(cancel);
    // A taken branch skips a divide by zero and the square root of a negative
    // number; the flags read after it must be 0.
    Program branch;
    branch.name = "float instructions behind a taken branch";
    branch.words = {addi(1, 0, 0x200), flw(1, 1, 0), flw(2, 1, 4), flw(4, 1, 8), addi(2, 0, 1),
                    btype(0, 2, 2, 12), opfp(0x0c, 3, 1, 2, 0), opfp(0x2c, 7, 4, 0, 0),
                    opfp(0x00, 8, 1, 1, 0), csr(1, 2, 9, 0), sw(9, 1, 12), EBREAK};
    branch.data = values;
    cases.push_back(branch);
    // Two float loads, then an instruction that reads both: it reaches
    // execute while the second load is still waiting for memory.
    Program loaduse;
    loaduse.name = "float load-use on a waiting load";
    loaduse.words = {addi(1, 0, 0x200), addi(0, 0, 0), addi(0, 0, 0), flw(1, 1, 0), flw(2, 1, 4),
                     opfp(0x50, 5, 1, 2, 1), opfp(0x00, 3, 1, 2, 0), fsw(3, 1, 12), EBREAK};
    loaduse.data = values;
    loaduse.fast_fetch = true;
    cases.push_back(loaduse);
    // An illegal instruction (CSR 5) is followed by float instructions that
    // would raise flags; the core traps with fcsr unchanged.
    Program illegal;
    illegal.name = "float instructions behind an illegal instruction";
    illegal.words = {addi(1, 0, 0x200), flw(1, 1, 0), flw(2, 1, 4), csr(5, 2, 3, 0), opfp(0x0c, 3, 1, 2, 0),
                     opfp(0x00, 5, 1, 1, 0), fsw(3, 1, 12), EBREAK};
    illegal.data = values;
    illegal.expect_trap = true;
    cases.push_back(illegal);
    return cases;
}

class CheckCase : public StandaloneVerificationTest {
    std::string name_;
    std::function<void()> check_;
public:
    CheckCase(std::string n, std::function<void()> f) : name_(std::move(n)), check_(std::move(f)) {}
    std::string getTestName() const override { return name_; }
    void verifyResults() override { check_(); }
};

// The reference alone: decoding of each class and a few results.
void oracle() {
    rv32i::RV32IState s;
    rv32f::FloatState f;
    rv32i::RV32IFunctionalMemory im(64), dm(64);
    f.f[1] = bits(1.5f); f.f[2] = bits(2.25f);
    const std::vector<std::pair<uint32_t, uint32_t>> cases{{opfp(0x00, 3, 1, 2, 0), bits(3.75f)}, {opfp(0x08, 3, 1, 2, 0), bits(3.375f)},
                                                           {fma4(0x43, 3, 1, 2, 2, 0), bits(5.625f)}, {opfp(0x2c, 3, 2, 0, 0), bits(1.5f)}};
    for (const auto& [word, want] : cases) {
        s = {}; im.writeU32(0, word);
        const auto t = rv32f::step(s, f, im, dm);
        require(t.f && t.float_write && t.float_value == want, "RV32F reference: " + rv32f::disassemble(word));
    }
    require(rv32f::disassemble(opfp(0x00, 3, 1, 2, 0)) == "fadd.s f3, f1, f2", "RV32F disassembly");
    s = {}; im.writeU32(0, csr(5, 1, 1, 0));   // a CSR other than 1–3 is illegal
    require(rv32f::step(s, f, im, dm).base.trapped, "RV32F: CSR 5 must be illegal");
    s = {}; im.writeU32(0, opfp(0x00, 3, 1, 2, 5));   // rounding mode 5
    require(rv32f::step(s, f, im, dm).base.trapped, "RV32F: rounding mode 5 must be illegal");
    std::cout << "RV32F reference: decoding, results and illegal encodings\n";
}

// The float register file (§ 7.7.2): writes at rising edges, three
// combinational reads, f0 an ordinary register, a disabled write, reset.
circuit::test::ComponentTestSpec registerFileScenario() {
    const std::string contract = "rv32f.register-file";
    circuit::test::ComponentTestSpec spec{"FloatRegisterFileScenarioTest", contract, "FLOAT_REGISTER_FILE_ROOT", {}, {{"contract", {}, {}, {}}}};
    std::map<std::string, size_t> widths;
    circuit::test::NamedValues state;
    for (const auto& pin : builtinComponentCatalog().contract(contract).pinsFor({})) {
        widths[pin.name] = pin.width;
        if (pin.direction == PinType::INPUT) state[pin.name] = circuit::test::logicBits(pin.width, 0);
    }
    auto& actions = spec.scenarios[0].actions;
    const auto step = [&](const std::string& id, const std::map<std::string, uint64_t>& changes, const std::map<std::string, uint64_t>& expected,
                          const std::string& detail = {}) {
        for (const auto& [n, v] : changes) state[n] = circuit::test::logicBits(widths.at(n), v);
        circuit::test::NamedValues out;
        for (const auto& [n, v] : expected) out[n] = circuit::test::logicBits(widths.at(n), v);
        actions.push_back({id, circuit::test::CheckpointKind::Settled, state, out, !id.empty(), detail});
    };
    const auto edge = [&](const std::string& id, std::map<std::string, uint64_t> changes, const std::map<std::string, uint64_t>& expected,
                          const std::string& detail) {
        changes["CLK"] = 0;
        step("", changes, {});
        step(id, {{"CLK", 1}}, expected, detail);
        step("", {{"CLK", 0}}, {});
    };
    const uint64_t a = bits(1.5f), b = bits(2.25f), c = bits(-0.5f);
    step("reset", {{"RST", 1}}, {{"RDATA1", 0}, {"RDATA2", 0}, {"RDATA3", 0}}, "every register reads 0");
    edge("", {}, {}, "");
    step("", {{"RST", 0}}, {});
    edge("write-f1", {{"WE", 1}, {"WADDR", 1}, {"WDATA", a}, {"RADDR1", 1}}, {{"RDATA1", a}}, "f1 = 1.5 at the edge; read port 1 shows it");
    edge("write-f0", {{"WADDR", 0}, {"WDATA", b}, {"RADDR2", 0}}, {{"RDATA1", a}, {"RDATA2", b}},
         "f0 = 2.25: unlike x0, f0 is an ordinary register");
    edge("write-f31", {{"WADDR", 31}, {"WDATA", c}, {"RADDR3", 31}}, {{"RDATA1", a}, {"RDATA2", b}, {"RDATA3", c}},
         "f31 = -0.5; three reads at once");
    edge("write-disabled", {{"WE", 0}, {"WADDR", 1}, {"WDATA", b}}, {{"RDATA1", a}}, "WE low: f1 keeps 1.5");
    step("same-register-three-ports", {{"RADDR1", 31}, {"RADDR2", 31}, {"RADDR3", 31}}, {{"RDATA1", c}, {"RDATA2", c}, {"RDATA3", c}},
         "the three ports read f31 (fmadd f, f31, f31, f31)");
    edge("reset-clears", {{"RST", 1}}, {{"RDATA1", 0}, {"RDATA2", 0}, {"RDATA3", 0}}, "reset clears every register");
    return spec;
}

// The recorded core scenario (§ 7.7): a short float program on the core with
// compact children and overlapped fetch (as the machines build cores), and a
// memory that answers in the next cycle; the fetch port holds two requests,
// as on the pipelined bus, so a reader can follow its load directly. The scenario is every input change of that run; its
// checkpoints are each commit (checked against rv32f::step while
// recording), the float load-use stall, the waits for the FMA unit and the
// divider, the store and the halt.
circuit::test::ComponentTestSpec coreScenario() {
    const std::vector<uint32_t> words{
        // Base x5: a load's register number is compared with the next
        // instruction's, so x1 here would stall flw f2 behind flw f1 too.
        addi(5, 0, 0x200),
        flw(1, 5, 0), flw(2, 5, 4),          // f1 = 1.5, f2 = 2.25
        opfp(0x00, 3, 1, 2, 0),              // fadd f3 = f1 + f2 (f2 just loaded: float load-use stall)
        fma4(0x43, 4, 3, 1, 2, 0),           // fmadd f4 = f3 * f1 + f2 = 7.875
        opfp(0x0c, 5, 4, 1, 0),              // fdiv f5 = f4 / f1 = 5.25 (the iterative unit)
        fsw(5, 5, 8),                        // memory[0x208] = 5.25
        opfp(0x60, 2, 5, 0, 0),              // fcvt.w.s x2 = 5 (nearest even)
        EBREAK};
    rv32i::RV32IFunctionalMemory instructions(4096), data(4096), actual(4096);
    instructions.loadWords(0, words);
    for (const auto& [address, value] : {std::pair{0x200u, bits(1.5f)}, std::pair{0x204u, bits(2.25f)}}) {
        data.writeU32(address, value); actual.writeU32(address, value);
    }
    rv32i::RV32IState reference;
    rv32f::FloatState reference_f;
    const std::string contract = "rv32imf.core.educational-five-stage";
    const ParameterMap parameters{{"overlapped_fetch", "1"}};
    circuit::accelerator::test::Rig r(contract, true, parameters);
    auto view = std::dynamic_pointer_cast<RV32IRetirementView>(r.root);
    require(view != nullptr, "the core lacks its retirement view");

    circuit::test::ComponentTestSpec spec{"RV32IMFFiveStageCoreScenarioTest", contract, "RV32IMF_FIVE_STAGE_CORE_ROOT", parameters,
                                          {{"contract", {}, {}, {}}}};
    std::map<std::string, size_t> widths;
    circuit::test::NamedValues state;
    for (const auto& pin : builtinComponentCatalog().contract(contract).pinsFor(parameters)) {
        widths[pin.name] = pin.width;
        if (pin.direction == PinType::INPUT) state[pin.name] = circuit::test::logicBits(pin.width, 0);
    }
    auto& actions = spec.scenarios[0].actions;
    const auto push = [&](const std::string& id, const std::map<std::string, uint64_t>& changes, const std::map<std::string, uint64_t>& expected,
                          const std::string& detail = {}) {
        for (const auto& [n, v] : changes) state[n] = circuit::test::logicBits(widths.at(n), v);
        circuit::test::NamedValues out;
        for (const auto& [n, v] : expected) out[n] = circuit::test::logicBits(widths.at(n), v);
        actions.push_back({id, circuit::test::CheckpointKind::Settled, state, out, !id.empty(), detail});
    };
    const auto execute = findPart(r.root, "EXECUTE");
    require(execute != nullptr, "core scenario: no EXECUTE stage");
    // The rig's reset: RST with every other input 0, one clock edge, release.
    push("reset", {{"RST", 1}}, {{"COMMIT_VALID", 0}, {"HALTED", 0}});
    push("", {{"CLK", 1}}, {});
    push("", {{"CLK", 0}}, {});
    push("", {{"RST", 0}}, {});

    struct Pending { bool valid = false; uint32_t status = 0, data = 0; };
    std::deque<Pending> iq;
    Pending dp;
    unsigned commits = 0;
    bool shown_stall = false, shown_fma_wait = false, shown_divide_wait = false, halted = false;
    const auto mnemonic = [](uint32_t word) { auto text = rv32f::disassemble(word); return text.substr(0, text.find(' ')); };
    for (unsigned cycle = 0; cycle < 400 && !halted; ++cycle) {
        const bool ir = iq.size() < 2, dr = !dp.valid;
        const std::map<std::string, uint64_t> external{{"ENABLE", 1}, {"IMEM_REQ_READY", ir}, {"DMEM_REQ_READY", dr},
            {"IMEM_RSP_VALID", !iq.empty()}, {"IMEM_RSP_STATUS", iq.empty() ? 0 : iq.front().status},
            {"IMEM_RSP_READ_DATA", iq.empty() ? 0 : iq.front().data},
            {"DMEM_RSP_VALID", dp.valid}, {"DMEM_RSP_STATUS", dp.status}, {"DMEM_RSP_READ_DATA", dp.data}};
        r.drive(external);
        const bool ia = r.out("IMEM_REQ_VALID") && ir, da = r.out("DMEM_REQ_VALID") && dr;
        const bool it = !iq.empty() && r.out("IMEM_RSP_READY"), dt = dp.valid && r.out("DMEM_RSP_READY");
        const auto iaddr = r.out("IMEM_REQ_ADDR"), daddr = r.out("DMEM_REQ_ADDR"), dop = r.out("DMEM_REQ_OP"),
                   mask = r.out("DMEM_REQ_WRITE_MASK"), value = r.out("DMEM_REQ_WRITE_DATA");
        const bool commit = r.out("COMMIT_VALID"), load_use = r.out("LOAD_USE_STALL"), stall = r.out("EXECUTION_STALL");
        halted = r.out("HALTED");
        std::string id, detail;
        std::map<std::string, uint64_t> expected;
        const auto in_execute = mnemonic(uint32_t(execute->getInputPinDynamic("IN_INSTRUCTION")->getValueAsUInt64()));
        if (commit) {
            const auto observed = view->pendingRetirement();
            const auto trace = rv32f::step(reference, reference_f, instructions, data);
            require(observed.pc == trace.base.pc_before && observed.instruction == trace.base.raw_instruction,
                    "core scenario: retirement differs from the reference at " + std::to_string(observed.pc));
            ++commits;
            id = "commit-" + std::to_string(commits) + "-" + mnemonic(trace.base.raw_instruction);
            detail = "commits " + rv32f::disassemble(trace.base.raw_instruction);
            expected = {{"COMMIT_VALID", 1}, {"LOAD_USE_STALL", load_use}, {"EXECUTION_STALL", stall}};
        }
        if (load_use && !shown_stall) {
            // The reader of a just-loaded float register waits one cycle in
            // decode (the row may also be a commit).
            id = "float-load-use-stall"; shown_stall = true;
            detail = "fadd.s waits in decode: flw f2, its operand, is one stage ahead" + (commit ? "; " + detail : std::string());
            expected = {{"LOAD_USE_STALL", 1}, {"COMMIT_VALID", commit}};
        } else if (stall && in_execute == "fadd.s" && !shown_fma_wait) {
            id = "fma-unit-waits"; shown_fma_wait = true;
            detail = "fadd.s runs in the 4-edge FMA unit; the pipeline holds";
            expected = {{"EXECUTION_STALL", 1}, {"COMMIT_VALID", commit}};
        } else if (stall && in_execute == "fdiv.s" && !shown_divide_wait) {
            id = "divider-waits"; shown_divide_wait = true;
            detail = "fdiv.s runs in the 27-edge divider; the pipeline holds";
            expected = {{"EXECUTION_STALL", 1}, {"COMMIT_VALID", commit}};
        } else if (!commit && da && dop == 1) {
            id = "store-request";
            detail = "fsw writes 5.25 to 0x208";
            expected = {{"DMEM_REQ_VALID", 1}, {"DMEM_REQ_OP", 1}, {"DMEM_REQ_ADDR", daddr}, {"DMEM_REQ_WRITE_MASK", mask},
                        {"DMEM_REQ_WRITE_DATA", value}};
        }
        if (halted) { id = "halted"; detail = "ebreak: the core stops"; expected = {{"HALTED", 1}, {"TRAPPED", 0}}; }
        push(id, external, expected, detail);
        r.cycle();
        push("", {{"CLK", 1}}, {});
        push("", {{"CLK", 0}}, {});
        if (it) iq.pop_front();
        if (dt) dp.valid = false;
        if (ia) {
            Pending ip{true, 0, 0};
            if ((iaddr & 3) || !instructions.canAccess(uint32_t(iaddr), 4)) ip.status = 2; else ip.data = instructions.readU32(uint32_t(iaddr));
            iq.push_back(ip);
        }
        if (da) {
            dp = {true, 0, 0};
            if ((daddr & 3) || !actual.canAccess(uint32_t(daddr), 4)) dp.status = 2;
            else if (dop == 0) dp.data = actual.readU32(uint32_t(daddr));
            else for (unsigned byte = 0; byte < 4; ++byte) if ((mask >> byte) & 1) actual.writeU8(uint32_t(daddr) + byte, uint8_t(value >> (8 * byte)));
        }
    }
    require(halted && shown_stall && shown_fma_wait && shown_divide_wait,
            "core scenario: halted " + std::to_string(halted) + ", float load-use stall " + std::to_string(shown_stall) + ", FMA wait " +
                std::to_string(shown_fma_wait) + ", divider wait " + std::to_string(shown_divide_wait) + ", commits " + std::to_string(commits));
    require(actual.readU32(0x208) == bits(5.25f) && reference.x[2] == 5, "core scenario: the stored quotient or the conversion differs");
    return spec;
}

const Core F_CORE{"RV32IMF (compact children)", &circuit::families::RV32IMFFiveStageCore, true, {}, true};
const Core F_CORE_MACHINE{"RV32IMF (array multiplier, overlapped fetch)", &circuit::families::RV32IMFFiveStageCore, true,
                          {{"multiplier", "array"}, {"overlapped_fetch", "1"}}, true};
const Core M_CORE_MACHINE{"RV32IM (array multiplier, overlapped fetch)", &circuit::families::RV32IMFiveStageCore, true,
                          {{"multiplier", "array"}, {"overlapped_fetch", "1"}}, false};
} // namespace

void appendRV32IMFTests(std::vector<TestRegistryEntry>& entries) {
    const auto add = [&](std::string name, std::function<void()> check, std::vector<std::string> labels) {
        entries.push_back({name, name, RegisteredTestKind::Integration, {}, {}, std::move(labels),
            [name, check] { return std::make_unique<CheckCase>(name, check); }, false});
    };
    add("RV32FInstructionOracleTest", oracle, {"simulation", "rv32f"});
    entries.push_back({"FloatRegisterFileScenarioTest", "RV32IMFCoreTest", RegisteredTestKind::Sequential, {"rv32f.register-file"}, "contract",
        {"simulation", "rv32f"},
        [] { return std::make_unique<circuit::test::ComponentScenarioTest>(registerFileScenario(), "contract", circuit::strictAllStructural()); },
        true});
    entries.push_back({"RV32IMFFiveStageCoreScenarioTest", "RV32IMFCoreTest", RegisteredTestKind::Program, {"rv32imf.core.educational-five-stage"},
        "contract", {"simulation", "rv32f"},
        [] { return std::make_unique<circuit::test::ComponentScenarioTest>(coreScenario(), "contract", circuit::accelerator::test::compactProfile()); },
        true});
    add("RV32IMFCoreTest", [] {
        Program p{"RV32F program", program(), nullptr, {{0x200, bits(1.5f)}, {0x204, bits(2.25f)}}};
        p.expect_stall = true;
        run(p, F_CORE, 1, 4000);
        run(p, Core{"RV32IMF (array multiplier)", &circuit::families::RV32IMFFiveStageCore, true, {{"multiplier", "array"}}, true}, 2, 4000);
    }, {"simulation", "rv32f"});
    add("RV32IMFRandomProgramTest", [] {
        for (uint32_t seed = 1; seed <= 24; ++seed)
            run(randomProgram(seed, true, 160), seed % 2 ? F_CORE : F_CORE_MACHINE, seed, 20000);
    }, {"simulation", "rv32f"});
    add("RV32IMFDiscardTest", [] {
        // Only with overlapped fetch can fdiv follow the load with no gap
        // (without it a fetch takes two cycles), so the busy cancel needs it.
        for (const auto& p : discardCases())
            for (uint32_t seed : {1u, 2u, 3u}) run(p, seed == 2 || p.expect_cancel ? F_CORE_MACHINE : F_CORE, seed, 2000);
    }, {"simulation", "rv32f"});
    add("RV32IMFCompiledProgramTest", [] {
        for (const char* name : {"fkernels", "fsort", "fconvert", "fflags", "imuldiv"}) run(compiled(name), F_CORE, 7, 200000);
        run(compiled("fkernels"), F_CORE_MACHINE, 8, 200000);
    }, {"simulation", "rv32f"});
    add("RV32IMMachineCoreProgramTest", [] {
        run(compiled("imuldiv"), M_CORE_MACHINE, 3, 200000);
        for (uint32_t seed = 101; seed <= 108; ++seed) run(randomProgram(seed, false, 160), M_CORE_MACHINE, seed, 20000);
    }, {"simulation", "rv32im"});
    add("RV32IMFGateLevelTest", [] {
        Program p{"RV32F program", program(), nullptr, {{0x200, bits(1.5f)}, {0x204, bits(2.25f)}}};
        p.expect_stall = true;
        const Core gates{"RV32IMF (all gates)", &circuit::families::RV32IMFFiveStageCore, false, {}, true};
        const Core gates_machine{"RV32IMF (all gates, array multiplier, overlapped fetch)", &circuit::families::RV32IMFFiveStageCore, false,
                                 {{"multiplier", "array"}, {"overlapped_fetch", "1"}}, true};
        run(p, gates, 4, 4000);
        run(randomProgram(1, true, 160), gates, 1, 20000);
        for (const auto& d : discardCases()) run(d, gates_machine, 5, 2000);
    }, {"simulation", "rv32f", "slow"});
}
} // namespace circuit::rv32f_test
