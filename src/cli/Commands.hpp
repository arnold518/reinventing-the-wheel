#pragma once
// The commands behind `circuitsim measure WHAT`: each takes its own options
// (argv[0] is skipped), prints JSON and returns the exit status.
int measureRV32I(int argc, char** argv);
int measureSystem(int argc, char** argv);
int measureAccelerator(int argc, char** argv);
int measureFloat(int argc, char** argv);
int measureGpu(int argc, char** argv);
int measureCaches(int argc, char** argv);
