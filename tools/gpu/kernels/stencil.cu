// Kernel list: stencil. Each output is a weighted sum of its neighbours.
// The weights sit in a small local array indexed at run time, and a switch
// chooses them.
// Requires: local memory (the stack), a multi-way branch. First stage: 9-11.
// Warp sizes: any.
#include "cuda_min.h"

extern "C" __global__ void stencil5(const float *in, float *out, int n, int mode, int radius) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    float w[5];
    switch (mode) {
    case 0: w[0] = 0.0f;  w[1] = 0.25f; w[2] = 0.5f;  w[3] = 0.25f; w[4] = 0.0f;  break; // smooth
    case 1: w[0] = 0.0f;  w[1] = -1.0f; w[2] = 2.0f;  w[3] = -1.0f; w[4] = 0.0f;  break; // edge
    case 2: w[0] = 0.1f;  w[1] = 0.2f;  w[2] = 0.4f;  w[3] = 0.2f;  w[4] = 0.1f;  break; // wide
    case 3: w[0] = -0.5f; w[1] = 0.0f;  w[2] = 0.0f;  w[3] = 0.0f;  w[4] = 0.5f;  break; // slope
    default: w[0] = 0.0f; w[1] = 0.0f;  w[2] = 1.0f;  w[3] = 0.0f;  w[4] = 0.0f;  break; // copy
    }
    float acc = 0.0f;
    for (int k = -radius; k <= radius; ++k) {
        int j = i + k;
        if (j >= 0 && j < n) acc += w[k + 2] * in[j];
    }
    out[i] = acc;
}
