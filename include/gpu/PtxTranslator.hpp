// The PTX translator (Part III stage 7b): turns one PTX kernel into the
// GPU's machine code (docs/reference/gpu-instruction-set.md), doing what
// NVIDIA's ptxas does:
//
// 1. control flow: basic blocks, loops (natural loops with one entry and
//    one exit target) and the reconvergence point of every conditional
//    branch (its immediate post-dominator); the Pascal-style binary gets
//    SSY/SYNC around branches and PBK/BRK around loops, the Volta-style
//    binary BSSY/BSYNC for both; a branch to a block that only returns
//    becomes a guarded EXIT;
// 2. instruction selection: every PTX form of the kernel list
//    (tools/gpu/kernels) to one or more machine instructions; integer
//    division and remainder as a reciprocal-and-correct sequence;
//    parameters read from constant bank 0 at 0x160, the stack pointer R1 from
//    c[0x0][0x28];
// 3. register allocation: graph colouring over R0, R2-R254 and P0-P6 (R1 is
//    the stack pointer); no spilling;
// 4. scheduling of the control bits: stall counts for fixed-latency results,
//    write barriers and waits for variable-latency ones (instructions are
//    not reordered); every block boundary waits for everything outstanding.
//
// The result runs on the reference simulator with its dependency check on.
// Not supported (a TranslationError names the line): device functions, 64-bit
// values, vector loads, wmma beyond row-major m16n16k16 with FP16 A and B and
// FP32 C and D (32-thread warps), loops with several exit targets or
// several entries, breaking out of two loops at once.
#pragma once

#include "gpu/GpuAssembler.hpp"
#include "gpu/Ptx.hpp"

#include <stdexcept>
#include <string>

namespace circuit::gpu {

struct TranslationError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct TranslateOptions {
    Binary binary = Binary::Pascal;
};

struct TranslatedKernel {
    std::string name;
    Binary binary = Binary::Pascal;
    Program program;
    std::string assembly;             // the program as text, with the PTX lines as comments
    uint32_t sharedBytes = 0;         // KernelLaunch::sharedBytes
    uint32_t localBytesPerThread = 0; // KernelLaunch::localBytesPerThread
    unsigned registers = 0;           // highest register used + 1
    unsigned predicates = 0;
};

TranslatedKernel translate(const ptx::Kernel &kernel, const TranslateOptions &options = {});

} // namespace circuit::gpu
