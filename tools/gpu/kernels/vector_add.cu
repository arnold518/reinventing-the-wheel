// Kernel list: vector add and SAXPY. One element per thread.
// Requires: thread and block numbers, global load and store, add, FMA.
// First stage: 8. Warp sizes: any.
#include "cuda_min.h"

extern "C" __global__ void vector_add(const float *a, const float *b, float *c, int n) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) c[i] = a[i] + b[i];
}

extern "C" __global__ void saxpy(float a, const float *x, float *y, int n) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) y[i] = a * x[i] + y[i];
}
