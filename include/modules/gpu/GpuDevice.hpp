#pragma once
// The GPU (Part III stage 12): the command processor, 1, 2 or 4 SMs, the
// crossbar, two L2 slices and their memory controllers; pins in GpuDevice.cpp.
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuDevice : public IOComponent {
public:
    GpuDevice(std::string name, size_t sms);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t sms_;
    std::string type_;
};

void devicePins(IOComponent* p, size_t sms);

} // namespace circuit::gpu_hw

namespace circuit::families {
// 1, 2 or 4 SMs (gpu.device.s1, .s2, .s4).
const ComponentFamily& gpuDevice(size_t sms = 2);
}
