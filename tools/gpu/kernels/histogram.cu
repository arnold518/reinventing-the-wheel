// Kernel list: histogram. Each block counts bytes into 256 bins in shared
// memory, then adds its bins to the global histogram.
// Requires: shared and global atomics, barriers. First stage: 9-11.
// Warp sizes: any. Launch with 256 threads per block.
#include "cuda_min.h"

extern "C" __global__ void histogram256(const unsigned char *data, int n, uint *bins) {
    __shared__ uint local[256];
    int t = threadIdx.x;
    local[t] = 0;
    __syncthreads();
    for (int i = blockIdx.x * blockDim.x + t; i < n; i += gridDim.x * blockDim.x)
        atomicAdd(&local[data[i]], 1u);
    __syncthreads();
    if (local[t] != 0) atomicAdd(&bins[t], local[t]);
}
