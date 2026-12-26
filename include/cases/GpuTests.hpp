#pragma once
// The GPU hardware's registry tests (Part III stage 8).
#include "gpu/GpuReferenceSimulator.hpp"
#include "cases/AcceleratorTests.hpp"
#include "harness/GpuUnitRun.hpp"
#include "cases/CaseRegistry.hpp"

#include <memory>
#include <string>
#include <vector>

class IOComponent;

namespace circuit::gpu_test {
void appendGpuTests(std::vector<circuit::cases::CaseFactory>& entries);
// Stage 10's memory units on their own (GpuMemoryTests.cpp).
void appendGpuMemoryTests(std::vector<circuit::cases::CaseFactory>& entries);
// Stage 12's whole programs on the GPU (tests/cpp/suite/GpuDeviceTests.cpp).
void appendGpuDeviceTests(std::vector<circuit::cases::CaseFactory>& entries);
// The first input of `root` that one of `outputs` depends on through parts
// that are not registers, or "" (the register rule; GpuTests.cpp).
std::string combinationalSource(const std::shared_ptr<IOComponent>& root, const std::vector<std::string>& outputs, size_t& walked);
// The tensor unit alone against GpuTensorStep.hpp's rule (GpuMemoryTests.cpp).
void tensorUnitCheck(const std::string& level, unsigned steps);
// The integer lane against the per-lane meaning, gates and compact
// (`perOpcode` random vectors for each opcode). Throws on a difference.
void integerLaneSweep(unsigned perOpcode);
}
