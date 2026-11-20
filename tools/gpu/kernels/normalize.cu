// Kernel list: normalize. Each thread scales one 4-component vector to
// length 1: v / sqrt(v.v).
// Requires: div.rn.f32 and sqrt.rn.f32 in the special-function unit (D8).
// First stage: 9-11. Warp sizes: any.
#include "cuda_min.h"

extern "C" __global__ void normalize4(float *v, int count) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    float *p = v + 4 * i;
    float x = p[0], y = p[1], z = p[2], w = p[3];
    float len = sqrtf(x * x + y * y + z * z + w * w);
    p[0] = x / len;
    p[1] = y / len;
    p[2] = z / len;
    p[3] = w / len;
}
