#pragma once
// Kernels on one GPU unit (a SIMT core, a sub-partition or an SM), with the
// memory and the instruction store played from C++. A run records what each
// warp dispatched, to compare with the reference simulator.
#include "gpu/GpuReferenceSimulator.hpp"
#include "harness/Rig.hpp"
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace circuit::gpu_test {
using circuit::accelerator::test::Rig;

struct Retired {
    uint32_t pc;
    uint64_t exec;
    bool operator==(const Retired&) const = default;
};

using WarpKey = std::pair<uint64_t, unsigned>;

using Trace = std::map<WarpKey, std::vector<Retired>>;
using ReferenceTrace = std::map<WarpKey, std::vector<gpu::Retirement>>;

std::string readText(const std::string& path);
// One clock period with time for the longest paths to settle.
void tick(Rig& rig);
// Constant bank 0 as the reference simulator fills it.
std::vector<uint32_t> constantBank(const gpu::KernelLaunch& launch);
// How often a warp state view was compared with the reference.
extern uint64_t warpViewChecks;

// Every warp of the launch on a core, one after another; returns the cycles.
uint64_t runOnCore(Rig& rig, size_t W, const gpu::Program& program, const gpu::KernelLaunch& launch, gpu::GlobalMemory& mem, Trace& trace,
                   const ReferenceTrace* reference = nullptr);
struct SubPartitionRun {
    uint64_t cycles = 0, dispatches = 0, requests = 0, fetches = 0;
};

SubPartitionRun runOnSubPartition(Rig& rig, size_t N, size_t W, const gpu::Program& program, const gpu::KernelLaunch& launch, gpu::GlobalMemory& mem,
                                  Trace& trace, int latency, const ReferenceTrace* reference);
struct SmRun {
    uint64_t cycles = 0, dispatches = 0, requests = 0, fills = 0, hits = 0, misses = 0;
};

SmRun runOnSm(Rig& rig, size_t SP, size_t N, size_t W, const gpu::Program& program, const gpu::KernelLaunch& launch, gpu::GlobalMemory& mem,
              Trace& trace, int latency, const ReferenceTrace* reference);

// One launch on a sub-partition or an SM against a test memory that answers
// each request `latency` cycles after taking it (a line fill on an SM with
// its 8 words in order), for `circuitsim measure gpu` (campaign 3). `memory` holds
// the result; the cycles leave out resets and constant writes.
struct UnitRun {
    uint64_t cycles = 0, dispatches = 0, requests = 0, fills = 0, hits = 0, misses = 0;
};
UnitRun runSubPartitionLaunch(circuit::accelerator::test::Rig& rig, size_t warps, size_t threads, const circuit::gpu::Program& program,
                              const circuit::gpu::KernelLaunch& launch, circuit::gpu::GlobalMemory& memory, int latency);
UnitRun runSmLaunch(circuit::accelerator::test::Rig& rig, size_t subPartitions, size_t warps, size_t threads, const circuit::gpu::Program& program,
                    const circuit::gpu::KernelLaunch& launch, circuit::gpu::GlobalMemory& memory, int latency);
}
