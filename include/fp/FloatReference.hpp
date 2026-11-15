#pragma once
// The bit-exact floating-point reference (Part II, stage 5a): IEEE 754
// binary formats with E exponent bits and F fraction bits (FP16 = E5 F10,
// FP32 = E8 F23), computed in plain integer C++ with no host floating point.
// It plays the role the RV32I instruction oracle plays for the cores: every
// float unit, the RV32F core and the tensor core are checked against it.
//
// Rules, those of RISC-V's F extension (and IEEE 754-2019 where RISC-V is
// silent):
//   - five rounding modes: to nearest even, toward zero, down, up, and to
//     nearest with ties away from zero (RMM);
//   - five sticky flags: invalid, divide by zero, overflow, underflow,
//     inexact (RISC-V's fflags bit order);
//   - tininess is detected after rounding; underflow is raised only when the
//     tiny result is also inexact;
//   - every NaN result is the canonical quiet NaN (sign 0, quiet bit set,
//     the rest 0); a signalling NaN operand raises invalid;
//   - subnormals are kept (flush-to-zero is a separate unit mode, not here).
#include <cstdint>
#include <string>

namespace circuit::fp {

struct Format {
    unsigned exponent_bits = 8, fraction_bits = 23;
    unsigned width() const { return 1 + exponent_bits + fraction_bits; }
    int bias() const { return (1 << (exponent_bits - 1)) - 1; }
    int minExponent() const { return 1 - bias(); }   // of the smallest normal
    int maxExponent() const { return bias(); }
    uint64_t signBit() const { return uint64_t{1} << (exponent_bits + fraction_bits); }
    uint64_t exponentMask() const { return ((uint64_t{1} << exponent_bits) - 1) << fraction_bits; }
    uint64_t fractionMask() const { return (uint64_t{1} << fraction_bits) - 1; }
    uint64_t mask() const { return width() >= 64 ? ~uint64_t{0} : (uint64_t{1} << width()) - 1; }
    uint64_t quietBit() const { return uint64_t{1} << (fraction_bits - 1); }
    uint64_t canonicalNaN() const { return exponentMask() | quietBit(); }
    uint64_t infinity(bool negative) const { return (negative ? signBit() : 0) | exponentMask(); }
    uint64_t largest(bool negative) const { return (negative ? signBit() : 0) | (exponentMask() - (uint64_t{1} << fraction_bits)) | fractionMask(); }
    bool operator==(const Format&) const = default;
};
inline constexpr Format FP16{5, 10};
inline constexpr Format FP32{8, 23};
inline constexpr Format BF16{8, 7};

enum class Rounding : uint8_t { NearestEven = 0, TowardZero = 1, Down = 2, Up = 3, NearestAway = 4 };
const char* roundingName(Rounding);

// RISC-V fflags bits.
enum Flag : uint8_t { Inexact = 1, Underflow = 2, Overflow = 4, DivideByZero = 8, Invalid = 16 };
std::string flagNames(uint8_t flags);

struct Result {
    uint64_t bits = 0;
    uint8_t flags = 0;
    bool operator==(const Result&) const = default;
};

// Classification of one value.
bool isNaN(Format, uint64_t);
bool isSignalingNaN(Format, uint64_t);
bool isInfinity(Format, uint64_t);
bool isZero(Format, uint64_t);
bool isSubnormal(Format, uint64_t);
bool isNegative(Format, uint64_t);
// RISC-V FCLASS: one of ten bits (-inf, -normal, -subnormal, -0, +0,
// +subnormal, +normal, +inf, signalling NaN, quiet NaN).
uint32_t classify(Format, uint64_t);

Result add(Format, uint64_t a, uint64_t b, Rounding = Rounding::NearestEven);
Result subtract(Format, uint64_t a, uint64_t b, Rounding = Rounding::NearestEven);
Result multiply(Format, uint64_t a, uint64_t b, Rounding = Rounding::NearestEven);
// a × b + c with one rounding; negate_product and negate_addend give
// RISC-V's FMSUB (c negated), FNMSUB (product negated) and FNMADD (both).
Result fusedMultiplyAdd(Format, uint64_t a, uint64_t b, uint64_t c, Rounding = Rounding::NearestEven,
                        bool negate_product = false, bool negate_addend = false);
Result divide(Format, uint64_t a, uint64_t b, Rounding = Rounding::NearestEven);
Result squareRoot(Format, uint64_t a, Rounding = Rounding::NearestEven);

// Comparisons: equal is quiet (invalid only for a signalling NaN); less and
// less-or-equal are signalling (invalid for any NaN). bits is 0 or 1.
Result equal(Format, uint64_t a, uint64_t b);
Result less(Format, uint64_t a, uint64_t b);
Result lessOrEqual(Format, uint64_t a, uint64_t b);
// RISC-V FMIN/FMAX (IEEE 754-2019 minimumNumber/maximumNumber): a NaN
// operand yields the other operand, two NaNs the canonical NaN; -0 < +0.
Result minimum(Format, uint64_t a, uint64_t b);
Result maximum(Format, uint64_t a, uint64_t b);

// Conversions. To an integer: rounded by the mode; NaN and too-large
// positive values give the largest integer, too-large negative values the
// smallest, all with invalid (RISC-V FCVT.W[U].S). bits holds the 32-bit
// pattern.
Result toInt32(Format, uint64_t a, Rounding = Rounding::NearestEven);
Result toUint32(Format, uint64_t a, Rounding = Rounding::NearestEven);
Result fromInt32(Format, int32_t value, Rounding = Rounding::NearestEven);
Result fromUint32(Format, uint32_t value, Rounding = Rounding::NearestEven);
// Between formats (FP16 ↔ FP32 and any other pair).
Result convert(Format from, Format to, uint64_t a, Rounding = Rounding::NearestEven);

// The exact value sign × magnitude × 2^exponent rounded into the format
// (magnitude nonzero, below 2^127): the common last step of every
// operation, exposed for the units' tests and the tensor-core model.
Result roundExact(Format, bool negative, unsigned __int128 magnitude, int exponent, Rounding);

// One row of a Volta tensor core (Part II, stage 6): FP16 a[i] × b[i] for
// i < k, plus the FP32 addend c, to FP32, as measured on the V100 by Fasi,
// Higham, Mikaitis and Pranesh ("Numerical behavior of NVIDIA tensor
// cores", MIMS EPrint 2020.10 / PeerJ CS 2021):
//   - the products are exact;
//   - every summand is aligned to the exponent of the largest in magnitude
//     and cut (toward zero) at binary32 precision there: no guard bits;
//   - the aligned summands are added exactly (the accumulator has carry
//     bits), and only the sum is normalized, rounded toward zero to FP32.
// NaN or ∞ × 0 or ∞ − ∞ gives the canonical NaN; another ∞ is kept; an
// overflow gives the largest finite value (round toward zero); a zero sum
// is +0 unless every summand is -0. No flags (the GPU has none).
uint64_t voltaDotProduct(const uint16_t* a, const uint16_t* b, size_t k, uint32_t c);
// The same sum computed exactly and rounded once (to nearest even), for
// comparing the tensor core's error.
uint64_t exactDotProduct(const uint16_t* a, const uint16_t* b, size_t k, uint32_t c, Rounding = Rounding::NearestEven);

// A short readable form: "+1.5 × 2^3", "-0", "+inf", "qNaN", "+0x1.8p-14 (sub)".
std::string describe(Format, uint64_t);

} // namespace circuit::fp
