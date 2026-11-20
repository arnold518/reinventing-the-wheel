// Integer multiply and divide for the RV32IM core as the machines build it
// (array multiplier, overlapped fetch): a 6 x 6 matrix product, a 64-bit
// product through MULHU, Euclid's algorithm with REM, modular powers,
// division by constants (which the compiler turns into MULH), and the
// division edge cases (by zero, the one signed overflow) written in
// assembly because C leaves them undefined. Returns the number of failed
// self-checks.
#include <stdint.h>

volatile int32_t ma[36], mb[36];
volatile uint32_t pairs[8] = {1071u, 462u, 0xfffffffbu, 15u, 270u, 192u, 1u, 0x80000000u};
volatile int32_t numbers[6] = {-7, 7, 2147483647, (int32_t)0x80000000u, 100, -100};
volatile uint32_t out[96];

static uint32_t gcd(uint32_t p, uint32_t q) {
    while (q) { const uint32_t t = p % q; p = q; q = t; }
    return p;
}
static uint32_t modpow(uint32_t base, uint32_t e, uint32_t m) {
    uint64_t r = 1, b = base % m;
    while (e) {
        if (e & 1) r = (r * b) % m;
        b = (b * b) % m;
        e >>= 1;
    }
    return (uint32_t)r;
}
#define OP(name, x, y) ({ int32_t r_; __asm__ volatile(name " %0, %1, %2" : "=r"(r_) : "r"(x), "r"(y)); r_; })

int main(void) {
    int bad = 0, k = 0;
    for (int i = 0; i < 36; ++i) { ma[i] = i * 37 - 500; mb[i] = 1000 - i * i * 3; }
    int64_t trace = 0;
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 6; ++j) {
            int32_t s = 0;
            for (int t = 0; t < 6; ++t) s += ma[i * 6 + t] * mb[t * 6 + j];
            out[k++] = (uint32_t)s;
            if (i == j) trace += s;
        }
    out[k++] = (uint32_t)trace;
    const uint64_t wide = (uint64_t)pairs[2] * pairs[7];
    out[k++] = (uint32_t)wide; out[k++] = (uint32_t)(wide >> 32);
    if (wide != 0x7ffffffd80000000ull) ++bad;
    for (int i = 0; i < 8; i += 2) out[k++] = gcd(pairs[i], pairs[i + 1]);
    if (out[k - 4] != 21u || out[k - 2] != 6u) ++bad;
    out[k++] = modpow(7u, 560u, 561u);       // 561 is a Carmichael number: 1
    out[k++] = modpow(2u, 1000u, 1000003u);
    if (out[k - 2] != 1u) ++bad;
    for (int i = 0; i < 6; ++i) {
        const int32_t v = numbers[i];
        out[k++] = (uint32_t)(v / 7); out[k++] = (uint32_t)(v % 7);
        out[k++] = (uint32_t)((uint32_t)v / 10u);
        out[k++] = (uint32_t)(v / 7 * 7 + v % 7 - v);   // always 0
        if (out[k - 1] != 0u) ++bad;
    }
    const int32_t min = numbers[3], m1 = -1, z = 0, n = numbers[0];
    out[k++] = (uint32_t)OP("div", min, m1);   // overflow: the minimum
    out[k++] = (uint32_t)OP("rem", min, m1);   // overflow: 0
    out[k++] = (uint32_t)OP("div", n, z);      // by zero: -1
    out[k++] = (uint32_t)OP("divu", n, z);     // by zero: all ones
    out[k++] = (uint32_t)OP("rem", n, z);      // by zero: the dividend
    out[k++] = (uint32_t)OP("mulh", min, min);
    out[k++] = (uint32_t)OP("mulhsu", n, min);
    if (out[k - 7] != 0x80000000u || out[k - 6] != 0u || out[k - 5] != 0xffffffffu ||
        out[k - 4] != 0xffffffffu || out[k - 3] != (uint32_t)-7 || out[k - 2] != 0x40000000u) ++bad;
    return bad;
}
