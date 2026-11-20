// Kernel list: tensor-core matrix multiply, D = A x B + C, with FP16 A and B
// (two halves packed per 32-bit word) and FP32 C and D, all row-major,
// n a multiple of 16. Each warp computes one 16 x 16 tile with
// wmma.m16n16k16 (clang's __hmma built-ins, as CUDA's <mma.h> uses).
// Requires: tensor cores in the SM and the wmma mapping (P8). First stage: 11.
// Warp sizes: 32 only. Launch one warp (32 threads) per block, one block per tile.
#include "cuda_min.h"

extern "C" __global__ void wmma_gemm(const int *A, const int *B, const float *C, float *D, int n) {
    int tile_row = blockIdx.y * 16, tile_col = blockIdx.x * 16;
    int a[8], b[8];
    float acc[8];
    // n halves per row = n/2 words; the built-ins take the leading dimension in elements.
    __hmma_m16n16k16_ld_c_f32(acc, C + tile_row * n + tile_col, n, 0);
    for (int k = 0; k < n; k += 16) {
        __hmma_m16n16k16_ld_a(a, A + (tile_row * n + k) / 2, n, 0);
        __hmma_m16n16k16_ld_b(b, B + (k * n + tile_col) / 2, n, 0);
        __hmma_m16n16k16_mma_f32f32(acc, a, b, acc, 0, 0);
    }
    __hmma_m16n16k16_st_c_f32(D + tile_row * n + tile_col, acc, n, 0);
}
