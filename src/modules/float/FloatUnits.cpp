#include "FloatLogic.hpp"
#include "modules/composite/MultiplierTree.hpp"
#include "components/GateListPartBehavioral.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/FamilyRegistration.hpp"

namespace circuit::floating {
using namespace detail;

namespace {
void binaryPins(IOComponent* p, fp::Format f, bool subtract) {
    p->addPinDynamic("A", PinType::INPUT, f.width());
    p->addPinDynamic("B", PinType::INPUT, f.width());
    if (subtract) p->addPin("SUB", PinType::INPUT);
    p->addPin<3>("RM", PinType::INPUT);
    p->addPinDynamic("Y", PinType::OUTPUT, f.width());
    p->addPin<5>("FLAGS", PinType::OUTPUT);
}
void fmaPins(IOComponent* p, fp::Format f) {
    for (auto n : {"A", "B", "C"}) p->addPinDynamic(n, PinType::INPUT, f.width());
    p->addPin("NEG_PRODUCT", PinType::INPUT);
    p->addPin("NEG_ADDEND", PinType::INPUT);
    p->addPin<3>("RM", PinType::INPUT);
    p->addPinDynamic("Y", PinType::OUTPUT, f.width());
    p->addPin<5>("FLAGS", PinType::OUTPUT);
}
std::string typeOf(const char* kind, fp::Format f) { return std::string(kind) + "<" + formatName(f) + ">"; }

// The end of every unit: a rounded result (significand of P bits whose top
// bit is the hidden bit, and the exponent field before rounding as `field`,
// E + 2 bits), overflow handling, the special values, then Y and FLAGS.
struct Finish {
    P sign;
    V field;           // exponent field the kept significand has when its top bit is 1
    V significand;     // P bits before rounding
    P guard, sticky;
    P tiny = nullptr;  // tininess after rounding (null: never tiny when inexact)
    P nan, invalid, infinity, infinity_sign, zero, zero_sign;
    P pass = nullptr;  // Y = pass_value exactly, no flags (FMA: a zero product)
    V pass_value;
};
struct Finished { V y, flags; };
Finished finishValues(ComponentBuilder& b, Logic& l, fp::Format f, const V& rm, const Mode& mode, const Finish& in) {
    const size_t E = f.exponent_bits, F = f.fraction_bits, Pn = F + 1;
    const auto rounded = round(b, l, in.significand, in.guard, in.sticky, in.sign, rm, "ROUND");
    const auto one = l.bit(true);
    const auto zero_bit = l.bit(false);
    const auto field_up = addWide(l, in.field, constantBits(l, 0, in.field.size()), one);
    const auto top = rounded.significand[Pn - 1];
    const auto zero_field = constantBits(l, 0, in.field.size());
    const auto kept_field = choose(l, top, zero_field, in.field);
    const auto field = choose(l, rounded.carry, kept_field, slice(field_up, 0, in.field.size()));
    const auto largest_field = constantBits(l, (uint64_t{1} << E) - 1, in.field.size());
    const auto overflow = subtractWide(l, field, largest_field).second;   // field >= all ones
    const auto to_infinity = overflowsToInfinity(l, mode, in.sign);
    // Ordinary result, overflow result, then the special values.
    V normal = slice(rounded.significand, 0, F);
    const auto normal_exponent = slice(field, 0, E);
    normal = concat(normal, normal_exponent);
    normal.push_back(in.sign);
    V over;
    const auto largest_bit = l.inv(to_infinity);
    for (size_t i = 0; i < F; ++i) over.push_back(largest_bit);
    for (size_t i = 0; i < E; ++i) over.push_back(i == 0 ? to_infinity : one);
    over.push_back(in.sign);
    const auto ordinary = choose(l, overflow, normal, over);
    V nan = constantBits(l, f.canonicalNaN(), f.width());
    V infinity = constantBits(l, f.infinity(false), f.width() - 1);
    infinity.push_back(in.infinity_sign);
    V zero = constantBits(l, 0, f.width() - 1);
    zero.push_back(in.zero_sign);
    auto after_zero = choose(l, in.zero, ordinary, zero);
    if (in.pass) after_zero = choose(l, in.pass, after_zero, in.pass_value);
    const auto after_infinity = choose(l, in.infinity, after_zero, infinity);
    const auto y = choose(l, in.nan, after_infinity, nan);
    const auto special = in.pass ? l.any({in.nan, in.infinity, in.zero, in.pass}) : l.any({in.nan, in.infinity, in.zero});
    const auto plain = l.inv(special);
    const auto inexact_any = l.lor({rounded.inexact, overflow});
    const auto inexact = l.land({inexact_any, plain});
    const auto overflowed = l.land({overflow, plain});
    P underflow = zero_bit;
    if (in.tiny) underflow = l.all({in.tiny, rounded.inexact, plain});
    return {y, V{inexact, underflow, overflowed, zero_bit, in.invalid}};
}

// Pipeline cuts: off, a cut changes nothing; on, every listed signal passes
// through a register (32-bit words, the last one at a register width) on
// the rising edge of CLK, always enabled.
struct Stager {
    Logic* l = nullptr;
    P clk, rst;
    size_t stage = 0;
    bool on() const { return clk != nullptr; }
    void cut(std::initializer_list<V*> words, std::initializer_list<P*> bits = {}) {
        cut(std::vector<V*>(words), std::vector<P*>(bits));
    }
    void cut(const std::vector<V*>& words, const std::vector<P*>& bits = {}) {
        if (!on()) return;
        ++stage;
        V all;
        for (auto* w : words) all.insert(all.end(), w->begin(), w->end());
        for (auto* p : bits) all.push_back(*p);
        const auto one = l->bit(true);
        V out;
        for (size_t first = 0, k = 0; first < all.size(); ++k) {
            const size_t left = all.size() - first;
            const size_t take = std::min<size_t>(32, left);
            const size_t width = take <= 5 ? take : take <= 8 ? 8 : take <= 16 ? 16 : 32;
            auto word = widen(*l, slice(all, first, take), width);
            auto reg = l->reg("STAGE" + std::to_string(stage) + "_" + std::to_string(k), width, clk, rst, one);
            l->wire(l->join(word), reg->getInputPinDynamic("D"));
            const auto q = l->split(reg->getOutputPinDynamic("Q"));
            out.insert(out.end(), q.begin(), q.begin() + take);
            first += take;
        }
        size_t at = 0;
        for (auto* w : words) for (auto& bit : *w) bit = out[at++];
        for (auto* p : bits) *p = out[at++];
    }
};
} // namespace

namespace {
// The exact significand product (2P bits) by the multiplier tree of § 6.1.1;
// the operands are padded so the tree's final adders are whole bytes.
V significandProduct(ComponentBuilder& b, Logic& l, const V& x, const V& y) {
    const size_t pad = (8 - (x.size() + y.size()) % 8) % 8;
    const auto y_padded = widen(l, y, y.size() + pad);
    const auto product = circuit::arithmetic::detail::multiplyBits(b, l, x, y_padded, nullptr, nullptr);
    return slice(product, 0, x.size() + y.size());
}
// One significand product as its own part, so that several products in one
// parent (the dot-product unit) keep their tree's part names apart.
class SignificandMultiplier : public IOComponent {
public:
    SignificandMultiplier(std::string name, size_t precision)
        : IOComponent(std::move(name), [precision](IOComponent* p) {
              p->addPinDynamic("A", PinType::INPUT, precision);
              p->addPinDynamic("B", PinType::INPUT, precision);
              p->addPinDynamic("PRODUCT", PinType::OUTPUT, 2 * precision);
          }), type_("SignificandMultiplier<" + std::to_string(precision) + ">") {}
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder& b) override {
        Logic l(b);
        const auto b_bits = l.split(getInputPinDynamic("B"));
        const auto a_bits = l.split(getInputPinDynamic("A"));
        const auto product = significandProduct(b, l, a_bits, b_bits);
        l.drive(product, getOutputPinDynamic("PRODUCT"));
        l.finish();
    }
private:
    std::string type_;
};
// Normalizes `value` (its leading bit should end at the top) for a result
// whose exponent field would be T + 1 − lz with lz the leading zeros, T a
// signed (E + 2)-bit number: left by lz when that keeps the field at least
// 1, left by T when T >= 0 (a subnormal), right by −T with sticky when T < 0.
struct Normalized { V bits; P lost; V field; };
Normalized normalizeFor(ComponentBuilder& b, Logic& l, const V& value, const V& t, size_t E, const std::string& name) {
    const auto lz = countLeadingZeros(b, l, value, name + "_ZEROS");
    const size_t tw = t.size();
    const auto negative = t.back();
    const auto lz_w = widen(l, lz, tw);
    const auto fits = subtractWide(l, t, lz_w).second;                // T >= lz (as unsigned; T >= 0 checked below)
    const auto not_negative = l.inv(negative);
    const auto normal = l.land({fits, not_negative});
    const auto left_amount = choose(l, normal, t, lz_w);
    const auto left = shiftLeft(b, l, value, left_amount, name + "_LEFT");
    const auto zero_t = constantBits(l, 0, tw);
    const auto minus_t = subtractWide(l, zero_t, t).first;
    const auto [right, lost] = alignRight(b, l, value, minus_t, name + "_RIGHT");
    Normalized n;
    n.bits = choose(l, negative, left, right);
    n.lost = l.land({lost, negative});
    // Field: T + 1 − lz when normal, else 1.
    const auto one = l.bit(true);
    const auto inverted_lz = l.inverted(lz_w);
    const auto t_plus_one_minus_lz = addWide(l, t, inverted_lz, one);   // T − lz
    const auto t1 = addWide(l, slice(t_plus_one_minus_lz, 0, tw), constantBits(l, 0, tw), one);
    const auto one_field = constantBits(l, 1, E + 2);
    n.field = choose(l, normal, one_field, widen(l, slice(t1, 0, std::min(tw, E + 2)), E + 2));
    return n;
}
// Tininess after rounding for a normalized value whose top bit is 0: not
// tiny only when the P bits below the top are all 1 and round up.
P tinyAfterRounding(Logic& l, const Mode& mode, const V& bits, size_t Pn, P lost, P sign) {
    const size_t top = bits.size() - 1;
    const auto top_clear = l.inv(bits[top]);
    const auto ones = allOf(l, slice(bits, top - Pn, Pn));
    const auto rest = anyOf(l, slice(bits, 0, top - Pn - 1));
    const auto sticky = l.lor({rest, lost});
    const auto up = roundsUp(l, mode, bits[top - Pn], bits[top - Pn - 1], sticky, sign);
    const auto reaches = l.land({ones, up});
    const auto stays = l.inv(reaches);
    return l.land({top_clear, stays});
}

// --- Shared steps (parts every unit reads the same way) ---------------------
Signals modeSignals(const Mode& m) {
    return {{"NEAREST_EVEN", V{m.nearest_even}}, {"NEAREST_AWAY", V{m.nearest_away}}, {"DOWN", V{m.down}}, {"UP", V{m.up}}};
}
Mode modeFrom(const StepValues& v) {
    return {bitOf(v, "NEAREST_EVEN"), bitOf(v, "NEAREST_AWAY"), bitOf(v, "DOWN"), bitOf(v, "UP")};
}
const Widths modeWidths{{"NEAREST_EVEN", 1}, {"NEAREST_AWAY", 1}, {"DOWN", 1}, {"UP", 1}};
// The rounding mode decoded once: RM (3 bits) to one line per mode.
Mode modeStep(ComponentBuilder& b, Logic& l, const V& rm, const std::string& name = "MODE") {
    const auto out = step(b, l, name, "FloatRoundingMode", {{"RM", rm}}, modeWidths,
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals { return modeSignals(decodeMode(g, in.at("RM"))); });
    return modeFrom(out);
}
// One operand taken apart (see unpack()).
Operand unpackStep(ComponentBuilder& b, Logic& l, const std::string& name, const V& bits, fp::Format f) {
    const size_t E = f.exponent_bits, F = f.fraction_bits;
    const auto out = step(b, l, name, typeOf("FloatUnpack", f), {{"X", bits}},
        {{"SIGN", 1}, {"EXPONENT", E}, {"FRACTION", F}, {"SIGNIFICAND", F + 1}, {"EFFECTIVE", E}, {"ZERO", 1}, {"INFINITY", 1},
         {"NAN", 1}, {"SIGNALLING", 1}},
        [f](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto o = unpack(g, in.at("X"), f);
            return {{"SIGN", V{o.sign}}, {"EXPONENT", o.exponent}, {"FRACTION", o.fraction}, {"SIGNIFICAND", o.significand},
                    {"EFFECTIVE", o.effective}, {"ZERO", V{o.zero}}, {"INFINITY", V{o.infinity}}, {"NAN", V{o.nan}},
                    {"SIGNALLING", V{o.signalling}}};
        });
    Operand o;
    o.sign = bitOf(out, "SIGN");
    o.exponent = out.at("EXPONENT");
    o.fraction = out.at("FRACTION");
    o.significand = out.at("SIGNIFICAND");
    o.effective = out.at("EFFECTIVE");
    o.zero = bitOf(out, "ZERO");
    o.infinity = bitOf(out, "INFINITY");
    o.nan = bitOf(out, "NAN");
    o.signalling = bitOf(out, "SIGNALLING");
    return o;
}
// The shared normalizer (normalizeFor) as a part.
Normalized normalizeStep(ComponentBuilder& b, Logic& l, const V& value, const V& t, size_t E, const std::string& name = "NORMALIZE") {
    const size_t width = value.size();
    const auto out = step(b, l, name,
        "ResultNormalizer<" + std::to_string(width) + "," + std::to_string(t.size()) + "," + std::to_string(E) + ">",
        {{"VALUE", value}, {"T", t}}, {{"BITS", width}, {"LOST", 1}, {"FIELD", E + 2}},
        [E](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const auto n = normalizeFor(gb, g, in.at("VALUE"), in.at("T"), E, "VALUE");
            return {{"BITS", n.bits}, {"LOST", V{n.lost}}, {"FIELD", n.field}};
        });
    return {out.at("BITS"), bitOf(out, "LOST"), out.at("FIELD")};
}
// The rounder's inputs from a normalized value whose top P bits are kept:
// GUARD the next bit, STICKY the rest (and LOST, when given), TINY tininess
// after rounding (when the unit can underflow).
struct RoundBits { V kept; P guard, sticky, tiny; };
RoundBits roundingBitsStep(ComponentBuilder& b, Logic& l, const V& bits, P lost, const Mode* mode, P sign, size_t Pn,
                           const std::string& name = "ROUND_BITS") {
    const size_t width = bits.size();
    const bool with_tiny = mode != nullptr;
    const bool with_lost = lost != nullptr;
    Signals in{{"BITS", bits}};
    if (with_lost) in.emplace_back("LOST", V{lost});
    if (with_tiny) {
        const auto m = modeSignals(*mode);
        in.insert(in.end(), m.begin(), m.end());
        in.emplace_back("SIGN", V{sign});
    }
    Widths out_widths{{"KEPT", Pn}, {"GUARD", 1}, {"STICKY", 1}};
    if (with_tiny) out_widths.emplace_back("TINY", 1);
    std::string type = "RoundingBits<" + std::to_string(width) + "," + std::to_string(Pn) + ">";
    if (with_lost) type += "+lost";
    if (with_tiny) type += "+tiny";
    const auto out = step(b, l, name, type, in, out_widths,
        [width, Pn, with_lost, with_tiny](ComponentBuilder&, Logic& g, const StepValues& v) -> Signals {
            const auto& n = v.at("BITS");
            const size_t k = width - Pn;
            const auto below = anyOf(g, slice(n, 0, k - 1));
            P sticky = below;
            if (with_lost) sticky = g.lor({below, bitOf(v, "LOST")});
            Signals r{{"KEPT", slice(n, k, Pn)}, {"GUARD", V{n[k - 1]}}, {"STICKY", V{sticky}}};
            if (with_tiny) r.emplace_back("TINY", V{tinyAfterRounding(g, modeFrom(v), n, Pn, bitOf(v, "LOST"), bitOf(v, "SIGN"))});
            return r;
        });
    return {out.at("KEPT"), bitOf(out, "GUARD"), bitOf(out, "STICKY"), with_tiny ? bitOf(out, "TINY") : nullptr};
}
// Whether a word is all zero (ZERO) and whether any bit is set (ANY).
struct ZeroTest { P any, zero; };
ZeroTest zeroStep(ComponentBuilder& b, Logic& l, const V& value, const std::string& name) {
    const auto out = step(b, l, name, "ZeroTest<" + std::to_string(value.size()) + ">", {{"VALUE", value}},
        {{"ANY", 1}, {"ZERO", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto any = anyOf(g, in.at("VALUE"));
            const auto zero = g.inv(any);
            return {{"ANY", V{any}}, {"ZERO", V{zero}}};
        });
    return {bitOf(out, "ANY"), bitOf(out, "ZERO")};
}
// The end of every unit (finishValues) as a part: rounding, overflow, the
// special values, Y and FLAGS.
Finished resultStep(ComponentBuilder& b, Logic& l, fp::Format f, const V& rm, const Mode& mode, const Finish& fin,
                    const std::string& name = "RESULT") {
    const size_t E = f.exponent_bits, Pn = f.fraction_bits + 1;
    const bool with_tiny = fin.tiny != nullptr;
    const bool with_pass = fin.pass != nullptr;
    Signals in{{"RM", rm}};
    const auto m = modeSignals(mode);
    in.insert(in.end(), m.begin(), m.end());
    in.emplace_back("SIGN", V{fin.sign});
    in.emplace_back("FIELD", fin.field);
    in.emplace_back("SIGNIFICAND", fin.significand);
    in.emplace_back("GUARD", V{fin.guard});
    in.emplace_back("STICKY", V{fin.sticky});
    if (with_tiny) in.emplace_back("TINY", V{fin.tiny});
    in.emplace_back("NAN", V{fin.nan});
    in.emplace_back("INVALID", V{fin.invalid});
    in.emplace_back("INFINITY", V{fin.infinity});
    in.emplace_back("INFINITY_SIGN", V{fin.infinity_sign});
    in.emplace_back("ZERO", V{fin.zero});
    in.emplace_back("ZERO_SIGN", V{fin.zero_sign});
    if (with_pass) {
        in.emplace_back("PASS", V{fin.pass});
        in.emplace_back("PASS_VALUE", fin.pass_value);
    }
    // The exponent field is E + 2 bits, wider when a conversion keeps the
    // source's range: then its width is in the name (another structure).
    std::string type = "FloatResult<" + formatName(f);
    if (fin.field.size() != E + 2) type += ",field" + std::to_string(fin.field.size());
    if (with_tiny) type += ",tiny";
    if (with_pass) type += ",pass";
    type += ">";
    const size_t field_width = fin.field.size();
    const auto out = step(b, l, name, type, in, {{"Y", f.width()}, {"FLAGS", 5}},
        [f, with_tiny, with_pass](ComponentBuilder& gb, Logic& g, const StepValues& v) -> Signals {
            Finish x;
            x.sign = bitOf(v, "SIGN");
            x.field = v.at("FIELD");
            x.significand = v.at("SIGNIFICAND");
            x.guard = bitOf(v, "GUARD");
            x.sticky = bitOf(v, "STICKY");
            if (with_tiny) x.tiny = bitOf(v, "TINY");
            x.nan = bitOf(v, "NAN");
            x.invalid = bitOf(v, "INVALID");
            x.infinity = bitOf(v, "INFINITY");
            x.infinity_sign = bitOf(v, "INFINITY_SIGN");
            x.zero = bitOf(v, "ZERO");
            x.zero_sign = bitOf(v, "ZERO_SIGN");
            if (with_pass) {
                x.pass = bitOf(v, "PASS");
                x.pass_value = v.at("PASS_VALUE");
            }
            const auto r = finishValues(gb, g, f, v.at("RM"), modeFrom(v), x);
            return {{"Y", r.y}, {"FLAGS", r.flags}};
        });
    (void)Pn; (void)field_width;
    return {out.at("Y"), out.at("FLAGS")};
}
} // namespace

FloatAdder::FloatAdder(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { binaryPins(p, format, true); }), format_(format), type_(typeOf("FloatAdder", format)) {}

void FloatAdder::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto f = format_;
    const size_t E = f.exponent_bits, Pn = f.fraction_bits + 1, W = Pn + 3;
    const auto a_bits = l.split(getInputPinDynamic("A"));
    const auto b_bits = l.split(getInputPinDynamic("B"));
    const auto rm = l.split(getInputPin<3>("RM"));
    const auto mode = modeStep(b, l, rm);
    const auto a = unpackStep(b, l, "UNPACK_A", a_bits, f);
    const auto bo = unpackStep(b, l, "UNPACK_B", b_bits, f);
    const auto b_sign = l.lx({bo.sign, getInputPin("SUB")});
    // The larger magnitude first.
    const auto order = step(b, l, "ORDER", typeOf("FloatAdderOrder", f),
        {{"A_MAGNITUDE", slice(a_bits, 0, f.width() - 1)}, {"B_MAGNITUDE", slice(b_bits, 0, f.width() - 1)}, {"A_SIGN", V{a.sign}},
         {"B_SIGN", V{b_sign}}, {"A_EXPONENT", a.effective}, {"B_EXPONENT", bo.effective}, {"A_SIGNIFICAND", a.significand},
         {"B_SIGNIFICAND", bo.significand}},
        {{"LARGE_SIGN", 1}, {"SMALL_SIGN", 1}, {"LARGE_EXPONENT", E}, {"SMALL_EXPONENT", E}, {"LARGE_SIGNIFICAND", Pn},
         {"SMALL_SIGNIFICAND", Pn}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto a_first = subtractWide(g, in.at("A_MAGNITUDE"), in.at("B_MAGNITUDE")).second;
            const auto swap = g.inv(a_first);
            const auto large_sign = g.choose({swap, bitOf(in, "A_SIGN"), bitOf(in, "B_SIGN")});
            const auto small_sign = g.choose({swap, bitOf(in, "B_SIGN"), bitOf(in, "A_SIGN")});
            const auto large_exponent = choose(g, swap, in.at("A_EXPONENT"), in.at("B_EXPONENT"));
            const auto small_exponent = choose(g, swap, in.at("B_EXPONENT"), in.at("A_EXPONENT"));
            const auto large_sig = choose(g, swap, in.at("A_SIGNIFICAND"), in.at("B_SIGNIFICAND"));
            const auto small_sig = choose(g, swap, in.at("B_SIGNIFICAND"), in.at("A_SIGNIFICAND"));
            return {{"LARGE_SIGN", V{large_sign}}, {"SMALL_SIGN", V{small_sign}}, {"LARGE_EXPONENT", large_exponent},
                    {"SMALL_EXPONENT", small_exponent}, {"LARGE_SIGNIFICAND", large_sig}, {"SMALL_SIGNIFICAND", small_sig}};
        });
    // The smaller one aligned (two guard bits below it, the rest into
    // sticky), then added or subtracted.
    const auto sum = step(b, l, "SUM", typeOf("FloatAdderSum", f),
        {{"LARGE_EXPONENT", order.at("LARGE_EXPONENT")}, {"SMALL_EXPONENT", order.at("SMALL_EXPONENT")},
         {"LARGE_SIGNIFICAND", order.at("LARGE_SIGNIFICAND")}, {"SMALL_SIGNIFICAND", order.at("SMALL_SIGNIFICAND")},
         {"LARGE_SIGN", order.at("LARGE_SIGN")}, {"SMALL_SIGN", order.at("SMALL_SIGN")}},
        {{"SUM", W + 1}, {"SUBTRACTING", 1}},
        [](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const auto distance = subtractWide(g, in.at("LARGE_EXPONENT"), in.at("SMALL_EXPONENT")).first;
            const auto zero2 = constantBits(g, 0, 2);
            const auto small_ext = concat(zero2, in.at("SMALL_SIGNIFICAND"));
            const auto [aligned, aligned_sticky] = alignRight(gb, g, small_ext, distance, "ALIGN");
            const auto zero3 = constantBits(g, 0, 3);
            const auto large3 = concat(zero3, in.at("LARGE_SIGNIFICAND"));
            V small3{aligned_sticky};
            small3 = concat(small3, aligned);
            const auto subtracting = g.lx({bitOf(in, "LARGE_SIGN"), bitOf(in, "SMALL_SIGN")});
            const auto operand = xorWith(g, small3, subtracting);
            const auto total = addWide(g, large3, operand, subtracting);
            return {{"SUM", total}, {"SUBTRACTING", V{subtracting}}};
        });
    // Right by one on a carry, else left by the leading zeros but not below
    // the smallest exponent; the kept bits and the exponent field.
    const auto norm = step(b, l, "NORMALIZE", typeOf("FloatAdderNormalize", f),
        {{"SUM", sum.at("SUM")}, {"SUBTRACTING", sum.at("SUBTRACTING")}, {"LARGE_EXPONENT", order.at("LARGE_EXPONENT")}},
        {{"KEPT", Pn}, {"GUARD", 1}, {"STICKY", 1}, {"FIELD", E + 2}, {"ZERO_SUM", 1}},
        [E, Pn, W](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const auto& total_sum = in.at("SUM");
            const auto& large_exponent = in.at("LARGE_EXPONENT");
            const auto total = slice(total_sum, 0, W);
            const auto not_subtracting = g.inv(bitOf(in, "SUBTRACTING"));
            const auto carry = g.land({total_sum[W], not_subtracting});
            P all_zero;
            const auto lz = countLeadingZeros(gb, g, total, "LEADING_ZEROS", &all_zero);
            const auto one_e = constantBits(g, 1, E);
            const auto room = subtractWide(g, large_exponent, one_e).first;          // exponent − 1
            const size_t sw = std::max(E, lz.size());
            const auto room_w = widen(g, room, sw);
            const auto lz_w = widen(g, lz, sw);
            const auto fits = subtractWide(g, room_w, lz_w).second;                  // lz <= exponent − 1
            const auto shift = choose(g, fits, room_w, lz_w);
            const auto left = shiftLeft(gb, g, total, shift, "LEFT");
            const auto low_pair = g.lor({total[0], total[1]});
            V right{low_pair};
            for (size_t i = 1; i + 1 < W; ++i) right.push_back(total[i + 1]);
            right.push_back(total_sum[W]);
            const auto normalized = choose(g, carry, left, right);
            const auto sticky = g.lor({normalized[1], normalized[0]});
            const auto up_carry = g.bit(true);
            const auto up_zero = constantBits(g, 0, E);
            const auto up = addWide(g, large_exponent, up_zero, up_carry);            // E + 1 bits
            const auto large_wide = widen(g, large_exponent, sw);
            const auto down = subtractWide(g, large_wide, shift).first;                // sw bits
            const auto up_wide = widen(g, up, E + 2);
            const auto down_wide = widen(g, slice(down, 0, E), E + 2);
            const auto field = choose(g, carry, down_wide, up_wide);
            const auto no_carry = g.inv(carry);
            const auto zero_sum = g.land({all_zero, no_carry});
            return {{"KEPT", slice(normalized, 3, Pn)}, {"GUARD", V{normalized[2]}}, {"STICKY", V{sticky}}, {"FIELD", field},
                    {"ZERO_SUM", V{zero_sum}}};
        });
    const auto special = step(b, l, "SPECIALS", "FloatAdderSpecials",
        {{"A_SIGN", V{a.sign}}, {"B_SIGN", V{b_sign}}, {"A_INFINITY", V{a.infinity}}, {"B_INFINITY", V{bo.infinity}},
         {"A_NAN", V{a.nan}}, {"B_NAN", V{bo.nan}}, {"A_SIGNALLING", V{a.signalling}}, {"B_SIGNALLING", V{bo.signalling}},
         {"DOWN", V{mode.down}}},
        {{"NAN", 1}, {"INVALID", 1}, {"INFINITY", 1}, {"INFINITY_SIGN", 1}, {"ZERO_SIGN", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto opposite = g.lx({bitOf(in, "A_SIGN"), bitOf(in, "B_SIGN")});
            const auto both_infinite = g.land({bitOf(in, "A_INFINITY"), bitOf(in, "B_INFINITY")});
            const auto infinity_clash = g.land({both_infinite, opposite});
            const auto nan = g.any({bitOf(in, "A_NAN"), bitOf(in, "B_NAN"), infinity_clash});
            const auto invalid = g.any({bitOf(in, "A_SIGNALLING"), bitOf(in, "B_SIGNALLING"), infinity_clash});
            const auto some_infinite = g.lor({bitOf(in, "A_INFINITY"), bitOf(in, "B_INFINITY")});
            const auto not_nan = g.inv(nan);
            const auto infinity = g.land({some_infinite, not_nan});
            const auto infinity_sign = g.choose({bitOf(in, "A_INFINITY"), bitOf(in, "B_SIGN"), bitOf(in, "A_SIGN")});
            const auto zero_sign = g.choose({opposite, bitOf(in, "A_SIGN"), bitOf(in, "DOWN")});
            return {{"NAN", V{nan}}, {"INVALID", V{invalid}}, {"INFINITY", V{infinity}}, {"INFINITY_SIGN", V{infinity_sign}},
                    {"ZERO_SIGN", V{zero_sign}}};
        });
    // The sum of two numbers is exact when it is tiny: no underflow.
    const auto out = resultStep(b, l, f, rm, mode,
        {bitOf(order, "LARGE_SIGN"), norm.at("FIELD"), norm.at("KEPT"), bitOf(norm, "GUARD"), bitOf(norm, "STICKY"), nullptr,
         bitOf(special, "NAN"), bitOf(special, "INVALID"), bitOf(special, "INFINITY"), bitOf(special, "INFINITY_SIGN"),
         bitOf(norm, "ZERO_SUM"), bitOf(special, "ZERO_SIGN")});
    l.drive(out.y, getOutputPinDynamic("Y"));
    l.drive(out.flags, getOutputPin<5>("FLAGS"));
    l.finish();
}

FloatMultiplier::FloatMultiplier(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { binaryPins(p, format, false); }), format_(format), type_(typeOf("FloatMultiplier", format)) {}


void FloatMultiplier::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto f = format_;
    const size_t E = f.exponent_bits, Pn = f.fraction_bits + 1;
    const auto rm = l.split(getInputPin<3>("RM"));
    const auto mode = modeStep(b, l, rm);
    const auto a = unpackStep(b, l, "UNPACK_A", l.split(getInputPinDynamic("A")), f);
    const auto bo = unpackStep(b, l, "UNPACK_B", l.split(getInputPinDynamic("B")), f);
    const auto sign = l.lx({a.sign, bo.sign});
    // The exact significand product (2P bits).
    auto multiplier = b.addNewComponent<SignificandMultiplier>("PRODUCT", Pn);
    l.wire(l.join(a.significand), multiplier->getInputPinDynamic("A"));
    l.wire(l.join(bo.significand), multiplier->getInputPinDynamic("B"));
    const auto product = l.split(multiplier->getOutputPinDynamic("PRODUCT"));
    // T = ea + eb − bias, signed in E + 2 bits.
    const auto exponent = step(b, l, "EXPONENT", typeOf("FloatMultiplierExponent", f),
        {{"A_EXPONENT", a.effective}, {"B_EXPONENT", bo.effective}}, {{"T", E + 2}},
        [f, E](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto no_carry = g.bit(false);
            const auto exponent_sum = addWide(g, in.at("A_EXPONENT"), in.at("B_EXPONENT"), no_carry);
            const auto bias = constantBits(g, uint64_t(f.bias()), E + 2);
            const auto sum_wide = widen(g, exponent_sum, E + 2);
            return {{"T", subtractWide(g, sum_wide, bias).first}};
        });
    const auto n = normalizeStep(b, l, product, exponent.at("T"), E);
    const auto bits = roundingBitsStep(b, l, n.bits, n.lost, &mode, sign, Pn);
    const auto special = step(b, l, "SPECIALS", "FloatMultiplierSpecials",
        {{"A_ZERO", V{a.zero}}, {"B_ZERO", V{bo.zero}}, {"A_INFINITY", V{a.infinity}}, {"B_INFINITY", V{bo.infinity}},
         {"A_NAN", V{a.nan}}, {"B_NAN", V{bo.nan}}, {"A_SIGNALLING", V{a.signalling}}, {"B_SIGNALLING", V{bo.signalling}}},
        {{"NAN", 1}, {"INVALID", 1}, {"INFINITY", 1}, {"ZERO", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto a_inf_b_zero = g.land({bitOf(in, "A_INFINITY"), bitOf(in, "B_ZERO")});
            const auto a_zero_b_inf = g.land({bitOf(in, "A_ZERO"), bitOf(in, "B_INFINITY")});
            const auto clash = g.lor({a_inf_b_zero, a_zero_b_inf});
            const auto nan = g.any({bitOf(in, "A_NAN"), bitOf(in, "B_NAN"), clash});
            const auto invalid = g.any({bitOf(in, "A_SIGNALLING"), bitOf(in, "B_SIGNALLING"), clash});
            const auto not_nan = g.inv(nan);
            const auto some_infinite = g.lor({bitOf(in, "A_INFINITY"), bitOf(in, "B_INFINITY")});
            const auto infinity = g.land({some_infinite, not_nan});
            const auto not_infinity = g.inv(some_infinite);
            const auto some_zero = g.lor({bitOf(in, "A_ZERO"), bitOf(in, "B_ZERO")});
            const auto zero = g.all({some_zero, not_nan, not_infinity});
            return {{"NAN", V{nan}}, {"INVALID", V{invalid}}, {"INFINITY", V{infinity}}, {"ZERO", V{zero}}};
        });
    const auto out = resultStep(b, l, f, rm, mode,
        {sign, n.field, bits.kept, bits.guard, bits.sticky, bits.tiny, bitOf(special, "NAN"), bitOf(special, "INVALID"),
         bitOf(special, "INFINITY"), sign, bitOf(special, "ZERO"), sign});
    l.drive(out.y, getOutputPinDynamic("Y"));
    l.drive(out.flags, getOutputPin<5>("FLAGS"));
    l.finish();
}

FloatFma::FloatFma(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { fmaPins(p, format); }), format_(format), type_(typeOf("FloatFma", format)) {}

namespace {
// Window (least significant first): bits 0–1 below the product, the
// normalized product at 2 … 2P + 1, room above up to 3P + 3; the addend
// starts at the top (its leading place at 3P + 3) and shifts right by
// P + 2 + EP − EC, not less than 0 (an addend that far above leaves the
// product below a quarter of its last place, where it still rounds the same
// way). One more bit for the carry or the sign of the difference.
// Three cut points for the pipelined form: after the product (stage 1),
// after the sum (stage 2), after normalization (stage 3).
Finished buildFma(ComponentBuilder& b, Logic& l, IOComponent& self, fp::Format f, Stager& st) {
    const size_t E = f.exponent_bits, Pn = f.fraction_bits + 1;
    const size_t window = 3 * Pn + 4, width = window + 1;
    const size_t ew = E + 3;   // signed exponents
    auto rm = l.split(self.getInputPin<3>("RM"));
    const auto c_bits = l.split(self.getInputPinDynamic("C"));
    const auto a = unpackStep(b, l, "UNPACK_A", l.split(self.getInputPinDynamic("A")), f);
    const auto bo = unpackStep(b, l, "UNPACK_B", l.split(self.getInputPinDynamic("B")), f);
    const auto c = unpackStep(b, l, "UNPACK_C", c_bits, f);
    // Signs and special cases, from the operands alone (RISC-V: ∞ × 0 is
    // invalid even with a quiet NaN addend).
    const auto special = step(b, l, "SPECIALS", "FloatFmaSpecials",
        {{"A_SIGN", V{a.sign}}, {"B_SIGN", V{bo.sign}}, {"C_SIGN", V{c.sign}}, {"NEG_PRODUCT", V{self.getInputPin("NEG_PRODUCT")}},
         {"NEG_ADDEND", V{self.getInputPin("NEG_ADDEND")}}, {"A_ZERO", V{a.zero}}, {"B_ZERO", V{bo.zero}},
         {"A_INFINITY", V{a.infinity}}, {"B_INFINITY", V{bo.infinity}}, {"C_INFINITY", V{c.infinity}}, {"A_NAN", V{a.nan}},
         {"B_NAN", V{bo.nan}}, {"C_NAN", V{c.nan}}, {"A_SIGNALLING", V{a.signalling}}, {"B_SIGNALLING", V{bo.signalling}},
         {"C_SIGNALLING", V{c.signalling}}},
        {{"PRODUCT_SIGN", 1}, {"ADDEND_SIGN", 1}, {"NAN", 1}, {"INVALID", 1}, {"INFINITY", 1}, {"INFINITY_SIGN", 1},
         {"PRODUCT_ZERO", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto product_sign_ab = g.lx({bitOf(in, "A_SIGN"), bitOf(in, "B_SIGN")});
            const auto product_sign = g.lx({product_sign_ab, bitOf(in, "NEG_PRODUCT")});
            const auto addend_sign = g.lx({bitOf(in, "C_SIGN"), bitOf(in, "NEG_ADDEND")});
            const auto a_inf_b_zero = g.land({bitOf(in, "A_INFINITY"), bitOf(in, "B_ZERO")});
            const auto a_zero_b_inf = g.land({bitOf(in, "A_ZERO"), bitOf(in, "B_INFINITY")});
            const auto clash = g.lor({a_inf_b_zero, a_zero_b_inf});
            // An infinite product (a NaN operand makes the product a NaN instead).
            const auto some_infinite_factor = g.lor({bitOf(in, "A_INFINITY"), bitOf(in, "B_INFINITY")});
            const auto factor_nan = g.lor({bitOf(in, "A_NAN"), bitOf(in, "B_NAN")});
            const auto no_factor_nan = g.inv(factor_nan);
            const auto product_infinite = g.land({some_infinite_factor, no_factor_nan});
            const auto subtracting_signs = g.lx({product_sign, addend_sign});
            const auto infinities = g.land({product_infinite, bitOf(in, "C_INFINITY")});
            const auto infinity_clash = g.land({infinities, subtracting_signs});
            const auto nan = g.any({bitOf(in, "A_NAN"), bitOf(in, "B_NAN"), bitOf(in, "C_NAN"), clash, infinity_clash});
            const auto invalid = g.any({bitOf(in, "A_SIGNALLING"), bitOf(in, "B_SIGNALLING"), bitOf(in, "C_SIGNALLING"), clash,
                                        infinity_clash});
            const auto not_nan = g.inv(nan);
            const auto some_infinite = g.lor({product_infinite, bitOf(in, "C_INFINITY")});
            const auto infinity = g.land({some_infinite, not_nan});
            const auto infinity_sign = g.choose({product_infinite, addend_sign, product_sign});
            const auto product_zero = g.lor({bitOf(in, "A_ZERO"), bitOf(in, "B_ZERO")});
            return {{"PRODUCT_SIGN", V{product_sign}}, {"ADDEND_SIGN", V{addend_sign}}, {"NAN", V{nan}}, {"INVALID", V{invalid}},
                    {"INFINITY", V{infinity}}, {"INFINITY_SIGN", V{infinity_sign}}, {"PRODUCT_ZERO", V{product_zero}}};
        });
    auto product_sign = bitOf(special, "PRODUCT_SIGN");
    auto addend_sign = bitOf(special, "ADDEND_SIGN");
    auto nan = bitOf(special, "NAN");
    auto invalid = bitOf(special, "INVALID");
    auto infinity = bitOf(special, "INFINITY");
    auto infinity_sign = bitOf(special, "INFINITY_SIGN");
    auto product_zero = bitOf(special, "PRODUCT_ZERO");
    auto c_zero = c.zero;
    // A zero product leaves the addend exact (Y is C with the addend's sign).
    V addend_out = slice(c_bits, 0, f.width() - 1);
    addend_out.push_back(addend_sign);
    // The product, normalized (its leading 1 at bit 2P − 1), and its exponent
    // EP = ea + eb − bias + 1 − lz, signed.
    const auto product = step(b, l, "PRODUCT", typeOf("FloatFmaProduct", f),
        {{"A_SIGNIFICAND", a.significand}, {"B_SIGNIFICAND", bo.significand}, {"A_EXPONENT", a.effective}, {"B_EXPONENT", bo.effective}},
        {{"NORMALIZED", 2 * Pn}, {"EP", ew}},
        [f, Pn, ew](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            auto multiplier = gb.addNewComponent<SignificandMultiplier>("MULTIPLY", Pn);
            g.wire(g.join(in.at("A_SIGNIFICAND")), multiplier->getInputPinDynamic("A"));
            g.wire(g.join(in.at("B_SIGNIFICAND")), multiplier->getInputPinDynamic("B"));
            const auto bits = g.split(multiplier->getOutputPinDynamic("PRODUCT"));
            const auto lz = countLeadingZeros(gb, g, bits, "ZEROS");
            const auto normalized = shiftLeft(gb, g, bits, lz, "LEFT");
            const auto one = g.bit(true);
            const auto exponent_sum = addWide(g, in.at("A_EXPONENT"), in.at("B_EXPONENT"), one);            // ea + eb + 1
            const auto bias = constantBits(g, uint64_t(f.bias()), ew);
            const auto sum_wide = widen(g, exponent_sum, ew);
            const auto ep_before = subtractWide(g, sum_wide, bias).first;
            const auto lz_wide = widen(g, lz, ew);
            const auto ep = subtractWide(g, ep_before, lz_wide).first;
            return {{"NORMALIZED", normalized}, {"EP", ep}};
        });
    auto normalized = product.at("NORMALIZED");
    auto ep = product.at("EP");
    auto ec = widen(l, c.effective, ew);
    auto c_significand = c.significand;
    st.cut({&rm, &normalized, &ep, &ec, &c_significand, &addend_out},
           {&product_sign, &addend_sign, &nan, &invalid, &infinity, &infinity_sign, &product_zero, &c_zero});
    // The addend shifted right by P + 2 + EP − EC (not below 0) in a window
    // of 3P + 4 bits, then the sum or difference and its magnitude.
    const auto sum = step(b, l, "SUM", typeOf("FloatFmaSum", f),
        {{"NORMALIZED", normalized}, {"EP", ep}, {"EC", ec}, {"C_SIGNIFICAND", c_significand}, {"PRODUCT_SIGN", V{product_sign}},
         {"ADDEND_SIGN", V{addend_sign}}},
        {{"MAGNITUDE", width}, {"T", ew}, {"SIGN", 1}, {"SUBTRACTING", 1}},
        [Pn, ew, window, width](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const auto& ep_in = in.at("EP");
            const auto& ec_in = in.at("EC");
            const auto p2 = constantBits(g, Pn + 2, ew);
            const auto no_carry = g.bit(false);
            const auto ep_p2 = slice(addWide(g, ep_in, p2, no_carry), 0, ew);   // EP + P + 2
            const auto shift_signed = subtractWide(g, ep_p2, ec_in).first;
            const auto above = shift_signed.back();
            const auto zero_ew = constantBits(g, 0, ew);
            const auto shift = choose(g, above, shift_signed, zero_ew);
            V addend_top = constantBits(g, 0, 2 * Pn + 4);
            addend_top = concat(addend_top, in.at("C_SIGNIFICAND"));
            const auto [aligned, addend_lost] = alignRight(gb, g, addend_top, slice(shift, 0, ew - 1), "ALIGN");
            V addend = aligned;
            addend[0] = g.lor({aligned[0], addend_lost});
            V product_window = constantBits(g, 0, 2);
            product_window = concat(product_window, in.at("NORMALIZED"));
            product_window = widen(g, product_window, window);
            const auto product_sign_in = bitOf(in, "PRODUCT_SIGN");
            const auto addend_sign_in = bitOf(in, "ADDEND_SIGN");
            const auto subtracting = g.lx({product_sign_in, addend_sign_in});
            const auto addend_w = widen(g, addend, width);
            const auto operand = xorWith(g, addend_w, subtracting);
            const auto product_w = widen(g, product_window, width);
            const auto raw = slice(addWide(g, product_w, operand, subtracting), 0, width);
            const auto negative = g.land({raw[width - 1], subtracting});
            const auto flipped = xorWith(g, raw, negative);
            const auto zero_w = constantBits(g, 0, width);
            const auto magnitude = slice(addWide(g, flipped, zero_w, negative), 0, width);
            const auto sign = g.choose({negative, product_sign_in, addend_sign_in});
            // The window's top bit is exponent ET = EP + P + 3, or EC + 1 when
            // the addend was too far above to shift; T = ET − 1 for the normalizer.
            const auto t = choose(g, above, ep_p2, ec_in);
            return {{"MAGNITUDE", magnitude}, {"T", t}, {"SIGN", V{sign}}, {"SUBTRACTING", V{subtracting}}};
        });
    auto magnitude = sum.at("MAGNITUDE");
    auto t = sum.at("T");
    auto sign = bitOf(sum, "SIGN");
    auto subtracting = bitOf(sum, "SUBTRACTING");
    st.cut({&rm, &magnitude, &t, &addend_out},
           {&sign, &subtracting, &product_sign, &nan, &invalid, &infinity, &infinity_sign, &product_zero, &c_zero});
    auto mode = modeStep(b, l, rm);
    const auto sum_test = zeroStep(b, l, magnitude, "SUM_ZERO");
    auto all_zero = sum_test.zero;
    const auto n = normalizeStep(b, l, magnitude, t, E);
    const auto bits = roundingBitsStep(b, l, n.bits, n.lost, &mode, sign, Pn);
    auto kept = bits.kept;
    auto sticky = bits.sticky;
    auto guard = bits.guard;
    auto tiny = bits.tiny;
    auto field = n.field;
    st.cut({&rm, &kept, &field, &addend_out},
           {&guard, &sticky, &tiny, &all_zero, &sign, &subtracting, &product_sign, &nan, &invalid, &infinity, &infinity_sign,
            &product_zero, &c_zero});
    if (st.on()) mode = modeStep(b, l, rm, "MODE_FINAL");
    // An exact zero, its sign, and a zero product passing C through.
    const auto zero_rules = step(b, l, "ZERO_RULES", "FloatFmaZeroRules",
        {{"ALL_ZERO", V{all_zero}}, {"NAN", V{nan}}, {"INFINITY", V{infinity}}, {"PRODUCT_ZERO", V{product_zero}},
         {"C_ZERO", V{c_zero}}, {"SUBTRACTING", V{subtracting}}, {"PRODUCT_SIGN", V{product_sign}}, {"DOWN", V{mode.down}}},
        {{"ZERO", 1}, {"ZERO_SIGN", 1}, {"PASS", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto not_nan = g.inv(bitOf(in, "NAN"));
            const auto not_infinite = g.inv(bitOf(in, "INFINITY"));
            const auto exact_zero = g.all({bitOf(in, "ALL_ZERO"), not_nan, not_infinite});
            const auto both_zero = g.land({bitOf(in, "PRODUCT_ZERO"), bitOf(in, "C_ZERO")});
            const auto zero = g.lor({exact_zero, both_zero});
            const auto same = g.inv(bitOf(in, "SUBTRACTING"));
            const auto zero_sign = g.choose({same, bitOf(in, "DOWN"), bitOf(in, "PRODUCT_SIGN")});
            const auto not_c_zero = g.inv(bitOf(in, "C_ZERO"));
            const auto pass = g.all({bitOf(in, "PRODUCT_ZERO"), not_c_zero, not_nan, not_infinite});
            return {{"ZERO", V{zero}}, {"ZERO_SIGN", V{zero_sign}}, {"PASS", V{pass}}};
        });
    Finish fin{sign, field, kept, guard, sticky, tiny, nan, invalid, infinity, infinity_sign, bitOf(zero_rules, "ZERO"),
               bitOf(zero_rules, "ZERO_SIGN"), bitOf(zero_rules, "PASS"), addend_out};
    return resultStep(b, l, f, rm, mode, fin);
}
} // namespace

void FloatFma::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    Stager combinational;
    const auto out = buildFma(b, l, *this, format_, combinational);
    l.drive(out.y, getOutputPinDynamic("Y"));
    l.drive(out.flags, getOutputPin<5>("FLAGS"));
    l.finish();
}

namespace {
size_t fmaLatency(fp::Format f) { return f == fp::FP16 ? 6 : 4; }
void pipelinedFmaPins(IOComponent* p, fp::Format f) {
    p->addPin("CLK", PinType::INPUT);
    p->addPin("RST", PinType::INPUT);
    fmaPins(p, f);
    p->addPin("VALID_IN", PinType::INPUT);
    p->addPin("VALID_OUT", PinType::OUTPUT);
}
} // namespace

FloatFmaPipelined::FloatFmaPipelined(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { pipelinedFmaPins(p, format); }), format_(format),
      type_(typeOf("FloatFmaPipelined", format)) {}

size_t FloatFmaPipelined::latency() const { return fmaLatency(format_); }

// Three registers inside the datapath and one on the output: Y appears four
// edges after its operands (Volta's FFMA). The FP16 form, whose datapath has
// fewer gate levels, adds two delay registers to match Volta's HFMA2 (six).
void FloatFmaPipelined::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    Stager st;
    st.l = &l;
    st.clk = getInputPin("CLK");
    st.rst = getInputPin("RST");
    auto out = buildFma(b, l, *this, format_, st);
    V valid{getInputPin("VALID_IN")};
    // VALID travels beside the operands through the same number of stages.
    Stager valid_stages = st;
    valid_stages.stage = 100;
    for (size_t k = 0; k < 3; ++k) valid_stages.cut({&valid});
    for (size_t k = st.stage; k < latency(); ++k) st.cut({&out.y, &out.flags, &valid});
    l.drive(out.y, getOutputPinDynamic("Y"));
    l.drive(out.flags, getOutputPin<5>("FLAGS"));
    l.wire(valid[0], getOutputPin("VALID_OUT"));
    l.finish();
}

namespace {
void divSqrtPins(IOComponent* p, fp::Format f) {
    for (auto n : {"CLK", "RST", "START", "OP"}) p->addPin(n, PinType::INPUT);
    p->addPinDynamic("A", PinType::INPUT, f.width());
    p->addPinDynamic("B", PinType::INPUT, f.width());
    p->addPin<3>("RM", PinType::INPUT);
    p->addPin("TAKE", PinType::INPUT);
    p->addPin("BUSY", PinType::OUTPUT);
    p->addPin("DONE", PinType::OUTPUT);
    p->addPinDynamic("Y", PinType::OUTPUT, f.width());
    p->addPin<5>("FLAGS", PinType::OUTPUT);
}
} // namespace

FloatDivSqrt::FloatDivSqrt(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { divSqrtPins(p, format); }), format_(format),
      type_(typeOf("FloatDivSqrt", format)) {}

size_t FloatDivSqrt::steps() const { return format_.fraction_bits + 4; }

// At START: both significands normalized (subnormals by their leading
// zeros), the result exponent and the special cases computed and held.
// Then P + 2 recurrence steps, one per edge:
//   divide:      q = R >= D;  R = (q ? R − D : R) << 1
//   square root: R = R << 2 | next two radicand bits; T = Q << 2 | 1;
//                q = R >= T;  R = q ? R − T : R
//   Q = Q << 1 | q.
// The radicand is the significand (doubled for an odd exponent) times
// 2^(P+3), so the root has P + 2 bits with its leading 1 on top.
void FloatDivSqrt::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto f = format_;
    const size_t E = f.exponent_bits, Pn = f.fraction_bits + 1;
    const size_t ew = E + 3, rw = Pn + 5, qw = Pn + 2, mw = 2 * Pn + 4;
    const auto clk = getInputPin("CLK"), rst = getInputPin("RST");
    const auto a = unpackStep(b, l, "UNPACK_A", l.split(getInputPinDynamic("A")), f);
    const auto bo = unpackStep(b, l, "UNPACK_B", l.split(getInputPinDynamic("B")), f);
    const auto op = getInputPin("OP");
    const size_t cw = bitsFor(Pn + 2);
    // Registers are made first (their Q feeds the logic), then their D.
    const auto one = l.bit(true);
    auto busy_reg = l.reg("BUSY", 1, clk, rst, one);
    auto done_reg = l.reg("DONE", 1, clk, rst, one);
    const auto busy_q = busy_reg->getOutputPinDynamic("Q");
    const auto done_q = done_reg->getOutputPinDynamic("Q");
    const auto idle = l.inv(busy_q);
    const auto accept = l.land({getInputPin("START"), idle});
    const auto load_or_step = l.lor({accept, busy_q});
    // At START: both significands normalized (subnormals by their leading
    // zeros), the result's T, the radicand and the special cases.
    const auto start = step(b, l, "START", typeOf("FloatDivSqrtStart", f),
        {{"OP", V{op}}, {"A_SIGNIFICAND", a.significand}, {"B_SIGNIFICAND", bo.significand}, {"A_EXPONENT", a.effective},
         {"B_EXPONENT", bo.effective}, {"A_SIGN", V{a.sign}}, {"B_SIGN", V{bo.sign}}, {"A_ZERO", V{a.zero}}, {"B_ZERO", V{bo.zero}},
         {"A_INFINITY", V{a.infinity}}, {"B_INFINITY", V{bo.infinity}}, {"A_NAN", V{a.nan}}, {"B_NAN", V{bo.nan}},
         {"A_SIGNALLING", V{a.signalling}}, {"B_SIGNALLING", V{bo.signalling}}},
        {{"A_NORMALIZED", Pn}, {"B_NORMALIZED", Pn}, {"T", ew}, {"RADICAND", mw}, {"SPECIALS", 7}},
        [f, Pn, ew](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const auto op_in = bitOf(in, "OP");
            const auto not_op = g.inv(op_in);
            const auto a_lz = countLeadingZeros(gb, g, in.at("A_SIGNIFICAND"), "A_ZEROS");
            const auto b_lz = countLeadingZeros(gb, g, in.at("B_SIGNIFICAND"), "B_ZEROS");
            const auto a_norm = shiftLeft(gb, g, in.at("A_SIGNIFICAND"), a_lz, "A_NORMALIZE");
            const auto b_norm = shiftLeft(gb, g, in.at("B_SIGNIFICAND"), b_lz, "B_NORMALIZE");
            const auto a_lz_wide = widen(g, a_lz, ew);
            const auto a_effective_wide = widen(g, in.at("A_EXPONENT"), ew);
            const auto ea = subtractWide(g, a_effective_wide, a_lz_wide).first;   // normalized exponents
            const auto b_lz_wide = widen(g, b_lz, ew);
            const auto b_effective_wide = widen(g, in.at("B_EXPONENT"), ew);
            const auto eb = subtractWide(g, b_effective_wide, b_lz_wide).first;
            // T for the normalizer: divide ea − eb + bias − 1; root (ea − bias,
            // made even) / 2 + bias − 1.
            const auto bias = constantBits(g, uint64_t(f.bias()), ew);
            const auto bias_less_one = constantBits(g, uint64_t(f.bias() - 1), ew);
            const auto difference = subtractWide(g, ea, eb).first;
            const auto no_carry = g.bit(false);
            const auto t_div = slice(addWide(g, difference, bias_less_one, no_carry), 0, ew);
            const auto odd = g.lx({ea[0], bias[0]});              // ea − bias odd
            const auto unbiased = subtractWide(g, ea, bias).first;
            const auto odd_wide = widen(g, V{odd}, ew);
            const auto even = subtractWide(g, unbiased, odd_wide).first;
            V half = slice(even, 1, ew - 1);
            half.push_back(even.back());                           // arithmetic shift right
            const auto t_sqrt = slice(addWide(g, half, bias_less_one, no_carry), 0, ew);
            const auto t_start = choose(g, op_in, t_div, t_sqrt);
            // Radicand: the significand doubled when odd, times 2^(P+3).
            const auto radicand_shifted = concat(V{g.bit(false)}, a_norm);
            const auto radicand_plain = widen(g, a_norm, Pn + 1);
            const auto radicand_sig = choose(g, odd, radicand_plain, radicand_shifted);
            V radicand = constantBits(g, 0, Pn + 3);
            radicand = concat(radicand, radicand_sig);                                    // 2P + 4 bits
            // Specials.
            const auto a_zero = bitOf(in, "A_ZERO"), b_zero = bitOf(in, "B_ZERO"), a_inf = bitOf(in, "A_INFINITY"),
                       b_inf = bitOf(in, "B_INFINITY"), a_nan = bitOf(in, "A_NAN"), b_nan = bitOf(in, "B_NAN"),
                       a_sign = bitOf(in, "A_SIGN");
            const auto both_inf = g.land({a_inf, b_inf});
            const auto both_zero = g.land({a_zero, b_zero});
            const auto div_nan = g.any({a_nan, b_nan, both_inf, both_zero});
            const auto div_invalid = g.any({bitOf(in, "A_SIGNALLING"), bitOf(in, "B_SIGNALLING"), both_inf, both_zero});
            const auto a_special = g.any({a_zero, a_inf, a_nan});
            const auto a_finite_nonzero = g.inv(a_special);
            const auto div_by_zero = g.land({b_zero, a_finite_nonzero});
            const auto div_inf_any = g.lor({a_inf, div_by_zero});
            const auto not_div_nan = g.inv(div_nan);
            const auto div_inf = g.land({div_inf_any, not_div_nan});
            const auto div_zero_any = g.lor({a_zero, b_inf});
            const auto not_div_nan_2 = g.inv(div_nan);
            const auto div_zero = g.land({div_zero_any, not_div_nan_2});
            const auto a_nonzero = g.inv(a_zero);
            const auto negative_nonzero = g.land({a_sign, a_nonzero});
            const auto sqrt_nan = g.lor({a_nan, negative_nonzero});
            const auto a_not_nan = g.inv(a_nan);
            const auto sqrt_invalid_value = g.land({negative_nonzero, a_not_nan});
            const auto sqrt_invalid = g.lor({bitOf(in, "A_SIGNALLING"), sqrt_invalid_value});
            const auto a_positive = g.inv(a_sign);
            const auto sqrt_inf = g.land({a_inf, a_positive});
            const auto div_sign = g.lx({a_sign, bitOf(in, "B_SIGN")});
            V specials{g.choose({op_in, div_nan, sqrt_nan}), g.choose({op_in, div_invalid, sqrt_invalid}), g.choose({op_in, div_inf, sqrt_inf}),
                       g.choose({op_in, div_zero, a_zero}), g.land({div_by_zero, not_op}), g.choose({op_in, div_sign, g.bit(false)}),
                       g.choose({op_in, div_sign, a_sign})};
            return {{"A_NORMALIZED", a_norm}, {"B_NORMALIZED", b_norm}, {"T", t_start}, {"RADICAND", radicand}, {"SPECIALS", specials}};
        });
    // Held state: op, rm, specials, T, D, and the recurrence registers.
    const auto rm_in = l.split(getInputPin<3>("RM"));
    V held_in = concat(V{op}, rm_in);
    held_in = concat(held_in, start.at("SPECIALS"));
    held_in = concat(held_in, start.at("T"));
    held_in = concat(held_in, start.at("B_NORMALIZED"));
    const auto held = registerBits(l, "HELD", held_in, clk, rst, accept);
    const auto held_op = held[0];
    const V rm = slice(held, 1, 3);
    const auto nan = held[4], invalid = held[5], infinity = held[6], zero = held[7], divide_by_zero = held[8], sign = held[9],
               zero_sign = held[10];
    const V t = slice(held, 11, ew);
    const V divisor = slice(held, 11 + ew, Pn);
    // Recurrence registers: remainder R, quotient Q, radicand M, count
    // (made first; their D is wired once the next state is built).
    std::vector<std::shared_ptr<IOComponent>> regs;
    const auto makeReg = [&](const std::string& name, size_t width) {
        V q;
        for (size_t first = 0, k = 0; first < width; ++k) {
            const size_t take = std::min<size_t>(32, width - first);
            const size_t w = take <= 5 ? take : take <= 8 ? 8 : take <= 16 ? 16 : 32;
            auto reg = l.reg(width <= 32 ? name : name + "_" + std::to_string(k), w, clk, rst, load_or_step);
            regs.push_back(reg);
            const auto bits = l.split(reg->getOutputPinDynamic("Q"));
            q.insert(q.end(), bits.begin(), bits.begin() + take);
            first += take;
        }
        return q;
    };
    const auto wireReg = [&](const std::string& name, const V& d) {
        size_t first = 0;
        for (auto& reg : regs) {
            if (reg->getName().rfind(name, 0) != 0) continue;
            const size_t w = reg->getInputPinDynamic("D")->getWidth();
            const size_t take = std::min(w, d.size() - first);
            l.wire(l.join(widen(l, slice(d, first, take), w)), reg->getInputPinDynamic("D"));
            first += take;
        }
    };
    const auto R = makeReg("REMAINDER", rw);
    const auto Q = makeReg("QUOTIENT", qw);
    const auto M = makeReg("RADICAND", mw);
    const auto count = makeReg("COUNT", cw);
    // One recurrence step:
    //   divide:      q = R >= D;  R = (q ? R − D : R) << 1
    //   square root: R = R << 2 | next two radicand bits; T = Q << 2 | 1;
    //                q = R >= T;  R = q ? R − T : R
    //   Q = Q << 1 | q.
    const auto next = step(b, l, "RECURRENCE", typeOf("FloatDivSqrtStep", f),
        {{"OP", V{held_op}}, {"R", R}, {"Q", Q}, {"M", M}, {"DIVISOR", divisor}}, {{"R_NEXT", rw}, {"Q_NEXT", qw}, {"M_NEXT", mw}},
        [rw, qw, mw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& r = in.at("R");
            const auto& q = in.at("Q");
            const auto& m = in.at("M");
            const auto op_in = bitOf(in, "OP");
            const auto d_w = widen(g, in.at("DIVISOR"), rw);
            const auto [r_minus_d, r_ge_d] = subtractWide(g, r, d_w);
            const auto r_div_kept = choose(g, r_ge_d, r, r_minus_d);
            V r_div_next{g.bit(false)};
            r_div_next = concat(r_div_next, slice(r_div_kept, 0, rw - 1));
            V r2{m[mw - 2], m[mw - 1]};
            r2 = concat(r2, slice(r, 0, rw - 2));
            const auto trial_one = g.bit(true);
            const auto trial_zero = g.bit(false);
            V trial{trial_one, trial_zero};
            trial = concat(trial, slice(q, 0, rw - 2 < qw ? rw - 2 : qw));
            trial = widen(g, trial, rw);
            const auto [r2_minus_t, r2_ge_t] = subtractWide(g, r2, trial);
            const auto r_sqrt_next = choose(g, r2_ge_t, r2, r2_minus_t);
            const auto bit = g.choose({op_in, r_ge_d, r2_ge_t});
            const auto r_step = choose(g, op_in, r_div_next, r_sqrt_next);
            V q_step{bit};
            q_step = concat(q_step, slice(q, 0, qw - 1));
            const auto m_low = g.bit(false);
            V m_step{m_low, m_low};
            m_step = concat(m_step, slice(m, 0, mw - 2));
            return {{"R_NEXT", r_step}, {"Q_NEXT", q_step}, {"M_NEXT", m_step}};
        });
    // At START the registers load (R = A's significand or 0, Q = 0, M = the
    // radicand, the count 0); otherwise they take the step and count up.
    const auto load = step(b, l, "LOAD", typeOf("FloatDivSqrtLoad", f),
        {{"ACCEPT", V{accept}}, {"OP", V{op}}, {"R_NEXT", next.at("R_NEXT")}, {"Q_NEXT", next.at("Q_NEXT")},
         {"M_NEXT", next.at("M_NEXT")}, {"A_NORMALIZED", start.at("A_NORMALIZED")}, {"RADICAND", start.at("RADICAND")},
         {"COUNT", count}},
        {{"R_D", rw}, {"Q_D", qw}, {"M_D", mw}, {"COUNT_D", cw}},
        [rw, qw, cw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto accept_in = bitOf(in, "ACCEPT");
            const auto r_zero = constantBits(g, 0, rw);
            const auto r_dividend = widen(g, in.at("A_NORMALIZED"), rw);
            const auto r_load = choose(g, bitOf(in, "OP"), r_dividend, r_zero);
            const auto r_d = choose(g, accept_in, in.at("R_NEXT"), r_load);
            const auto q_zero = constantBits(g, 0, qw);
            const auto q_d = choose(g, accept_in, in.at("Q_NEXT"), q_zero);
            const auto m_d = choose(g, accept_in, in.at("M_NEXT"), in.at("RADICAND"));
            const auto one = g.bit(true);
            const auto count_zero = constantBits(g, 0, cw);
            const auto count_up = slice(addWide(g, in.at("COUNT"), count_zero, one), 0, cw);
            const auto count_d = choose(g, accept_in, count_up, count_zero);
            return {{"R_D", r_d}, {"Q_D", q_d}, {"M_D", m_d}, {"COUNT_D", count_d}};
        });
    wireReg("REMAINDER", load.at("R_D"));
    wireReg("QUOTIENT", load.at("Q_D"));
    wireReg("RADICAND", load.at("M_D"));
    wireReg("COUNT", load.at("COUNT_D"));
    // Busy for P + 2 steps; DONE until TAKE.
    const auto control = step(b, l, "CONTROL", typeOf("FloatDivSqrtControl", f),
        {{"COUNT", count}, {"BUSY", V{busy_q}}, {"DONE", V{done_q}}, {"ACCEPT", V{accept}}, {"TAKE", V{getInputPin("TAKE")}}},
        {{"BUSY_D", 1}, {"DONE_D", 1}},
        [Pn, cw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto last_count = constantBits(g, Pn + 1, cw);
            const auto at_last = g.equal({in.at("COUNT"), last_count});
            const auto finishing = g.land({bitOf(in, "BUSY"), at_last});
            const auto not_finishing = g.inv(finishing);
            const auto stay_busy = g.land({bitOf(in, "BUSY"), not_finishing});
            const auto busy_d = g.lor({bitOf(in, "ACCEPT"), stay_busy});
            const auto not_take = g.inv(bitOf(in, "TAKE"));
            const auto not_accept = g.inv(bitOf(in, "ACCEPT"));
            const auto keep_done = g.all({bitOf(in, "DONE"), not_take, not_accept});
            const auto done_d = g.lor({finishing, keep_done});
            return {{"BUSY_D", V{busy_d}}, {"DONE_D", V{done_d}}};
        });
    l.wire(bitOf(control, "BUSY_D"), busy_reg->getInputPinDynamic("D"));
    l.wire(bitOf(control, "DONE_D"), done_reg->getInputPinDynamic("D"));
    // The result, from the held state.
    const auto mode = modeStep(b, l, rm);
    const auto remainder = zeroStep(b, l, R, "REMAINDER_ZERO");
    const auto n = normalizeStep(b, l, Q, t, E);
    const auto lost = l.lor({n.lost, remainder.any});
    const auto bits = roundingBitsStep(b, l, n.bits, lost, &mode, sign, Pn);
    Finish fin{sign, n.field, bits.kept, bits.guard, bits.sticky, bits.tiny, nan, invalid, infinity, sign, zero, zero_sign};
    auto out = resultStep(b, l, f, rm, mode, fin);
    out.flags[3] = divide_by_zero;
    l.drive(out.y, getOutputPinDynamic("Y"));
    l.drive(out.flags, getOutputPin<5>("FLAGS"));
    l.wire(busy_q, getOutputPin("BUSY"));
    l.wire(done_q, getOutputPin("DONE"));
    l.finish();
}

namespace {
void dotPins(IOComponent* p, size_t k) {
    for (size_t i = 0; i < k; ++i) p->addPin<16>("A_" + std::to_string(i), PinType::INPUT);
    for (size_t i = 0; i < k; ++i) p->addPin<16>("B_" + std::to_string(i), PinType::INPUT);
    p->addPin<32>("C", PinType::INPUT);
    p->addPin<32>("D", PinType::OUTPUT);
}
void tensorPins(IOComponent* p, size_t m, size_t n, size_t k) {
    p->addPin("CLK", PinType::INPUT);
    p->addPin("RST", PinType::INPUT);
    p->addPin("VALID_IN", PinType::INPUT);
    for (size_t i = 0; i < m; ++i) p->addPinDynamic("A_ROW_" + std::to_string(i), PinType::INPUT, 16 * k);
    for (size_t j = 0; j < n; ++j) p->addPinDynamic("B_COL_" + std::to_string(j), PinType::INPUT, 16 * k);
    for (size_t i = 0; i < m; ++i)
        for (size_t j = 0; j < n; ++j) p->addPin<32>("C_" + std::to_string(i) + "_" + std::to_string(j), PinType::INPUT);
    for (size_t i = 0; i < m; ++i)
        for (size_t j = 0; j < n; ++j) p->addPin<32>("D_" + std::to_string(i) + "_" + std::to_string(j), PinType::OUTPUT);
    p->addPin("VALID_OUT", PinType::OUTPUT);
}
// a > b for signed words of one width.
P signedGreater(Logic& l, const V& a, const V& b) {
    const size_t w = a.size() + 1;
    V ax = a, bx = b;
    ax.push_back(a.back()); bx.push_back(b.back());
    const auto difference = subtractWide(l, bx, ax).first;   // b − a
    return difference[w - 1];                                // negative: a > b
}
} // namespace

DotProductUnit::DotProductUnit(std::string name, size_t length)
    : IOComponent(std::move(name), [length](IOComponent* p) { dotPins(p, length); }), length_(length),
      type_("DotProductUnit<" + std::to_string(length) + ">") {}

// Each summand normalized (its leading 1 at bit 23 of a 24-bit frame) with
// its top exponent in FP32's bias; the largest top found by a tree of
// comparisons; every summand shifted right to it and cut (the shifter's
// sticky bit unused: no guard digits); a signed sum with carry bits; then
// the shared normalizer and one rounding toward zero.
namespace {
void buildDot(ComponentBuilder& b, Logic& l, IOComponent& root, size_t K, Stager& st) {
    const size_t ew = 11, frame = 24, sw = frame + 4;
    const Widths term_out{{"FRAME", frame}, {"TOP", ew}, {"SIGN", 1}, {"ZERO", 1}, {"NAN", 1}, {"INFINITE", 1}};
    // Each product exactly, normalized (its leading 1 at bit 23 of a 24-bit
    // frame), with its top exponent ea + eb + 98 − lz in FP32's bias; a zero
    // product gets the most negative top (an absent summand).
    std::vector<StepValues> terms;
    for (size_t i = 0; i < K; ++i) {
        const std::string n = std::to_string(i);
        terms.push_back(step(b, l, "TERM_" + n, "DotProductTerm",
            {{"A", l.split(root.getInputPin<16>("A_" + n))}, {"B", l.split(root.getInputPin<16>("B_" + n))}}, term_out,
            [ew](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
                const auto a = unpackStep(gb, g, "UNPACK_A", in.at("A"), fp::FP16);
                const auto bo = unpackStep(gb, g, "UNPACK_B", in.at("B"), fp::FP16);
                const auto sign = g.lx({a.sign, bo.sign});
                auto multiplier = gb.addNewComponent<SignificandMultiplier>("PRODUCT", 11);
                g.wire(g.join(a.significand), multiplier->getInputPinDynamic("A"));
                g.wire(g.join(bo.significand), multiplier->getInputPinDynamic("B"));
                const auto product = g.split(multiplier->getOutputPinDynamic("PRODUCT"));   // 22 bits
                const auto lz = countLeadingZeros(gb, g, product, "ZEROS");
                const auto normalized = shiftLeft(gb, g, product, lz, "LEFT");
                const auto no_carry = g.bit(false);
                const auto exponent_sum = addWide(g, a.effective, bo.effective, no_carry);
                const auto offset = constantBits(g, 98, ew);
                const auto sum_wide = widen(g, exponent_sum, ew);
                const auto raised = slice(addWide(g, sum_wide, offset, no_carry), 0, ew);
                const auto lz_wide = widen(g, lz, ew);
                const auto top = subtractWide(g, raised, lz_wide).first;
                const auto zero = g.lor({a.zero, bo.zero});
                const auto infinite = g.lor({a.infinity, bo.infinity});
                const auto clash_ab = g.land({a.infinity, bo.zero});
                const auto clash_ba = g.land({a.zero, bo.infinity});
                const auto nan = g.any({a.nan, bo.nan, clash_ab, clash_ba});
                V frame_bits = constantBits(g, 0, 2);
                frame_bits = concat(frame_bits, normalized);
                const auto lowest = constantBits(g, uint64_t{1} << (ew - 1), ew);
                const auto placed_top = choose(g, zero, top, lowest);
                return {{"FRAME", frame_bits}, {"TOP", placed_top}, {"SIGN", V{sign}}, {"ZERO", V{zero}}, {"NAN", V{nan}},
                        {"INFINITE", V{infinite}}};
            }));
    }
    terms.push_back(step(b, l, "ADDEND", "DotProductAddend", {{"C", l.split(root.getInputPin<32>("C"))}}, term_out,
        [ew](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const auto c = unpackStep(gb, g, "UNPACK_C", in.at("C"), fp::FP32);
            const auto lz = countLeadingZeros(gb, g, c.significand, "ZEROS");
            const auto normalized = shiftLeft(gb, g, c.significand, lz, "LEFT");
            const auto lz_wide = widen(g, lz, ew);
            const auto c_effective_wide = widen(g, c.effective, ew);
            const auto top = subtractWide(g, c_effective_wide, lz_wide).first;
            const auto lowest = constantBits(g, uint64_t{1} << (ew - 1), ew);
            const auto placed_top = choose(g, c.zero, top, lowest);
            return {{"FRAME", normalized}, {"TOP", placed_top}, {"SIGN", V{c.sign}}, {"ZERO", V{c.zero}}, {"NAN", V{c.nan}},
                    {"INFINITE", V{c.infinity}}};
        }));
    // The largest top, by a chain of signed comparisons.
    Signals tops;
    for (size_t i = 0; i < terms.size(); ++i) tops.emplace_back("TOP_" + std::to_string(i), terms[i].at("TOP"));
    auto largest = step(b, l, "LARGEST", "DotProductMax<" + std::to_string(K) + ">", tops, {{"LARGEST", ew}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            V best = in.at("TOP_0");
            for (size_t i = 1; in.contains("TOP_" + std::to_string(i)); ++i) {
                const auto& top = in.at("TOP_" + std::to_string(i));
                const auto greater = signedGreater(g, top, best);
                best = choose(g, greater, best, top);
            }
            return {{"LARGEST", best}};
        }).at("LARGEST");
    // The pipelined form registers here: every summand (frame, sign and
    // special-value bits), its distance below the largest top and the
    // result's top T, both found before the register so that the second
    // stage starts at the shifts. Measured on DotProductUnitPipelined<4>
    // (unit profile): this cut gives 144 ticks per stage and the 4 x 4 x 4
    // tensor core 152, within the CPU's 160; a cut right after the largest
    // top gave 154 and 162, one after the sum 204 and 208.
    const bool early = st.on();
    if (early) {
        Signals distance_in{{"LARGEST", largest}};
        Widths distance_out;
        for (size_t i = 0; i < terms.size(); ++i) {
            distance_in.emplace_back("TOP_" + std::to_string(i), terms[i].at("TOP"));
            distance_out.emplace_back("DISTANCE_" + std::to_string(i), ew - 1);
        }
        distance_out.emplace_back("T", ew);
        auto distances = step(b, l, "DISTANCES", "DotProductDistances<" + std::to_string(K) + ">", distance_in, distance_out,
            [ew](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                Signals out;
                for (size_t i = 0; in.contains("TOP_" + std::to_string(i)); ++i) {
                    const auto n = std::to_string(i);
                    out.emplace_back("DISTANCE_" + n, slice(subtractWide(g, in.at("LARGEST"), in.at("TOP_" + n)).first, 0, ew - 1));
                }
                const auto t_carry = g.bit(false);
                out.emplace_back("T", slice(addWide(g, in.at("LARGEST"), constantBits(g, 2, ew), t_carry), 0, ew));
                return out;
            });
        std::vector<V*> words;
        for (size_t i = 0; i < terms.size(); ++i) {
            for (const char* key : {"FRAME", "SIGN", "ZERO", "NAN", "INFINITE"}) words.push_back(&terms[i].at(key));
            words.push_back(&distances.at("DISTANCE_" + std::to_string(i)));
        }
        words.push_back(&distances.at("T"));
        st.cut(words);
        for (size_t i = 0; i < terms.size(); ++i) terms[i]["DISTANCE"] = distances.at("DISTANCE_" + std::to_string(i));
        largest = distances.at("T");   // the second stage needs only T
    }
    // Every summand shifted right to the largest top and cut (the shifter's
    // sticky bit unused: no guard digits), signed and summed (24 bits, three
    // carry bits, a sign), then its magnitude.
    Signals sum_in{{early ? "T_IN" : "LARGEST", largest}};
    for (size_t i = 0; i < terms.size(); ++i) {
        const auto n = std::to_string(i);
        sum_in.emplace_back("FRAME_" + n, terms[i].at("FRAME"));
        sum_in.emplace_back(early ? "DISTANCE_" + n : "TOP_" + n, terms[i].at(early ? "DISTANCE" : "TOP"));
        sum_in.emplace_back("SIGN_" + n, terms[i].at("SIGN"));
    }
    const size_t width = sw - 1;
    auto sum = step(b, l, "SUM", (early ? "DotProductAlignedSum<" : "DotProductSum<") + std::to_string(K) + ">", sum_in,
        {{"MAGNITUDE", width}, {"NEGATIVE", 1}, {"T", ew}, {"MAGNITUDE_ANY", 1}},
        [ew, sw, width](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            const bool given = in.contains("T_IN");
            V total = constantBits(g, 0, sw);
            for (size_t i = 0; in.contains("FRAME_" + std::to_string(i)); ++i) {
                const auto n = std::to_string(i);
                const auto distance = given ? in.at("DISTANCE_" + n) : slice(subtractWide(g, in.at("LARGEST"), in.at("TOP_" + n)).first, 0, ew - 1);
                const auto [aligned, cut] = alignRight(gb, g, in.at("FRAME_" + n), distance, "ALIGN_" + n);
                (void)cut;   // no guard digits: the dropped bits are lost
                const auto shifted = widen(g, aligned, sw);
                const auto sign = bitOf(in, "SIGN_" + n);
                const auto operand = xorWith(g, shifted, sign);
                total = slice(addWide(g, total, operand, sign), 0, sw);
            }
            const auto negative = total[sw - 1];
            const auto flipped = xorWith(g, total, negative);
            const auto zero_w = constantBits(g, 0, sw);
            const auto magnitude = slice(addWide(g, flipped, zero_w, negative), 0, width);   // 27 bits
            // Bit 26 is three places above the largest top: T = largest + 2.
            V t;
            if (given) t = in.at("T_IN");
            else {
                const auto t_carry = g.bit(false);
                const auto two = constantBits(g, 2, ew);
                t = slice(addWide(g, in.at("LARGEST"), two, t_carry), 0, ew);
            }
            const auto magnitude_any = anyOf(g, magnitude);
            return {{"MAGNITUDE", magnitude}, {"NEGATIVE", V{negative}}, {"T", t}, {"MAGNITUDE_ANY", V{magnitude_any}}};
        });
    // NaN, ±∞ and an exact zero, from every summand.
    Signals special_in{{"MAGNITUDE_ANY", sum.at("MAGNITUDE_ANY")}};
    for (size_t i = 0; i < terms.size(); ++i) {
        const auto n = std::to_string(i);
        special_in.emplace_back("NAN_" + n, terms[i].at("NAN"));
        special_in.emplace_back("INFINITE_" + n, terms[i].at("INFINITE"));
        special_in.emplace_back("ZERO_" + n, terms[i].at("ZERO"));
        special_in.emplace_back("SIGN_" + n, terms[i].at("SIGN"));
    }
    auto special = step(b, l, "SPECIALS", "DotProductSpecials<" + std::to_string(K) + ">", special_in,
        {{"NAN", 1}, {"INFINITY", 1}, {"NEGATIVE_INFINITY", 1}, {"ZERO", 1}, {"ZERO_SIGN", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            V nans, positives, negatives, negative_zeros;
            for (size_t i = 0; in.contains("NAN_" + std::to_string(i)); ++i) {
                const auto n = std::to_string(i);
                const auto sign = bitOf(in, "SIGN_" + n);
                const auto positive = g.inv(sign);
                const auto infinite = bitOf(in, "INFINITE_" + n);
                nans.push_back(bitOf(in, "NAN_" + n));
                positives.push_back(g.land({infinite, positive}));
                negatives.push_back(g.land({infinite, sign}));
                negative_zeros.push_back(g.land({bitOf(in, "ZERO_" + n), sign}));
            }
            const auto positive_infinity = anyOf(g, positives);
            const auto negative_infinity = anyOf(g, negatives);
            const auto all_negative_zero = allOf(g, negative_zeros);
            const auto any_nan = anyOf(g, nans);
            const auto both_infinities = g.land({positive_infinity, negative_infinity});
            const auto nan = g.lor({any_nan, both_infinities});
            const auto not_nan = g.inv(nan);
            const auto some_infinity = g.lor({positive_infinity, negative_infinity});
            const auto infinity = g.land({some_infinity, not_nan});
            const auto not_infinity = g.inv(some_infinity);
            const auto nothing = g.inv(bitOf(in, "MAGNITUDE_ANY"));
            const auto zero = g.all({nothing, not_nan, not_infinity});
            return {{"NAN", V{nan}}, {"INFINITY", V{infinity}}, {"NEGATIVE_INFINITY", V{negative_infinity}}, {"ZERO", V{zero}},
                    {"ZERO_SIGN", V{all_negative_zero}}};
        });
    const auto n = normalizeStep(b, l, sum.at("MAGNITUDE"), sum.at("T"), 8);
    const auto bits = roundingBitsStep(b, l, n.bits, n.lost, nullptr, nullptr, 24);
    // One rounding toward zero.
    const auto toward_zero = constantBits(l, 1, 3);
    const auto mode = modeStep(b, l, toward_zero);
    const auto no = l.bit(false);
    Finish fin{bitOf(sum, "NEGATIVE"), n.field, bits.kept, bits.guard, bits.sticky, nullptr, bitOf(special, "NAN"), no,
               bitOf(special, "INFINITY"), bitOf(special, "NEGATIVE_INFINITY"), bitOf(special, "ZERO"), bitOf(special, "ZERO_SIGN")};
    const auto out = resultStep(b, l, fp::FP32, toward_zero, mode, fin);
    l.drive(out.y, root.getOutputPin<32>("D"));
}
void pipelinedDotPins(IOComponent* p, size_t k) {
    p->addPin("CLK", PinType::INPUT);
    p->addPin("RST", PinType::INPUT);
    dotPins(p, k);
}
} // namespace

void DotProductUnit::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    Stager combinational;
    buildDot(b, l, *this, length_, combinational);
    l.finish();
}

DotProductUnitPipelined::DotProductUnitPipelined(std::string name, size_t length)
    : IOComponent(std::move(name), [length](IOComponent* p) { pipelinedDotPins(p, length); }), length_(length),
      type_("DotProductUnitPipelined<" + std::to_string(length) + ">") {}

void DotProductUnitPipelined::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    Stager st;
    st.l = &l;
    st.clk = getInputPin("CLK");
    st.rst = getInputPin("RST");
    buildDot(b, l, *this, length_, st);
    l.finish();
}


TensorCore::TensorCore(std::string name, size_t m, size_t n, size_t k)
    : IOComponent(std::move(name), [m, n, k](IOComponent* p) { tensorPins(p, m, n, k); }), m_(m), n_(n), k_(k),
      type_("TensorCore<" + std::to_string(m) + "," + std::to_string(n) + "," + std::to_string(k) + ">") {}

void TensorCore::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto clk = getInputPin("CLK"), rst = getInputPin("RST");
    const auto one = l.bit(true);
    std::vector<V> rows, cols;
    for (size_t i = 0; i < m_; ++i)
        rows.push_back(registerBits(l, "A_ROW_" + std::to_string(i) + "_REG", l.split(getInputPinDynamic("A_ROW_" + std::to_string(i))), clk, rst, one));
    for (size_t j = 0; j < n_; ++j)
        cols.push_back(registerBits(l, "B_COL_" + std::to_string(j) + "_REG", l.split(getInputPinDynamic("B_COL_" + std::to_string(j))), clk, rst, one));
    const auto valid = registerBits(l, "VALID_REG", V{getInputPin("VALID_IN")}, clk, rst, one);
    for (size_t i = 0; i < m_; ++i)
        for (size_t j = 0; j < n_; ++j) {
            const std::string ij = std::to_string(i) + "_" + std::to_string(j);
            const auto c = registerBits(l, "C_" + ij + "_REG", l.split(getInputPin<32>("C_" + ij)), clk, rst, one);
            auto unit = part(b, families::dotProductUnitPipelined(k_), "DOT_" + ij);
            l.wire(clk, unit->getInputPin("CLK"));
            l.wire(rst, unit->getInputPin("RST"));
            for (size_t r = 0; r < k_; ++r) {
                l.wire(l.join(slice(rows[i], 16 * r, 16)), unit->getInputPin<16>("A_" + std::to_string(r)));
                l.wire(l.join(slice(cols[j], 16 * r, 16)), unit->getInputPin<16>("B_" + std::to_string(r)));
            }
            l.wire(l.join(c), unit->getInputPin<32>("C"));
            const auto d = registerBits(l, "D_" + ij + "_REG", l.split(unit->getOutputPin<32>("D")), clk, rst, one);
            l.drive(d, getOutputPin<32>("D_" + ij));
        }
    const auto valid_middle = registerBits(l, "VALID_MIDDLE_REG", valid, clk, rst, one);
    const auto valid_out = registerBits(l, "VALID_OUT_REG", valid_middle, clk, rst, one);
    l.wire(valid_out[0], getOutputPin("VALID_OUT"));
    l.finish();
}

namespace {
void comparePins(IOComponent* p, fp::Format f) {
    p->addPinDynamic("A", PinType::INPUT, f.width());
    p->addPinDynamic("B", PinType::INPUT, f.width());
    for (auto n : {"EQ", "LT", "LE"}) p->addPin(n, PinType::OUTPUT);
    p->addPinDynamic("MIN", PinType::OUTPUT, f.width());
    p->addPinDynamic("MAX", PinType::OUTPUT, f.width());
    p->addPin("UNORDERED", PinType::OUTPUT);
    p->addPin("SIGNALLING", PinType::OUTPUT);
}
void classifyPins(IOComponent* p, fp::Format f) {
    p->addPinDynamic("A", PinType::INPUT, f.width());
    p->addPin<10>("CLASS", PinType::OUTPUT);
}
void toIntPins(IOComponent* p, fp::Format f) {
    p->addPinDynamic("A", PinType::INPUT, f.width());
    p->addPin<3>("RM", PinType::INPUT);
    p->addPin("SIGNED", PinType::INPUT);
    p->addPin<32>("Y", PinType::OUTPUT);
    p->addPin<5>("FLAGS", PinType::OUTPUT);
}
void fromIntPins(IOComponent* p, fp::Format f) {
    p->addPin<32>("A", PinType::INPUT);
    p->addPin<3>("RM", PinType::INPUT);
    p->addPin("SIGNED", PinType::INPUT);
    p->addPinDynamic("Y", PinType::OUTPUT, f.width());
    p->addPin<5>("FLAGS", PinType::OUTPUT);
}
void convertPins(IOComponent* p, fp::Format from, fp::Format to) {
    p->addPinDynamic("A", PinType::INPUT, from.width());
    p->addPin<3>("RM", PinType::INPUT);
    p->addPinDynamic("Y", PinType::OUTPUT, to.width());
    p->addPin<5>("FLAGS", PinType::OUTPUT);
}
} // namespace

FloatCompare::FloatCompare(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { comparePins(p, format); }), format_(format), type_(typeOf("FloatCompare", format)) {}

void FloatCompare::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto f = format_;
    const auto a_bits = l.split(getInputPinDynamic("A"));
    const auto b_bits = l.split(getInputPinDynamic("B"));
    const auto a = unpackStep(b, l, "UNPACK_A", a_bits, f);
    const auto bo = unpackStep(b, l, "UNPACK_B", b_bits, f);
    // The magnitudes compared by one subtractor.
    const auto magnitude = step(b, l, "MAGNITUDE", typeOf("FloatCompareMagnitude", f),
        {{"A_MAGNITUDE", slice(a_bits, 0, f.width() - 1)}, {"B_MAGNITUDE", slice(b_bits, 0, f.width() - 1)}},
        {{"BELOW", 1}, {"EQUAL", 1}, {"ABOVE", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto [difference, a_not_below] = subtractWide(g, in.at("A_MAGNITUDE"), in.at("B_MAGNITUDE"));
            const auto below = g.inv(a_not_below);
            const auto difference_any = anyOf(g, difference);
            const auto equal = g.inv(difference_any);
            const auto above = g.land({a_not_below, difference_any});
            return {{"BELOW", V{below}}, {"EQUAL", V{equal}}, {"ABOVE", V{above}}};
        });
    // EQ, LT, LE from the signs, zeros, NaNs and the magnitudes' order.
    const auto relation = step(b, l, "RELATION", "FloatCompareRelation",
        {{"A_SIGN", V{a.sign}}, {"B_SIGN", V{bo.sign}}, {"A_ZERO", V{a.zero}}, {"B_ZERO", V{bo.zero}}, {"A_NAN", V{a.nan}},
         {"B_NAN", V{bo.nan}}, {"BELOW", magnitude.at("BELOW")}, {"EQUAL", magnitude.at("EQUAL")}, {"ABOVE", magnitude.at("ABOVE")}},
        {{"EQ", 1}, {"LT", 1}, {"LE", 1}, {"UNORDERED", 1}, {"A_FIRST", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto a_sign = bitOf(in, "A_SIGN"), b_sign = bitOf(in, "B_SIGN");
            const auto unordered = g.lor({bitOf(in, "A_NAN"), bitOf(in, "B_NAN")});
            const auto ordered = g.inv(unordered);
            const auto both_zero = g.land({bitOf(in, "A_ZERO"), bitOf(in, "B_ZERO")});
            const auto signs_differ = g.lx({a_sign, b_sign});
            const auto same_sign = g.inv(signs_differ);
            const auto same_magnitude = g.land({bitOf(in, "EQUAL"), same_sign});
            const auto equal_values = g.lor({same_magnitude, both_zero});
            const auto eq = g.land({equal_values, ordered});
            // a < b: a negative and b positive (not two zeros), or the same
            // sign with the magnitudes in the order the sign gives.
            const auto b_positive = g.inv(b_sign);
            const auto not_both_zero = g.inv(both_zero);
            const auto opposite_less = g.all({a_sign, b_positive, not_both_zero});
            const auto a_positive = g.inv(a_sign);
            const auto positive_less = g.all({same_sign, a_positive, bitOf(in, "BELOW")});
            const auto negative_less = g.all({same_sign, a_sign, bitOf(in, "ABOVE")});
            const auto less_values = g.any({opposite_less, positive_less, negative_less});
            const auto lt = g.land({less_values, ordered});
            const auto le = g.lor({lt, eq});
            const auto equal_negative = g.land({equal_values, a_sign});
            const auto a_first = g.lor({less_values, equal_negative});
            return {{"EQ", V{eq}}, {"LT", V{lt}}, {"LE", V{le}}, {"UNORDERED", V{unordered}}, {"A_FIRST", V{a_first}}};
        });
    // MIN and MAX: the other operand for one NaN, the canonical NaN for two.
    const auto select = step(b, l, "SELECT", typeOf("FloatCompareSelect", f),
        {{"A", a_bits}, {"B", b_bits}, {"A_FIRST", relation.at("A_FIRST")}, {"A_NAN", V{a.nan}}, {"B_NAN", V{bo.nan}}},
        {{"MIN", f.width()}, {"MAX", f.width()}},
        [f](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& x = in.at("A");
            const auto& y = in.at("B");
            const auto a_first = bitOf(in, "A_FIRST"), a_nan = bitOf(in, "A_NAN"), b_nan = bitOf(in, "B_NAN");
            const auto ordered_min = choose(g, a_first, y, x);
            const auto ordered_max = choose(g, a_first, x, y);
            const auto nan = constantBits(g, f.canonicalNaN(), f.width());
            const auto both_nan = g.land({a_nan, b_nan});
            const auto min_b = choose(g, b_nan, ordered_min, x);
            const auto min_one = choose(g, a_nan, min_b, y);
            const auto max_b = choose(g, b_nan, ordered_max, x);
            const auto max_one = choose(g, a_nan, max_b, y);
            const auto min = choose(g, both_nan, min_one, nan);
            const auto max = choose(g, both_nan, max_one, nan);
            return {{"MIN", min}, {"MAX", max}};
        });
    l.wire(bitOf(relation, "EQ"), getOutputPin("EQ"));
    l.wire(bitOf(relation, "LT"), getOutputPin("LT"));
    l.wire(bitOf(relation, "LE"), getOutputPin("LE"));
    l.drive(select.at("MIN"), getOutputPinDynamic("MIN"));
    l.drive(select.at("MAX"), getOutputPinDynamic("MAX"));
    l.wire(bitOf(relation, "UNORDERED"), getOutputPin("UNORDERED"));
    l.wire(l.lor({a.signalling, bo.signalling}), getOutputPin("SIGNALLING"));
    l.finish();
}

FloatClassify::FloatClassify(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { classifyPins(p, format); }), format_(format), type_(typeOf("FloatClassify", format)) {}

void FloatClassify::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto a = unpackStep(b, l, "UNPACK", l.split(getInputPinDynamic("A")), format_);
    const auto positive = l.inv(a.sign);
    const auto hidden = a.significand.back();
    const auto exponent_all = allOf(l, a.exponent);
    const auto not_all = l.inv(exponent_all);
    const auto normal = l.land({hidden, not_all});
    const auto not_hidden = l.inv(hidden);
    const auto not_zero = l.inv(a.zero);
    const auto subnormal = l.land({not_hidden, not_zero});
    const auto quiet = l.land({a.nan, a.fraction.back()});
    V cls{l.land({a.sign, a.infinity}), l.land({a.sign, normal}), l.land({a.sign, subnormal}), l.land({a.sign, a.zero}),
          l.land({positive, a.zero}), l.land({positive, subnormal}), l.land({positive, normal}), l.land({positive, a.infinity}),
          a.signalling, quiet};
    l.drive(cls, getOutputPin<10>("CLASS"));
    l.finish();
}

FloatToInt::FloatToInt(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { toIntPins(p, format); }), format_(format), type_(typeOf("FloatToInt", format)) {}

// The significand placed 34 places up in a window, shifted right by
// F + 33 − (e − bias): bit 0 is then the half place (GUARD), bits 1–33 the
// integer part, the dropped bits the STICKY; a negative shift (2^34 and up)
// is out of range. Rounded by a Rounder<33>, then range-checked and negated.
void FloatToInt::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto f = format_;
    const size_t E = f.exponent_bits, F = f.fraction_bits, Pn = F + 1;
    const size_t ew = E + 3, ww = Pn + 34;
    const auto rm = l.split(getInputPin<3>("RM"));
    const auto is_signed = getInputPin("SIGNED");
    const auto a = unpackStep(b, l, "UNPACK", l.split(getInputPinDynamic("A")), f);
    // The significand 34 places up a window, shifted right by
    // F + 33 − (e − bias): bit 0 the half place, bits 1–33 the integer part.
    const auto window = step(b, l, "WINDOW", typeOf("FloatToIntWindow", f),
        {{"SIGNIFICAND", a.significand}, {"EXPONENT", a.effective}},
        {{"SHIFTED", ww}, {"STICKY", 1}, {"TOO_LARGE", 1}, {"ABOVE", 1}},
        [f, F, ew, ww](ComponentBuilder& gb, Logic& g, const StepValues& in) -> Signals {
            V placed = constantBits(g, 0, 34);
            placed = concat(placed, in.at("SIGNIFICAND"));                                   // Pn + 34 bits
            const auto distance = constantBits(g, F + 33 + uint64_t(f.bias()), ew);
            const auto exponent_wide = widen(g, in.at("EXPONENT"), ew);
            const auto shift_signed = subtractWide(g, distance, exponent_wide).first;
            const auto too_large = shift_signed.back();
            const auto [shifted, sticky] = alignRight(gb, g, placed, slice(shift_signed, 0, ew - 1), "ALIGN");
            // 2^33 and up: bits left above the 33 kept.
            const auto above = anyOf(g, slice(shifted, 34, ww - 34));
            return {{"SHIFTED", shifted}, {"STICKY", V{sticky}}, {"TOO_LARGE", V{too_large}}, {"ABOVE", V{above}}};
        });
    const auto& shifted = window.at("SHIFTED");
    const auto integer = slice(shifted, 1, 33);
    const auto rounded = round(b, l, integer, shifted[0], bitOf(window, "STICKY"), a.sign, rm, "ROUND");
    V magnitude = rounded.significand;                                       // 33 bits, and the carry above
    magnitude.push_back(rounded.carry);
    // In range? signed: below 2^31, or exactly 2^31 when negative; unsigned:
    // below 2^32 when positive, 0 when negative.
    const auto range = step(b, l, "RANGE", "FloatToIntRange",
        {{"MAGNITUDE", magnitude}, {"SIGN", V{a.sign}}, {"SIGNED", V{is_signed}}, {"NAN", V{a.nan}}, {"INFINITY", V{a.infinity}},
         {"TOO_LARGE", window.at("TOO_LARGE")}, {"ABOVE", window.at("ABOVE")}},
        {{"VALID", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& m = in.at("MAGNITUDE");
            const auto sign = bitOf(in, "SIGN");
            const auto high3 = anyOf(g, slice(m, 31, 3));                    // magnitude >= 2^31
            const auto high2 = anyOf(g, slice(m, 32, 2));                    // magnitude >= 2^32
            const auto low31 = anyOf(g, slice(m, 0, 31));
            const auto not_high2 = g.inv(high2);
            const auto not_low31 = g.inv(low31);
            const auto exactly_2_31 = g.all({m[31], not_high2, not_low31});
            const auto magnitude_any = anyOf(g, m);
            const auto signed_ok_positive = g.inv(high3);
            const auto signed_ok_negative = g.lor({signed_ok_positive, exactly_2_31});
            const auto signed_ok = g.choose({sign, signed_ok_positive, signed_ok_negative});
            const auto unsigned_ok_positive = g.inv(high2);
            const auto unsigned_ok_negative = g.inv(magnitude_any);
            const auto unsigned_ok = g.choose({sign, unsigned_ok_positive, unsigned_ok_negative});
            const auto in_range_value = g.choose({bitOf(in, "SIGNED"), unsigned_ok, signed_ok});
            const auto special = g.lor({bitOf(in, "NAN"), bitOf(in, "INFINITY")});
            const auto finite = g.inv(special);
            const auto out_of_window = g.lor({bitOf(in, "TOO_LARGE"), bitOf(in, "ABOVE")});
            const auto fits = g.inv(out_of_window);
            const auto valid = g.all({in_range_value, finite, fits});
            return {{"VALID", V{valid}}};
        });
    const auto valid = bitOf(range, "VALID");
    // The value (the magnitude, negated when negative), or the saturated
    // limit (the largest for NaN or positive, the smallest for negative).
    const auto value = step(b, l, "VALUE", "FloatToIntValue",
        {{"MAGNITUDE", slice(magnitude, 0, 32)}, {"SIGN", V{a.sign}}, {"NAN", V{a.nan}}, {"SIGNED", V{is_signed}}, {"VALID", V{valid}}},
        {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto sign = bitOf(in, "SIGN");
            const auto flipped = xorWith(g, in.at("MAGNITUDE"), sign);
            const auto zero32 = constantBits(g, 0, 32);
            const auto negated = slice(addWide(g, flipped, zero32, sign), 0, 32);
            const auto positive = g.inv(sign);
            const auto positive_side = g.lor({bitOf(in, "NAN"), positive});
            const auto signed_high = constantBits(g, 0x7fffffffu, 32);
            const auto signed_low = constantBits(g, 0x80000000u, 32);
            const auto signed_limit = choose(g, positive_side, signed_low, signed_high);
            const auto unsigned_high = constantBits(g, 0xffffffffu, 32);
            const auto unsigned_low = constantBits(g, 0, 32);
            const auto unsigned_limit = choose(g, positive_side, unsigned_low, unsigned_high);
            const auto limit = choose(g, bitOf(in, "SIGNED"), unsigned_limit, signed_limit);
            return {{"Y", choose(g, bitOf(in, "VALID"), limit, negated)}};
        });
    l.drive(value.at("Y"), getOutputPin<32>("Y"));
    const auto zero_bit = l.bit(false);
    const auto invalid = l.inv(valid);
    const auto inexact = l.land({valid, rounded.inexact});
    l.drive(V{inexact, zero_bit, zero_bit, zero_bit, invalid}, getOutputPin<5>("FLAGS"));
    l.finish();
}

IntToFloat::IntToFloat(std::string name, fp::Format format)
    : IOComponent(std::move(name), [format](IOComponent* p) { fromIntPins(p, format); }), format_(format), type_(typeOf("IntToFloat", format)) {}

// |A| normalized by its leading zeros; its top bit has exponent 31, so
// T = bias + 30 for the shared normalizer; then the usual rounding.
void IntToFloat::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto f = format_;
    const size_t E = f.exponent_bits, Pn = f.fraction_bits + 1;
    const auto rm = l.split(getInputPin<3>("RM"));
    const auto mode = modeStep(b, l, rm);
    // |A|, and whether A is zero.
    const auto magnitude = step(b, l, "MAGNITUDE", "IntToFloatMagnitude",
        {{"A", l.split(getInputPin<32>("A"))}, {"SIGNED", V{getInputPin("SIGNED")}}},
        {{"MAGNITUDE", 32}, {"NEGATIVE", 1}, {"ZERO", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto& x = in.at("A");
            const auto negative = g.land({bitOf(in, "SIGNED"), x[31]});
            const auto flipped = xorWith(g, x, negative);
            const auto zero32 = constantBits(g, 0, 32);
            const auto value = slice(addWide(g, flipped, zero32, negative), 0, 32);
            const auto any = anyOf(g, x);
            const auto zero = g.inv(any);
            return {{"MAGNITUDE", value}, {"NEGATIVE", V{negative}}, {"ZERO", V{zero}}};
        });
    // Its top bit has exponent 31: T = bias + 30 for the shared normalizer.
    const auto t = constantBits(l, uint64_t(f.bias() + 30), E + 3);
    const auto n = normalizeStep(b, l, magnitude.at("MAGNITUDE"), t, E);
    const auto bits = roundingBitsStep(b, l, n.bits, nullptr, nullptr, nullptr, Pn);
    const auto zero_bit = l.bit(false);
    const auto out = resultStep(b, l, f, rm, mode,
        {bitOf(magnitude, "NEGATIVE"), n.field, bits.kept, bits.guard, bits.sticky, nullptr, zero_bit, zero_bit, zero_bit, zero_bit,
         bitOf(magnitude, "ZERO"), zero_bit});
    l.drive(out.y, getOutputPinDynamic("Y"));
    l.drive(out.flags, getOutputPin<5>("FLAGS"));
    l.finish();
}

FloatConvert::FloatConvert(std::string name, fp::Format from, fp::Format to)
    : IOComponent(std::move(name), [from, to](IOComponent* p) { convertPins(p, from, to); }), from_(from), to_(to),
      type_("FloatConvert<" + formatName(from) + "," + formatName(to) + ">") {}

// The source significand at the top of a window at least P + 2 bits wide
// (P of the target); its top bit has the source exponent, which in the
// target's bias is T + 1 with T = e − bias_from + bias_to − 1.
void FloatConvert::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const size_t E = std::max(from_.exponent_bits, to_.exponent_bits), Pn = to_.fraction_bits + 1, Ps = from_.fraction_bits + 1;
    const size_t width = std::max(Ps, Pn + 2), ew = E + 3;
    const auto rm = l.split(getInputPin<3>("RM"));
    const auto mode = modeStep(b, l, rm);
    const auto a = unpackStep(b, l, "UNPACK", l.split(getInputPinDynamic("A")), from_);
    V window = constantBits(l, 0, width - Ps);
    window = concat(window, a.significand);
    // The window's top bit has the source exponent, in the target's bias
    // T + 1 with T = e − bias_from + bias_to − 1 (in the wider range, so a
    // source exponent beyond the target's still reads as an overflow).
    const auto from = from_, to = to_;
    const auto exponent = step(b, l, "EXPONENT", "FloatConvertExponent<" + formatName(from) + "," + formatName(to) + ">",
        {{"EXPONENT", a.effective}}, {{"T", ew}},
        [from, to, E, ew](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            const auto offset = constantBits(g, uint64_t(to.bias() + 2 * (1 << E)), ew);   // + bias_to (kept positive)
            const auto lowered = constantBits(g, uint64_t(from.bias() + 1 + 2 * (1 << E)), ew);
            const auto no_carry = g.bit(false);
            const auto effective_wide = widen(g, in.at("EXPONENT"), ew);
            const auto raised = slice(addWide(g, effective_wide, offset, no_carry), 0, ew);
            return {{"T", subtractWide(g, raised, lowered).first}};
        });
    const auto n = normalizeStep(b, l, window, exponent.at("T"), E);
    const auto bits = roundingBitsStep(b, l, n.bits, n.lost, &mode, a.sign, Pn);
    const auto not_nan = l.inv(a.nan);
    const auto infinity = l.land({a.infinity, not_nan});
    const auto out = resultStep(b, l, to_, rm, mode,
        {a.sign, n.field, bits.kept, bits.guard, bits.sticky, bits.tiny, a.nan, a.signalling, infinity, a.sign, a.zero, a.sign});
    l.drive(out.y, getOutputPinDynamic("Y"));
    l.drive(out.flags, getOutputPin<5>("FLAGS"));
    l.finish();
}

void registerFloatParts(ComponentCatalog& c) {
    using circuit::registration::registerStructural;
    using circuit::registration::registerBehavioral;
    const auto both = [&](const ComponentFamily& family, const std::string& test, const std::string& scenario) {
        registerStructural(c, family, test);
        registerBehavioral(c, family, test, scenario, {}, "stable-after-settle");
    };
    for (size_t w : leadingZeroWidths()) both(families::leadingZeroCounter(w), "LeadingZeroCounterTest", "LeadingZeroCounterScenarioTest");
    for (size_t w : alignShiftWidths()) both(families::alignShifter(w), "AlignShifterTest", "AlignShifterScenarioTest");
    for (size_t w : normalizeShiftWidths()) both(families::normalizeShifter(w), "NormalizeShifterTest", "NormalizeShifterScenarioTest");
    for (size_t p : rounderPrecisions()) both(families::rounder(p), "RounderTest", "RounderScenarioTest");
    for (const auto f : {fp::FP16, fp::FP32}) {
        const std::string size = f == fp::FP16 ? "Fp16" : "Fp32";
        both(families::floatAdder(f), "FloatAdderTest", "FloatAdder" + size + "ScenarioTest");
        both(families::floatMultiplier(f), "FloatMultiplierTest", "FloatMultiplier" + size + "ScenarioTest");
        both(families::floatFma(f), "FloatFmaTest", "FloatFma" + size + "ScenarioTest");
        registerStructural(c, families::floatFmaPipelined(f), "FloatFmaPipelinedTest", "clock-boundary");
        registerBehavioral(c, families::floatFmaPipelined(f), "FloatFmaPipelinedTest", "FloatFmaPipelined" + size + "ScenarioTest");
        registerStructural(c, families::floatDivSqrt(f), "FloatDivSqrtTest", "clock-boundary");
        registerBehavioral(c, families::floatDivSqrt(f), "FloatDivSqrtTest", "FloatDivSqrt" + size + "ScenarioTest");
        both(families::floatCompare(f), "FloatCompareTest", "FloatCompare" + size + "ScenarioTest");
        both(families::floatClassify(f), "FloatClassifyTest", "FloatClassify" + size + "ScenarioTest");
        both(families::floatToInt(f), "FloatToIntTest", "FloatToInt" + size + "ScenarioTest");
        both(families::intToFloat(f), "IntToFloatTest", "IntToFloat" + size + "ScenarioTest");
    }
    for (size_t k : {2u, 4u}) both(families::dotProductUnit(k), "DotProductUnitTest", "DotProductUnit" + std::to_string(k) + "ScenarioTest");
    for (size_t k : {2u, 4u}) {
        registerStructural(c, families::dotProductUnitPipelined(k), "TensorCoreTest", "clock-boundary");
        registerBehavioral(c, families::dotProductUnitPipelined(k), "TensorCoreTest", "DotProductUnitPipelined" + std::to_string(k) + "ScenarioTest");
    }
    for (size_t n : {2u, 4u}) registerStructural(c, families::tensorCore(n), "TensorCoreTest", "clock-boundary");
    registerStructural(c, families::FloatExecuteUnit, "FloatExecuteUnitTest", "clock-boundary");
    both(families::floatConvert(fp::FP16, fp::FP32), "FloatConvertTest", "FloatConvertWidenScenarioTest");
    both(families::floatConvert(fp::FP32, fp::FP16), "FloatConvertTest", "FloatConvertNarrowScenarioTest");
}

} // namespace circuit::floating

namespace circuit::families {
namespace {
template<class T, size_t E, size_t F> const ComponentFamily& unitFamily(const char* kind, const char* id_kind,
                                                                        void (*pins)(IOComponent*, fp::Format)) {
    static const fp::Format format{E, F};
    static const std::string id = std::string("float.") + id_kind + "." + (E == 5 ? "fp16" : "fp32");
    static const std::string type = std::string(kind) + "<" + floating::formatName(format) + ">";
    static const ComponentFamily family{id, type, [pins](IOComponent* p) { pins(p, format); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<T>(c, n, format); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return circuit::detail::createGateListPart(family, n, c); }};
    return family;
}
void comparePinsOf(IOComponent* p, fp::Format f) { floating::comparePins(p, f); }
void classifyPinsOf(IOComponent* p, fp::Format f) { floating::classifyPins(p, f); }
void toIntPinsOf(IOComponent* p, fp::Format f) { floating::toIntPins(p, f); }
void fromIntPinsOf(IOComponent* p, fp::Format f) { floating::fromIntPins(p, f); }
void adderPins(IOComponent* p, fp::Format f) { floating::binaryPins(p, f, true); }
void multiplierPins(IOComponent* p, fp::Format f) { floating::binaryPins(p, f, false); }
void fmaUnitPins(IOComponent* p, fp::Format f) { floating::fmaPins(p, f); }
void pipelinedPinsOf(IOComponent* p, fp::Format f) { floating::pipelinedFmaPins(p, f); }
void divSqrtPinsOf(IOComponent* p, fp::Format f) { floating::divSqrtPins(p, f); }
void checkFormat(fp::Format f) {
    if (!(f == fp::FP16) && !(f == fp::FP32)) throw std::invalid_argument("Float units are built for FP16 and FP32");
}
} // namespace
const ComponentFamily& floatAdder(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::FloatAdder, 5, 10>("FloatAdder", "add", adderPins)
                         : unitFamily<floating::FloatAdder, 8, 23>("FloatAdder", "add", adderPins);
}
const ComponentFamily& floatMultiplier(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::FloatMultiplier, 5, 10>("FloatMultiplier", "multiply", multiplierPins)
                         : unitFamily<floating::FloatMultiplier, 8, 23>("FloatMultiplier", "multiply", multiplierPins);
}
const ComponentFamily& floatFma(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::FloatFma, 5, 10>("FloatFma", "fma", fmaUnitPins)
                         : unitFamily<floating::FloatFma, 8, 23>("FloatFma", "fma", fmaUnitPins);
}
const ComponentFamily& floatFmaPipelined(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::FloatFmaPipelined, 5, 10>("FloatFmaPipelined", "fma-pipelined", pipelinedPinsOf)
                         : unitFamily<floating::FloatFmaPipelined, 8, 23>("FloatFmaPipelined", "fma-pipelined", pipelinedPinsOf);
}
const ComponentFamily& floatDivSqrt(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::FloatDivSqrt, 5, 10>("FloatDivSqrt", "div-sqrt", divSqrtPinsOf)
                         : unitFamily<floating::FloatDivSqrt, 8, 23>("FloatDivSqrt", "div-sqrt", divSqrtPinsOf);
}
const ComponentFamily& floatCompare(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::FloatCompare, 5, 10>("FloatCompare", "compare", comparePinsOf)
                         : unitFamily<floating::FloatCompare, 8, 23>("FloatCompare", "compare", comparePinsOf);
}
const ComponentFamily& floatClassify(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::FloatClassify, 5, 10>("FloatClassify", "classify", classifyPinsOf)
                         : unitFamily<floating::FloatClassify, 8, 23>("FloatClassify", "classify", classifyPinsOf);
}
const ComponentFamily& floatToInt(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::FloatToInt, 5, 10>("FloatToInt", "to-int", toIntPinsOf)
                         : unitFamily<floating::FloatToInt, 8, 23>("FloatToInt", "to-int", toIntPinsOf);
}
const ComponentFamily& intToFloat(fp::Format f) {
    checkFormat(f);
    return f == fp::FP16 ? unitFamily<floating::IntToFloat, 5, 10>("IntToFloat", "from-int", fromIntPinsOf)
                         : unitFamily<floating::IntToFloat, 8, 23>("IntToFloat", "from-int", fromIntPinsOf);
}
namespace {
template<size_t FromE, size_t FromF, size_t ToE, size_t ToF> const ComponentFamily& convertFamily() {
    static const fp::Format from{FromE, FromF}, to{ToE, ToF};
    static const std::string id = std::string("float.convert.") + (FromE == 5 ? "fp16-to-fp32" : "fp32-to-fp16");
    static const std::string type = "FloatConvert<" + floating::formatName(from) + "," + floating::formatName(to) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { floating::convertPins(p, from, to); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<floating::FloatConvert>(c, n, from, to); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return circuit::detail::createGateListPart(family, n, c); }};
    return family;
}
} // namespace
const ComponentFamily& floatConvert(fp::Format from, fp::Format to) {
    if (from == fp::FP16 && to == fp::FP32) return convertFamily<5, 10, 8, 23>();
    if (from == fp::FP32 && to == fp::FP16) return convertFamily<8, 23, 5, 10>();
    throw std::invalid_argument("Float conversions are built between FP16 and FP32");
}
namespace {
template<size_t K> const ComponentFamily& dotFamily() {
    static const std::string id = "tensor.dot-product." + std::to_string(K);
    static const std::string type = "DotProductUnit<" + std::to_string(K) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { floating::dotPins(p, K); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<floating::DotProductUnit>(c, n, K); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return circuit::detail::createGateListPart(family, n, c); }};
    return family;
}
template<size_t K> const ComponentFamily& pipelinedDotFamily() {
    static const std::string id = "tensor.dot-product-pipelined." + std::to_string(K);
    static const std::string type = "DotProductUnitPipelined<" + std::to_string(K) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { floating::pipelinedDotPins(p, K); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<floating::DotProductUnitPipelined>(c, n, K); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return circuit::detail::createGateListPart(family, n, c); }};
    return family;
}
template<size_t N> const ComponentFamily& tensorFamily() {
    static const std::string id = "tensor.core." + std::to_string(N);
    static const std::string type = "TensorCore<" + std::to_string(N) + "," + std::to_string(N) + "," + std::to_string(N) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { floating::tensorPins(p, N, N, N); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<floating::TensorCore>(c, n, N, N, N); }};
    return family;
}
} // namespace
const ComponentFamily& dotProductUnit(size_t length) {
    switch (length) {
    case 2: return dotFamily<2>();
    case 4: return dotFamily<4>();
    }
    throw std::invalid_argument("Dot-product units are built for K = 2 and 4");
}
const ComponentFamily& dotProductUnitPipelined(size_t length) {
    switch (length) {
    case 2: return pipelinedDotFamily<2>();
    case 4: return pipelinedDotFamily<4>();
    }
    throw std::invalid_argument("Dot-product units are built for K = 2 and 4");
}
const ComponentFamily& tensorCore(size_t size) {
    switch (size) {
    case 2: return tensorFamily<2>();
    case 4: return tensorFamily<4>();
    }
    throw std::invalid_argument("Tensor cores are built 2 x 2 x 2 and 4 x 4 x 4");
}
} // namespace circuit::families
