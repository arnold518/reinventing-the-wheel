// The GPU's reference simulator (Part III stage 7a): runs a program in the
// machine code of docs/reference/gpu-instruction-set.md over a grid of
// threads, warp by warp, and checks the dependency rules the translator must
// keep (stall counts and dependency barriers).
//
// It is the instruction set's meaning, not a model of the hardware's speed:
// blocks run one after another, the warps of a block take turns one
// instruction at a time, and each warp keeps its own cycle count from the
// control bits and the latencies below. Memory accesses of one warp
// instruction take effect lane by lane in lane order.
#pragma once

#include "gpu/GpuAssembler.hpp"

#include <cstdint>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace circuit::gpu {

struct Dim3 {
    uint32_t x = 1, y = 1, z = 1;
    uint64_t count() const { return uint64_t(x) * y * z; }
};

// Constant bank 0 (docs/reference/gpu-instruction-set.md §2).
inline constexpr uint32_t CONST_BLOCK_DIM = 0x00;
inline constexpr uint32_t CONST_GRID_DIM = 0x0c;
inline constexpr uint32_t CONST_STACK_POINTER = 0x28;
inline constexpr uint32_t CONST_PARAMS = 0x160;
inline constexpr uint32_t CONST_BANK_BYTES = 0x10000;
// Generic-address windows (ours): an address in a window reaches shared or
// local memory, any other address global memory.
inline constexpr uint32_t SHARED_WINDOW = 0xFF000000u;
inline constexpr uint32_t LOCAL_WINDOW = 0xFE000000u;
inline constexpr uint32_t WINDOW_BYTES = 0x01000000u;
// NVIDIA's canonical FP32 NaN (as remembered; not yet checked against a source).
inline constexpr uint32_t CANONICAL_NAN = 0x7fffffffu;

// The GPU's own memory (decision D4), byte-addressed from 0.
class GlobalMemory {
public:
    explicit GlobalMemory(uint32_t bytes) : bytes_(bytes, 0) {}
    // A bump allocator from 0x1000 (address 0 stays unused, as a null pointer).
    uint32_t allocate(uint32_t bytes, uint32_t alignment = 256);
    void write(uint32_t address, const void *data, size_t size);
    void read(uint32_t address, void *data, size_t size) const;
    template <class T> void store(uint32_t address, const std::vector<T> &values) {
        write(address, values.data(), values.size() * sizeof(T));
    }
    template <class T> std::vector<T> load(uint32_t address, size_t count) const {
        std::vector<T> v(count);
        read(address, v.data(), count * sizeof(T));
        return v;
    }
    uint32_t size() const { return uint32_t(bytes_.size()); }
    std::vector<uint8_t> &bytes() { return bytes_; }
    const std::vector<uint8_t> &bytes() const { return bytes_; }

private:
    std::vector<uint8_t> bytes_;
    uint32_t next_ = 0x1000;
};

struct KernelLaunch {
    Dim3 grid, block;
    uint32_t sharedBytes = 0;
    uint32_t localBytesPerThread = 0;
    std::vector<uint8_t> params; // copied to c[0x0][0x160]
    // Appends a parameter aligned to its size.
    template <class T> KernelLaunch &param(T value) {
        while (params.size() % sizeof(T)) params.push_back(0);
        const size_t at = params.size();
        params.resize(at + sizeof(T));
        std::memcpy(params.data() + at, &value, sizeof(T));
        return *this;
    }
};

// Cycles a variable-latency instruction takes in the reference simulator.
// They set only each warp's cycle count (SR_CLOCKLO) and the time a
// dependency barrier is released; values from Jia et al. 2018 where they
// measured one, placeholders otherwise.
struct VariableLatencies {
    unsigned global = 200;     // LDG/STG/LD/ST (L1 hit 28, L2 hit ~193, miss 375)
    unsigned shared = 19;      // LDS/STS
    unsigned local = 28;       // LDL/STL (an L1 hit)
    unsigned constant = 27;    // LDC (L1 constant broadcast)
    unsigned atomicGlobal = 36;
    unsigned atomicShared = 6;
    unsigned sfu = 14;         // MUFU, FLO
    unsigned popc = 10;
    unsigned divSqrt = 30;     // FDIV, FSQRT: our iterative unit (placeholder)
    unsigned other = 6;        // everything else without a measured fixed latency (placeholder)
};

// One issued warp instruction and what it wrote, for comparing hardware
// with the reference simulator instruction by instruction.
struct Retirement {
    uint32_t block[3] = {0, 0, 0};
    unsigned warp = 0;
    uint32_t pc = 0;
    Op op = Op::NOP;
    uint64_t active = 0;            // threads issuing the instruction
    uint64_t exec = 0;              // of those, the ones whose guard held
    uint64_t cycle = 0;             // the warp's issue cycle
    std::vector<uint8_t> registers; // registers written (in order)
    std::vector<uint8_t> predicates;
    // For each executing lane (lowest first): its values of `registers`, then
    // of `predicates` (0 or 1).
    std::vector<uint32_t> values;
};

struct ReferenceOptions {
    unsigned warpSize = 32;           // 4, 8, 16, 32 or 64
    bool checkDependencies = true;    // report reads and writes the control bits do not protect
    Binary binary = Binary::Pascal;   // which reconvergence instructions are allowed
    uint64_t maxWarpInstructions = 100'000'000;
    VariableLatencies latencies;
    std::function<void(const Retirement &)> onRetire; // called after every issued instruction
};

struct RunStats {
    uint64_t blocks = 0, warps = 0;
    uint64_t warpInstructions = 0;   // instructions issued, per warp
    uint64_t threadInstructions = 0; // lanes that executed them (active and guard true)
    uint64_t maxWarpCycles = 0;      // the largest per-warp cycle count at its end
};

struct SimulationError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Runs the kernel to completion. Throws SimulationError (naming the block,
// warp, address and instruction) for a dependency violation, an access
// outside a memory space or misaligned, an instruction the chosen binary does
// not have, a malformed reconvergence stack, running past the program, or the
// instruction limit.
RunStats runKernel(const Program &program, const KernelLaunch &launch, GlobalMemory &memory,
                   const ReferenceOptions &options = {});

} // namespace circuit::gpu
