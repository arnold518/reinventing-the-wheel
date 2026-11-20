// Kernel list: shuffle and ballot. Threads of a warp exchange values with no
// memory, and vote.
// Requires: shfl.sync, vote.sync.ballot, popc. First stage: 9-11.
// Warp sizes: 32 only (the full-warp mask and the shuffle width are 32).
#include "cuda_min.h"

// Per warp: the sum of its 32 elements (by shuffles) and how many are positive (by ballot).
extern "C" __global__ void warp_sum_and_count(const float *x, float *sums, int *positives) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    float v = x[i];
    uint positive = __ballot_sync(0xffffffffu, v > 0.0f);
    for (int offset = 16; offset > 0; offset >>= 1)
        v += __shfl_down_sync(0xffffffffu, v, offset);
    if ((threadIdx.x & 31) == 0) {
        int warp = i >> 5;
        sums[warp] = v;
        positives[warp] = __popc(positive);
    }
}
