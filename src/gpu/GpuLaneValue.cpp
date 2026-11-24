#include "gpu/GpuLaneValue.hpp"
#include "gpu/GpuSpecialFunction.hpp"

#include "fp/FloatReference.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace circuit::gpu {
namespace {
namespace fp = circuit::fp;

fp::Rounding rounding(uint32_t code) {
    switch (code & 3) {
    case 0: return fp::Rounding::NearestEven;
    case 1: return fp::Rounding::Down;
    case 2: return fp::Rounding::Up;
    default: return fp::Rounding::TowardZero;
    }
}
uint32_t flushSubnormal(uint32_t bits) { return fp::isSubnormal(fp::FP32, bits) ? (bits & 0x80000000u) : bits; }
uint32_t canonical(uint32_t bits) { return fp::isNaN(fp::FP32, bits) ? CANONICAL_LANE_NAN : bits; }
float asFloat(uint32_t b) { return std::bit_cast<float>(b); }
uint32_t asBits(float f) { return std::bit_cast<uint32_t>(f); }
uint32_t roundDouble(double d) { return canonical(asBits(float(d))); }
} // namespace

bool laneValueHandles(Op op) {
    switch (op) {
    case Op::FADD: case Op::FMUL: case Op::FFMA: case Op::FDIV: case Op::FSQRT: case Op::FMNMX: case Op::FSETP:
    case Op::FSEL: case Op::SEL: case Op::MUFU: case Op::IADD3: case Op::IMAD: case Op::LEA: case Op::LOP3:
    case Op::SHF: case Op::ISETP: case Op::IMNMX: case Op::POPC: case Op::FLO: case Op::I2F: case Op::F2I:
    case Op::MOV: case Op::PLOP3:
        return true;
    default:
        return false;
    }
}

LaneResult laneValue(const Instruction &in, uint32_t A, uint32_t B, uint32_t C, bool ps, bool pq, bool pr) {
    const OpInfo &info = *findOp(in.op);
    const uint32_t m = in.modifiers;
    LaneResult out;
    auto bit = [&](int8_t b) { return b >= 0 && (m >> b & 1); };
    auto fpIn = [&](uint32_t v, int k) {
        if (k <= 1 && bit(info.absBits[k])) v &= 0x7fffffffu;
        if (bit(info.negBits[k])) v ^= 0x80000000u;
        return v;
    };
    const bool ftz = [&] {
        for (const auto &g : info.groups)
            if (g.width == 1 && g.names.size() == 2 && g.names[1] == "FTZ") return bool(modifierBits(m, g.offset, 1));
        return false;
    }();
    auto flushIn = [&](uint32_t v) { return ftz ? flushSubnormal(v) : v; };
    auto fpOut = [&](uint32_t v) {
        if (ftz) v = flushSubnormal(v);
        v = canonical(v);
        if (info.groups.size() > 2 && info.groups[2].names[1] == "SAT" && modifierBits(m, 3, 1)) {
            if (fp::isNaN(fp::FP32, v) || (v & 0x80000000u)) v = 0;
            else if (asFloat(v) > 1.0f) v = asBits(1.0f);
        }
        return v;
    };
    auto combine = [&](bool r, bool p) {
        switch (modifierBits(m, 4, 2)) {
        case 0: return r && p;
        case 1: return r || p;
        default: return r != p;
        }
    };
    switch (in.op) {
        // ---- FP32 ----
        case Op::FADD:
        case Op::FMUL:
        case Op::FFMA:
        case Op::FDIV:
            {
                const uint32_t a = flushIn(fpIn(A, 0));
                const uint32_t b = flushIn(fpIn(B, 1));
                const auto rm = rounding(modifierBits(m, 0, 2));
                uint64_t r = 0;
                if (in.op == Op::FADD) r = fp::add(fp::FP32, a, b, rm).bits;
                else if (in.op == Op::FMUL) r = fp::multiply(fp::FP32, a, b, rm).bits;
                else if (in.op == Op::FDIV) r = fp::divide(fp::FP32, a, b, rm).bits;
                else r = fp::fusedMultiplyAdd(fp::FP32, a, b, flushIn(fpIn(C, 2)), rm).bits;
                out.value = fpOut(uint32_t(r));
            }
            return out;
        case Op::FSQRT:
            {
                out.value = fpOut(uint32_t(fp::squareRoot(fp::FP32, B, rounding(modifierBits(m, 0, 2))).bits));
            }
            return out;
        case Op::FMNMX:
            {
                const uint32_t a = flushIn(fpIn(A, 0)), b = flushIn(fpIn(B, 1));
                const bool min = ps;
                const auto r = min ? fp::minimum(fp::FP32, a, b) : fp::maximum(fp::FP32, a, b);
                out.value = fpOut(uint32_t(r.bits));
            }
            return out;
        case Op::FSETP:
            {
                const float a = asFloat(flushIn(fpIn(A, 0))), b = asFloat(flushIn(fpIn(B, 1)));
                const bool un = std::isnan(a) || std::isnan(b);
                bool r = false;
                switch (modifierBits(m, 0, 4)) {
                case 0: r = false; break;
                case 1: r = !un && a < b; break;
                case 2: r = !un && a == b; break;
                case 3: r = !un && a <= b; break;
                case 4: r = !un && a > b; break;
                case 5: r = !un && a != b; break;
                case 6: r = !un && a >= b; break;
                case 7: r = !un; break;
                case 8: r = un; break;
                case 9: r = un || a < b; break;
                case 10: r = un || a == b; break;
                case 11: r = un || a <= b; break;
                case 12: r = un || a > b; break;
                case 13: r = un || a != b; break;
                case 14: r = un || a >= b; break;
                default: r = true; break;
                }
                const bool p = ps;
                out.pd = combine(r, p);
                out.pd2 = combine(!r, p);
            }
            return out;
        case Op::FSEL:
        case Op::SEL:
            { out.value = ps ? A : B; }
            return out;
        case Op::MUFU:
            // RCP and SQRT are correctly rounded (the slow unit's divider);
            // EX2, LG2 and RSQ are the special-function unit's rule
            // (GpuSpecialFunction.hpp); SIN and COS the host's double result
            // rounded to FP32 (no hardware).
            {
                const uint32_t x = fpIn(B, 1);
                const double d = asFloat(x);
                uint32_t r = 0;
                switch (modifierBits(m, 0, 4)) {
                case 0: r = roundDouble(std::cos(d)); break;
                case 1: r = roundDouble(std::sin(d)); break;
                case 2: r = sfuEx2(x); break;
                case 3: r = sfuLg2(x); break;
                case 4: r = canonical(uint32_t(fp::divide(fp::FP32, asBits(1.0f), x).bits)); break;
                case 5: r = sfuRsq(x); break;
                case 8: r = canonical(uint32_t(fp::squareRoot(fp::FP32, x).bits)); break;
                }
                out.value = r;
            }
            return out;

        // ---- integer ----
        case Op::IADD3:
            {
                uint32_t a = A, b = B, c = C;
                if (m & 1) a = 0u - a;
                if (m & 2) b = 0u - b;
                if (m & 4) c = 0u - c;
                out.value = a + b + c;
            }
            return out;
        case Op::IMAD:
            {
                const uint32_t a = A, b = B, c = C;
                uint32_t r;
                if (!(m & 1)) r = a * b + c;
                else if (m & 2) r = uint32_t((uint64_t(a) * b) >> 32) + c;
                else r = uint32_t(uint64_t(int64_t(int32_t(a)) * int32_t(b)) >> 32) + c;
                out.value = r;
            }
            return out;
        case Op::LEA:
            { out.value = (A << modifierBits(m, 0, 5)) + B; }
            return out;
        case Op::LOP3:
            {
                const uint32_t a = A, b = B, c = C, lut = modifierBits(m, 0, 8);
                uint32_t r = 0;
                for (unsigned i = 0; i < 32; ++i) {
                    const unsigned idx = (a >> i & 1) << 2 | (b >> i & 1) << 1 | (c >> i & 1);
                    r |= (lut >> idx & 1) << i;
                }
                out.value = r;
            }
            return out;
        case Op::SHF:
            {
                const bool right = m & 1, hi = m >> 3 & 1;
                const unsigned type = modifierBits(m, 1, 2); // U32, S32, U64, S64
                const unsigned limit = type >= 2 ? 64 : 32;
                const unsigned s = std::min<uint32_t>(B, limit);
                const uint64_t v = uint64_t(C) << 32 | A;
                uint64_t r;
                if (!right) r = s >= 64 ? 0 : v << s;
                else if (type == 1 || type == 3) r = uint64_t(int64_t(v) >> std::min(s, 63u));
                else r = s >= 64 ? 0 : v >> s;
                out.value = uint32_t(hi ? r >> 32 : r);
            }
            return out;
        case Op::ISETP:
            {
                const uint32_t ua = A, ub = B;
                const bool u = m >> 3 & 1;
                const int64_t a = u ? int64_t(ua) : int64_t(int32_t(ua)), b = u ? int64_t(ub) : int64_t(int32_t(ub));
                bool r = false;
                switch (modifierBits(m, 0, 3)) {
                case 0: r = false; break;
                case 1: r = a < b; break;
                case 2: r = a == b; break;
                case 3: r = a <= b; break;
                case 4: r = a > b; break;
                case 5: r = a != b; break;
                case 6: r = a >= b; break;
                default: r = true; break;
                }
                const bool p = ps;
                out.pd = combine(r, p);
                out.pd2 = combine(!r, p);
            }
            return out;
        case Op::IMNMX:
            {
                const uint32_t a = A, b = B;
                const bool min = ps, u = m & 1;
                const bool aLess = u ? a < b : int32_t(a) < int32_t(b);
                out.value = (aLess == min) ? a : b;
            }
            return out;
        case Op::POPC:
            { out.value = uint32_t(std::popcount(B)); }
            return out;
        case Op::FLO:
            {
                uint32_t x = B;
                if ((m & 1) && int32_t(x) < 0) x = ~x; // S32: the highest bit unlike the sign
                uint32_t r = x ? uint32_t(31 - std::countl_zero(x)) : 0xffffffffu;
                if ((m >> 1 & 1) && x) r = 31 - r; // SH: as a shift amount
                out.value = r;
            }
            return out;

        // ---- conversion ----
        case Op::I2F:
            {
                const uint32_t x = B;
                const auto rm = rounding(modifierBits(m, 3, 2));
                uint64_t r;
                switch (modifierBits(m, 0, 3)) {
                case 0: r = fp::fromInt32(fp::FP32, int8_t(x), rm).bits; break;
                case 1: r = fp::fromUint32(fp::FP32, uint8_t(x), rm).bits; break;
                case 2: r = fp::fromInt32(fp::FP32, int16_t(x), rm).bits; break;
                case 3: r = fp::fromUint32(fp::FP32, uint16_t(x), rm).bits; break;
                case 4: r = fp::fromInt32(fp::FP32, int32_t(x), rm).bits; break;
                default: r = fp::fromUint32(fp::FP32, x, rm).bits; break;
                }
                out.value = uint32_t(r);
            }
            return out;
        case Op::F2I:
            // PTX's cvt rules: NaN gives 0, out-of-range values saturate.
            {
                uint32_t x = B;
                if (modifierBits(m, 5, 1)) x = flushSubnormal(x);
                const auto rm = rounding(modifierBits(m, 3, 2));
                const unsigned type = modifierBits(m, 0, 3);
                const bool isSigned = type % 2 == 0;
                uint32_t r = 0;
                if (!fp::isNaN(fp::FP32, x)) {
                    if (isSigned) {
                        int64_t v = int32_t(fp::toInt32(fp::FP32, x, rm).bits);
                        const int64_t lo = type == 0 ? -128 : type == 2 ? -32768 : INT32_MIN;
                        const int64_t hi = type == 0 ? 127 : type == 2 ? 32767 : INT32_MAX;
                        r = uint32_t(int32_t(std::clamp(v, lo, hi)));
                    } else {
                        uint64_t v = uint32_t(fp::toUint32(fp::FP32, x, rm).bits);
                        const uint64_t hi = type == 1 ? 255 : type == 3 ? 65535 : UINT32_MAX;
                        r = uint32_t(std::min(v, hi));
                    }
                }
                out.value = r;
            }
            return out;

        // ---- movement ----
        case Op::MOV:
            { out.value = B; }
            return out;
        // ---- predicate ----
        case Op::PLOP3:
            {
                const uint32_t q = modifierBits(m, 0, 4), r4 = modifierBits(m, 4, 4), lut = modifierBits(m, 8, 8);
                const bool a = ps, b = pq, c = pr;
                (void)q;
                (void)r4;
                const bool v = lut >> (a << 2 | b << 1 | c) & 1;
                out.pd = v;
                out.pd2 = !v;
            }
            return out;

    default:
        break;
    }
    throw std::logic_error(std::string("laneValue: no meaning for ") + info.name);
}

} // namespace circuit::gpu
