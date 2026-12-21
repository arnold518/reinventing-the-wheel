// Campaign 3: transpose, out[j][i] = in[i][j] (in rows x cols). One thread
// per element; block x covers the columns of a row, blockIdx.y the row.
#include "cuda_min.h"

extern "C" __global__ void transpose(const float *in, float *out, int rows, int cols) {
    int i = blockIdx.y, j = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= rows || j >= cols) return;
    out[j * rows + i] = in[i * cols + j];
}
