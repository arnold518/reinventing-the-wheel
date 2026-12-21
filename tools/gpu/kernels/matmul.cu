// Campaign 3: plain matrix multiply, C = A x B (A rows x inner, B inner x
// cols, row-major). One thread per output element; block x covers the
// columns of a row, blockIdx.y the row. No shared memory: it fits the GPU's
// small SMs (16 registers).
// gemm_lanes: D = A x B + C on n x n matrices (n = 2^shift) with FP32
// lanes, the counterpart of the tensor kernel wmma_gemm.
#include "cuda_min.h"

extern "C" __global__ void matmul(const float *A, const float *B, float *C, int rows, int inner, int cols) {
    int i = blockIdx.y, j = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= rows || j >= cols) return;
    float acc = 0.0f;
#pragma nounroll
    for (int k = 0; k < inner; ++k) acc += A[i * inner + k] * B[k * cols + j];
    C[i * cols + j] = acc;
}

extern "C" __global__ void gemm_lanes(const float *A, const float *B, const float *C, float *D, int n, int shift) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    int i = idx >> shift, j = idx & (n - 1);
    if (i >= n) return;
    float acc = C[i * n + j];
#pragma nounroll
    for (int k = 0; k < n; ++k) acc += A[i * n + k] * B[k * n + j];
    D[i * n + j] = acc;
}
