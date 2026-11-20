// Kernel list: divergence. Threads of one warp take different paths.
// Requires: the per-warp mask stack (stage 8) or convergence barriers (stage 13).
// First stage: 8. Warp sizes: any.
#include "cuda_min.h"

// if/else: odd and even elements take different branches.
extern "C" __global__ void if_else(int *x, int n) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    int v = x[i];
    if (v & 1)
        v = 3 * v + 1;
    else
        v = v >> 1;
    x[i] = v;
}

// A loop whose trip count differs per thread: Collatz steps to reach 1.
extern "C" __global__ void collatz_steps(int *x, int n) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    int v = x[i], steps = 0;
    while (v > 1) {
        v = (v & 1) ? 3 * v + 1 : v >> 1;
        ++steps;
    }
    x[i] = steps;
}
