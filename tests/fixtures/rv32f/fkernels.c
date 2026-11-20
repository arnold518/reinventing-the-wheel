// Float kernels compiled with -ffp-contract=fast, so that the compiler forms
// the four fused instructions: a dot product (fmadd), a polynomial by
// Horner's rule (fmadd), Newton's reciprocal (fnmsub then fmul), and
// explicit a*b - c (fmsub) and -(a*b) - c (fnmadd). Returns the number of
// failed self-checks; the test also compares every commit with rv32f::step.
#include <stdint.h>

#define N 16
volatile float a[N], b[N];
volatile float d[4] = {0.75f, 0.6f, 0.9f, 1.5f};
volatile float x3[3] = {1.25f, -3.5f, 1e-3f};
volatile float poly_in[6] = {-1.0f, -0.25f, 0.0f, 0.5f, 1.0f, 2.0f};
volatile float out[40];

__attribute__((noinline)) static float dot(int n) {
    float s = 0.0f;
    for (int i = 0; i < n; ++i) s = a[i] * b[i] + s;
    return s;
}
// exp(x) to degree 6.
__attribute__((noinline)) static float horner(float x) {
    float p = 1.0f / 720.0f;
    p = p * x + 1.0f / 120.0f;
    p = p * x + 1.0f / 24.0f;
    p = p * x + 1.0f / 6.0f;
    p = p * x + 0.5f;
    p = p * x + 1.0f;
    p = p * x + 1.0f;
    return p;
}
__attribute__((noinline)) static float reciprocal(float v) {
    float r = 1.0f;
    for (int i = 0; i < 6; ++i) r = r * (2.0f - v * r);
    return r;
}
__attribute__((noinline)) static float fms(float p, float q, float r) { return p * q - r; }
__attribute__((noinline)) static float fnma(float p, float q, float r) { return -(p * q) - r; }
__attribute__((noinline)) static float fnms(float p, float q, float r) { return r - p * q; }

int main(void) {
    int bad = 0;
    for (int i = 0; i < N; ++i) { a[i] = (float)i; b[i] = (float)(i - 8); }
    // Integers small enough that every product and sum is exact.
    const float s = dot(N);
    out[0] = s;
    if (s != 280.0f) ++bad;                          // sum of i(i - 8): 1240 - 960
    for (int i = 0; i < 6; ++i) out[1 + i] = horner(poly_in[i]);
    if (out[3] != 1.0f) ++bad;                       // exp(0) is exactly 1
    if (!(out[1] < out[2] && out[2] < out[3] && out[3] < out[4] && out[4] < out[5] && out[5] < out[6])) ++bad;
    for (int i = 0; i < 4; ++i) {
        const float r = reciprocal(d[i]);
        out[7 + i] = r;
        const float e = r * d[i] - 1.0f;               // fmsub: the exact error before rounding
        out[11 + i] = e;
        if (!(e < 1e-6f && e > -1e-6f)) ++bad;
    }
    out[15] = fms(x3[0], x3[1], x3[2]);
    out[16] = fnma(x3[0], x3[1], x3[2]);
    out[17] = fnms(x3[0], x3[1], x3[2]);
    if (out[16] != -out[15] - 2.0f * x3[2]) ++bad;   // -(ab) - c = -(ab - c) - 2c
    // 4 x 4 matrix product with fused accumulation.
    float m[4][4], n[4][4];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) { m[i][j] = a[i * 4 + j] * 0.5f; n[i][j] = b[j * 4 + i] * 0.25f; }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float acc = 0.0f;
            for (int k = 0; k < 4; ++k) acc = m[i][k] * n[k][j] + acc;
            out[18 + i * 4 + j] = acc;
        }
    return bad;
}
