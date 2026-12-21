#pragma once
// The GPU's command processor, block dispatcher and copy engine (Part III
// stage 12); pins and behavior in GpuCommandProcessor.cpp.
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuCommandProcessor : public IOComponent {
public:
    GpuCommandProcessor(std::string name, size_t sms);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t sms_;
    std::string type_;
};

void commandProcessorPins(IOComponent* p, size_t sms);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: 1, 2 or 4 SMs.
const ComponentFamily& gpuCommandProcessor(size_t sms);
}
