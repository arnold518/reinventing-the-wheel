#pragma once
#include "components/selection/ComponentFamily.hpp"
#include "components/StructuralNetBuilder.hpp"
#include "modules/rv32i/RV32IFiveStageCore.hpp"
#include <functional>
namespace rv32i::detail {
struct FiveStageParts {
    std::shared_ptr<IOComponent> retirement, decode, writeback, status;
};
struct FiveStageNodes {
    std::shared_ptr<IOComponent> execute, coordinator, memory, ex_mem;
    FiveStageParts parts;
};
struct FiveStageFamilies {
    const circuit::ComponentFamily& decode;
    const circuit::ComponentFamily& execute;
    const circuit::ComponentFamily& coordinator;
    std::function<void(IOComponent&,ComponentBuilder&,circuit::detail::StructuralWiring&,const FiveStageNodes&)> connect = {};
    // § 6.3: the overlapped fetch requester (next fetch in the cycle an answer is taken).
    bool overlapped_fetch = false;
};
FiveStageParts buildFiveStageBlueprint(IOComponent&,ComponentBuilder&,const PredictionConfig&,const FiveStageFamilies&);
RV32IArchitecturalState snapshotFiveStage(const FiveStageParts&,uint32_t observed_pc);
// extra_hazard (optional): a part with inputs ID_VALID, INSTRUCTION (32), EX_VALID,
// EX_MEM_READ, EX_RD (5) and output HAZARD, ORed into LOAD_USE_HAZARD (the
// RV32IMF decode stage's float load-use; RV32I and RV32IM pass none).
std::shared_ptr<IOComponent> buildDecodeBlueprint(IOComponent&,ComponentBuilder&,const circuit::ComponentFamily&,
    const std::function<std::shared_ptr<IOComponent>(ComponentBuilder&)>& extra_hazard = {});
std::shared_ptr<IOComponent> addForwardedOperands(ComponentBuilder&,const std::string&);
}
