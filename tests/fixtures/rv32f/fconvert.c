// Conversions between float and integer in all five rounding modes, given
// statically in the instruction and dynamically through frm, including the
// saturating cases (out of range, infinities, NaN) and integer-to-float
// rounding of large values. Returns the number of failed self-checks.
#include <stdint.h>

#define N 12
volatile uint32_t pattern[N] = {
    0x3fc00000u,  // 1.5
    0xbfc00000u,  // -1.5
    0x40200000u,  // 2.5
    0xc0200000u,  // -2.5
    0x3f000001u,  // just above 0.5
    0x4effffffu,  // 2147483520 (below 2^31)
    0x4f000000u,  // 2^31: too large for int32
    0xcf000000u,  // -2^31: exactly int32's minimum
    0x7f800000u,  // +inf
    0xff800000u,  // -inf
    0x7fc00000u,  // NaN
    0x5f800000u,  // 2^64
};
volatile int32_t ints[6] = {16777217, -16777217, 2147483647, (int32_t)0x80000000u, 123456789, -7};
volatile uint32_t out[160];

static inline float from_bits(uint32_t u) { union { uint32_t u; float f; } v = {u}; return v.f; }
static inline uint32_t to_bits(float f) {
    uint32_t r;
    __asm__ volatile("fmv.x.w %0, %1" : "=r"(r) : "f"(f));
    return r;
}
static inline void set_frm(uint32_t m) { __asm__ volatile("csrw frm, %0" : : "r"(m) : "memory"); }
static inline uint32_t flags_and_clear(void) {
    uint32_t r;
    __asm__ volatile("csrrw %0, fflags, zero" : "=r"(r) : : "memory");
    return r;
}

#define CVT(kind, mode, x) ({ int32_t r_; __asm__ volatile("fcvt." kind ".s %0, %1, " mode : "=r"(r_) : "f"(x)); r_; })

int main(void) {
    int bad = 0, k = 0;
    flags_and_clear();
    for (int i = 0; i < N; ++i) {
        const float x = from_bits(pattern[i]);
        out[k++] = (uint32_t)CVT("w", "rne", x);
        out[k++] = (uint32_t)CVT("w", "rtz", x);
        out[k++] = (uint32_t)CVT("w", "rdn", x);
        out[k++] = (uint32_t)CVT("w", "rup", x);
        out[k++] = (uint32_t)CVT("w", "rmm", x);
        out[k++] = (uint32_t)CVT("wu", "rtz", x);
        out[k++] = flags_and_clear();
    }
    // Spot checks against RISC-V's rules.
    if (out[0 * 7 + 0] != 2u || out[2 * 7 + 0] != 2u || out[2 * 7 + 4] != 3u) ++bad;    // ties: even, away
    if (out[1 * 7 + 2] != (uint32_t)-2 || out[1 * 7 + 3] != (uint32_t)-1) ++bad;          // -1.5 down, up
    if (out[6 * 7 + 0] != 0x7fffffffu || out[7 * 7 + 0] != 0x80000000u) ++bad;            // saturate; exact minimum
    if (out[9 * 7 + 0] != 0x80000000u || out[10 * 7 + 0] != 0x7fffffffu) ++bad;           // -inf, NaN
    if (out[1 * 7 + 5] != 0u || out[6 * 7 + 6] != 0x10u) ++bad;                           // negative to unsigned; invalid
    // Integer to float with the dynamic rounding mode.
    for (uint32_t mode = 0; mode < 5; ++mode) {
        set_frm(mode);
        for (int i = 0; i < 6; ++i) {
            float f;
            __asm__ volatile("fcvt.s.w %0, %1, dyn" : "=f"(f) : "r"(ints[i]));
            out[k++] = to_bits(f);
            __asm__ volatile("fcvt.s.wu %0, %1, dyn" : "=f"(f) : "r"(ints[i]));
            out[k++] = to_bits(f);
        }
        out[k++] = flags_and_clear();
    }
    set_frm(0);
    // 16777217 is not representable: nearest-even gives 2^24, up gives 2^24 + 2.
    if (out[7 * 12 + 0] != 0x4b800000u || out[7 * 12 + 3 * 13 + 0] != 0x4b800001u) ++bad;
    // Plain C conversions (rtz from float, rne to float).
    out[k++] = (uint32_t)(int32_t)from_bits(0xc0600000u);   // -3.5 -> -3
    out[k++] = to_bits((float)ints[4]);
    if (out[k - 2] != (uint32_t)-3) ++bad;
    return bad;
}
