// Checks the bit-exact float reference (include/fp/FloatReference.hpp)
// against the host processor (x86-64: IEEE 754 with tininess after rounding,
// as RISC-V). Compiled with -frounding-math so every host operation runs in
// the rounding mode set at run time.
//
//   FP32: add, subtract, multiply, FMA, divide, square root, compare,
//         int32 conversions, in the four host rounding modes, on special
//         values and random bit patterns; FP32 operations directly in host
//         hardware (FMA instruction).
//   FP16: every one of the 65,536 values converted to FP32 (exact) and back;
//         FP32 → FP16 on random patterns; add, multiply, divide and square
//         root on random pairs computed exactly (or with 53 ≥ 2·11 + 2 bits,
//         where one more rounding is harmless) in double, FMA exactly in
//         binary128, then one host conversion to FP16 in the rounding mode.
//   RMM (no host mode): hand-made ties.
// Host results are volatile: an optimizing compiler may otherwise move the
// operation past the read of the exception flags.
// Results must be equal bit for bit (any NaN where the reference gives its
// canonical NaN, since the host keeps payloads) and the flags must be equal.
#include "fp/FloatReference.hpp"
#include <algorithm>
#include <array>
#include <cfenv>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <quadmath.h>
#include <random>
#include <vector>

using namespace circuit::fp;

namespace {
uint8_t hostFlags() {
    const int e = std::fetestexcept(FE_ALL_EXCEPT);
    return uint8_t((e & FE_INEXACT ? Inexact : 0) | (e & FE_UNDERFLOW ? Underflow : 0) | (e & FE_OVERFLOW ? Overflow : 0) |
                   (e & FE_DIVBYZERO ? DivideByZero : 0) | (e & FE_INVALID ? Invalid : 0));
}
const std::pair<Rounding, int> MODES[] = {{Rounding::NearestEven, FE_TONEAREST}, {Rounding::TowardZero, FE_TOWARDZERO},
                                          {Rounding::Down, FE_DOWNWARD}, {Rounding::Up, FE_UPWARD}};
float f32(uint32_t b) { float f; std::memcpy(&f, &b, 4); return f; }
uint32_t bits32(float f) { uint32_t b; std::memcpy(&b, &f, 4); return b; }
_Float16 f16(uint16_t b) { _Float16 f; std::memcpy(&f, &b, 2); return f; }
uint16_t bits16(_Float16 f) { uint16_t b; std::memcpy(&b, &f, 2); return b; }

size_t checked = 0, failed = 0;
void compare(const char* what, Format f, Rounding mode, std::initializer_list<uint64_t> operands, Result want, uint64_t host_bits,
             uint8_t host_flags) {
    ++checked;
    const bool same_value = isNaN(f, want.bits) ? isNaN(f, host_bits) : want.bits == host_bits;
    if (same_value && want.flags == host_flags) return;
    static std::map<std::string, size_t> kinds;
    ++failed;
    if (++kinds[what] <= 3) {
        std::cerr << what << ' ' << roundingName(mode) << " (";
        for (auto o : operands) std::cerr << ' ' << describe(f, o);
        std::cerr << " ): reference " << describe(f, want.bits) << " [" << flagNames(want.flags) << "], host "
                  << describe(f, host_bits) << " [" << flagNames(host_flags) << "]\n";
    }
}

// Interesting patterns of a format: zeros, subnormals, normal boundaries,
// infinities and NaNs, values near 1, plus random bits.
std::vector<uint64_t> specials(Format f) {
    std::vector<uint64_t> v{0, 1, 2, f.fractionMask(), f.fractionMask() - 1, uint64_t{1} << f.fraction_bits,
                            (uint64_t{1} << f.fraction_bits) + 1, f.largest(false), f.largest(false) - 1, f.infinity(false),
                            f.canonicalNaN(), f.exponentMask() | 1, uint64_t(f.bias()) << f.fraction_bits,
                            (uint64_t(f.bias()) << f.fraction_bits) | 1, (uint64_t(f.bias() - 1) << f.fraction_bits) | f.fractionMask(),
                            uint64_t(f.bias() + 1) << f.fraction_bits, (uint64_t(f.bias()) << f.fraction_bits) | f.quietBit()};
    const auto n = v.size();
    for (size_t i = 0; i < n; ++i) v.push_back(v[i] | f.signBit());
    return v;
}
uint64_t randomValue(Format f, std::mt19937_64& rng) {
    // Half the time any bits; otherwise an exponent near the middle or the
    // edges so sums cancel, products underflow and overflow.
    const uint64_t r = rng();
    if (r & 1) return rng() & f.mask();
    const int span = int((rng() % 3));
    const int top = (1 << f.exponent_bits) - 1;
    int exponent = span == 0 ? f.bias() + int(rng() % 9) - 4 : span == 1 ? int(rng() % 6) : top - 1 - int(rng() % 6);
    exponent = std::clamp(exponent, 0, top);
    return ((rng() & 1) ? f.signBit() : 0) | (uint64_t(exponent) << f.fraction_bits) | (rng() & f.fractionMask());
}

void fp32Binary(std::mt19937_64& rng, size_t randoms) {
    const Format f = FP32;
    std::vector<std::pair<uint64_t, uint64_t>> pairs;
    for (auto a : specials(f)) for (auto b : specials(f)) pairs.push_back({a, b});
    for (size_t i = 0; i < randoms; ++i) pairs.push_back({randomValue(f, rng), randomValue(f, rng)});
    for (const auto& [mode, host_mode] : MODES) {
        std::fesetround(host_mode);
        for (const auto& [a, b] : pairs) {
            volatile float x = f32(uint32_t(a)), y = f32(uint32_t(b));
            std::feclearexcept(FE_ALL_EXCEPT); volatile float s = x + y; uint8_t fl = hostFlags();
            compare("add32", f, mode, {a, b}, add(f, a, b, mode), bits32(s), fl);
            std::feclearexcept(FE_ALL_EXCEPT); s = x - y; fl = hostFlags();
            compare("sub32", f, mode, {a, b}, subtract(f, a, b, mode), bits32(s), fl);
            std::feclearexcept(FE_ALL_EXCEPT); s = x * y; fl = hostFlags();
            compare("mul32", f, mode, {a, b}, multiply(f, a, b, mode), bits32(s), fl);
            std::feclearexcept(FE_ALL_EXCEPT); s = x / y; fl = hostFlags();
            compare("div32", f, mode, {a, b}, divide(f, a, b, mode), bits32(s), fl);
            std::feclearexcept(FE_ALL_EXCEPT); s = __builtin_sqrtf(x); fl = hostFlags();
            compare("sqrt32", f, mode, {a}, squareRoot(f, a, mode), bits32(s), fl);
        }
    }
    std::fesetround(FE_TONEAREST);
    for (const auto& [a, b] : pairs) {   // comparisons: quiet equal, signalling less
        volatile float x = f32(uint32_t(a)), y = f32(uint32_t(b));
        std::feclearexcept(FE_ALL_EXCEPT); volatile bool r = x == y; uint8_t fl = hostFlags();
        compare("eq32", f, Rounding::NearestEven, {a, b}, equal(f, a, b), r, fl);
        std::feclearexcept(FE_ALL_EXCEPT); r = __builtin_isless(x, y) ? true : false; (void)r;
        // isless is quiet; the signalling form is the plain operator.
        std::feclearexcept(FE_ALL_EXCEPT); r = x < y; fl = hostFlags();
        compare("lt32", f, Rounding::NearestEven, {a, b}, less(f, a, b), r, fl);
        std::feclearexcept(FE_ALL_EXCEPT); r = x <= y; fl = hostFlags();
        compare("le32", f, Rounding::NearestEven, {a, b}, lessOrEqual(f, a, b), r, fl);
    }
}

void fp32Fma(std::mt19937_64& rng, size_t randoms) {
    const Format f = FP32;
    std::vector<std::array<uint64_t, 3>> triples;
    const auto sp = specials(f);
    for (size_t i = 0; i < sp.size(); i += 3) for (auto b : sp) for (size_t k = 0; k < sp.size(); k += 2) triples.push_back({sp[i], b, sp[k]});
    for (size_t i = 0; i < randoms; ++i) {
        // c near a × b so the sum cancels, every third triple.
        const uint64_t a = randomValue(f, rng), b = randomValue(f, rng);
        uint64_t c = randomValue(f, rng);
        if (i % 3 == 0) c = multiply(f, a, b).bits ^ (rng() & 0xff) ^ f.signBit();
        triples.push_back({a, b, c});
    }
    for (const auto& [mode, host_mode] : MODES) {
        std::fesetround(host_mode);
        for (const auto& [a, b, c] : triples) {
            volatile float x = f32(uint32_t(a)), y = f32(uint32_t(b)), z = f32(uint32_t(c));
            std::feclearexcept(FE_ALL_EXCEPT);
            const volatile float r = __builtin_fmaf(x, y, z);
            uint8_t flags = hostFlags();
            // RISC-V raises invalid for ∞ × 0 even when the addend is a quiet
            // NaN; x86 does not.
            if (isNaN(f, c) && ((isInfinity(f, a) && isZero(f, b)) || (isZero(f, a) && isInfinity(f, b)))) flags |= Invalid;
            compare("fma32", f, mode, {a, b, c}, fusedMultiplyAdd(f, a, b, c, mode), bits32(r), flags);
        }
    }
    std::fesetround(FE_TONEAREST);
}

void fp32Integers(std::mt19937_64& rng, size_t randoms) {
    const Format f = FP32;
    for (const auto& [mode, host_mode] : MODES) {
        std::fesetround(host_mode);
        for (size_t i = 0; i < randoms; ++i) {
            const int32_t v = int32_t(rng() >> (rng() % 40));
            std::feclearexcept(FE_ALL_EXCEPT);
            volatile int32_t iv = v; const volatile float r = float(iv);
            compare("i2f32", f, mode, {}, fromInt32(f, v, mode), bits32(r), hostFlags());
            const uint32_t u = uint32_t(rng() >> (rng() % 40));
            std::feclearexcept(FE_ALL_EXCEPT);
            volatile uint32_t uv = u; const volatile float ru = float(uv);
            compare("u2f32", f, mode, {}, fromUint32(f, u, mode), bits32(ru), hostFlags());
            // To int32 within range: the host's rounding to an integral value.
            const uint64_t a = randomValue(f, rng);
            const float x = f32(uint32_t(a));
            if (std::isnan(x) || std::fabs(x) >= 2147483648.0f) continue;
            std::feclearexcept(FE_ALL_EXCEPT);
            const float rounded = std::nearbyint(x);
            const Result want = toInt32(f, a, mode);
            compare("f2i32", f, mode, {a}, want, uint32_t(int32_t(rounded)), rounded != x ? Inexact : 0);
        }
    }
    std::fesetround(FE_TONEAREST);
    // Out of range and NaN: RISC-V's saturation with invalid only.
    const auto expect = [&](const char* what, Result got, uint32_t bits, uint8_t flags) {
        ++checked;
        if (got.bits != bits || got.flags != flags) {
            ++failed;
            std::cerr << what << ": " << std::hex << got.bits << " [" << flagNames(got.flags) << "]" << std::dec << '\n';
        }
    };
    expect("f2i NaN", toInt32(f, f.canonicalNaN()), 0x7fffffff, Invalid);
    expect("f2i +inf", toInt32(f, f.infinity(false)), 0x7fffffff, Invalid);
    expect("f2i -inf", toInt32(f, f.infinity(true)), 0x80000000, Invalid);
    expect("f2i 2^31", toInt32(f, 0x4f000000), 0x7fffffff, Invalid);
    expect("f2i -2^31", toInt32(f, 0xcf000000), 0x80000000, 0);
    expect("f2u -1", toUint32(f, 0xbf800000), 0, Invalid);
    expect("f2u -0.25 RTZ", toUint32(f, 0xbe800000, Rounding::TowardZero), 0, Inexact);
    expect("f2u NaN", toUint32(f, f.canonicalNaN()), 0xffffffff, Invalid);
    expect("f2u 2^32", toUint32(f, 0x4f800000), 0xffffffff, Invalid);
    expect("f2u 2^32-256", toUint32(f, 0x4f7fffff), 0xffffff00, 0);
}

void fp16(std::mt19937_64& rng, size_t randoms) {
    const Format h = FP16;
    // Every FP16 value to FP32 (exact) and back.
    for (uint32_t a = 0; a < 65536; ++a) {
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile _Float16 x = f16(uint16_t(a));
        const volatile float wide = float(x);
        const uint8_t fl = hostFlags();
        compare("h2s", FP32, Rounding::NearestEven, {a}, convert(h, FP32, a), bits32(wide), fl);
        const Result back = convert(FP32, h, bits32(wide));
        // The host already quieted a signalling NaN on the way up.
        compare("s2h(h)", h, Rounding::NearestEven, {a}, back, isNaN(h, a) ? h.canonicalNaN() : a, 0);
    }
    for (const auto& [mode, host_mode] : MODES) {
        std::fesetround(host_mode);
        for (size_t i = 0; i < randoms; ++i) {
            const uint64_t s = randomValue(FP32, rng) ;
            // FP32 values whose exponent reaches FP16's range and beyond.
            const uint64_t near = (s & 0x807fffff) | (uint64_t(127 - 28 + int(rng() % 48)) << 23);
            const uint64_t v = (rng() & 1) ? s : near;
            std::feclearexcept(FE_ALL_EXCEPT);
            volatile float x = f32(uint32_t(v));
            const volatile _Float16 r = _Float16(x);
            compare("s2h", h, mode, {v}, convert(FP32, h, v, mode), bits16(r), hostFlags());

            const uint64_t a = randomValue(h, rng), b = randomValue(h, rng), c = randomValue(h, rng);
            volatile double da = double(f16(uint16_t(a))), db = double(f16(uint16_t(b)));
            // Widening the operands (before the flags are cleared) is where
            // the host sees a signalling NaN; carry that invalid over.
            const uint8_t sa = isSignalingNaN(h, a) ? Invalid : 0, sb = isSignalingNaN(h, b) ? Invalid : 0,
                          sc = isSignalingNaN(h, c) ? Invalid : 0;
            std::feclearexcept(FE_ALL_EXCEPT);
            volatile double exact = da + db;   // exact in double
            volatile _Float16 out = _Float16(exact);
            compare("add16", h, mode, {a, b}, add(h, a, b, mode), bits16(out), uint8_t(hostFlags() | sa | sb));
            std::feclearexcept(FE_ALL_EXCEPT);
            exact = da * db;
            out = _Float16(exact);
            compare("mul16", h, mode, {a, b}, multiply(h, a, b, mode), bits16(out), uint8_t(hostFlags() | sa | sb));
            std::feclearexcept(FE_ALL_EXCEPT);
            exact = da / db;   // 53 bits, then 11: a second rounding is harmless (53 >= 2*11+2)
            out = _Float16(exact);
            compare("div16", h, mode, {a, b}, divide(h, a, b, mode), bits16(out), uint8_t(hostFlags() | sa | sb));
            std::feclearexcept(FE_ALL_EXCEPT);
            exact = __builtin_sqrt(da);
            out = _Float16(exact);
            compare("sqrt16", h, mode, {a}, squareRoot(h, a, mode), bits16(out), uint8_t(hostFlags() | sa));
            std::feclearexcept(FE_ALL_EXCEPT);
            volatile __float128 qa = __float128(f16(uint16_t(a))), qb = __float128(f16(uint16_t(b))), qc = __float128(f16(uint16_t(c)));
            const __float128 q = fmaq(qa, qb, qc);   // exact: at most 85 significant bits
            out = _Float16(q);
            compare("fma16", h, mode, {a, b, c}, fusedMultiplyAdd(h, a, b, c, mode), bits16(out), uint8_t(hostFlags() | sa | sb | sc));
        }
    }
    std::fesetround(FE_TONEAREST);
}

void nearestAway() {
    // RMM rounds ties away from zero; elsewhere it equals RNE.
    const Format f = FP32;
    const auto expect = [&](const char* what, Result got, uint64_t bits, uint8_t flags) {
        ++checked;
        if (got.bits != bits || got.flags != flags) {
            ++failed;
            std::cerr << what << ": " << describe(f, got.bits) << " [" << flagNames(got.flags) << "]\n";
        }
    };
    // 1 + 2^-24 is a tie between 1 and 1 + 2^-23.
    expect("RMM tie up", add(f, 0x3f800000, 0x33800000, Rounding::NearestAway), 0x3f800001, Inexact);
    expect("RNE tie even", add(f, 0x3f800000, 0x33800000, Rounding::NearestEven), 0x3f800000, Inexact);
    expect("RMM tie negative", add(f, 0xbf800000, 0xb3800000, Rounding::NearestAway), 0xbf800001, Inexact);
    expect("RMM below tie", add(f, 0x3f800000, 0x33000000, Rounding::NearestAway), 0x3f800000, Inexact);
    expect("RMM overflow", multiply(f, f.largest(false), 0x40000000, Rounding::NearestAway), f.infinity(false), Overflow | Inexact);
    // 2.5 → 3 (RMM) and 2 (RNE) as integers.
    expect("RMM int", toInt32(f, 0x40200000, Rounding::NearestAway), 3, Inexact);
    expect("RNE int", toInt32(f, 0x40200000, Rounding::NearestEven), 2, Inexact);
    expect("RMM int negative", toInt32(f, 0xc0200000, Rounding::NearestAway), uint32_t(-3), Inexact);
    // FP16: 1 + 2^-11 ties.
    expect("RMM fp16", convert(f, FP16, 0x3f801000, Rounding::NearestAway), 0x3c01, Inexact);
}
// The V100 probes of Fasi et al. (MIMS EPrint 2020.10, § III), each with
// the result they report for the tensor core.
void voltaProbes() {
    const auto h = [](double v) { return bits16(_Float16(v)); };
    const auto s = [](double v) { return bits32(float(v)); };
    struct Probe { const char* what; std::array<double, 4> a, b; double c, expected; };
    const double u24 = std::ldexp(1.0, -24), u23 = std::ldexp(1.0, -23), u22 = std::ldexp(1.0, -22), u11 = std::ldexp(1.0, -11);
    const std::vector<Probe> probes{
        {"subnormal input", {u24, 0, 0, 0}, {4, 0, 0, 0}, 0, u22},
        {"subnormal output", {std::ldexp(1.0, -14), 0, 0, 0}, {0.5, 0, 0, 0}, 0, std::ldexp(1.0, -15)},
        {"subnormal cut", {1, 1, 0, 0}, {3 * u24, 2, 0, 0}, 0, 2},
        {"exact products", {1 - u11, 1 - u11, 1 - u11, 1 - u11}, {1 - u11, 1 - u11, 1 - u11, 1 - u11}, 0, 4 * ((1 - u11) * (1 - u11))},
        {"no extra rounding", {1, 1, 1, 1}, {u24, u24, u24, u24}, 1, 1},
        {"toward zero", {1, 1, 0, 0}, {2, 0.75 * u22, 0, 0}, 0, 2},
        {"toward zero, negative", {1, 1, 0, 0}, {-2, -0.75 * u22, 0, 0}, 0, -2},
        {"no guard bits", {1, 0, 0, 0}, {1, 0, 0, 0}, -1 + u24, u23},
        {"normalized at the end", {1, 1, 1, 1}, {u24, u24, u24, u24}, 1 - u24, 1 + u23},
        {"carry bits", {1, 1, 1, 1}, {1, 1, 1, u23}, 1 + u22 + u23, 4 + std::ldexp(1.0, -21)},
        {"carry bits, other order", {1, 1, 1, 1}, {u23, 1, 1, 1}, 1 + u22 + u23, 4 + std::ldexp(1.0, -21)},
    };
    for (const auto& p : probes) {
        uint16_t a[4], b[4];
        for (int i = 0; i < 4; ++i) { a[i] = h(p.a[i]); b[i] = h(p.b[i]); }
        const uint64_t got = voltaDotProduct(a, b, 4, s(p.c));
        ++checked;
        if (got != s(p.expected)) {
            ++failed;
            std::cerr << "Volta probe '" << p.what << "': " << describe(FP32, got) << ", V100 gave " << describe(FP32, s(p.expected)) << '\n';
        }
    }
}

// The exact dot product, rounded once, against binary128 on the host: the
// products and their sum are exact there; the addend is added rounding to
// odd at 113 bits, then rounded once to FP32.
void exactDots(std::mt19937_64& rng, size_t randoms) {
    std::fesetround(FE_TONEAREST);
    for (size_t i = 0; i < randoms; ++i) {
        uint16_t a[4], b[4];
        for (int j = 0; j < 4; ++j) { a[j] = uint16_t(randomValue(FP16, rng)); b[j] = uint16_t(randomValue(FP16, rng)); }
        const uint32_t c = uint32_t((i & 1) ? randomValue(FP32, rng) : (rng() & 0x807fffff) | (uint64_t(127 - 30 + rng() % 50) << 23));
        __float128 sum = 0;
        for (int j = 0; j < 4; ++j) sum += __float128(f16(a[j])) * __float128(f16(b[j]));
        // Adding c may round (c far below the products' sum); round to odd
        // there, so the final rounding to FP32 still sees which side of a
        // tie the exact sum lies (round-to-odd at 113 bits >= 24 + 2).
        std::fesetround(FE_TOWARDZERO);
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile __float128 total = sum + __float128(f32(c));
        __float128 odd = total;
        if (std::fetestexcept(FE_INEXACT)) { uint64_t w[2]; std::memcpy(w, &odd, 16); w[0] |= 1; std::memcpy(&odd, w, 16); }
        std::fesetround(FE_TONEAREST);
        const float host = float(odd);
        const uint64_t want = exactDotProduct(a, b, 4, c);
        ++checked;
        const bool same = isNaN(FP32, want) ? std::isnan(host) : want == bits32(host);
        if (!same && ++failed <= 20) std::cerr << "exact dot " << i << " [" << std::hex << a[0] << " " << b[0] << " " << a[1] << " " << b[1] << " " << a[2] << " " << b[2] << " " << a[3] << " " << b[3] << " " << c << std::dec << "]: " << describe(FP32, want) << ", host " << describe(FP32, bits32(host)) << '\n';
    }
}
} // namespace

int main(int argc, char** argv) {
    const size_t randoms = argc > 1 ? std::stoul(argv[1]) : 200000;
    std::mt19937_64 rng(20261113);
    fp32Binary(rng, randoms);
    fp32Fma(rng, randoms);
    fp32Integers(rng, randoms);
    fp16(rng, randoms);
    nearestAway();
    voltaProbes();
    exactDots(rng, randoms);
    std::cout << checked << " results compared with the host, " << failed << " differ\n";
    if (failed) { std::cerr << "FloatReferenceTest failed\n"; return 1; }
    std::cout << "FloatReferenceTest passed\n";
    return 0;
}
