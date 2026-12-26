// Runs one registry entry and writes what it did as one JSON object:
//
//   CaseBaseline NAME OUTPUT.json
//
// pass or fail, the simulated end time, the event counters, the number of
// checkpoints with a hash of their times and texts, a hash of the circuit
// (names, types, pins, widths) and a hash of every pin and wire value at the
// end. tools/case-baseline.py runs every entry and compares two recordings: a
// reorganization of the code must leave all of this unchanged.
//
// An entry that builds its circuits inside its own checks exposes no root
// here; for those only the result and the printed text (kept by the tool) are
// compared.
#include "basic/Pin.hpp"
#include "basic/Wire.hpp"
#include "components/IOComponent.hpp"
#include "simulator/Simulator.hpp"
#include "cases/CaseRegistry.hpp"
#include "suite/Suite.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <unordered_set>

namespace {
struct Hash {
    uint64_t value = 1469598103934665603ull;
    void byte(uint8_t b) { value = (value ^ b) * 1099511628211ull; }
    void number(uint64_t n) { for (int i = 0; i < 8; ++i) byte(uint8_t(n >> (8 * i))); }
    void text(const std::string& s) { for (const char c : s) byte(uint8_t(c)); byte(0xff); }
    std::string hex() const { std::ostringstream o; o << std::hex << std::setw(16) << std::setfill('0') << value; return o.str(); }
};
struct Circuit {
    Hash structure, values;
    size_t components = 0, pins = 0, wires = 0;
    std::unordered_set<const WireBase*> seen;
    void wire(const std::shared_ptr<WireBase>& w) {
        if (!w || !seen.insert(w.get()).second) return;
        ++wires;
        structure.number(w->getWidth());
        values.number(w->packed().value);
        values.number(w->packed().unknown);
    }
    void visit(const std::shared_ptr<Component>& c) {
        ++components;
        structure.text(c->getName());
        structure.text(c->getTypeName());
        for (const auto& w : c->getAllWires()) wire(w);
        if (const auto io = std::dynamic_pointer_cast<IOComponent>(c))
            for (const auto* group : {&io->getAllInputPins(), &io->getAllOutputPins()})
                for (const auto& [name, pin] : *group) {
                    ++pins;
                    structure.text(name);
                    structure.number(pin->getWidth());
                    values.number(pin->packed().value);
                    values.number(pin->packed().unknown);
                    wire(pin->getExternalWireBase());
                    wire(pin->getInternalWireBase());
                }
        structure.number(c->getChildren().size());
        for (const auto& child : c->getChildren()) visit(child);
    }
};
}

int main(int argc, char** argv) {
    useTestSuite();
    if (argc != 3) {
        std::cerr << "Usage: CaseBaseline NAME OUTPUT.json\n";
        return 2;
    }
    const auto test = circuit::cases::create(argv[1]);
    if (!test) {
        std::cerr << "Unknown test: " << argv[1] << '\n';
        return 2;
    }
    const bool passed = test->run();
    std::ostringstream out;
    out << "{\"passed\": " << (passed ? "true" : "false");
    const auto checkpoints = test->getCheckpoints();
    Hash marks;
    for (const auto& c : checkpoints) {
        marks.number(uint64_t(c.time));
        marks.text(c.label);
        marks.text(c.detail);
        marks.number(c.row_index);
    }
    out << ", \"checkpoints\": " << checkpoints.size() << ", \"checkpoint_hash\": \"" << marks.hex() << '"';
    if (const auto* sim = test->getSimulator()) {
        const auto& n = sim->getPerformanceCounters();
        out << ", \"end_time\": " << sim->getCurrentTime() << ", \"processed_events\": " << n.processed_events
            << ", \"wire_updates\": " << n.processed_wire_updates << ", \"evaluations\": " << n.processed_component_evaluations;
    }
    if (const auto root = test->getRoot()) {
        Circuit circuit;
        circuit.visit(root);
        out << ", \"components\": " << circuit.components << ", \"pins\": " << circuit.pins << ", \"wires\": " << circuit.wires
            << ", \"structure\": \"" << circuit.structure.hex() << "\", \"values\": \"" << circuit.values.hex() << '"';
    }
    out << "}\n";
    std::ofstream file(argv[2]);
    file << out.str();
    file.close();
    return !file ? 2 : passed ? 0 : 1;
}
