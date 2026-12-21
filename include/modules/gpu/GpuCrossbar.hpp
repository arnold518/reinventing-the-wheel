#pragma once
// The GPU's crossbar between SMs and L2 slices (Part III stage 12); pins in
// GpuCrossbar.cpp.
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuCrossbar : public IOComponent {
public:
    GpuCrossbar(std::string name, size_t sms, size_t slices);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t sms_, slices_;
    std::string type_;
};

void crossbarPins(IOComponent* p, size_t sms, size_t slices);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: 2 or 4 SMs, 2 slices.
const ComponentFamily& gpuCrossbar(size_t sms, size_t slices);
}
