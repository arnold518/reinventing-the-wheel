#pragma once
// The RV32IMF five-stage core (§ 7.7, Part II stage 5e): the RV32IM core of
// chapter 5 with the F extension and the Zicsr instructions on fflags, frm
// and fcsr. An option (family rv32imf.core.educational-five-stage), not the
// default core.
//
// Where the F parts sit:
//   decode   FLW and FSW decode as LW and SW (no integer write for FLW, no
//            integer rs2 for FSW); OP-FP, the fused multiply-adds and the
//            CSR instructions get their own control (integer destination
//            or source where the instruction has one); a static rounding
//            mode 5 or 6, or a CSR other than 1–3, is illegal.
//   execute  the float register file (32 × 32 bits, three read ports) is
//            read here, with forwarding from EX/MEM and MEM/WB, so no new
//            decode-to-execute fields are needed; FloatExecuteUnit runs the
//            arithmetic (EXECUTION_WAIT holds the stage, as for M); fcsr
//            lives here and changes when an F or CSR instruction leaves the
//            stage, which in this core is its commit point (an instruction
//            that leaves execute is never discarded: older terminal
//            instructions cancel it first, and branches resolve here).
//   writeback the float register file is written when an instruction with a
//            float destination commits (its word travels in MEM/WB).
// A float reader of the register the load in ID/EX writes waits in decode, as
// an integer reader does (a load's value reaches execute only from MEM/WB);
// the check sits beside the integer one (FLOAT_LOAD_USE in the decode stage).
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include "modules/rv32i/RV32IFiveStageCore.hpp"
#include "modules/rv32i/RV32IPrediction.hpp"
#include "components/capabilities/RegisterStateView.hpp"
#include <array>
#include <cstdint>

namespace circuit { class ComponentCatalog; }

// 32 float registers of 32 bits (f0 is an ordinary register), one write
// port (WE, WADDR, WDATA at the rising edge of CLK) and three read ports
// (RADDR1–3 → RDATA1–3, combinational).
class FloatRegisterFile : public IOComponent {
public:
    explicit FloatRegisterFile(std::string name);
    static constexpr const char* TypeName = "FloatRegisterFile";
    const char* getTypeName() const override { return TypeName; }
    void buildInternals(ComponentBuilder&) override;
    // The registers' current values (unknown bits read as 0).
    std::array<uint32_t, 32> values() const;
};

class RV32IMFDecodeControlUnit : public IOComponent {
public:
    explicit RV32IMFDecodeControlUnit(std::string name);
    static constexpr const char* TypeName = "RV32IMFDecodeControlUnit";
    const char* getTypeName() const override { return TypeName; }
    void buildInternals(ComponentBuilder&) override;
};
class RV32IMFDecodeStage : public IOComponent, public RegisterStateView {
public:
    explicit RV32IMFDecodeStage(std::string name);
    static constexpr const char* TypeName = "RV32IMFDecodeStage";
    const char* getTypeName() const override { return TypeName; }
    void buildInternals(ComponentBuilder&) override;
    std::vector<std::vector<LogicValue>> getRegisterStateAtTime(SimulationTime) const override;
private:
    std::shared_ptr<IOComponent> registers_;
};
class RV32IMFExecuteStage : public IOComponent {
public:
    RV32IMFExecuteStage(std::string name, bool array_multiplier);
    static constexpr const char* TypeName = "RV32IMFExecuteStage";
    const char* getTypeName() const override { return TypeName; }
    void buildInternals(ComponentBuilder&) override;
    std::array<uint32_t, 32> floatRegisters() const;
    uint32_t fcsr() const;
private:
    bool array_multiplier_;
    std::shared_ptr<IOComponent> registers_, fcsr_;
};
class RV32IMFFiveStageCore : public IOComponent, public RV32IPipelineStateView, public RV32IRetirementView {
public:
    RV32IMFFiveStageCore(std::string name, rv32i::PredictionConfig prediction);
    static constexpr const char* TypeName = "RV32IMFFiveStageCore";
    const char* getTypeName() const override { return TypeName; }
    void buildInternals(ComponentBuilder&) override;
    rv32i::RV32IArchitecturalState snapshotPipelineState(uint32_t pc) const override;
    RV32IRetirementObservation pendingRetirement() const override;
    std::array<uint32_t, 32> floatRegisters() const;
    uint32_t fcsr() const;
private:
    rv32i::PredictionConfig prediction_;
    std::shared_ptr<IOComponent> retirement_, decode_, writeback_, status_, execute_;
};

namespace circuit::families {
extern const ComponentFamily FloatRegisterFile;          // rv32f.register-file
extern const ComponentFamily RV32IMFDecodeControl;       // rv32imf.decode-control
extern const ComponentFamily RV32IMFDecodeStage;         // rv32imf.pipeline.stage.decode
extern const ComponentFamily RV32IMFExecuteStage;        // rv32imf.pipeline.stage.execute
extern const ComponentFamily RV32IMFFiveStageCore;       // rv32imf.core.educational-five-stage
}
namespace rv32imf { void registerCore(circuit::ComponentCatalog&); }
