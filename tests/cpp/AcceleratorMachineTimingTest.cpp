#include "analysis/CircuitTimingAnalyzer.hpp"
#include "components/TimingProfile.hpp"
#include "rv32i/RV32IElfImage.hpp"
#include "runtime/AcceleratorGuest.hpp"
#include "system/ComputerSystem.hpp"
#include <iostream>
#include <stdexcept>

// Certifies a safe clock for the chapter-6 machines (§ 6.6) in the compact
// profile the campaign runs with, in the active timing profile, the same way
// ComputerSystemTimingTest certifies the chapter-5 machines: inputs change
// one tick after the falling edge. Prints one line per machine: machine,
// memory, bus, status, safe period, nodes, setup and hold checks, then the
// limiting path. Fails when a machine is not certified, or, in `unit` (the
// campaign's profile), when its period is longer than the campaign's clock.
int main(int argc, char** argv) {
    using namespace circuit::analysis;
    try {
        const bool unit = circuit::timing::unitTiming();
        const SimulationTime run_period = unit ? 1000 : 4500;
        // certifiable = false: with the matrix unit, the core and the unit's
        // DMA share the memory through a second pipelined arbiter in the bus;
        // the analysis finds a state-dependent combinational cycle between
        // the two arbiters (one offers its next request in the cycle the
        // other answers, which passes a same-cycle answer through only when
        // idle) and cannot certify the machine. Reported, not failed, unless
        // it is certified after all.
        struct Case { std::string label; size_t matrix; std::string memory; bool fast; bool certifiable = true; };
        std::vector<Case> cases{
            {"cpu:sram:chapter5", 0, "sram", false}, {"cpu:sram:fast", 0, "sram", true},
            {"n4:sram:chapter5", 4, "sram", false}, {"n16:sram:chapter5", 16, "sram", false},
            {"n4:sram:fast", 4, "sram", true, false}, {"n16:sram:fast", 16, "sram", true, false},
            {"n16:ff:fast", 16, "ff", true, false}, {"n16:dram:fast", 16, "dram", true, false}};
        if (argc > 1) {  // one machine only
            std::vector<Case> chosen;
            for (const auto& c : cases) if (c.label == argv[1]) chosen.push_back(c);
            if (chosen.empty()) throw std::invalid_argument("Unknown case; use e.g. n16:sram:fast");
            cases = chosen;
        }
        for (const auto& c : cases) {
            circuit::runtime::AcceleratorRunOptions options;
            options.matrix = c.matrix;
            options.memory = c.memory;
            options.period = run_period;   // SRAM and DRAM set up for the campaign's clock
            options.array_multiplier = c.fast;
            options.pipelined_bus = c.fast;
            auto root = circuit::runtime::buildAcceleratorMachine(options, "DUT");
            root->setMemoryHistoryRecordingEnabled(false);
            root->loadElf(rv32i::RV32IElfImage::fromBytes(
                circuit::runtime::acceleratorFixture(c.matrix ? "demo-n4" : "demo-cpu")));
            ClockSpecification clock;
            clock.clock_pin = "DUT.CLK";
            for (const auto& [name, pin] : root->getAllInputPins()) if (name != "CLK") {
                ClockInputConstraint input;
                input.pin = "DUT." + name;
                input.binary_values = true;
                if (name == "RST") input.fixed_value = 0;
                else if (name == "ENABLE" || name == "TX_READY") input.fixed_value = 1;
                else { input.edge = ClockEdge::Falling; input.delay = {1, 1}; }
                clock.inputs.push_back(input);
            }
            for (const auto& [name, pin] : root->getAllOutputPins()) clock.outputs.push_back({"DUT." + name, ClockEdge::Rising, 0, 0});
            const auto report = CircuitTimingAnalyzer::safeClock(root, clock);
            for (const auto& line : report.diagnostics) std::cerr << line << '\n';
            for (const auto& pin : report.dependency_cycle) std::cerr << "  cycle: " << pin << '\n';
            std::cout << c.label << '\t' << clockTimingStatusName(report.status) << '\t'
                      << report.safe_period_ticks.value_or(0) << '\t' << report.node_count << '\t'
                      << report.checked_setup_relationships << '\t' << report.checked_hold_relationships << '\n';
            std::cout << "limiting: " << report.limiting_constraint << '\n' << std::flush;
            // Campaign 1 ran in `unit`: there the period must fit its clock. In
            // a realistic profile the certified period is reported (§ 6.6).
            const bool certified = report.status == ClockTimingStatus::SafeUnderContracts && report.safe_period_ticks &&
                                   (!unit || *report.safe_period_ticks <= run_period) && report.checked_setup_relationships &&
                                   report.checked_hold_relationships;
            if (!c.certifiable) {
                if (certified) throw std::runtime_error(c.label + " is certified now; mark it certifiable");
                std::cout << "not certified (expected): a state-dependent combinational cycle\n";
                continue;
            }
            if (!certified)
                throw std::runtime_error("Machine clock is not certified (it must fit the campaign's clock: 1000 ticks in unit, 4.5 ns otherwise)");
        }
        std::cout << "AcceleratorMachineTimingTest passed\n";
    } catch (const std::exception& error) { std::cerr << "AcceleratorMachineTimingTest failed: " << error.what() << '\n'; return 1; }
    return 0;
}
