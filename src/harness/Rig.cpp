#include "harness/Rig.hpp"
#include "harness/TestHelpers.hpp"
#include "components/ComponentBuilder.tpp"
#include "catalog/BuiltinComponentCatalog.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include <stdexcept>

namespace circuit::accelerator::test {

void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }

BuildProfile compactProfile() {
    return BuildProfileBuilder("accelerator-compact-children")
        .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::any()))
        .unavailablePolicy(UnavailableFidelityPolicy::UseOnlyAvailableAndRecordException).build();
}

Rig::Rig(const ComponentFamily& f, bool compact, ParameterMap parameters) {
    attach(builtinComponentCatalog().createRoot(f.request("DUT", std::move(parameters)),
                                                compact ? compactProfile() : strictAllStructural()).root);
}
Rig::Rig(const std::string& contract, bool compact, ParameterMap parameters) {
    attach(builtinComponentCatalog().createRoot({contract, "DUT", std::move(parameters)},
                                                compact ? compactProfile() : strictAllStructural()).root);
}
Rig::Rig(const std::string& contract, const BuildProfile& profile, ParameterMap parameters) {
    attach(builtinComponentCatalog().createRoot({contract, "DUT", std::move(parameters)}, profile).root);
}
void Rig::attach(std::shared_ptr<Component> built) {
    root = std::dynamic_pointer_cast<IOComponent>(built);
    ComponentBuilder b(root);
    for (auto& [n, p] : root->getAllInputPins()) inputs[n] = b.addNewWireDynamic("IN_" + n, p->getWidth(), nullptr, {p});
    for (auto& [n, p] : root->getAllOutputPins()) b.addNewWireDynamic("OUT_" + n, p->getWidth(), p, {});
    sim.setHistoryRecordingEnabled(false);
    SimulationTest::scheduleInitialEventsForTree(root, sim);
    for (auto& [n, p] : inputs)
        sim.scheduleEvent(makeTestWireUpdate(0, p, TestValue(uint64_t(n == "RST" || n.ends_with("_RST")))));
    sim.advanceAndRecord(now = 1000);
    if (inputs.contains("CLK")) cycle();
    std::map<std::string, uint64_t> release;
    for (auto& [n, p] : inputs) if (n == "RST" || n.ends_with("_RST")) release[n] = 0;
    if (!release.empty()) drive(release);
}
void Rig::drive(const std::map<std::string, uint64_t>& values) {
    for (auto& [n, x] : values) sim.scheduleEvent(makeTestWireUpdate(now + 1, inputs.at(n), TestValue(x)));
    sim.advanceAndRecord(now += 1000);
}
void Rig::unknown(const std::string& n) {
    sim.scheduleEvent(makeTestWireUpdate(now + 1, inputs.at(n), TestValue(std::vector<LogicValue>(inputs.at(n)->getWidth(), LogicValue::UNKNOWN))));
    sim.advanceAndRecord(now += 1000);
}
uint64_t Rig::out(const std::string& n) const {
    auto p = root->getOutputPinDynamic(n);
    for (auto x : p->getValueAsVector()) require(x == LogicValue::LOW || x == LogicValue::HIGH, "Unknown output " + n);
    return p->getValueAsUInt64();
}
void Rig::cycle() {
    std::map<std::string, uint64_t> low, high;
    for (auto& [n, p] : inputs) if (n == "CLK" || n.ends_with("_CLK")) { low[n] = 0; high[n] = 1; }
    drive(low); drive(high); drive(low);
}

} // namespace circuit::accelerator::test
