#pragma once
// A GPU memory controller (Part III stage 12); pins and behavior in
// GpuMemoryController.cpp.
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuMemoryController : public IOComponent {
public:
    explicit GpuMemoryController(std::string name);
    const char* getTypeName() const override { return "GpuMemoryController"; }
    void buildInternals(ComponentBuilder&) override;
};

void memoryControllerPins(IOComponent* p);

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuMemoryController();
}
