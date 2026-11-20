#pragma once
// The GPU's lane units (Part III stage 8b; docs/reference/gpu-instruction-set.md,
// the stage 8 record). A lane computes one thread's result of one
// instruction from its operands; the core times it (fixed latencies by
// pipeline registers, variable ones by a barrier).
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit { class ComponentCatalog; }

namespace circuit::gpu_hw {

// gpu.lane.integer: IADD3, IMAD, LEA, LOP3, SHF, ISETP, IMNMX, POPC, FLO,
// SEL, FSEL, MOV, PLOP3. Combinational.
//   in:  OPCODE[12], MODS[19], A[32], B[32], C[32], PS, PQ, PR
//   out: Y[32], PD, PD2
class GpuIntegerLane : public IOComponent {
public:
    explicit GpuIntegerLane(std::string name);
    const char* getTypeName() const override { return "GpuIntegerLane"; }
    void buildInternals(ComponentBuilder&) override;
};

// gpu.lane.fp32: FADD, FMUL, FFMA (on Part II's pipelined FP32 FMA), FSETP
// and FMNMX (on its compare unit). Clocked: every result 4 edges after
// VALID_IN (Volta's latency; the core adds FMNMX's fifth cycle).
//   in:  CLK, RST, VALID_IN, OPCODE[12], MODS[19], A[32], B[32], C[32], PS
//   out: Y[32], PD, PD2, VALID_OUT
class GpuFloatLane : public IOComponent {
public:
    explicit GpuFloatLane(std::string name);
    const char* getTypeName() const override { return "GpuFloatLane"; }
    void buildInternals(ComponentBuilder&) override;
};

void integerLanePins(IOComponent* p);
void floatLanePins(IOComponent* p);
void registerGpuParts(ComponentCatalog& catalog);

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuIntegerLane();
const ComponentFamily& gpuFloatLane();
}
