#pragma once
#include "components/selection/ComponentFamily.hpp"
#include "components/IOComponent.hpp"
#include "components/PartDelays.hpp"
#include <functional>
#include <map>
class ComponentBuilder;
namespace circuit::detail {
// Private factory for a compact part that runs its own structural gate list.
std::shared_ptr<Component> createGateListPart(const ComponentFamily&,
    const std::string&,const std::shared_ptr<BuildContext>&);
// Private control groups use the same compiler/publication owner as catalog
// parts. Their reference factory builds the existing structural blueprint.
std::shared_ptr<IOComponent> createGateListControl(const std::string& name,
    const std::string& type, IOComponent::PinInitFunction pins,
    const std::string& identity,
    std::function<std::shared_ptr<IOComponent>()> reference,
    const std::shared_ptr<BuildContext>& context);
// A private step (a part with no catalog contract, such as a float unit's
// UNPACK or NORMALIZE) as one part that runs its own compiled gate list, on
// delays proven on those gates when first built. `reference` builds the
// step's gates in the scope it is given; the program is shared by identity,
// which must name everything the step's gates depend on.
// Its delays come from the generated tables (ProvenPartDelays, key
// "step|" + identity) when the generator stored one; otherwise they are
// proven on its gates when first built.
std::shared_ptr<IOComponent> addGateListStep(ComponentBuilder& builder, const std::string& name,
    const std::string& type, IOComponent::PinInitFunction pins, const std::string& identity,
    const std::function<std::shared_ptr<IOComponent>(const std::shared_ptr<BuildContext>&)>& reference);
// For the delay-table generator (tools/timing/PartDelayTables.cpp): stored
// tables off, so every compiled part is proven on its gates; and a sink that
// receives each step's proven table by its key ("step|" + identity).
void useStoredDelays(bool use);
void recordStepDelays(std::map<std::string, PartDelays>* sink);
}
