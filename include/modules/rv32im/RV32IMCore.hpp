#pragma once

#include "simulator/SimulationTime.hpp"
#include "modules/rv32i/RV32IFiveStageCore.hpp"
#include "components/capabilities/RegisterStateView.hpp"
#include "components/capabilities/ComponentLayoutView.hpp"
namespace circuit { class ComponentCatalog; }
namespace circuit::families {
extern const ComponentFamily RV32IMDecodeControl, RV32IMDecodeStage, RV32IMExecuteStage,
    RV32IMPipelineCoordinator, RV32IMFiveStageCore;
}
class RV32IMDecodeControlUnit : public IOComponent {
public:
    explicit RV32IMDecodeControlUnit(std::string);
    static constexpr const char* TypeName="RV32IMDecodeControlUnit";
    const char* getTypeName() const override{return TypeName;}
    void buildInternals(ComponentBuilder&) override;
};
class RV32IMDecodeStage : public IOComponent, public RegisterStateView {
    std::shared_ptr<IOComponent> registers_;
public:
    explicit RV32IMDecodeStage(std::string);
    static constexpr const char* TypeName="RV32IMDecodeStage";
    const char* getTypeName() const override{return TypeName;}
    void buildInternals(ComponentBuilder&) override;
    std::vector<std::vector<LogicValue>> getRegisterStateAtTime(SimulationTime) const override;
};
class RV32IMExecuteStage : public IOComponent, public ComponentLayoutView {
    bool array_multiplier_ = false;
public:
    // array_multiplier: the M unit is ArrayMulDivUnit<32> (§ 6.1.2) instead of MulDivUnit<32>.
    explicit RV32IMExecuteStage(std::string, bool array_multiplier = false);
    static constexpr const char* TypeName="RV32IMExecuteStage";
    const char* getTypeName() const override{return TypeName;}
    void buildInternals(ComponentBuilder&) override;
    // The array multiplier is another part inside: its own saved layout.
    std::string componentLayoutVariant() const override{return array_multiplier_?"array-multiplier":"";}
};
class RV32IMPipelineCoordinator : public IOComponent {
public:
    explicit RV32IMPipelineCoordinator(std::string);
    static constexpr const char* TypeName="RV32IMPipelineCoordinator";
    const char* getTypeName() const override{return TypeName;}
    void buildInternals(ComponentBuilder&) override;
};
class RV32IMFiveStageCore : public IOComponent, public RV32IPipelineStateView, public RV32IRetirementView, public ComponentLayoutView {
    rv32i::PredictionConfig prediction_;
    bool array_multiplier_=false,overlapped_fetch_=false;
    std::shared_ptr<IOComponent> retirement_,decode_,writeback_,status_;
public:
    explicit RV32IMFiveStageCore(std::string,rv32i::PredictionConfig prediction={});
    static constexpr const char* TypeName="RV32IMFiveStageCore";
    const char* getTypeName() const override{return TypeName;}
    void buildInternals(ComponentBuilder&) override;
    rv32i::RV32IArchitecturalState snapshotPipelineState(uint32_t) const override;
    RV32IRetirementObservation pendingRetirement() const override;
    // The array multiplier and the overlapped fetch change the parts inside.
    std::string componentLayoutVariant() const override;
};
namespace rv32im { void registerCore(circuit::ComponentCatalog&); }
namespace rv32im {
circuit::ParameterMap predictionParameters(circuit::ParameterMap);
bool arrayMultiplier(const circuit::ParameterMap&);
bool overlappedFetch(const circuit::ParameterMap&);
bool supportsCoreParameters(const circuit::ParameterMap&);
}
