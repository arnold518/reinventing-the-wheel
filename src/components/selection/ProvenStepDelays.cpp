#include "components/selection/ProvenPartDelays.hpp"
#include "components/TimingProfile.hpp"
#include <map>
#include <sstream>
#include <stdexcept>

namespace circuit {
namespace {

// The named steps' tables (the Block fidelity's single parts), one text per
// timing profile, written by part_delay_tables --write-steps. They are data,
// not code: hundreds of table-building functions made the optimized
// WebAssembly build misbehave (2026-11-22), and a text costs the compiler
// almost nothing.
const char* const UNIT_STEPS =
#include "ProvenStepDelays.generated.inc"
    ;
const char* const EMBEDDED_STEPS =
#include "ProvenStepDelays.embedded.generated.inc"
    ;
const char* const DESKTOP_STEPS =
#include "ProvenStepDelays.desktop.generated.inc"
    ;

// A line "step|IDENTITY" starts a table; each following line
// "\tINPUT\tOUTPUT\tMIN\tMAX" is one of its arcs.
std::map<std::string, PartDelays> parse(const char* text) {
    std::map<std::string, PartDelays> tables;
    std::istringstream in(text);
    std::string line;
    PartDelays* current = nullptr;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        if (line.rfind("step|", 0) == 0) {
            current = &tables[line];
            current->evidence = "proven on the step's gates by part_delay_tables --write-steps";
            continue;
        }
        if (!current || line[0] != '\t') throw std::logic_error("ProvenStepDelays: malformed line: " + line);
        std::istringstream fields(line);
        PartDelays::Arc arc;
        if (!(fields >> arc.input >> arc.output >> arc.delay.minimum >> arc.delay.maximum))
            throw std::logic_error("ProvenStepDelays: malformed arc: " + line);
        current->arcs.push_back(arc);
    }
    return tables;
}

} // namespace

const PartDelays* provenStepDelays(const std::string& key) {
    static const auto unit = parse(UNIT_STEPS);
    static const auto embedded = parse(EMBEDDED_STEPS);
    static const auto desktop = parse(DESKTOP_STEPS);
    const auto& profile = timing::activeTimingProfile().name;
    const auto* tables = profile == "unit" ? &unit : profile == "embedded" ? &embedded : profile == "desktop" ? &desktop : nullptr;
    if (!tables) return nullptr;
    const auto found = tables->find(key);
    return found == tables->end() ? nullptr : &found->second;
}

} // namespace circuit
