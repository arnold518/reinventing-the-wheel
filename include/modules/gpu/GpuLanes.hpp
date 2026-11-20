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

void integerLanePins(IOComponent* p);
void registerGpuParts(ComponentCatalog& catalog);

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuIntegerLane();
}
