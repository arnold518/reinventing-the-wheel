// Campaign 3: memory latency by pointer chasing, one thread. Each load's
// address is the previous load's value, so the loads cannot overlap. Eight
// loads per loop turn keep the loop's own instructions small beside them;
// the latency per load is taken from the difference of two run lengths.
#include "cuda_min.h"

// Global memory: each word holds the next word's address (32-bit GPU
// addresses, so the host build leaves this kernel out).
#ifndef CIRCUITSIM_HOST_BUILD
extern "C" __global__ void chase(unsigned start, unsigned *out, int turns) {
    unsigned p = start;
#pragma nounroll
    for (int i = 0; i < turns; ++i) {
        p = *(const unsigned *)p;
        p = *(const unsigned *)p;
        p = *(const unsigned *)p;
        p = *(const unsigned *)p;
        p = *(const unsigned *)p;
        p = *(const unsigned *)p;
        p = *(const unsigned *)p;
        p = *(const unsigned *)p;
    }
    out[0] = p;
}
#endif

// Shared memory: `words` (at most 256) next-element numbers copied in first,
// each turned into the shared-memory address of that element, so that each
// step is one load with nothing between, as in `chase`. The address of `s`
// comes from PTX's cvta.to.shared (clang's own casts keep it generic), so
// this kernel too has no host build.
#ifndef CIRCUITSIM_HOST_BUILD
typedef __attribute__((address_space(3))) const unsigned shared_word;
extern "C" __global__ void chase_shared(const unsigned *next, unsigned *out, int words, int turns) {
    __shared__ unsigned s[256];
    unsigned base;
    asm("cvta.to.shared.u32 %0, %1;" : "=r"(base) : "r"((unsigned)(unsigned long)s));
    for (int i = 0; i < words; ++i) s[i] = base + 4 * next[i];
    unsigned p = base;
#pragma nounroll
    for (int i = 0; i < turns; ++i) {
        p = *(shared_word *)p;
        p = *(shared_word *)p;
        p = *(shared_word *)p;
        p = *(shared_word *)p;
        p = *(shared_word *)p;
        p = *(shared_word *)p;
        p = *(shared_word *)p;
        p = *(shared_word *)p;
    }
    out[0] = (p - base) / 4; // the element number reached
}
#endif
