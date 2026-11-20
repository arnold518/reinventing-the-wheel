// The GPU's reference simulator (include/gpu/GpuReferenceSimulator.hpp).
//
// 1. Operation meanings: one instruction (or two) per case on 64 lanes of
//    edge and random inputs, against the host (and the float reference
//    include/fp/FloatReference.hpp for FP32).
// 2. Kernels of the kernel list written by hand in machine code: SAXPY with
//    the control bits a translator must produce (the dependency check on),
//    divergence (if/else, a Collatz loop with BRK), a shared-memory
//    reduction with BAR.SYNC, a histogram with shared and global atomics,
//    warp shuffles and ballot, local memory; results against the host.
// 3. Memory details: sizes and sign extension, 64-bit pairs, generic
//    addresses, constants indexed by a register, atomics serialized in lane
//    order.
// 4. The dependency check catches each kind of unprotected access, and other
//    errors are reported.
#include "gpu/GpuReferenceSimulator.hpp"

#include "fp/FloatReference.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <iostream>
#include <random>

using namespace circuit::gpu;
namespace fp = circuit::fp;

namespace {

int failures = 0, checks = 0;

void check(bool ok, const std::string &what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cout << "FAIL: " << what << "\n";
    }
}

std::string hexs(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%08x", v);
    return b;
}

ReferenceOptions unchecked() {
    ReferenceOptions o;
    o.checkDependencies = false;
    return o;
}

uint32_t canonical(uint64_t bits) { return fp::isNaN(fp::FP32, bits) ? CANONICAL_NAN : uint32_t(bits); }
uint32_t ftz(uint32_t b) { return fp::isSubnormal(fp::FP32, b) ? (b & 0x80000000u) : b; }
float F(uint32_t b) { return std::bit_cast<float>(b); }
uint32_t B(float f) { return std::bit_cast<uint32_t>(f); }

// ---- 1. operation meanings ----

std::vector<uint32_t> inputs(std::mt19937 &rng, bool floats) {
    std::vector<uint32_t> v;
    if (floats) {
        for (float f : {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 3.0f, 1e30f, -1e-30f, INFINITY, -INFINITY, NAN, 2.5f, -2.5f, 1e-40f, -1e-40f, 65535.7f})
            v.push_back(B(f));
    } else {
        for (uint32_t x : {0u, 1u, 2u, 31u, 32u, 33u, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0xfffffffeu, 0x10u, 0x100u, 0xdeadbeefu, 7u, 64u, 0x12345678u})
            v.push_back(x);
    }
    while (v.size() < 64) {
        uint32_t x = uint32_t(rng());
        if (floats && rng() % 2) x = B(std::ldexp(float(int32_t(rng() % 2001) - 1000) / 37.0f, int(rng() % 20) - 10));
        if (!floats && rng() % 3 == 0) x %= 64;
        v.push_back(x);
    }
    return v;
}

// a, b, c from three arrays; the case's lines compute R13 (from R10, R11, R12).
void opCase(const std::string &lines, bool floats, const std::function<uint32_t(uint32_t, uint32_t, uint32_t)> &host) {
    static std::mt19937 rng(7);
    const std::string text = R"(
        S2R R0, SR_TID.X
        SHF.L.U32 R0, R0, 0x2, RZ
        IADD3 R1, R0, c[0x0][0x160], RZ
        LDG R10, [R1]
        IADD3 R2, R0, c[0x0][0x164], RZ
        LDG R11, [R2]
        IADD3 R3, R0, c[0x0][0x168], RZ
        LDG R12, [R3]
)" + lines + R"(
        IADD3 R4, R0, c[0x0][0x16c], RZ
        STG [R4], R13
        EXIT
)";
    const auto a = inputs(rng, floats), b = inputs(rng, floats), c = inputs(rng, floats);
    std::vector<uint32_t> bs = b;
    std::shuffle(bs.begin(), bs.end(), rng);
    GlobalMemory mem(1 << 20);
    const uint32_t pa = mem.allocate(256), pb = mem.allocate(256), pc = mem.allocate(256), pd = mem.allocate(256);
    mem.store(pa, a);
    mem.store(pb, bs);
    mem.store(pc, c);
    KernelLaunch L;
    L.block = {64, 1, 1};
    L.param(pa).param(pb).param(pc).param(pd);
    ReferenceOptions o = unchecked();
    o.warpSize = 64;
    try {
        runKernel(assemble(text), L, mem, o);
    } catch (const std::exception &e) {
        check(false, lines + ": " + e.what());
        return;
    }
    const auto d = mem.load<uint32_t>(pd, 64);
    for (unsigned i = 0; i < 64; ++i) {
        const uint32_t want = host(a[i], bs[i], c[i]);
        if (d[i] != want) {
            check(false, lines + ": lane " + std::to_string(i) + " a=" + hexs(a[i]) + " b=" + hexs(bs[i]) + " c=" + hexs(c[i]) +
                             " got " + hexs(d[i]) + " want " + hexs(want));
            return;
        }
    }
}

void operationMeanings() {
    using U = uint32_t;
    opCase("IADD3 R13, R10, -R11, R12", false, [](U a, U b, U c) { return a - b + c; });
    opCase("IADD3 R13, -R10, 0x7, -R12", false, [](U a, U, U c) { return 0u - a + 7u - c; });
    opCase("IMAD R13, R10, R11, R12", false, [](U a, U b, U c) { return a * b + c; });
    opCase("IMAD.HI R13, R10, R11, R12", false, [](U a, U b, U c) { return U((int64_t(int32_t(a)) * int32_t(b)) >> 32) + c; });
    opCase("IMAD.HI.U32 R13, R10, R11, R12", false, [](U a, U b, U c) { return U((uint64_t(a) * b) >> 32) + c; });
    opCase("LEA R13, R10, R11, 0x3", false, [](U a, U b, U) { return (a << 3) + b; });
    opCase("LOP3.LUT R13, R10, R11, R12, 0x96", false, [](U a, U b, U c) { return a ^ b ^ c; });
    opCase("LOP3.LUT R13, R10, R11, R12, 0xe8", false, [](U a, U b, U c) { return (a & b) | (a & c) | (b & c); });
    opCase("LOP3.LUT R13, R10, R11, RZ, 0x3c", false, [](U a, U b, U) { return a ^ b; });
    opCase("SHF.L.U32 R13, R10, R11, RZ", false, [](U a, U b, U) { return std::min(b, 32u) >= 32 ? 0u : a << b; });
    opCase("SHF.R.S32.HI R13, RZ, R11, R10", false, [](U a, U b, U) {
        const U s = std::min(b, 32u);
        return s >= 32 ? (int32_t(a) < 0 ? 0xffffffffu : 0u) : U(int32_t(a) >> s);
    });
    opCase("SHF.R.U32.HI R13, R10, R11, R12", false, [](U a, U b, U c) {
        const U s = std::min(b, 32u);
        return U(((uint64_t(c) << 32 | a) >> s) >> 32);
    });
    opCase("SHF.R.U32 R13, R10, R11, R12", false, [](U a, U b, U c) { return U((uint64_t(c) << 32 | a) >> std::min(b, 32u)); });
    opCase("SHF.L.U64.HI R13, R10, R11, R12", false, [](U a, U b, U c) {
        const U s = std::min(b, 64u);
        return s >= 64 ? 0u : U(((uint64_t(c) << 32 | a) << s) >> 32);
    });
    opCase("ISETP.LT.AND P0, PT, R10, R11, PT\nSEL R13, R12, RZ, P0", false, [](U a, U b, U c) { return int32_t(a) < int32_t(b) ? c : 0u; });
    opCase("ISETP.GE.U32.AND P0, P1, R10, R11, PT\nSEL R13, R12, 0x5, P1", false, [](U a, U b, U c) { return !(a >= b) ? c : 5u; });
    opCase("ISETP.NE.OR P0, PT, R10, R11, P6\nSEL R13, R12, RZ, P0", false, [](U a, U b, U c) { return a != b ? c : 0u; });
    opCase("IMNMX R13, R10, R11, PT", false, [](U a, U b, U) { return U(std::min(int32_t(a), int32_t(b))); });
    opCase("IMNMX.U32 R13, R10, R11, !PT", false, [](U a, U b, U) { return std::max(a, b); });
    opCase("POPC R13, R10", false, [](U a, U, U) { return U(std::popcount(a)); });
    opCase("FLO.U32 R13, R10", false, [](U a, U, U) { return a ? U(31 - std::countl_zero(a)) : 0xffffffffu; });
    opCase("FLO.S32 R13, R10", false, [](U a, U, U) {
        const U x = int32_t(a) < 0 ? ~a : a;
        return x ? U(31 - std::countl_zero(x)) : 0xffffffffu;
    });
    opCase("FLO.U32.SH R13, R10", false, [](U a, U, U) { return a ? U(std::countl_zero(a)) : 0xffffffffu; });
    opCase("PLOP3.LUT P2, P3, PT, PT, PT, 0x0\nISETP.EQ.AND P0, PT, R10, R11, PT\nISETP.LT.U32.AND P1, PT, R10, R12, PT\n"
           "PLOP3.LUT P2, PT, P0, !P1, PT, 0xa8\nSEL R13, R10, RZ, P2",
           false, [](U a, U b, U c) { return (a == b || !(a < c)) ? a : 0u; });
    opCase("MOV R13, c[0x0][0x0]", false, [](U, U, U) { return 64u; });
    opCase("I2F R13, R10", false, [](U a, U, U) { return U(fp::fromInt32(fp::FP32, int32_t(a)).bits); });
    opCase("I2F.U32.RZ R13, R10", false, [](U a, U, U) { return U(fp::fromUint32(fp::FP32, a, fp::Rounding::TowardZero).bits); });
    opCase("I2F.S16 R13, R10", false, [](U a, U, U) { return B(float(int16_t(a))); });
    opCase("F2I.S32.TRUNC R13, R10", true, [](U a, U, U) {
        const float f = F(a);
        if (std::isnan(f)) return 0u;
        const double t = std::trunc(double(f));
        return U(int32_t(std::clamp(t, -2147483648.0, 2147483647.0)));
    });
    opCase("F2I.U8 R13, R10", true, [](U a, U, U) {
        const float f = F(a);
        if (std::isnan(f)) return 0u;
        return U(std::clamp(std::nearbyint(double(f)), 0.0, 255.0));
    });
    opCase("FADD R13, R10, R11", true, [](U a, U b, U) { return canonical(fp::add(fp::FP32, a, b).bits); });
    opCase("FADD R13, -R10, |R11|", true, [](U a, U b, U) { return canonical(fp::add(fp::FP32, a ^ 0x80000000u, b & 0x7fffffffu).bits); });
    opCase("FADD.FTZ R13, R10, R11", true, [](U a, U b, U) { return ftz(canonical(fp::add(fp::FP32, ftz(a), ftz(b)).bits)); });
    opCase("FADD.SAT R13, R10, R11", true, [](U a, U b, U) {
        const float r = F(canonical(fp::add(fp::FP32, a, b).bits));
        return std::isnan(r) || r <= 0 ? 0u : r > 1 ? B(1.0f) : B(r);
    });
    opCase("FMUL.RZ R13, R10, R11", true, [](U a, U b, U) { return canonical(fp::multiply(fp::FP32, a, b, fp::Rounding::TowardZero).bits); });
    opCase("FMUL R13, R10, 0.5", true, [](U a, U, U) { return canonical(fp::multiply(fp::FP32, a, B(0.5f)).bits); });
    opCase("FFMA R13, R10, R11, R12", true, [](U a, U b, U c) { return canonical(fp::fusedMultiplyAdd(fp::FP32, a, b, c).bits); });
    opCase("FFMA.RP R13, -R10, R11, -R12", true,
           [](U a, U b, U c) { return canonical(fp::fusedMultiplyAdd(fp::FP32, a ^ 0x80000000u, b, c ^ 0x80000000u, fp::Rounding::Up).bits); });
    opCase("FMNMX R13, R10, R11, PT", true, [](U a, U b, U) { return canonical(fp::minimum(fp::FP32, a, b).bits); });
    opCase("FMNMX R13, R10, R11, !PT", true, [](U a, U b, U) { return canonical(fp::maximum(fp::FP32, a, b).bits); });
    opCase("FSETP.LTU.AND P0, PT, R10, R11, PT\nSEL R13, R12, RZ, P0", true, [](U a, U b, U c) {
        return (std::isnan(F(a)) || std::isnan(F(b)) || F(a) < F(b)) ? c : 0u;
    });
    opCase("FSETP.GE.AND P0, PT, R10, R11, PT\nFSEL R13, R10, R11, P0", true, [](U a, U b, U) { return F(a) >= F(b) ? a : b; });
    opCase("MUFU.RCP R13, R10", true, [](U a, U, U) { return canonical(fp::divide(fp::FP32, B(1.0f), a).bits); });
    opCase("FDIV R13, R10, R11", true, [](U a, U b, U) { return canonical(fp::divide(fp::FP32, a, b).bits); });
    opCase("FSQRT R13, R10", true, [](U a, U, U) { return canonical(fp::squareRoot(fp::FP32, a).bits); });
}

// ---- 2. kernels ----

struct Run {
    RunStats stats;
    std::string error;
};

Run run(const std::string &text, const KernelLaunch &launch, GlobalMemory &mem, const ReferenceOptions &o) {
    Run r;
    try {
        r.stats = runKernel(assemble(text), launch, mem, o);
    } catch (const std::exception &e) {
        r.error = e.what();
    }
    return r;
}

const char *SAXPY = R"(
        MOV R1, c[0x0][0x28] ;
        [B------:R-:W0:-:S01] S2R R0, SR_CTAID.X ;
        [B------:R-:W1:-:S01] S2R R3, SR_TID.X ;
        [B01----:R-:W-:-:S05] IMAD R0, R0, c[0x0][0x0], R3 ;
        [B------:R-:W-:-:S04] ISETP.GE.AND P0, PT, R0, c[0x0][0x16c], PT ;
        @P0 EXIT ;
        [B------:R-:W2:-:S01] LEA R2, R0, c[0x0][0x164], 0x2 ;
        [B------:R-:W3:-:S01] LEA R4, R0, c[0x0][0x168], 0x2 ;
        [B--23--:R-:W2:-:S01] LDG R2, [R2] ;
        [B------:R-:W3:-:S01] LDG R5, [R4] ;
        [B--23--:R-:W-:-:S04] FFMA R5, R2, c[0x0][0x160], R5 ;
        STG [R4], R5 ;
        EXIT ;
)";

void saxpy() {
    const int n = 1000;
    GlobalMemory mem(1 << 20);
    std::vector<float> x(n), y(n);
    for (int i = 0; i < n; ++i) {
        x[i] = float(i) * 0.25f - 7.0f;
        y[i] = 1.0f / float(i + 1);
    }
    const uint32_t px = mem.allocate(4 * n), py = mem.allocate(4 * n);
    mem.store(px, x);
    mem.store(py, y);
    KernelLaunch L;
    L.grid = {4, 1, 1};
    L.block = {256, 1, 1};
    const float a = 2.5f;
    L.param(a).param(px).param(py).param(int32_t(n));
    const Run r = run(SAXPY, L, mem, ReferenceOptions{});
    check(r.error.empty(), "SAXPY with the dependency check: " + r.error);
    const auto out = mem.load<float>(py, n);
    for (int i = 0; i < n; ++i)
        if (B(out[i]) != uint32_t(fp::fusedMultiplyAdd(fp::FP32, B(x[i]), B(a), B(y[i])).bits)) {
            check(false, "SAXPY element " + std::to_string(i));
            break;
        }
    check(r.stats.blocks == 4 && r.stats.warps == 32, "SAXPY: 4 blocks of 8 warps");
    // The retirement trace: one record per issued warp instruction; the
    // FFMA records hold every executing lane's result.
    {
        GlobalMemory m2(1 << 20);
        const uint32_t qx = m2.allocate(4 * n), qy = m2.allocate(4 * n);
        m2.store(qx, x);
        m2.store(qy, y);
        KernelLaunch L2 = L;
        L2.params.clear();
        L2.param(a).param(qx).param(qy).param(int32_t(n));
        ReferenceOptions o;
        uint64_t records = 0, ffmaLanes = 0;
        bool valuesOk = true;
        o.onRetire = [&](const Retirement &rt) {
            ++records;
            if (rt.op == Op::FFMA) {
                ffmaLanes += std::popcount(rt.exec);
                valuesOk = valuesOk && rt.registers.size() == 1 && rt.values.size() == size_t(std::popcount(rt.exec));
                unsigned k = 0;
                for (unsigned l = 0; l < 32 && valuesOk; ++l)
                    if (rt.exec >> l & 1) {
                        const uint32_t i = (rt.block[0] * 256) + rt.warp * 32 + l;
                        valuesOk = rt.values[k++] == uint32_t(fp::fusedMultiplyAdd(fp::FP32, B(x[i]), B(a), B(y[i])).bits);
                    }
            }
        };
        runKernel(assemble(SAXPY), L2, m2, o);
        check(records == r.stats.warpInstructions, "trace: one record per warp instruction");
        check(ffmaLanes == 1000 && valuesOk, "trace: FFMA results per lane");
    }
    // Threads in range execute 12 instructions (their guarded EXIT does not
    // count); the last 24 threads exit after six.
    check(r.stats.threadInstructions == 1000ull * 12 + 24 * 6, "SAXPY thread instructions: " + std::to_string(r.stats.threadInstructions));
}

const char *COLLATZ = R"(
        S2R R0, SR_TID.X
        LEA R2, R0, c[0x0][0x160], 0x2
        LDG R3, [R2]
        MOV R4, RZ
        PBK done
loop:   ISETP.LE.AND P0, PT, R3, 0x1, PT
   @P0  BRK
        LOP3.LUT R5, R3, 0x1, RZ, 0xc0
        ISETP.NE.AND P1, PT, R5, RZ, PT
        SSY next
   @P1  BRA odd
        SHF.R.S32.HI R3, RZ, 0x1, R3
        SYNC
odd:    LEA R3, R3, R3, 0x1
        IADD3 R3, R3, 0x1, RZ
        SYNC
next:   IADD3 R4, R4, 0x1, RZ
        BRA loop
done:   STG [R2], R4
        EXIT
)";

void divergence() {
    // if/else (the reference page's Pascal listing, made a kernel).
    {
        const std::string text = R"(
        S2R R0, SR_TID.X
        LEA R4, R0, c[0x0][0x160], 0x2
        LDG R2, [R4]
        LOP3.LUT R5, R2, 0x1, RZ, 0xc0
        ISETP.NE.AND P0, PT, R5, RZ, PT
        SSY L_join
  @P0   BRA L_odd
        SHF.R.S32.HI R2, RZ, 0x1, R2
        SYNC
L_odd:  LEA R2, R2, R2, 0x1
        IADD3 R2, R2, 0x1, RZ
        SYNC
L_join: STG [R4], R2
        EXIT
)";
        GlobalMemory mem(1 << 16);
        std::vector<int32_t> v(40);
        for (int i = 0; i < 40; ++i) v[i] = i * 7 - 50;
        const uint32_t p = mem.allocate(160);
        mem.store(p, v);
        KernelLaunch L;
        L.block = {40, 1, 1};
        L.param(p);
        const Run r = run(text, L, mem, unchecked());
        check(r.error.empty(), "if/else: " + r.error);
        const auto out = mem.load<int32_t>(p, 40);
        for (int i = 0; i < 40; ++i) check(out[i] == ((v[i] & 1) ? 3 * v[i] + 1 : v[i] >> 1), "if/else element " + std::to_string(i));
    }
    // A loop of different trip counts per thread, with BRK.
    for (unsigned ws : {32u, 8u}) {
        GlobalMemory mem(1 << 16);
        std::vector<int32_t> v(45);
        for (int i = 0; i < 45; ++i) v[i] = i == 44 ? 77031 : i + 1; // 77031: 350 steps, peak below 2^31
        const uint32_t p = mem.allocate(4 * 45);
        mem.store(p, v);
        KernelLaunch L;
        L.block = {45, 1, 1};
        L.param(p);
        ReferenceOptions o = unchecked();
        o.warpSize = ws;
        const Run r = run(COLLATZ, L, mem, o);
        check(r.error.empty(), "Collatz: " + r.error);
        const auto out = mem.load<int32_t>(p, 45);
        for (int i = 0; i < 45; ++i) {
            int64_t x = v[i];
            int steps = 0;
            while (x > 1) {
                x = (x & 1) ? 3 * x + 1 : x >> 1;
                ++steps;
            }
            if (out[i] != steps) {
                check(false, "Collatz warp size " + std::to_string(ws) + " element " + std::to_string(i) + ": got " +
                                 std::to_string(out[i]) + " want " + std::to_string(steps));
                break;
            }
        }
    }
}

void reduction() {
    const std::string text = R"(
        S2R R0, SR_TID.X
        S2R R1, SR_CTAID.X
        IMAD R2, R1, c[0x0][0x0], R0
        ISETP.LT.AND P0, PT, R2, c[0x0][0x168], PT
        LEA R3, R2, c[0x0][0x160], 0x2
        MOV R4, RZ
   @P0  LDG R4, [R3]
        SHF.L.U32 R5, R0, 0x2, RZ
        STS [R5], R4
        BAR.SYNC 0x0
        MOV R6, c[0x0][0x0]
        SHF.R.U32 R6, R6, 0x1, RZ
loop:   ISETP.EQ.AND P1, PT, R6, RZ, PT
   @P1  BRA after
        ISETP.LT.U32.AND P2, PT, R0, R6, PT
        SSY join
  @!P2  BRA skip
        LEA R7, R6, R5, 0x2
        LDS R8, [R7]
        LDS R9, [R5]
        FADD R9, R9, R8
        STS [R5], R9
        SYNC
skip:   SYNC
join:   BAR.SYNC 0x0
        SHF.R.U32 R6, R6, 0x1, RZ
        BRA loop
after:  ISETP.NE.AND P3, PT, R0, RZ, PT
   @P3  EXIT
        LDS R10, [RZ]
        LEA R11, R1, c[0x0][0x164], 0x2
        STG [R11], R10
        EXIT
)";
    const int n = 1000, blocks = 4;
    GlobalMemory mem(1 << 20);
    std::vector<float> x(n);
    for (int i = 0; i < n; ++i) x[i] = std::sin(float(i)) * 3.0f;
    const uint32_t px = mem.allocate(4 * n), pp = mem.allocate(4 * blocks);
    mem.store(px, x);
    KernelLaunch L;
    L.grid = {blocks, 1, 1};
    L.block = {256, 1, 1};
    L.sharedBytes = 1024;
    L.param(px).param(pp).param(int32_t(n));
    const Run r = run(text, L, mem, unchecked());
    check(r.error.empty(), "reduction: " + r.error);
    const auto part = mem.load<uint32_t>(pp, blocks);
    for (int b = 0; b < blocks; ++b) {
        std::vector<uint32_t> s(256);
        for (int t = 0; t < 256; ++t) s[t] = b * 256 + t < n ? B(x[b * 256 + t]) : 0u;
        for (int stride = 128; stride > 0; stride >>= 1)
            for (int t = 0; t < stride; ++t) s[t] = canonical(fp::add(fp::FP32, s[t], s[t + stride]).bits);
        check(part[b] == s[0], "reduction block " + std::to_string(b) + ": got " + hexs(part[b]) + " want " + hexs(s[0]));
    }
}

void histogram() {
    const std::string text = R"(
        S2R R0, SR_TID.X
        S2R R1, SR_CTAID.X
        SHF.L.U32 R2, R0, 0x2, RZ
        STS [R2], RZ
        BAR.SYNC 0x0
        IMAD R3, R1, c[0x0][0x0], R0
        MOV R7, c[0x0][0xc]
        IMAD R7, R7, c[0x0][0x0], RZ
        MOV R6, 0x1
        PBK done
loop:   ISETP.GE.AND P0, PT, R3, c[0x0][0x164], PT
   @P0  BRK
        IADD3 R4, R3, c[0x0][0x160], RZ
        LDG.U8 R5, [R4]
        SHF.L.U32 R5, R5, 0x2, RZ
        ATOMS.ADD.U32 RZ, [R5], R6
        IADD3 R3, R3, R7, RZ
        BRA loop
done:   BAR.SYNC 0x0
        LDS R8, [R2]
        ISETP.EQ.AND P1, PT, R8, RZ, PT
   @P1  EXIT
        LEA R9, R0, c[0x0][0x168], 0x2
        RED.ADD.U32 [R9], R8
        EXIT
)";
    const int n = 5000;
    GlobalMemory mem(1 << 20);
    std::vector<uint8_t> data(n);
    std::mt19937 rng(3);
    for (auto &d : data) d = uint8_t(rng() % 7 == 0 ? 200 : rng() % 256);
    const uint32_t pd = mem.allocate(n), pb = mem.allocate(1024);
    mem.store(pd, data);
    KernelLaunch L;
    L.grid = {3, 1, 1};
    L.block = {256, 1, 1};
    L.sharedBytes = 1024;
    L.param(pd).param(int32_t(n)).param(pb);
    const Run r = run(text, L, mem, unchecked());
    check(r.error.empty(), "histogram: " + r.error);
    std::vector<uint32_t> want(256, 0);
    for (auto d : data) ++want[d];
    check(mem.load<uint32_t>(pb, 256) == want, "histogram bins");
}

void warpOps() {
    const std::string text = R"(
        S2R R0, SR_TID.X
        S2R R1, SR_CTAID.X
        IMAD R2, R1, c[0x0][0x0], R0
        LEA R3, R2, c[0x0][0x160], 0x2
        LDG R4, [R3]
        FSETP.GT.AND P0, PT, R4, RZ, PT
        VOTE.ANY R5, PT, P0
        SHFL.DOWN PT, R6, R4, 0x10, 0x1f
        FADD R4, R4, R6
        SHFL.DOWN PT, R6, R4, 0x8, 0x1f
        FADD R4, R4, R6
        SHFL.DOWN PT, R6, R4, 0x4, 0x1f
        FADD R4, R4, R6
        SHFL.DOWN PT, R6, R4, 0x2, 0x1f
        FADD R4, R4, R6
        SHFL.DOWN PT, R6, R4, 0x1, 0x1f
        FADD R4, R4, R6
        S2R R7, SR_LANEID
        ISETP.NE.AND P1, PT, R7, RZ, PT
   @P1  EXIT
        SHF.R.U32 R8, R2, 0x5, RZ
        LEA R9, R8, c[0x0][0x164], 0x2
        STG [R9], R4
        POPC R10, R5
        LEA R11, R8, c[0x0][0x168], 0x2
        STG [R11], R10
        EXIT
)";
    const int n = 128, warps = n / 32;
    GlobalMemory mem(1 << 16);
    std::vector<float> x(n);
    for (int i = 0; i < n; ++i) x[i] = float((i * 37) % 23) - 11.0f + 0.125f * float(i % 5);
    const uint32_t px = mem.allocate(4 * n), ps = mem.allocate(4 * warps), pc = mem.allocate(4 * warps);
    mem.store(px, x);
    KernelLaunch L;
    L.grid = {2, 1, 1};
    L.block = {64, 1, 1};
    L.param(px).param(ps).param(pc);
    const Run r = run(text, L, mem, unchecked());
    check(r.error.empty(), "warp shuffle and ballot: " + r.error);
    const auto sums = mem.load<uint32_t>(ps, warps);
    const auto counts = mem.load<int32_t>(pc, warps);
    for (int w = 0; w < warps; ++w) {
        std::vector<uint32_t> v(32);
        int positive = 0;
        for (int l = 0; l < 32; ++l) {
            v[l] = B(x[w * 32 + l]);
            positive += x[w * 32 + l] > 0;
        }
        for (int off = 16; off > 0; off >>= 1) {
            std::vector<uint32_t> nv = v;
            for (int l = 0; l < 32; ++l) nv[l] = canonical(fp::add(fp::FP32, v[l], l + off < 32 ? v[l + off] : v[l]).bits);
            v = nv;
        }
        check(sums[w] == v[0], "warp sum " + std::to_string(w));
        check(counts[w] == positive, "ballot count " + std::to_string(w));
    }
}

void localMemory() {
    // Each thread writes tid*k into local[k] (k = 0..4) below the stack
    // pointer, then reads them back in reverse with a run-time index.
    const std::string text = R"(
        MOV R1, c[0x0][0x28]
        IADD3 R1, R1, -0x14, RZ
        S2R R0, SR_TID.X
        MOV R2, RZ
store:  ISETP.GE.AND P0, PT, R2, 0x5, PT
   @P0  BRA stored
        IMAD R3, R0, R2, RZ
        LEA R4, R2, R1, 0x2
        STL [R4], R3
        IADD3 R2, R2, 0x1, RZ
        BRA store
stored: MOV R5, RZ
        MOV R2, 0x4
read:   ISETP.LT.AND P1, PT, R2, RZ, PT
   @P1  BRA out
        LEA R4, R2, R1, 0x2
        LDL R3, [R4]
        IMAD R5, R5, 0xa, R3
        IADD3 R2, R2, -0x1, RZ
        BRA read
out:    LEA R6, R0, c[0x0][0x160], 0x2
        STG [R6], R5
        EXIT
)";
    GlobalMemory mem(1 << 16);
    const uint32_t p = mem.allocate(4 * 32);
    KernelLaunch L;
    L.block = {32, 1, 1};
    L.localBytesPerThread = 64;
    L.param(p);
    const Run r = run(text, L, mem, unchecked());
    check(r.error.empty(), "local memory: " + r.error);
    const auto out = mem.load<int32_t>(p, 32);
    for (int t = 0; t < 32; ++t) {
        int32_t want = 0;
        for (int k = 4; k >= 0; --k) want = want * 10 + t * k;
        check(out[t] == want, "local memory thread " + std::to_string(t));
    }
}


// ---- 2b. the Volta-style binary: per-thread program counters ----

ReferenceOptions voltaUnchecked(unsigned warpSize = 32) {
    ReferenceOptions o = unchecked();
    o.binary = Binary::Volta;
    o.warpSize = warpSize;
    return o;
}

const char *COLLATZ_VOLTA = R"(
        S2R R0, SR_TID.X
        LEA R2, R0, c[0x0][0x160], 0x2
        LDG R3, [R2]
        MOV R4, RZ
        BSSY B0, done
loop:   ISETP.LE.AND P0, PT, R3, 0x1, PT
   @P0  BRA done
        LOP3.LUT R5, R3, 0x1, RZ, 0xc0
        ISETP.NE.AND P1, PT, R5, RZ, PT
        BSSY B1, next
   @P1  BRA odd
        SHF.R.S32.HI R3, RZ, 0x1, R3
        BRA next
odd:    LEA R3, R3, R3, 0x1
        IADD3 R3, R3, 0x1, RZ
next:   BSYNC B1
        IADD3 R4, R4, 0x1, RZ
        BRA loop
done:   BSYNC B0
        STG [R2], R4
        EXIT
)";

void voltaReconvergence() {
    {
        const std::string text = R"(
        S2R R0, SR_TID.X
        LEA R4, R0, c[0x0][0x160], 0x2
        LDG R2, [R4]
        LOP3.LUT R5, R2, 0x1, RZ, 0xc0
        ISETP.NE.AND P0, PT, R5, RZ, PT
        BSSY B0, L_join
  @P0   BRA L_odd
        SHF.R.S32.HI R2, RZ, 0x1, R2
        BRA L_join
L_odd:  LEA R2, R2, R2, 0x1
        IADD3 R2, R2, 0x1, RZ
L_join: BSYNC B0
        STG [R4], R2
        EXIT
)";
        GlobalMemory mem(1 << 16);
        std::vector<int32_t> v(40);
        for (int i = 0; i < 40; ++i) v[i] = i * 7 - 50;
        const uint32_t p = mem.allocate(160);
        mem.store(p, v);
        KernelLaunch L;
        L.block = {40, 1, 1};
        L.param(p);
        const Run r = run(text, L, mem, voltaUnchecked());
        check(r.error.empty(), "Volta if/else: " + r.error);
        const auto out = mem.load<int32_t>(p, 40);
        for (int i = 0; i < 40; ++i) check(out[i] == ((v[i] & 1) ? 3 * v[i] + 1 : v[i] >> 1), "Volta if/else element " + std::to_string(i));
        // Both paths ran and met again: the thread instructions count both.
        check(r.stats.threadInstructions > 40u * 9, "Volta if/else ran both paths");
    }
    for (unsigned ws : {32u, 8u}) {
        GlobalMemory mem(1 << 16);
        std::vector<int32_t> v(45);
        for (int i = 0; i < 45; ++i) v[i] = i == 44 ? 77031 : i + 1;
        const uint32_t p = mem.allocate(4 * 45);
        mem.store(p, v);
        KernelLaunch L;
        L.block = {45, 1, 1};
        L.param(p);
        const Run r = run(COLLATZ_VOLTA, L, mem, voltaUnchecked(ws));
        check(r.error.empty(), "Volta Collatz: " + r.error);
        const auto out = mem.load<int32_t>(p, 45);
        for (int i = 0; i < 45; ++i) {
            int64_t x = v[i];
            int steps = 0;
            while (x > 1) {
                x = (x & 1) ? 3 * x + 1 : x >> 1;
                ++steps;
            }
            if (out[i] != steps) {
                check(false, "Volta Collatz warp size " + std::to_string(ws) + " element " + std::to_string(i));
                break;
            }
        }
    }
    // BAR.SYNC across warps, and WARPSYNC before warp-wide operations.
    {
        const std::string text = R"(
        S2R R0, SR_TID.X
        SHF.L.U32 R5, R0, 0x2, RZ
        STS [R5], R0
        BAR.SYNC 0x0
        LOP3.LUT R6, R0, 0x3f, RZ, 0xc0
        IADD3 R6, -R6, 0x3f, RZ
        SHF.L.U32 R6, R6, 0x2, RZ
        LDS R7, [R6]
        WARPSYNC 0xffffffff
        SHFL.BFLY PT, R8, R7, 0x1, 0x1f
        WARPSYNC 0xffffffff
        ISETP.GT.U32.AND P0, PT, R8, 0x1f, PT
        VOTE.ANY R9, PT, P0
        LEA R10, R0, c[0x0][0x160], 0x2
        STG [R10], R8
        LEA R11, R0, c[0x0][0x164], 0x2
        STG [R11], R9
        EXIT
)";
        GlobalMemory mem(1 << 16);
        const uint32_t p = mem.allocate(256), q = mem.allocate(256);
        KernelLaunch L;
        L.block = {64, 1, 1};
        L.sharedBytes = 256;
        L.param(p).param(q);
        const Run r = run(text, L, mem, voltaUnchecked());
        check(r.error.empty(), "Volta BAR and WARPSYNC: " + r.error);
        const auto a = mem.load<uint32_t>(p, 64), b = mem.load<uint32_t>(q, 64);
        for (uint32_t t = 0; t < 64; ++t) {
            const uint32_t want = 63 - (t ^ 1); // the partner lane's value, read across the barrier
            check(a[t] == want, "Volta BAR then shuffle, thread " + std::to_string(t));
            check(b[t] == (t < 32 ? 0xffffffffu : 0u), "Volta ballot, thread " + std::to_string(t));
        }
    }
    // A deadlock: half the lanes wait at B1 for the other half, which wait at B0 for the first.
    {
        GlobalMemory mem(1 << 16);
        KernelLaunch L;
        L.block = {32, 1, 1};
        const Run r = run(R"(
        S2R R0, SR_LANEID
        ISETP.LT.AND P0, PT, R0, 0x10, PT
        BSSY B0, x
        BSSY B1, y
   @P0  BRA a
        BSYNC B1
y:      EXIT
a:      BSYNC B0
x:      EXIT
)", L, mem, voltaUnchecked());
        check(r.error.find("deadlock") != std::string::npos, "Volta deadlock reported: " + r.error);
    }
}

// ---- 3. memory details ----

void memoryDetails() {
    const std::string text = R"(
        S2R R0, SR_LANEID
        MOV R20, c[0x0][0x160]
        LDG.S8 R2, [R20]
        LDG.U8 R3, [R20]
        LDG.S16 R4, [R20+0x2]
        LDG.64 R6, [R20+0x8]
        STG.64 [R20+0x10], R6
        STG.U16 [R20+0x18], R4
        MOV R8, 0xff000000
        ST [R8+0x4], R4
        LD R9, [R8+0x4]
        SHF.L.U32 R22, R0, 0x2, RZ
        LDC R10, c[0x0][R22+0x160]
        S2R R11, SR_TID.Y
        LEA R12, R0, R20, 0x2
        ISETP.NE.AND P0, PT, R0, RZ, PT
        SSY atomics
   @P0  BRA others
        STG [R20+0x20], R2
        STG [R20+0x24], R3
        STG [R20+0x28], R4
        STG [R20+0x2c], R9
        STG [R20+0x30], R11
        SYNC
others: SYNC
atomics: MOV R13, 0xa
        ATOMG.INC.U32 R14, [R20+0x40], R13
        STG [R12+0x100], R14
        MOV R15, R0
        ATOMG.MAX.S32 RZ, [R20+0x44], R15
        IADD3 R16, R0, -0x10, RZ
        ATOMG.MIN.S32 RZ, [R20+0x48], R16
        MOV R18, R0
        IADD3 R19, R0, 0x1, RZ
        ATOMG.CAS.U32 R21, [R20+0x4c], R18
        STG [R12+0x200], R21
        STG [R12+0x300], R10
        EXIT
)";
    GlobalMemory mem(1 << 16);
    const uint32_t p = mem.allocate(0x400);
    std::vector<uint8_t> init(0x50, 0);
    init[0] = 0x9c;               // -100 as S8, 156 as U8
    init[2] = 0x34;
    init[3] = 0x92;               // 0x9234 as S16
    for (int i = 0; i < 8; ++i) init[8 + i] = uint8_t(0x11 * (i + 1));
    mem.write(p, init.data(), init.size());
    KernelLaunch L;
    L.block = {32, 1, 1};
    L.sharedBytes = 16;
    L.param(p);
    for (int i = 1; i < 32; ++i) L.param(uint32_t(1000 + i)); // c[0x0][0x160 + 4i] for LDC
    const Run r = run(text, L, mem, unchecked());
    check(r.error.empty(), "memory details: " + r.error);
    auto w = [&](uint32_t off) { return mem.load<uint32_t>(p + off, 1)[0]; };
    check(int32_t(w(0x20)) == -100, "LDG.S8 sign-extends");
    check(w(0x24) == 156, "LDG.U8 zero-extends");
    check(int32_t(w(0x28)) == int32_t(int16_t(0x9234)), "LDG.S16 sign-extends");
    check(mem.load<uint64_t>(p + 0x10, 1)[0] == mem.load<uint64_t>(p + 0x8, 1)[0], "LDG.64 / STG.64 register pairs");
    check((w(0x18) & 0xffff) == 0x9234 && (w(0x18) >> 16) == 0, "STG.U16 writes two bytes");
    check(w(0x2c) == w(0x28), "generic ST/LD through the shared window");
    check(w(0x30) == 0, "SR_TID.Y");
    for (uint32_t l = 0; l < 32; ++l) {
        check(w(0x100 + 4 * l) == l % 11, "ATOMG.INC returns in lane order, lane " + std::to_string(l));
        check(w(0x300 + 4 * l) == (l == 0 ? p : 1000 + l), "LDC indexed by a register, lane " + std::to_string(l));
    }
    check(w(0x40) == 32 % 11, "ATOMG.INC wraps at its operand");
    check(w(0x44) == 31, "ATOMG.MAX.S32");
    check(int32_t(w(0x48)) == -16, "ATOMG.MIN.S32");
    // CAS compares with R18 (the lane) and writes R19 (lane + 1): in lane
    // order every lane finds its own number, so each succeeds.
    for (uint32_t l = 0; l < 32; ++l) check(w(0x200 + 4 * l) == l, "ATOMG.CAS old value in lane order, lane " + std::to_string(l));
    check(w(0x4c) == 32, "ATOMG.CAS final value");
}

// ---- 4. the dependency check and other errors ----

void expectError(const std::string &text, const std::string &needle, const std::string &what, ReferenceOptions o = {}) {
    GlobalMemory mem(1 << 16);
    const uint32_t p = mem.allocate(256);
    KernelLaunch L;
    L.block = {32, 1, 1};
    L.sharedBytes = 64;
    L.param(p);
    const Run r = run(text, L, mem, o);
    check(!r.error.empty() && r.error.find(needle) != std::string::npos,
          what + ": expected an error with '" + needle + "', got '" + r.error + "'");
}

void errors() {
    expectError("[B------:R-:W-:-:S02] FADD R1, R2, R3\nFADD R4, R1, R1\nEXIT", "too few stall cycles", "a fixed-latency result read too early");
    {
        GlobalMemory mem(1 << 16);
        KernelLaunch L;
        const Run r = run("[B------:R-:W-:-:S04] FADD R1, R2, R3\nFADD R4, R1, R1\nEXIT", L, mem, ReferenceOptions{});
        check(r.error.empty(), "four stall cycles cover FADD's latency: " + r.error);
    }
    expectError("MOV R2, c[0x0][0x160]\n[B------:R-:W-:-:S04] NOP\n[B------:R-:W0:-:S01] LDG R1, [R2]\nFADD R4, R1, R1\nEXIT",
                "without waiting on its barrier", "a load's result read without waiting");
    expectError("MOV R2, c[0x0][0x160]\n[B------:R-:W-:-:S04] NOP\nLDG R1, [R2]\nEXIT", "needs a write barrier", "a load without a write barrier");
    expectError("MOV R2, c[0x0][0x160]\n[B------:R-:W-:-:S04] NOP\n[B------:R-:W0:-:S01] LDG R1, [R2]\nMOV R1, RZ\nEXIT",
                "outstanding", "a write over an outstanding load");
    expectError("MOV R2, c[0x0][0x160]\n[B------:R-:W-:-:S04] NOP\n[B------:R0:W-:-:S01] STG [R2], R5\nMOV R5, RZ\nEXIT",
                "still reading", "a write over a register a store still reads");
    expectError("FADD R1, R2, R3", "outside the program", "running past the end", []{ auto o = ReferenceOptions{}; o.checkDependencies = false; return o; }());
    expectError("SYNC\nEXIT", "without a matching SSY", "SYNC with an empty stack", unchecked());
    expectError("BRK\nEXIT", "without a PBK", "BRK with no PBK", unchecked());
    expectError("BSSY B0, x\nx: EXIT", "Volta-style binary", "a Volta instruction in a Pascal run", unchecked());
    expectError("SSY x\nx: EXIT", "Pascal-style binary", "a Pascal instruction in a Volta run", [] {
        auto o = unchecked();
        o.binary = Binary::Volta;
        return o;
    }());
    expectError("MOV R2, c[0x0][0x160]\nLDG R1, [R2+0x2]\nEXIT", "misaligned", "a misaligned load", unchecked());
    expectError("MOV R2, 0x10000\nLDG R1, [R2]\nEXIT", "outside GPU memory", "a load outside memory", unchecked());
    expectError("LDS R1, [0x40]\nEXIT", "outside the block's shared memory", "a shared load outside the block's memory", unchecked());
    expectError("LDG.64 R1, [RZ]\nEXIT", "not aligned", "a 64-bit value in an odd register", unchecked());
    expectError("S2R R0, SR_LANEID\nISETP.LT.AND P0, PT, R0, 0x4, PT\n@P0 BAR.SYNC 0x0\nEXIT", "only some", "BAR.SYNC in divergent code",
                unchecked());
    expectError("x: BRA x", "instruction limit", "an endless loop", [] {
        auto o = unchecked();
        o.maxWarpInstructions = 1000;
        return o;
    }());
}

} // namespace

int main() {
    operationMeanings();
    saxpy();
    divergence();
    reduction();
    histogram();
    warpOps();
    localMemory();
    voltaReconvergence();
    memoryDetails();
    errors();
    if (failures) {
        std::cout << failures << " failure(s)\nGpuReferenceSimulatorTest failed\n";
        return 1;
    }
    std::cout << checks << " checks; 45 operation cases on 64 lanes, 7 kernels (and 4 in the Volta-style binary), memory details, 16 error cases.\n"
              << "GpuReferenceSimulatorTest passed\n";
    return 0;
}
