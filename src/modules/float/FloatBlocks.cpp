#include "FloatLogic.hpp"
#include "components/GateListPartBehavioral.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include <map>
#include <memory>
#include <mutex>

namespace circuit::floating {
using namespace detail;

size_t bitsFor(size_t n) {
    size_t bits = 1;
    while ((size_t{1} << bits) <= n) ++bits;
    return bits;
}

std::string formatName(fp::Format f) {
    if (f == fp::FP16) return "FP16";
    if (f == fp::FP32) return "FP32";
    if (f == fp::BF16) return "BF16";
    return "E" + std::to_string(f.exponent_bits) + "F" + std::to_string(f.fraction_bits);
}

namespace {
void lzcPins(IOComponent* p, size_t w) {
    wordPins(p, "IN", PinType::INPUT, w);
    p->addPinDynamic("COUNT", PinType::OUTPUT, bitsFor(w));
    p->addPin("ALL_ZERO", PinType::OUTPUT);
}
void shifterPins(IOComponent* p, size_t w, bool sticky) {
    wordPins(p, "IN", PinType::INPUT, w);
    p->addPinDynamic("SHIFT", PinType::INPUT, bitsFor(w));
    wordPins(p, "OUT", PinType::OUTPUT, w);
    if (sticky) p->addPin("STICKY", PinType::OUTPUT);
}
void rounderPins(IOComponent* p, size_t precision) {
    p->addPinDynamic("SIG", PinType::INPUT, precision);
    for (auto n : {"GUARD", "STICKY", "SIGN"}) p->addPin(n, PinType::INPUT);
    p->addPin<3>("RM", PinType::INPUT);
    p->addPinDynamic("OUT", PinType::OUTPUT, precision);
    p->addPin("CARRY", PinType::OUTPUT);
    p->addPin("INEXACT", PinType::OUTPUT);
}
std::string sized(const char* kind, size_t n) { return std::string(kind) + "<" + std::to_string(n) + ">"; }
} // namespace

namespace detail {
// A tree over the input padded at the bottom to a power of two by one 1 and
// zeros: each node of 2^k bits gives (all zero, count of k bits); a node
// joins its halves: all zero = both; count = high all zero ? (1, low count)
// : (0, high count). The padding 1 stops the count at W.
V leadingZerosLogic(Logic& l, const V& in, P& all_zero) {
    const size_t width = in.size();
    size_t size = 1;
    while (size < width + 1) size <<= 1;
    V bits;   // most significant first
    for (size_t i = width; i-- > 0;) bits.push_back(in[i]);
    bits.push_back(l.bit(true));
    while (bits.size() < size) bits.push_back(l.bit(false));
    // Each level as word gates: one NOT word for the leaves, one AND word for
    // all the nodes' zero bits, and the nodes' count multiplexers as one
    // AND/AND/OR set of words with each node's select spread over its bits.
    struct Node { P zero; V count; };   // count most significant first
    std::vector<Node> level;
    const auto leaf_zero = invertAll(l, bits);
    for (const auto& zero : leaf_zero) level.push_back({zero, {}});
    while (level.size() > 1) {
        V highs, lows;
        for (size_t i = 0; i < level.size(); i += 2) { highs.push_back(level[i].zero); lows.push_back(level[i + 1].zero); }
        const auto zeros = gateWords(l, GateKind::And, highs, lows);
        std::vector<Node> next(level.size() / 2);
        for (size_t i = 0; i < next.size(); ++i) {
            next[i].zero = zeros[i];
            next[i].count.push_back(highs[i]);
        }
        const size_t k = level[0].count.size();
        if (k) {
            // chosen = high.zero ? low.count : high.count, least significant first.
            const auto not_highs = invertAll(l, highs);
            V high_counts, low_counts, keep_high, keep_low;
            for (size_t i = 0; i < next.size(); ++i) {
                const auto& high = level[2 * i];
                const auto& low = level[2 * i + 1];
                high_counts.insert(high_counts.end(), high.count.rbegin(), high.count.rend());
                low_counts.insert(low_counts.end(), low.count.rbegin(), low.count.rend());
                const auto keep = spread(l, not_highs[i], k);
                keep_high.insert(keep_high.end(), keep.begin(), keep.end());
                const auto take = spread(l, highs[i], k);
                keep_low.insert(keep_low.end(), take.begin(), take.end());
            }
            const auto from_high = gateWords(l, GateKind::And, high_counts, keep_high);
            const auto from_low = gateWords(l, GateKind::And, low_counts, keep_low);
            const auto chosen = gateWords(l, GateKind::Or, from_high, from_low);
            for (size_t i = 0; i < next.size(); ++i)
                for (size_t j = k; j-- > 0;) next[i].count.push_back(chosen[i * k + j]);
        }
        level = std::move(next);
    }
    V count(level[0].count.rbegin(), level[0].count.rend());   // least significant first
    count = widen(l, count, std::max(count.size(), bitsFor(width)));
    const auto any = anyOf(l, in);
    all_zero = l.inv(any);
    return slice(count, 0, bitsFor(width));
}
// One stage per SHIFT bit, distance 2^s, each a step part: the word moves
// right when the bit is 1, and the bits it drops are ORed into that stage's
// sticky bit; the stages' sticky bits are ORed at the end.
std::pair<V, P> alignLogic(ComponentBuilder& b, Logic& l, V value, const V& shift) {
    const size_t width = value.size();
    V stickies;
    for (size_t s = 0; s < shift.size(); ++s) {
        const size_t distance = size_t{1} << s;
        const auto stage = step(b, l, "STAGE_" + std::to_string(s),
            "AlignStage<" + std::to_string(width) + "," + std::to_string(distance) + ">",
            {{"IN", value}, {"SHIFT", V{shift[s]}}}, {{"OUT", width}, {"STICKY", 1}},
            [width, distance](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                const auto& v = in.at("IN");
                const auto on = in.at("SHIFT")[0];
                V moved;
                for (size_t i = 0; i < width; ++i) moved.push_back(i + distance < width ? v[i + distance] : g.bit(false));
                const auto dropped = anyOf(g, slice(v, 0, std::min(distance, width)));
                const auto sticky = g.land({on, dropped});
                const auto out = choose(g, on, v, moved);
                return {{"OUT", out}, {"STICKY", V{sticky}}};
            });
        stickies.push_back(bitOf(stage, "STICKY"));
        value = stage.at("OUT");
    }
    return {value, anyOf(l, stickies)};
}
V normalizeLogic(ComponentBuilder& b, Logic& l, V value, const V& shift) {
    const size_t width = value.size();
    for (size_t s = 0; s < shift.size(); ++s) {
        const size_t distance = size_t{1} << s;
        const auto stage = step(b, l, "STAGE_" + std::to_string(s),
            "NormalizeStage<" + std::to_string(width) + "," + std::to_string(distance) + ">",
            {{"IN", value}, {"SHIFT", V{shift[s]}}}, {{"OUT", width}},
            [width, distance](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                const auto& v = in.at("IN");
                V moved;
                for (size_t i = 0; i < width; ++i) moved.push_back(i >= distance ? v[i - distance] : g.bit(false));
                return {{"OUT", choose(g, in.at("SHIFT")[0], v, moved)}};
            });
        value = stage.at("OUT");
    }
    return value;
}
} // namespace detail

LeadingZeroCounter::LeadingZeroCounter(std::string name, size_t width)
    : IOComponent(std::move(name), [width](IOComponent* p) { lzcPins(p, width); }), width_(width), type_(sized("LeadingZeroCounter", width)) {}

// A tree over the input padded at the bottom to a power of two by one 1 and
// zeros: each node of 2^k bits gives (all zero, count of k bits); a node
// joins its halves: all zero = both; count = high all zero ? (1, low count)
// : (0, high count). The padding 1 stops the count at W.
void LeadingZeroCounter::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto in = readWord(l, *this, "IN", width_);
    P all_zero;
    const auto count = detail::leadingZerosLogic(l, in, all_zero);
    l.drive(count, getOutputPinDynamic("COUNT"));
    l.wire(all_zero, getOutputPin("ALL_ZERO"));
    l.finish();
}

AlignShifter::AlignShifter(std::string name, size_t width)
    : IOComponent(std::move(name), [width](IOComponent* p) { shifterPins(p, width, true); }), width_(width), type_(sized("AlignShifter", width)) {}

// One stage per SHIFT bit, distance 2^s: the word moves right when the bit
// is 1, and the bits it drops are ORed into that stage's sticky bit.
void AlignShifter::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    // One part-building call per statement, in the native (GCC, right-to-left) order.
    const auto shift = l.split(getInputPinDynamic("SHIFT"));
    const auto in = readWord(l, *this, "IN", width_);
    const auto [value, sticky] = detail::alignLogic(b, l, in, shift);
    driveWord(l, value, *this, "OUT");
    l.wire(sticky, getOutputPin("STICKY"));
    l.finish();
}

NormalizeShifter::NormalizeShifter(std::string name, size_t width)
    : IOComponent(std::move(name), [width](IOComponent* p) { shifterPins(p, width, false); }), width_(width), type_(sized("NormalizeShifter", width)) {}

void NormalizeShifter::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    // One part-building call per statement, in the native (GCC, right-to-left) order.
    const auto shift = l.split(getInputPinDynamic("SHIFT"));
    const auto in = readWord(l, *this, "IN", width_);
    driveWord(l, detail::normalizeLogic(b, l, in, shift), *this, "OUT");
    l.finish();
}

Rounder::Rounder(std::string name, size_t precision)
    : IOComponent(std::move(name), [precision](IOComponent* p) { rounderPins(p, precision); }), precision_(precision), type_(sized("Rounder", precision)) {}

void Rounder::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto sig = l.split(getInputPinDynamic("SIG"));
    const auto rm = l.split(getInputPin<3>("RM"));
    const auto mode = decodeMode(l, rm);
    const auto guard = getInputPin("GUARD");
    const auto sticky = getInputPin("STICKY");
    const auto up = roundsUp(l, mode, sig[0], guard, sticky, getInputPin("SIGN"));
    const auto zero = constantBits(l, 0, precision_);
    const auto sum = addWide(l, sig, zero, up);
    l.drive(slice(sum, 0, precision_), getOutputPinDynamic("OUT"));
    l.wire(sum[precision_], getOutputPin("CARRY"));
    l.wire(l.lor({guard, sticky}), getOutputPin("INEXACT"));
    l.finish();
}

// The block sizes the FP16 (P = 11) and FP32 (P = 24) units build: the
// adder's sum (P + 3) and aligned operand (P + 2), the product (2P), the
// FMA's window (3P + 4) and its sum (3P + 5).
// The conversions add their windows: FP32 → FP16 (24), FP16 → FP32 (26),
// integer → float (32), float → integer (P + 34: 45, 58; Rounder<33>).
// The divider normalizes its operands (11, 24) and its quotient (P + 2: 13, 26).
// The FP32 FMA's window (76) and sum (77) are wider than a pin: those
// blocks take and give the word as two pins (NAME and NAME_HIGH).
std::vector<size_t> leadingZeroWidths() { return {11, 13, 14, 22, 24, 26, 27, 32, 38, 48, 77}; }
// The dot-product unit aligns 24-bit frames and normalizes a 27-bit sum.
std::vector<size_t> alignShiftWidths() { return {13, 22, 24, 26, 27, 32, 37, 38, 45, 48, 58, 76, 77}; }
std::vector<size_t> normalizeShiftWidths() { return {11, 13, 14, 22, 24, 26, 27, 32, 38, 48, 77}; }
std::vector<size_t> rounderPrecisions() { return {11, 24, 33}; }

} // namespace circuit::floating

namespace circuit::families {
namespace {
// Families made on first use for each size; their ID and type strings live
// beside them (ComponentFamily keeps views).
struct Held {
    std::string id, type;
    std::unique_ptr<ComponentFamily> family;
};
template<class Make> const ComponentFamily& held(const std::string& key, Make make) {
    static std::mutex lock;
    static std::map<std::string, std::unique_ptr<Held>> made;
    const std::lock_guard<std::mutex> guard(lock);
    auto& slot = made[key];
    if (!slot) slot = make();
    return *slot->family;
}
template<class T> std::unique_ptr<Held> sizedFamily(const std::string& id, const std::string& type, size_t n,
                                                     std::function<void(IOComponent*, size_t)> pins) {
    auto h = std::make_unique<Held>();
    h->id = id; h->type = type;
    const auto* self = h.get();
    h->family = std::make_unique<ComponentFamily>(h->id, h->type,
        [pins, n](IOComponent* p) { pins(p, n); },
        [n](const std::string& name, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<T>(c, name, n); },
        [self](const std::string& name, const std::shared_ptr<BuildContext>& c) { return circuit::detail::createGateListPart(*self->family, name, c); });
    return h;
}
} // namespace

const ComponentFamily& leadingZeroCounter(size_t width) {
    const auto id = "float.leading-zeros." + std::to_string(width);
    return held(id, [&] { return sizedFamily<floating::LeadingZeroCounter>(id, "LeadingZeroCounter<" + std::to_string(width) + ">", width,
        [](IOComponent* p, size_t w) { floating::lzcPins(p, w); }); });
}
const ComponentFamily& alignShifter(size_t width) {
    const auto id = "float.align-shift." + std::to_string(width);
    return held(id, [&] { return sizedFamily<floating::AlignShifter>(id, "AlignShifter<" + std::to_string(width) + ">", width,
        [](IOComponent* p, size_t w) { floating::shifterPins(p, w, true); }); });
}
const ComponentFamily& normalizeShifter(size_t width) {
    const auto id = "float.normalize-shift." + std::to_string(width);
    return held(id, [&] { return sizedFamily<floating::NormalizeShifter>(id, "NormalizeShifter<" + std::to_string(width) + ">", width,
        [](IOComponent* p, size_t w) { floating::shifterPins(p, w, false); }); });
}
const ComponentFamily& rounder(size_t precision) {
    const auto id = "float.round." + std::to_string(precision);
    return held(id, [&] { return sizedFamily<floating::Rounder>(id, "Rounder<" + std::to_string(precision) + ">", precision,
        [](IOComponent* p, size_t n) { floating::rounderPins(p, n); }); });
}
} // namespace circuit::families
