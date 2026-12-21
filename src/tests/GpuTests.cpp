// The GPU hardware's registry tests (Part III stage 8).
#include "tests/GpuTests.hpp"

#include "components/BasicComponent.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/FidelityPresets.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "gpu/GpuAssembler.hpp"
#include "gpu/GpuLaneValue.hpp"
#include "modules/gpu/GpuLanes.hpp"
#include "modules/gpu/GpuCore.hpp"
#include "modules/gpu/GpuSubPartition.hpp"
#include "modules/gpu/GpuSm.hpp"
#include "gpu/GpuReferenceSimulator.hpp"
#include "gpu/Ptx.hpp"
#include "gpu/PtxTranslator.hpp"
#include <bit>
#include <cstdlib>
#include <fstream>
#include "tests/ComponentTestModel.hpp"
#include "tests/SettledSweep.hpp"
#include "tests/TestHelpers.hpp"
#include "tests/AcceleratorTests.hpp"

#include <iostream>
#include <random>
#include <set>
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

using circuit::accelerator::test::Rig;

// A part at one of the levels its tests run: "gates", "compact" (the
// catalog's compact forms) or "block" (the Block preset: each named step
// one part).
std::unique_ptr<Rig> rigAt(const ComponentFamily& family, const std::string& level) {
    if (level == "gates") return std::make_unique<Rig>(family, false);
    if (level == "compact") {
        // Compact children; a part with no compact form of its own (the core)
        // runs its named steps as single parts too, as at Block.
        const auto profile = BuildProfileBuilder("gpu-compact-children")
                                 .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::any()))
                                 .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::contract("block.step")))
                                 .unavailablePolicy(UnavailableFidelityPolicy::UseOnlyAvailableAndRecordException)
                                 .build();
        return std::make_unique<Rig>(std::string(family.id()), profile);
    }
    if (level == "block") return std::make_unique<Rig>(std::string(family.id()), circuit::fidelityPreset("block", builtinComponentCatalog()));
    throw std::invalid_argument("level is gates, compact or block");
}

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

// Rows of a clocked scenario: hidden settled steps (the clock's low halves,
// reset) and shown rows with the outputs they must have.
class Rows {
public:
    circuit::test::ComponentTestSpec spec;
    Rows(const std::string& name, const std::string& contract, const std::string& instance)
        : spec{name, contract, instance, {}, {{"contract", {}, {}, {}}}} {
        for (const auto& p : builtinComponentCatalog().contract(contract).pinsFor({})) widths_[p.name] = p.width;
    }
    void hidden(const std::map<std::string, uint64_t>& inputs) { add("", inputs, {}, false, ""); }
    void row(const std::string& id, const std::map<std::string, uint64_t>& inputs, const std::map<std::string, uint64_t>& outputs,
             const std::string& detail) {
        add(id, inputs, outputs, true, detail);
    }
private:
    void add(const std::string& id, const std::map<std::string, uint64_t>& inputs, const std::map<std::string, uint64_t>& outputs, bool shown,
             const std::string& detail) {
        NamedValues in, out;
        for (const auto& [n, v] : inputs) in[n] = logicBits(widths_.at(n), v);
        for (const auto& [n, v] : outputs) out[n] = logicBits(widths_.at(n), v);
        spec.scenarios[0].actions.push_back({id, circuit::test::CheckpointKind::Settled, in, out, shown, detail});
    }
    std::map<std::string, size_t> widths_;
};

uint32_t bits(float f) { return std::bit_cast<uint32_t>(f); }
std::string shown(uint32_t v) {
    std::ostringstream s;
    s << std::bit_cast<float>(v);
    return s.str();
}

// The FP32 lane: four instructions on consecutive edges, each result four
// edges after its issue.
circuit::test::ComponentTestSpec floatLaneScenario() {
    Rows s("GpuFloatLaneScenarioTest", std::string(families::gpuFloatLane().id()), "GPU_FLOAT_LANE_ROOT");
    std::map<std::string, uint64_t> in{{"CLK", 0}, {"RST", 1}, {"VALID_IN", 0}, {"OPCODE", 0}, {"MODS", 0},
                                       {"A", 0},   {"B", 0},   {"C", 0},        {"PS", 0}};
    s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["RST"] = 0; s.hidden(in);
    struct Case { const char* text; float a, b, c; bool ps; std::string what; };
    const std::vector<Case> cases = {
        {"FFMA R0, R0, R0, R0", 2, 3, 1, true, "FFMA 2 x 3 + 1"},
        {"FADD R0, R0, R0", 1.5f, 0.25f, 0, true, "FADD 1.5 + 0.25"},
        {"FSETP.LT.AND P0, P1, R0, R0, P0", 1, 2, 0, true, "FSETP 1 < 2"},
        {"FMNMX R0, R0, R0, P0", -1, 3, 0, true, "FMNMX min(-1, 3)"},
    };
    const size_t latency = 4;
    for (size_t edge = 0; edge < cases.size() + latency; ++edge) {
        const bool issuing = edge < cases.size();
        if (issuing) {
            const auto& c = cases[edge];
            const Instruction instr = assemble(c.text).instructions.at(0);
            in["OPCODE"] = uint16_t(instr.op);
            in["MODS"] = instr.modifiers;
            in["A"] = bits(c.a); in["B"] = bits(c.b); in["C"] = bits(c.c); in["PS"] = c.ps;
        } else {
            in["OPCODE"] = in["MODS"] = in["A"] = in["B"] = in["C"] = in["PS"] = 0;
        }
        in["VALID_IN"] = issuing;
        s.hidden(in);
        in["CLK"] = 1;
        std::map<std::string, uint64_t> out{{"VALID_OUT", 0}};
        std::string detail = issuing ? "issue " + cases[edge].what : "idle";
        if (edge + 1 >= latency && edge + 1 - latency < cases.size()) {
            const auto& c = cases[edge + 1 - latency];
            const Instruction instr = assemble(c.text).instructions.at(0);
            const LaneResult want = laneValue(instr, bits(c.a), bits(c.b), bits(c.c), c.ps);
            const bool setp = instr.op == Op::FSETP;
            out = {{"VALID_OUT", 1}, {"Y", setp ? 0u : want.value}, {"PD", setp && want.pd}, {"PD2", setp && want.pd2}};
            detail += "; out " + c.what + (setp ? std::string(" = ") + (want.pd ? "true" : "false") : " = " + shown(want.value));
        }
        s.row("edge-" + std::to_string(edge + 1), in, out, detail);
        in["CLK"] = 0;
        s.hidden(in);
    }
    return s.spec;
}

// The slow unit: a division and a square root on Part II's unit (27 edges),
// then two conversions (one edge); each result held until TAKE.
circuit::test::ComponentTestSpec slowUnitScenario() {
    Rows s("GpuSlowUnitScenarioTest", std::string(families::gpuSlowUnit().id()), "GPU_SLOW_UNIT_ROOT");
    std::map<std::string, uint64_t> in{{"CLK", 0}, {"RST", 1}, {"START", 0}, {"TAKE", 0}, {"OPCODE", 0}, {"MODS", 0}, {"A", 0}, {"B", 0}};
    s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["RST"] = 0; s.hidden(in);
    struct Case { const char* id; const char* text; uint32_t a, b; unsigned edges; std::string what; };
    const std::vector<Case> cases = {
        {"fdiv", "FDIV R0, R0, R0", bits(1), bits(3), 27, "1 / 3"},
        {"fsqrt", "FSQRT R0, R0", 0, bits(2), 27, "sqrt 2"},
        {"mufu-rcp", "MUFU.RCP R0, R0", 0, bits(8), 27, "1 / 8"},
        {"i2f", "I2F R0, R0", 0, uint32_t(-7), 1, "-7 to float"},
        {"f2i", "F2I.S32.TRUNC R0, R0", 0, bits(-2.75f), 1, "-2.75 to integer (toward zero)"},
    };
    for (const auto& c : cases) {
        const Instruction instr = assemble(c.text).instructions.at(0);
        const uint32_t want = laneValue(instr, c.a, c.b, 0, true).value;
        in["OPCODE"] = uint16_t(instr.op); in["MODS"] = instr.modifiers; in["A"] = c.a; in["B"] = c.b; in["START"] = 1;
        s.hidden(in);
        in["CLK"] = 1;
        const std::string result = instr.op == Op::F2I ? std::to_string(int32_t(want)) : shown(want);
        if (c.edges == 1) {
            s.row(std::string(c.id) + "-done", in, {{"DONE", 1}, {"Y", want}}, c.what + " = " + result + " after 1 edge");
        } else {
            s.row(std::string(c.id) + "-start", in, {{"BUSY", 1}, {"DONE", 0}}, c.what);
        }
        in["CLK"] = 0; in["START"] = 0; in["OPCODE"] = in["MODS"] = in["A"] = in["B"] = 0;
        s.hidden(in);
        if (c.edges > 1) {
            for (unsigned e = 2; e < c.edges; ++e) { in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; s.hidden(in); }
            in["CLK"] = 1;
            s.row(std::string(c.id) + "-done", in, {{"DONE", 1}, {"Y", want}}, c.what + " = " + result + " after " + std::to_string(c.edges) + " edges");
            in["CLK"] = 0;
            s.hidden(in);
        }
        in["TAKE"] = 1; s.hidden(in); in["CLK"] = 1;
        s.row(std::string(c.id) + "-take", in, {{"DONE", 0}, {"BUSY", 0}}, "TAKE frees the unit");
        in["CLK"] = 0; in["TAKE"] = 0; s.hidden(in);
    }
    return s.spec;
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
    // The same instructions at Block (each named step one part).
    const auto made = rigAt(families::gpuIntegerLane(), "block");
    Rig& rig = *made;
    std::mt19937 again(8);
    size_t checked = 0;
    for (Op op : INTEGER_LANE_OPS) {
        const OpInfo& info = *findOp(op);
        for (unsigned i = 0; i < perOpcode; ++i) {
            Instruction in;
            in.op = op;
            in.modifiers = randomModifiers(info, again);
            const uint32_t a = randomValue(again), b = randomValue(again), c = randomValue(again);
            const bool ps = again() % 2, pq = again() % 2, pr = again() % 2;
            rig.drive({{"OPCODE", uint16_t(op)}, {"MODS", in.modifiers}, {"A", a}, {"B", b}, {"C", c}, {"PS", ps}, {"PQ", pq}, {"PR", pr}});
            for (const auto& [pin, value] : integerLaneExpected(in, a, b, c, ps, pq, pr))
                if (rig.out(pin) != value) {
                    std::ostringstream e;
                    e << "GpuIntegerLane block: " << info.name << " mods=0x" << std::hex << in.modifiers << " a=0x" << a << " b=0x" << b
                      << " c=0x" << c << ": " << pin << " = 0x" << rig.out(pin) << ", want 0x" << value;
                    throw std::runtime_error(e.str());
                }
            ++checked;
        }
    }
    std::cout << "GpuIntegerLane block: " << checked << " instructions equal to the per-lane rule\n";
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
    for (const std::string level : {"gates", "compact", "block"}) {
        const auto made = rigAt(families::gpuFloatLane(), level);
        Rig& rig = *made;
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
                s << "GpuFloatLane " << level << ": " << findOp(d.in.op)->name << " mods=0x" << std::hex
                  << d.in.modifiers << " a=0x" << d.a << " b=0x" << d.b << " c=0x" << d.c << std::dec << " ps=" << d.ps << ": got Y=0x"
                  << std::hex << y << " PD=" << rig.out("PD") << " PD2=" << rig.out("PD2") << ", want 0x" << (setp ? 0u : want.value)
                  << " " << (setp && want.pd) << " " << (setp && want.pd2);
                throw std::runtime_error(s.str());
            }
        }
        std::cout << "GpuFloatLane " << level << ": " << operations << " instructions, latency 4\n";
    }
}

// The slow unit: one operation at a time (START, wait for DONE, TAKE),
// against the per-lane meaning.
void slowUnitSweep(unsigned operations) {
    const Op ops[] = {Op::FDIV, Op::FSQRT, Op::MUFU, Op::I2F, Op::F2I};
    for (const std::string level : {"gates", "compact", "block"}) {
        const auto made = rigAt(families::gpuSlowUnit(), level);
        Rig& rig = *made;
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
                s << "GpuSlowUnit " << level << ": " << findOp(in.op)->name << " mods=0x" << std::hex << in.modifiers
                  << " a=0x" << a << " b=0x" << b << ": got 0x" << y << " (DONE " << rig.out("DONE") << " after " << std::dec << edges
                  << " edges), want 0x" << std::hex << want;
                throw std::runtime_error(s.str());
            }
            rig.drive({{"TAKE", 1}});
            rig.cycle();
            rig.drive({{"TAKE", 0}});
            if (rig.out("DONE") || rig.out("BUSY")) throw std::runtime_error("GpuSlowUnit: TAKE did not free the unit");
        }
        std::cout << "GpuSlowUnit " << level << ": " << operations << " operations\n";
    }
}

// ---- the SIMT core: kernels warp by warp against the reference simulator ----

std::string readText(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

struct Retired {
    uint32_t pc;
    uint64_t exec;
    bool operator==(const Retired&) const = default;
};

// One clock period with time for the core's longest paths to settle.
void tick(circuit::accelerator::test::Rig& rig) {
    for (uint64_t level : {0u, 1u, 0u}) {
        rig.drive({{"CLK", level}});
        rig.sim.advanceAndRecord(rig.now += 9000);
    }
}

using WarpKey = std::pair<uint64_t, unsigned>;

// Constant bank 0 as the reference simulator fills it.
std::vector<uint32_t> constantBank(const KernelLaunch& launch) {
    std::vector<uint32_t> bank(128, 0);
    bank[0] = launch.block.x; bank[1] = launch.block.y; bank[2] = launch.block.z;
    bank[3] = launch.grid.x; bank[4] = launch.grid.y; bank[5] = launch.grid.z;
    bank[CONST_STACK_POINTER / 4] = launch.localBytesPerThread;
    for (size_t i = 0; i * 4 < launch.params.size(); ++i) {
        uint32_t v = 0;
        std::memcpy(&v, launch.params.data() + 4 * i, std::min<size_t>(4, launch.params.size() - 4 * i));
        bank[CONST_PARAMS / 4 + i] = v;
    }
    return bank;
}

// After an instruction's last write-back: the core's warp state view must
// hold, in every executing thread, the values the reference simulator wrote.
uint64_t warpViewChecks = 0;
void checkWarpView(const circuit::accelerator::test::Rig& rig, const Retirement& r, size_t W) {
    ++warpViewChecks;
    const auto view = std::dynamic_pointer_cast<circuit::gpu_hw::GpuWarpStateView>(rig.root);
    require(view != nullptr, "GpuSimtCore has no warp state view");
    const auto s = view->snapshotWarpState();
    require(s.registers.size() == W && s.predicates.size() == W, "GpuSimtCore warp view: wrong thread count");
    size_t k = 0;
    for (size_t lane = 0; lane < W; ++lane) {
        if (!(r.exec >> lane & 1)) continue;
        for (uint8_t x : r.registers) {
            const uint32_t want = r.values.at(k++);
            if (x == 255) continue;
            if (s.registers[lane].at(x) != want) {
                std::ostringstream e;
                e << "GpuSimtCore warp view: pc 0x" << std::hex << r.pc << std::dec << " thread " << lane << " R" << unsigned(x) << " = 0x"
                  << std::hex << s.registers[lane][x] << ", the reference wrote 0x" << want;
                throw std::runtime_error(e.str());
            }
        }
        for (uint8_t p : r.predicates) {
            const uint32_t want = r.values.at(k++);
            if (p >= 7) continue;
            require(uint32_t(s.predicates[lane] >> p & 1) == want, "GpuSimtCore warp view: a predicate differs from the reference");
        }
    }
}

// Runs every warp of the launch on a core, one after another; returns the
// retirements per (block, warp) and the cycles taken. With `reference`, the
// warp state view is checked after every retirement.
uint64_t runOnCore(circuit::accelerator::test::Rig& rig, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& mem,
                   std::map<WarpKey, std::vector<Retired>>& trace, const std::map<WarpKey, std::vector<Retirement>>* reference = nullptr) {
    std::mt19937 rng(5);
    const std::vector<uint32_t> bank = constantBank(launch);
    uint64_t cycles = 0;
    const uint64_t threadsPerBlock = launch.block.count();
    for (uint32_t bz = 0; bz < launch.grid.z; ++bz)
        for (uint32_t by = 0; by < launch.grid.y; ++by)
            for (uint32_t bx = 0; bx < launch.grid.x; ++bx)
                for (uint64_t first = 0; first < threadsPerBlock; first += W) {
                    const uint64_t blockLinear = (uint64_t(bz) * launch.grid.y + by) * launch.grid.x + bx;
                    auto& retired = trace[{blockLinear, unsigned(first / W)}];
                    rig.drive({{"RST", 1}, {"VALID_THREADS", 0}});
                    tick(rig);
                    rig.drive({{"RST", 0}});
                    for (size_t i = 0; i < bank.size(); ++i)
                        if (bank[i] || i < 6) {
                            rig.drive({{"CONST_WE", 1}, {"CONST_ADDR", i}, {"CONST_DATA", bank[i]}});
                            tick(rig);
                        }
                    rig.drive({{"CONST_WE", 0}});
                    std::map<std::string, uint64_t> ids = {{"CTAID_X", bx}, {"CTAID_Y", by}, {"CTAID_Z", bz}};
                    uint64_t valid = 0;
                    for (size_t t = 0; t < W; ++t) {
                        const uint64_t i = first + t;
                        if (i < threadsPerBlock) valid |= uint64_t(1) << t;
                        ids["TID_X_" + std::to_string(t)] = i % launch.block.x;
                        ids["TID_Y_" + std::to_string(t)] = (i / launch.block.x) % launch.block.y;
                        ids["TID_Z_" + std::to_string(t)] = i / (uint64_t(launch.block.x) * launch.block.y);
                    }
                    rig.drive(ids);
                    std::vector<std::vector<uint8_t>> local(W, std::vector<uint8_t>(launch.localBytesPerThread, 0));
                    rig.drive({{"VALID_THREADS", valid}});
                    int waitLeft = -1;
                    for (uint64_t c = 0;; ++c) {
                        if (c > 200000) throw std::runtime_error("GpuSimtCore: no DONE after 200,000 cycles");
                        if (rig.out("ERROR")) {
                            std::ostringstream e;
                            e << "GpuSimtCore: fault at pc 0x" << std::hex << rig.out("INST_ADDR") << ", cause bits 0x" << rig.out("FAULT_CAUSE")
                              << std::dec << ", block " << blockLinear << " warp " << first / W << ", after " << retired.size() << " retirements";
                            throw std::runtime_error(e.str());
                        }
                        if (rig.out("DONE")) break;
                        const uint64_t at = rig.out("INST_ADDR") / 16;
                        Word128 w{};
                        if (at < program.instructions.size()) w = encode(program.instructions[at]);
                        std::map<std::string, uint64_t> in = {{"INST_LO", w.lo}, {"INST_HI", w.hi}, {"MEM_READY", 0}, {"MEM_DATA_IN", 0}};
                        rig.drive(in);
                        if (rig.out("MEM_REQ")) {
                            if (waitLeft < 0) waitLeft = int(rng() % 3);
                            if (waitLeft-- == 0) {
                                waitLeft = -1;
                                static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
                                const unsigned bytes = sizes[rig.out("MEM_SIZE")];
                                const uint32_t addr = uint32_t(rig.out("MEM_ADDR"));
                                const bool isLocal = rig.out("MEM_SPACE") == 1;
                                const unsigned thread = unsigned(rig.out("MEM_THREAD"));
                                uint8_t* p;
                                if (isLocal) {
                                    if (addr + bytes > local[thread].size()) throw std::runtime_error("core: local access out of range");
                                    p = local[thread].data() + addr;
                                } else {
                                    if (uint64_t(addr) + bytes > mem.size()) throw std::runtime_error("core: global access out of range");
                                    p = mem.bytes().data() + addr;
                                }
                                uint32_t data = 0;
                                if (rig.out("MEM_WRITE")) {
                                    const uint32_t v = uint32_t(rig.out("MEM_DATA_OUT"));
                                    std::memcpy(p, &v, bytes);
                                } else {
                                    std::memcpy(&data, p, bytes);
                                }
                                rig.drive({{"MEM_READY", 1}, {"MEM_DATA_IN", data}});
                            }
                        } else {
                            waitLeft = -1;
                        }
                        const bool retiring = rig.out("RETIRE") != 0;
                        if (retiring) retired.push_back({uint32_t(rig.out("RETIRE_PC")), rig.out("RETIRE_EXEC")});
                        tick(rig);
                        ++cycles;
                        if (retiring && reference) {
                            const auto& want = reference->at({blockLinear, unsigned(first / W)});
                            // A different instruction is reported by the trace comparison.
                            const size_t i = retired.size() - 1;
                            if (i < want.size() && want[i].pc == retired[i].pc && want[i].exec == retired[i].exec) checkWarpView(rig, want[i], W);
                        }
                    }
                }
    return cycles;
}

struct CoreKernel {
    std::string file, kernel;
    Dim3 grid, block;
    std::function<void(GlobalMemory&, KernelLaunch&)> setup;
};

void coreKernels(size_t W, size_t L, size_t R, const std::string& level, const std::vector<CoreKernel>& kernels) {
    const auto made = rigAt(families::gpuSimtCore(W, L, R), level);
    Rig& rig = *made;
    const char* filter = std::getenv("GPU_CORE_FILTER"); // e.g. "8:collatz_steps"
    for (const auto& k : kernels) {
        if (filter && std::string(filter) != std::to_string(W) + ":" + k.kernel) continue;
        const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/" + k.file + ".ptx"));
        const auto tk = translate(module.kernel(k.kernel), {Binary::Pascal});
        GlobalMemory base(1 << 16);
        KernelLaunch launch;
        launch.grid = k.grid;
        launch.block = k.block;
        k.setup(base, launch);
        launch.sharedBytes = tk.sharedBytes;
        launch.localBytesPerThread = tk.localBytesPerThread;
        // The reference: same binary, same warp size.
        GlobalMemory reference = base;
        std::map<WarpKey, std::vector<Retired>> want, got;
        std::map<WarpKey, std::vector<Retirement>> wantFull;
        ReferenceOptions o;
        o.warpSize = unsigned(W);
        o.onRetire = [&](const Retirement& r) {
            const uint64_t blockLinear = (uint64_t(r.block[2]) * launch.grid.y + r.block[1]) * launch.grid.x + r.block[0];
            want[{blockLinear, r.warp}].push_back({r.pc, r.exec});
            wantFull[{blockLinear, r.warp}].push_back(r);
        };
        const RunStats rs = runKernel(tk.program, launch, reference, o);
        GlobalMemory onCore = base;
        warpViewChecks = 0;
        const uint64_t cycles = runOnCore(rig, W, tk.program, launch, onCore, got, &wantFull);
        require(onCore.bytes() == reference.bytes(), "GpuSimtCore " + k.kernel + ": GPU memory differs from the reference simulator's");
        require(got == want, "GpuSimtCore " + k.kernel + ": the retired instructions differ from the reference simulator's");
        std::cout << "GpuSimtCore<" << W << "," << L << "," << R << "> " << level << " " << k.kernel << ": "
                  << rs.warpInstructions << " warp instructions, " << cycles << " cycles, " << warpViewChecks << " warp-view checks\n";
    }
}

std::vector<CoreKernel> stageEightKernels(bool small) {
    auto floats = [](GlobalMemory& m, size_t n, uint32_t seed, float scale) {
        std::mt19937 rng(seed);
        std::uniform_real_distribution<float> d(-scale, scale);
        std::vector<float> v(n);
        for (auto& x : v) x = d(rng);
        const uint32_t a = m.allocate(uint32_t(4 * n));
        m.store(a, v);
        return a;
    };
    std::vector<CoreKernel> ks;
    const uint32_t n = small ? 10 : 40;
    ks.push_back({"vector_add", "saxpy", {1, 1, 1}, {n + 2, 1, 1}, [=](GlobalMemory& m, KernelLaunch& l) {
                      const uint32_t x = floats(m, n, 1, 4), y = floats(m, n, 2, 4);
                      l.param(1.5f).param(x).param(y).param(int32_t(n));
                  }});
    ks.push_back({"divergent", "collatz_steps", {1, 1, 1}, {n, 1, 1}, [=](GlobalMemory& m, KernelLaunch& l) {
                      std::vector<int32_t> v(n);
                      for (uint32_t i = 0; i < n; ++i) v[i] = int32_t(i * 7 + 1);
                      const uint32_t a = m.allocate(4 * n);
                      m.store(a, v);
                      l.param(a).param(int32_t(n));
                  }});
    if (small) return ks;
    ks.push_back({"divergent", "if_else", {1, 1, 1}, {n, 1, 1}, [=](GlobalMemory& m, KernelLaunch& l) {
                      std::vector<int32_t> v(n);
                      for (uint32_t i = 0; i < n; ++i) v[i] = int32_t(i * 37) - 400;
                      const uint32_t a = m.allocate(4 * n);
                      m.store(a, v);
                      l.param(a).param(int32_t(n));
                  }});
    ks.push_back({"normalize", "normalize4", {1, 1, 1}, {12, 1, 1}, [=](GlobalMemory& m, KernelLaunch& l) {
                      const uint32_t v = floats(m, 4 * 10, 3, 5);
                      l.param(v).param(int32_t(10));
                  }});
    ks.push_back({"mlp_cnn", "dense", {1, 1, 1}, {8, 1, 1}, [=](GlobalMemory& m, KernelLaunch& l) {
                      const uint32_t W_ = floats(m, 6 * 5, 4, 1), x = floats(m, 5, 5, 1), b = floats(m, 6, 6, 1), y = m.allocate(4 * 6);
                      l.param(W_).param(x).param(b).param(y).param(int32_t(5)).param(int32_t(6)).param(int32_t(1));
                  }});
    ks.push_back({"mlp_cnn", "conv3x3_relu", {1, 1, 1}, {16, 1, 1}, [=](GlobalMemory& m, KernelLaunch& l) {
                      const uint32_t img = floats(m, 5 * 6, 7, 1), k = floats(m, 9 * 2, 8, 1), b = floats(m, 2, 9, 1), out = m.allocate(4 * 2 * 3 * 4);
                      l.param(img).param(int32_t(5)).param(int32_t(6)).param(k).param(b).param(out).param(int32_t(2));
                  }});
    ks.push_back({"stencil", "stencil5", {1, 1, 1}, {12, 1, 1}, [=](GlobalMemory& m, KernelLaunch& l) {
                      const uint32_t in = floats(m, 12, 10, 1), out = m.allocate(4 * 12);
                      l.param(in).param(out).param(int32_t(12)).param(int32_t(2)).param(int32_t(2));
                  }});
    return ks;
}

// The core's recorded scenario (site § 8.3): one warp of four threads runs
// an if/else that splits the warp. The program is gpu_translate's
// Pascal-style output for this PTX body (a branch, not clang's select):
//   if (i < n) { v = x[i]; if (v & 1) v = 3 * v + 1; else v = v >> 1; x[i] = v; }
const char* const IF_ELSE_BRANCH = R"(
        [B------:R-:W-:-:S01] MOV R1, c[0x0][0x28] ;
        [B------:R-:W-:-:S01] MOV R0, c[0x0][0x164] ;
        [B------:R-:W0:-:S01] S2R R2, SR_CTAID.X ;
        [B------:R-:W-:-:S01] MOV R3, c[0x0][0x0] ;
        [B------:R-:W1:-:S03] S2R R4, SR_TID.X ;
        [B01----:R-:W-:-:S05] IMAD R2, R2, R3, R4 ;
        [B------:R-:W-:-:S04] ISETP.GE.AND P0, PT, R2, R0, PT ;
        [B------:R-:W-:-:S01] @P0 EXIT ;
BB1:
        [B------:R-:W-:-:S04] MOV R0, c[0x0][0x160] ;
        [B------:R-:W-:-:S01] IADD3 R0, R0, 0x0, RZ ;
        [B------:R-:W-:-:S04] SHF.L.U32 R2, R2, 0x2, RZ ;
        [B------:R-:W-:-:S04] IADD3 R0, R0, R2, RZ ;
        [B------:R-:W2:-:S01] LDG R2, [R0] ;
        [B--2---:R-:W-:-:S04] LOP3.LUT R3, R2, 0x1, RZ, 0xc0 ;
        [B------:R-:W-:-:S01] ISETP.EQ.U32.AND P0, PT, R3, 0x1, PT ;
        [B------:R-:W-:-:S03] SSY BB4 ;
        [B------:R-:W-:-:S01] @P0 BRA BB3 ;
BB2:
        [B------:R-:W-:-:S01] SHF.R.S32.HI R5, RZ, 0x1, R2 ;
        [B------:R-:W-:-:S03] SYNC ;
BB3:
        [B------:R-:W-:-:S04] MOV R3, 0x1 ;
        [B------:R-:W-:-:S01] IMAD R5, R2, 0x3, R3 ;
        [B------:R-:W-:-:S04] SYNC ;
BB4:
        [B------:R-:W-:-:S01] STG [R0], R5 ;
        [B------:R-:W-:-:S01] EXIT ;
)";

std::string threadList(uint64_t mask, size_t W) {
    std::string out;
    for (size_t t = 0; t < W; ++t)
        if (mask >> t & 1) out += (out.empty() ? "" : ",") + std::to_string(t);
    return out.empty() ? "none" : out;
}

// Recorded on the compact core with a memory that answers in the same
// cycle; every retirement is checked against the reference simulator while
// recording and becomes a checkpoint. The replay (any fidelity) must
// reproduce those outputs.
circuit::test::ComponentTestSpec coreScenario() {
    constexpr size_t W = 4;
    const std::string contract = std::string(families::gpuSimtCore(4, 2, 16).id());
    const Program program = assemble(IF_ELSE_BRANCH);
    GlobalMemory base(1 << 14);
    const std::vector<int32_t> values{7, 10, 3, 8};
    const uint32_t x = base.allocate(4 * values.size());
    base.store(x, values);
    KernelLaunch launch;
    launch.grid = {1, 1, 1};
    launch.block = {uint32_t(W), 1, 1};
    launch.param(x).param(int32_t(values.size()));
    std::vector<Retirement> want;
    {
        GlobalMemory reference = base;
        ReferenceOptions o;
        o.warpSize = unsigned(W);
        o.onRetire = [&](const Retirement& r) { want.push_back(r); };
        runKernel(program, launch, reference, o);
    }

    circuit::test::ComponentTestSpec spec{"GpuSimtCoreScenarioTest", contract, "GPU_SIMT_CORE_ROOT", {}, {{"contract", {}, {}, {}}}};
    spec.scenarios[0].limits.max_events_per_action = 50'000'000;
    std::map<std::string, size_t> widths;
    circuit::test::NamedValues state;
    for (const auto& pin : builtinComponentCatalog().contract(contract).pinsFor({})) {
        widths[pin.name] = pin.width;
        if (pin.direction == PinType::INPUT) state[pin.name] = logicBits(pin.width, 0);
    }
    auto& actions = spec.scenarios[0].actions;
    const auto made = rigAt(families::gpuSimtCore(4, 2, 16), "compact");
    Rig& rig = *made;
    // Every input change is one settled action, driven on the recording rig too.
    const auto drive = [&](const std::map<std::string, uint64_t>& changes) {
        for (const auto& [n, v] : changes) state[n] = logicBits(widths.at(n), v);
        actions.push_back({"", circuit::test::CheckpointKind::Settled, state, {}, false, ""});
        rig.drive(changes);
    };
    const auto show = [&](const std::string& id, const std::map<std::string, uint64_t>& expected, const std::string& detail) {
        auto& a = actions.back();
        a.checkpoint_id = id;
        a.emit_checkpoint = true;
        a.detail = detail;
        for (const auto& [n, v] : expected) a.expected_outputs[n] = logicBits(widths.at(n), v);
    };
    const auto edge = [&] {
        drive({{"CLK", 1}});
        drive({{"CLK", 0}});
    };
    drive({{"RST", 1}});
    show("reset", {{"DONE", 0}, {"ERROR", 0}, {"RETIRE", 0}}, "reset: no warp, an empty stack");
    edge();
    drive({{"RST", 0}});
    const auto bank = constantBank(launch);
    for (size_t i = 0; i < bank.size(); ++i)
        if (bank[i] || i < 6) {
            drive({{"CONST_WE", 1}, {"CONST_ADDR", i}, {"CONST_DATA", bank[i]}});
            edge();
        }
    std::map<std::string, uint64_t> ids{{"CONST_WE", 0}, {"CTAID_X", 0}, {"CTAID_Y", 0}, {"CTAID_Z", 0}};
    for (size_t t = 0; t < W; ++t) ids["TID_X_" + std::to_string(t)] = t;
    drive(ids);
    show("launch", {{"DONE", 0}}, "constant bank 0 holds the launch: block size 4, x at 0x" + [&] {
        std::ostringstream h; h << std::hex << x; return h.str(); }() + ", n = 4; thread numbers 0-3");
    drive({{"VALID_THREADS", (1u << W) - 1}});
    GlobalMemory memory = base;
    size_t retired = 0;
    for (unsigned cycle = 0; cycle < 2000; ++cycle) {
        require(!rig.out("ERROR"), "core scenario: the core faulted");
        if (rig.out("DONE")) {
            require(retired == want.size(), "core scenario: DONE before every instruction retired");
            show("done", {{"DONE", 1}, {"ERROR", 0}}, "every thread has exited: x = " + [&] {
                std::string v; for (int32_t e : memory.load<int32_t>(x, values.size())) v += (v.empty() ? "" : ", ") + std::to_string(e);
                return v; }());
            break;
        }
        const uint64_t at = rig.out("INST_ADDR") / 16;
        const Word128 w = at < program.instructions.size() ? encode(program.instructions[at]) : Word128{};
        drive({{"INST_LO", w.lo}, {"INST_HI", w.hi}, {"MEM_READY", 0}, {"MEM_DATA_IN", 0}});
        if (rig.out("MEM_REQ")) {
            static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
            const unsigned bytes = sizes[rig.out("MEM_SIZE")];
            const uint32_t address = uint32_t(rig.out("MEM_ADDR"));
            require(rig.out("MEM_SPACE") == 0 && uint64_t(address) + bytes <= memory.size(), "core scenario: unexpected memory access");
            uint32_t data = 0;
            if (rig.out("MEM_WRITE")) {
                const uint32_t v = uint32_t(rig.out("MEM_DATA_OUT"));
                memory.write(address, &v, bytes);
            } else {
                memory.read(address, &data, bytes);
            }
            drive({{"MEM_READY", 1}, {"MEM_DATA_IN", data}});
        }
        if (rig.out("RETIRE")) {
            require(retired < want.size(), "core scenario: more retirements than the reference");
            const Retirement& r = want[retired];
            const uint32_t pc = uint32_t(rig.out("RETIRE_PC"));
            const uint64_t exec = rig.out("RETIRE_EXEC");
            require(pc == r.pc && exec == r.exec, "core scenario: retirement differs from the reference at pc " + std::to_string(pc));
            ++retired;
            std::string text = disassemble(program.instructions[pc / 16], pc);
            text = text.substr(text.find(']') + 2);
            while (!text.empty() && (text.back() == ' ' || text.back() == ';')) text.pop_back();
            std::ostringstream id;
            id << "retire-" << retired;
            show(id.str(), {{"RETIRE", 1}, {"RETIRE_PC", pc}, {"RETIRE_EXEC", exec}},
                 text + " (threads " + threadList(exec, W) + ")");
        }
        edge();
    }
    require(retired == want.size(), "core scenario: the warp did not finish");
    return spec;
}


// ---- stage 9: the sub-partition ----

// An atomic as the reference simulator does it (U32 and S32; op 0 ADD ... 8 EXCH).
uint32_t atomicApply(unsigned op, bool isSigned, uint32_t old, uint32_t v) {
    switch (op) {
    case 0: return old + v;
    case 1: return isSigned ? uint32_t(std::min(int32_t(old), int32_t(v))) : std::min(old, v);
    case 2: return isSigned ? uint32_t(std::max(int32_t(old), int32_t(v))) : std::max(old, v);
    case 3: return old >= v ? 0 : old + 1;
    case 4: return (old == 0 || old > v) ? v : old - 1;
    case 5: return old & v;
    case 6: return old | v;
    case 7: return old ^ v;
    default: return v;
    }
}

// Every warp's registers and predicates at the end of a block: the last
// values the reference simulator wrote.
void checkFinalState(const Rig& rig, size_t N, size_t W, uint64_t blockLinear, const std::map<WarpKey, std::vector<Retirement>>& reference) {
    const auto view = std::dynamic_pointer_cast<circuit::gpu_hw::GpuWarpStateView>(rig.root);
    require(view != nullptr && view->warpCount() == N, "GpuSubPartition: no warp state view for every warp");
    for (size_t w = 0; w < N; ++w) {
        const auto it = reference.find({blockLinear, unsigned(w)});
        if (it == reference.end()) continue;
        std::map<std::pair<size_t, unsigned>, uint32_t> regs, preds;
        for (const auto& r : it->second) {
            size_t k = 0;
            // The word an atomic returns depends on the order in which warps
            // reach the word, which the hardware does not share with the
            // reference: such a register is not compared (memory is).
            const bool orderDependent = r.op == Op::ATOMS || r.op == Op::ATOMG;
            for (size_t lane = 0; lane < W; ++lane) {
                if (!(r.exec >> lane & 1)) continue;
                for (uint8_t x : r.registers) {
                    const uint32_t v = r.values.at(k++);
                    if (x == 255) continue;
                    if (orderDependent) regs.erase({lane, x});
                    else regs[{lane, x}] = v;
                }
                for (uint8_t p : r.predicates) {
                    const uint32_t v = r.values.at(k++);
                    if (p < 7) preds[{lane, p}] = v;
                }
            }
        }
        const auto s = view->snapshotWarpState(w);
        for (const auto& [at, want] : regs)
            if (s.registers.at(at.first).at(at.second) != want) {
                std::ostringstream e;
                e << "GpuSubPartition: block " << blockLinear << " warp " << w << " thread " << at.first << " R" << at.second << " = 0x" << std::hex
                  << s.registers[at.first][at.second] << " at the end, the reference wrote 0x" << want;
                throw std::runtime_error(e.str());
            }
        for (const auto& [at, want] : preds)
            require(uint32_t(s.predicates.at(at.first) >> at.second & 1) == want, "GpuSubPartition: a final predicate differs from the reference");
    }
}

struct SubPartitionRun {
    uint64_t cycles = 0, dispatches = 0, requests = 0, fetches = 0;
};

// Runs a launch's blocks one after another on a sub-partition; records the
// dispatches per (block, warp). The test memory takes one request per cycle
// and answers it `latency` cycles after taking it; with a negative latency it
// refuses requests at random and answers after 0-3 cycles, so answers
// overtake each other. Accesses take effect when a request is taken.
SubPartitionRun runOnSubPartition(Rig& rig, size_t N, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& mem,
                                  std::map<WarpKey, std::vector<Retired>>& trace, int latency,
                                  const std::map<WarpKey, std::vector<Retirement>>* reference) {
    std::mt19937 rng(5);
    const std::vector<uint32_t> bank = constantBank(launch);
    const uint64_t threadsPerBlock = launch.block.count();
    require(threadsPerBlock <= N * W, "GpuSubPartition: the block is larger than the sub-partition");
    SubPartitionRun run;
    for (uint32_t bz = 0; bz < launch.grid.z; ++bz)
        for (uint32_t by = 0; by < launch.grid.y; ++by)
            for (uint32_t bx = 0; bx < launch.grid.x; ++bx) {
                const uint64_t blockLinear = (uint64_t(bz) * launch.grid.y + by) * launch.grid.x + bx;
                rig.drive({{"RST", 1}, {"LAUNCH", 0}, {"REQ_READY", 0}, {"RSP_VALID", 0}, {"BAR_LOCAL", 1}, {"BAR_GO", 0}, {"SP_INDEX", 0}, {"SP_SHIFT", 0}});
                tick(rig);
                rig.drive({{"RST", 0}});
                for (size_t i = 0; i < bank.size(); ++i)
                    if (bank[i] || i < 6) {
                        rig.drive({{"CONST_WE", 1}, {"CONST_ADDR", i}, {"CONST_DATA", bank[i]}});
                        tick(rig);
                    }
                rig.drive({{"CONST_WE", 0}, {"CTAID_X", bx}, {"CTAID_Y", by}, {"CTAID_Z", bz}, {"LAUNCH", 1}});
                tick(rig);
                rig.drive({{"LAUNCH", 0}});
                std::vector<std::vector<uint8_t>> local(threadsPerBlock, std::vector<uint8_t>(launch.localBytesPerThread, 0));
                struct Pending {
                    uint64_t due;
                    uint32_t tag, data;
                };
                std::vector<Pending> pending;
                std::set<uint32_t> inFlight;
                for (uint64_t c = 0;; ++c) {
                    if (c > 400000) throw std::runtime_error("GpuSubPartition: no DONE after 400,000 cycles");
                    if (rig.out("ERROR")) {
                        std::ostringstream e;
                        e << "GpuSubPartition: fault, cause bits 0x" << std::hex << rig.out("FAULT_CAUSE") << std::dec << ", block " << blockLinear
                          << ", after " << run.dispatches << " dispatches";
                        throw std::runtime_error(e.str());
                    }
                    if (rig.out("DONE")) {
                        require(pending.empty() && inFlight.empty(), "GpuSubPartition: DONE with requests unanswered");
                        break;
                    }
                    const uint64_t at = rig.out("INST_ADDR") / 16;
                    Word128 w{};
                    if (at < program.instructions.size()) w = encode(program.instructions[at]);
                    const bool ready = latency >= 0 || rng() % 4 != 0;
                    int offer = -1;
                    for (size_t i = 0; i < pending.size(); ++i)
                        if (pending[i].due <= c && (offer < 0 || pending[i].due < pending[size_t(offer)].due)) offer = int(i);
                    std::map<std::string, uint64_t> in{{"INST_LO", w.lo}, {"INST_HI", w.hi}, {"REQ_READY", ready ? 1 : 0}, {"RSP_VALID", 0},
                                                       {"RSP_TAG", 0}, {"RSP_DATA", 0}};
                    if (offer >= 0) {
                        in["RSP_VALID"] = 1;
                        in["RSP_TAG"] = pending[size_t(offer)].tag;
                        in["RSP_DATA"] = pending[size_t(offer)].data;
                    }
                    rig.drive(in);
                    if (rig.out("FETCH")) ++run.fetches;
                    const bool answered = offer >= 0 && rig.out("RSP_READY");
                    if (rig.out("REQ_VALID") && ready) {
                        ++run.requests;
                        const uint32_t tag = uint32_t(rig.out("REQ_TAG"));
                        require(!inFlight.count(tag), "GpuSubPartition: a tag reused while in flight");
                        inFlight.insert(tag);
                        static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
                        const unsigned bytes = sizes[rig.out("REQ_SIZE")];
                        const uint32_t addr = uint32_t(rig.out("REQ_ADDR"));
                        const bool isLocal = rig.out("REQ_SPACE") == 1;
                        const size_t thread = size_t(rig.out("REQ_THREAD"));
                        uint8_t* p;
                        if (isLocal) {
                            require(thread < local.size() && addr + bytes <= local[thread].size(), "sub-partition: local access out of range");
                            p = local[thread].data() + addr;
                        } else {
                            require(uint64_t(addr) + bytes <= mem.size(), "sub-partition: global access out of range");
                            p = mem.bytes().data() + addr;
                        }
                        uint32_t data = 0;
                        const uint64_t atom = rig.out("REQ_ATOM");
                        if (atom >> 4 & 1) {
                            std::memcpy(&data, p, 4);
                            const uint32_t v = atomicApply(unsigned(atom & 15), (atom >> 5 & 1) != 0, data, uint32_t(rig.out("REQ_DATA")));
                            std::memcpy(p, &v, 4);
                        } else if (rig.out("REQ_WRITE")) {
                            const uint32_t v = uint32_t(rig.out("REQ_DATA"));
                            std::memcpy(p, &v, bytes);
                        } else {
                            std::memcpy(&data, p, bytes);
                        }
                        const uint64_t wait = latency < 0 ? rng() % 4 : uint64_t(latency);
                        pending.push_back({c + 1 + wait, tag, data});
                    }
                    if (answered) {
                        inFlight.erase(pending[size_t(offer)].tag);
                        pending.erase(pending.begin() + offer);
                    }
                    if (rig.out("DISPATCH")) {
                        trace[{blockLinear, unsigned(rig.out("DISPATCH_WARP"))}].push_back({uint32_t(rig.out("DISPATCH_PC")), rig.out("DISPATCH_EXEC")});
                        ++run.dispatches;
                    }
                    tick(rig);
                    ++run.cycles;
                }
                if (reference) checkFinalState(rig, N, W, blockLinear, *reference);
            }
    return run;
}

// The first input of the unit that one of `outputs` depends on through
// parts that are not registers (every part is taken to depend on all its
// inputs, a stricter test than the gates need), or "" if none.
std::string combinationalSource(const std::shared_ptr<IOComponent>& root, const std::vector<std::string>& outputs, size_t& walked) {
    std::set<const Component*> seen;
    for (const auto& name : outputs) {
        std::vector<std::shared_ptr<PinBase>> todo{root->getOutputPinDynamic(name)};
        while (!todo.empty()) {
            const auto pin = todo.back();
            todo.pop_back();
            const auto wire = pin->getOwner() == root ? pin->getInternalWireBase() : pin->getExternalWireBase();
            if (!wire) continue;
            const auto source = wire->getSourcePinBase();
            if (!source) continue;
            const auto owner = source->getOwner();
            if (owner == root) return name + " <- " + source->getName();
            if (std::string(owner->getTypeName()).rfind("Register<", 0) == 0) continue;
            if (!seen.insert(owner.get()).second) continue;
            ++walked;
            const auto part = std::dynamic_pointer_cast<IOComponent>(owner);
            if (!part) continue;
            for (const auto& [n, in] : part->getAllInputPins()) todo.push_back(in);
        }
    }
    return "";
}

// The register rule (the memory-protocol record): no output of the data
// port depends on any input of the unit except through a register. The
// walk is first shown to find a known path: the stage-8 core's RETIRE
// depends on MEM_READY in the same cycle.
void registerRule(const ComponentFamily& family, const std::string& level) {
    {
        const auto core = rigAt(families::gpuSimtCore(4, 2, 16), level);
        size_t walked = 0;
        const auto found = combinationalSource(core->root, {"RETIRE"}, walked);
        require(!found.empty(), "register rule: the walk does not find the stage-8 core's RETIRE <- input path");
        std::cout << "register rule, the walk's own check: GpuSimtCore " << found << " (" << walked << " parts walked)\n";
    }
    const auto made = rigAt(family, level);
    size_t walked = 0;
    const auto found = combinationalSource(made->root, {"REQ_VALID", "REQ_TAG", "REQ_WRITE", "REQ_ADDR", "REQ_DATA", "REQ_SIZE", "REQ_SPACE",
                                                        "REQ_THREAD", "RSP_READY"},
                                           walked);
    require(found.empty(), "register rule: " + found + " through no register");
    std::cout << "register rule, " << family.id() << " " << level << ": the data port's outputs come from registers (" << walked
              << " parts walked)\n";
}

// Stage 8's kernels in blocks of at most `blockThreads` threads.
std::vector<CoreKernel> inBlocksOf(std::vector<CoreKernel> kernels, uint32_t blockThreads) {
    for (auto& k : kernels) {
        const uint32_t total = k.block.x;
        k.block.x = std::min(total, blockThreads);
        k.grid.x = (total + k.block.x - 1) / k.block.x;
    }
    return kernels;
}

// BAR.SYNC across warps, with no shared memory: each thread writes
// x[tid] = 3 tid + 1, waits at the barrier, then copies its neighbour's
// x[(tid + 1) % blockDim] to y[tid] (a value another warp wrote).
const char* const BARRIER_NEIGHBOUR = R"(
        [B------:R-:W0:-:S06] S2R R4, SR_TID.X ;
        [B------:R-:W-:-:S06] MOV R0, c[0x0][0x160] ;
        [B------:R-:W-:-:S06] MOV R6, 0x1 ;
        [B0-----:R-:W-:-:S06] SHF.L.U32 R2, R4, 0x2, RZ ;
        [B------:R-:W-:-:S06] IADD3 R3, R0, R2, RZ ;
        [B------:R-:W-:-:S06] IMAD R5, R4, 0x3, R6 ;
        [B------:R-:W-:-:S06] STG [R3], R5 ;
        [B------:R-:W-:-:S06] BAR.SYNC 0x0 ;
        [B------:R-:W-:-:S06] MOV R7, c[0x0][0x0] ;
        [B------:R-:W-:-:S06] IADD3 R8, R4, 0x1, RZ ;
        [B------:R-:W-:-:S06] ISETP.GE.AND P0, PT, R8, R7, PT ;
        [B------:R-:W-:-:S06] @P0 MOV R8, RZ ;
        [B------:R-:W-:-:S06] SHF.L.U32 R8, R8, 0x2, RZ ;
        [B------:R-:W-:-:S06] IADD3 R8, R0, R8, RZ ;
        [B------:R-:W2:-:S06] LDG R9, [R8] ;
        [B------:R-:W-:-:S06] MOV R10, c[0x0][0x164] ;
        [B------:R-:W-:-:S06] IADD3 R10, R10, R2, RZ ;
        [B--2---:R-:W-:-:S06] STG [R10], R9 ;
        [B------:R-:W-:-:S06] EXIT ;
)";

struct SubPartitionCase {
    std::string name;
    Program program;
    KernelLaunch launch;
    GlobalMemory memory{1 << 16};
};

std::vector<SubPartitionCase> subPartitionCases(size_t N, size_t W, bool small) {
    std::vector<SubPartitionCase> cases;
    for (const auto& k : inBlocksOf(stageEightKernels(small), uint32_t(N * W))) {
        const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/" + k.file + ".ptx"));
        const auto tk = translate(module.kernel(k.kernel), {Binary::Pascal});
        SubPartitionCase c;
        c.name = k.kernel;
        c.program = tk.program;
        c.launch.grid = k.grid;
        c.launch.block = k.block;
        k.setup(c.memory, c.launch);
        c.launch.sharedBytes = tk.sharedBytes;
        c.launch.localBytesPerThread = tk.localBytesPerThread;
        cases.push_back(std::move(c));
    }
    SubPartitionCase bar;
    bar.name = "barrier_neighbour";
    bar.program = assemble(BARRIER_NEIGHBOUR);
    bar.launch.grid = {2, 1, 1};
    bar.launch.block = {uint32_t(N * W), 1, 1};
    const uint32_t x = bar.memory.allocate(uint32_t(4 * N * W)), y = bar.memory.allocate(uint32_t(4 * N * W));
    bar.launch.param(x).param(y);
    cases.push_back(std::move(bar));
    return cases;
}

void subPartitionKernels(size_t N, size_t W, size_t L, size_t R, size_t T, const std::string& level, bool small) {
    const auto made = rigAt(families::gpuSubPartition(N, W, L, R, T), level);
    Rig& rig = *made;
    const char* filter = std::getenv("GPU_CORE_FILTER"); // e.g. "saxpy"
    for (auto& c : subPartitionCases(N, W, small)) {
        if (filter && std::string(filter) != c.name) continue;
        GlobalMemory reference = c.memory;
        std::map<WarpKey, std::vector<Retired>> want, got;
        std::map<WarpKey, std::vector<Retirement>> wantFull;
        ReferenceOptions o;
        o.warpSize = unsigned(W);
        o.onRetire = [&](const Retirement& r) {
            const uint64_t blockLinear = (uint64_t(r.block[2]) * c.launch.grid.y + r.block[1]) * c.launch.grid.x + r.block[0];
            want[{blockLinear, r.warp}].push_back({r.pc, r.exec});
            wantFull[{blockLinear, r.warp}].push_back(r);
        };
        const RunStats rs = runKernel(c.program, c.launch, reference, o);
        GlobalMemory onUnit = c.memory;
        const auto run = runOnSubPartition(rig, N, W, c.program, c.launch, onUnit, got, -1, &wantFull);
        require(onUnit.bytes() == reference.bytes(), "GpuSubPartition " + c.name + ": GPU memory differs from the reference simulator's");
        if (got != want) {
            for (const auto& [key, list] : want) {
                const auto& mine = got[key];
                for (size_t i = 0; i < std::max(list.size(), mine.size()); ++i)
                    if (i >= list.size() || i >= mine.size() || !(list[i] == mine[i])) {
                        std::ostringstream e;
                        e << "GpuSubPartition " << c.name << ": block " << key.first << " warp " << key.second << " dispatch " << i << " differs";
                        if (i < list.size()) e << "; reference pc 0x" << std::hex << list[i].pc << " exec 0x" << list[i].exec;
                        if (i < mine.size()) e << "; unit pc 0x" << std::hex << mine[i].pc << " exec 0x" << mine[i].exec;
                        throw std::runtime_error(e.str());
                    }
            }
            throw std::runtime_error("GpuSubPartition " + c.name + ": a warp ran that the reference did not");
        }
        std::cout << "GpuSubPartition<" << N << "," << W << "," << L << "," << R << "," << T << "> " << level << " " << c.name << ": "
                  << rs.warpInstructions << " warp instructions, " << run.cycles << " cycles, " << run.requests << " memory requests\n";
    }
}


// Stage 11's tensor unit: wmma_gemm (D = A x B + C, n x n, one warp of 32
// per 16 x 16 tile), with FP16 values of moderate size.
SubPartitionCase wmmaCase(uint32_t n) {
    const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/wmma_gemm.ptx"));
    const auto tk = translate(module.kernel("wmma_gemm"), {Binary::Pascal});
    require(tk.registers <= 32, "wmma_gemm needs more than 32 registers");
    SubPartitionCase c;
    c.name = "wmma_gemm";
    c.program = tk.program;
    std::mt19937 rng(3);
    std::vector<uint16_t> A(n * n), B(n * n);
    for (auto* m : {&A, &B})
        for (auto& v : *m) v = uint16_t((rng() & 1) << 15 | (12 + rng() % 6) << 10 | (rng() & 0x3ff));
    std::vector<float> C(n * n);
    std::uniform_real_distribution<float> d(-2, 2);
    for (auto& v : C) v = d(rng);
    const uint32_t pa = c.memory.allocate(n * n * 2), pb = c.memory.allocate(n * n * 2), pc = c.memory.allocate(n * n * 4),
                   pd = c.memory.allocate(n * n * 4);
    c.memory.write(pa, A.data(), n * n * 2);
    c.memory.write(pb, B.data(), n * n * 2);
    c.memory.write(pc, C.data(), n * n * 4);
    c.launch.grid = {n / 16, n / 16, 1};
    c.launch.block = {32, 1, 1};
    c.launch.param(pa).param(pb).param(pc).param(pd).param(n);
    return c;
}

// The reference simulator's dispatches per warp for a case, at warp size W.
struct ReferenceRun {
    std::map<WarpKey, std::vector<Retired>> want;
    std::map<WarpKey, std::vector<Retirement>> full;
    GlobalMemory memory{1};
    RunStats stats;
};
ReferenceRun referenceRun(const SubPartitionCase& c, size_t W) {
    ReferenceRun r;
    r.memory = c.memory;
    ReferenceOptions o;
    o.warpSize = unsigned(W);
    o.onRetire = [&](const Retirement& x) {
        const uint64_t blockLinear = (uint64_t(x.block[2]) * c.launch.grid.y + x.block[1]) * c.launch.grid.x + x.block[0];
        r.want[{blockLinear, x.warp}].push_back({x.pc, x.exec});
        r.full[{blockLinear, x.warp}].push_back(x);
    };
    r.stats = runKernel(c.program, c.launch, r.memory, o);
    return r;
}

// wmma_gemm on the 32-thread sub-partition against the reference simulator:
// every warp's dispatches and GPU memory.
void tensorKernels(const std::string& level, uint32_t n) {
    const size_t N = 2, W = 32, L = 16, R = 32, T = 4;
    const auto made = rigAt(families::gpuSubPartition(N, W, L, R, T), level);
    const auto c = wmmaCase(n);
    const auto ref = referenceRun(c, W);
    GlobalMemory onUnit = c.memory;
    std::map<WarpKey, std::vector<Retired>> got;
    const auto run = runOnSubPartition(*made, N, W, c.program, c.launch, onUnit, got, -1, &ref.full);
    require(onUnit.bytes() == ref.memory.bytes(), "GpuTensorTest wmma_gemm: GPU memory differs from the reference simulator's");
    require(got == ref.want, "GpuTensorTest wmma_gemm: the dispatches differ from the reference simulator's");
    std::cout << "GpuSubPartition<" << N << "," << W << "," << L << "," << R << "," << T << "> " << level << " wmma_gemm (" << n << " x " << n
              << "): " << ref.stats.warpInstructions << " warp instructions, " << run.cycles << " cycles, " << run.requests << " memory requests\n";
}

// Latency hiding (stage 9's measurement): 64 threads of one kernel, in
// blocks of 1, 2, 4 or 8 warps of 8, on the (8, 8, 4, 32) sub-partition with
// compact children; memory answers each request after `latency` cycles.
// Every run's GPU memory is checked against the reference simulator.
void latencyHidingTable() {
    const size_t N = 8, W = 8, L = 4, R = 32;
    auto floats = [](GlobalMemory& m, size_t n, uint32_t seed) {
        std::mt19937 rng(seed);
        std::uniform_real_distribution<float> d(-4, 4);
        std::vector<float> v(n);
        for (auto& x : v) x = d(rng);
        const uint32_t a = m.allocate(uint32_t(4 * n));
        m.store(a, v);
        return a;
    };
    struct Row {
        std::string file, kernel, what;
        size_t tags;
        std::vector<int> latencies;
        std::function<void(GlobalMemory&, KernelLaunch&)> setup;
    };
    const uint32_t T = 64;
    auto saxpy = [&](GlobalMemory& m, KernelLaunch& l) {
        const uint32_t x = floats(m, T, 1), y = floats(m, T, 2);
        l.param(1.5f).param(x).param(y).param(int32_t(T));
    };
    auto conv = [&](GlobalMemory& m, KernelLaunch& l) {
        const uint32_t img = floats(m, 6 * 10, 7), k = floats(m, 9 * 2, 8), b = floats(m, 2, 9), out = m.allocate(4 * 2 * 4 * 8);
        l.param(img).param(int32_t(6)).param(int32_t(10)).param(k).param(b).param(out).param(int32_t(2));
    };
    auto collatz = [&](GlobalMemory& m, KernelLaunch& l) {
        std::vector<int32_t> v(T);
        for (uint32_t i = 0; i < T; ++i) v[i] = int32_t(i % 9 + 3);
        const uint32_t a = m.allocate(4 * T);
        m.store(a, v);
        l.param(a).param(int32_t(T));
    };
    const std::vector<Row> rows = {
        {"vector_add", "saxpy", "memory-bound", 1, {20}, saxpy},
        {"vector_add", "saxpy", "memory-bound", 4, {20, 100}, saxpy},
        {"vector_add", "saxpy", "memory-bound", 16, {1, 20, 100}, saxpy},
        {"mlp_cnn", "conv3x3_relu", "mixed", 16, {20, 100}, conv},
        {"divergent", "collatz_steps", "arithmetic", 16, {100}, collatz},
    };
    const char* filter = std::getenv("GPU_CORE_FILTER");
    std::cout << "tags | kernel | kind | latency | warps per block | cycles | dispatches | requests\n";
    std::map<size_t, std::unique_ptr<Rig>> rigs;
    for (const auto& k : rows) {
        if (filter && std::string(filter) != k.kernel) continue;
        auto& made = rigs[k.tags];
        if (!made) made = rigAt(families::gpuSubPartition(N, W, L, R, k.tags), "compact");
        Rig& rig = *made;
        const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/" + k.file + ".ptx"));
        const auto tk = translate(module.kernel(k.kernel), {Binary::Pascal});
        for (int latency : k.latencies)
            for (uint32_t warps : {1u, 2u, 4u, 8u}) {
                GlobalMemory base(1 << 16);
                KernelLaunch launch;
                launch.block = {uint32_t(W) * warps, 1, 1};
                launch.grid = {T / launch.block.x, 1, 1};
                k.setup(base, launch);
                launch.localBytesPerThread = tk.localBytesPerThread;
                GlobalMemory reference = base;
                ReferenceOptions o;
                o.warpSize = unsigned(W);
                runKernel(tk.program, launch, reference, o);
                GlobalMemory onUnit = base;
                std::map<WarpKey, std::vector<Retired>> got;
                const auto run = runOnSubPartition(rig, N, W, tk.program, launch, onUnit, got, latency, nullptr);
                require(onUnit.bytes() == reference.bytes(), "latency hiding " + k.kernel + ": GPU memory differs from the reference simulator's");
                std::cout << k.tags << " | " << k.kernel << " | " << k.what << " | " << latency << " | " << warps << " | " << run.cycles << " | "
                          << run.dispatches << " | " << run.requests << std::endl;
            }
    }
}


// ---- stage 10: the SM (one sub-partition, shared memory, L1) ----

struct SmRun {
    uint64_t cycles = 0, dispatches = 0, requests = 0, fills = 0, hits = 0, misses = 0;
};

// As runOnSubPartition, with the memory behind the SM's L1: it takes one
// request per cycle (refusing at random when `latency` is negative), answers
// a line fill with its 8 words in order and any other request with one
// answer, each `latency` cycles after taking it (0-3 at random when
// negative, so answers overtake each other).
SmRun runOnSm(Rig& rig, size_t SP, size_t N, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& mem,
              std::map<WarpKey, std::vector<Retired>>& trace, int latency, const std::map<WarpKey, std::vector<Retirement>>* reference) {
    std::mt19937 rng(5);
    const std::vector<uint32_t> bank = constantBank(launch);
    const uint64_t threadsPerBlock = launch.block.count();
    require(threadsPerBlock <= SP * N * W, "GpuSm: the block is larger than the SM");
    require(launch.sharedBytes <= (SP > 1 ? 2048u : 1024u), "GpuSm: the block needs more shared memory than the SM has");
    SmRun run;
    for (uint32_t bz = 0; bz < launch.grid.z; ++bz)
        for (uint32_t by = 0; by < launch.grid.y; ++by)
            for (uint32_t bx = 0; bx < launch.grid.x; ++bx) {
                const uint64_t blockLinear = (uint64_t(bz) * launch.grid.y + by) * launch.grid.x + bx;
                rig.drive({{"RST", 1}, {"LAUNCH", 0}, {"MREQ_READY", 0}, {"MRSP_VALID", 0}});
                tick(rig);
                rig.drive({{"RST", 0}});
                for (size_t i = 0; i < bank.size(); ++i)
                    if (bank[i] || i < 6) {
                        rig.drive({{"CONST_WE", 1}, {"CONST_ADDR", i}, {"CONST_DATA", bank[i]}});
                        tick(rig);
                    }
                rig.drive({{"CONST_WE", 0}, {"CTAID_X", bx}, {"CTAID_Y", by}, {"CTAID_Z", bz}, {"LAUNCH", 1}});
                tick(rig);
                rig.drive({{"LAUNCH", 0}});
                std::vector<std::vector<uint8_t>> local(threadsPerBlock, std::vector<uint8_t>(launch.localBytesPerThread, 0));
                struct Answer {
                    uint64_t due;
                    uint32_t tag, data, beat;
                    bool last;
                };
                std::vector<Answer> answers;
                std::set<uint32_t> inFlight;
                for (uint64_t c = 0;; ++c) {
                    if (c > 400000) throw std::runtime_error("GpuSm: no DONE after 400,000 cycles");
                    if (rig.out("ERROR")) {
                        std::ostringstream e;
                        e << "GpuSm: fault, cause bits 0x" << std::hex << rig.out("FAULT_CAUSE") << std::dec << ", block " << blockLinear << ", after "
                          << run.dispatches << " dispatches";
                        throw std::runtime_error(e.str());
                    }
                    if (rig.out("DONE")) {
                        require(answers.empty() && inFlight.empty(), "GpuSm: DONE with requests unanswered");
                        break;
                    }
                    const bool ready = latency >= 0 || rng() % 4 != 0;
                    int offer = -1;
                    for (size_t i = 0; i < answers.size(); ++i)
                        if (answers[i].due <= c && (offer < 0 || answers[i].due < answers[size_t(offer)].due)) offer = int(i);
                    std::map<std::string, uint64_t> in{{"MREQ_READY", ready ? 1 : 0}, {"MRSP_VALID", 0}, {"MRSP_TAG", 0}, {"MRSP_DATA", 0},
                                                       {"MRSP_BEAT", 0}, {"MRSP_LAST", 0}};
                    for (size_t k = 0; k < SP; ++k) {
                        const std::string s = "_" + std::to_string(k);
                        const uint64_t at = rig.out("INST_ADDR" + s) / 16;
                        Word128 w{};
                        if (at < program.instructions.size()) w = encode(program.instructions[at]);
                        in["INST_LO" + s] = w.lo;
                        in["INST_HI" + s] = w.hi;
                    }
                    if (offer >= 0) {
                        const auto& a = answers[size_t(offer)];
                        in["MRSP_VALID"] = 1;
                        in["MRSP_TAG"] = a.tag;
                        in["MRSP_DATA"] = a.data;
                        in["MRSP_BEAT"] = a.beat;
                        in["MRSP_LAST"] = a.last;
                    }
                    rig.drive(in);
                    const bool answered = offer >= 0 && rig.out("MRSP_READY");
                    if (rig.out("MREQ_VALID") && ready) {
                        ++run.requests;
                        const uint32_t tag = uint32_t(rig.out("MREQ_TAG")), addr = uint32_t(rig.out("MREQ_ADDR"));
                        require(!inFlight.count(tag), "GpuSm: a tag reused while in flight");
                        inFlight.insert(tag);
                        const uint64_t due = c + 1 + (latency < 0 ? rng() % 4 : uint64_t(latency));
                        if (rig.out("MREQ_LINE")) {
                            require(uint64_t(addr) + 32 <= mem.size(), "GpuSm: a line fill out of range");
                            ++run.fills;
                            for (uint32_t k = 0; k < 8; ++k) {
                                uint32_t v = 0;
                                std::memcpy(&v, mem.bytes().data() + addr + 4 * k, 4);
                                answers.push_back({due + k, tag, v, k, k == 7});
                            }
                        } else {
                            static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
                            const unsigned bytes = sizes[rig.out("MREQ_SIZE")];
                            const bool isLocal = rig.out("MREQ_SPACE") == 1;
                            const size_t thread = size_t(rig.out("MREQ_THREAD"));
                            uint8_t* q;
                            if (isLocal) {
                                require(thread < local.size() && addr + bytes <= local[thread].size(), "GpuSm: local access out of range");
                                q = local[thread].data() + addr;
                            } else {
                                require(uint64_t(addr) + bytes <= mem.size(), "GpuSm: global access out of range");
                                q = mem.bytes().data() + addr;
                            }
                            uint32_t data = 0;
                            const uint64_t atom = rig.out("MREQ_ATOM");
                            if (atom >> 4 & 1) {
                                std::memcpy(&data, q, 4);
                                const uint32_t v = atomicApply(unsigned(atom & 15), (atom >> 5 & 1) != 0, data, uint32_t(rig.out("MREQ_DATA")));
                                std::memcpy(q, &v, 4);
                            } else if (rig.out("MREQ_WRITE")) {
                                const uint32_t v = uint32_t(rig.out("MREQ_DATA"));
                                std::memcpy(q, &v, bytes);
                            } else {
                                std::memcpy(&data, q, bytes);
                            }
                            answers.push_back({due, tag, data, 0, true});
                        }
                    }
                    if (answered) {
                        if (answers[size_t(offer)].last) inFlight.erase(answers[size_t(offer)].tag);
                        answers.erase(answers.begin() + offer);
                    }
                    for (size_t k = 0; k < SP; ++k) {
                        const std::string s = "_" + std::to_string(k);
                        if (!rig.out("DISPATCH" + s)) continue;
                        trace[{blockLinear, unsigned(rig.out("DISPATCH_WARP" + s))}].push_back(
                            {uint32_t(rig.out("DISPATCH_PC" + s)), rig.out("DISPATCH_EXEC" + s)});
                        ++run.dispatches;
                    }
                    tick(rig);
                    ++run.cycles;
                }
                if (reference) checkFinalState(rig, SP * N, W, blockLinear, *reference);
            }
    run.hits = rig.out("L1_HITS");
    run.misses = rig.out("L1_MISSES");
    return run;
}

// Stage 10's kernels: stage 8's seven, the barrier program, and the
// shared-memory reduction (block_sum: BAR.SYNC and LDS/STS).
std::vector<SubPartitionCase> smCases(size_t N, size_t W) {
    auto cases = subPartitionCases(N, W, false);
    const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/reduction.ptx"));
    const auto tk = translate(module.kernel("block_sum"), {Binary::Pascal});
    SubPartitionCase c;
    c.name = "block_sum";
    c.program = tk.program;
    const uint32_t block = uint32_t(N * W), n = 2 * block;
    c.launch.grid = {2, 1, 1};
    c.launch.block = {block, 1, 1};
    std::mt19937 rng(21);
    std::uniform_real_distribution<float> d(-2, 2);
    std::vector<float> x(n);
    for (auto& v : x) v = d(rng);
    const uint32_t xa = c.memory.allocate(4 * n), pa = c.memory.allocate(4 * 2);
    c.memory.store(xa, x);
    c.launch.param(xa).param(pa).param(int32_t(n));
    c.launch.sharedBytes = tk.sharedBytes;
    c.launch.localBytesPerThread = tk.localBytesPerThread;
    cases.push_back(std::move(c));
    return cases;
}

// Stage 11's kernels on the full SM: those of stage 10 in blocks of all its
// threads, the histogram (shared and global atomics) and the tiled matrix
// multiply (16 x 16 blocks, 2 KB of shared memory).
std::vector<SubPartitionCase> fullSmCases(size_t SP, size_t N, size_t W) {
    auto cases = smCases(SP * N, W);
    {
        const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/histogram.ptx"));
        const auto tk = translate(module.kernel("histogram256"), {Binary::Pascal});
        SubPartitionCase c;
        c.name = "histogram256";
        c.program = tk.program;
        const uint32_t n = 600;
        c.launch.grid = {2, 1, 1};
        c.launch.block = {256, 1, 1};
        std::mt19937 rng(23);
        std::vector<uint8_t> data(n);
        for (auto& v : data) v = uint8_t(rng() % 40); // few bins: many threads meet on one word
        const uint32_t da = c.memory.allocate(n), ba = c.memory.allocate(4 * 256);
        c.memory.store(da, data);
        c.launch.param(da).param(int32_t(n)).param(ba);
        c.launch.sharedBytes = tk.sharedBytes;
        c.launch.localBytesPerThread = tk.localBytesPerThread;
        cases.push_back(std::move(c));
    }
    {
        const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/matmul_tiled.ptx"));
        const auto tk = translate(module.kernel("matmul_tiled"), {Binary::Pascal});
        SubPartitionCase c;
        c.name = "matmul_tiled";
        c.program = tk.program;
        const uint32_t n = 20; // two tiles each way, the second partly outside
        c.launch.grid = {2, 2, 1};
        c.launch.block = {16, 16, 1};
        std::mt19937 rng(29);
        std::uniform_real_distribution<float> d(-1, 1);
        std::vector<float> a(n * n), bm(n * n);
        for (auto& v : a) v = d(rng);
        for (auto& v : bm) v = d(rng);
        const uint32_t aa = c.memory.allocate(4 * n * n), ba = c.memory.allocate(4 * n * n), ca = c.memory.allocate(4 * n * n);
        c.memory.store(aa, a);
        c.memory.store(ba, bm);
        c.launch.param(aa).param(ba).param(ca).param(int32_t(n));
        c.launch.sharedBytes = tk.sharedBytes;
        c.launch.localBytesPerThread = tk.localBytesPerThread;
        cases.push_back(std::move(c));
    }
    return cases;
}

void smKernels(size_t SP, size_t N, size_t W, size_t L, size_t R, size_t T, size_t K, const std::string& level) {
    const auto made = rigAt(families::gpuSm(SP, N, W, L, R, T, K), level);
    Rig& rig = *made;
    const char* filter = std::getenv("GPU_CORE_FILTER");
    for (auto& c : SP > 1 ? fullSmCases(SP, N, W) : smCases(N, W)) {
        if (filter && std::string(filter) != c.name) continue;
        GlobalMemory reference = c.memory;
        std::map<WarpKey, std::vector<Retired>> want, got;
        std::map<WarpKey, std::vector<Retirement>> wantFull;
        ReferenceOptions o;
        o.warpSize = unsigned(W);
        o.onRetire = [&](const Retirement& r) {
            const uint64_t blockLinear = (uint64_t(r.block[2]) * c.launch.grid.y + r.block[1]) * c.launch.grid.x + r.block[0];
            want[{blockLinear, r.warp}].push_back({r.pc, r.exec});
            wantFull[{blockLinear, r.warp}].push_back(r);
        };
        const RunStats rs = runKernel(c.program, c.launch, reference, o);
        GlobalMemory onSm = c.memory;
        const auto run = runOnSm(rig, SP, N, W, c.program, c.launch, onSm, got, -1, &wantFull);
        require(onSm.bytes() == reference.bytes(), "GpuSm " + c.name + ": GPU memory differs from the reference simulator's");
        require(got == want, "GpuSm " + c.name + ": the dispatched instructions differ from the reference simulator's");
        std::cout << "GpuSm<" << SP << "," << N << "," << W << "," << L << "," << R << "," << T << "," << K << "> " << level << " " << c.name << ": "
                  << rs.warpInstructions
                  << " warp instructions, " << run.cycles << " cycles, " << run.requests << " memory requests (" << run.fills << " line fills), L1 "
                  << run.hits << " hits / " << run.misses << " misses (last block)\n";
    }
}


// The SM of 32-thread warps (one sub-partition with the tensor unit, a
// 32-bank shared memory, the L1): wmma_gemm, and block_sum (two warps,
// shared memory and BAR.SYNC), against the reference simulator.
void tensorSmKernels(const std::string& level) {
    const size_t SP = 1, N = 2, W = 32, L = 16, R = 32, T = 4, K = 1;
    const auto made = rigAt(families::gpuSm(SP, N, W, L, R, T, K), level);
    const char* filter = std::getenv("GPU_CORE_FILTER");
    std::vector<SubPartitionCase> cases;
    cases.push_back(wmmaCase(32));
    for (auto& c : smCases(N, W))
        if (c.name == "block_sum") cases.push_back(std::move(c));
    for (const auto& c : cases) {
        if (filter && std::string(filter) != c.name) continue;
        const auto ref = referenceRun(c, W);
        GlobalMemory onSm = c.memory;
        std::map<WarpKey, std::vector<Retired>> got;
        const auto run = runOnSm(*made, SP, N, W, c.program, c.launch, onSm, got, -1, &ref.full);
        require(onSm.bytes() == ref.memory.bytes(), "GpuSm (32 threads) " + c.name + ": GPU memory differs from the reference simulator's");
        require(got == ref.want, "GpuSm (32 threads) " + c.name + ": the dispatches differ from the reference simulator's");
        std::cout << "GpuSm<" << SP << "," << N << "," << W << "," << L << "," << R << "," << T << "," << K << "> " << level << " " << c.name << ": "
                  << ref.stats.warpInstructions << " warp instructions, " << run.cycles << " cycles, " << run.requests << " memory requests ("
                  << run.fills << " line fills), L1 " << run.hits << " hits / " << run.misses << " misses (last block)\n";
    }
}

// Stage 10's measurement (label "slow"): memory-heavy kernels with memory
// 100 cycles away, on the sub-partition alone (every access goes to memory)
// and on the SM (its L1 merges and keeps lines; shared memory for
// block_sum). 64 threads in one block of 8 warps of 8.
void smMemoryTable() {
    const size_t N = 8, W = 8, L = 4, R = 32, T = 16;
    const int latency = 100;
    const auto subRig = rigAt(families::gpuSubPartition(N, W, L, R, T), "compact");
    const auto smRig = rigAt(families::gpuSm(1, N, W, L, R, T, 1), "compact");
    auto floats = [](GlobalMemory& m, size_t n, uint32_t seed) {
        std::mt19937 rng(seed);
        std::uniform_real_distribution<float> d(-4, 4);
        std::vector<float> v(n);
        for (auto& x : v) x = d(rng);
        const uint32_t a = m.allocate(uint32_t(4 * n));
        m.store(a, v);
        return a;
    };
    struct Row {
        std::string file, kernel;
        bool subToo;
        std::function<void(GlobalMemory&, KernelLaunch&)> setup;
    };
    const uint32_t T64 = 64;
    const std::vector<Row> rows = {
        {"vector_add", "saxpy", true, [&](GlobalMemory& m, KernelLaunch& l) {
             const uint32_t x = floats(m, T64, 1), y = floats(m, T64, 2);
             l.param(1.5f).param(x).param(y).param(int32_t(T64));
         }},
        {"mlp_cnn", "conv3x3_relu", true, [&](GlobalMemory& m, KernelLaunch& l) {
             const uint32_t img = floats(m, 6 * 10, 7), k = floats(m, 9 * 2, 8), b = floats(m, 2, 9), out = m.allocate(4 * 2 * 4 * 8);
             l.param(img).param(int32_t(6)).param(int32_t(10)).param(k).param(b).param(out).param(int32_t(2));
         }},
        {"reduction", "block_sum", false, [&](GlobalMemory& m, KernelLaunch& l) {
             const uint32_t x = floats(m, T64, 3), p = m.allocate(4);
             l.param(x).param(p).param(int32_t(T64));
         }},
    };
    std::cout << "kernel | unit | cycles | memory requests | line fills | L1 hits | L1 misses\n";
    for (const auto& k : rows) {
        const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/" + k.file + ".ptx"));
        const auto tk = translate(module.kernel(k.kernel), {Binary::Pascal});
        GlobalMemory base(1 << 16);
        KernelLaunch launch;
        launch.block = {T64, 1, 1};
        launch.grid = {1, 1, 1};
        k.setup(base, launch);
        launch.sharedBytes = tk.sharedBytes;
        launch.localBytesPerThread = tk.localBytesPerThread;
        GlobalMemory reference = base;
        ReferenceOptions o;
        o.warpSize = unsigned(W);
        runKernel(tk.program, launch, reference, o);
        std::map<WarpKey, std::vector<Retired>> got;
        if (k.subToo) {
            GlobalMemory onSub = base;
            const auto run = runOnSubPartition(*subRig, N, W, tk.program, launch, onSub, got, latency, nullptr);
            require(onSub.bytes() == reference.bytes(), "SM table " + k.kernel + ": the sub-partition's GPU memory differs from the reference");
            std::cout << k.kernel << " | sub-partition | " << run.cycles << " | " << run.requests << " | | |" << std::endl;
        }
        GlobalMemory onSm = base;
        const auto run = runOnSm(*smRig, 1, N, W, tk.program, launch, onSm, got, latency, nullptr);
        require(onSm.bytes() == reference.bytes(), "SM table " + k.kernel + ": the SM's GPU memory differs from the reference");
        std::cout << k.kernel << " | SM | " << run.cycles << " | " << run.requests << " | " << run.fills << " | " << run.hits << " | " << run.misses
                  << std::endl;
    }
}

UnitRun runSubPartitionLaunch(Rig& rig, size_t N, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& memory, int latency) {
    std::map<WarpKey, std::vector<Retired>> trace;
    const auto run = runOnSubPartition(rig, N, W, program, launch, memory, trace, latency, nullptr);
    return {run.cycles, run.dispatches, run.requests, 0, 0, 0};
}

UnitRun runSmLaunch(Rig& rig, size_t SP, size_t N, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& memory, int latency) {
    std::map<WarpKey, std::vector<Retired>> trace;
    const auto run = runOnSm(rig, SP, N, W, program, launch, memory, trace, latency, nullptr);
    return {run.cycles, run.dispatches, run.requests, run.fills, run.hits, run.misses};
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
    entries.push_back({"GpuFloatLaneScenarioTest", "GpuFloatLaneTest", RegisteredTestKind::Sequential,
        {std::string(families::gpuFloatLane().id())}, "contract", {"simulation", "gpu-scenario"},
        [] { return std::make_unique<circuit::test::ComponentScenarioTest>(floatLaneScenario(), "contract", circuit::strictAllStructural()); },
        true});
    entries.push_back({"GpuSlowUnitTest", "GpuSlowUnitTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<CheckCase>("GpuSlowUnitTest", [] { slowUnitSweep(150); }); }, false});
    entries.push_back({"GpuSlowUnitScenarioTest", "GpuSlowUnitTest", RegisteredTestKind::Sequential,
        {std::string(families::gpuSlowUnit().id())}, "contract", {"simulation", "gpu-scenario"},
        [] { return std::make_unique<circuit::test::ComponentScenarioTest>(slowUnitScenario(), "contract", circuit::strictAllStructural()); },
        true});
    entries.push_back({"GpuSimtCoreTest", "GpuSimtCoreTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<CheckCase>("GpuSimtCoreTest", [] {
                coreKernels(4, 2, 16, "compact", stageEightKernels(false));
                coreKernels(4, 2, 16, "block", stageEightKernels(false));
                coreKernels(8, 4, 32, "compact", stageEightKernels(false));
            });
        },
        false});
    // The same check on the gate-level core: the two small kernels (about 25
    // minutes; label "slow").
    entries.push_back({"GpuSimtCoreGateLevelTest", "GpuSimtCoreGateLevelTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<CheckCase>("GpuSimtCoreGateLevelTest", [] {
                coreKernels(4, 2, 16, "gates", stageEightKernels(true));
            });
        },
        false});
    entries.push_back({"GpuSimtCoreScenarioTest", "GpuSimtCoreTest", RegisteredTestKind::Program,
        {std::string(families::gpuSimtCore(4, 2, 16).id())}, "contract", {"simulation", "gpu-scenario"},
        // At Block, the scenario's own fidelity: at gates the recorded history of
        // about 175,000 parts is more than 3.2 GB (GpuSimtCoreGateLevelTest
        // checks the gates, without history).
        [] {
            return std::make_unique<circuit::test::ComponentScenarioTest>(coreScenario(), "contract",
                                                                         circuit::fidelityPreset("block", builtinComponentCatalog()));
        },
        true});
    // Stage 9: several warps on one sub-partition.
    entries.push_back({"GpuSubPartitionTest", "GpuSubPartitionTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<CheckCase>("GpuSubPartitionTest", [] {
                registerRule(families::gpuSubPartition(4, 4, 2, 16, 4), "block");
                subPartitionKernels(4, 4, 2, 16, 4, "compact", false);
                subPartitionKernels(4, 4, 2, 16, 4, "block", false);
                subPartitionKernels(8, 8, 4, 32, 16, "compact", false);
            });
        },
        false});
    // Stage 11: the tensor unit, alone and in a 32-thread sub-partition.
    entries.push_back({"GpuTensorTest", "GpuTensorTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<CheckCase>("GpuTensorTest", [] {
                tensorUnitCheck("compact", 200);
                tensorUnitCheck("block", 100);
                tensorKernels("compact", 32);
                tensorSmKernels("compact");
            });
        },
        false});
    // Stage 10: the SM with one sub-partition, its shared memory and its L1.
    entries.push_back({"GpuSmTest", "GpuSmTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<CheckCase>("GpuSmTest", [] {
                smKernels(1, 4, 4, 2, 16, 4, 1, "compact");
                smKernels(1, 4, 4, 2, 16, 4, 1, "block");
                smKernels(1, 8, 8, 4, 32, 16, 1, "compact");
            });
        },
        false});
    // Stage 11: the full SM (four sub-partitions; label "slow").
    entries.push_back({"GpuFullSmTest", "GpuFullSmTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<CheckCase>("GpuFullSmTest", [] { smKernels(4, 8, 8, 4, 32, 16, 2, "compact"); }); }, false});
    // Stage 10's measurement (label "slow"): the L1 and shared memory on memory-heavy kernels.
    entries.push_back({"GpuSmMemoryTest", "GpuSmMemoryTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<CheckCase>("GpuSmMemoryTest", [] { smMemoryTable(); }); }, false});
    // Stage 9's measurement (label "slow"): cycles against warps per block and memory latency.
    entries.push_back({"GpuLatencyHidingTest", "GpuLatencyHidingTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<CheckCase>("GpuLatencyHidingTest", [] { latencyHidingTable(); }); }, false});
    // Volta's warp: 32 threads on 16 lanes, compact children.
    entries.push_back({"GpuSimtCoreW32Test", "GpuSimtCoreW32Test", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<CheckCase>("GpuSimtCoreW32Test", [] { coreKernels(32, 16, 32, "compact", stageEightKernels(false)); });
        },
        false});
}

} // namespace circuit::gpu_test
