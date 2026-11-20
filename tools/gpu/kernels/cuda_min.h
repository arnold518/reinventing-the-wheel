// The smallest CUDA device header that lets clang compile the kernel list
// to PTX with no NVIDIA SDK (clang -nocudainc -nocudalib). It gives the
// usual CUDA spellings on top of clang's own built-ins; only what the
// kernels in this directory use is defined.
#pragma once

#ifdef CIRCUITSIM_HOST_BUILD
// The host build (decision D5's second check): tests/cpp/GpuKernelListTest.cpp.
#include "cuda_host.h"
#else

#include <__clang_cuda_builtin_vars.h> // threadIdx, blockIdx, blockDim, gridDim

#define __global__ __attribute__((global))
#define __device__ __attribute__((device))
#define __shared__ __attribute__((shared))
#define __forceinline__ __inline__ __attribute__((always_inline))

typedef unsigned int uint;

static __device__ __forceinline__ int atomicAdd(int *p, int v) { return __nvvm_atom_add_gen_i(p, v); }
static __device__ __forceinline__ uint atomicAdd(uint *p, uint v) {
    return (uint)__nvvm_atom_add_gen_i((int *)p, (int)v);
}
static __device__ __forceinline__ float atomicAdd(float *p, float v) { return __nvvm_atom_add_gen_f(p, v); }

// Warp-level operations; width 32 (the 0x1f clamp), so correct only at warp size 32.
static __device__ __forceinline__ float __shfl_down_sync(uint mask, float v, uint delta) {
    return __nvvm_shfl_sync_down_f32(mask, v, delta, 0x1f);
}
static __device__ __forceinline__ uint __ballot_sync(uint mask, int predicate) {
    return __nvvm_vote_ballot_sync(mask, predicate);
}
static __device__ __forceinline__ int __popc(uint x) { return __builtin_popcount(x); }

static __device__ __forceinline__ float sqrtf(float x) { return __builtin_sqrtf(x); }
static __device__ __forceinline__ float fmaxf(float a, float b) { return __builtin_fmaxf(a, b); }

#endif // CIRCUITSIM_HOST_BUILD
