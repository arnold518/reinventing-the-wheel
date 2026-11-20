// Kernel list: MLP and CNN inference layers (FP32), for the MNIST networks of
// Parts I and II. A whole network is several launches of these kernels.
// Requires: everything above together; a whole CUDA program on the GPU is
// stage 12. Warp sizes: any.
#include "cuda_min.h"

// y = relu(W x + b) (relu optional). W is out x in, row-major; one output per thread.
extern "C" __global__ void dense(const float *W, const float *x, const float *b, float *y,
                                 int in, int out, int relu) {
    int o = blockIdx.x * blockDim.x + threadIdx.x;
    if (o >= out) return;
    float acc = b[o];
    for (int k = 0; k < in; ++k) acc += W[o * in + k] * x[k];
    y[o] = relu && acc < 0.0f ? 0.0f : acc;
}

// 3 x 3 convolution, one input channel per call into `channels` outputs, valid
// padding, then ReLU. One output pixel per thread.
extern "C" __global__ void conv3x3_relu(const float *img, int h, int w, const float *k,
                                        const float *bias, float *out, int channels) {
    int oh = h - 2, ow = w - 2;
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= channels * oh * ow) return;
    int c = idx / (oh * ow), r = (idx / ow) % oh, col = idx % ow;
    const float *kc = k + 9 * c;
    float acc = bias[c];
    for (int dr = 0; dr < 3; ++dr)
        for (int dc = 0; dc < 3; ++dc) acc += kc[3 * dr + dc] * img[(r + dr) * w + col + dc];
    out[idx] = acc < 0.0f ? 0.0f : acc;
}

// 2 x 2 max pooling, stride 2, per channel. One output pixel per thread.
extern "C" __global__ void maxpool2(const float *in, int h, int w, float *out, int channels) {
    int oh = h / 2, ow = w / 2;
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= channels * oh * ow) return;
    int c = idx / (oh * ow), r = (idx / ow) % oh, col = idx % ow;
    const float *p = in + c * h * w + 2 * r * w + 2 * col;
    out[idx] = fmaxf(fmaxf(p[0], p[1]), fmaxf(p[w], p[w + 1]));
}
