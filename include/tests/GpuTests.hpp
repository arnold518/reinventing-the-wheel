#pragma once
// The GPU hardware's registry tests (Part III stage 8).
#include "tests/TestRegistry.hpp"
#include <vector>

namespace circuit::gpu_test {
void appendGpuTests(std::vector<TestRegistryEntry>& entries);
// Stage 10's memory units on their own (GpuMemoryTests.cpp).
void appendGpuMemoryTests(std::vector<TestRegistryEntry>& entries);
// The integer lane against the per-lane meaning, gates and compact
// (`perOpcode` random vectors for each opcode). Throws on a difference.
void integerLaneSweep(unsigned perOpcode);
}
