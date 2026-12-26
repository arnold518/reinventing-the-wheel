#pragma once
// The registry entries that only check something: contract sweeps, reference
// models and infrastructure. Programs that must know every entry call
// useTestSuite() first; the visualizer and the experiments do not link these.
void useTestSuite();
