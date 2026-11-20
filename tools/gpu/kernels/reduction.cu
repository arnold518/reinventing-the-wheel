// Kernel list: reduction. Each block sums 256 elements in shared memory in
// rounds, waiting at a barrier between rounds; one partial sum per block.
// Requires: shared memory, barriers. First stage: 9-11. Warp sizes: any.
// Launch with 256 threads per block.
#include "cuda_min.h"

extern "C" __global__ void block_sum(const float *x, float *partial, int n) {
    __shared__ float s[256];
    int t = threadIdx.x;
    int i = blockIdx.x * blockDim.x + t;
    s[t] = i < n ? x[i] : 0.0f;
    __syncthreads();
    for (int stride = blockDim.x / 2; stride > 0; stride >>= 1) {
        if (t < stride) s[t] += s[t + stride];
        __syncthreads();
    }
    if (t == 0) partial[blockIdx.x] = s[0];
}
