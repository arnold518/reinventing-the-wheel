#pragma once
// Construction helpers shared by the chapter-7 float parts. They build gates
// and existing word parts only; nothing here evaluates a value. Bit vectors
// are least significant bit first. Each part is built in its own statement
// (see the adding-a-component guide: argument order differs between
// compilers).
#include "components/ComponentBuilder.tpp"
#include "components/selection/BuildContext.hpp"
#include "components/selection/BuildProfile.hpp"
#include "components/GateListPartBehavioral.hpp"
#include "components/StructuralLogic.hpp"
#include "modules/float/FloatUnits.hpp"
#include <algorithm>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>

namespace circuit::floating::detail {
using circuit::structural::Logic;
using circuit::structural::P;
using circuit::structural::V;

inline V slice(const V& v, size_t first, size_t count) {
    if (first + count > v.size()) throw std::logic_error("float slice out of range");
    return V(v.begin() + first, v.begin() + first + count);
}
inline V concat(V low, const V& high) { low.insert(low.end(), high.begin(), high.end()); return low; }
// --- Word parts in place of loose gates ------------------------------------
// The word gates (ANDGate<W> … for W = 2 to 32) hold the same one-bit gates
// between zero-delay Rewires, so these build the same gates and depth as a
// bit-by-bit recipe, as a few word parts instead of many loose gates. Words
// wider than 32 bits go in 32-bit pieces.
using circuit::word::GateKind;
inline P bitGate(Logic& l, GateKind kind, P a, P b) {
    switch (kind) {
    case GateKind::And: return l.land({a, b});
    case GateKind::Or: return l.lor({a, b});
    default: return l.lx({a, b});
    }
}
inline std::string kindName(GateKind kind) { return kind == GateKind::And ? "AND" : kind == GateKind::Or ? "OR" : "XOR"; }
// a[i] op b[i] for every i.
inline V gateWords(Logic& l, GateKind kind, const V& a, const V& b) {
    if (a.size() != b.size()) throw std::logic_error("float word gate width mismatch");
    V out;
    for (size_t first = 0; first < a.size();) {
        const size_t take = std::min<size_t>(32, a.size() - first);
        if (take == 1) { out.push_back(bitGate(l, kind, a[first], b[first])); ++first; continue; }
        auto gate = l.builder().add(circuit::families::wordGate(kind, take), l.id("WORD_" + kindName(kind)));
        const auto a_word = l.join(slice(a, first, take));
        l.wire(a_word, gate->getInputPinDynamic("A"));
        const auto b_word = l.join(slice(b, first, take));
        l.wire(b_word, gate->getInputPinDynamic("B"));
        const auto bits = l.split(gate->getOutputPinDynamic("OUT"));
        out.insert(out.end(), bits.begin(), bits.end());
        first += take;
    }
    return out;
}
// One bit copied to `width` bits by a zero-delay Rewire.
inline V spread(Logic& l, P bit, size_t width) {
    if (width == 1) return V{bit};
    std::vector<Rewire::BitMap> map;
    for (size_t i = 0; i < width; ++i) map.emplace_back("IN", 0, "OUT", i);
    auto copy = l.builder().addNewComponent<Rewire>(l.id("SPREAD"),
        std::vector<Rewire::WireSpec>{{"IN", 1}}, std::vector<Rewire::WireSpec>{{"OUT", width}}, map);
    l.wire(bit, copy->getInputPinDynamic("IN"));
    return l.split(copy->getOutputPinDynamic("OUT"));
}
// bits[i] op bit for every i: the bit spread over each piece.
inline V gateWithBit(Logic& l, GateKind kind, const V& bits, P bit) {
    V out;
    for (size_t first = 0; first < bits.size();) {
        const size_t take = std::min<size_t>(32, bits.size() - first);
        const auto piece = slice(bits, first, take);
        V part;
        if (take == 1) part = V{bitGate(l, kind, piece[0], bit)};
        else {
            const auto copies = spread(l, bit, take);
            part = gateWords(l, kind, piece, copies);
        }
        out.insert(out.end(), part.begin(), part.end());
        first += take;
    }
    return out;
}
inline V xorWith(Logic& l, const V& bits, P bit) { return gateWithBit(l, GateKind::Xor, bits, bit); }
// Every bit inverted, as NOTGate<W> words.
inline V invertAll(Logic& l, const V& bits) {
    V out;
    for (size_t first = 0; first < bits.size();) {
        const size_t take = std::min<size_t>(32, bits.size() - first);
        const auto piece = slice(bits, first, take);
        if (take == 1) out.push_back(l.inv(piece[0]));
        else {
            const auto word = l.join(piece);
            const auto inverted = l.split(l.invertWord(word));
            out.insert(out.end(), inverted.begin(), inverted.end());
        }
        first += take;
    }
    return out;
}
// low when select is 0, high when 1. A 4-, 8-, 16- or 32-bit piece is one
// Mux<2,W>; any other piece two ANDGate<W> and an ORGate<W> around one shared
// select inverter: the gates of a bit-by-bit multiplexer either way.
inline V choose(Logic& l, P select, const V& low, const V& high) {
    if (low.size() != high.size()) throw std::logic_error("float choose width mismatch");
    if (low.size() == 1) return V{l.choose({select, low[0], high[0]})};
    V out;
    P not_select;
    for (size_t first = 0; first < low.size();) {
        const size_t take = std::min<size_t>(32, low.size() - first);
        const auto lo = slice(low, first, take), hi = slice(high, first, take);
        V part;
        if (take == 4 || take == 8 || take == 16 || take == 32) part = l.mux({select, lo, hi});
        else if (take == 1) part = V{l.choose({select, lo[0], hi[0]})};
        else {
            if (!not_select) not_select = l.inv(select);
            const auto low_kept = gateWithBit(l, GateKind::And, lo, not_select);
            const auto high_kept = gateWithBit(l, GateKind::And, hi, select);
            part = gateWords(l, GateKind::Or, low_kept, high_kept);
        }
        out.insert(out.end(), part.begin(), part.end());
        first += take;
    }
    return out;
}
// The OR (AND) of every bit: halves combined by word gates, level by level
// (n − 1 two-input gates and ceil(log2 n) levels, as a tree of loose gates).
inline P reduceBits(Logic& l, V v, GateKind kind, bool empty_value) {
    if (v.empty()) return l.bit(empty_value);
    while (v.size() > 1) {
        const size_t half = v.size() / 2;
        auto next = gateWords(l, kind, slice(v, 0, half), slice(v, half, half));
        if (v.size() % 2) next.push_back(v.back());
        v = std::move(next);
    }
    return v[0];
}
inline P anyOf(Logic& l, const V& v) { return reduceBits(l, v, GateKind::Or, false); }
inline P allOf(Logic& l, const V& v) { return reduceBits(l, v, GateKind::And, true); }
// Zero-extends to `width` bits.
inline V widen(Logic& l, V v, size_t width) {
    while (v.size() < width) v.push_back(l.bit(false));
    if (v.size() > width) throw std::logic_error("float widen narrows");
    return v;
}
// The width of a prefix adder at or above n (8, 16, 32 or 64 by two 32s).
inline size_t adderWidth(size_t n) { return n <= 8 ? 8 : n <= 16 ? 16 : n <= 32 ? 32 : (n + 31) / 32 * 32; }

// a + b + carry over max(width) bits, both zero-extended; returns the sum
// bits (same width as the wider input, plus one carry bit at the top).
inline V addWide(Logic& l, const V& a, const V& b, P carry) {
    const size_t width = std::max(a.size(), b.size());
    const size_t padded = adderWidth(width + 1);
    const auto x = widen(l, a, padded);
    const auto y = widen(l, b, padded);
    V sum;
    if (padded <= 32) sum = l.add({x, y, carry}).first;
    else {
        for (size_t first = 0; first < padded; first += 32) {
            const auto part = l.add({slice(x, first, 32), slice(y, first, 32), carry});
            sum.insert(sum.end(), part.first.begin(), part.first.end());
            carry = part.second;
        }
    }
    return slice(sum, 0, width + 1);
}
// a − b over max(width) bits; returns (difference, no borrow = a >= b).
inline std::pair<V, P> subtractWide(Logic& l, const V& a, const V& b) {
    const size_t width = std::max(a.size(), b.size());
    const auto x = widen(l, a, width);
    const auto y = widen(l, b, width);
    const auto inverted = invertAll(l, y);
    const auto one = l.bit(true);
    const auto sum = addWide(l, x, inverted, one);
    return {slice(sum, 0, width), sum[width]};
}
// The word of constant `value`, `width` bits.
inline V constantBits(Logic& l, uint64_t value, size_t width) {
    V v;
    for (size_t i = 0; i < width; ++i) v.push_back(l.bit((value >> i) & 1));
    return v;
}

// The rounding mode, decoded once per unit.
struct Mode { P nearest_even, nearest_away, down, up; };
inline Mode decodeMode(Logic& l, const V& rm) {
    const auto n0 = l.inv(rm[0]);
    const auto n1 = l.inv(rm[1]);
    const auto n2 = l.inv(rm[2]);
    Mode m;
    m.nearest_even = l.all({n2, n1, n0});
    m.down = l.all({n2, rm[1], n0});
    m.up = l.all({n2, rm[1], rm[0]});
    m.nearest_away = l.all({rm[2], n1, n0});
    return m;
}
// Whether to add one at the last kept place (see Rounder).
inline P roundsUp(Logic& l, const Mode& m, P last, P guard, P sticky, P negative) {
    const auto inexact = l.lor({guard, sticky});
    const auto tie_or_more = l.lor({sticky, last});
    const auto even = l.all({m.nearest_even, guard, tie_or_more});
    const auto away = l.land({m.nearest_away, guard});
    const auto down = l.all({m.down, negative, inexact});
    const auto positive = l.inv(negative);
    const auto up = l.all({m.up, positive, inexact});
    return l.any({even, away, down, up});
}
// An overflow becomes ∞ (otherwise the largest finite value).
inline P overflowsToInfinity(Logic& l, const Mode& m, P negative) {
    const auto positive = l.inv(negative);
    const auto up = l.land({m.up, positive});
    const auto down = l.land({m.down, negative});
    return l.any({m.nearest_even, m.nearest_away, up, down});
}

// One operand taken apart.
struct Operand {
    P sign;
    V exponent;       // the stored field, E bits
    V fraction;       // F bits
    V significand;    // F + 1 bits: the fraction with the hidden bit
    V effective;      // E bits: the exponent field, 1 for a subnormal
    P zero, infinity, nan, signalling;
};
inline Operand unpack(Logic& l, const V& bits, fp::Format f) {
    Operand o;
    o.fraction = slice(bits, 0, f.fraction_bits);
    o.exponent = slice(bits, f.fraction_bits, f.exponent_bits);
    o.sign = bits.back();
    const auto exponent_any = anyOf(l, o.exponent);
    const auto exponent_all = allOf(l, o.exponent);
    const auto fraction_any = anyOf(l, o.fraction);
    const auto fraction_none = l.inv(fraction_any);
    const auto exponent_none = l.inv(exponent_any);
    o.significand = o.fraction;
    o.significand.push_back(exponent_any);
    o.effective = o.exponent;
    o.effective[0] = l.lor({o.exponent[0], exponent_none});
    o.zero = l.land({exponent_none, fraction_none});
    o.infinity = l.land({exponent_all, fraction_none});
    o.nan = l.land({exponent_all, fraction_any});
    const auto quiet = o.fraction.back();
    const auto not_quiet = l.inv(quiet);
    o.signalling = l.land({o.nan, not_quiet});
    return o;
}

// The blocks' logic (FloatBlocks.cpp), used by the block parts.
V leadingZerosLogic(Logic& l, const V& in, P& all_zero);
std::pair<V, P> alignLogic(ComponentBuilder& b, Logic& l, V value, const V& shift);
V normalizeLogic(ComponentBuilder& b, Logic& l, V value, const V& shift);
constexpr size_t widestPin = 64;

// A word wider than a pin is two pins, NAME (low 64 bits) and NAME_HIGH.
inline V readWord(Logic& l, IOComponent& self, const std::string& name, size_t width) {
    auto bits = l.split(self.getInputPinDynamic(name));
    if (width > widestPin) bits = concat(bits, l.split(self.getInputPinDynamic(name + "_HIGH")));
    return bits;
}
inline void driveWord(Logic& l, const V& bits, IOComponent& self, const std::string& name) {
    l.drive(slice(bits, 0, std::min(bits.size(), widestPin)), self.getOutputPinDynamic(name));
    if (bits.size() > widestPin) l.drive(slice(bits, widestPin, bits.size() - widestPin), self.getOutputPinDynamic(name + "_HIGH"));
}
inline void wireWord(Logic& l, const V& bits, const std::shared_ptr<IOComponent>& part, const std::string& name) {
    l.wire(l.join(slice(bits, 0, std::min(bits.size(), widestPin))), part->getInputPinDynamic(name));
    if (bits.size() > widestPin) l.wire(l.join(slice(bits, widestPin, bits.size() - widestPin)), part->getInputPinDynamic(name + "_HIGH"));
}
inline V partWord(Logic& l, const std::shared_ptr<IOComponent>& part, const std::string& name, size_t width) {
    auto bits = l.split(part->getOutputPinDynamic(name));
    if (width > widestPin) bits = concat(bits, l.split(part->getOutputPinDynamic(name + "_HIGH")));
    return bits;
}

// A word wider than a pin (64 bits) is two pins: NAME, the low 64 bits, and
// NAME_HIGH, the rest.
inline void wordPins(IOComponent* p, const std::string& name, PinType type, size_t w) {
    p->addPinDynamic(name, type, std::min(w, widestPin));
    if (w > widestPin) p->addPinDynamic(name + "_HIGH", type, w - widestPin);
}

// --- Steps ------------------------------------------------------------------
// One step of a unit's algorithm as a part of its own, with named pins, so a
// reader opens the step instead of a sea of gates. The parent hands it named
// bit vectors and gets named bit vectors back; inside, `body` builds the gates
// from its inputs. A step is not in the catalog: the unit's compact form is
// the unit's whole gate list, steps included.
using Signals = std::vector<std::pair<std::string, V>>;
using Widths = std::vector<std::pair<std::string, size_t>>;
using StepValues = std::map<std::string, V>;
using StepBody = std::function<Signals(ComponentBuilder&, Logic&, const StepValues&)>;
class FloatStep : public IOComponent {
public:
    FloatStep(std::string name, std::string type, Widths inputs, Widths outputs, StepBody body)
        : IOComponent(std::move(name), [inputs, outputs](IOComponent* p) {
              for (const auto& [pin, width] : inputs) wordPins(p, pin, PinType::INPUT, width);
              for (const auto& [pin, width] : outputs) wordPins(p, pin, PinType::OUTPUT, width);
          }), type_(std::move(type)), inputs_(std::move(inputs)), outputs_(std::move(outputs)), body_(std::move(body)) {}
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder& b) override {
        Logic l(b);
        StepValues in;
        for (const auto& [pin, width] : inputs_) in[pin] = readWord(l, *this, pin, width);
        const auto out = body_(b, l, in);
        for (const auto& [pin, width] : outputs_) {
            const auto found = std::find_if(out.begin(), out.end(), [&](const auto& o) { return o.first == pin; });
            if (found == out.end() || found->second.size() != width)
                throw std::logic_error(type_ + ": step output " + pin + " missing or of another width");
            driveWord(l, found->second, *this, pin);
        }
        l.finish();
    }
private:
    std::string type_;
    Widths inputs_, outputs_;
    StepBody body_;
};
// The selector a profile names to run steps as single parts (the Block
// preset, FidelityPresets.hpp): a step is then one part running its own
// compiled gate list. Every unit built from steps uses it (float, GPU).
inline constexpr const char* stepSelector = "block.step";
// `shared`: steps of one unit with the same type, pins and shared name have
// the same gates (a body that does not depend on which copy it is), so one
// compiled program serves them all; empty keeps one program per step name.
inline StepValues step(ComponentBuilder& b, Logic& l, const std::string& name, const std::string& type, const Signals& inputs,
                       const Widths& outputs, StepBody body, const std::string& shared = {}) {
    Widths input_widths;
    for (const auto& [pin, bits] : inputs) input_widths.emplace_back(pin, bits.size());
    std::shared_ptr<IOComponent> part;
    const auto& context = b.getBuildContext();
    // Only a profile that names steps (a rule for stepSelector) changes them;
    // every other profile builds them as before, whatever its general rules.
    const auto names_steps = [](const BuildProfile& profile) {
        return std::any_of(profile.rules().begin(), profile.rules().end(),
                           [](const ProfileRule& r) { return r.selector.contract_id == std::string(stepSelector); });
    };
    if (context && names_steps(context->profile()) &&
        context->profile().decide(context->childPath(name), context->childDepth(), stepSelector, {}).fidelity == Fidelity::Behavioral) {
        // The step's gates depend on the unit (contract and parameters), the
        // step's name and its pins.
        std::string identity = type + "|" + (shared.empty() ? name : "shared:" + shared);
        for (const auto& [pin, width] : input_widths) identity += "|" + pin + ":" + std::to_string(width);
        for (const auto& [pin, width] : outputs) identity += "|>" + pin + ":" + std::to_string(width);
        if (const auto& s = context->selection()) identity += "|" + s->contract_id + "|" + canonicalizeParameters(context->parameters());
        else identity += "|" + context->childPath(name);
        part = circuit::detail::addGateListStep(b, name, type,
            [input_widths, outputs](IOComponent* p) {
                for (const auto& [pin, width] : input_widths) wordPins(p, pin, PinType::INPUT, width);
                for (const auto& [pin, width] : outputs) wordPins(p, pin, PinType::OUTPUT, width);
            },
            identity, [&](const std::shared_ptr<BuildContext>& scope) -> std::shared_ptr<IOComponent> {
                return Component::createWithContext<FloatStep>(scope->child("GATES", std::nullopt), "GATES", type, input_widths, outputs, body);
            });
    } else part = b.addNewComponent<FloatStep>(name, type, input_widths, outputs, std::move(body));
    for (const auto& [pin, bits] : inputs) wireWord(l, bits, part, pin);
    StepValues out;
    for (const auto& [pin, width] : outputs) out[pin] = partWord(l, part, pin, width);
    return out;
}
// One bit of a step's values.
inline P bitOf(const StepValues& v, const std::string& name) { return v.at(name).at(0); }

// Adds a child part and returns it (one statement per part).
inline std::shared_ptr<IOComponent> part(ComponentBuilder& b, const ComponentFamily& family, const std::string& name) {
    return b.add(family, name);
}
inline V countLeadingZeros(ComponentBuilder& b, Logic& l, const V& bits, const std::string& name, P* all_zero = nullptr) {
    auto lzc = part(b, families::leadingZeroCounter(bits.size()), name);
    wireWord(l, bits, lzc, "IN");
    if (all_zero) *all_zero = lzc->getOutputPin("ALL_ZERO");
    return l.split(lzc->getOutputPinDynamic("COUNT"));
}
// Shift amount limited to the shifter's input width: any higher bit set
// gives all ones (a shift of at least the word's width).
inline V saturateShift(Logic& l, const V& amount, size_t width) {
    if (amount.size() <= width) return widen(l, amount, width);
    const auto high = anyOf(l, slice(amount, width, amount.size() - width));
    V out;
    for (size_t i = 0; i < width; ++i) out.push_back(l.lor({amount[i], high}));
    return out;
}
inline std::pair<V, P> alignRight(ComponentBuilder& b, Logic& l, const V& bits, const V& amount, const std::string& name) {
    const auto shift = saturateShift(l, amount, bitsFor(bits.size()));
    auto shifter = part(b, families::alignShifter(bits.size()), name);
    wireWord(l, bits, shifter, "IN");
    l.wire(l.join(shift), shifter->getInputPinDynamic("SHIFT"));
    return {partWord(l, shifter, "OUT", bits.size()), shifter->getOutputPin("STICKY")};
}
inline V shiftLeft(ComponentBuilder& b, Logic& l, const V& bits, const V& amount, const std::string& name) {
    const auto shift = saturateShift(l, amount, bitsFor(bits.size()));
    auto shifter = part(b, families::normalizeShifter(bits.size()), name);
    wireWord(l, bits, shifter, "IN");
    l.wire(l.join(shift), shifter->getInputPinDynamic("SHIFT"));
    return partWord(l, shifter, "OUT", bits.size());
}
struct RoundOut { V significand; P carry, inexact; };
inline RoundOut round(ComponentBuilder& b, Logic& l, const V& significand, P guard, P sticky, P sign, const V& rm, const std::string& name) {
    auto rounder = part(b, families::rounder(significand.size()), name);
    l.wire(l.join(significand), rounder->getInputPinDynamic("SIG"));
    l.wire(guard, rounder->getInputPin("GUARD"));
    l.wire(sticky, rounder->getInputPin("STICKY"));
    l.wire(sign, rounder->getInputPin("SIGN"));
    l.wire(l.join(rm), rounder->getInputPinDynamic("RM"));
    return {l.split(rounder->getOutputPinDynamic("OUT")), rounder->getOutputPin("CARRY"), rounder->getOutputPin("INEXACT")};
}

// A register of any width from the register family's widths (1–5, 8, 16,
// 32): 32-bit words, the last one at the next width up; Q has d's width.
inline V registerBits(Logic& l, const std::string& name, const V& d, P clk, P rst, P enable) {
    V q;
    for (size_t first = 0, k = 0; first < d.size(); ++k) {
        const size_t take = std::min<size_t>(32, d.size() - first);
        const size_t width = take <= 5 ? take : take <= 8 ? 8 : take <= 16 ? 16 : 32;
        const auto word = widen(l, slice(d, first, take), width);
        auto reg = l.reg(d.size() <= 32 ? name : name + "_" + std::to_string(k), width, clk, rst, enable);
        l.wire(l.join(word), reg->getInputPinDynamic("D"));
        const auto bits = l.split(reg->getOutputPinDynamic("Q"));
        q.insert(q.end(), bits.begin(), bits.begin() + take);
        first += take;
    }
    return q;
}

} // namespace circuit::floating::detail
