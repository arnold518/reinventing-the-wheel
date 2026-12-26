#include "harness/RV32ISystemAnswerSheetRun.hpp"
#include "workloads/RV32IProgramCases.hpp"

#include "basic/Wire.hpp"
#include "components/Component.hpp"
#include "components/ComponentBuilder.hpp"
#include "components/IOComponent.hpp"
#include "catalog/BuiltinComponentCatalog.hpp"
#include "modules/rv32i/RV32IReferenceSystem.hpp"
#include "modules/rv32i/RV32ISingleCycleSystem.hpp"
#include "rv32i/RV32IInstructionOracle.hpp"
#include "rv32i/RV32IProgram.hpp"
#include "simulator/Event.hpp"
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void drive(Simulator& sim, SimulationTime time, const std::shared_ptr<Wire<>>& wire, bool value) {
    sim.scheduleEvent(std::make_shared<WireUpdateEvent>(time, wire, value ? LogicValue::HIGH : LogicValue::LOW));
}

void scheduleClockCycle(Simulator& sim, SimulationTime cycle_start_time, const std::shared_ptr<Wire<>>& clk_wire) {
    drive(sim, cycle_start_time, clk_wire, false);
    drive(sim, cycle_start_time + 1, clk_wire, true);
    drive(sim, cycle_start_time + 5, clk_wire, false);
}

size_t expectedInstructionCount(const RV32ISystemProgramCase& test_case) {
    rv32i::RV32IState state;
    state.pc = test_case.initial_pc;
    for (uint8_t reg = 0; reg < test_case.initial_registers.size(); ++reg) {
        state.writeRegister(reg, test_case.initial_registers[reg]);
    }
    state.forceX0();

    rv32i::RV32IFunctionalMemory instruction_memory(test_case.memory_size_bytes);
    instruction_memory.loadProgram(test_case.program, test_case.program_base);
    rv32i::RV32IFunctionalMemory data_memory(test_case.memory_size_bytes);
    for (const auto& data : test_case.initial_data) {
        data_memory.loadBytes(data.address, data.bytes);
    }

    size_t instruction_count = 0;
    while (!state.halted && !state.trapped && instruction_count < test_case.max_instructions) {
        rv32i::RV32IInstructionOracle::step(state, instruction_memory, data_memory);
        ++instruction_count;
    }
    return instruction_count;
}

uint32_t logicWordToUInt32(const std::vector<LogicValue>& word) {
    require(word.size() == 32, "RV32I memory word should contain 32 logic values");
    uint32_t result = 0;
    for (size_t bit = 0; bit < word.size(); ++bit) {
        require(word[bit] == LogicValue::HIGH || word[bit] == LogicValue::LOW,
                "RV32I memory word should be known for this check");
        if (word[bit] == LogicValue::HIGH) {
            result |= uint32_t{1} << bit;
        }
    }
    return result;
}
}

static void verifyProgram2Memory(
    const std::shared_ptr<MemoryStorage>& memory) {
    require(memory != nullptr, "RV32I program 2 requires data memory");

    constexpr uint32_t base_address = 0x00000200U;
    const uint32_t expected_values[] = {
        0x00000064U,
        0x00000046U,
        0x00000005U,
        0x0000005fU,
        0x0000005aU,
        0x000000f0U,
        0x0000003cU,
        0xfffffffcU,
        0x00000001U,
        0x00000000U,
        0x00000166U,
        0x00000015U,
        0x00000001U,
        0x00000000U,
    };
    constexpr size_t expected_count = sizeof(expected_values) / sizeof(expected_values[0]);

    const auto touched = memory->getTouchedWordsAtTime(1000, memory->capacityWords());
    require(touched.size() == expected_count,
            "Program 2 data memory should record every consecutive store as a touched word");

    for (size_t index = 0; index < expected_count; ++index) {
        const auto expected_address = static_cast<uint32_t>(base_address + index * 4);
        require(touched[index].first == expected_address,
                "Program 2 touched word address should match consecutive store address");
        require(logicWordToUInt32(touched[index].second) == expected_values[index],
                "Program 2 touched word value should match stored register value");
    }
}

RV32ISystemAnswerSheetRun::RV32ISystemAnswerSheetRun(
    size_t program_number)
    : program_number_(program_number) {
    (void)rv32iProgramScenarioName(program_number_);
}

void RV32ISystemAnswerSheetRun::setupCircuit() {
    auto profile = circuit::withExactFidelity(
        circuit::canonicalDefaultProfile(),
        "RV32I_SYSTEM_ROOT",
        circuit::Fidelity::Behavioral,
        "rv32i-answer-sheet");
    auto build = circuit::builtinComponentCatalog().createRoot(
        circuit::families::RV32ISingleCycleSystem.request(
            "RV32I_SYSTEM_ROOT"),
        std::move(profile));
    root = std::move(build.root);
    builder = std::make_unique<ComponentBuilder>(root);
    buildCircuit();
    setInitialState();
}

SimulationTime RV32ISystemAnswerSheetRun::getRunDuration() const {
    return visual_run_duration_;
}

void RV32ISystemAnswerSheetRun::buildCircuit() {
    system_ = std::dynamic_pointer_cast<RV32IReferenceSystem>(root);
    require(system_ != nullptr, "RV32I answer-sheet run requires the evaluated system implementation");

    auto io_root = std::dynamic_pointer_cast<IOComponent>(root);
    require(io_root != nullptr, "RV32I answer-sheet run requires an IOComponent root");

    clk_wire_ = builder->addNewWire("CLK_IN", nullptr, {io_root->getInputPin("CLK")});
    rst_wire_ = builder->addNewWire("RST_IN", nullptr, {io_root->getInputPin("RST")});
    enable_wire_ = builder->addNewWire("ENABLE_IN", nullptr, {io_root->getInputPin("ENABLE")});
    builder->addNewWire<32>("PC_OUT", io_root->getOutputPin<32>("PC"), {});
    builder->addNewWire("HALTED_OUT", io_root->getOutputPin("HALTED"), {});
    builder->addNewWire("TRAPPED_OUT", io_root->getOutputPin("TRAPPED"), {});
}

RV32ISystemProgramCase RV32ISystemAnswerSheetRun::getCase() const {
    auto test_case = rv32iProgramCase(program_number_);
    test_case.name = rv32iProgramScenarioName(program_number_);
    return test_case;
}

void RV32ISystemAnswerSheetRun::initializeComponentForLockstep(const RV32ISystemProgramCase& test_case) {
    require(system_ != nullptr, "RV32I answer-sheet system is not initialized");

    system_->clearInstructionMemory();
    system_->clearDataMemory();
    system_->setInitialPC(test_case.initial_pc);
    system_->loadProgram(test_case.program, test_case.program_base);
    for (uint8_t reg = 0; reg < test_case.initial_registers.size(); ++reg) {
        system_->setRegister(reg, test_case.initial_registers[reg]);
    }
    for (const auto& data : test_case.initial_data) {
        system_->loadDataBytes(data.address, data.bytes);
    }
    committed_instruction_count_ = 0;
    observed_bus_writes_.clear();

    drive(*sim, 0, clk_wire_, false);
    drive(*sim, 0, rst_wire_, false);
    drive(*sim, 0, enable_wire_, true);

    const size_t cycle_count = expectedInstructionCount(test_case);
    visual_run_duration_ = cycle_count * test_case.cycle_time_step;
    for (size_t cycle = 0; cycle < cycle_count; ++cycle) {
        scheduleClockCycle(*sim, cycle * test_case.cycle_time_step, clk_wire_);
    }
}

void RV32ISystemAnswerSheetRun::clockComponentOneCycle(size_t cycle_index, SimulationTime cycle_start_time) {
    (void)cycle_index;
    (void)cycle_start_time;
    ++committed_instruction_count_;
}

rv32i::RV32IState RV32ISystemAnswerSheetRun::snapshotComponentState() const {
    require(system_ != nullptr, "RV32I answer-sheet system is not initialized");
    auto state =
        system_->snapshotArchitecturalState().toKnownState();
    state.instruction_count = committed_instruction_count_;
    return state;
}

rv32i::RV32IMemoryTrace RV32ISystemAnswerSheetRun::lastDataMemoryAccess() const {
    require(system_ != nullptr, "RV32I answer-sheet system is not initialized");
    return system_->lastDataMemoryAccess();
}

std::map<uint32_t, uint8_t> RV32ISystemAnswerSheetRun::lastDataMemoryWrites() const {
    require(system_ != nullptr, "RV32I answer-sheet system is not initialized");
    const auto writes = system_->lastDataMemoryWrites();
    for (const auto& [address, value] : writes) {
        observed_bus_writes_[address] = value;
    }
    return writes;
}

void RV32ISystemAnswerSheetRun::verifyResults() {
    RV32IInstructionLockstepTest::verifyResults();
    require(system_ != nullptr, "RV32I answer-sheet system is not initialized");
    const auto memory = system_->dataMemory();
    require(memory != nullptr, getTestName() + " requires data memory for final write verification");
    verifyRV32IProgramExpectedResult(
        getCase(),
        snapshotComponentState(),
        observed_bus_writes_,
        getTestName());
    const auto name = getCase().name;
    if (name.ends_with("program-02")) {
        verifyProgram2Memory(memory);
    }
}
