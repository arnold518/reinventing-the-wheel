#pragma once
// Chapter 7: floating point. Building blocks (§ 7.2) and the units built
// from them (§ 7.3–7.8), all gates, generated over the format (exponent
// bits E, fraction bits F; FP16 = E5 F10, FP32 = E8 F23) or the width.
// Every unit follows the bit-exact reference of include/fp/FloatReference.hpp
// (RISC-V F rules: five rounding modes, the five flags, tininess after
// rounding, canonical NaNs, subnormals kept).
//
// Common pins of the units: operands A, B (C) of the format's width, RM[3]
// the rounding mode in RISC-V's encoding (0 to nearest even, 1 toward zero,
// 2 down, 3 up, 4 to nearest with ties away; the reserved codes 5–7 round
// toward zero), Y the result and FLAGS[5] in RISC-V's fflags order (bit 0
// inexact, 1 underflow, 2 overflow, 3 divide by zero, 4 invalid).
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include "fp/FloatReference.hpp"
#include <string>
#include <vector>

namespace circuit { class ComponentCatalog; }

namespace circuit::floating {

// Bits needed to hold the number n (at least 1).
size_t bitsFor(size_t n);
std::string formatName(fp::Format);   // "FP16", "FP32", "BF16" or "E<e>F<f>"

// Leading zeros of IN[W], counted from the top bit: COUNT[bitsFor(W)]
// (W when every bit is 0) and ALL_ZERO. A tree of two-input nodes.
class LeadingZeroCounter : public IOComponent {
public:
    LeadingZeroCounter(std::string name, size_t width);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t width_;
    std::string type_;
};

// Right shift for significand alignment: OUT = IN >> SHIFT (zeros enter at
// the top), STICKY = 1 when any 1 bit was shifted out. SHIFT[bitsFor(W)];
// a shift of W or more gives OUT = 0 and STICKY = any bit of IN.
class AlignShifter : public IOComponent {
public:
    AlignShifter(std::string name, size_t width);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t width_;
    std::string type_;
};

// Left shift for normalization: OUT = IN << SHIFT (zeros enter at the
// bottom), SHIFT[bitsFor(W)]; a shift of W or more gives 0.
class NormalizeShifter : public IOComponent {
public:
    NormalizeShifter(std::string name, size_t width);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t width_;
    std::string type_;
};

// Rounds a P-bit significand SIG with the first dropped bit GUARD and the
// OR of the rest STICKY, for the sign SIGN, by RM[3]: OUT = SIG + 1 when the
// mode rounds up, CARRY when that overflows P bits (OUT is then 0),
// INEXACT = GUARD or STICKY. Rounding up: to nearest even when GUARD and
// (STICKY or the last bit); ties away when GUARD; down when negative and
// inexact; up when positive and inexact; never toward zero.
class Rounder : public IOComponent {
public:
    Rounder(std::string name, size_t precision);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t precision_;
    std::string type_;
};

// Y = A + B (A − B when SUB = 1), rounded once by RM, with FLAGS (§ 7.3.1).
// Single path: larger magnitude first, alignment with two guard bits and a
// sticky bit, one adder, normalization (right by one or left by the leading
// zeros, not below the subnormal exponent), one rounding.
class FloatAdder : public IOComponent {
public:
    FloatAdder(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    fp::Format format() const { return format_; }
private:
    fp::Format format_;
    std::string type_;
};

// Y = A × B rounded once by RM, with FLAGS (§ 7.3.2). Significand product by
// the array multiplier's tree (§ 6.1.1), normalized left by its leading zeros
// or, below the smallest exponent, right with sticky; underflow detected
// after rounding.
class FloatMultiplier : public IOComponent {
public:
    FloatMultiplier(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    fp::Format format() const { return format_; }
private:
    fp::Format format_;
    std::string type_;
};

// Y = (±A × B) ± C with one rounding by RM, with FLAGS (§ 7.4.1):
// NEG_PRODUCT and NEG_ADDEND select RISC-V's FMADD, FMSUB, FNMSUB, FNMADD.
// The exact product meets the addend in a window 3P + 4 bits wide.
class FloatFma : public IOComponent {
public:
    FloatFma(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    fp::Format format() const { return format_; }
private:
    fp::Format format_;
    std::string type_;
};

// The FMA in pipeline stages (§ 7.4.2, stage 5d): the same pins plus CLK,
// RST, VALID_IN and VALID_OUT. Operands taken at a rising edge give Y and
// FLAGS `latency()` edges later, with VALID_OUT: 4 for FP32 (Volta's FFMA),
// 6 for FP16 (Volta's HFMA2), as measured by Jia et al. 2018. Registers cut
// the datapath after the product, after the sum and after normalization,
// and hold the output; reset clears them.
class FloatFmaPipelined : public IOComponent {
public:
    FloatFmaPipelined(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    size_t latency() const;
private:
    fp::Format format_;
    std::string type_;
};

// Divide and square root, one quotient or root bit per clock edge (§ 7.6):
// START with OP (0 divide A / B, 1 square root of A) and RM begins an
// operation (BUSY); DONE rises P + 3 edges after START with Y and FLAGS and
// holds until TAKE. Restoring recurrences on significands normalized at
// START; the remainder gives the sticky bit; the shared normalizer and
// rounder finish. RISC-V needs both (FDIV.S, FSQRT.S); the GPU computes
// them in software.
class FloatDivSqrt : public IOComponent {
public:
    FloatDivSqrt(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    size_t steps() const;   // edges from START to DONE
private:
    fp::Format format_;
    std::string type_;
};

// Comparisons of A and B (§ 7.5.1): EQ, LT, LE (0 when unordered), MIN and
// MAX (RISC-V FMIN/FMAX: a NaN operand gives the other operand, two NaNs the
// canonical NaN, −0 below +0), UNORDERED (either is a NaN) and SIGNALLING
// (either is a signalling NaN). RISC-V raises invalid on SIGNALLING for
// FEQ, FMIN and FMAX, and on UNORDERED for FLT and FLE.
class FloatCompare : public IOComponent {
public:
    FloatCompare(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    fp::Format format_;
    std::string type_;
};

// RISC-V FCLASS of A: CLASS[10], one bit set (−∞, −normal, −subnormal, −0,
// +0, +subnormal, +normal, +∞, signalling NaN, quiet NaN).
class FloatClassify : public IOComponent {
public:
    FloatClassify(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    fp::Format format_;
    std::string type_;
};

// Float to 32-bit integer (§ 7.5.3), RISC-V FCVT.W.S / FCVT.WU.S: A, RM,
// SIGNED → Y[32], FLAGS. Rounded by RM; NaN and values too large give the
// largest integer (too negative: the smallest), with invalid only.
class FloatToInt : public IOComponent {
public:
    FloatToInt(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    fp::Format format_;
    std::string type_;
};

// 32-bit integer to float, FCVT.S.W / FCVT.S.WU: A[32], RM, SIGNED → Y, FLAGS.
class IntToFloat : public IOComponent {
public:
    IntToFloat(std::string name, fp::Format format);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    fp::Format format_;
    std::string type_;
};

// Between formats (FP16 → FP32 exact, FP32 → FP16 rounded by RM): A, RM →
// Y, FLAGS.
class FloatConvert : public IOComponent {
public:
    FloatConvert(std::string name, fp::Format from, fp::Format to);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    fp::Format from_, to_;
    std::string type_;
};

// One row of a Volta tensor core (§ 7.8.1, stage 6a): D = Σ A_i × B_i + C for
// i < K, FP16 A_i, B_i and FP32 C, D, with the V100's measured numerics
// (fp::voltaDotProduct): exact products, every summand cut toward zero at
// binary32 precision relative to the largest, an exact sum, one rounding
// toward zero. Pins A_0..A_{K-1}, B_0..B_{K-1} (16), C (32) → D (32). No
// flags.
class DotProductUnit : public IOComponent {
public:
    DotProductUnit(std::string name, size_t length);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t length_;
    std::string type_;
};

// The same dot product in two pipeline stages (§ 7.8.2): one register cut
// inside, so D appears one rising edge of CLK after its operands, and a new
// dot product may start at every edge. Pins as DotProductUnit plus CLK, RST.
// The tensor core is built from these, so that each stage fits the CPU's
// clock.
class DotProductUnitPipelined : public IOComponent {
public:
    DotProductUnitPipelined(std::string name, size_t length);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t length_;
    std::string type_;
};

// An M × N × K tensor core (§ 7.8.2, stage 6b): one D = A × B + C per rising
// edge (one HMMA step). A arrives as M rows (A_ROW_i: K FP16 values), B as N
// columns (B_COL_j), C and D per element (C_i_j, D_i_j, FP32), with VALID_IN
// / VALID_OUT. The operands are registered at an edge, the M × N two-stage
// dot-product units compute over the next two edges, and D is registered at
// the third: D appears three edges after its operands, and a new step can
// start at every edge. Volta's is 4 × 4 × 4; HMMA.884 (PTX mma.m8n8k4) runs
// four such steps on the quadrants of an 8 × 8 tile.
class TensorCore : public IOComponent {
public:
    TensorCore(std::string name, size_t m, size_t n, size_t k);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t m_, n_, k_;
    std::string type_;
};

// RV32F's arithmetic for the core (§ 7.7.1, stage 5e): one F instruction at
// a time with MulDivUnit's handshake. START takes INSTRUCTION (an OP-FP or
// fused multiply-add word), FRM (the dynamic rounding mode), the float
// operands FA, FB, FC and the integer operand XA, and holds them; DONE rises
// when RESULT and FLAGS are ready and stays until TAKE (or CANCEL). FADD and
// FSUB run as FMA(a, 1, ±b), FMUL as FMA(a, b, ±0) with the zero carrying
// the product's sign, on FloatFmaPipelined<FP32> (DONE four edges after
// START); FDIV and FSQRT on FloatDivSqrt<FP32>; sign injection, min/max,
// comparisons, classify, moves and conversions one edge after START.
// A reserved rounding mode (5, 6, or 7 in frm) rounds toward zero here; the
// core's decoder rejects 5 and 6 in the instruction.
class FloatExecuteUnit : public IOComponent {
public:
    explicit FloatExecuteUnit(std::string name);
    static constexpr const char* TypeName = "FloatExecuteUnit";
    const char* getTypeName() const override { return TypeName; }
    void buildInternals(ComponentBuilder&) override;
};

// The block widths the FP16 and FP32 units use (registered in the catalog).
std::vector<size_t> leadingZeroWidths();
std::vector<size_t> alignShiftWidths();
std::vector<size_t> normalizeShiftWidths();
std::vector<size_t> rounderPrecisions();
void registerFloatParts(ComponentCatalog&);

} // namespace circuit::floating

namespace circuit::families {
const ComponentFamily& leadingZeroCounter(size_t width);    // float.leading-zeros.W
const ComponentFamily& alignShifter(size_t width);          // float.align-shift.W
const ComponentFamily& normalizeShifter(size_t width);      // float.normalize-shift.W
const ComponentFamily& rounder(size_t precision);           // float.round.P
const ComponentFamily& floatAdder(fp::Format);              // float.add.fp16 / .fp32
const ComponentFamily& floatMultiplier(fp::Format);         // float.multiply.fp16 / .fp32
const ComponentFamily& floatFma(fp::Format);                // float.fma.fp16 / .fp32
const ComponentFamily& floatFmaPipelined(fp::Format);       // float.fma-pipelined.fp16 / .fp32
const ComponentFamily& floatDivSqrt(fp::Format);            // float.div-sqrt.fp16 / .fp32
const ComponentFamily& floatCompare(fp::Format);            // float.compare.fp16 / .fp32
const ComponentFamily& floatClassify(fp::Format);           // float.classify.fp16 / .fp32
const ComponentFamily& floatToInt(fp::Format);              // float.to-int.fp16 / .fp32
const ComponentFamily& intToFloat(fp::Format);              // float.from-int.fp16 / .fp32
const ComponentFamily& floatConvert(fp::Format from, fp::Format to);   // float.convert.fp16-to-fp32 / .fp32-to-fp16
const ComponentFamily& dotProductUnit(size_t length);       // tensor.dot-product.K, K = 2, 4
const ComponentFamily& dotProductUnitPipelined(size_t length);   // tensor.dot-product-pipelined.K, K = 2, 4
extern const ComponentFamily FloatExecuteUnit;               // float.execute-unit.fp32
const ComponentFamily& tensorCore(size_t size);             // tensor.core.N (N × N × N), N = 2, 4
}
