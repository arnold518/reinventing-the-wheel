// Part III, P1 and P7: what one part costs to simulate, as a basis for sizing
// the GPU. Builds one part at a fidelity level, drives every input with new
// random values at every clock edge (a GPU lane is busy every cycle), and
// reports parts, build time, memory, events and host time per cycle, with or
// without the wire history the visualizer keeps.
//
//   gpu_cost_probe CONTRACT LEVEL [--cycles N] [--history] [--contracts]
//                  [--gate-subtree PATH] [--compare] [--param KEY=VALUE]...
//
// LEVEL: gate (every part structural), logic (the Logic preset), block (the
// prototype middle level: structure kept, each float step and each register
// one part), compact (the behavioral form wherever one exists).
// --gate-subtree keeps one subtree at gates inside a block build.
// --compare also builds the part at gate level, drives both alike and
// requires equal outputs after every cycle.
// Prints one JSON object. Run one probe at a time under a memory cap.
#include "components/IOComponent.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/FidelityPresets.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "simulator/Simulator.hpp"
#include "tests/AcceleratorTests.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <string>

namespace {
using circuit::accelerator::test::Rig;

double rssMegabytes() {
    std::ifstream status("/proc/self/status");
    for (std::string line; std::getline(status, line);)
        if (line.rfind("VmRSS:", 0) == 0) return std::stod(line.substr(6)) / 1024.0;
    return 0;
}
size_t countParts(const std::shared_ptr<Component>& c) {
    size_t n = 1;
    for (const auto& child : c->getChildren()) n += countParts(child);
    return n;
}
void countContracts(const std::shared_ptr<Component>& c, std::map<std::string, size_t>& counts) {
    const auto& m = c->getInstanceMetadata();
    counts[m && !m->contract_id.empty() ? m->contract_id : std::string("(") + c->getTypeName() + ")"]++;
    for (const auto& child : c->getChildren()) countContracts(child, counts);
}
size_t countLeaves(const std::shared_ptr<Component>& c) {
    if (c->getChildren().empty()) return 1;
    size_t n = 0;
    for (const auto& child : c->getChildren()) n += countLeaves(child);
    return n;
}
bool registerStorage(const std::string& id) {
    return id.starts_with("storage.register.") || id.starts_with("storage.register-file.") || id == "rv32i.register-file" ||
           id == "rv32f.register-file" || id == "storage.state-bit" || id == "memory.ff.cell";
}
// The prototype middle level: every part structural, except each float step
// and each register, which run as one part.
circuit::BuildProfile blockProfile(const std::optional<std::string>& gate_subtree) {
    using namespace circuit;
    BuildProfileBuilder b("fidelity-block-prototype");
    b.addRule(preferFidelity(Fidelity::Structural, ProfileSelector::any(), "block: structure"));
    b.addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::contract("float.step"), "block: a step is one part"));
    for (const auto& contract : builtinComponentCatalog().contracts())
        if (registerStorage(contract.id))
            b.addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::contract(contract.id), "block: a register is one part"));
    if (gate_subtree) b.addRule(preferFidelity(Fidelity::Structural, ProfileSelector::subtree(*gate_subtree), "block: this subtree at gates"));
    b.unavailablePolicy(UnavailableFidelityPolicy::UseOnlyAvailableAndRecordException);
    return b.build();
}
std::unique_ptr<Rig> build(const std::string& contract, const std::string& level, const circuit::ParameterMap& parameters,
                           const std::optional<std::string>& gate_subtree) {
    using namespace circuit;
    if (level == "gate") return std::make_unique<Rig>(contract, false, parameters);
    if (level == "compact") return std::make_unique<Rig>(contract, true, parameters);
    if (level == "logic") return std::make_unique<Rig>(contract, fidelityPreset("logic", builtinComponentCatalog()), parameters);
    if (level == "block") return std::make_unique<Rig>(contract, blockProfile(gate_subtree), parameters);
    throw std::invalid_argument("level is gate, logic, block or compact");
}
}  // namespace

int main(int argc, char** argv) {
    using clock = std::chrono::steady_clock;
    try {
        if (argc < 3) throw std::invalid_argument("Usage: gpu_cost_probe CONTRACT gate|logic|block|compact [options]");
        const std::string contract = argv[1], level = argv[2];
        size_t cycles = 200;
        bool history = false, contracts = false, compare = false;
        std::optional<std::string> gate_subtree;
        circuit::ParameterMap parameters;
        for (int i = 3; i < argc; ++i) {
            const std::string key = argv[i];
            if (key == "--cycles" && i + 1 < argc) cycles = std::stoul(argv[++i]);
            else if (key == "--history") history = true;
            else if (key == "--contracts") contracts = true;
            else if (key == "--compare") compare = true;
            else if (key == "--gate-subtree" && i + 1 < argc) gate_subtree = argv[++i];
            else if (key == "--param" && i + 1 < argc) {
                const std::string kv = argv[++i];
                const auto eq = kv.find('=');
                if (eq == std::string::npos) throw std::invalid_argument("--param KEY=VALUE");
                parameters[kv.substr(0, eq)] = kv.substr(eq + 1);
            } else throw std::invalid_argument("unknown argument " + key);
        }
        const double rss_start = rssMegabytes();
        const auto t0 = clock::now();
        auto rig = build(contract, level, parameters, gate_subtree);
        const double build_s = std::chrono::duration<double>(clock::now() - t0).count();
        const double rss_built = rssMegabytes();
        rig->sim.setHistoryRecordingEnabled(history);
        if (contracts) {
            std::map<std::string, size_t> counts;
            countContracts(rig->root, counts);
            for (const auto& [id, n] : counts) std::cerr << n << " " << id << "\n";
        }
        std::unique_ptr<Rig> gates = compare ? build(contract, "gate", parameters, std::nullopt) : nullptr;

        std::vector<std::string> data;
        for (const auto& [name, wire] : rig->inputs)
            if (name != "CLK" && !name.ends_with("_CLK") && name != "RST" && !name.ends_with("_RST")) data.push_back(name);
        const bool clocked = rig->inputs.contains("CLK");
        std::mt19937_64 rng(1);
        size_t compared = 0;
        double gate_s = 0;
        auto step = [&] {
            std::map<std::string, uint64_t> values;
            for (const auto& name : data) values[name] = rng();
            rig->drive(values);
            rig->cycle();
            if (gates) {
                const auto g0 = clock::now();
                gates->drive(values);
                gates->cycle();
                gate_s += std::chrono::duration<double>(clock::now() - g0).count();
                for (const auto& [name, pin] : rig->root->getAllOutputPins()) {
                    const auto mine = pin->getValueAsVector(), theirs = gates->root->getOutputPinDynamic(name)->getValueAsVector();
                    if (mine != theirs)
                        throw std::runtime_error(level + " differs from gates at output " + name + " after cycle " + std::to_string(compared));
                }
                ++compared;
            }
        };
        for (int i = 0; i < 5; ++i) step();   // past reset and the first fill
        rig->sim.resetPerformanceCounters();
        const double rss_before = rssMegabytes();
        const auto t1 = clock::now();
        gate_s = 0;
        for (size_t i = 0; i < cycles; ++i) step();
        const double run_s = std::chrono::duration<double>(clock::now() - t1).count() - gate_s;
        const auto& c = rig->sim.getPerformanceCounters();
        const double rss_after = rssMegabytes();
        std::cout << "{\"contract\": \"" << contract << "\", \"level\": \"" << level << "\""
                  << (gate_subtree ? ", \"gate_subtree\": \"" + *gate_subtree + "\"" : std::string())
                  << ", \"history\": " << (history ? "true" : "false") << ", \"clocked\": " << (clocked ? "true" : "false")
                  << ", \"parts\": " << countParts(rig->root) << ", \"leaves\": " << countLeaves(rig->root)
                  << ", \"build_s\": " << build_s << ", \"rss_start_mb\": " << rss_start << ", \"rss_built_mb\": " << rss_built
                  << ", \"cycles\": " << cycles << ", \"run_s\": " << run_s
                  << ", \"us_per_cycle\": " << 1e6 * run_s / double(cycles)
                  << ", \"cycles_per_s\": " << double(cycles) / run_s
                  << ", \"events_per_cycle\": " << double(c.processed_events) / double(cycles)
                  << ", \"evaluations_per_cycle\": " << double(c.processed_component_evaluations) / double(cycles)
                  << ", \"us_per_event\": " << (c.processed_events ? 1e6 * run_s / double(c.processed_events) : 0.0)
                  << ", \"history_kb_per_cycle\": " << (compare ? 0.0 : 1024.0 * (rss_after - rss_before) / double(cycles))
                  << ", \"compared_cycles\": " << compared << ", \"rss_end_mb\": " << rss_after << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "gpu_cost_probe: " << e.what() << "\n";
        return 1;
    }
}
