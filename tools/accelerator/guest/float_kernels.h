/* Campaign 2, part D: the float kernels, shared by the guest programs and
 * the host tool that computes their expected results. Plain C on float, in
 * a fixed order; built with -ffp-contract=off so every multiply and add is
 * rounded on its own (the same arithmetic in software floats, RV32F and the
 * host's SSE single precision).
 *   fk_matmul      out = x (rows × inputs) · w (inputs × outputs)
 *   fk_mlp         the MNIST MLP 784 → 64 (ReLU) → 10 on one image
 *   fk_normalize   n 3-vectors divided by their length
 *   fk_distances   the distance of every pair of n points in the plane
 *   fk_vector_add, fk_sum, fk_transpose, fk_stencil5   campaign 3's kernels,
 *                  the CPU side of tools/gpu/kernels
 * fk_sqrt is the hardware square root where there is one (FK_HARDWARE_SQRT)
 * and otherwise a correctly rounded integer square root: both give IEEE's
 * result.
 */
#ifndef FLOAT_KERNELS_H
#define FLOAT_KERNELS_H
#include <stdint.h>

typedef union { float f; uint32_t u; } fk_bits;

static uint32_t fk_seed = 0x2545f491u;
static float fk_random(void) {   /* in [-1, 1), on a grid of 2^-15 */
    fk_seed ^= fk_seed << 13; fk_seed ^= fk_seed >> 17; fk_seed ^= fk_seed << 5;
    return (float)((int32_t)((fk_seed >> 8) & 0xffffu) - 32768) / 32768.0f;
}
static uint32_t fk_checksum(const float* v, uint32_t n) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; ++i) { fk_bits b; b.f = v[i]; h = (h ^ b.u) * 16777619u; }
    return h;
}

#ifdef FK_HARDWARE_SQRT
static float fk_sqrt(float x) { return __builtin_sqrtf(x); }
#else
/* Correctly rounded (to nearest even) square root on the bits. */
static float fk_sqrt(float x) {
    fk_bits b; b.f = x;
    const uint32_t sign = b.u >> 31, exponent = (b.u >> 23) & 0xff, fraction = b.u & 0x7fffff;
    if (exponent == 0xff) { if (fraction || sign) { b.u = 0x7fc00000u; } return b.f; }   /* NaN, +inf; -inf: NaN */
    if (!exponent && !fraction) return x;                                              /* ±0 */
    if (sign) { b.u = 0x7fc00000u; return b.f; }
    int32_t e = (int32_t)exponent - 127;
    uint64_t m = exponent ? (fraction | 0x800000u) : fraction;
    if (!exponent) { e = -126; while (!(m & 0x800000u)) { m <<= 1; --e; } }
    if (e & 1) { m <<= 1; --e; }           /* an even exponent */
    /* value = m / 2^23 · 2^e with m below 2^25 and e even; the root of
     * m · 2^37 (below 2^62) is sqrt(value) · 2^30 / 2^(e/2): 31 bits, the top
     * 24 kept, 7 below them, the remainder v as sticky. */
    uint64_t v = m << 37, root = 0, bit = (uint64_t)1 << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= root + bit) { v -= root + bit; root = (root >> 1) + bit; }
        else root >>= 1;
        bit >>= 2;
    }
    uint32_t kept = (uint32_t)(root >> 7), rest = (uint32_t)(root & 127);
    const int up = rest > 64 || (rest == 64 && (v != 0 || (kept & 1)));
    if (up) ++kept;
    e = e / 2;
    if (kept >> 24) { kept >>= 1; ++e; }
    b.u = ((uint32_t)(e + 127) << 23) | (kept & 0x7fffffu);
    return b.f;
}
#endif

static void fk_matmul(const float* x, const float* w, float* out, uint32_t rows, uint32_t inputs, uint32_t outputs) {
    for (uint32_t i = 0; i < rows; ++i)
        for (uint32_t j = 0; j < outputs; ++j) {
            float s = 0.0f;
            for (uint32_t k = 0; k < inputs; ++k) s = s + x[i * inputs + k] * w[k * outputs + j];
            out[i * outputs + j] = s;
        }
}

/* image: 784 values; w1 784 × 64, w2 64 × 10 (row-major, (inputs, outputs)). */
static void fk_mlp(const float* image, const float* w1, const float* b1, const float* w2, const float* b2, float* hidden, float* logits) {
    for (uint32_t j = 0; j < 64; ++j) {
        float s = b1[j];
        for (uint32_t k = 0; k < 784; ++k) s = s + image[k] * w1[k * 64 + j];
        hidden[j] = s > 0.0f ? s : 0.0f;
    }
    for (uint32_t j = 0; j < 10; ++j) {
        float s = b2[j];
        for (uint32_t k = 0; k < 64; ++k) s = s + hidden[k] * w2[k * 10 + j];
        logits[j] = s;
    }
}

static void fk_normalize(float* v, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        float* p = v + 3 * i;
        const float length = fk_sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        p[0] = p[0] / length; p[1] = p[1] / length; p[2] = p[2] / length;
    }
}

static float fk_distances(const float* points, uint32_t n) {
    float total = 0.0f;
    for (uint32_t i = 0; i < n; ++i)
        for (uint32_t j = i + 1; j < n; ++j) {
            const float dx = points[2 * i] - points[2 * j], dy = points[2 * i + 1] - points[2 * j + 1];
            total = total + fk_sqrt(dx * dx + dy * dy);
        }
    return total;
}
static __attribute__((unused)) void fk_vector_add(const float* a, const float* b, float* c, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) c[i] = a[i] + b[i];
}
static __attribute__((unused)) float fk_sum(const float* x, uint32_t n) {
    float s = 0.0f;
    for (uint32_t i = 0; i < n; ++i) s = s + x[i];
    return s;
}
static __attribute__((unused)) void fk_transpose(const float* in, float* out, uint32_t rows, uint32_t cols) {
    for (uint32_t i = 0; i < rows; ++i)
        for (uint32_t j = 0; j < cols; ++j) out[j * rows + i] = in[i * cols + j];
}
/* The GPU kernel stencil5 at mode 2 (weights 0.1 0.2 0.4 0.2 0.1), radius 2. */
static __attribute__((unused)) void fk_stencil5(const float* in, float* out, uint32_t n) {
    static const float w[5] = {0.1f, 0.2f, 0.4f, 0.2f, 0.1f};
    for (uint32_t i = 0; i < n; ++i) {
        float acc = 0.0f;
        for (int k = -2; k <= 2; ++k) {
            const int j = (int)i + k;
            if (j >= 0 && j < (int)n) acc = acc + w[k + 2] * in[j];
        }
        out[i] = acc;
    }
}

#endif
