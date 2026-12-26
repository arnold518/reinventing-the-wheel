#pragma once

#include "rv32i/RV32IFunctionalMemory.hpp"
#include "rv32i/RV32IInstructionTrace.hpp"
#include "rv32i/RV32IProgram.hpp"
#include "rv32i/RV32IState.hpp"
#include "rv32i/RV32IValidationConfig.hpp"
#include "simulator/SimulationTime.hpp"
#include <array>
#include <cstddef>
#include <map>
#include <cstdint>
#include <string>
#include <vector>

inline constexpr size_t RV32ICorrectnessProgramCaseCount =
    rv32i::validation::CorrectnessProgramCount;
inline constexpr size_t RV32IPerformanceProgramCaseFirst =
    rv32i::validation::FirstPerformanceProgram;
inline constexpr size_t RV32IProgramCaseCount =
    rv32i::validation::ProgramCount;

struct RV32IMemoryInit {
    uint32_t address = 0;
    std::vector<uint8_t> bytes;
};

struct RV32IExpectedRegisterValue {
    uint8_t index = 0;
    uint32_t value = 0;
};

struct RV32ISystemExpectedResult {
    bool defined = false;
    uint32_t pc = 0;
    uint64_t instruction_count = 0;
    bool halted = false;
    bool trapped = false;
    rv32i::RV32IExecutionTrapCause trap_cause = rv32i::RV32IExecutionTrapCause::None;
    std::vector<RV32IExpectedRegisterValue> registers;
    std::map<uint32_t, uint8_t> bus_writes;
};

struct RV32IFiveStageExpectedPerformance {
    bool defined = false;
    size_t cycles = 0;
    size_t load_use_stall_cycles = 0;
    size_t memory_stall_cycles = 0;
    size_t data_port_stall_cycles = 0;
    size_t pipeline_flushes = 0;
};

struct RV32ISystemProgramCase {
    std::string name;
    rv32i::RV32IProgram program;
    uint32_t program_base = 0;
    uint32_t initial_pc = 0;
    std::array<uint32_t, 32> initial_registers{};
    std::vector<RV32IMemoryInit> initial_data;
    size_t max_instructions = 128;
    size_t max_cycles_per_instruction = 16;
    SimulationTime cycle_time_step = 10;
    size_t memory_size_bytes = rv32i::RV32IFunctionalMemory::DefaultCapacityBytes;
    RV32ISystemExpectedResult expected_result{};
    RV32IFiveStageExpectedPerformance expected_five_stage{};
};

RV32ISystemProgramCase rv32iProgramCase(size_t program_number);
std::string rv32iProgramScenarioName(size_t program_number);
bool rv32iProgramCaseIsPerformance(size_t program_number);

void verifyRV32IProgramExpectedResult(
    const RV32ISystemProgramCase& test_case,
    const rv32i::RV32IState& state,
    const std::map<uint32_t, uint8_t>& bus_writes,
    const std::string& test_name);
