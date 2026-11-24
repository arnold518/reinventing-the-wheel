// The special-function unit (Part III stage 11; the stage 11 record):
// MUFU.EX2, MUFU.LG2 and MUFU.RSQ by the table-and-segment rule of
// include/gpu/GpuSpecialFunction.hpp, in gates. The slow unit's pins and
// handshake: the result is taken at the START edge and held with DONE until
// TAKE.
//   in:  CLK, RST, START, TAKE, OPCODE[12], MODS[19], A[32], B[32]
//   out: Y[32], DONE, BUSY
#include "modules/gpu/GpuSfu.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "gpu/GpuSpecialFunction.hpp"
#include "modules/composite/ArrayMultiplier.hpp"
#include "modules/gpu/GpuLanes.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {
V shiftLeftBy(Logic& g, V bits, const V& amount) {
    const P zero = g.bit(false);
    for (size_t k = 0; k < amount.size() && (size_t(1) << k) < bits.size(); ++k) {
        V shifted(bits.size(), zero);
        for (size_t i = size_t(1) << k; i < bits.size(); ++i) shifted[i] = bits[i - (size_t(1) << k)];
        bits = choose(g, amount[k], bits, shifted);
    }
    for (size_t k = 0; k < amount.size(); ++k)
        if ((size_t(1) << k) >= bits.size()) bits = andWith(g, bits, g.inv(amount[k]));
    return bits;
}
V shiftRightBy(Logic& g, V bits, const V& amount) {
    const P zero = g.bit(false);
    for (size_t k = 0; k < amount.size() && (size_t(1) << k) < bits.size(); ++k) {
        V shifted(bits.size(), zero);
        for (size_t i = 0; i + (size_t(1) << k) < bits.size(); ++i) shifted[i] = bits[i + (size_t(1) << k)];
        bits = choose(g, amount[k], bits, shifted);
    }
    for (size_t k = 0; k < amount.size(); ++k)
        if ((size_t(1) << k) >= bits.size()) bits = andWith(g, bits, g.inv(amount[k]));
    return bits;
}
V negate(Logic& g, const V& v) {
    const auto inverted = invertAll(g, v);
    return increment(g, inverted);
}
// The table entry at `index` and the one after it.
std::pair<V, V> tablePair(Logic& g, const uint32_t* table, size_t entries, const V& index, size_t width) {
    std::vector<V> at, next;
    for (size_t k = 0; k + 1 < entries; ++k) {
        at.push_back(constantBits(g, table[k], width));
        next.push_back(constantBits(g, table[k + 1], width));
    }
    const auto a = select(g, at, index);
    const auto n = select(g, next, index);
    return {a, n};
}
} // namespace

void sfuPins(IOComponent* p) { slowUnitPins(p); }

GpuSfu::GpuSfu(std::string name) : IOComponent(std::move(name), sfuPins) {}

void GpuSfu::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const P clk = readWord(l, *this, "CLK", 1)[0], rst = readWord(l, *this, "RST", 1)[0];
    const P start = readWord(l, *this, "START", 1)[0], take = readWord(l, *this, "TAKE", 1)[0];
    const auto mods = readWord(l, *this, "MODS", gpu::MODIFIER_BITS);
    const auto bIn = readWord(l, *this, "B", 32);
    (void)readWord(l, *this, "OPCODE", 12);
    (void)readWord(l, *this, "A", 32);

    // ---- FUNCTION: EX2, LG2 or RSQ of B (MUFU's -B and |B| applied) ----
    const auto fn = step(b, l, "FUNCTION", "GpuSfuFunction", {{"B", bIn}, {"MODS", slice(mods, 0, 7)}}, {{"Y", 32}},
        [](ComponentBuilder& sb, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& md = in.at("MODS");
            V x = in.at("B");
            x[31] = g.land({x[31], g.inv(md[6])}); // |B|
            x[31] = g.lx({x[31], md[5]});           // -B
            const P s = x[31];
            const auto e = slice(x, 23, 8), m = slice(x, 0, 23);
            const P eAll1 = allOf(g, e), eZero = g.inv(anyOf(g, e)), mNZ = anyOf(g, m);
            const auto fnc = slice(md, 0, 4);
            const P isEx2 = matches(g, fnc, 2), isLg2 = matches(g, fnc, 3);
            const P zero = g.bit(false);
            auto bitsOf = [&](uint32_t v) { return constantBits(g, v, 32); };
            const auto nanBits = bitsOf(gpu::SFU_NAN), infBits = bitsOf(0x7f800000u), zeroBits = bitsOf(0), oneBits = bitsOf(0x3f800000u);
            const auto minusInf = bitsOf(0xff800000u);
            // e − 127 and 127 − e.
            const auto e9 = widen(g, e, 9);
            const auto c127 = constantBits(g, 127, 9);
            const auto [eMinus, eAtLeast127] = subtractWide(g, e9, c127);    // e − 127, no borrow when e >= 127
            const auto belowAmount = slice(subtractWide(g, c127, e9).first, 0, 9); // 127 − e
            // ---- EX2 ----
            V mag = m;
            mag.push_back(g.bit(true));                                       // 1.m * 2^23, 24 bits
            const auto mag31 = widen(g, mag, 31);
            const auto left = shiftLeftBy(g, mag31, slice(eMinus, 0, 3));
            const auto right = shiftRightBy(g, mag31, belowAmount);
            const auto fixedMag = choose(g, eAtLeast127, right, left);
            const auto fixed32 = widen(g, fixedMag, 32);
            const auto negated = negate(g, fixed32);
            const auto X = choose(g, s, fixed32, negated);
            const auto n = slice(X, 23, 9);                                   // floor(x), 9 bits signed
            const auto f = slice(X, 0, 23);
            const auto [ea, eb] = tablePair(g, gpu::SFU_EX2_TABLE, 65, slice(f, 17, 6), 25);
            const auto c134 = constantBits(g, 134, 9);
            const P big = subtractWide(g, e9, c134).second;                    // e >= 134: |x| >= 128
            // ---- LG2 ----
            const auto [la, lb] = tablePair(g, gpu::SFU_LG2_TABLE, 65, slice(m, 17, 6), 25);
            // ---- RSQ ----
            const P q = g.inv(e[0]);                                          // e − 127 is odd
            V j = slice(m, 17, 6);
            j.push_back(q);
            const auto [ra, rb] = tablePair(g, gpu::SFU_RSQ_TABLE, 129, j, 25);
            // ---- one multiplier: the segment's slope × r ----
            const auto r = choose(g, isEx2, slice(m, 0, 17), slice(f, 0, 17));
            const auto ex2Delta = slice(subtractWide(g, eb, ea).first, 0, 25);
            const auto lg2Delta = slice(subtractWide(g, lb, la).first, 0, 25);
            const auto rsqDelta = slice(subtractWide(g, ra, rb).first, 0, 25); // decreasing
            V delta = choose(g, isLg2, rsqDelta, lg2Delta);
            delta = choose(g, isEx2, delta, ex2Delta);
            auto mul = part(sb, families::arrayMultiplier(32), "SLOPE");
            wireWord(g, widen(g, delta, 32), mul, "A");
            wireWord(g, widen(g, r, 32), mul, "B");
            wireWord(g, {zero}, mul, "SIGNED_A");
            wireWord(g, {zero}, mul, "SIGNED_B");
            const auto lo = partWord(g, mul, "LO", 32);
            const auto hi = partWord(g, mul, "HI", 32);
            const auto step17 = slice(concat(lo, hi), 17, 25);                // (slope × r) >> 17
            // EX2: y = a + step; exponent n + 127.
            const auto y = slice(add(g, ea, step17), 0, 24);
            const auto n10 = concat(n, V{n[8]});
            const auto E = add(g, n10, constantBits(g, 127, 10));             // 10 bits signed
            const P eNeg = E[9];
            const P eZeroOrBelow = g.lor({eNeg, g.inv(anyOf(g, E))});
            const P eHigh = g.land({g.inv(eNeg), g.lor({E[8], allOf(g, slice(E, 0, 8))})}); // E >= 255
            V ex2 = concat(slice(y, 0, 23), slice(E, 0, 8));
            ex2.push_back(zero);
            ex2 = choose(g, eZeroOrBelow, ex2, zeroBits);
            ex2 = choose(g, eHigh, ex2, infBits);
            const auto bigResult = choose(g, s, infBits, zeroBits);
            ex2 = choose(g, big, ex2, bigResult);
            ex2 = choose(g, eZero, ex2, oneBits);
            const auto nanOrSigned = choose(g, mNZ, bigResult, nanBits);
            ex2 = choose(g, eAll1, ex2, nanOrSigned);
            // LG2: V = (e − 127) * 2^24 + fraction, then to FP32.
            const auto frac = slice(add(g, la, step17), 0, 24);
            const auto V33 = concat(frac, slice(eMinus, 0, 9));                // 33 bits, two's complement
            const P vNeg = V33[32];
            const auto vNegated = negate(g, V33);
            const auto absV = slice(choose(g, vNeg, V33, vNegated), 0, 32);
            const auto lz = countLeadingZeros(sb, g, absV, "LEADING");
            const auto normalized = shiftLeftBy(g, absV, lz);
            V lg2 = slice(normalized, 8, 23);
            const auto expo = slice(subtractWide(g, constantBits(g, 134, 8), widen(g, lz, 8)).first, 0, 8); // 134 − lz
            lg2 = concat(lg2, expo);
            lg2.push_back(vNeg);
            const P vZero = g.inv(anyOf(g, absV));
            lg2 = choose(g, vZero, lg2, zeroBits);
            lg2 = choose(g, s, lg2, nanBits);
            lg2 = choose(g, eZero, lg2, minusInf);
            const auto lgSpecial = choose(g, g.lor({mNZ, s}), infBits, nanBits);
            lg2 = choose(g, eAll1, lg2, lgSpecial);
            // RSQ: y = a − step; 2^K with K = −(e − 127 − q) / 2.
            const auto ry = slice(subtractWide(g, ra, step17).first, 0, 25);
            const auto eq = slice(subtractWide(g, slice(eMinus, 0, 9), widen(g, V{q}, 9)).first, 0, 9); // E − q, even
            V half = slice(eq, 1, 8);
            half.push_back(eq[8]);                                             // (E − q) / 2, 9 bits signed
            const auto K = negate(g, half);
            const P atTop = ry[24];                                            // y = 2^24: mantissa 1.0
            const auto k127 = slice(add(g, K, constantBits(g, 127, 9)), 0, 8);
            const auto k126 = slice(add(g, K, constantBits(g, 126, 9)), 0, 8);
            V rsq = concat(slice(ry, 0, 23), k126);
            rsq.push_back(zero);
            V rsqTop = concat(constantBits(g, 0, 23), k127);
            rsqTop.push_back(zero);
            rsq = choose(g, atTop, rsq, rsqTop);
            rsq = choose(g, s, rsq, nanBits);
            const auto signedInf = choose(g, s, infBits, bitsOf(0xff800000u));
            rsq = choose(g, eZero, rsq, signedInf);
            const auto rsqSpecial = choose(g, g.lor({mNZ, s}), zeroBits, nanBits);
            rsq = choose(g, eAll1, rsq, rsqSpecial);
            V out = choose(g, isLg2, rsq, lg2);
            out = choose(g, isEx2, out, ex2);
            return {{"Y", out}};
        });

    // ---- the result register and its handshake ----
    auto done = stateReg(l, "DONE", 1, clk, rst);
    auto y = heldReg(b, l, "Y", 32, clk, rst);
    setEnable(l, y, start);
    setD(l, y, fn.at("Y"));
    const auto ctl = step(b, l, "HANDSHAKE", "GpuSfuHandshake", {{"START", {start}}, {"TAKE", {take}}, {"DONE", done.q}}, {{"DONE_NEXT", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P kept = g.land({in.at("DONE")[0], g.inv(in.at("TAKE")[0])});
            return {{"DONE_NEXT", {g.lor({in.at("START")[0], kept})}}};
        });
    setD(l, done, ctl.at("DONE_NEXT"));
    driveWord(l, y.q, *this, "Y");
    driveWord(l, done.q, *this, "DONE");
    driveWord(l, done.q, *this, "BUSY");
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuSfu() {
    static const ComponentFamily family{"gpu.unit.sfu", "GpuSfu", circuit::gpu_hw::sfuPins,
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<circuit::gpu_hw::GpuSfu>(c, n); },
        nullptr};
    return family;
}
} // namespace circuit::families
