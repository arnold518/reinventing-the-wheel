#include "fp/FloatReference.hpp"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace circuit::fp {
namespace {
using u128 = unsigned __int128;

int msb(u128 v) {
    const uint64_t high = uint64_t(v >> 64);
    return high ? 127 - __builtin_clzll(high) : 63 - __builtin_clzll(uint64_t(v));
}

// A finite nonzero value as magnitude × 2^exponent.
struct Exact { bool negative = false; u128 magnitude = 0; int exponent = 0; };
Exact unpack(Format f, uint64_t bits) {
    Exact x;
    x.negative = (bits & f.signBit()) != 0;
    const uint64_t field = (bits & f.exponentMask()) >> f.fraction_bits, fraction = bits & f.fractionMask();
    if (field == 0) { x.magnitude = fraction; x.exponent = f.minExponent() - int(f.fraction_bits); }
    else { x.magnitude = fraction | (uint64_t{1} << f.fraction_bits); x.exponent = int(field) - f.bias() - int(f.fraction_bits); }
    return x;
}
uint64_t zero(Format f, bool negative) { return negative ? f.signBit() : 0; }
uint64_t negate(Format f, uint64_t bits) { return bits ^ f.signBit(); }

// magnitude >> drop rounded by the mode; inexact when bits were lost.
struct Rounded { u128 value = 0; bool inexact = false; };
Rounded roundShift(u128 magnitude, int drop, bool negative, Rounding mode) {
    if (drop <= 0) return {magnitude << -drop, false};
    u128 kept = 0, rest = magnitude, half = 0;
    bool below_half = true;   // drop >= 128: the whole value is below half a unit
    if (drop < 128) {
        kept = magnitude >> drop;
        rest = magnitude & ((u128{1} << drop) - 1);
        half = u128{1} << (drop - 1);
        below_half = rest < half;
    }
    const bool exactly_half = drop < 128 && rest == half;
    bool up = false;
    switch (mode) {
    case Rounding::NearestEven: up = !below_half && (!exactly_half || (kept & 1)); break;
    case Rounding::NearestAway: up = !below_half; break;
    case Rounding::TowardZero: break;
    case Rounding::Down: up = negative && rest != 0; break;
    case Rounding::Up: up = !negative && rest != 0; break;
    }
    return {kept + (up ? 1 : 0), rest != 0};
}

Result invalidNaN(Format f) { return {f.canonicalNaN(), Invalid}; }
Result quietNaN(Format f, bool signalling) { return {f.canonicalNaN(), uint8_t(signalling ? Invalid : 0)}; }

// x + y exactly, then rounded once (both finite and nonzero).
Result addExact(Format f, Exact x, Exact y, Rounding mode) {
    // x has the larger top bit; the smaller one far below every rounding
    // point is replaced by a tiny value of the same sign, which rounds the
    // same way (see the record of 2026-11-13: both lie strictly between two
    // multiples of 2^(x.exponent - 2), and every threshold is one).
    if (msb(x.magnitude) + x.exponent < msb(y.magnitude) + y.exponent) std::swap(x, y);
    if (y.exponent > x.exponent) {   // y's lowest bit above x's: align y down to x
        const int shift = y.exponent - x.exponent;
        y.magnitude <<= shift; y.exponent = x.exponent;
    }
    int diff = x.exponent - y.exponent;
    if (diff > msb(y.magnitude) + 3) { y.magnitude = 1; y.exponent = x.exponent - 3; diff = 3; }
    const u128 big = x.magnitude << diff, small = y.magnitude;
    Exact sum;
    sum.exponent = y.exponent;
    if (x.negative == y.negative) { sum.magnitude = big + small; sum.negative = x.negative; }
    else if (big >= small) { sum.magnitude = big - small; sum.negative = x.negative; }
    else { sum.magnitude = small - big; sum.negative = y.negative; }
    if (sum.magnitude == 0) return {zero(f, mode == Rounding::Down), 0};
    return roundExact(f, sum.negative, sum.magnitude, sum.exponent, mode);
}

u128 isqrt(u128 v, u128& remainder) {
    u128 result = 0, bit = u128{1} << 126;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= result + bit) { v -= result + bit; result = (result >> 1) + bit; }
        else result >>= 1;
        bit >>= 2;
    }
    remainder = v;
    return result;
}

// Ordering key of a non-NaN value (±0 equal).
__int128 key(Format f, uint64_t bits) {
    const __int128 magnitude = bits & ~f.signBit() & f.mask();
    return (bits & f.signBit()) ? -magnitude : magnitude;
}

Result toInteger(Format f, uint64_t a, Rounding mode, bool is_signed) {
    const int64_t low = is_signed ? -(int64_t{1} << 31) : 0;
    const int64_t high = is_signed ? (int64_t{1} << 31) - 1 : (int64_t{1} << 32) - 1;
    const auto pattern = [](int64_t v) { return uint64_t(uint32_t(v)); };
    if (isNaN(f, a)) return {pattern(high), Invalid};
    if (isInfinity(f, a)) return {pattern(isNegative(f, a) ? low : high), Invalid};
    if (isZero(f, a)) return {0, 0};
    const auto x = unpack(f, a);
    // Out of range before rounding when the value is 2^40 or more.
    if (msb(x.magnitude) + x.exponent >= 40) return {pattern(x.negative ? low : high), Invalid};
    const auto r = roundShift(x.magnitude, -x.exponent, x.negative, mode);
    const int64_t value = x.negative ? -int64_t(r.value) : int64_t(r.value);
    if (value < low || value > high) return {pattern(x.negative ? low : high), Invalid};
    return {pattern(value), uint8_t(r.inexact ? Inexact : 0)};
}
} // namespace

const char* roundingName(Rounding r) {
    switch (r) {
    case Rounding::NearestEven: return "RNE";
    case Rounding::TowardZero: return "RTZ";
    case Rounding::Down: return "RDN";
    case Rounding::Up: return "RUP";
    case Rounding::NearestAway: return "RMM";
    }
    return "?";
}

std::string flagNames(uint8_t flags) {
    std::string out;
    for (const auto& [bit, name] : {std::pair{Invalid, "NV"}, {DivideByZero, "DZ"}, {Overflow, "OF"}, {Underflow, "UF"}, {Inexact, "NX"}})
        if (flags & bit) out += (out.empty() ? "" : " ") + std::string(name);
    return out.empty() ? "-" : out;
}

bool isNaN(Format f, uint64_t b) { return (b & f.exponentMask()) == f.exponentMask() && (b & f.fractionMask()); }
bool isSignalingNaN(Format f, uint64_t b) { return isNaN(f, b) && !(b & f.quietBit()); }
bool isInfinity(Format f, uint64_t b) { return (b & f.exponentMask()) == f.exponentMask() && !(b & f.fractionMask()); }
bool isZero(Format f, uint64_t b) { return (b & ~f.signBit() & f.mask()) == 0; }
bool isSubnormal(Format f, uint64_t b) { return !(b & f.exponentMask()) && (b & f.fractionMask()); }
bool isNegative(Format f, uint64_t b) { return (b & f.signBit()) != 0; }

uint32_t classify(Format f, uint64_t b) {
    if (isNaN(f, b)) return isSignalingNaN(f, b) ? 1u << 8 : 1u << 9;
    const bool n = isNegative(f, b);
    if (isInfinity(f, b)) return n ? 1u << 0 : 1u << 7;
    if (isZero(f, b)) return n ? 1u << 3 : 1u << 4;
    if (isSubnormal(f, b)) return n ? 1u << 2 : 1u << 5;
    return n ? 1u << 1 : 1u << 6;
}

Result roundExact(Format f, bool negative, u128 magnitude, int exponent, Rounding mode) {
    if (!magnitude) return {zero(f, negative), 0};
    if (msb(magnitude) > 126) throw std::invalid_argument("roundExact: magnitude must be below 2^127");
    const int F = int(f.fraction_bits), top = msb(magnitude) + exponent;
    // Bounded exponent range: below the smallest normal the lowest kept bit
    // stays at the subnormals' 2^(emin - F).
    int lowest = std::max(top, f.minExponent()) - F;
    auto r = roundShift(magnitude, lowest - exponent, negative, mode);
    if (r.value >> (F + 1)) { r.value >>= 1; ++lowest; }   // rounded up to the next binade
    uint8_t flags = r.inexact ? Inexact : 0;
    // Tininess after rounding: rounded with an unbounded exponent range, is
    // the result below the smallest normal?
    if (r.inexact && top < f.minExponent() + 1) {
        const auto unbounded = roundShift(magnitude, top - F - exponent, negative, mode);
        const int rounded_top = top + (unbounded.value >> (F + 1) ? 1 : 0);
        if (rounded_top < f.minExponent()) flags |= Underflow;
    }
    if (!r.value) return {zero(f, negative), flags};
    const int result_top = msb(r.value) + lowest;
    if (result_top > f.maxExponent()) {
        flags |= Overflow | Inexact;
        const bool to_infinity = mode == Rounding::NearestEven || mode == Rounding::NearestAway ||
                                 (mode == Rounding::Up && !negative) || (mode == Rounding::Down && negative);
        return {to_infinity ? f.infinity(negative) : f.largest(negative), flags};
    }
    uint64_t bits = zero(f, negative);
    if (r.value >> F) bits |= (uint64_t(result_top + f.bias()) << F) | (uint64_t(r.value) & f.fractionMask());
    else bits |= uint64_t(r.value);   // subnormal: exponent field 0
    return {bits, flags};
}

Result add(Format f, uint64_t a, uint64_t b, Rounding mode) {
    if (isNaN(f, a) || isNaN(f, b)) return quietNaN(f, isSignalingNaN(f, a) || isSignalingNaN(f, b));
    if (isInfinity(f, a) || isInfinity(f, b)) {
        if (isInfinity(f, a) && isInfinity(f, b) && isNegative(f, a) != isNegative(f, b)) return invalidNaN(f);
        return {isInfinity(f, a) ? a : b, 0};
    }
    if (isZero(f, a) && isZero(f, b))
        return {zero(f, isNegative(f, a) == isNegative(f, b) ? isNegative(f, a) : mode == Rounding::Down), 0};
    if (isZero(f, a)) return {b, 0};
    if (isZero(f, b)) return {a, 0};
    return addExact(f, unpack(f, a), unpack(f, b), mode);
}

Result subtract(Format f, uint64_t a, uint64_t b, Rounding mode) {
    return add(f, a, isNaN(f, b) ? b : negate(f, b), mode);
}

Result multiply(Format f, uint64_t a, uint64_t b, Rounding mode) {
    if (isNaN(f, a) || isNaN(f, b)) return quietNaN(f, isSignalingNaN(f, a) || isSignalingNaN(f, b));
    const bool negative = isNegative(f, a) != isNegative(f, b);
    if (isInfinity(f, a) || isInfinity(f, b)) {
        if (isZero(f, a) || isZero(f, b)) return invalidNaN(f);
        return {f.infinity(negative), 0};
    }
    if (isZero(f, a) || isZero(f, b)) return {zero(f, negative), 0};
    const auto x = unpack(f, a), y = unpack(f, b);
    return roundExact(f, negative, x.magnitude * y.magnitude, x.exponent + y.exponent, mode);
}

Result fusedMultiplyAdd(Format f, uint64_t a, uint64_t b, uint64_t c, Rounding mode, bool negate_product, bool negate_addend) {
    const bool product_invalid = (isInfinity(f, a) && isZero(f, b)) || (isZero(f, a) && isInfinity(f, b));
    if (isNaN(f, a) || isNaN(f, b) || isNaN(f, c))
        return quietNaN(f, isSignalingNaN(f, a) || isSignalingNaN(f, b) || isSignalingNaN(f, c) || product_invalid);
    if (product_invalid) return invalidNaN(f);
    const bool product_negative = (isNegative(f, a) != isNegative(f, b)) != negate_product;
    const uint64_t addend = negate_addend ? negate(f, c) : c;
    const bool addend_negative = isNegative(f, addend);
    if (isInfinity(f, a) || isInfinity(f, b)) {
        if (isInfinity(f, addend) && addend_negative != product_negative) return invalidNaN(f);
        return {f.infinity(product_negative), 0};
    }
    if (isInfinity(f, addend)) return {addend, 0};
    if (isZero(f, a) || isZero(f, b)) {
        if (isZero(f, addend))
            return {zero(f, product_negative == addend_negative ? product_negative : mode == Rounding::Down), 0};
        return {addend, 0};
    }
    auto x = unpack(f, a);
    const auto y = unpack(f, b);
    Exact product{product_negative, x.magnitude * y.magnitude, x.exponent + y.exponent};
    if (isZero(f, addend)) return roundExact(f, product.negative, product.magnitude, product.exponent, mode);
    return addExact(f, product, unpack(f, addend), mode);
}

Result divide(Format f, uint64_t a, uint64_t b, Rounding mode) {
    if (isNaN(f, a) || isNaN(f, b)) return quietNaN(f, isSignalingNaN(f, a) || isSignalingNaN(f, b));
    const bool negative = isNegative(f, a) != isNegative(f, b);
    if (isInfinity(f, a)) return isInfinity(f, b) ? invalidNaN(f) : Result{f.infinity(negative), 0};
    if (isInfinity(f, b)) return {zero(f, negative), 0};
    if (isZero(f, b)) return isZero(f, a) ? invalidNaN(f) : Result{f.infinity(negative), DivideByZero};
    if (isZero(f, a)) return {zero(f, negative), 0};
    auto x = unpack(f, a), y = unpack(f, b);
    // Both magnitudes with their top bit at 62, then 64 more bits of quotient.
    const int sx = 62 - msb(x.magnitude), sy = 62 - msb(y.magnitude);
    const u128 dividend = (x.magnitude << sx) << 64, divisor = y.magnitude << sy;
    u128 quotient = dividend / divisor;
    int exponent = (x.exponent - sx - 64) - (y.exponent - sy);
    if (dividend % divisor) { quotient = (quotient << 1) | 1; --exponent; }   // sticky
    return roundExact(f, negative, quotient, exponent, mode);
}

Result squareRoot(Format f, uint64_t a, Rounding mode) {
    if (isNaN(f, a)) return quietNaN(f, isSignalingNaN(f, a));
    if (isZero(f, a)) return {a, 0};
    if (isNegative(f, a)) return invalidNaN(f);
    if (isInfinity(f, a)) return {a, 0};
    auto x = unpack(f, a);
    // An even exponent, and the magnitude raised to about 2^120.
    if (x.exponent & 1) { x.magnitude <<= 1; --x.exponent; }
    const int raise = (120 - msb(x.magnitude)) & ~1;
    x.magnitude <<= raise; x.exponent -= raise;
    u128 remainder = 0;
    u128 root = isqrt(x.magnitude, remainder);
    int exponent = x.exponent / 2;
    if (remainder) { root = (root << 1) | 1; --exponent; }   // sticky
    return roundExact(f, false, root, exponent, mode);
}

Result equal(Format f, uint64_t a, uint64_t b) {
    if (isNaN(f, a) || isNaN(f, b)) return {0, uint8_t(isSignalingNaN(f, a) || isSignalingNaN(f, b) ? Invalid : 0)};
    return {key(f, a) == key(f, b) ? 1u : 0u, 0};
}
Result less(Format f, uint64_t a, uint64_t b) {
    if (isNaN(f, a) || isNaN(f, b)) return {0, Invalid};
    return {key(f, a) < key(f, b) ? 1u : 0u, 0};
}
Result lessOrEqual(Format f, uint64_t a, uint64_t b) {
    if (isNaN(f, a) || isNaN(f, b)) return {0, Invalid};
    return {key(f, a) <= key(f, b) ? 1u : 0u, 0};
}
Result minimum(Format f, uint64_t a, uint64_t b) {
    const uint8_t flags = isSignalingNaN(f, a) || isSignalingNaN(f, b) ? Invalid : 0;
    if (isNaN(f, a) && isNaN(f, b)) return {f.canonicalNaN(), flags};
    if (isNaN(f, a)) return {b, flags};
    if (isNaN(f, b)) return {a, flags};
    if (key(f, a) == key(f, b)) return {isNegative(f, a) ? a : b, 0};
    return {key(f, a) < key(f, b) ? a : b, 0};
}
Result maximum(Format f, uint64_t a, uint64_t b) {
    const uint8_t flags = isSignalingNaN(f, a) || isSignalingNaN(f, b) ? Invalid : 0;
    if (isNaN(f, a) && isNaN(f, b)) return {f.canonicalNaN(), flags};
    if (isNaN(f, a)) return {b, flags};
    if (isNaN(f, b)) return {a, flags};
    if (key(f, a) == key(f, b)) return {isNegative(f, a) ? b : a, 0};
    return {key(f, a) > key(f, b) ? a : b, 0};
}

Result toInt32(Format f, uint64_t a, Rounding mode) { return toInteger(f, a, mode, true); }
Result toUint32(Format f, uint64_t a, Rounding mode) { return toInteger(f, a, mode, false); }
Result fromInt32(Format f, int32_t value, Rounding mode) {
    if (!value) return {0, 0};
    const bool negative = value < 0;
    return roundExact(f, negative, negative ? u128(-int64_t(value)) : u128(value), 0, mode);
}
Result fromUint32(Format f, uint32_t value, Rounding mode) {
    if (!value) return {0, 0};
    return roundExact(f, false, value, 0, mode);
}
Result convert(Format from, Format to, uint64_t a, Rounding mode) {
    if (isNaN(from, a)) return quietNaN(to, isSignalingNaN(from, a));
    const bool negative = isNegative(from, a);
    if (isInfinity(from, a)) return {to.infinity(negative), 0};
    if (isZero(from, a)) return {zero(to, negative), 0};
    const auto x = unpack(from, a);
    return roundExact(to, negative, x.magnitude, x.exponent, mode);
}

namespace {
// The summands of a dot product, or the special result when there is one.
struct Summands { std::vector<Exact> terms; bool special = false; uint64_t result = 0; bool all_negative_zero = true; };
Summands summands(const uint16_t* a, const uint16_t* b, size_t k, uint32_t c) {
    Summands s;
    bool positive_infinity = false, negative_infinity = false, nan = isNaN(FP32, c);
    for (size_t i = 0; i < k; ++i) {
        if (isNaN(FP16, a[i]) || isNaN(FP16, b[i])) { nan = true; continue; }
        const bool negative = isNegative(FP16, a[i]) != isNegative(FP16, b[i]);
        const bool infinite = isInfinity(FP16, a[i]) || isInfinity(FP16, b[i]);
        if (infinite && (isZero(FP16, a[i]) || isZero(FP16, b[i]))) { nan = true; continue; }
        if (infinite) { (negative ? negative_infinity : positive_infinity) = true; continue; }
        if (isZero(FP16, a[i]) || isZero(FP16, b[i])) { s.all_negative_zero = s.all_negative_zero && negative; continue; }
        s.all_negative_zero = false;
        const auto x = unpack(FP16, a[i]), y = unpack(FP16, b[i]);
        s.terms.push_back({negative, x.magnitude * y.magnitude, x.exponent + y.exponent});
    }
    if (isInfinity(FP32, c)) (isNegative(FP32, c) ? negative_infinity : positive_infinity) = true;
    else if (isZero(FP32, c)) s.all_negative_zero = s.all_negative_zero && isNegative(FP32, c);
    else if (!isNaN(FP32, c)) { s.all_negative_zero = false; s.terms.push_back(unpack(FP32, c)); }
    if (nan || (positive_infinity && negative_infinity)) { s.special = true; s.result = FP32.canonicalNaN(); }
    else if (positive_infinity || negative_infinity) { s.special = true; s.result = FP32.infinity(negative_infinity); }
    else if (s.terms.empty()) { s.special = true; s.result = zero(FP32, s.all_negative_zero); }
    return s;
}
} // namespace

uint64_t voltaDotProduct(const uint16_t* a, const uint16_t* b, size_t k, uint32_t c) {
    const auto s = summands(a, b, k, c);
    if (s.special) return s.result;
    int largest = -100000;
    for (const auto& t : s.terms) largest = std::max(largest, msb(t.magnitude) + t.exponent);
    const int unit = largest - int(FP32.fraction_bits);   // the largest summand's binary32 last place
    __int128 sum = 0;
    for (const auto& t : s.terms) {
        const int shift = t.exponent - unit;
        const u128 aligned = shift >= 0 ? t.magnitude << shift : shift > -127 ? t.magnitude >> -shift : 0;   // cut toward zero
        sum += t.negative ? -__int128(aligned) : __int128(aligned);
    }
    if (sum == 0) return 0;
    return roundExact(FP32, sum < 0, sum < 0 ? u128(-sum) : u128(sum), unit, Rounding::TowardZero).bits;
}

uint64_t exactDotProduct(const uint16_t* a, const uint16_t* b, size_t k, uint32_t c, Rounding mode) {
    const auto s = summands(a, b, k, c);
    if (s.special) return s.result;
    // The FP16 products are multiples of 2^-48 below 2^32: their exact sum
    // fits an __int128. The FP32 addend is then added exactly, rounding once.
    const int base = -48;
    __int128 products = 0;
    Exact addend;
    bool has_addend = false;
    for (const auto& t : s.terms) {
        if (t.magnitude >> 48) throw std::logic_error("exactDotProduct: unexpected summand");
        if (&t == &s.terms.back() && !isZero(FP32, c) && !isNaN(FP32, c) && !isInfinity(FP32, c)) { addend = t; has_addend = true; continue; }
        const u128 aligned = t.magnitude << (t.exponent - base);
        products += t.negative ? -__int128(aligned) : __int128(aligned);
    }
    if (products == 0 && !has_addend) return zero(FP32, mode == Rounding::Down);
    if (products == 0) return roundExact(FP32, addend.negative, addend.magnitude, addend.exponent, mode).bits;
    const Exact sum{products < 0, products < 0 ? u128(-products) : u128(products), base};
    if (!has_addend) return roundExact(FP32, sum.negative, sum.magnitude, sum.exponent, mode).bits;
    return addExact(FP32, sum, addend, mode).bits;
}

std::string describe(Format f, uint64_t b) {
    const std::string sign = isNegative(f, b) ? "-" : "+";
    if (isNaN(f, b)) return isSignalingNaN(f, b) ? "sNaN" : "qNaN";
    if (isInfinity(f, b)) return sign + "inf";
    if (isZero(f, b)) return sign + "0";
    // Hexadecimal significand, as C's %a: 1.<fraction>p<exponent>.
    const unsigned digits = (f.fraction_bits + 3) / 4;
    const uint64_t fraction = (b & f.fractionMask()) << (4 * digits - f.fraction_bits);
    std::string hex;
    for (unsigned i = 0; i < digits; ++i) hex = "0123456789abcdef"[(fraction >> (4 * i)) & 15] + hex;
    while (hex.size() > 1 && hex.back() == '0') hex.pop_back();
    const bool sub = isSubnormal(f, b);
    const int exponent = sub ? f.minExponent() : int((b & f.exponentMask()) >> f.fraction_bits) - f.bias();
    return sign + "0x" + (sub ? "0." : "1.") + hex + "p" + (exponent >= 0 ? "+" : "") + std::to_string(exponent) + (sub ? " (sub)" : "");
}

} // namespace circuit::fp
