#include "modules/gpu/GpuLanes.hpp"

#include "../float/FloatLogic.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "gpu/GpuIsa.hpp"
#include "modules/composite/ArrayMultiplier.hpp"
#include "modules/float/FloatUnits.hpp"
#include "modules/gpu/GpuCore.hpp"
#include "modules/gpu/GpuSubPartition.hpp"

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


namespace {
// FP32 helpers on bit vectors (least significant bit first).
P isNaN32(Logic& l, const V& y) { return l.land({allOf(l, slice(y, 23, 8)), anyOf(l, slice(y, 0, 23))}); }
P isSubnormal32(Logic& l, const V& y) { return l.land({l.inv(anyOf(l, slice(y, 23, 8))), anyOf(l, slice(y, 0, 23))}); }
// A subnormal value becomes a zero of its sign when `ftz`.
V flush32(Logic& l, const V& y, P ftz) {
    const P sub = l.land({ftz, isSubnormal32(l, y)});
    V zero = constantBits(l, 0, 31);
    zero.push_back(y[31]);
    return choose(l, sub, y, zero);
}
// |x| when `abs`, then negated when `neg`.
V signOf(Logic& l, V x, P neg, P abs) {
    const P cleared = l.land({x[31], l.inv(abs)});
    x[31] = l.lx({cleared, neg});
    return x;
}
P modBit(Logic& l, const V& mods, int bit) { return bit >= 0 ? mods[size_t(bit)] : l.bit(false); }
} // namespace

void floatLanePins(IOComponent* p) {
    for (auto n : {"CLK", "RST", "VALID_IN"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "OPCODE", PinType::INPUT, 12);
    wordPins(p, "MODS", PinType::INPUT, gpu::MODIFIER_BITS);
    for (auto n : {"A", "B", "C"}) wordPins(p, n, PinType::INPUT, 32);
    p->addPin("PS", PinType::INPUT);
    wordPins(p, "Y", PinType::OUTPUT, 32);
    for (auto n : {"PD", "PD2", "VALID_OUT"}) p->addPin(n, PinType::OUTPUT);
}

GpuFloatLane::GpuFloatLane(std::string name) : IOComponent(std::move(name), floatLanePins) {}

void GpuFloatLane::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const P clk = readWord(l, *this, "CLK", 1)[0];
    const P rst = readWord(l, *this, "RST", 1)[0];
    const P valid = readWord(l, *this, "VALID_IN", 1)[0];
    const auto opcode = readWord(l, *this, "OPCODE", 12);
    const auto mods = readWord(l, *this, "MODS", gpu::MODIFIER_BITS);
    const auto A = readWord(l, *this, "A", 32);
    const auto B = readWord(l, *this, "B", 32);
    const auto C = readWord(l, *this, "C", 32);
    const P ps = readWord(l, *this, "PS", 1)[0];

    // Operands for the FMA (FADD: a·1 + b; FMUL: a·b ± 0; FFMA: a·b + c),
    // with negation, absolute value and flushing applied.
    const auto operands = step(b, l, "OPERANDS", "GpuFloatOperands", {{"OPCODE", opcode}, {"MODS", mods}, {"A", A}, {"B", B}, {"C", C}},
        {{"FA", 32}, {"FB", 32}, {"FC", 32}, {"RM", 3}, {"CA", 32}, {"CB", 32}, {"FADD", 1}, {"FMUL", 1}, {"FFMA", 1}, {"FSETP", 1},
         {"FMNMX", 1}, {"FTZ", 1}, {"SAT", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& o = in.at("OPCODE");
            const auto& m = in.at("MODS");
            const P fadd = isOp(g, o, Op::FADD), fmul = isOp(g, o, Op::FMUL), ffma = isOp(g, o, Op::FFMA);
            const P fsetp = isOp(g, o, Op::FSETP), fmnmx = isOp(g, o, Op::FMNMX);
            // .FTZ: bit 2 (FADD, FMUL, FFMA, FMNMX), bit 6 (FSETP); .SAT: bit 3 (FADD, FMUL, FFMA).
            const P arith = g.lor({g.lor({fadd, fmul}), ffma});
            const P ftz = g.lor({g.land({g.lor({arith, fmnmx}), m[2]}), g.land({fsetp, m[6]})});
            const P sat = g.land({arith, m[3]});
            // The arithmetic operands: negation bits 4, 5, 6; FADD's absolute values 7, 8.
            const P absA = g.land({fadd, m[7]}), absB = g.land({fadd, m[8]});
            const P negC = g.land({ffma, m[6]});
            const auto a = flush32(g, signOf(g, in.at("A"), m[4], absA), ftz);
            const auto bb = flush32(g, signOf(g, in.at("B"), m[5], absB), ftz);
            const auto c = flush32(g, signOf(g, in.at("C"), negC, g.bit(false)), ftz);
            const auto one = constantBits(g, 0x3f800000u, 32);
            // Our rounding RN, RM, RP, RZ (0-3) to the FMA's RNE, RTZ, RDN, RUP (0-3).
            const P r0 = m[0], r1 = m[1];
            const P rmIsRM = g.land({r0, g.inv(r1)});
            V zeroAddend = constantBits(g, 0, 31);
            zeroAddend.push_back(g.inv(rmIsRM)); // -0, or +0 when rounding down
            const auto fb = choose(g, fadd, bb, one);
            const auto fc = choose(g, fadd, choose(g, fmul, c, zeroAddend), bb);
            // RN 0 -> 0, RM 1 -> 2, RP 2 -> 3, RZ 3 -> 1.
            const V rmFixed = {r1, g.lx({r0, r1}), g.bit(false)};
            // The compare operands: FSETP's negation 7, 8 and absolute values 9, 10; FMNMX's 4, 5 and 7, 8.
            const P cNegA = choose(g, fsetp, V{m[4]}, V{m[7]})[0], cNegB = choose(g, fsetp, V{m[5]}, V{m[8]})[0];
            const P cAbsA = choose(g, fsetp, V{m[7]}, V{m[9]})[0], cAbsB = choose(g, fsetp, V{m[8]}, V{m[10]})[0];
            const auto ca = flush32(g, signOf(g, in.at("A"), cNegA, cAbsA), ftz);
            const auto cb = flush32(g, signOf(g, in.at("B"), cNegB, cAbsB), ftz);
            return {{"FA", a}, {"FB", fb}, {"FC", fc}, {"RM", rmFixed}, {"CA", ca}, {"CB", cb}, {"FADD", {fadd}}, {"FMUL", {fmul}},
                    {"FFMA", {ffma}}, {"FSETP", {fsetp}}, {"FMNMX", {fmnmx}}, {"FTZ", {ftz}}, {"SAT", {sat}}};
        });

    // The FMA, four edges.
    auto fma = part(b, circuit::families::floatFmaPipelined(fp::FP32), "FMA");
    l.wire(clk, fma->getInputPin("CLK"));
    l.wire(rst, fma->getInputPin("RST"));
    l.wire(valid, fma->getInputPin("VALID_IN"));
    wireWord(l, operands.at("FA"), fma, "A");
    wireWord(l, operands.at("FB"), fma, "B");
    wireWord(l, operands.at("FC"), fma, "C");
    wireWord(l, {l.bit(false)}, fma, "NEG_PRODUCT");
    wireWord(l, {l.bit(false)}, fma, "NEG_ADDEND");
    wireWord(l, operands.at("RM"), fma, "RM");
    const auto fmaY = partWord(l, fma, "Y", 32);
    const P validOut = partWord(l, fma, "VALID_OUT", 1)[0];

    // FSETP and FMNMX on the compare unit, now; delayed to meet the FMA.
    auto cmp = part(b, circuit::families::floatCompare(fp::FP32), "COMPARE");
    wireWord(l, operands.at("CA"), cmp, "A");
    wireWord(l, operands.at("CB"), cmp, "B");
    const P eq = partWord(l, cmp, "EQ", 1)[0], lt = partWord(l, cmp, "LT", 1)[0], le = partWord(l, cmp, "LE", 1)[0];
    const P un = partWord(l, cmp, "UNORDERED", 1)[0];
    const auto mn = partWord(l, cmp, "MIN", 32), mx = partWord(l, cmp, "MAX", 32);
    const auto compareOut = step(b, l, "SETP_MNMX", "GpuFloatCompareResult",
        {{"EQ", {eq}}, {"LT", {lt}}, {"LE", {le}}, {"UN", {un}}, {"MIN", mn}, {"MAX", mx}, {"MODS", mods}, {"PS", {ps}},
         {"FTZ", operands.at("FTZ")}},
        {{"Y", 32}, {"PD", 1}, {"PD2", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const P eq = in.at("EQ")[0], lt = in.at("LT")[0], le = in.at("LE")[0], un = in.at("UN")[0];
            const auto& m = in.at("MODS");
            const P ord = g.inv(un);
            // F LT EQ LE GT NE GE NUM NAN LTU EQU LEU GTU NEU GEU T
            const P gt = g.land({g.inv(le), ord}), ne = g.land({g.inv(eq), ord}), ge = g.land({g.inv(lt), ord});
            const V low = {g.bit(false), lt, eq, le, gt, ne, ge, ord};
            const V high = {un, g.lor({lt, un}), g.lor({eq, un}), g.lor({le, un}), g.inv(le), g.inv(eq), g.inv(lt), g.bit(true)};
            const P rLow = lut8(g, low, m[2], m[1], m[0]);
            const P rHigh = lut8(g, high, m[2], m[1], m[0]);
            const P r = g.choose({m[3], rLow, rHigh});
            const P p = in.at("PS")[0];
            const V op = slice(m, 4, 2);
            const P d = combine(g, op, r, p);
            const P notR = g.inv(r);
            const P d2 = combine(g, op, notR, p);
            auto y = choose(g, p, in.at("MAX"), in.at("MIN"));
            y = flush32(g, y, in.at("FTZ")[0]);
            y = choose(g, isNaN32(g, y), y, constantBits(g, 0x7fffffffu, 32));
            return {{"Y", y}, {"PD", {d}}, {"PD2", {d2}}};
        });
    const P one = l.bit(true);
    V delayed = concat(compareOut.at("Y"), concat(compareOut.at("PD"), compareOut.at("PD2")));
    V flags = {operands.at("FSETP")[0], operands.at("FMNMX")[0], operands.at("FTZ")[0], operands.at("SAT")[0]};
    for (int k = 0; k < 4; ++k) {
        delayed = registerBits(l, "DELAY_" + std::to_string(k), delayed, clk, rst, one);
        flags = registerBits(l, "OP_" + std::to_string(k), flags, clk, rst, one);
    }
    const P isSetp = flags[0], isMnmx = flags[1], ftzOut = flags[2], satOut = flags[3];

    // The FMA's result: flushed, NaN made canonical, saturated.
    const auto result = step(b, l, "RESULT", "GpuFloatResult",
        {{"FMA", fmaY}, {"FTZ", {ftzOut}}, {"SAT", {satOut}}, {"FSETP", {isSetp}}, {"FMNMX", {isMnmx}}, {"COMPARE", delayed}},
        {{"Y", 32}, {"PD", 1}, {"PD2", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            auto y = flush32(g, in.at("FMA"), in.at("FTZ")[0]);
            const P nan = isNaN32(g, y);
            y = choose(g, nan, y, constantBits(g, 0x7fffffffu, 32));
            // .SAT: NaN and negative values to +0, above 1.0 to 1.0.
            const auto oneBits = constantBits(g, 0x3f800000u, 32);
            const auto [diff, notAbove] = subtractWide(g, oneBits, y); // 1.0 >= y (as unsigned words)
            (void)diff;
            const P toZero = g.lor({nan, y[31]});
            auto saturated = choose(g, notAbove, oneBits, y);
            saturated = choose(g, toZero, saturated, constantBits(g, 0, 32));
            y = choose(g, in.at("SAT")[0], y, saturated);
            const auto& c = in.at("COMPARE");
            const P setp = in.at("FSETP")[0], mnmx = in.at("FMNMX")[0];
            y = choose(g, mnmx, y, slice(c, 0, 32));
            y = choose(g, setp, y, constantBits(g, 0, 32));
            const P pd = g.land({setp, c[32]}), pd2 = g.land({setp, c[33]});
            return {{"Y", y}, {"PD", {pd}}, {"PD2", {pd2}}};
        });
    driveWord(l, result.at("Y"), *this, "Y");
    driveWord(l, result.at("PD"), *this, "PD");
    driveWord(l, result.at("PD2"), *this, "PD2");
    driveWord(l, {validOut}, *this, "VALID_OUT");
    l.finish();
}

namespace {
// a > b for 32-bit words, signed or unsigned.
P greater(Logic& l, V a, V b, P isSigned) {
    a[31] = l.lx({a[31], isSigned});
    b[31] = l.lx({b[31], isSigned});
    const auto [d, noBorrow] = subtractWide(l, b, a); // b >= a
    (void)d;
    return l.inv(noBorrow);
}
// Our rounding field (RN, RM, RP, RZ/TRUNC = 0-3) as Part II's RM (RNE 0, RTZ 1, RDN 2, RUP 3).
V riscvRounding(Logic& l, P r0, P r1) { return {r1, l.lx({r0, r1}), l.bit(false)}; }
} // namespace

void slowUnitPins(IOComponent* p) {
    for (auto n : {"CLK", "RST", "START", "TAKE"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "OPCODE", PinType::INPUT, 12);
    wordPins(p, "MODS", PinType::INPUT, gpu::MODIFIER_BITS);
    for (auto n : {"A", "B"}) wordPins(p, n, PinType::INPUT, 32);
    wordPins(p, "Y", PinType::OUTPUT, 32);
    p->addPin("DONE", PinType::OUTPUT);
    p->addPin("BUSY", PinType::OUTPUT);
}

GpuSlowUnit::GpuSlowUnit(std::string name) : IOComponent(std::move(name), slowUnitPins) {}

void GpuSlowUnit::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const P clk = readWord(l, *this, "CLK", 1)[0];
    const P rst = readWord(l, *this, "RST", 1)[0];
    const P start = readWord(l, *this, "START", 1)[0];
    const P take = readWord(l, *this, "TAKE", 1)[0];
    const auto opcode = readWord(l, *this, "OPCODE", 12);
    const auto mods = readWord(l, *this, "MODS", gpu::MODIFIER_BITS);
    const auto A = readWord(l, *this, "A", 32);
    const auto B = readWord(l, *this, "B", 32);

    // Which operation, and the divide/square-root unit's operands.
    const auto setup = step(b, l, "OPERANDS", "GpuSlowOperands", {{"OPCODE", opcode}, {"MODS", mods}, {"A", A}, {"B", B}},
        {{"QUICK", 1}, {"SQRT", 1}, {"DA", 32}, {"DB", 32}, {"RM", 3}, {"I2F", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& o = in.at("OPCODE");
            const auto& m = in.at("MODS");
            const P fdiv = isOp(g, o, Op::FDIV), fsqrt = isOp(g, o, Op::FSQRT), mufu = isOp(g, o, Op::MUFU);
            const P i2f = isOp(g, o, Op::I2F), f2i = isOp(g, o, Op::F2I);
            // MUFU's function: RCP 4, SQRT 8.
            const auto fn = slice(m, 0, 4);
            const P rcp = g.land({mufu, matches(g, fn, 4)}), msqrt = g.land({mufu, matches(g, fn, 8)});
            const P sqrt = g.lor({fsqrt, msqrt});
            // Signs: FDIV's -A (bit 4) and -B (5); MUFU's -B (5) and |B| (6).
            const P zero = g.bit(false);
            const auto a = signOf(g, in.at("A"), g.land({fdiv, m[4]}), zero);
            // One statement per gate-making argument: the compilers order arguments differently.
            const P negB = g.land({g.lor({fdiv, mufu}), m[5]});
            const P absB = g.land({mufu, m[6]});
            const auto bb = signOf(g, in.at("B"), negB, absB);
            // FDIV: A / B; FSQRT, MUFU.SQRT: sqrt(B); MUFU.RCP: 1 / B.
            const auto one = constantBits(g, 0x3f800000u, 32);
            auto da = choose(g, sqrt, a, bb);
            da = choose(g, rcp, da, one);
            const P rounding = g.lor({fdiv, fsqrt});
            const P r0 = g.land({rounding, m[0]}), r1 = g.land({rounding, m[1]});
            return {{"QUICK", {g.lor({i2f, f2i})}}, {"SQRT", {sqrt}}, {"DA", da}, {"DB", bb}, {"RM", riscvRounding(g, r0, r1)},
                    {"I2F", {i2f}}};
        });
    const P quick = setup.at("QUICK")[0];

    // I2F and F2I, settled in one edge.
    const auto converted = step(b, l, "CONVERT", "GpuSlowConvert", {{"MODS", mods}, {"B", B}, {"I2F", setup.at("I2F")}}, {{"Y", 32}},
        [](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const auto& m = in.at("MODS");
            const auto& x = in.at("B");
            const auto type = slice(m, 0, 3); // S8 U8 S16 U16 S32 U32
            const P isSigned = g.inv(type[0]);
            const P is8 = g.land({g.inv(type[2]), g.inv(type[1])}), is16 = g.land({g.inv(type[2]), type[1]});
            const auto rm = riscvRounding(g, m[3], m[4]);
            // I2F: extend the low 8 or 16 bits, then convert.
            V e8 = slice(x, 0, 8), e16 = slice(x, 0, 16);
            const P s8 = g.land({isSigned, x[7]}), s16 = g.land({isSigned, x[15]});
            while (e8.size() < 32) e8.push_back(s8);
            while (e16.size() < 32) e16.push_back(s16);
            const auto value = choose(g, is8, choose(g, is16, x, e16), e8);
            auto i2f = part(gb, circuit::families::intToFloat(fp::FP32), "I2F");
            wireWord(g, value, i2f, "A");
            wireWord(g, rm, i2f, "RM");
            wireWord(g, {isSigned}, i2f, "SIGNED");
            const auto fromInt = partWord(g, i2f, "Y", 32);
            // F2I: PTX's rules: NaN gives 0; out of range saturates to the type.
            const auto flushed = flush32(g, x, m[5]);
            auto f2i = part(gb, circuit::families::floatToInt(fp::FP32), "F2I");
            wireWord(g, flushed, f2i, "A");
            wireWord(g, rm, f2i, "RM");
            wireWord(g, {isSigned}, f2i, "SIGNED");
            auto v = partWord(g, f2i, "Y", 32);
            // One statement per part-making expression: GCC and Clang evaluate
            // a call's arguments in different orders, which would change names.
            const auto u32Max = constantBits(g, 0xffffffffu, 32);
            const auto u16Max = constantBits(g, 0xffff, 32);
            const auto u8Max = constantBits(g, 0xff, 32);
            const auto s32Max = constantBits(g, 0x7fffffff, 32);
            const auto s16Max = constantBits(g, 0x7fff, 32);
            const auto s8Max = constantBits(g, 0x7f, 32);
            const auto s32Min = constantBits(g, 0x80000000u, 32);
            const auto s16Min = constantBits(g, 0xffff8000u, 32);
            const auto s8Min = constantBits(g, 0xffffff80u, 32);
            const auto unsignedWide = choose(g, is16, u32Max, u16Max);
            const auto unsignedMax = choose(g, is8, unsignedWide, u8Max);
            const auto signedWide = choose(g, is16, s32Max, s16Max);
            const auto signedMax = choose(g, is8, signedWide, s8Max);
            const auto hi = choose(g, isSigned, unsignedMax, signedMax);
            const auto signedWideMin = choose(g, is16, s32Min, s16Min);
            const auto lo = choose(g, is8, signedWideMin, s8Min);
            const P above = greater(g, v, hi, isSigned);
            v = choose(g, above, v, hi);
            const P one = g.bit(true);
            const P below = g.land({isSigned, greater(g, lo, v, one)});
            v = choose(g, below, v, lo);
            const P nan = isNaN32(g, flushed);
            const auto zeroWord = constantBits(g, 0, 32);
            v = choose(g, nan, v, zeroWord);
            return {{"Y", choose(g, in.at("I2F")[0], v, fromInt)}};
        });

    // FDIV, FSQRT, MUFU.RCP, MUFU.SQRT on the divide/square-root unit.
    const P startDiv = l.land({start, l.inv(quick)});
    auto div = part(b, circuit::families::floatDivSqrt(fp::FP32), "DIV_SQRT");
    l.wire(clk, div->getInputPin("CLK"));
    l.wire(rst, div->getInputPin("RST"));
    wireWord(l, {startDiv}, div, "START");
    wireWord(l, setup.at("SQRT"), div, "OP");
    wireWord(l, setup.at("DA"), div, "A");
    wireWord(l, setup.at("DB"), div, "B");
    wireWord(l, setup.at("RM"), div, "RM");
    wireWord(l, {take}, div, "TAKE");
    const auto divY = partWord(l, div, "Y", 32);
    const P divDone = partWord(l, div, "DONE", 1)[0];
    const P divBusy = partWord(l, div, "BUSY", 1)[0];

    // The quick result, held until TAKE.
    const P one = l.bit(true);
    const P startQuick = l.land({start, quick});
    const auto quickY = registerBits(l, "QUICK_Y", converted.at("Y"), clk, rst, startQuick);
    // quickDone' = START·QUICK + quickDone·¬TAKE (built from its own output).
    auto doneReg = l.reg("QUICK_DONE", 1, clk, rst, one);
    const P quickDone = l.split(doneReg->getOutputPinDynamic("Q"))[0];
    const P keep = l.land({quickDone, l.inv(take)});
    const P nextDone = l.lor({startQuick, keep});
    l.wire(l.join(V{nextDone}), doneReg->getInputPinDynamic("D"));

    const P divNaN = isNaN32(l, divY);
    const auto canonicalNaN = constantBits(l, 0x7fffffffu, 32);
    auto y = choose(l, divNaN, divY, canonicalNaN);
    y = choose(l, quickDone, y, quickY);
    driveWord(l, y, *this, "Y");
    driveWord(l, {l.lor({quickDone, divDone})}, *this, "DONE");
    driveWord(l, {l.lor({l.lor({quickDone, divDone}), divBusy})}, *this, "BUSY");
    l.finish();
}

void registerGpuParts(ComponentCatalog& c) {
    using circuit::registration::registerStructural;
    using circuit::registration::registerBehavioral;
    registerStructural(c, circuit::families::gpuIntegerLane(), "GpuIntegerLaneTest");
    registerBehavioral(c, circuit::families::gpuIntegerLane(), "GpuIntegerLaneTest", "GpuIntegerLaneScenarioTest", {}, "stable-after-settle");
    registerStructural(c, circuit::families::gpuFloatLane(), "GpuFloatLaneTest", "clock-boundary");
    registerBehavioral(c, circuit::families::gpuFloatLane(), "GpuFloatLaneTest", "GpuFloatLaneScenarioTest");
    registerStructural(c, circuit::families::gpuSlowUnit(), "GpuSlowUnitTest", "clock-boundary");
    registerBehavioral(c, circuit::families::gpuSlowUnit(), "GpuSlowUnitTest", "GpuSlowUnitScenarioTest");
    registerStructural(c, circuit::families::gpuSimtCore(4, 2, 16), "GpuSimtCoreTest", "clock-boundary");
    registerStructural(c, circuit::families::gpuSimtCore(8, 4, 32), "GpuSimtCoreTest", "clock-boundary");
    registerStructural(c, circuit::families::gpuSimtCore(32, 16, 32), "GpuSimtCoreW32Test", "clock-boundary");
    registerStructural(c, circuit::families::gpuSubPartition(4, 4, 2, 16, 4), "GpuSubPartitionTest", "clock-boundary");
    registerStructural(c, circuit::families::gpuSubPartition(8, 8, 4, 32, 16), "GpuSubPartitionTest", "clock-boundary");
    registerStructural(c, circuit::families::gpuSubPartition(8, 8, 4, 32, 4), "GpuLatencyHidingTest", "clock-boundary");
    registerStructural(c, circuit::families::gpuSubPartition(8, 8, 4, 32, 1), "GpuLatencyHidingTest", "clock-boundary");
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
const ComponentFamily& gpuFloatLane() {
    static const ComponentFamily family{"gpu.lane.fp32", "GpuFloatLane", circuit::gpu_hw::floatLanePins,
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuFloatLane>(c, n);
        },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return circuit::detail::createGateListPart(family, n, c); }};
    return family;
}
const ComponentFamily& gpuSlowUnit() {
    static const ComponentFamily family{"gpu.unit.slow", "GpuSlowUnit", circuit::gpu_hw::slowUnitPins,
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuSlowUnit>(c, n);
        },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return circuit::detail::createGateListPart(family, n, c); }};
    return family;
}
} // namespace circuit::families
