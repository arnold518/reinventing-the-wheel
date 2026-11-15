// The RV32IMF core (§ 7.7) against the RV32F reference: programs run on the
// core with memory answering after varying waits; every commit is compared
// with the reference (PC, instruction, integer and float registers), then
// fcsr and memory at the end.
#include "tests/TestRegistry.hpp"
#include "tests/TestHelpers.hpp"
#include "tests/AcceleratorTests.hpp"
#include "modules/rv32f/RV32IMFCore.hpp"
#include "modules/rv32i/RV32IPipelineObservation.hpp"
#include "rv32f/RV32FInstruction.hpp"
#include "rv32i/RV32IFunctionalMemory.hpp"
#include "components/BasicComponent.hpp"
#include "simulator/Event.hpp"
#include <cstring>
#include <functional>
#include <iostream>

namespace circuit::rv32f_test {
namespace {
void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }

uint32_t addi(uint32_t rd, uint32_t rs1, int32_t imm) { return (uint32_t(imm & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13; }
uint32_t lw(uint32_t rd, uint32_t rs1, int32_t imm) { return (uint32_t(imm & 0xfff) << 20) | (rs1 << 15) | (2u << 12) | (rd << 7) | 0x03; }
uint32_t flw(uint32_t rd, uint32_t rs1, int32_t imm) { return (uint32_t(imm & 0xfff) << 20) | (rs1 << 15) | (2u << 12) | (rd << 7) | 0x07; }
uint32_t fsw(uint32_t rs2, uint32_t rs1, int32_t imm) {
    return (uint32_t((imm >> 5) & 0x7f) << 25) | (rs2 << 20) | (rs1 << 15) | (2u << 12) | (uint32_t(imm & 31) << 7) | 0x27;
}
uint32_t opfp(uint32_t f7, uint32_t rd, uint32_t rs1, uint32_t rs2, uint32_t rm) { return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (rm << 12) | (rd << 7) | 0x53; }
uint32_t fma4(uint32_t opcode, uint32_t rd, uint32_t rs1, uint32_t rs2, uint32_t rs3, uint32_t rm) {
    return (rs3 << 27) | (rs2 << 20) | (rs1 << 15) | (rm << 12) | (rd << 7) | opcode;
}
uint32_t csr(uint32_t number, uint32_t f3, uint32_t rd, uint32_t rs1) { return (number << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | 0x73; }
uint32_t bits(float v) { uint32_t b; std::memcpy(&b, &v, 4); return b; }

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
        0x00100073,                        // ebreak
    };
}

void runCore(bool compact_children, const circuit::ParameterMap& parameters) {
    const auto words = program();
    rv32i::RV32IFunctionalMemory instructions(4096), data(4096), actual(4096);
    instructions.loadWords(0, words);
    for (auto* m : {&data, &actual}) { m->writeU32(0x200, bits(1.5f)); m->writeU32(0x204, bits(2.25f)); }
    rv32i::RV32IState reference;
    rv32f::FloatState reference_f;
    circuit::accelerator::test::Rig r(circuit::families::RV32IMFFiveStageCore, compact_children, parameters);
    auto view = std::dynamic_pointer_cast<RV32IRetirementView>(r.root);
    auto state = std::dynamic_pointer_cast<RV32IPipelineStateView>(r.root);
    auto core = std::dynamic_pointer_cast<RV32IMFFiveStageCore>(r.root);
    require(view && state && core, "RV32IMF core lacks its observation capabilities");
    struct Pending { bool valid = false; unsigned wait = 0; uint32_t status = 0, data = 0; };
    Pending ip, dp;
    size_t commits = 0, stalls = 0;
    BasicComponent::resetSetupViolations();
    for (unsigned cycle = 0; cycle < 4000; ++cycle) {
        const bool ir = !ip.valid && (cycle % 5 != 0), dr = !dp.valid && (cycle % 7 != 0);
        const auto base = r.now;
        const std::map<std::string, uint64_t> external{{"RST", 0}, {"ENABLE", 1}, {"IMEM_REQ_READY", ir}, {"DMEM_REQ_READY", dr},
            {"IMEM_RSP_VALID", ip.valid && !ip.wait}, {"IMEM_RSP_STATUS", ip.status}, {"IMEM_RSP_READ_DATA", ip.data},
            {"DMEM_RSP_VALID", dp.valid && !dp.wait}, {"DMEM_RSP_STATUS", dp.status}, {"DMEM_RSP_READ_DATA", dp.data}};
        for (const auto& [name, value] : external) r.sim.scheduleEvent(makeTestWireUpdate(base + 1, r.inputs.at(name), TestValue(value)));
        r.sim.advanceAndRecord(r.now = base + 499);
        const bool ia = r.out("IMEM_REQ_VALID") && ir, da = r.out("DMEM_REQ_VALID") && dr;
        const bool it = ip.valid && !ip.wait && r.out("IMEM_RSP_READY"), dt = dp.valid && !dp.wait && r.out("DMEM_RSP_READY");
        const auto iaddr = r.out("IMEM_REQ_ADDR"), daddr = r.out("DMEM_REQ_ADDR"), dop = r.out("DMEM_REQ_OP"), mask = r.out("DMEM_REQ_WRITE_MASK"),
                   value = r.out("DMEM_REQ_WRITE_DATA");
        const bool commit = r.out("COMMIT_VALID");
        rv32f::InstructionTrace expected;
        if (commit) {
            const auto observed = view->pendingRetirement();
            expected = rv32f::step(reference, reference_f, instructions, data);
            require(observed.pc == expected.base.pc_before && observed.instruction == expected.base.raw_instruction,
                    "RV32IMF retirement mismatch at " + std::to_string(observed.pc) + ": " + rv32f::disassemble(observed.instruction));
            ++commits;
        }
        stalls += r.out("EXECUTION_STALL");
        r.sim.scheduleEvent(makeTestWireUpdate(base + 500, r.inputs.at("CLK"), TestValue(uint64_t(1))));
        r.sim.scheduleEvent(makeTestWireUpdate(base + 1000, r.inputs.at("CLK"), TestValue(uint64_t(0))));
        r.sim.advanceAndRecord(r.now = base + 1000);
        if (ip.wait) --ip.wait;
        if (dp.wait) --dp.wait;
        if (it) ip.valid = false;
        if (dt) dp.valid = false;
        if (ia) { ip = {true, 1, 0, 0}; if ((iaddr & 3) || !instructions.canAccess(uint32_t(iaddr), 4)) ip.status = 2; else ip.data = instructions.readU32(uint32_t(iaddr)); }
        if (da) {
            dp = {true, 3, 0, 0};
            if ((daddr & 3) || !actual.canAccess(uint32_t(daddr), 4)) dp.status = 2;
            else if (dop == 0) dp.data = actual.readU32(uint32_t(daddr));
            else for (unsigned byte = 0; byte < 4; ++byte) if ((mask >> byte) & 1) actual.writeU8(uint32_t(daddr) + byte, uint8_t(value >> (8 * byte)));
        }
        if (commit) {
            const auto observed = state->snapshotPipelineState(reference.pc).toKnownState();
            const auto what = rv32f::disassemble(expected.base.raw_instruction);
            require(observed.x == reference.x, "RV32IMF integer registers differ after " + what);
            const auto f = core->floatRegisters();
            for (size_t i = 0; i < 32; ++i)
                require(f[i] == reference_f.f[i], "RV32IMF f" + std::to_string(i) + " = " + std::to_string(f[i]) + ", reference " +
                                                      std::to_string(reference_f.f[i]) + " after " + what);
        }
        if (reference.halted || reference.trapped) {
            require(reference.halted && !reference.trapped, "RV32IMF program trapped in the reference");
            require(core->fcsr() == reference_f.fcsr, "RV32IMF fcsr " + std::to_string(core->fcsr()) + ", reference " + std::to_string(reference_f.fcsr));
            require(actual.readBytes(0, 4096) == data.readBytes(0, 4096), "RV32IMF final memory differs");
            require(BasicComponent::setupViolations() == 0, "RV32IMF setup violation");
            require(stalls > 0, "RV32IMF program never waited for its float unit");
            std::cout << "RV32IMF core (" << (compact_children ? "compact children" : "gates") << "): " << commits << " commits in " << cycle
                      << " cycles, " << stalls << " execution stalls; x7 (old frm) " << reference.x[7] << ", x8 (flags) " << reference.x[8]
                      << ", fcsr " << reference_f.fcsr << "\n";
            return;
        }
    }
    throw std::runtime_error("RV32IMF program timed out");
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
} // namespace

void appendRV32IMFTests(std::vector<TestRegistryEntry>& entries) {
    const auto add = [&](std::string name, std::function<void()> check) {
        entries.push_back({name, name, RegisteredTestKind::Integration, {}, {}, {"simulation", "rv32f"},
            [name, check] { return std::make_unique<CheckCase>(name, check); }, false});
    };
    add("RV32FInstructionOracleTest", oracle);
    add("RV32IMFCoreTest", [] {
        runCore(true, {});
        runCore(true, {{"multiplier", "array"}, {"overlapped_fetch", "0"}});
    });
}
} // namespace circuit::rv32f_test
