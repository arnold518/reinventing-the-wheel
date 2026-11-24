#pragma once
// gpu.unit.tensor (Part III stage 11; the stage 11 record): one HMMA step
// for a 32-thread warp (include/gpu/GpuTensorStep.hpp) on Part II's
// 4 x 4 x 4 tensor core. The step's 32 results are two 4 x 4 tiles, given
// to the tensor core on two edges; D is held with DONE until TAKE.
//   in:  CLK, RST, START, TAKE, TILE[3] (HMMA's q),
//        A_t, B_t, C_t [32] for t < 32 (held by the sender from START to DONE)
//   out: D_t [32] for t < 32, DONE, BUSY
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuTensorUnit : public IOComponent {
public:
    explicit GpuTensorUnit(std::string name);
    const char* getTypeName() const override { return "GpuTensorUnit"; }
    void buildInternals(ComponentBuilder&) override;
};

void tensorUnitPins(IOComponent* p);

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuTensorUnit();
}
