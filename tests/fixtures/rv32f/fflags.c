// The five exception flags and the rounding modes: each operation that
// raises one flag is checked alone (fflags read and cleared after it), the
// flags accumulate when not cleared, fcsr reads back frm and fflags
// together, and 1/3 rounded up and down differ by one unit in the last
// place. Returns the number of failed self-checks.
#include <stdint.h>

volatile float big = 3e38f, tiny = 1e-30f, one = 1.0f, two = 2.0f, three = 3.0f, zero = 0.0f, minus = -4.0f;
volatile float inf = __builtin_inff();
volatile float num[4] = {2.0f, 1e-38f, 7.0f, 1e30f}, den[4] = {3.0f, 3.0f, -0.5f, 1e-10f};
volatile uint32_t out[64];

enum { NX = 1, UF = 2, OF = 4, DZ = 8, NV = 16 };
static inline uint32_t to_bits(float f) {
    uint32_t r;
    __asm__ volatile("fmv.x.w %0, %1" : "=r"(r) : "f"(f));
    return r;
}
static inline uint32_t take_flags(void) {
    uint32_t r;
    __asm__ volatile("csrrw %0, fflags, zero" : "=r"(r) : : "memory");
    return r;
}
static inline float div_dyn(float p, float q) {
    float r;
    __asm__ volatile("fdiv.s %0, %1, %2, dyn" : "=f"(r) : "f"(p), "f"(q));
    return r;
}

int main(void) {
    int bad = 0, k = 0;
    take_flags();
    float r;
    r = big * big;                       out[k++] = to_bits(r); out[k++] = take_flags();
    r = tiny * tiny;                     out[k++] = to_bits(r); out[k++] = take_flags();
    r = one / three;                     out[k++] = to_bits(r); out[k++] = take_flags();
    r = one / zero;                      out[k++] = to_bits(r); out[k++] = take_flags();
    r = __builtin_sqrtf(minus);          out[k++] = to_bits(r); out[k++] = take_flags();
    r = inf - inf;                       out[k++] = to_bits(r); out[k++] = take_flags();
    r = zero * inf + one;                out[k++] = to_bits(r); out[k++] = take_flags();   // fmadd: 0 x inf
    r = three * one + zero;              out[k++] = to_bits(r); out[k++] = take_flags();   // exact
    r = __builtin_sqrtf(three * three);  out[k++] = to_bits(r); out[k++] = take_flags();   // exact
    r = big * two - big;                 out[k++] = to_bits(r); out[k++] = take_flags();   // fused: exact
    const uint32_t want[10] = {OF | NX, UF | NX, NX, DZ, NV, NV, NV, 0, 0, 0};
    for (int i = 0; i < 10; ++i)
        if (out[2 * i + 1] != want[i]) ++bad;
    if (out[0] != 0x7f800000u || out[6] != 0x7f800000u || out[8] != 0x7fc00000u) ++bad;
    if (out[18] != to_bits(big)) ++bad;   // 2·big would overflow; the fused form does not
    // Flags accumulate until cleared.
    const float p = one / zero, q = p - inf, third = one / three;
    out[k++] = to_bits(q);
    out[k++] = to_bits(third);
    out[k++] = take_flags();
    if (out[k - 1] != (DZ | NV | NX)) ++bad;
    // frm and fflags through fcsr; 1/3 down and up.
    uint32_t down, up, old, fcsr;
    __asm__ volatile("csrrwi %0, frm, 2" : "=r"(old) : : "memory");   // RDN
    down = to_bits(div_dyn(one, three));
    __asm__ volatile("csrwi frm, 3" : : : "memory");                  // RUP
    up = to_bits(div_dyn(one, three));
    __asm__ volatile("csrr %0, fcsr" : "=r"(fcsr) : : "memory");
    out[k++] = down; out[k++] = up; out[k++] = fcsr; out[k++] = old;
    if (up != down + 1 || fcsr != ((3u << 5) | NX) || old != 0) ++bad;
    __asm__ volatile("csrw fcsr, zero" : : : "memory");
    __asm__ volatile("csrr %0, fcsr" : "=r"(fcsr) : : "memory");
    if (fcsr != 0) ++bad;
    // Division, square root and a plain sum on a few more values, round to nearest.
    for (int i = 0; i < 4; ++i) {
        out[k++] = to_bits(num[i] / den[i]);
        out[k++] = to_bits(__builtin_sqrtf(num[i]));
        out[k++] = to_bits(num[i] + den[i]);
        out[k++] = take_flags();
    }
    return bad;
}
