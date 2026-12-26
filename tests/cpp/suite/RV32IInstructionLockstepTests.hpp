#pragma once

#include "harness/RV32IInstructionLockstep.hpp"

class RV32IInstructionLockstepHarnessTest : public RV32IInstructionLockstepTest {
protected:
    void buildCircuit() override {}
    RV32ISystemProgramCase getCase() const override;
    void initializeComponentForLockstep(const RV32ISystemProgramCase& test_case) override;
    void clockComponentOneCycle(size_t cycle_index, SimulationTime cycle_start_time) override;
    rv32i::RV32IState snapshotComponentState() const override;
    rv32i::RV32IMemoryTrace lastDataMemoryAccess() const override;
    std::map<uint32_t, uint8_t> lastDataMemoryWrites() const override;

private:
    rv32i::RV32IState component_state_{};
    rv32i::RV32IFunctionalMemory component_instruction_memory_{};
    rv32i::RV32IFunctionalMemory component_data_memory_{};
    rv32i::RV32IMemoryTrace last_data_memory_access_{};
    std::map<uint32_t, uint8_t> last_data_memory_writes_{};
};

class RV32IInstructionLockstepMismatchDetectionTest : public SimulationTest {
protected:
    std::string getTestName() const override;
    void buildCircuit() override {}
    void setInitialState() override {}
    void verifyResults() override;
};
