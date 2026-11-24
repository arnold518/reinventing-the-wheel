#pragma once
// One HMMA step (Part III stage 11; the stage 11 record's tensor-core
// design): the meaning of HMMA.Tq on a 32-thread warp, owned here and used
// by the reference simulator and the tests. The hardware computes it on
// Part II's 4 x 4 x 4 tensor core (GpuTensorUnit).
//
// Fragment layout (16 x 16 x 16, row-major A, B, C and D):
//   A register r, thread t: A[t/2][4r + 2(t%2)], A[t/2][4r + 2(t%2) + 1]
//       (the low and high halves);
//   B register r, thread t: B[4r + t/8][2(t%8)], B[4r + t/8][2(t%8) + 1];
//   C/D register q, thread t: element (4(q/2) + t/8, 8(q%2) + t%8).
// HMMA.Tq with an A and a B register of one k chunk: each thread's
//   D = A[i][0..3] . B[0..3][j] + C
// with the V100's dot-product numerics (fp::voltaDotProduct), where i, j is
// the thread's element of register q and k runs over the chunk.
#include "fp/FloatReference.hpp"

#include <array>
#include <cstdint>

namespace circuit::gpu {

inline constexpr unsigned TENSOR_THREADS = 32;

// The thread of an A register holding A[i][k] (k within the chunk, 0-3),
// and whether it is the word's high half.
inline unsigned tensorAThread(unsigned i, unsigned k) { return 2 * i + k / 2; }
inline unsigned tensorBThread(unsigned k, unsigned j) { return 8 * k + j / 2; }
// The element (row, column) thread t holds in C/D register q.
inline unsigned tensorRow(unsigned q, unsigned t) { return 4 * (q / 2) + t / 8; }
inline unsigned tensorColumn(unsigned q, unsigned t) { return 8 * (q % 2) + t % 8; }

inline uint16_t tensorHalf(uint32_t word, unsigned high) { return uint16_t(high ? word >> 16 : word); }

inline std::array<uint32_t, TENSOR_THREADS> hmmaStep(unsigned q, const std::array<uint32_t, TENSOR_THREADS>& a,
                                                     const std::array<uint32_t, TENSOR_THREADS>& b,
                                                     const std::array<uint32_t, TENSOR_THREADS>& c) {
    std::array<uint32_t, TENSOR_THREADS> d{};
    for (unsigned t = 0; t < TENSOR_THREADS; ++t) {
        const unsigned i = tensorRow(q, t), j = tensorColumn(q, t);
        uint16_t av[4], bv[4];
        for (unsigned k = 0; k < 4; ++k) {
            av[k] = tensorHalf(a[tensorAThread(i, k)], k % 2);
            bv[k] = tensorHalf(b[tensorBThread(k, j)], j % 2);
        }
        d[t] = uint32_t(fp::voltaDotProduct(av, bv, 4, c[t]));
    }
    return d;
}

} // namespace circuit::gpu
