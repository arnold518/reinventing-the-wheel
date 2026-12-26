#pragma once
// One component on a test bench, driven from C++: for checks, and for programs
// that play the rest of the machine (runtime/GpuHost, the experiment tools).
#include "components/IOComponent.hpp"
#include "components/selection/BuildProfile.hpp"
#include "components/selection/ComponentFamily.hpp"
#include "simulator/Simulator.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <string>

namespace circuit::accelerator::test {
void require(bool ok, const std::string& why);
BuildProfile compactProfile();
// A headless harness: one root component, every input on a wire, a 1000-tick
// step per input change and a three-step clock.
class Rig {
public:
    std::shared_ptr<IOComponent> root;
    Simulator sim;
    std::map<std::string, std::shared_ptr<WireBase>> inputs;
    SimulationTime now = 0;
    Rig(const ComponentFamily&, bool compact, ParameterMap parameters = {});
    Rig(const std::string& contract, bool compact, ParameterMap parameters = {});
    Rig(const std::string& contract, const BuildProfile& profile, ParameterMap parameters = {});
    void drive(const std::map<std::string, uint64_t>&);
    void unknown(const std::string& input);   // every bit X
    uint64_t out(const std::string&) const;
    void cycle();
private:
    void attach(std::shared_ptr<Component>);
};
}
