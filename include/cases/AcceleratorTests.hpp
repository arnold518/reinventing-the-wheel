#pragma once
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include "components/selection/BuildProfile.hpp"
#include "simulator/Simulator.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "harness/Rig.hpp"

namespace circuit::cases { struct CaseFactory; }
// Chapter 6 tests and recorded scenarios (accelerator parts, device, machine).
void appendAcceleratorTests(std::vector<circuit::cases::CaseFactory>&);

namespace circuit::accelerator::test {
int64_t signExtend(uint64_t value, size_t width);
uint64_t referenceProduct(uint64_t a, uint64_t b, bool signed_a, bool signed_b, size_t width);
int8_t referenceRequantize(int32_t acc, uint16_t scale, unsigned shift, bool relu);
void appendStageOneTwo(std::vector<circuit::cases::CaseFactory>&);
void appendDeviceTests(std::vector<circuit::cases::CaseFactory>&);
void appendMachineTests(std::vector<circuit::cases::CaseFactory>&);
}
