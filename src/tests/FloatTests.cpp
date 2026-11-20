// Chapter 7 checks: each float block and unit on its gates and on its
// compact form (the same gates as a list) against the bit-exact reference
// (include/fp/FloatReference.hpp), which is itself checked against the host
// processor by FloatReferenceTest. The recorded scenarios are the pages'
// example rows.
#include "tests/FloatTests.hpp"
#include "tests/ComponentTestModel.hpp"
#include "tests/SettledSweep.hpp"
#include "tests/TestHelpers.hpp"
#include "tests/AcceleratorTests.hpp"
#include "modules/float/FloatUnits.hpp"
#include "components/BasicComponent.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "fp/FloatReference.hpp"
#include "rv32f/RV32FInstruction.hpp"
#include "rv32i/RV32IFunctionalMemory.hpp"
#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <random>
#include <sstream>

namespace circuit::floating::test {
using circuit::test::FidelitySweep;
using circuit::test::NamedValues;
using circuit::test::logicBits;

namespace {
void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }

class CheckCase : public StandaloneVerificationTest {
    std::string name_;
    std::function<void()> check_;
public:
    CheckCase(std::string n, std::function<void()> f) : name_(std::move(n)), check_(std::move(f)) {}
    std::string getTestName() const override { return name_; }
    void verifyResults() override {
        BasicComponent::resetSetupViolations();
        check_();
        require(BasicComponent::setupViolations() == 0, "Float check observed setup violations");
    }
};

// Values of a format worth testing: zeros, subnormals, the normal
// boundaries, infinities, NaNs (quiet and signalling), values near 1.
std::vector<uint64_t> specials(fp::Format f) {
    std::vector<uint64_t> v{0, 1, 2, f.fractionMask(), uint64_t{1} << f.fraction_bits, f.largest(false), f.infinity(false),
                            f.canonicalNaN(), f.exponentMask() | 1, uint64_t(f.bias()) << f.fraction_bits,
                            (uint64_t(f.bias()) << f.fraction_bits) | 1, (uint64_t(f.bias() - 1) << f.fraction_bits) | f.fractionMask(),
                            uint64_t(f.bias() + 1) << f.fraction_bits};
    const auto n = v.size();
    for (size_t i = 0; i < n; ++i) v.push_back(v[i] | f.signBit());
    return v;
}
uint64_t randomValue(fp::Format f, std::mt19937_64& rng) {
    if (rng() & 1) return rng() & f.mask();
    const int top = (1 << f.exponent_bits) - 1;
    const int kind = int(rng() % 3);
    int exponent = kind == 0 ? f.bias() + int(rng() % 9) - 4 : kind == 1 ? int(rng() % 4) : top - 1 - int(rng() % 4);
    exponent = std::max(0, std::min(exponent, top));
    return ((rng() & 1) ? f.signBit() : 0) | (uint64_t(exponent) << f.fraction_bits) | (rng() & f.fractionMask());
}
fp::Rounding mode(unsigned rm) { return rm <= 4 ? fp::Rounding(rm) : fp::Rounding::TowardZero; }   // 5–7 round toward zero

// --- Blocks ---------------------------------------------------------------

// Block words up to 128 bits; above 64 bits a word is two pins, NAME (low
// 64 bits) and NAME_HIGH.
using Wide = unsigned __int128;
Wide wideMask(size_t w) { return w == 128 ? ~Wide{0} : (Wide{1} << w) - 1; }
Wide wideRandom(std::mt19937_64& rng, size_t w) { return ((Wide(rng()) << 64) | rng()) & wideMask(w); }
void putWord(std::map<std::string, uint64_t>& in, const std::string& name, Wide v, size_t w) {
    in[name] = uint64_t(v);
    if (w > 64) in[name + "_HIGH"] = uint64_t(v >> 64);
}
void expectWord(NamedValues& out, const std::string& name, Wide v, size_t w) {
    out[name] = logicBits(std::min<size_t>(w, 64), uint64_t(v));
    if (w > 64) out[name + "_HIGH"] = logicBits(w - 64, uint64_t(v >> 64));
}

void leadingZeros() {
    for (size_t w : leadingZeroWidths()) {
        FidelitySweep sweep(families::leadingZeroCounter(w));
        const Wide mask = wideMask(w);
        std::mt19937_64 rng(0x1200 + w);
        std::vector<Wide> values{0, mask};
        for (size_t i = 0; i < w; ++i) { values.push_back(Wide{1} << i); values.push_back((Wide{1} << i) | (wideRandom(rng, w) & ((Wide{1} << i) - 1))); }
        for (int i = 0; i < 64; ++i) values.push_back(wideRandom(rng, w));
        for (Wide v : values) {
            size_t count = 0;
            while (count < w && !((v >> (w - 1 - count)) & 1)) ++count;
            NamedValues expected{{"COUNT", logicBits(bitsFor(w), count)}, {"ALL_ZERO", logicBits(1, v == 0)}};
            std::map<std::string, uint64_t> in;
            putWord(in, "IN", v, w);
            sweep.evaluate(sweep.gates().binary(in), &expected);
        }
        std::cout << "LeadingZeroCounter<" << w << ">: " << sweep.vectors() << " vectors, gates and compact\n";
    }
}

void shifters() {
    for (size_t w : alignShiftWidths()) {
        FidelitySweep sweep(families::alignShifter(w));
        const Wide mask = wideMask(w);
        std::mt19937_64 rng(0x5100 + w);
        const uint64_t limit = (uint64_t{1} << bitsFor(w)) - 1;
        for (uint64_t shift = 0; shift <= limit; ++shift)
            for (int k = 0; k < 4; ++k) {
                const Wide v = k == 0 ? mask : k == 1 ? Wide{1} : wideRandom(rng, w);
                const Wide out = shift >= w ? 0 : v >> shift;
                const bool sticky = shift >= w ? v != 0 : (v & ((Wide{1} << shift) - 1)) != 0;
                NamedValues expected{{"STICKY", logicBits(1, sticky)}};
                expectWord(expected, "OUT", out, w);
                std::map<std::string, uint64_t> in{{"SHIFT", shift}};
                putWord(in, "IN", v, w);
                sweep.evaluate(sweep.gates().binary(in), &expected);
            }
        std::cout << "AlignShifter<" << w << ">: " << sweep.vectors() << " vectors\n";
    }
}

void normalizers() {
    for (size_t w : normalizeShiftWidths()) {
        FidelitySweep sweep(families::normalizeShifter(w));
        const Wide mask = wideMask(w);
        std::mt19937_64 rng(0x4E00 + w);
        const uint64_t limit = (uint64_t{1} << bitsFor(w)) - 1;
        for (uint64_t shift = 0; shift <= limit; ++shift)
            for (int k = 0; k < 3; ++k) {
                const Wide v = k == 0 ? mask : wideRandom(rng, w);
                const Wide out = shift >= w ? 0 : (v << shift) & mask;
                NamedValues expected;
                expectWord(expected, "OUT", out, w);
                std::map<std::string, uint64_t> in{{"SHIFT", shift}};
                putWord(in, "IN", v, w);
                sweep.evaluate(sweep.gates().binary(in), &expected);
            }
        std::cout << "NormalizeShifter<" << w << ">: " << sweep.vectors() << " vectors\n";
    }
}

void rounders() {
    for (size_t p : rounderPrecisions()) {
        FidelitySweep sweep(families::rounder(p));
        const uint64_t mask = (uint64_t{1} << p) - 1;
        std::mt19937_64 rng(0x7200 + p);
        for (int i = 0; i < 48; ++i) {
            const uint64_t sig = i == 0 ? mask : i == 1 ? 0 : i == 2 ? mask - 1 : rng() & mask;
            for (unsigned rm = 0; rm < 8; ++rm)
                for (unsigned gs = 0; gs < 4; ++gs)
                    for (unsigned sign = 0; sign < 2; ++sign) {
                        const bool guard = gs & 2, sticky = gs & 1, inexact = guard || sticky;
                        bool up = false;
                        switch (rm) {
                        case 0: up = guard && (sticky || (sig & 1)); break;
                        case 4: up = guard; break;
                        case 2: up = sign && inexact; break;
                        case 3: up = !sign && inexact; break;
                        default: break;
                        }
                        const uint64_t sum = sig + (up ? 1 : 0);
                        const NamedValues expected{{"OUT", logicBits(p, sum & mask)}, {"CARRY", logicBits(1, sum >> p)},
                                                   {"INEXACT", logicBits(1, inexact)}};
                        sweep.evaluate(sweep.gates().binary({{"SIG", sig}, {"GUARD", guard}, {"STICKY", sticky}, {"SIGN", sign}, {"RM", rm}}),
                                       &expected);
                    }
        }
        std::cout << "Rounder<" << p << ">: " << sweep.vectors() << " vectors\n";
    }
}

// --- Units ----------------------------------------------------------------

NamedValues result(fp::Format f, const fp::Result& r) { return {{"Y", logicBits(f.width(), r.bits)}, {"FLAGS", logicBits(5, r.flags)}}; }

void adders(size_t randoms_fp16, size_t randoms_fp32) {
    for (const auto f : {fp::FP16, fp::FP32}) {
        FidelitySweep sweep(families::floatAdder(f));
        std::mt19937_64 rng(f == fp::FP16 ? 0xADD16 : 0xADD32);
        const auto check = [&](uint64_t a, uint64_t b, unsigned rm, bool sub) {
            const auto r = sub ? fp::subtract(f, a, b, mode(rm)) : fp::add(f, a, b, mode(rm));
            const auto expected = result(f, r);
            sweep.evaluate(sweep.gates().binary({{"A", a}, {"B", b}, {"RM", rm}, {"SUB", sub}}), &expected);
        };
        const auto sp = specials(f);
        for (auto a : sp) for (auto b : sp) check(a, b, unsigned(rng() % 5), (rng() & 1) != 0);
        const size_t randoms = f == fp::FP16 ? randoms_fp16 : randoms_fp32;
        for (size_t i = 0; i < randoms; ++i) {
            const uint64_t a = randomValue(f, rng);
            uint64_t b = randomValue(f, rng);
            if (i % 4 == 0) b = (a ^ (rng() & 0x7)) ^ f.signBit();   // near cancellation
            check(a, b, unsigned(i % 8), (rng() & 1) != 0);
        }
        std::cout << "FloatAdder<" << formatName(f) << ">: " << sweep.vectors() << " vectors, gates and compact\n";
    }
}

void multipliers(size_t randoms_fp16, size_t randoms_fp32) {
    for (const auto f : {fp::FP16, fp::FP32}) {
        FidelitySweep sweep(families::floatMultiplier(f));
        std::mt19937_64 rng(f == fp::FP16 ? 0x3016 : 0x3032);
        const auto check = [&](uint64_t a, uint64_t b, unsigned rm) {
            const auto expected = result(f, fp::multiply(f, a, b, mode(rm)));
            sweep.evaluate(sweep.gates().binary({{"A", a}, {"B", b}, {"RM", rm}}), &expected);
        };
        const auto sp = specials(f);
        for (auto a : sp) for (auto b : sp) check(a, b, unsigned(rng() % 5));
        const size_t randoms = f == fp::FP16 ? randoms_fp16 : randoms_fp32;
        for (size_t i = 0; i < randoms; ++i) {
            uint64_t a = randomValue(f, rng), b = randomValue(f, rng);
            if (i % 5 == 0) {   // products near the smallest normal (tininess)
                a = (a & ~f.exponentMask()) | (uint64_t(f.bias() / 2 + int(rng() % 4)) << f.fraction_bits);
                b = (b & ~f.exponentMask()) | (uint64_t(f.bias() / 2 - int(rng() % 4)) << f.fraction_bits);
            }
            check(a, b, unsigned(i % 8));
        }
        std::cout << "FloatMultiplier<" << formatName(f) << ">: " << sweep.vectors() << " vectors, gates and compact\n";
    }
}

void fmas(size_t randoms_fp16, size_t randoms_fp32) {
    for (const auto f : {fp::FP16, fp::FP32}) {
        FidelitySweep sweep(families::floatFma(f));
        std::mt19937_64 rng(f == fp::FP16 ? 0xF4A16 : 0xF4A32);
        const auto check = [&](uint64_t a, uint64_t b, uint64_t c, unsigned rm, bool np, bool na) {
            const auto expected = result(f, fp::fusedMultiplyAdd(f, a, b, c, mode(rm), np, na));
            sweep.evaluate(sweep.gates().binary({{"A", a}, {"B", b}, {"C", c}, {"RM", rm}, {"NEG_PRODUCT", np}, {"NEG_ADDEND", na}}),
                           &expected);
        };
        const auto sp = specials(f);
        for (size_t i = 0; i < sp.size(); ++i)
            for (size_t j = 0; j < sp.size(); j += 2)
                for (size_t k = i % 3; k < sp.size(); k += 3) check(sp[i], sp[j], sp[k], unsigned(rng() % 5), rng() & 1, rng() & 1);
        const size_t randoms = f == fp::FP16 ? randoms_fp16 : randoms_fp32;
        for (size_t i = 0; i < randoms; ++i) {
            const uint64_t a = randomValue(f, rng), b = randomValue(f, rng);
            uint64_t c = randomValue(f, rng);
            if (i % 3 == 0) c = fp::multiply(f, a, b).bits ^ (rng() & 0xf) ^ f.signBit();   // cancellation
            check(a, b, c, unsigned(i % 8), rng() & 1, rng() & 1);
        }
        std::cout << "FloatFma<" << formatName(f) << ">: " << sweep.vectors() << " vectors, gates and compact\n";
    }
}

void compares(size_t randoms) {
    for (const auto f : {fp::FP16, fp::FP32}) {
        FidelitySweep sweep(families::floatCompare(f));
        std::mt19937_64 rng(f == fp::FP16 ? 0xC016 : 0xC032);
        const auto check = [&](uint64_t a, uint64_t b) {
            const NamedValues expected{{"EQ", logicBits(1, fp::equal(f, a, b).bits)}, {"LT", logicBits(1, fp::less(f, a, b).bits)},
                                       {"LE", logicBits(1, fp::lessOrEqual(f, a, b).bits)}, {"MIN", logicBits(f.width(), fp::minimum(f, a, b).bits)},
                                       {"MAX", logicBits(f.width(), fp::maximum(f, a, b).bits)},
                                       {"UNORDERED", logicBits(1, fp::isNaN(f, a) || fp::isNaN(f, b))},
                                       {"SIGNALLING", logicBits(1, fp::isSignalingNaN(f, a) || fp::isSignalingNaN(f, b))}};
            sweep.evaluate(sweep.gates().binary({{"A", a}, {"B", b}}), &expected);
        };
        const auto sp = specials(f);
        for (auto a : sp) for (auto b : sp) check(a, b);
        for (size_t i = 0; i < randoms; ++i) {
            const uint64_t a = randomValue(f, rng);
            check(a, i % 3 == 0 ? a ^ (rng() & 3) : randomValue(f, rng));
        }
        std::cout << "FloatCompare<" << formatName(f) << ">: " << sweep.vectors() << " vectors\n";
    }
}

void toInts(size_t randoms) {
    for (const auto f : {fp::FP16, fp::FP32}) {
        FidelitySweep sweep(families::floatToInt(f));
        std::mt19937_64 rng(f == fp::FP16 ? 0x7116 : 0x7132);
        const auto check = [&](uint64_t a, unsigned rm, bool is_signed) {
            const auto r = is_signed ? fp::toInt32(f, a, mode(rm)) : fp::toUint32(f, a, mode(rm));
            const NamedValues expected{{"Y", logicBits(32, r.bits)}, {"FLAGS", logicBits(5, r.flags)}};
            sweep.evaluate(sweep.gates().binary({{"A", a}, {"RM", rm}, {"SIGNED", is_signed}}), &expected);
        };
        for (auto a : specials(f)) for (unsigned rm = 0; rm < 5; ++rm) { check(a, rm, true); check(a, rm, false); }
        for (size_t i = 0; i < randoms; ++i) {
            uint64_t a = randomValue(f, rng);
            if (f == fp::FP32 && i % 2) a = (a & 0x807fffffu) | (uint64_t(120 + rng() % 40) << 23);   // around 2^-7 .. 2^32
            check(a, unsigned(i % 8), (rng() & 1) != 0);
        }
        // The limits: ±2^31, 2^32 and their neighbours.
        if (f == fp::FP32)
            for (uint64_t a : {0x4f000000ull, 0x4effffffull, 0xcf000000ull, 0xcf000001ull, 0x4f800000ull, 0x4f7fffffull, 0xbf800000ull, 0xbe800000ull})
                for (unsigned rm = 0; rm < 5; ++rm) { check(a, rm, true); check(a, rm, false); }
        std::cout << "FloatToInt<" << formatName(f) << ">: " << sweep.vectors() << " vectors\n";
    }
}

void fromInts(size_t randoms) {
    for (const auto f : {fp::FP16, fp::FP32}) {
        FidelitySweep sweep(families::intToFloat(f));
        std::mt19937_64 rng(f == fp::FP16 ? 0x1716 : 0x1732);
        const auto check = [&](uint32_t v, unsigned rm, bool is_signed) {
            const auto r = is_signed ? fp::fromInt32(f, int32_t(v), mode(rm)) : fp::fromUint32(f, v, mode(rm));
            const NamedValues expected{{"Y", logicBits(f.width(), r.bits)}, {"FLAGS", logicBits(5, r.flags)}};
            sweep.evaluate(sweep.gates().binary({{"A", v}, {"RM", rm}, {"SIGNED", is_signed}}), &expected);
        };
        for (uint32_t v : {0u, 1u, 2u, 3u, 0x7fffffffu, 0x80000000u, 0xffffffffu, 65504u, 65519u, 65520u, 0x01000001u, 0x00ffffffu})
            for (unsigned rm = 0; rm < 5; ++rm) { check(v, rm, true); check(v, rm, false); }
        for (size_t i = 0; i < randoms; ++i) check(uint32_t(rng() >> (rng() % 40)), unsigned(i % 8), (rng() & 1) != 0);
        std::cout << "IntToFloat<" << formatName(f) << ">: " << sweep.vectors() << " vectors\n";
    }
}

void conversions(size_t randoms) {
    {   // FP16 → FP32: every value.
        FidelitySweep sweep(families::floatConvert(fp::FP16, fp::FP32));
        for (uint64_t a = 0; a < 65536; a += (a < 0x400 || (a & 0x7c00) == 0x7c00 || (a & 0x7fff) < 0x400) ? 1 : 7) {
            const auto r = fp::convert(fp::FP16, fp::FP32, a);
            const NamedValues expected{{"Y", logicBits(32, r.bits)}, {"FLAGS", logicBits(5, r.flags)}};
            sweep.evaluate(sweep.gates().binary({{"A", a}, {"RM", a % 5}}), &expected);
        }
        std::cout << "FloatConvert<FP16,FP32>: " << sweep.vectors() << " vectors\n";
    }
    FidelitySweep sweep(families::floatConvert(fp::FP32, fp::FP16));
    std::mt19937_64 rng(0xC3216);
    const auto check = [&](uint64_t a, unsigned rm) {
        const auto r = fp::convert(fp::FP32, fp::FP16, a, mode(rm));
        const NamedValues expected{{"Y", logicBits(16, r.bits)}, {"FLAGS", logicBits(5, r.flags)}};
        sweep.evaluate(sweep.gates().binary({{"A", a}, {"RM", rm}}), &expected);
    };
    for (auto a : specials(fp::FP32)) for (unsigned rm = 0; rm < 5; ++rm) check(a, rm);
    for (size_t i = 0; i < randoms; ++i) {
        uint64_t a = rng() & 0xffffffffu;
        if (i % 2) a = (a & 0x807fffffu) | (uint64_t(127 - 28 + rng() % 48) << 23);   // FP16's range and its edges
        check(a, unsigned(i % 8));
    }
    std::cout << "FloatConvert<FP32,FP16>: " << sweep.vectors() << " vectors\n";
}

// A stream of operands, one per rising edge with VALID_IN, then idle edges:
// each result must appear exactly `latency` edges after its operands, with
// VALID_OUT, equal to the reference; gates and compact form alike.
void pipelinedFmas(size_t operations) {
    for (const auto f : {fp::FP16, fp::FP32}) {
        for (bool compact : {false, true}) {
            circuit::accelerator::test::Rig rig(families::floatFmaPipelined(f), compact);
            const size_t latency = f == fp::FP16 ? 6 : 4;
            std::mt19937_64 rng(f == fp::FP16 ? 0x9F16 : 0x9F32);
            struct Op { uint64_t a, b, c; unsigned rm; bool np, na; bool valid; };
            std::vector<Op> issued;
            for (size_t i = 0; i < operations + latency; ++i) {
                Op op{randomValue(f, rng), randomValue(f, rng), randomValue(f, rng), unsigned(rng() % 5), (rng() & 1) != 0, (rng() & 1) != 0,
                      i < operations && (rng() % 4) != 0};
                rig.drive({{"A", op.a}, {"B", op.b}, {"C", op.c}, {"RM", op.rm}, {"NEG_PRODUCT", op.np}, {"NEG_ADDEND", op.na},
                           {"VALID_IN", op.valid}});
                rig.cycle();
                issued.push_back(op);
                if (issued.size() < latency) continue;
                const auto& done = issued[issued.size() - latency];
                require(rig.out("VALID_OUT") == done.valid, "FloatFmaPipelined VALID_OUT out of step");
                if (!done.valid) continue;
                const auto want = fp::fusedMultiplyAdd(f, done.a, done.b, done.c, fp::Rounding(done.rm), done.np, done.na);
                require(rig.out("Y") == want.bits && rig.out("FLAGS") == want.flags,
                        "FloatFmaPipelined<" + formatName(f) + "> " + (compact ? "compact" : "gates") + ": " + fp::describe(f, done.a) +
                            " x " + fp::describe(f, done.b) + " + " + fp::describe(f, done.c) + " gave " + fp::describe(f, rig.out("Y")) +
                            ", reference " + fp::describe(f, want.bits));
            }
            std::cout << "FloatFmaPipelined<" << formatName(f) << "> " << (compact ? "compact" : "gates") << ": " << operations
                      << " edges, latency " << latency << "\n";
        }
    }
}

// Divides and square roots one after another: START for one edge, then
// edges until DONE (which must come exactly steps() edges after the START
// edge, counting it), the result against the reference, then TAKE.
void divSqrts(size_t operations) {
    for (const auto f : {fp::FP16, fp::FP32}) {
        for (bool compact : {false, true}) {
            circuit::accelerator::test::Rig rig(families::floatDivSqrt(f), compact);
            const size_t steps = f.fraction_bits + 4;
            std::mt19937_64 rng(f == fp::FP16 ? 0xD516 : 0xD532);
            const auto sp = specials(f);
            for (size_t i = 0; i < operations; ++i) {
                const bool sqrt = (i % 3) == 2;
                uint64_t a = i < sp.size() ? sp[i] : randomValue(f, rng), b = i < sp.size() ? sp[(i * 7) % sp.size()] : randomValue(f, rng);
                if (sqrt && i >= sp.size() && (rng() & 1)) a &= ~f.signBit();
                const unsigned rm = unsigned(rng() % 5);
                rig.drive({{"A", a}, {"B", b}, {"OP", sqrt}, {"RM", rm}, {"START", 1}, {"TAKE", 0}});
                rig.cycle();
                rig.drive({{"START", 0}, {"A", 0}, {"B", 0}, {"RM", 0}});
                size_t edges = 1;
                while (!rig.out("DONE") && edges < steps + 2) { rig.cycle(); ++edges; }
                require(edges == steps, "FloatDivSqrt: DONE after " + std::to_string(edges) + " edges, expected " + std::to_string(steps));
                const auto want = sqrt ? fp::squareRoot(f, a, fp::Rounding(rm)) : fp::divide(f, a, b, fp::Rounding(rm));
                require(rig.out("Y") == want.bits && rig.out("FLAGS") == want.flags,
                        "FloatDivSqrt<" + formatName(f) + "> " + (compact ? "compact" : "gates") + ": " + (sqrt ? "sqrt " : "") +
                            fp::describe(f, a) + (sqrt ? "" : " / " + fp::describe(f, b)) + " gave " + fp::describe(f, rig.out("Y")) + " [" +
                            fp::flagNames(uint8_t(rig.out("FLAGS"))) + "], reference " + fp::describe(f, want.bits) + " [" + fp::flagNames(want.flags) + "]");
                rig.drive({{"TAKE", 1}});
                rig.cycle();
                rig.drive({{"TAKE", 0}});
                require(!rig.out("DONE") && !rig.out("BUSY"), "FloatDivSqrt: TAKE did not clear DONE");
            }
            std::cout << "FloatDivSqrt<" << formatName(f) << "> " << (compact ? "compact" : "gates") << ": " << operations << " operations, "
                      << steps << " edges each\n";
        }
    }
}

// FP16 values for dot products: mostly moderate (so sums meet and cancel),
// some edge values.
uint16_t half(std::mt19937_64& rng) {
    if (rng() % 6 == 0) return uint16_t(randomValue(fp::FP16, rng));
    return uint16_t(((rng() & 1) << 15) | (uint64_t(15 + int(rng() % 9) - 4) << 10) | (rng() & 0x3ff));
}
uint32_t single(std::mt19937_64& rng) {
    if (rng() % 6 == 0) return uint32_t(randomValue(fp::FP32, rng));
    return uint32_t(((rng() & 1) << 31) | (uint64_t(127 + int(rng() % 13) - 6) << 23) | (rng() & 0x7fffff));
}

void dotProducts(size_t randoms) {
    for (size_t k : {2u, 4u}) {
        FidelitySweep sweep(families::dotProductUnit(k));
        std::mt19937_64 rng(0xD07 + k);
        const auto check = [&](const std::vector<uint16_t>& a, const std::vector<uint16_t>& b, uint32_t c) {
            std::map<std::string, uint64_t> in{{"C", c}};
            for (size_t i = 0; i < k; ++i) { in["A_" + std::to_string(i)] = a[i]; in["B_" + std::to_string(i)] = b[i]; }
            const NamedValues expected{{"D", logicBits(32, fp::voltaDotProduct(a.data(), b.data(), k, c))}};
            sweep.evaluate(sweep.gates().binary(in), &expected);
        };
        const auto sp16 = specials(fp::FP16);
        const auto sp32 = specials(fp::FP32);
        for (size_t i = 0; i < sp16.size(); ++i)
            for (size_t j = i % 4; j < sp32.size(); j += 4) {
                std::vector<uint16_t> a(k, 0x3c00), b(k);
                for (size_t r = 0; r < k; ++r) b[r] = uint16_t(sp16[(i + r * 5) % sp16.size()]);
                a[0] = uint16_t(sp16[i]);
                check(a, b, uint32_t(sp32[j]));
            }
        for (size_t i = 0; i < randoms; ++i) {
            std::vector<uint16_t> a(k), b(k);
            for (size_t r = 0; r < k; ++r) { a[r] = half(rng); b[r] = half(rng); }
            uint32_t c = single(rng);
            if (i % 4 == 0) c = uint32_t(fp::voltaDotProduct(a.data(), b.data(), k, 0) ^ 0x80000000u ^ (rng() & 0xff));   // cancellation
            check(a, b, c);
        }
        std::cout << "DotProductUnit<" << k << ">: " << sweep.vectors() << " vectors, gates and compact\n";
    }
}

// DotProductUnitPipelined<K>, gates and compact: a new dot product at every
// rising edge, each D exactly one edge after its operands (the model's).
void pipelinedDotProducts(size_t vectors) {
    for (size_t k : {2u, 4u})
        for (bool compact : {false, true}) {
            circuit::accelerator::test::Rig rig(families::dotProductUnitPipelined(k), compact);
            std::mt19937_64 rng(0xD0B + k);
            rig.drive({{"RST", 1}}); rig.cycle(); rig.drive({{"RST", 0}});
            uint32_t previous = 0;
            for (size_t v = 0; v <= vectors; ++v) {
                std::vector<uint16_t> a(k), b(k);
                for (size_t r = 0; r < k; ++r) { a[r] = half(rng); b[r] = half(rng); }
                uint32_t c = single(rng);
                if (v % 4 == 0) c = uint32_t(fp::voltaDotProduct(a.data(), b.data(), k, 0) ^ 0x80000000u ^ (rng() & 0xff));   // cancellation
                std::map<std::string, uint64_t> in{{"C", c}};
                for (size_t i = 0; i < k; ++i) { in["A_" + std::to_string(i)] = a[i]; in["B_" + std::to_string(i)] = b[i]; }
                rig.drive(in);
                if (v > 0)
                    require(rig.out("D") == previous, "DotProductUnitPipelined<" + std::to_string(k) + "> " + (compact ? "compact" : "gates") +
                                                          " D = " + fp::describe(fp::FP32, rig.out("D")) + ", model " + fp::describe(fp::FP32, previous));
                rig.cycle();
                previous = fp::voltaDotProduct(a.data(), b.data(), k, c);
            }
            std::cout << "DotProductUnitPipelined<" << k << "> " << (compact ? "compact" : "gates") << ": " << vectors << " dot products, one per edge\n";
        }
}

void tensorCores(size_t tiles) {
    for (const auto& [n, compact] : std::vector<std::pair<size_t, bool>>{{2, false}, {2, true}, {4, true}}) {
        circuit::accelerator::test::Rig rig(families::tensorCore(n), compact);
        std::mt19937_64 rng(0x7C0 + n);
        struct Tile { std::vector<uint16_t> a, b; std::vector<uint32_t> c; bool valid; };
        std::vector<Tile> issued;
        for (size_t t = 0; t < tiles + 3; ++t) {
            Tile tile{std::vector<uint16_t>(n * n), std::vector<uint16_t>(n * n), std::vector<uint32_t>(n * n), t < tiles};
            std::map<std::string, uint64_t> in{{"VALID_IN", tile.valid}};
            for (auto& v : tile.a) v = half(rng);
            for (auto& v : tile.b) v = half(rng);
            for (auto& v : tile.c) v = single(rng);
            for (size_t i = 0; i < n; ++i) {
                uint64_t row = 0, col = 0;
                for (size_t r = 0; r < n; ++r) { row |= uint64_t(tile.a[i * n + r]) << (16 * r); col |= uint64_t(tile.b[r * n + i]) << (16 * r); }
                in["A_ROW_" + std::to_string(i)] = row;
                in["B_COL_" + std::to_string(i)] = col;
                for (size_t j = 0; j < n; ++j) in["C_" + std::to_string(i) + "_" + std::to_string(j)] = tile.c[i * n + j];
            }
            rig.drive(in);
            rig.cycle();
            issued.push_back(tile);
            // D three edges after its operands: operand registers, the
            // pipelined dot products' middle register, D's register.
            if (issued.size() < 3) continue;
            const auto& done = issued[issued.size() - 3];
            require(rig.out("VALID_OUT") == done.valid, "TensorCore VALID_OUT out of step");
            for (size_t i = 0; i < n; ++i)
                for (size_t j = 0; j < n; ++j) {
                    std::vector<uint16_t> a(n), b(n);
                    for (size_t r = 0; r < n; ++r) { a[r] = done.a[i * n + r]; b[r] = done.b[r * n + j]; }
                    const auto want = fp::voltaDotProduct(a.data(), b.data(), n, done.c[i * n + j]);
                    const auto got = rig.out("D_" + std::to_string(i) + "_" + std::to_string(j));
                    require(got == want, "TensorCore<" + std::to_string(n) + "> " + (compact ? "compact" : "gates") + " D[" + std::to_string(i) +
                                             "][" + std::to_string(j) + "] = " + fp::describe(fp::FP32, got) + ", model " + fp::describe(fp::FP32, want));
                }
        }
        std::cout << "TensorCore<" << n << "," << n << "," << n << "> " << (compact ? "compact children" : "gates") << ": " << tiles << " tiles\n";
    }
}

// RV32F instruction words for the execute unit's tests.
uint32_t opFp(uint32_t funct7, uint32_t rs2, uint32_t rm) { return (funct7 << 25) | (rs2 << 20) | (1u << 15) | (rm << 12) | (4u << 7) | 0x53; }
uint32_t fused(uint32_t opcode, uint32_t rm) { return (3u << 27) | (2u << 20) | (1u << 15) | (rm << 12) | (4u << 7) | opcode; }

// Random F instructions on random operands: the unit's RESULT and FLAGS
// against the RV32F reference executing the same word (f1, f2, f3 → rd 4,
// x1 for the integer operand), and DONE at the expected edge.
void executeUnit(size_t operations) {
    for (bool compact : {false, true}) {
        circuit::accelerator::test::Rig rig(families::FloatExecuteUnit, compact);
        std::mt19937_64 rng(0xFE0 + compact);
        size_t checked = 0;
        for (size_t i = 0; i < operations; ++i) {
            const unsigned kind = unsigned(rng() % 20);
            const uint32_t rm = (rng() % 4 == 0) ? 7 : uint32_t(rng() % 5), frm = uint32_t(rng() % 5);
            uint32_t word = 0;
            // Edges until DONE, counting the START edge: 2 for the one-edge
            // operations, 5 for the FMA (4 after START), 28 for the divider.
            size_t edges = 2;
            switch (kind) {
            case 0: word = opFp(0x00, 2, rm); edges = 5; break;                 // FADD
            case 1: word = opFp(0x04, 2, rm); edges = 5; break;                 // FSUB
            case 2: word = opFp(0x08, 2, rm); edges = 5; break;                 // FMUL
            case 3: word = fused(0x43 + 4 * uint32_t(rng() % 4), rm); edges = 5; break;   // FMADD … FNMADD
            case 4: word = opFp(0x0c, 2, rm); edges = 28; break;                // FDIV
            case 5: word = opFp(0x2c, 0, rm); edges = 28; break;                // FSQRT
            case 6: word = opFp(0x10, 2, uint32_t(rng() % 3)); break;           // FSGNJ, N, X
            case 7: word = opFp(0x14, 2, uint32_t(rng() % 2)); break;           // FMIN, FMAX
            case 8: case 9: word = opFp(0x60, uint32_t(rng() % 2), rm); break;  // FCVT.W(U).S
            case 10: word = opFp(0x70, 0, 0); break;                            // FMV.X.W
            case 11: word = opFp(0x70, 0, 1); break;                            // FCLASS
            case 12: case 13: word = opFp(0x50, 2, uint32_t(rng() % 3)); break; // FLE, FLT, FEQ
            case 14: case 15: word = opFp(0x68, uint32_t(rng() % 2), rm); break;// FCVT.S.W(U)
            case 16: word = opFp(0x78, 0, 0); break;                            // FMV.W.X
            default: word = fused(0x43, rm); edges = 5; break;
            }
            const uint32_t fa = uint32_t(randomValue(fp::FP32, rng)), fb = uint32_t(randomValue(fp::FP32, rng)),
                           fc = uint32_t(randomValue(fp::FP32, rng)), xa = uint32_t(rng() >> (rng() % 40));
            // The reference.
            rv32i::RV32IState state;
            rv32f::FloatState fs;
            fs.f[1] = fa; fs.f[2] = fb; fs.f[3] = fc; fs.fcsr = frm << 5;
            state.x[1] = xa;
            rv32i::RV32IFunctionalMemory im(64), dm(64);
            im.writeU32(0, word);
            const auto t = rv32f::step(state, fs, im, dm);
            require(!t.base.trapped, "execute unit test made an illegal word");
            const uint32_t want = t.float_write ? t.float_value : t.base.writeback.value;
            // The unit.
            rig.drive({{"INSTRUCTION", word}, {"FRM", frm}, {"FA", fa}, {"FB", fb}, {"FC", fc}, {"XA", xa}, {"START", 1}, {"TAKE", 0}, {"CANCEL", 0}});
            rig.cycle();
            rig.drive({{"START", 0}, {"INSTRUCTION", 0}, {"FA", 0}, {"FB", 0}, {"FC", 0}, {"XA", 0}});
            size_t waited = 1;
            while (!rig.out("DONE") && waited < 40) { rig.cycle(); ++waited; }
            require(waited == edges, "FloatExecuteUnit: DONE after " + std::to_string(waited) + " edges for " + rv32f::disassemble(word));
            require(rig.out("RESULT") == want && rig.out("FLAGS") == t.flags,
                    "FloatExecuteUnit " + std::string(compact ? "compact" : "gates") + ": " + rv32f::disassemble(word) + " (rm " + std::to_string(rm) +
                        ", frm " + std::to_string(frm) + ") gave " + std::to_string(rig.out("RESULT")) + " [" + fp::flagNames(uint8_t(rig.out("FLAGS"))) +
                        "], reference " + std::to_string(want) + " [" + fp::flagNames(t.flags) + "]");
            rig.drive({{"TAKE", 1}});
            rig.cycle();
            rig.drive({{"TAKE", 0}});
            require(!rig.out("BUSY"), "FloatExecuteUnit: still busy after TAKE");
            ++checked;
        }
        std::cout << "FloatExecuteUnit " << (compact ? "compact children" : "gates") << ": " << checked << " instructions\n";
    }
}

// --- Recorded scenarios ---------------------------------------------------

std::string decimal(fp::Format f, uint64_t bits) {
    if (fp::isNaN(f, bits)) return fp::isSignalingNaN(f, bits) ? "sNaN" : "qNaN";
    if (fp::isInfinity(f, bits)) return fp::isNegative(f, bits) ? "-inf" : "+inf";
    const auto wide = fp::convert(f, fp::Format{11, 52}, bits).bits;   // exact in binary64
    double v;
    std::memcpy(&v, &wide, 8);
    std::ostringstream out;
    out.precision(8);
    if (v == 0) out << (std::signbit(v) ? "-0" : "0");
    else out << v;
    return out.str();
}
uint64_t encode(fp::Format f, double v) {
    uint64_t bits;
    std::memcpy(&bits, &v, 8);
    return fp::convert(fp::Format{11, 52}, f, bits).bits;
}
const char* RM_NAMES[] = {"rne", "rtz", "rdn", "rup", "rmm"};

// Settled rows of one combinational part; the detail column reads the values.
class Rows {
public:
    circuit::test::ComponentTestSpec spec;
    Rows(const std::string& name, const std::string& contract, const std::string& instance)
        : spec{name, contract, instance, {}, {{"contract", {}, {}, {}}}} {
        for (const auto& p : builtinComponentCatalog().contract(contract).pinsFor({})) widths_[p.name] = p.width;
    }
    // A settled step that is not shown (clock edges' low halves, reset).
    void hidden(const std::map<std::string, uint64_t>& inputs) {
        NamedValues in;
        for (const auto& [n, v] : inputs) in[n] = logicBits(widths_.at(n), v);
        spec.scenarios[0].actions.push_back({"", circuit::test::CheckpointKind::Settled, in, {}, false, ""});
    }
    void row(const std::string& id, const std::map<std::string, uint64_t>& inputs, const std::map<std::string, uint64_t>& outputs,
             const std::string& detail) {
        NamedValues in, out;
        for (const auto& [n, v] : inputs) in[n] = logicBits(widths_.at(n), v);
        for (const auto& [n, v] : outputs) out[n] = logicBits(widths_.at(n), v);
        spec.scenarios[0].actions.push_back({id, circuit::test::CheckpointKind::Settled, in, out, true, detail});
    }
private:
    std::map<std::string, size_t> widths_;
};

circuit::test::ComponentTestSpec compareScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    Rows s(half ? "FloatCompareFp16ScenarioTest" : "FloatCompareFp32ScenarioTest", std::string(families::floatCompare(f).id()),
           half ? "FLOAT_COMPARE_FP16_ROOT" : "FLOAT_COMPARE_FP32_ROOT");
    struct Case { const char* id; uint64_t a, b; };
    const uint64_t one = uint64_t(f.bias()) << f.fraction_bits, two = uint64_t(f.bias() + 1) << f.fraction_bits;
    for (const auto& c : std::vector<Case>{{"1-vs-2", one, two}, {"2-vs-1", two, one}, {"neg2-vs-1", two | f.signBit(), one},
                                           {"neg1-vs-neg2", one | f.signBit(), two | f.signBit()}, {"equal", one, one},
                                           {"pos0-vs-neg0", 0, f.signBit()}, {"qnan-vs-1", f.canonicalNaN(), one},
                                           {"snan-vs-1", f.exponentMask() | 1, one}, {"two-nans", f.canonicalNaN(), f.canonicalNaN()},
                                           {"inf-vs-largest", f.infinity(false), f.largest(false)}}) {
        const auto mn = fp::minimum(f, c.a, c.b).bits, mx = fp::maximum(f, c.a, c.b).bits;
        s.row(c.id, {{"A", c.a}, {"B", c.b}},
              {{"EQ", fp::equal(f, c.a, c.b).bits}, {"LT", fp::less(f, c.a, c.b).bits}, {"LE", fp::lessOrEqual(f, c.a, c.b).bits},
               {"MIN", mn}, {"MAX", mx}, {"UNORDERED", fp::isNaN(f, c.a) || fp::isNaN(f, c.b)},
               {"SIGNALLING", fp::isSignalingNaN(f, c.a) || fp::isSignalingNaN(f, c.b)}},
              decimal(f, c.a) + " vs " + decimal(f, c.b) + ": min " + decimal(f, mn) + ", max " + decimal(f, mx));
    }
    return s.spec;
}
circuit::test::ComponentTestSpec classifyScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    Rows s(half ? "FloatClassifyFp16ScenarioTest" : "FloatClassifyFp32ScenarioTest", std::string(families::floatClassify(f).id()),
           half ? "FLOAT_CLASSIFY_FP16_ROOT" : "FLOAT_CLASSIFY_FP32_ROOT");
    const char* names[] = {"-inf", "-normal", "-subnormal", "-0", "+0", "+subnormal", "+normal", "+inf", "signalling NaN", "quiet NaN"};
    const uint64_t one = uint64_t(f.bias()) << f.fraction_bits;
    for (uint64_t a : {f.infinity(true), one | f.signBit(), uint64_t(1) | f.signBit(), f.signBit(), uint64_t(0), uint64_t(1), one,
                       f.infinity(false), f.exponentMask() | 1, f.canonicalNaN()}) {
        const auto c = fp::classify(f, a);
        const int bit = __builtin_ctz(c);
        s.row(std::string("class-") + std::to_string(bit), {{"A", a}}, {{"CLASS", c}}, decimal(f, a) + ": " + names[bit]);
    }
    return s.spec;
}
circuit::test::ComponentTestSpec toIntScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    Rows s(half ? "FloatToIntFp16ScenarioTest" : "FloatToIntFp32ScenarioTest", std::string(families::floatToInt(f).id()),
           half ? "FLOAT_TO_INT_FP16_ROOT" : "FLOAT_TO_INT_FP32_ROOT");
    struct Case { const char* id; double v; unsigned rm; bool is_signed; uint64_t raw = 0; };
    for (const auto& c : std::vector<Case>{{"2.5-rne", 2.5, 0, true}, {"2.5-rmm", 2.5, 4, true}, {"neg2.5-rtz", -2.5, 1, true},
                                           {"neg2.5-rdn", -2.5, 2, true}, {"0.75-rup", 0.75, 3, true}, {"neg0.25-unsigned-rtz", -0.25, 1, false},
                                           {"neg1-unsigned", -1, 0, false}, {"inf-signed", INFINITY, 0, true}, {"nan-unsigned", 0, 0, false, f.canonicalNaN()},
                                           {"big-signed", half ? 65504.0 : 3e9, 0, true}, {"big-unsigned", half ? 65504.0 : 3e9, 0, false}}) {
        const uint64_t a = c.raw ? c.raw : encode(f, c.v);
        const auto r = c.is_signed ? fp::toInt32(f, a, mode(c.rm)) : fp::toUint32(f, a, mode(c.rm));
        s.row(c.id, {{"A", a}, {"RM", c.rm}, {"SIGNED", c.is_signed}}, {{"Y", r.bits}, {"FLAGS", r.flags}},
              decimal(f, a) + " -> " + (c.is_signed ? std::to_string(int32_t(uint32_t(r.bits))) : std::to_string(uint32_t(r.bits))) + " (" +
                  RM_NAMES[c.rm] + ", flags " + fp::flagNames(r.flags) + ")");
    }
    return s.spec;
}
circuit::test::ComponentTestSpec fromIntScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    Rows s(half ? "IntToFloatFp16ScenarioTest" : "IntToFloatFp32ScenarioTest", std::string(families::intToFloat(f).id()),
           half ? "INT_TO_FLOAT_FP16_ROOT" : "INT_TO_FLOAT_FP32_ROOT");
    struct Case { const char* id; uint32_t v; unsigned rm; bool is_signed; };
    for (const auto& c : std::vector<Case>{{"7", 7, 0, true}, {"neg7", uint32_t(-7), 0, true}, {"neg7-unsigned", uint32_t(-7), 0, false},
                                           {"16777217-rne", 16777217, 0, true}, {"16777217-rup", 16777217, 3, true}, {"2049-rne", 2049, 0, true},
                                           {"65520-rne", 65520, 0, true}, {"65520-rtz", 65520, 1, true}, {"0", 0, 0, true}}) {
        const auto r = c.is_signed ? fp::fromInt32(f, int32_t(c.v), mode(c.rm)) : fp::fromUint32(f, c.v, mode(c.rm));
        s.row(c.id, {{"A", c.v}, {"RM", c.rm}, {"SIGNED", c.is_signed}}, {{"Y", r.bits}, {"FLAGS", r.flags}},
              (c.is_signed ? std::to_string(int32_t(c.v)) : std::to_string(c.v)) + " -> " + decimal(f, r.bits) + " (" + RM_NAMES[c.rm] +
                  ", flags " + fp::flagNames(r.flags) + ")");
    }
    return s.spec;
}
circuit::test::ComponentTestSpec convertScenario(bool widen) {
    const auto from = widen ? fp::FP16 : fp::FP32, to = widen ? fp::FP32 : fp::FP16;
    Rows s(widen ? "FloatConvertWidenScenarioTest" : "FloatConvertNarrowScenarioTest", std::string(families::floatConvert(from, to).id()),
           widen ? "FLOAT_CONVERT_WIDEN_ROOT" : "FLOAT_CONVERT_NARROW_ROOT");
    struct Case { const char* id; double v; unsigned rm; uint64_t raw = 0; };
    const std::vector<Case> cases = widen
        ? std::vector<Case>{{"1.5", 1.5, 0}, {"largest", 65504, 0}, {"smallest-subnormal", std::ldexp(1.0, -24), 0},
                            {"subnormal", 3 * std::ldexp(1.0, -20), 0}, {"neg0", -0.0, 0}, {"inf", INFINITY, 0},
                            {"snan", 0, 0, uint64_t(fp::FP16.exponentMask() | 1)}}
        : std::vector<Case>{{"1.5", 1.5, 0}, {"0.1-rne", 0.1, 0}, {"0.1-rtz", 0.1, 1}, {"65519-rne", 65519, 0}, {"65520-rne", 65520, 0},
                            {"65520-rtz", 65520, 1}, {"to-subnormal", std::ldexp(1.0, -20), 0}, {"underflow", 1e-8, 0},
                            {"tiny-rup", 1e-30, 3}, {"inf", INFINITY, 0}, {"snan", 0, 0, uint64_t(fp::FP32.exponentMask() | 1)}};
    for (const auto& c : cases) {
        const uint64_t a = c.raw ? c.raw : encode(from, c.v);
        const auto r = fp::convert(from, to, a, mode(c.rm));
        s.row(c.id, {{"A", a}, {"RM", c.rm}}, {{"Y", r.bits}, {"FLAGS", r.flags}},
              decimal(from, a) + " -> " + decimal(to, r.bits) + " (" + RM_NAMES[c.rm] + ", flags " + fp::flagNames(r.flags) + ")");
    }
    return s.spec;
}

circuit::test::ComponentTestSpec pipelinedScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    const size_t latency = half ? 6 : 4;
    Rows s(half ? "FloatFmaPipelinedFp16ScenarioTest" : "FloatFmaPipelinedFp32ScenarioTest", std::string(families::floatFmaPipelined(f).id()),
           half ? "FLOAT_FMA_PIPELINED_FP16_ROOT" : "FLOAT_FMA_PIPELINED_FP32_ROOT");
    // Reset, then three operations on consecutive edges, then idle edges
    // until the last result leaves.
    std::map<std::string, uint64_t> in{{"CLK", 0}, {"RST", 1}, {"A", 0}, {"B", 0}, {"C", 0}, {"RM", 0}, {"NEG_PRODUCT", 0}, {"NEG_ADDEND", 0},
                                       {"VALID_IN", 0}};
    s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["RST"] = 0; s.hidden(in);
    struct Op { double a, b, c; };
    const std::vector<Op> ops{{2, 3, 1}, {1.5, -4, 0.25}, {1 + std::ldexp(1.0, -int(f.fraction_bits)), 1 - std::ldexp(1.0, -int(f.fraction_bits)), -1}};
    std::vector<std::pair<std::string, fp::Result>> results;
    for (size_t edge = 0; edge < ops.size() + latency; ++edge) {
        const bool issuing = edge < ops.size();
        if (issuing) {
            in["A"] = encode(f, ops[edge].a); in["B"] = encode(f, ops[edge].b); in["C"] = encode(f, ops[edge].c);
            results.push_back({decimal(f, in["A"]) + " x " + decimal(f, in["B"]) + " + " + decimal(f, in["C"]),
                               fp::fusedMultiplyAdd(f, in["A"], in["B"], in["C"])});
        } else { in["A"] = in["B"] = in["C"] = 0; }
        in["VALID_IN"] = issuing;
        s.hidden(in);
        in["CLK"] = 1;
        std::map<std::string, uint64_t> out;
        std::string detail = issuing ? "issue " + results.back().first : "idle";
        if (edge + 1 >= latency && edge + 1 - latency < ops.size()) {
            const auto& r = results[edge + 1 - latency];
            out = {{"Y", r.second.bits}, {"FLAGS", r.second.flags}, {"VALID_OUT", 1}};
            detail += "; out " + r.first + " = " + decimal(f, r.second.bits);
        } else out = {{"VALID_OUT", 0}};
        s.row("edge-" + std::to_string(edge + 1), in, out, detail);
        in["CLK"] = 0;
        s.hidden(in);
    }
    return s.spec;
}

circuit::test::ComponentTestSpec divSqrtScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    const size_t steps = f.fraction_bits + 4;
    Rows s(half ? "FloatDivSqrtFp16ScenarioTest" : "FloatDivSqrtFp32ScenarioTest", std::string(families::floatDivSqrt(f).id()),
           half ? "FLOAT_DIV_SQRT_FP16_ROOT" : "FLOAT_DIV_SQRT_FP32_ROOT");
    std::map<std::string, uint64_t> in{{"CLK", 0}, {"RST", 1}, {"START", 0}, {"OP", 0}, {"A", 0}, {"B", 0}, {"RM", 0}, {"TAKE", 0}};
    s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["RST"] = 0; s.hidden(in);
    struct Op { const char* id; bool sqrt; double a, b; unsigned rm; };
    for (const auto& op : std::vector<Op>{{"1-div-3", false, 1, 3, 0}, {"1-div-3-rup", false, 1, 3, 3}, {"sqrt-2", true, 2, 0, 0},
                                          {"1-div-0", false, 1, 0, 0}, {"sqrt-neg1", true, -1, 0, 0}}) {
        const uint64_t a = encode(f, op.a), b = encode(f, op.b);
        const auto r = op.sqrt ? fp::squareRoot(f, a, fp::Rounding(op.rm)) : fp::divide(f, a, b, fp::Rounding(op.rm));
        in["A"] = a; in["B"] = b; in["OP"] = op.sqrt; in["RM"] = op.rm; in["START"] = 1;
        s.hidden(in); in["CLK"] = 1;
        s.row(std::string(op.id) + "-start", in, {{"BUSY", 1}, {"DONE", 0}},
              std::string(op.sqrt ? "sqrt " + decimal(f, a) : decimal(f, a) + " / " + decimal(f, b)) + " (" + RM_NAMES[op.rm] + ")");
        in["CLK"] = 0; in["START"] = 0; s.hidden(in);
        for (size_t e = 2; e < steps; ++e) { in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; s.hidden(in); }
        in["CLK"] = 1;
        s.row(std::string(op.id) + "-done", in, {{"BUSY", 0}, {"DONE", 1}, {"Y", r.bits}, {"FLAGS", r.flags}},
              "= " + decimal(f, r.bits) + " after " + std::to_string(steps) + " edges (flags " + fp::flagNames(r.flags) + ")");
        in["CLK"] = 0; in["TAKE"] = 1; s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["TAKE"] = 0; s.hidden(in);
    }
    return s.spec;
}

// The V100 probes of Fasi et al. on the gate-level unit (the same probes as
// FloatReferenceTest's), one row each, then two ordinary sums.
// The tensor-core paper's probes (Fasi et al.): each case's operands for a
// K-term unit, D from fp::voltaDotProduct, and the exactly rounded value.
struct DotProbe { std::string id; std::map<std::string, uint64_t> in; uint64_t d; std::string detail; };
std::vector<DotProbe> dotProbes(size_t k) {
    const auto h = [](double v) { return encode(fp::FP16, v); };
    const auto f = [](double v) { return encode(fp::FP32, v); };
    const double u24 = std::ldexp(1.0, -24), u22 = std::ldexp(1.0, -22);
    struct Case { const char* id; std::vector<double> a, b; double c; const char* why; };
    std::vector<Case> cases{
        {"plain", {1, 2, 3, 4}, {0.5, 0.25, 2, -1}, 10, "0.5 + 0.5 + 6 - 4 + 10 = 13"},
        {"exact-products", {1 - std::ldexp(1.0, -11), 1 - std::ldexp(1.0, -11), 0, 0}, {1 - std::ldexp(1.0, -11), 1 - std::ldexp(1.0, -11), 0, 0}, 0,
         "products kept exactly"},
        {"toward-zero", {1, 1, 0, 0}, {2, 0.75 * u22, 0, 0}, 0, "2 + 0.75 ulp: cut, not rounded up"},
        {"toward-zero-negative", {1, 1, 0, 0}, {-2, -0.75 * u22, 0, 0}, 0, "-2 - 0.75 ulp: cut toward zero"},
        {"no-guard-bits", {1, 0, 0, 0}, {1, 0, 0, 0}, -1 + u24, "1 + (-1 + 2^-24) = 2^-23: c lost its last bit"},
        {"normalized-at-end", {1, 1, 0, 0}, {u24, u24, 0, 0}, 1 - u24, "carries kept until the end"},
        {"subnormal-cut", {1, 1, 0, 0}, {3 * u24, 2, 0, 0}, 0, "a subnormal product below the cut is lost"},
        {"inf-times-0", {INFINITY, 0, 0, 0}, {0, 0, 0, 0}, 1, "inf x 0 = NaN"},
    };
    std::vector<DotProbe> probes;
    for (const auto& c : cases) {
        std::vector<uint16_t> a(k), b(k);
        std::map<std::string, uint64_t> in;
        for (size_t i = 0; i < k; ++i) {
            a[i] = uint16_t(i < c.a.size() ? h(c.a[i]) : 0);
            b[i] = uint16_t(i < c.b.size() ? h(c.b[i]) : 0);
            in["A_" + std::to_string(i)] = a[i]; in["B_" + std::to_string(i)] = b[i];
        }
        in["C"] = f(c.c);
        const auto d = fp::voltaDotProduct(a.data(), b.data(), k, uint32_t(in["C"]));
        const auto exact = fp::exactDotProduct(a.data(), b.data(), k, uint32_t(in["C"]));
        probes.push_back({c.id, in, d, std::string(c.why) + ": D = " + decimal(fp::FP32, d) + " (one rounding: " + decimal(fp::FP32, exact) + ")"});
    }
    return probes;
}
circuit::test::ComponentTestSpec dotScenario(size_t k) {
    Rows s("DotProductUnit" + std::to_string(k) + "ScenarioTest", std::string(families::dotProductUnit(k).id()),
           "DOT_PRODUCT_" + std::to_string(k) + "_ROOT");
    for (const auto& p : dotProbes(k)) s.row(p.id, p.in, {{"D", p.d}}, p.detail);
    return s.spec;
}
// The same probes through the two-stage unit, one per rising edge: after an
// edge D is the probe taken at that edge. Before the second edge the next
// probe already waits on the inputs, and D still shows the first.
circuit::test::ComponentTestSpec pipelinedDotScenario(size_t k) {
    const auto n = std::to_string(k);
    Rows s("DotProductUnitPipelined" + n + "ScenarioTest", std::string(families::dotProductUnitPipelined(k).id()),
           "DOT_PRODUCT_PIPELINED_" + n + "_ROOT");
    const auto probes = dotProbes(k);
    std::map<std::string, uint64_t> in{{"CLK", 0}, {"RST", 1}, {"C", 0}};
    for (size_t i = 0; i < k; ++i) { in["A_" + std::to_string(i)] = 0; in["B_" + std::to_string(i)] = 0; }
    s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["RST"] = 0; s.hidden(in);
    for (size_t i = 0; i < probes.size(); ++i) {
        for (const auto& [pin, v] : probes[i].in) in[pin] = v;
        if (i == 1)
            s.row(probes[i].id + "-waiting", in, {{"D", probes[0].d}},
                  "the next operands wait for the edge; D still holds " + decimal(fp::FP32, probes[0].d));
        else s.hidden(in);
        in["CLK"] = 1;
        s.row(probes[i].id, in, {{"D", probes[i].d}}, probes[i].detail);
        in["CLK"] = 0;
        s.hidden(in);
    }
    return s.spec;
}
circuit::test::ComponentTestSpec tensorScenario(size_t n) {
    Rows s("TensorCore" + std::to_string(n) + "ScenarioTest", std::string(families::tensorCore(n).id()), "TENSOR_CORE_" + std::to_string(n) + "_ROOT");
    std::map<std::string, uint64_t> in{{"CLK", 0}, {"RST", 1}, {"VALID_IN", 0}};
    for (size_t i = 0; i < n; ++i) {
        in["A_ROW_" + std::to_string(i)] = 0; in["B_COL_" + std::to_string(i)] = 0;
        for (size_t j = 0; j < n; ++j) in["C_" + std::to_string(i) + "_" + std::to_string(j)] = 0;
    }
    s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["RST"] = 0; s.hidden(in);
    // Two tiles on consecutive edges: A = I × 2, B = counting values, C = 1; then A × B with C = −A × B (zeros).
    std::vector<std::vector<double>> tiles_a{{}, {}}, tiles_b{{}, {}}, tiles_c{{}, {}};
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j) {
            tiles_a[0].push_back(i == j ? 2 : 0); tiles_b[0].push_back(double(i * n + j + 1) / 4); tiles_c[0].push_back(1);
            tiles_a[1].push_back(double(i + j) - 1.5); tiles_b[1].push_back(0.5 * (i == j)); tiles_c[1].push_back(0.25);
        }
    std::vector<std::map<std::string, uint64_t>> results;
    for (size_t edge = 0; edge < 5; ++edge) {
        const bool issuing = edge < 2;
        in["VALID_IN"] = issuing;
        std::map<std::string, uint64_t> result;
        for (size_t i = 0; i < n; ++i) {
            uint64_t row = 0, col = 0;
            for (size_t r = 0; r < n; ++r) {
                if (issuing) { row |= encode(fp::FP16, tiles_a[edge][i * n + r]) << (16 * r); col |= encode(fp::FP16, tiles_b[edge][r * n + i]) << (16 * r); }
            }
            in["A_ROW_" + std::to_string(i)] = row; in["B_COL_" + std::to_string(i)] = col;
            for (size_t j = 0; j < n; ++j) in["C_" + std::to_string(i) + "_" + std::to_string(j)] = issuing ? encode(fp::FP32, tiles_c[edge][i * n + j]) : 0;
        }
        if (issuing)
            for (size_t i = 0; i < n; ++i)
                for (size_t j = 0; j < n; ++j) {
                    std::vector<uint16_t> a(n), b(n);
                    for (size_t r = 0; r < n; ++r) { a[r] = uint16_t(encode(fp::FP16, tiles_a[edge][i * n + r])); b[r] = uint16_t(encode(fp::FP16, tiles_b[edge][r * n + j])); }
                    result["D_" + std::to_string(i) + "_" + std::to_string(j)] = fp::voltaDotProduct(a.data(), b.data(), n, uint32_t(encode(fp::FP32, tiles_c[edge][i * n + j])));
                }
        if (issuing) results.push_back(result);
        s.hidden(in);
        in["CLK"] = 1;
        // D three edges after its operands: tile 1 at edge 3, tile 2 at edge 4.
        const bool out_now = edge >= 2 && edge <= 3;
        std::map<std::string, uint64_t> out{{"VALID_OUT", out_now}};
        if (out_now) for (const auto& [k2, v] : results[edge - 2]) out[k2] = v;
        s.row("edge-" + std::to_string(edge + 1), in, out,
              std::string(issuing ? (edge == 0 ? "issue (2I) x B + 1" : "issue A x (I/2) + 0.25") : "idle") +
                  (out_now ? "; D of tile " + std::to_string(edge - 1) + " out" : ""));
        in["CLK"] = 0;
        s.hidden(in);
    }
    return s.spec;
}

circuit::test::ComponentTestSpec executeUnitScenario() {
    Rows s("FloatExecuteUnitScenarioTest", "float.execute-unit.fp32", "FLOAT_EXECUTE_UNIT_ROOT");
    std::map<std::string, uint64_t> in{{"CLK", 0}, {"RST", 1}, {"START", 0}, {"CANCEL", 0}, {"TAKE", 0}, {"INSTRUCTION", 0}, {"FRM", 0},
                                       {"FA", 0}, {"FB", 0}, {"FC", 0}, {"XA", 0}};
    s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["RST"] = 0; s.hidden(in);
    struct Op { const char* id; uint32_t word; double fa, fb, fc; uint32_t xa; };
    const std::vector<Op> ops{{"fadd", opFp(0x00, 2, 0), 1.5, 2.25, 0, 0}, {"fmul", opFp(0x08, 2, 0), -3, 0.5, 0, 0},
                              {"fmadd", fused(0x43, 0), 2, 3, 1, 0}, {"fdiv", opFp(0x0c, 2, 0), 1, 3, 0, 0},
                              {"fcvt-w-s-rtz", opFp(0x60, 0, 1), -2.75, 0, 0, 0}, {"fcvt-s-w", opFp(0x68, 0, 0), 0, 0, 0, uint32_t(-7)},
                              {"flt", opFp(0x50, 2, 1), 1, 2, 0, 0}};
    for (const auto& op : ops) {
        const uint32_t fa = uint32_t(encode(fp::FP32, op.fa)), fb = uint32_t(encode(fp::FP32, op.fb)), fc = uint32_t(encode(fp::FP32, op.fc));
        rv32i::RV32IState state;
        rv32f::FloatState fs;
        fs.f[1] = fa; fs.f[2] = fb; fs.f[3] = fc;
        state.x[1] = op.xa;
        rv32i::RV32IFunctionalMemory im(64), dm(64);
        im.writeU32(0, op.word);
        const auto t = rv32f::step(state, fs, im, dm);
        const uint32_t want = t.float_write ? t.float_value : t.base.writeback.value;
        in["INSTRUCTION"] = op.word; in["FA"] = fa; in["FB"] = fb; in["FC"] = fc; in["XA"] = op.xa; in["START"] = 1;
        s.hidden(in); in["CLK"] = 1;
        s.row(std::string(op.id) + "-start", in, {{"BUSY", 1}, {"DONE", 0}}, rv32f::disassemble(op.word));
        in["CLK"] = 0; in["START"] = 0; s.hidden(in);
        // Edges after the START edge until DONE.
        const size_t edges = std::string(op.id) == "fdiv" ? 27 : (op.word & 0x7f) != 0x53 || (op.word >> 25) <= 0x08 ? 4 : 1;
        for (size_t e = 1; e < edges; ++e) { in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; s.hidden(in); }
        in["CLK"] = 1;
        const std::string value = t.float_write ? decimal(fp::FP32, want) : std::to_string(int32_t(want));
        s.row(std::string(op.id) + "-done", in, {{"BUSY", 1}, {"DONE", 1}, {"RESULT", want}, {"FLAGS", t.flags}},
              "= " + value + " after " + std::to_string(edges) + (edges == 1 ? " edge" : " edges") + " (flags " + fp::flagNames(t.flags) + ")");
        in["CLK"] = 0; in["TAKE"] = 1; s.hidden(in); in["CLK"] = 1; s.hidden(in); in["CLK"] = 0; in["TAKE"] = 0; s.hidden(in);
    }
    return s.spec;
}

struct BinaryCase { std::string id; double a, b; unsigned rm; bool sub = false; uint64_t a_bits = 0, b_bits = 0; bool raw = false; };
circuit::test::ComponentTestSpec adderScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    const std::string name = half ? "FloatAdderFp16ScenarioTest" : "FloatAdderFp32ScenarioTest";
    Rows s(name, std::string(families::floatAdder(f).id()), half ? "FLOAT_ADDER_FP16_ROOT" : "FLOAT_ADDER_FP32_ROOT");
    const double ulp_half = std::ldexp(1.0, -int(f.fraction_bits) - 1);   // half a unit of 1
    const double tiny = std::ldexp(1.0, f.minExponent() - int(f.fraction_bits));
    const double smallest_normal = std::ldexp(1.0, f.minExponent());
    const double largest = std::ldexp(2.0 - std::ldexp(1.0, -int(f.fraction_bits)), f.maxExponent());
    std::vector<BinaryCase> cases{
        {"1-plus-2", 1, 2, 0},
        {"1.5-plus-2.25", 1.5, 2.25, 0},
        {"3-minus-5", 3, 5, 0, true},
        {"tie-rne", 1, ulp_half, 0}, {"tie-rmm", 1, ulp_half, 4},
        {"above-tie-rne", 1, ulp_half * 1.5, 0},
        {"below-1-rtz", 1, -ulp_half / 2, 1}, {"below-1-rdn", 1, -ulp_half / 2, 2}, {"below-1-rup", 1, -ulp_half / 2, 3},
        {"overflow-rne", largest, largest, 0}, {"overflow-rtz", largest, largest, 1},
        {"x-minus-x", 1.25, 1.25, 0, true}, {"x-minus-x-rdn", 1.25, 1.25, 2, true},
        {"neg0-plus-neg0", -0.0, -0.0, 0}, {"pos0-plus-neg0", 0.0, -0.0, 0},
        {"subnormals", tiny, tiny, 0},
        {"normal-minus-subnormal", smallest_normal, tiny, 0, true},
        {"inf-plus-1", INFINITY, 1, 0}, {"inf-minus-inf", INFINITY, INFINITY, 0, true},
        {"qnan-plus-1", 0, 1, 0, false, f.canonicalNaN(), 0, true},
        {"snan-plus-1", 0, 1, 0, false, f.exponentMask() | 1, 0, true},
    };
    for (auto c : cases) {
        const uint64_t a = c.raw ? c.a_bits : encode(f, c.a);
        const uint64_t b = c.raw && c.b_bits ? c.b_bits : encode(f, c.b);
        const auto r = c.sub ? fp::subtract(f, a, b, mode(c.rm)) : fp::add(f, a, b, mode(c.rm));
        s.row(c.id, {{"A", a}, {"B", b}, {"SUB", c.sub}, {"RM", c.rm}}, {{"Y", r.bits}, {"FLAGS", r.flags}},
              decimal(f, a) + (c.sub ? " - " : " + ") + decimal(f, b) + " = " + decimal(f, r.bits) + " (" + RM_NAMES[c.rm] + ", flags " +
                  fp::flagNames(r.flags) + ")");
    }
    return s.spec;
}

circuit::test::ComponentTestSpec multiplierScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    const std::string name = half ? "FloatMultiplierFp16ScenarioTest" : "FloatMultiplierFp32ScenarioTest";
    Rows s(name, std::string(families::floatMultiplier(f).id()), half ? "FLOAT_MULTIPLIER_FP16_ROOT" : "FLOAT_MULTIPLIER_FP32_ROOT");
    const int F = int(f.fraction_bits);
    const double tiny = std::ldexp(1.0, f.minExponent() - F);
    const double smallest_normal = std::ldexp(1.0, f.minExponent());
    const double largest = std::ldexp(2.0 - std::ldexp(1.0, -F), f.maxExponent());
    const double near_one = 1 + std::ldexp(1.0, -F);   // 1 + one unit
    std::vector<BinaryCase> cases{
        {"1.5-times-2", 1.5, 2, 0},
        {"neg3-times-0.5", -3, 0.5, 0},
        {"rounded-rne", near_one, near_one, 0}, {"rounded-rup", near_one, near_one, 3},
        {"overflow-rne", largest, 2, 0}, {"overflow-rdn", largest, 2, 2},
        {"to-subnormal", smallest_normal, 0.25, 0},
        {"underflow-inexact", smallest_normal, 1.0 / 3.0, 0},
        {"underflow-to-0", tiny, 0.25, 0},
        {"not-tiny-after-rounding", smallest_normal * (2 - std::ldexp(1.0, -F)), 0.5 + std::ldexp(1.0, -F - 1), 3},
        {"subnormal-times-big", tiny, std::ldexp(1.0, F + 3), 0},
        {"zero-times-neg", 0.0, -5, 0},
        {"inf-times-2", INFINITY, 2, 0}, {"inf-times-0", INFINITY, 0, 0},
        {"snan-times-1", 0, 1, 0, false, f.exponentMask() | 1, 0, true},
    };
    for (auto c : cases) {
        const uint64_t a = c.raw ? c.a_bits : encode(f, c.a);
        const uint64_t b = encode(f, c.b);
        const auto r = fp::multiply(f, a, b, mode(c.rm));
        s.row(c.id, {{"A", a}, {"B", b}, {"RM", c.rm}}, {{"Y", r.bits}, {"FLAGS", r.flags}},
              decimal(f, a) + " x " + decimal(f, b) + " = " + decimal(f, r.bits) + " (" + RM_NAMES[c.rm] + ", flags " + fp::flagNames(r.flags) + ")");
    }
    return s.spec;
}

circuit::test::ComponentTestSpec fmaScenario(fp::Format f) {
    const bool half = f == fp::FP16;
    const std::string name = half ? "FloatFmaFp16ScenarioTest" : "FloatFmaFp32ScenarioTest";
    Rows s(name, std::string(families::floatFma(f).id()), half ? "FLOAT_FMA_FP16_ROOT" : "FLOAT_FMA_FP32_ROOT");
    const int F = int(f.fraction_bits);
    const double u = std::ldexp(1.0, -F);
    const double largest = std::ldexp(2.0 - u, f.maxExponent());
    struct Case { std::string id; double a, b, c; unsigned rm; bool np, na; uint64_t raw_c = 0; };
    const std::vector<Case> cases{
        {"2x3-plus-1", 2, 3, 1, 0, false, false},
        {"fmsub-2x3-minus-1", 2, 3, 1, 0, false, true},
        {"fnmsub-2x3-plus-1", 2, 3, 1, 0, true, false},
        {"fnmadd-2x3-minus-1", 2, 3, 1, 0, true, true},
        // (1 + u)(1 − u) − 1 = −u²: exact with one rounding, 0 with two.
        {"one-rounding", 1 + u, 1 - u, -1, 0, false, false},
        {"cancel-to-zero", 1.5, 2, -3, 0, false, false}, {"cancel-to-zero-rdn", 1.5, 2, -3, 2, false, false},
        {"tiny-addend-rtz", 1, 1, std::ldexp(1.0, -2 * F - 4), 1, false, false},
        {"tiny-addend-rup", 1, 1, std::ldexp(1.0, -2 * F - 4), 3, false, false},
        {"big-addend", u, u, 1, 0, false, false},
        {"overflow", largest, 2, 0, 0, false, false},
        {"zero-product-keeps-addend", 0, 5, -7, 0, false, false},
        {"inf-times-0-plus-qnan", INFINITY, 0, 0, 0, false, false, f.canonicalNaN()},
        {"inf-minus-inf", INFINITY, 1, INFINITY, 0, false, true},
    };
    for (const auto& c : cases) {
        const uint64_t a = encode(f, c.a), b = encode(f, c.b), cc = c.raw_c ? c.raw_c : encode(f, c.c);
        const auto r = fp::fusedMultiplyAdd(f, a, b, cc, mode(c.rm), c.np, c.na);
        s.row(c.id, {{"A", a}, {"B", b}, {"C", cc}, {"RM", c.rm}, {"NEG_PRODUCT", c.np}, {"NEG_ADDEND", c.na}}, {{"Y", r.bits}, {"FLAGS", r.flags}},
              std::string(c.np ? "-(" : "(") + decimal(f, a) + " x " + decimal(f, b) + ")" + (c.na ? " - " : " + ") + decimal(f, cc) + " = " +
                  decimal(f, r.bits) + " (" + RM_NAMES[c.rm] + ", flags " + fp::flagNames(r.flags) + ")");
    }
    return s.spec;
}

circuit::test::ComponentTestSpec leadingZeroScenario() {
    Rows s("LeadingZeroCounterScenarioTest", "float.leading-zeros.14", "LEADING_ZEROS_14_ROOT");
    for (uint64_t v : {0x2000ull, 0x1000ull, 0x0123ull, 0x0001ull, 0x0000ull, 0x3fffull}) {
        size_t count = 0;
        while (count < 14 && !((v >> (13 - count)) & 1)) ++count;
        std::ostringstream id;
        id << "in-0x" << std::hex << v;
        s.row(id.str(), {{"IN", v}}, {{"COUNT", count}, {"ALL_ZERO", v == 0}}, std::to_string(count) + " leading zeros");
    }
    return s.spec;
}
circuit::test::ComponentTestSpec alignScenario() {
    Rows s("AlignShifterScenarioTest", "float.align-shift.13", "ALIGN_SHIFT_13_ROOT");
    for (auto [v, shift] : std::vector<std::pair<uint64_t, uint64_t>>{{0x1800, 0}, {0x1800, 3}, {0x1801, 1}, {0x1801, 12}, {0x1801, 13}, {0x0004, 15}}) {
        const uint64_t out = shift >= 13 ? 0 : v >> shift;
        const bool sticky = shift >= 13 ? v != 0 : (v & ((uint64_t{1} << shift) - 1)) != 0;
        std::ostringstream id;
        id << "0x" << std::hex << v << "-right-" << std::dec << shift;
        s.row(id.str(), {{"IN", v}, {"SHIFT", shift}}, {{"OUT", out}, {"STICKY", sticky}}, sticky ? "a 1 was shifted out" : "nothing lost");
    }
    return s.spec;
}
circuit::test::ComponentTestSpec normalizeScenario() {
    Rows s("NormalizeShifterScenarioTest", "float.normalize-shift.14", "NORMALIZE_SHIFT_14_ROOT");
    for (auto [v, shift] : std::vector<std::pair<uint64_t, uint64_t>>{{0x0123, 0}, {0x0123, 5}, {0x0001, 13}, {0x0003, 13}, {0x3fff, 14}}) {
        const uint64_t out = shift >= 14 ? 0 : (v << shift) & 0x3fff;
        std::ostringstream id;
        id << "0x" << std::hex << v << "-left-" << std::dec << shift;
        s.row(id.str(), {{"IN", v}, {"SHIFT", shift}}, {{"OUT", out}}, "");
    }
    return s.spec;
}
circuit::test::ComponentTestSpec rounderScenario() {
    Rows s("RounderScenarioTest", "float.round.11", "ROUND_11_ROOT");
    struct Case { const char* id; uint64_t sig; bool guard, sticky, sign; unsigned rm; };
    for (const auto& c : std::vector<Case>{{"exact", 0x401, false, false, false, 0},
                                           {"tie-to-even-down", 0x400, true, false, false, 0}, {"tie-to-even-up", 0x401, true, false, false, 0},
                                           {"tie-away", 0x400, true, false, false, 4}, {"above-tie", 0x400, true, true, false, 0},
                                           {"toward-zero", 0x4ff, true, true, false, 1}, {"down-negative", 0x400, false, true, true, 2},
                                           {"down-positive", 0x400, false, true, false, 2}, {"up-positive", 0x400, false, true, false, 3},
                                           {"carry-out", 0x7ff, true, true, false, 3}}) {
        bool up = false;
        const bool inexact = c.guard || c.sticky;
        switch (c.rm) {
        case 0: up = c.guard && (c.sticky || (c.sig & 1)); break;
        case 4: up = c.guard; break;
        case 2: up = c.sign && inexact; break;
        case 3: up = !c.sign && inexact; break;
        default: break;
        }
        const uint64_t sum = c.sig + (up ? 1 : 0);
        s.row(c.id, {{"SIG", c.sig}, {"GUARD", c.guard}, {"STICKY", c.sticky}, {"SIGN", c.sign}, {"RM", c.rm}},
              {{"OUT", sum & 0x7ff}, {"CARRY", sum >> 11}, {"INEXACT", inexact}}, std::string(RM_NAMES[c.rm]) + (up ? ": rounds up" : ": kept"));
    }
    return s.spec;
}
} // namespace

void appendFloatTests(std::vector<TestRegistryEntry>& entries) {
    const auto add = [&](std::string name, std::function<void()> check) {
        entries.push_back({name, name, RegisteredTestKind::Integration, {}, {}, {"simulation", "float"},
            [name, check] { return std::make_unique<CheckCase>(name, check); }, false});
    };
    add("LeadingZeroCounterTest", leadingZeros);
    add("AlignShifterTest", shifters);
    add("NormalizeShifterTest", normalizers);
    add("RounderTest", rounders);
    add("FloatAdderTest", [] { adders(3000, 1500); });
    add("FloatMultiplierTest", [] { multipliers(3000, 1500); });
    add("FloatFmaTest", [] { fmas(1500, 400); });
    add("FloatFmaPipelinedTest", [] { pipelinedFmas(300); });
    add("FloatDivSqrtTest", [] { divSqrts(120); });
    add("FloatCompareTest", [] { compares(2000); });
    add("DotProductUnitTest", [] { dotProducts(300); });
    add("FloatExecuteUnitTest", [] { executeUnit(300); });
    add("TensorCoreTest", [] { pipelinedDotProducts(300); tensorCores(40); });
    add("FloatClassifyTest", [] {
        for (const auto f : {fp::FP16, fp::FP32}) {
            FidelitySweep classify(families::floatClassify(f));
            std::mt19937_64 rng(0xC1A5);
            for (auto a : specials(f)) { const NamedValues e{{"CLASS", logicBits(10, fp::classify(f, a))}}; classify.evaluate(classify.gates().binary({{"A", a}}), &e); }
            for (int i = 0; i < 500; ++i) { const auto a = randomValue(f, rng); const NamedValues e{{"CLASS", logicBits(10, fp::classify(f, a))}}; classify.evaluate(classify.gates().binary({{"A", a}}), &e); }
            std::cout << "FloatClassify<" << formatName(f) << ">: " << classify.vectors() << " vectors\n";
        }
    });
    add("FloatToIntTest", [] { toInts(2000); });
    add("IntToFloatTest", [] { fromInts(2000); });
    add("FloatConvertTest", [] { conversions(3000); });
    struct Recorded { std::string name, logical, contract; std::function<circuit::test::ComponentTestSpec()> spec; };
    for (const auto& r : std::vector<Recorded>{
             {"LeadingZeroCounterScenarioTest", "LeadingZeroCounterTest", "float.leading-zeros.14", leadingZeroScenario},
             {"AlignShifterScenarioTest", "AlignShifterTest", "float.align-shift.13", alignScenario},
             {"NormalizeShifterScenarioTest", "NormalizeShifterTest", "float.normalize-shift.14", normalizeScenario},
             {"RounderScenarioTest", "RounderTest", "float.round.11", rounderScenario},
             {"FloatAdderFp16ScenarioTest", "FloatAdderTest", "float.add.fp16", [] { return adderScenario(fp::FP16); }},
             {"FloatAdderFp32ScenarioTest", "FloatAdderTest", "float.add.fp32", [] { return adderScenario(fp::FP32); }},
             {"FloatMultiplierFp16ScenarioTest", "FloatMultiplierTest", "float.multiply.fp16", [] { return multiplierScenario(fp::FP16); }},
             {"FloatMultiplierFp32ScenarioTest", "FloatMultiplierTest", "float.multiply.fp32", [] { return multiplierScenario(fp::FP32); }},
             {"FloatFmaFp16ScenarioTest", "FloatFmaTest", "float.fma.fp16", [] { return fmaScenario(fp::FP16); }},
             {"FloatFmaFp32ScenarioTest", "FloatFmaTest", "float.fma.fp32", [] { return fmaScenario(fp::FP32); }},
             {"FloatFmaPipelinedFp16ScenarioTest", "FloatFmaPipelinedTest", "float.fma-pipelined.fp16", [] { return pipelinedScenario(fp::FP16); }},
             {"FloatFmaPipelinedFp32ScenarioTest", "FloatFmaPipelinedTest", "float.fma-pipelined.fp32", [] { return pipelinedScenario(fp::FP32); }},
             {"FloatDivSqrtFp16ScenarioTest", "FloatDivSqrtTest", "float.div-sqrt.fp16", [] { return divSqrtScenario(fp::FP16); }},
             {"FloatDivSqrtFp32ScenarioTest", "FloatDivSqrtTest", "float.div-sqrt.fp32", [] { return divSqrtScenario(fp::FP32); }},
             {"FloatCompareFp16ScenarioTest", "FloatCompareTest", "float.compare.fp16", [] { return compareScenario(fp::FP16); }},
             {"FloatCompareFp32ScenarioTest", "FloatCompareTest", "float.compare.fp32", [] { return compareScenario(fp::FP32); }},
             {"FloatClassifyFp16ScenarioTest", "FloatClassifyTest", "float.classify.fp16", [] { return classifyScenario(fp::FP16); }},
             {"FloatClassifyFp32ScenarioTest", "FloatClassifyTest", "float.classify.fp32", [] { return classifyScenario(fp::FP32); }},
             {"FloatToIntFp16ScenarioTest", "FloatToIntTest", "float.to-int.fp16", [] { return toIntScenario(fp::FP16); }},
             {"FloatToIntFp32ScenarioTest", "FloatToIntTest", "float.to-int.fp32", [] { return toIntScenario(fp::FP32); }},
             {"IntToFloatFp16ScenarioTest", "IntToFloatTest", "float.from-int.fp16", [] { return fromIntScenario(fp::FP16); }},
             {"IntToFloatFp32ScenarioTest", "IntToFloatTest", "float.from-int.fp32", [] { return fromIntScenario(fp::FP32); }},
             {"FloatExecuteUnitScenarioTest", "FloatExecuteUnitTest", "float.execute-unit.fp32", executeUnitScenario},
             {"DotProductUnit2ScenarioTest", "DotProductUnitTest", "tensor.dot-product.2", [] { return dotScenario(2); }},
             {"DotProductUnit4ScenarioTest", "DotProductUnitTest", "tensor.dot-product.4", [] { return dotScenario(4); }},
             {"DotProductUnitPipelined2ScenarioTest", "TensorCoreTest", "tensor.dot-product-pipelined.2", [] { return pipelinedDotScenario(2); }},
             {"DotProductUnitPipelined4ScenarioTest", "TensorCoreTest", "tensor.dot-product-pipelined.4", [] { return pipelinedDotScenario(4); }},
             {"TensorCore2ScenarioTest", "TensorCoreTest", "tensor.core.2", [] { return tensorScenario(2); }},
             {"TensorCore4ScenarioTest", "TensorCoreTest", "tensor.core.4", [] { return tensorScenario(4); }},
             {"FloatConvertWidenScenarioTest", "FloatConvertTest", "float.convert.fp16-to-fp32", [] { return convertScenario(true); }},
             {"FloatConvertNarrowScenarioTest", "FloatConvertTest", "float.convert.fp32-to-fp16", [] { return convertScenario(false); }}}) {
        // The tensor cores settle many gates per step: a larger event budget.
        const auto make = r.name.find("TensorCore") == std::string::npos ? r.spec : [spec = r.spec] {
            auto s = spec();
            for (auto& scenario : s.scenarios) scenario.limits.max_events_per_action = 50'000'000;
            return s;
        };
        const auto kind = (r.name.find("Pipelined") != std::string::npos || r.name.find("DivSqrt") != std::string::npos ||
                           r.name.find("TensorCore") != std::string::npos || r.name.find("ExecuteUnit") != std::string::npos) ? RegisteredTestKind::Sequential : RegisteredTestKind::TruthTable;
        entries.push_back({r.name, r.logical, kind, {r.contract}, "contract", {"simulation", "float-scenario"},
            [make] { return std::make_unique<circuit::test::ComponentScenarioTest>(make(), "contract", circuit::strictAllStructural()); }, true});
    }
}

} // namespace circuit::floating::test
