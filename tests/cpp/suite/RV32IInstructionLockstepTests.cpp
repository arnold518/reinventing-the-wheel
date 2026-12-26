#include "suite/RV32IInstructionLockstepTests.hpp"

#include "components/Component.hpp"
#include "components/ComponentBuilder.hpp"
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace {
uint32_t maskSigned(int32_t value, unsigned bits) {
    return static_cast<uint32_t>(value) & ((uint32_t{1} << bits) - 1);
}

uint32_t encodeI(int32_t imm, uint8_t rs1, uint8_t funct3, uint8_t rd, uint8_t opcode = 0x13) {
    return (maskSigned(imm, 12) << 20)
         | (static_cast<uint32_t>(rs1) << 15)
         | (static_cast<uint32_t>(funct3) << 12)
         | (static_cast<uint32_t>(rd) << 7)
         | opcode;
}

uint32_t encodeS(int32_t imm, uint8_t rs2, uint8_t rs1, uint8_t funct3) {
    const uint32_t encoded = maskSigned(imm, 12);
    return (((encoded >> 5) & 0x7F) << 25)
         | (static_cast<uint32_t>(rs2) << 20)
         | (static_cast<uint32_t>(rs1) << 15)
         | (static_cast<uint32_t>(funct3) << 12)
         | ((encoded & 0x1F) << 7)
         | 0x23U;
}

uint32_t encodeB(int32_t imm, uint8_t rs2, uint8_t rs1, uint8_t funct3) {
    const uint32_t encoded = maskSigned(imm, 13);
    return (((encoded >> 12) & 0x1) << 31)
         | (((encoded >> 5) & 0x3F) << 25)
         | (static_cast<uint32_t>(rs2) << 20)
         | (static_cast<uint32_t>(rs1) << 15)
         | (static_cast<uint32_t>(funct3) << 12)
         | (((encoded >> 1) & 0xF) << 8)
         | (((encoded >> 11) & 0x1) << 7)
         | 0x63U;
}

rv32i::RV32IFunctionalMemory initialOracleInstructionMemory(const RV32ISystemProgramCase& test_case) {
    rv32i::RV32IFunctionalMemory memory(test_case.memory_size_bytes);
    memory.loadProgram(test_case.program, test_case.program_base);
    return memory;
}

rv32i::RV32IFunctionalMemory initialOracleDataMemory(const RV32ISystemProgramCase& test_case) {
    rv32i::RV32IFunctionalMemory memory(test_case.memory_size_bytes);
    for (const auto& data : test_case.initial_data) {
        memory.loadBytes(data.address, data.bytes);
    }
    return memory;
}

size_t memorySizeBytes(rv32i::RV32IMemorySize size) {
    switch (size) {
        case rv32i::RV32IMemorySize::None: return 0;
        case rv32i::RV32IMemorySize::Byte: return 1;
        case rv32i::RV32IMemorySize::Halfword: return 2;
        case rv32i::RV32IMemorySize::Word: return 4;
    }
    return 0;
}

std::map<uint32_t, uint8_t> expandDataMemoryWrites(const rv32i::RV32IMemoryTrace& memory) {
    std::map<uint32_t, uint8_t> writes;
    if (memory.kind != rv32i::RV32IMemoryAccessKind::Write || memory.fault) {
        return writes;
    }

    const size_t byte_count = memorySizeBytes(memory.size);
    for (size_t byte = 0; byte < byte_count; ++byte) {
        writes[static_cast<uint32_t>(memory.address + byte)] =
            static_cast<uint8_t>((memory.write_data >> (byte * 8)) & 0xFFU);
    }
    return writes;
}

class IntentionallyWrongRV32ILockstepProbe : public RV32IInstructionLockstepTest {
protected:
    void buildCircuit() override {}

    RV32ISystemProgramCase getCase() const override {
        RV32ISystemProgramCase test_case;
        test_case.name = "IntentionallyWrongRV32ILockstepProbe";
        test_case.program = rv32i::RV32IProgram::fromWords({
            encodeI(1, 0, 0x0, 1),
            0x00100073U,
        });
        test_case.max_instructions = 2;
        test_case.max_cycles_per_instruction = 1;
        return test_case;
    }

    void initializeComponentForLockstep(const RV32ISystemProgramCase& test_case) override {
        state_ = rv32i::RV32IState{};
        instruction_memory_ = rv32i::RV32IFunctionalMemory(test_case.memory_size_bytes);
        instruction_memory_.loadProgram(test_case.program, test_case.program_base);
        data_memory_ = rv32i::RV32IFunctionalMemory(test_case.memory_size_bytes);
        last_access_ = {};
        last_writes_.clear();
    }

    void clockComponentOneCycle(size_t cycle_index, SimulationTime cycle_start_time) override {
        (void)cycle_index;
        (void)cycle_start_time;
        const auto trace = rv32i::RV32IInstructionOracle::step(state_, instruction_memory_, data_memory_);
        last_access_ = trace.memory;
        last_writes_ = expandDataMemoryWrites(trace.memory);
        state_.writeRegister(31, state_.readRegister(31) ^ 1U);
    }

    rv32i::RV32IState snapshotComponentState() const override { return state_; }
    rv32i::RV32IMemoryTrace lastDataMemoryAccess() const override { return last_access_; }
    std::map<uint32_t, uint8_t> lastDataMemoryWrites() const override { return last_writes_; }

private:
    rv32i::RV32IState state_{};
    rv32i::RV32IFunctionalMemory instruction_memory_{};
    rv32i::RV32IFunctionalMemory data_memory_{};
    rv32i::RV32IMemoryTrace last_access_{};
    std::map<uint32_t, uint8_t> last_writes_{};
};
}

RV32ISystemProgramCase RV32IInstructionLockstepHarnessTest::getCase() const {
    RV32ISystemProgramCase test_case;
    test_case.name = "RV32IInstructionLockstepHarnessTest";
    test_case.program = rv32i::RV32IProgram::fromWords({
        encodeI(0x80, 0, 0x0, 1),       // addi x1, x0, 0x80
        encodeI(42, 0, 0x0, 2),         // addi x2, x0, 42
        encodeS(0, 2, 1, 0x2),          // sw x2, 0(x1)
        encodeI(0, 1, 0x2, 3, 0x03),    // lw x3, 0(x1)
        encodeB(8, 3, 2, 0x0),          // beq x2, x3, +8
        encodeI(1, 0, 0x0, 4),          // skipped if branch is taken
        0x00100073U,                    // ebreak
    });
    test_case.max_instructions = 8;
    test_case.max_cycles_per_instruction = 1;
    return test_case;
}

void RV32IInstructionLockstepHarnessTest::initializeComponentForLockstep(const RV32ISystemProgramCase& test_case) {
    component_state_ = rv32i::RV32IState{};
    component_state_.pc = test_case.initial_pc;
    for (uint8_t reg = 0; reg < test_case.initial_registers.size(); ++reg) {
        component_state_.writeRegister(reg, test_case.initial_registers[reg]);
    }
    component_state_.forceX0();

    component_instruction_memory_ = rv32i::RV32IFunctionalMemory(test_case.memory_size_bytes);
    component_instruction_memory_.loadProgram(test_case.program, test_case.program_base);
    component_data_memory_ = rv32i::RV32IFunctionalMemory(test_case.memory_size_bytes);
    for (const auto& data : test_case.initial_data) {
        component_data_memory_.loadBytes(data.address, data.bytes);
    }

    last_data_memory_access_ = rv32i::RV32IMemoryTrace{};
    last_data_memory_writes_.clear();
}

void RV32IInstructionLockstepHarnessTest::clockComponentOneCycle(size_t cycle_index, SimulationTime cycle_start_time) {
    (void)cycle_index;
    (void)cycle_start_time;
    if (component_state_.halted || component_state_.trapped) {
        return;
    }
    const auto trace = rv32i::RV32IInstructionOracle::step(
        component_state_, component_instruction_memory_, component_data_memory_);
    last_data_memory_access_ = trace.memory;
    last_data_memory_writes_ = expandDataMemoryWrites(trace.memory);
}

rv32i::RV32IState RV32IInstructionLockstepHarnessTest::snapshotComponentState() const {
    return component_state_;
}

rv32i::RV32IMemoryTrace RV32IInstructionLockstepHarnessTest::lastDataMemoryAccess() const {
    return last_data_memory_access_;
}

std::map<uint32_t, uint8_t> RV32IInstructionLockstepHarnessTest::lastDataMemoryWrites() const {
    return last_data_memory_writes_;
}

std::string RV32IInstructionLockstepMismatchDetectionTest::getTestName() const {
    return "RV32IInstructionLockstepMismatchDetectionTest";
}

void RV32IInstructionLockstepMismatchDetectionTest::verifyResults() {
    IntentionallyWrongRV32ILockstepProbe probe;
    if (probe.run()) {
        throw std::runtime_error("instruction lockstep accepted an intentionally corrupted register state");
    }
}
