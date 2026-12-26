#pragma once
// Chapter 7 (floating point) tests: sweeps of every block and unit against
// the bit-exact reference (include/fp/FloatReference.hpp) on both forms,
// and the recorded scenarios the pages show.
#include "cases/TestRegistry.hpp"
#include <vector>

namespace circuit::floating::test {
void appendFloatTests(std::vector<TestRegistryEntry>& entries);
}
