// Comparisons and sign operations on special values: an insertion sort with
// flt, a check of the order with fle, fmin/fmax with NaN and signed zeros,
// fabs/fneg/copysign (the sign-injection instructions) and fclass of every
// value. Returns the number of failed self-checks.
#include <stdint.h>

#define N 14
volatile uint32_t pattern[N] = {
    0x40490fdbu,  // 3.14159
    0x80000000u,  // -0
    0x7f800000u,  // +inf
    0x00000001u,  // smallest subnormal
    0xc1200000u,  // -10
    0x00000000u,  // +0
    0xff800000u,  // -inf
    0x7f7fffffu,  // largest finite
    0x3f800000u,  // 1
    0x807fffffu,  // largest negative subnormal
    0xbf800000u,  // -1
    0x00800000u,  // smallest normal
    0x3eaaaaabu,  // 1/3
    0xff7fffffu,  // most negative finite
};
volatile float zero = 0.0f;
volatile uint32_t out[64];

static inline float from_bits(uint32_t u) { union { uint32_t u; float f; } v = {u}; return v.f; }
static inline uint32_t to_bits(float f) {
    uint32_t r;
    __asm__ volatile("fmv.x.w %0, %1" : "=r"(r) : "f"(f));
    return r;
}
static inline float fmin(float p, float q) {
    float r;
    __asm__ volatile("fmin.s %0, %1, %2" : "=f"(r) : "f"(p), "f"(q));
    return r;
}
static inline float fmax(float p, float q) {
    float r;
    __asm__ volatile("fmax.s %0, %1, %2" : "=f"(r) : "f"(p), "f"(q));
    return r;
}
static inline uint32_t fclass(float f) {
    uint32_t r;
    __asm__ volatile("fclass.s %0, %1" : "=r"(r) : "f"(f));
    return r;
}

int main(void) {
    int bad = 0;
    float v[N];
    for (int i = 0; i < N; ++i) v[i] = from_bits(pattern[i]);
    for (int i = 0; i < N; ++i) out[i] = fclass(v[i]);
    for (int i = 1; i < N; ++i) {
        const float key = v[i];
        int j = i - 1;
        while (j >= 0 && key < v[j]) { v[j + 1] = v[j]; --j; }
        v[j + 1] = key;
    }
    for (int i = 0; i < N; ++i) out[N + i] = to_bits(v[i]);
    for (int i = 1; i < N; ++i)
        if (!(v[i - 1] <= v[i])) ++bad;
    if (fclass(v[0]) != 1 || fclass(v[N - 1]) != 0x80) ++bad;   // -inf first, +inf last
    const float nan = zero / zero;                               // invalid: canonical NaN
    out[2 * N] = to_bits(nan);
    if (to_bits(nan) != 0x7fc00000u || nan == nan) ++bad;
    out[2 * N + 1] = to_bits(fmin(nan, 2.0f));
    out[2 * N + 2] = to_bits(fmax(-3.0f, nan));
    out[2 * N + 3] = to_bits(fmin(from_bits(0x80000000u), 0.0f));
    out[2 * N + 4] = to_bits(fmax(from_bits(0x80000000u), 0.0f));
    if (out[2 * N + 1] != to_bits(2.0f) || out[2 * N + 2] != to_bits(-3.0f)) ++bad;
    if (out[2 * N + 3] != 0x80000000u || out[2 * N + 4] != 0u) ++bad;
    for (int i = 0; i < 4; ++i) {
        const float x = from_bits(pattern[i * 3]);
        out[2 * N + 5 + i * 3] = to_bits(__builtin_fabsf(x));
        out[2 * N + 6 + i * 3] = to_bits(-x);
        out[2 * N + 7 + i * 3] = to_bits(__builtin_copysignf(x, v[i]));
        if ((to_bits(__builtin_fabsf(x)) >> 31) != 0 || ((to_bits(-x) ^ to_bits(x)) != 0x80000000u)) ++bad;
    }
    return bad;
}
