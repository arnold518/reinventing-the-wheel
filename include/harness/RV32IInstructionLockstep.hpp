#pragma once

#include "simulator/SimulationTime.hpp"

#include "rv32i/RV32IFunctionalMemory.hpp"
#include "rv32i/RV32IInstructionOracle.hpp"
#include "rv32i/RV32IInstructionTrace.hpp"
#include "rv32i/RV32IProgram.hpp"
#include "rv32i/RV32IState.hpp"
#include "simulator/SimulationTest.hpp"
#include "workloads/RV32IProgramCases.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

class RV32IInstructionLockstepTest : public SimulationTest {
public:
    std::string getTestName() const override;
    SimulationTime getRunDuration() const override;
    std::vector<SimulationCheckpoint> getCheckpoints() const override;
    std::vector<PerformanceMetric> getPerformanceMetrics() const override;

protected:
    virtual RV32ISystemProgramCase getCase() const = 0;
    virtual void initializeComponentForLockstep(const RV32ISystemProgramCase& test_case) = 0;
    virtual void clockComponentOneCycle(size_t cycle_index, SimulationTime cycle_start_time) = 0;
    virtual rv32i::RV32IState snapshotComponentState() const = 0;
    virtual rv32i::RV32IMemoryTrace lastDataMemoryAccess() const = 0;
    virtual std::map<uint32_t, uint8_t> lastDataMemoryWrites() const = 0;
    virtual void observePerformanceCycle() {}

    size_t totalCycles() const noexcept { return total_cycles_; }
    uint64_t retiredInstructions() const noexcept {
        return last_committed_instruction_count_;
    }

    void setInitialState() override;
    void runSimulation() override;
    void verifyResults() override;

private:
    RV32ISystemProgramCase test_case_{};
    rv32i::RV32IState oracle_state_{};
    rv32i::RV32IFunctionalMemory oracle_instruction_memory_{};
    rv32i::RV32IFunctionalMemory oracle_data_memory_{};
    uint64_t last_committed_instruction_count_ = 0;
    size_t total_cycles_ = 0;
    SimulationTime time_origin_ = 0;
    bool completed_ = false;
    std::vector<SimulationCheckpoint> checkpoints_{};

    void setupOracle();
    void compareState(const rv32i::RV32IState& actual, const std::string& label) const;
    void compareMemoryEffects(const rv32i::RV32IMemoryTrace& expected, const std::string& label) const;
    [[noreturn]] void fail(const std::string& message) const;
};
