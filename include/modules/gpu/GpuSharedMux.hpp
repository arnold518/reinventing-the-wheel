#pragma once
// Joins P sub-partitions' shared ports into the shared memory's port
// (Part III stage 11); pins in GpuSharedMux.cpp.
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuSharedMux : public IOComponent {
public:
    GpuSharedMux(std::string name, size_t ports, size_t threads);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t ports_, threads_;
    std::string type_;
};

void sharedMuxPins(IOComponent* p, size_t ports, size_t threads);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instance: 4 ports of 8 threads.
const ComponentFamily& gpuSharedMux(size_t ports, size_t threads);
}
