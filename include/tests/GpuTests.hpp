#pragma once
// The GPU hardware's registry tests (Part III stage 8).
#include "gpu/GpuReferenceSimulator.hpp"
#include "tests/AcceleratorTests.hpp"
#include "tests/TestRegistry.hpp"

#include <memory>
#include <string>
#include <vector>

class IOComponent;

namespace circuit::gpu_test {
void appendGpuTests(std::vector<TestRegistryEntry>& entries);
// Stage 10's memory units on their own (GpuMemoryTests.cpp).
void appendGpuMemoryTests(std::vector<TestRegistryEntry>& entries);
// Stage 12's whole programs on the GPU (GpuDeviceTests.cpp).
void appendGpuDeviceTests(std::vector<TestRegistryEntry>& entries);
// The first input of `root` that one of `outputs` depends on through parts
// that are not registers, or "" (the register rule; GpuTests.cpp).
std::string combinationalSource(const std::shared_ptr<IOComponent>& root, const std::vector<std::string>& outputs, size_t& walked);
// The tensor unit alone against GpuTensorStep.hpp's rule (GpuMemoryTests.cpp).
void tensorUnitCheck(const std::string& level, unsigned steps);
// One launch on a sub-partition or an SM against a test memory that answers
// each request `latency` cycles after taking it (a line fill on an SM with
// its 8 words in order), for `gpu_experiment` (campaign 3). `memory` holds
// the result; the cycles leave out resets and constant writes.
struct UnitRun {
    uint64_t cycles = 0, dispatches = 0, requests = 0, fills = 0, hits = 0, misses = 0;
};
UnitRun runSubPartitionLaunch(circuit::accelerator::test::Rig& rig, size_t warps, size_t threads, const circuit::gpu::Program& program,
                              const circuit::gpu::KernelLaunch& launch, circuit::gpu::GlobalMemory& memory, int latency);
UnitRun runSmLaunch(circuit::accelerator::test::Rig& rig, size_t subPartitions, size_t warps, size_t threads, const circuit::gpu::Program& program,
                    const circuit::gpu::KernelLaunch& launch, circuit::gpu::GlobalMemory& memory, int latency);
// The integer lane against the per-lane meaning, gates and compact
// (`perOpcode` random vectors for each opcode). Throws on a difference.
void integerLaneSweep(unsigned perOpcode);
}
