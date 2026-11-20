// The GPU hardware's registry tests (Part III stage 8).
#include "tests/GpuTests.hpp"

#include "components/BasicComponent.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "gpu/GpuAssembler.hpp"
#include "gpu/GpuLaneValue.hpp"
#include "modules/gpu/GpuLanes.hpp"
#include "tests/ComponentTestModel.hpp"
#include "tests/SettledSweep.hpp"
#include "tests/TestHelpers.hpp"
#include "tests/AcceleratorTests.hpp"

#include <iostream>
#include <random>
#include <sstream>

namespace circuit::gpu_test {
using circuit::test::NamedValues;
using circuit::test::logicBits;
namespace {
using namespace circuit::gpu;

void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }

class CheckCase : public StandaloneVerificationTest {
    std::string name_;
    std::function<void()> check_;
public:
    CheckCase(std::string n, std::function<void()> f) : name_(std::move(n)), check_(std::move(f)) {}
    std::string getTestName() const override { return name_; }
    void verifyResults() override {
        BasicComponent::resetSetupViolations();
        check_();
        require(BasicComponent::setupViolations() == 0, "GPU check observed setup violations");
    }
};

uint32_t randomValue(std::mt19937& rng) {
    static const uint32_t edges[] = {0, 1, 2, 31, 32, 33, 63, 64, 65, 0x7fffffff, 0x80000000, 0xffffffff, 0xfffffffe, 0x12345678,
                                     0x3f800000, 0xbf800000, 0x7f800000, 0x7fc00000, 0x00000001, 0x80000001};
    switch (rng() % 4) {
    case 0: return edges[rng() % (sizeof edges / sizeof edges[0])];
    case 1: return rng() % 70;
    default: return uint32_t(rng());
    }
}

uint32_t randomModifiers(const OpInfo& info, std::mt19937& rng) {
    uint32_t m = 0;
    for (const auto& g : info.groups) {
        std::vector<uint32_t> ok;
        for (uint32_t v = 0; v < g.names.size(); ++v)
            if (!g.names[v].empty() || int(v) == g.defaultValue) ok.push_back(v);
        m |= ok[rng() % ok.size()] << g.offset;
    }
    for (int8_t bit : info.negBits)
        if (bit >= 0 && rng() % 2) m |= 1u << bit;
    for (int8_t bit : info.absBits)
        if (bit >= 0 && rng() % 2) m |= 1u << bit;
    if (info.trailOffset >= 0) m |= uint32_t(rng() % (1u << info.trailWidth)) << info.trailOffset;
    return m;
}

const Op INTEGER_LANE_OPS[] = {Op::IADD3, Op::IMAD, Op::LEA, Op::LOP3, Op::SHF, Op::ISETP, Op::IMNMX,
                               Op::POPC,  Op::FLO,  Op::SEL, Op::FSEL, Op::MOV, Op::PLOP3};

// The lane's outputs for one instruction, by the per-lane meaning.
std::map<std::string, uint64_t> integerLaneExpected(const Instruction& in, uint32_t a, uint32_t b, uint32_t c, bool ps, bool pq, bool pr) {
    const LaneResult want = laneValue(in, a, b, c, ps, pq, pr);
    const auto& info = *findOp(in.op);
    const bool preds = info.format == Format::SetP || info.format == Format::PLop3;
    return {{"Y", preds ? 0u : want.value}, {"PD", preds && want.pd}, {"PD2", preds && want.pd2}};
}

circuit::test::ComponentTestSpec integerLaneScenario() {
    const std::string contract = std::string(families::gpuIntegerLane().id());
    circuit::test::ComponentTestSpec spec{"GpuIntegerLaneScenarioTest", contract, "GPU_INTEGER_LANE_ROOT", {}, {{"contract", {}, {}, {}}}};
    std::map<std::string, size_t> widths;
    for (const auto& p : builtinComponentCatalog().contract(contract).pinsFor({})) widths[p.name] = p.width;
    struct Case { const char* id; const char* text; uint32_t a, b, c; bool ps, pq, pr; const char* detail; };
    const std::vector<Case> cases = {
        {"iadd3", "IADD3 R0, R0, R0, R0", 5, 7, 100, false, true, true, "5 + 7 + 100"},
        {"iadd3-negated", "IADD3 R0, -R0, R0, -R0", 5, 7, 100, false, true, true, "-5 + 7 - 100"},
        {"imad", "IMAD R0, R0, R0, R0", 1000, 3000, 7, false, true, true, "1000 x 3000 + 7"},
        {"imad-hi-signed", "IMAD.HI R0, R0, R0, R0", 0xfffffffe, 3, 0, false, true, true, "high word of -2 x 3"},
        {"lea", "LEA R0, R0, R0, 0x2", 10, 0x1000, 0, false, true, true, "0x1000 + 10 x 4"},
        {"lop3-and", "LOP3.LUT R0, R0, R0, RZ, 0xc0", 0xff00ff00, 0x0ff00ff0, 0, false, true, true, "A AND B"},
        {"shf-right-signed", "SHF.R.S32.HI R0, RZ, R0, R0", 0, 4, 0x80000000, false, true, true, "-2^31 >> 4"},
        {"shf-left-clamped", "SHF.L.U32 R0, R0, R0, RZ", 1, 40, 0, false, true, true, "1 << 40 clamps to 32: 0"},
        {"isetp-lt-signed", "ISETP.LT.AND P0, P1, R0, R0, P0", 0xffffffff, 1, 0, true, true, true, "-1 < 1 (signed)"},
        {"isetp-lt-unsigned", "ISETP.LT.U32.AND P0, P1, R0, R0, P0", 0xffffffff, 1, 0, true, true, true, "0xffffffff < 1 (unsigned)"},
        {"imnmx-min", "IMNMX R0, R0, R0, P0", 0xffffffff, 1, 0, true, true, true, "min(-1, 1)"},
        {"popc", "POPC R0, R0", 0, 0xf0f0f0f1, 0, false, true, true, "17 one bits"},
        {"flo", "FLO.U32 R0, R0", 0, 0x00100000, 0, false, true, true, "highest one at bit 20"},
        {"sel", "SEL R0, R0, R0, P0", 11, 22, 0, false, true, true, "P false: B"},
        {"plop3-or", "PLOP3.LUT P0, P1, P0, P1, PT, 0xa8", 0, 0, 0, false, true, true, "false OR true"},
    };
    for (const auto& c : cases) {
        const Instruction in = assemble(c.text).instructions.at(0);
        std::map<std::string, uint64_t> inputs = {{"OPCODE", uint16_t(in.op)}, {"MODS", in.modifiers}, {"A", c.a}, {"B", c.b},
                                                  {"C", c.c}, {"PS", c.ps}, {"PQ", c.pq}, {"PR", c.pr}};
        NamedValues iv, ov;
        for (const auto& [n, v] : inputs) iv[n] = logicBits(widths.at(n), v);
        for (const auto& [n, v] : integerLaneExpected(in, c.a, c.b, c.c, c.ps, c.pq, c.pr)) ov[n] = logicBits(widths.at(n), v);
        spec.scenarios[0].actions.push_back({c.id, circuit::test::CheckpointKind::Settled, iv, ov, true, c.detail});
    }
    return spec;
}

} // namespace

void integerLaneSweep(unsigned perOpcode) {
    circuit::test::FidelitySweep sweep(families::gpuIntegerLane());
    std::mt19937 rng(8);
    for (Op op : INTEGER_LANE_OPS) {
        const OpInfo& info = *findOp(op);
        for (unsigned i = 0; i < perOpcode; ++i) {
            Instruction in;
            in.op = op;
            in.modifiers = randomModifiers(info, rng);
            const uint32_t a = randomValue(rng), b = randomValue(rng), c = randomValue(rng);
            const bool ps = rng() % 2, pq = rng() % 2, pr = rng() % 2;
            const auto inputs = sweep.gates().binary({{"OPCODE", uint16_t(op)}, {"MODS", in.modifiers}, {"A", a}, {"B", b}, {"C", c},
                                                      {"PS", ps}, {"PQ", pq}, {"PR", pr}});
            const auto expected = sweep.gates().binary(integerLaneExpected(in, a, b, c, ps, pq, pr));
            sweep.evaluate(inputs, &expected);
        }
    }
    std::cout << "GpuIntegerLane: " << sweep.gates().componentCount() << " parts at gates; " << sweep.vectors() << " vectors\n";
}

uint32_t randomFloat(std::mt19937& rng) {
    static const uint32_t specials[] = {0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x7f800000, 0xff800000, 0x7fc00000,
                                        0x7f800001, 0x00000001, 0x807fffff, 0x00800000, 0x7f7fffff, 0x3f000000, 0x40490fdb};
    switch (rng() % 3) {
    case 0: return specials[rng() % (sizeof specials / sizeof specials[0])];
    case 1: return uint32_t(rng()) & 0x41ffffffu; // values near 1
    default: return uint32_t(rng());
    }
}

// The FP32 lane, issuing a random instruction every edge; each result
// four edges later against the per-lane meaning.
void floatLaneSweep(unsigned operations) {
    const Op ops[] = {Op::FADD, Op::FMUL, Op::FFMA, Op::FSETP, Op::FMNMX};
    for (bool compact : {false, true}) {
        circuit::accelerator::test::Rig rig(families::gpuFloatLane(), compact);
        std::mt19937 rng(32);
        struct Issued { Instruction in; uint32_t a, b, c; bool ps; };
        std::vector<Issued> issued;
        rig.drive({{"RST", 0}, {"VALID_IN", 0}, {"OPCODE", 0}, {"MODS", 0}, {"A", 0}, {"B", 0}, {"C", 0}, {"PS", 0}});
        for (unsigned i = 0; i < operations + 4; ++i) {
            Issued x;
            x.in.op = ops[rng() % 5];
            x.in.modifiers = randomModifiers(*findOp(x.in.op), rng);
            x.a = randomFloat(rng);
            x.b = randomFloat(rng);
            x.c = randomFloat(rng);
            x.ps = rng() % 2;
            rig.drive({{"VALID_IN", 1}, {"OPCODE", uint16_t(x.in.op)}, {"MODS", x.in.modifiers}, {"A", x.a}, {"B", x.b}, {"C", x.c}, {"PS", x.ps}});
            rig.cycle();
            issued.push_back(x);
            if (issued.size() < 4) continue;
            const Issued& d = issued[issued.size() - 4];
            const LaneResult want = laneValue(d.in, d.a, d.b, d.c, d.ps);
            const bool setp = d.in.op == Op::FSETP;
            const uint32_t y = uint32_t(rig.out("Y"));
            const bool ok = rig.out("VALID_OUT") == 1 && y == (setp ? 0u : want.value) && rig.out("PD") == uint64_t(setp && want.pd) &&
                            rig.out("PD2") == uint64_t(setp && want.pd2);
            if (!ok) {
                std::ostringstream s;
                s << "GpuFloatLane " << (compact ? "compact" : "gates") << ": " << findOp(d.in.op)->name << " mods=0x" << std::hex
                  << d.in.modifiers << " a=0x" << d.a << " b=0x" << d.b << " c=0x" << d.c << std::dec << " ps=" << d.ps << ": got Y=0x"
                  << std::hex << y << " PD=" << rig.out("PD") << " PD2=" << rig.out("PD2") << ", want 0x" << (setp ? 0u : want.value)
                  << " " << (setp && want.pd) << " " << (setp && want.pd2);
                throw std::runtime_error(s.str());
            }
        }
        std::cout << "GpuFloatLane " << (compact ? "compact" : "gates") << ": " << operations << " instructions, latency 4\n";
    }
}

// The slow unit: one operation at a time (START, wait for DONE, TAKE),
// against the per-lane meaning.
void slowUnitSweep(unsigned operations) {
    const Op ops[] = {Op::FDIV, Op::FSQRT, Op::MUFU, Op::I2F, Op::F2I};
    for (bool compact : {false, true}) {
        circuit::accelerator::test::Rig rig(families::gpuSlowUnit(), compact);
        std::mt19937 rng(64);
        rig.drive({{"RST", 0}, {"START", 0}, {"TAKE", 0}, {"OPCODE", 0}, {"MODS", 0}, {"A", 0}, {"B", 0}});
        rig.cycle();
        for (unsigned i = 0; i < operations; ++i) {
            Instruction in;
            in.op = ops[rng() % 5];
            in.modifiers = randomModifiers(*findOp(in.op), rng);
            if (in.op == Op::MUFU) in.modifiers = (in.modifiers & ~0xFu) | (rng() % 2 ? 4u : 8u); // RCP or SQRT
            const uint32_t a = randomFloat(rng);
            const uint32_t b = in.op == Op::I2F ? randomValue(rng) : randomFloat(rng);
            rig.drive({{"START", 1}, {"OPCODE", uint16_t(in.op)}, {"MODS", in.modifiers}, {"A", a}, {"B", b}});
            rig.cycle();
            rig.drive({{"START", 0}, {"OPCODE", 0}, {"MODS", 0}, {"A", 0}, {"B", 0}});
            unsigned edges = 1;
            while (!rig.out("DONE") && edges < 40) {
                rig.cycle();
                ++edges;
            }
            const uint32_t want = laneValue(in, a, b, 0, true).value;
            const uint32_t y = uint32_t(rig.out("Y"));
            if (!rig.out("DONE") || y != want) {
                std::ostringstream s;
                s << "GpuSlowUnit " << (compact ? "compact" : "gates") << ": " << findOp(in.op)->name << " mods=0x" << std::hex << in.modifiers
                  << " a=0x" << a << " b=0x" << b << ": got 0x" << y << " (DONE " << rig.out("DONE") << " after " << std::dec << edges
                  << " edges), want 0x" << std::hex << want;
                throw std::runtime_error(s.str());
            }
            rig.drive({{"TAKE", 1}});
            rig.cycle();
            rig.drive({{"TAKE", 0}});
            if (rig.out("DONE") || rig.out("BUSY")) throw std::runtime_error("GpuSlowUnit: TAKE did not free the unit");
        }
        std::cout << "GpuSlowUnit " << (compact ? "compact" : "gates") << ": " << operations << " operations\n";
    }
}

void appendGpuTests(std::vector<TestRegistryEntry>& entries) {
    entries.push_back({"GpuIntegerLaneTest", "GpuIntegerLaneTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<CheckCase>("GpuIntegerLaneTest", [] { integerLaneSweep(60); }); }, false});
    entries.push_back({"GpuIntegerLaneScenarioTest", "GpuIntegerLaneTest", RegisteredTestKind::TruthTable,
        {std::string(families::gpuIntegerLane().id())}, "contract", {"simulation", "gpu-scenario"},
        [] { return std::make_unique<circuit::test::ComponentScenarioTest>(integerLaneScenario(), "contract", circuit::strictAllStructural()); },
        true});
    entries.push_back({"GpuFloatLaneTest", "GpuFloatLaneTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<CheckCase>("GpuFloatLaneTest", [] { floatLaneSweep(400); }); }, false});
    entries.push_back({"GpuSlowUnitTest", "GpuSlowUnitTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<CheckCase>("GpuSlowUnitTest", [] { slowUnitSweep(150); }); }, false});
}

} // namespace circuit::gpu_test
