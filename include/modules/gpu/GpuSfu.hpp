#pragma once
// gpu.unit.sfu (Part III stage 11): MUFU.EX2, MUFU.LG2 and MUFU.RSQ by the
// rule of include/gpu/GpuSpecialFunction.hpp; the slow unit's pins and
// handshake (DONE one edge after START, held until TAKE).
//   in:  CLK, RST, START, TAKE, OPCODE[12], MODS[19], A[32], B[32]
//   out: Y[32], DONE, BUSY
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuSfu : public IOComponent {
public:
    explicit GpuSfu(std::string name);
    const char* getTypeName() const override { return "GpuSfu"; }
    void buildInternals(ComponentBuilder&) override;
};

void sfuPins(IOComponent* p);

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuSfu();
}
