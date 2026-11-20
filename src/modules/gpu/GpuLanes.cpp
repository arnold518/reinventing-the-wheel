#include "modules/gpu/GpuLanes.hpp"

#include "../float/FloatLogic.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "gpu/GpuIsa.hpp"
#include "modules/composite/ArrayMultiplier.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using circuit::gpu::Op;

namespace {

// Every bit of `bits` equal to `value`.
P matches(Logic& l, const V& bits, uint64_t value) {
    V t;
    for (size_t i = 0; i < bits.size(); ++i) t.push_back((value >> i & 1) ? bits[i] : l.inv(bits[i]));
    return allOf(l, t);
}
P isOp(Logic& l, const V& opcode, Op op) { return matches(l, opcode, uint64_t(op)); }

// Per-bit multiplexer: sel[i] ? hi[i] : lo[i].
V muxBits(Logic& l, const V& sel, const V& lo, const V& hi) {
    const auto keepLo = gateWords(l, GateKind::And, invertAll(l, sel), lo);
    const auto keepHi = gateWords(l, GateKind::And, sel, hi);
    return gateWords(l, GateKind::Or, keepLo, keepHi);
}

// Shift by the binary `amount` (stage k shifts by 2^k), filling with `fill`.
V shiftBy(Logic& l, V v, const V& amount, bool left, P fill) {
    for (size_t k = 0; k < amount.size(); ++k) {
        const size_t s = size_t(1) << k;
        V shifted(v.size());
        for (size_t i = 0; i < v.size(); ++i) {
            if (left) shifted[i] = i >= s ? v[i - s] : fill;
            else shifted[i] = i + s < v.size() ? v[i + s] : fill;
        }
        v = choose(l, amount[k], v, shifted);
    }
    return v;
}

// One of eight bits chosen by (a, b, c) as the index a·4 + b·2 + c.
P lut8(Logic& l, const V& lut, P a, P b, P c) {
    const auto m0 = l.choose({c, lut[0], lut[1]});
    const auto m1 = l.choose({c, lut[2], lut[3]});
    const auto m2 = l.choose({c, lut[4], lut[5]});
    const auto m3 = l.choose({c, lut[6], lut[7]});
    const auto n0 = l.choose({b, m0, m1});
    const auto n1 = l.choose({b, m2, m3});
    return l.choose({a, n0, n1});
}

// r op p for the compare instructions' AND (0), OR (1), XOR (2).
P combine(Logic& l, const V& op, P r, P p) {
    const auto andV = l.land({r, p});
    const auto orV = l.lor({r, p});
    const auto xorV = l.lx({r, p});
    const auto first = l.choose({op[0], andV, orV});
    return l.choose({op[1], first, xorV});
}

} // namespace

void integerLanePins(IOComponent* p) {
    wordPins(p, "OPCODE", PinType::INPUT, 12);
    wordPins(p, "MODS", PinType::INPUT, gpu::MODIFIER_BITS);
    for (auto n : {"A", "B", "C"}) wordPins(p, n, PinType::INPUT, 32);
    for (auto n : {"PS", "PQ", "PR"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "Y", PinType::OUTPUT, 32);
    p->addPin("PD", PinType::OUTPUT);
    p->addPin("PD2", PinType::OUTPUT);
}

GpuIntegerLane::GpuIntegerLane(std::string name) : IOComponent(std::move(name), integerLanePins) {}

void GpuIntegerLane::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto opcode = readWord(l, *this, "OPCODE", 12);
    const auto mods = readWord(l, *this, "MODS", gpu::MODIFIER_BITS);
    const auto A = readWord(l, *this, "A", 32);
    const auto B = readWord(l, *this, "B", 32);
    const auto C = readWord(l, *this, "C", 32);
    const auto ps = readWord(l, *this, "PS", 1);
    const auto pq = readWord(l, *this, "PQ", 1);
    const auto pr = readWord(l, *this, "PR", 1);

    // Which instruction (one-hot), decoded once.
    const auto decode = step(b, l, "DECODE", "GpuLaneDecode", {{"OPCODE", opcode}},
        {{"IADD3", 1}, {"IMAD", 1}, {"LEA", 1}, {"LOP3", 1}, {"SHF", 1}, {"ISETP", 1}, {"IMNMX", 1}, {"POPC", 1},
         {"FLO", 1}, {"SEL", 1}, {"MOV", 1}, {"PLOP3", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& o = in.at("OPCODE");
            const auto sel = g.lor({isOp(g, o, Op::SEL), isOp(g, o, Op::FSEL)});
            return {{"IADD3", {isOp(g, o, Op::IADD3)}}, {"IMAD", {isOp(g, o, Op::IMAD)}}, {"LEA", {isOp(g, o, Op::LEA)}},
                    {"LOP3", {isOp(g, o, Op::LOP3)}}, {"SHF", {isOp(g, o, Op::SHF)}}, {"ISETP", {isOp(g, o, Op::ISETP)}},
                    {"IMNMX", {isOp(g, o, Op::IMNMX)}}, {"POPC", {isOp(g, o, Op::POPC)}}, {"FLO", {isOp(g, o, Op::FLO)}},
                    {"SEL", {sel}}, {"MOV", {isOp(g, o, Op::MOV)}}, {"PLOP3", {isOp(g, o, Op::PLOP3)}}};
        });

    // IADD3: ±A ± B ± C (negation is inversion plus one).
    const auto add3 = step(b, l, "ADD3", "GpuAdd3", {{"A", A}, {"B", B}, {"C", C}, {"NEG", slice(mods, 0, 3)}}, {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& neg = in.at("NEG");
            const auto a = xorWith(g, in.at("A"), neg[0]);
            const auto bb = xorWith(g, in.at("B"), neg[1]);
            const auto c = xorWith(g, in.at("C"), neg[2]);
            const auto s1 = slice(addWide(g, a, bb, neg[0]), 0, 32);
            const auto s2 = slice(addWide(g, s1, c, neg[2]), 0, 32);
            const auto zero = constantBits(g, 0, 32);
            return {{"Y", slice(addWide(g, s2, zero, neg[1]), 0, 32)}};
        });

    // LOP3: bit i of the 8-bit table at index A·4 + B·2 + C.
    const auto lop3 = step(b, l, "LOGIC", "GpuLop3", {{"A", A}, {"B", B}, {"C", C}, {"LUT", slice(mods, 0, 8)}}, {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& lut = in.at("LUT");
            V words[8];
            for (int k = 0; k < 8; ++k) words[k] = spread(g, lut[k], 32);
            const auto& a = in.at("A");
            const auto& bb = in.at("B");
            const auto& c = in.at("C");
            const auto m0 = muxBits(g, c, words[0], words[1]);
            const auto m1 = muxBits(g, c, words[2], words[3]);
            const auto m2 = muxBits(g, c, words[4], words[5]);
            const auto m3 = muxBits(g, c, words[6], words[7]);
            const auto n0 = muxBits(g, bb, m0, m1);
            const auto n1 = muxBits(g, bb, m2, m3);
            return {{"Y", muxBits(g, a, n0, n1)}};
        });

    // SHF: {C:A} shifted by B clamped to 32 (64 for .U64/.S64); .HI takes the high word.
    const auto shf = step(b, l, "FUNNEL", "GpuFunnelShift", {{"A", A}, {"B", B}, {"C", C}, {"MODS", slice(mods, 0, 4)}}, {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& m = in.at("MODS");
            const P right = m[0], arithmetic = m[1], wide = m[2], hi = m[3];
            const auto& amount = in.at("B");
            const auto over32 = anyOf(g, slice(amount, 5, 27));
            const auto over64 = anyOf(g, slice(amount, 6, 26));
            const auto s32 = choose(g, over32, widen(g, slice(amount, 0, 5), 7), constantBits(g, 32, 7));
            const auto s64 = choose(g, over64, slice(amount, 0, 7), constantBits(g, 64, 7));
            const auto s = choose(g, wide, s32, s64);
            const auto v = concat(in.at("A"), in.at("C"));
            const auto zero = g.bit(false);
            const auto left = shiftBy(g, v, s, true, zero);
            const auto fill = g.land({arithmetic, v[63]});
            const auto rightV = shiftBy(g, v, s, false, fill);
            const auto r = choose(g, right, left, rightV);
            return {{"Y", choose(g, hi, slice(r, 0, 32), slice(r, 32, 32))}};
        });

    // LEA: (A << shift) + B.
    const auto lea = step(b, l, "LEA", "GpuLea", {{"A", A}, {"B", B}, {"SHIFT", slice(mods, 0, 5)}}, {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto zero = g.bit(false);
            const auto shifted = shiftBy(g, in.at("A"), in.at("SHIFT"), true, zero);
            return {{"Y", slice(addWide(g, shifted, in.at("B"), zero), 0, 32)}};
        });

    // Comparison of A and B (unsigned or signed), for ISETP and IMNMX.
    const auto unsignedCompare = choose(l, decode.at("ISETP")[0], slice(mods, 0, 1), slice(mods, 3, 1));
    const auto compare = step(b, l, "COMPARE", "GpuCompare", {{"A", A}, {"B", B}, {"U32", unsignedCompare}}, {{"LT", 1}, {"EQ", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            auto a = in.at("A"), bb = in.at("B");
            const auto signedCompare = g.inv(in.at("U32")[0]);
            a[31] = g.lx({a[31], signedCompare});   // signed: compare with the sign bits flipped
            bb[31] = g.lx({bb[31], signedCompare});
            const auto [difference, noBorrow] = subtractWide(g, a, bb);
            (void)difference;
            const auto same = invertAll(g, gateWords(g, GateKind::Xor, in.at("A"), in.at("B")));
            return {{"LT", {g.inv(noBorrow)}}, {"EQ", {allOf(g, same)}}};
        });
    const P lt = compare.at("LT")[0], eq = compare.at("EQ")[0];

    // ISETP's and PLOP3's predicates.
    const auto predicates = step(b, l, "PREDICATE", "GpuPredicates",
        {{"LT", {lt}}, {"EQ", {eq}}, {"MODS", mods}, {"PS", ps}, {"PQ", pq}, {"PR", pr}, {"ISETP", decode.at("ISETP")},
         {"PLOP3", decode.at("PLOP3")}},
        {{"PD", 1}, {"PD2", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const P lt = in.at("LT")[0], eq = in.at("EQ")[0];
            const auto& m = in.at("MODS");
            const P f = g.bit(false), t = g.bit(true);
            const P le = g.lor({lt, eq});
            const V outcomes = {f, lt, eq, le, g.inv(le), g.inv(eq), g.inv(lt), t}; // F LT EQ LE GT NE GE T
            const P r = lut8(g, outcomes, m[2], m[1], m[0]);
            const P p = in.at("PS")[0];
            const V op = slice(m, 4, 2);
            const P setpD = combine(g, op, r, p);
            const P notR = g.inv(r);
            const P setpD2 = combine(g, op, notR, p);
            const P plop = lut8(g, slice(m, 8, 8), p, in.at("PQ")[0], in.at("PR")[0]);
            const P plopNot = g.inv(plop);
            const P isSetp = in.at("ISETP")[0], isPlop = in.at("PLOP3")[0];
            const P d = g.lor({g.land({isSetp, setpD}), g.land({isPlop, plop})});
            const P d2 = g.lor({g.land({isSetp, setpD2}), g.land({isPlop, plopNot})});
            return {{"PD", {d}}, {"PD2", {d2}}};
        });

    // IMAD: A·B + C, the low word or (.HI) the high word of the product.
    const auto imad = step(b, l, "MULTIPLY", "GpuMultiplyAdd", {{"A", A}, {"B", B}, {"C", C}, {"MODS", slice(mods, 0, 2)}}, {{"Y", 32}},
        [](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const P hi = in.at("MODS")[0], u32 = in.at("MODS")[1];
            const P signedHigh = g.land({hi, g.inv(u32)});
            auto mul = part(gb, circuit::families::arrayMultiplier(32), "MULTIPLIER");
            wireWord(g, in.at("A"), mul, "A");
            wireWord(g, in.at("B"), mul, "B");
            wireWord(g, {signedHigh}, mul, "SIGNED_A");
            wireWord(g, {signedHigh}, mul, "SIGNED_B");
            const auto lo = partWord(g, mul, "LO", 32);
            const auto high = partWord(g, mul, "HI", 32);
            const auto product = choose(g, hi, lo, high);
            const auto zero = g.bit(false);
            return {{"Y", slice(addWide(g, product, in.at("C"), zero), 0, 32)}};
        });

    // POPC: the number of one bits of B.
    const auto popc = step(b, l, "POPCOUNT", "GpuPopCount", {{"B", B}}, {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            std::vector<V> level;
            for (const auto& bit : in.at("B")) level.push_back({bit});
            const auto zero = g.bit(false);
            while (level.size() > 1) {
                std::vector<V> next;
                for (size_t i = 0; i + 1 < level.size(); i += 2) next.push_back(addWide(g, level[i], level[i + 1], zero));
                level = next;
            }
            return {{"Y", widen(g, level[0], 32)}};
        });

    // FLO: the index of the highest one (.S32: the highest bit unlike the sign); .SH: 31 minus it.
    const auto flo = step(b, l, "LEADING_ONE", "GpuFindLeadingOne", {{"B", B}, {"MODS", slice(mods, 0, 2)}}, {{"Y", 32}},
        [](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const auto& m = in.at("MODS");
            const P flip = g.land({m[0], in.at("B")[31]});
            const auto x = xorWith(g, in.at("B"), flip);
            P allZero;
            const auto clz = countLeadingZeros(gb, g, x, "ZEROS", &allZero);   // 31 at most when not all zero
            const auto clz5 = slice(clz, 0, 5);
            const auto index = invertAll(g, clz5);                             // 31 − clz
            const auto value = widen(g, choose(g, m[1], index, clz5), 32);
            return {{"Y", choose(g, allZero, value, constantBits(g, 0xffffffffu, 32))}};
        });

    // IMNMX (PS: minimum), SEL/FSEL (PS ? A : B), MOV (B).
    const P minimum = ps[0];
    const P takeA = l.lx({l.inv(lt), minimum}); // (A < B) == minimum
    const auto mnmx = choose(l, takeA, B, A);
    const auto sel = choose(l, ps[0], B, A);

    // The result for the decoded instruction.
    const auto out = step(b, l, "RESULT", "GpuLaneResult",
        {{"IADD3", decode.at("IADD3")}, {"IMAD", decode.at("IMAD")}, {"LEA", decode.at("LEA")}, {"LOP3", decode.at("LOP3")},
         {"SHF", decode.at("SHF")}, {"IMNMX", decode.at("IMNMX")}, {"POPC", decode.at("POPC")}, {"FLO", decode.at("FLO")},
         {"SEL", decode.at("SEL")}, {"MOV", decode.at("MOV")},
         {"Y_IADD3", add3.at("Y")}, {"Y_IMAD", imad.at("Y")}, {"Y_LEA", lea.at("Y")}, {"Y_LOP3", lop3.at("Y")},
         {"Y_SHF", shf.at("Y")}, {"Y_IMNMX", mnmx}, {"Y_POPC", popc.at("Y")}, {"Y_FLO", flo.at("Y")}, {"Y_SEL", sel},
         {"Y_MOV", B}},
        {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            V y = constantBits(g, 0, 32);
            for (const char* op : {"IADD3", "IMAD", "LEA", "LOP3", "SHF", "IMNMX", "POPC", "FLO", "SEL", "MOV"})
                y = choose(g, in.at(op)[0], y, in.at(std::string("Y_") + op));
            return {{"Y", y}};
        });

    driveWord(l, out.at("Y"), *this, "Y");
    driveWord(l, predicates.at("PD"), *this, "PD");
    driveWord(l, predicates.at("PD2"), *this, "PD2");
    l.finish();
}

void registerGpuParts(ComponentCatalog& c) {
    using circuit::registration::registerStructural;
    using circuit::registration::registerBehavioral;
    registerStructural(c, circuit::families::gpuIntegerLane(), "GpuIntegerLaneTest");
    registerBehavioral(c, circuit::families::gpuIntegerLane(), "GpuIntegerLaneTest", "GpuIntegerLaneScenarioTest", {}, "stable-after-settle");
}

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuIntegerLane() {
    static const ComponentFamily family{"gpu.lane.integer", "GpuIntegerLane", circuit::gpu_hw::integerLanePins,
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuIntegerLane>(c, n);
        },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return circuit::detail::createGateListPart(family, n, c); }};
    return family;
}
} // namespace circuit::families
