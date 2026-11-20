// The kernel list compiled for the host (decision D5's second check): every
// CUDA thread is a host thread; the blocks of a launch run one after another;
// __syncthreads is a barrier of the block's threads; the warp-wide
// intrinsics exchange values through the warp's 32 threads. Included by
// cuda_min.h when CIRCUITSIM_HOST_BUILD is defined.
#pragma once

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace cuda_host {
struct Dim {
    unsigned x = 1, y = 1, z = 1;
};
inline thread_local Dim threadIdx_, blockIdx_;
inline Dim blockDim_, gridDim_;
inline std::barrier<> *blockBarrier = nullptr;
struct Warp {
    std::unique_ptr<std::barrier<>> bar;
    std::vector<uint32_t> slot;
};
inline std::vector<Warp> *warps = nullptr;
inline thread_local unsigned lane_ = 0, warp_ = 0;

template <class F> void launch(Dim grid, Dim block, F &&kernel) {
    gridDim_ = grid;
    blockDim_ = block;
    const unsigned n = block.x * block.y * block.z;
    for (unsigned bz = 0; bz < grid.z; ++bz)
        for (unsigned by = 0; by < grid.y; ++by)
            for (unsigned bx = 0; bx < grid.x; ++bx) {
                std::barrier<> bb(n);
                blockBarrier = &bb;
                std::vector<Warp> ws((n + 31) / 32);
                for (unsigned i = 0; i < ws.size(); ++i) {
                    const unsigned count = std::min(32u, n - 32 * i);
                    ws[i].bar = std::make_unique<std::barrier<>>(count);
                    ws[i].slot.resize(count);
                }
                warps = &ws;
                std::vector<std::thread> threads;
                for (unsigned t = 0; t < n; ++t)
                    threads.emplace_back([&, t] {
                        threadIdx_ = {t % block.x, (t / block.x) % block.y, t / (block.x * block.y)};
                        blockIdx_ = {bx, by, bz};
                        lane_ = t % 32;
                        warp_ = t / 32;
                        kernel();
                        bb.arrive_and_drop();
                        ws[warp_].bar->arrive_and_drop();
                    });
                for (auto &th : threads) th.join();
            }
}
} // namespace cuda_host

#define threadIdx cuda_host::threadIdx_
#define blockIdx cuda_host::blockIdx_
#define blockDim cuda_host::blockDim_
#define gridDim cuda_host::gridDim_
#define __global__
#define __device__
#define __shared__ static
#define __forceinline__ inline

typedef unsigned int uint;

inline void __syncthreads() { cuda_host::blockBarrier->arrive_and_wait(); }
inline int atomicAdd(int *p, int v) { return std::atomic_ref<int>(*p).fetch_add(v); }
inline uint atomicAdd(uint *p, uint v) { return std::atomic_ref<uint>(*p).fetch_add(v); }

inline float __shfl_down_sync(uint, float v, uint delta) {
    auto &w = (*cuda_host::warps)[cuda_host::warp_];
    std::memcpy(&w.slot[cuda_host::lane_], &v, 4);
    w.bar->arrive_and_wait();
    float r = v;
    const unsigned src = cuda_host::lane_ + delta;
    if (src < w.slot.size()) std::memcpy(&r, &w.slot[src], 4);
    w.bar->arrive_and_wait();
    return r;
}

inline uint __ballot_sync(uint, int predicate) {
    auto &w = (*cuda_host::warps)[cuda_host::warp_];
    w.slot[cuda_host::lane_] = predicate != 0;
    w.bar->arrive_and_wait();
    uint ballot = 0;
    for (unsigned l = 0; l < w.slot.size(); ++l)
        if (w.slot[l]) ballot |= 1u << l;
    w.bar->arrive_and_wait();
    return ballot;
}

inline int __popc(uint x) { return __builtin_popcount(x); }
