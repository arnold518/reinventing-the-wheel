// A PTX interpreter: runs a kernel's PTX thread by thread, with no warps
// and no machine code (decision D5, the first correctness check). It is the
// referee for the PTX translator: a translated kernel on the reference
// simulator must leave GPU memory exactly as this interpreter does.
//
// Threads run one at a time and switch only where PTX makes them meet:
// bar.sync (the whole block) and the warp-wide shfl.sync and vote.sync
// (the threads of the member mask). Results that PTX leaves undefined take
// the meaning our machine code gives them (docs/reference/gpu-instruction-set.md
// §10), so both sides can be compared bit for bit:
// - an FP32 NaN result is 0x7fffffff;
// - integer division by zero: unsigned quotient 0xffffffff and remainder the
//   dividend; signed, the same on the magnitudes with the signs applied.
#pragma once

#include "gpu/Ptx.hpp"
#include "gpu/GpuReferenceSimulator.hpp"

namespace circuit::gpu {

struct InterpreterOptions {
    unsigned warpSize = 32;
    uint64_t maxThreadInstructions = 2'000'000'000;
};

struct InterpreterStats {
    uint64_t threadInstructions = 0;
};

// Shared memory is the kernel's static .shared variables (launch.sharedBytes
// is ignored); local memory its .local variables. Throws SimulationError.
InterpreterStats interpret(const ptx::Kernel &kernel, const KernelLaunch &launch, GlobalMemory &memory,
                           const InterpreterOptions &options = {});

// The integer division our machine code computes (also used by the translator's tests).
uint32_t divideUnsigned(uint32_t n, uint32_t d);
uint32_t remainderUnsigned(uint32_t n, uint32_t d);
int32_t divideSigned(int32_t n, int32_t d);
int32_t remainderSigned(int32_t n, int32_t d);

} // namespace circuit::gpu
