#pragma once
// The GPU (Part III stage 12): the command processor, two SMs, the crossbar,
// two L2 slices and their memory controllers; pins in GpuDevice.cpp.
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuDevice : public IOComponent {
public:
    explicit GpuDevice(std::string name);
    const char* getTypeName() const override { return "GpuDevice"; }
    void buildInternals(ComponentBuilder&) override;
};

void devicePins(IOComponent* p);

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuDevice();
}
