#include "modules/float/FloatUnits.hpp"
#include "suite/ComponentSelectionTests.hpp"
#include "harness/ComponentTestModel.hpp"

#include "components/BasicComponent.hpp"
#include "components/Component.hpp"
#include "components/IOComponent.hpp"
#include "components/selection/BuildProfile.hpp"
#include "catalog/BuiltinComponentCatalog.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "modules/composite/WordComponent.hpp"
#include "modules/rv32i/RV32IALU.hpp"
#include "modules/composite/HalfAdder.hpp"
#include "modules/memory/FlipFlopCell.hpp"
#include "modules/storage/Register.hpp"
#include "modules/storage/RegisterFile.hpp"
#include "modules/rv32i/RV32IBuildProfiles.hpp"
#include "modules/rv32i/RV32ISingleCycleSystem.hpp"
#include "basic/Wire.hpp"
#include "simulator/Event.hpp"
#include "simulator/Simulator.hpp"
#include "cases/CaseRegistry.hpp"
#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

circuit::ContractDescriptor flipFlopCellContract(std::string id = "memory.ff.cell") {
    return {
        std::move(id),
        1,
        "Write-enabled flip-flop cell",
        {
            {"D", 1, PinType::INPUT},
            {"WE", 1, PinType::INPUT},
            {"CLK", 1, PinType::INPUT},
            {"RST", 1, PinType::INPUT},
            {"Q", 1, PinType::OUTPUT},
        },
        {},
        "four-state",
        "clock-boundary",
    };
}

circuit::VerificationEvidence structuralEvidence() {
    return {
        circuit::VerificationStatus::Verified,
        {"gate-level implementation"},
        {"FlipFlopCellTest"},
        {},
        {},
        "four-state",
        "clock-boundary",
    };
}

circuit::VerificationEvidence behavioralEvidence() {
    return {
        circuit::VerificationStatus::Verified,
        {"FlipFlopCell mux and DFF structure"},
        {"FlipFlopCellTest"},
        {"FlipFlopCellTest"},
        {},
        "four-state",
        "clock-boundary",
    };
}

circuit::ImplementationDescriptor structuralFlipFlopCell() {
    circuit::ImplementationDescriptor descriptor;
    descriptor.id = "memory.ff.cell.structural.mux-dff";
    descriptor.contract_id = "memory.ff.cell";
    descriptor.fidelity = circuit::Fidelity::Structural;
    descriptor.concrete_type_name = FlipFlopCell::TypeName;
    descriptor.evidence = structuralEvidence();
    descriptor.factory = [](
        const std::string& name,
        const circuit::ParameterMap&,
        const std::shared_ptr<circuit::BuildContext>& context) {
        return Component::createWithContext<FlipFlopCell>(context, name);
    };
    return descriptor;
}

circuit::ImplementationDescriptor behavioralFlipFlopCell() {
    circuit::ImplementationDescriptor descriptor;
    descriptor.id = "memory.ff.cell.behavioral.direct";
    descriptor.contract_id = "memory.ff.cell";
    descriptor.fidelity = circuit::Fidelity::Behavioral;
    descriptor.concrete_type_name =
        std::string(circuit::families::FlipFlopCell.typeName());
    descriptor.evidence = behavioralEvidence();
    descriptor.factory = [](
        const std::string& name,
        const circuit::ParameterMap&,
        const std::shared_ptr<circuit::BuildContext>& context) {
        return circuit::families::FlipFlopCell.create(
            circuit::Fidelity::Behavioral, name, context);
    };
    return descriptor;
}

circuit::ComponentCatalog flipFlopCellCatalog() {
    circuit::ComponentCatalog catalog;
    catalog.registerContract(flipFlopCellContract());
    catalog.registerImplementation(structuralFlipFlopCell());
    catalog.registerImplementation(behavioralFlipFlopCell());
    catalog.freeze();
    return catalog;
}

template<typename Exception, typename Fn>
void requireThrows(Fn&& fn, const std::string& message) {
    try {
        fn();
    } catch (const Exception&) {
        return;
    }
    throw std::runtime_error(message);
}

} // namespace

std::string BuildProfileTest::getTestName() const {
    return "BuildProfileTest";
}

void BuildProfileTest::verifyResults() {
    auto catalog = flipFlopCellCatalog();
    const circuit::ComponentBuildRequest root{
        "memory.ff.cell", "memory", {}, {}, "four-state", "clock-boundary"};

    auto strict_a = circuit::strictAllStructural();
    auto strict_b = circuit::strictAllStructural();
    require(strict_a.serialize() == strict_b.serialize(),
            "Strict structural generator must be deterministic");
    require(strict_a.fingerprint() == strict_b.fingerprint(),
            "Equivalent generated profiles must have equal fingerprints");

    auto depth = circuit::structuralThroughDepth(2);
    require(depth.decide("system", 0, root.contract_id, {}).fidelity
                == circuit::Fidelity::Structural,
            "Depth profile root must be structural");
    require(depth.decide("system.core.alu", 2, root.contract_id, {}).fidelity
                == circuit::Fidelity::Structural,
            "Depth profile boundary must remain structural");
    require(depth.decide("system.core.alu.cell", 3, root.contract_id, {}).fidelity
                == circuit::Fidelity::Behavioral,
            "Depth profile must become behavioral below boundary");

    auto subtree =
        circuit::BuildProfileBuilder("subtree")
            .addRule(circuit::preferFidelity(
                circuit::Fidelity::Behavioral,
                circuit::ProfileSelector::subtree("system.core.alu"),
                "behavioral ALU subtree"))
            .addRule(circuit::preferFidelity(
                circuit::Fidelity::Structural,
                circuit::ProfileSelector::exactPath("system.core.alu"),
                "keep ALU root structural"))
            .build();
    require(
        subtree.decide(
            "system.core.alu", 2, root.contract_id, {}).fidelity
                == circuit::Fidelity::Structural,
        "Later exact rule must keep the subtree root structural");
    require(
        subtree.decide(
            "system.core.alu.add", 3, root.contract_id, {}).fidelity
                == circuit::Fidelity::Behavioral,
        "Subtree rule did not match a direct child");
    require(
        subtree.decide(
            "system.core.alu.add.fa0", 4, root.contract_id, {}).fidelity
                == circuit::Fidelity::Behavioral,
        "Subtree rule did not match a deeper child");

    auto override_rule = circuit::preferFidelity(
        circuit::Fidelity::Behavioral,
        circuit::ProfileSelector::exactPath("system.core.alu"),
        "focused behavioral experiment");
    auto overridden = circuit::withProfileOverrides(
        circuit::strictAllStructural(), {override_rule}, "manual-override");
    require(overridden.decide("system.core.alu", 2, root.contract_id, {}).fidelity
                == circuit::Fidelity::Behavioral,
            "Exact override must beat general generator rule");

    auto handwritten = circuit::BuildProfileBuilder("handwritten")
        .addRule(circuit::preferFidelity(
            circuit::Fidelity::Structural, circuit::ProfileSelector::any(),
            "handwritten default"))
        .addRule(circuit::preferFidelity(
            circuit::Fidelity::Behavioral,
            circuit::ProfileSelector::exactPath("system.data_memory"),
            "handwritten memory override"))
        .unavailablePolicy(circuit::UnavailableFidelityPolicy::Error)
        .build();
    require(handwritten.decide("system.core", 1, root.contract_id, {}).fidelity
                == circuit::Fidelity::Structural,
            "Handwritten profile default failed");
    require(handwritten.decide("system.data_memory", 1, root.contract_id, {}).fidelity
                == circuit::Fidelity::Behavioral,
            "Handwritten exact override failed");
    require(handwritten.name() == "handwritten",
            "Handwritten profile must preserve its name");
}

std::string ComponentCatalogSelectionTest::getTestName() const {
    return "ComponentCatalogSelectionTest";
}

void ComponentCatalogSelectionTest::verifyResults() {
    auto catalog = flipFlopCellCatalog();
    const circuit::ComponentBuildRequest root{
        "memory.ff.cell", "memory", {}, {}, "four-state", "clock-boundary"};

    auto structural_profile = circuit::strictAllStructural();
    auto structural = catalog.createRoot(root, structural_profile);
    require(std::dynamic_pointer_cast<FlipFlopCell>(structural.root) != nullptr,
            "Structural profile did not select FlipFlopCell");
    require(structural.root->getSelectedFidelity() == "structural",
            "Structural instance metadata is incorrect");
    require(structural.root->getContractId() == root.contract_id,
            "Structural instance contract metadata is incorrect");
    auto required_behavioral = root;
    required_behavioral.required_fidelity = circuit::Fidelity::Behavioral;
    const auto forced = catalog.createRoot(required_behavioral, circuit::strictAllStructural());
    require(forced.root->getSelectedFidelity() == "behavioral" &&
            forced.root->getContractId() == root.contract_id,
            "Explicit child fidelity requirement did not override the profile");
    require(structural.manifest->entries().size() > 1,
            "Structural manifest must include recursively constructed children");
    const auto structural_manifest = structural.manifest->serialize();
    require(structural_manifest.find("memory.WRITE_MUX") != std::string::npos,
            "Structural manifest omitted explicit child topology");

    auto behavioral_profile = circuit::strictAllBehavioral();
    auto behavioral = catalog.createRoot(root, behavioral_profile);
    require(behavioral.root->getTypeName()
                == std::string(circuit::families::FlipFlopCell.typeName()),
            "Behavioral profile changed the public FlipFlopCell type");
    require(std::dynamic_pointer_cast<BasicComponent>(behavioral.root) != nullptr,
            "Behavioral profile did not select a direct evaluator");
    require(behavioral.root->getSelectedFidelity() == "behavioral",
            "Behavioral instance metadata is incorrect");
    require(behavioral.root->getChildren().empty(),
            "Behavioral implementation must be a black box at its contract boundary");
    require(behavioral.manifest->entries().size() == 1,
            "Behavioral manifest should contain one direct implementation node");

    circuit::ComponentCatalog behavioral_only;
    behavioral_only.registerContract(flipFlopCellContract("memory.behavioral-only"));
    auto only = behavioralFlipFlopCell();
    only.id = "memory.behavioral-only.direct";
    only.contract_id = "memory.behavioral-only";
    behavioral_only.registerImplementation(std::move(only));
    behavioral_only.freeze();
    const circuit::ComponentBuildRequest only_request{
        "memory.behavioral-only", "only", {}, {}, "four-state", "clock-boundary"};
    requireThrows<std::runtime_error>([&] {
        auto profile = circuit::strictAllStructural();
        (void)behavioral_only.createRoot(only_request, profile);
    }, "Strict structural profile must fail when structural fidelity is unavailable");

    auto maximum = circuit::maximallyStructural();
    auto fallback = behavioral_only.createRoot(only_request, maximum);
    require(fallback.root->getSelectedFidelity() == "behavioral",
            "Maximally structural profile did not use the only available implementation");
    require(fallback.root->getInstanceMetadata()->used_unavailable_exception,
            "Unavailable-fidelity fallback was not recorded");

    circuit::ComponentCatalog invalid;
    invalid.registerContract({
        "register.invalid-behavioral", 1, "Invalid behavioral register", {}, {},
        "four-state", "clock-boundary"});
    circuit::ImplementationDescriptor invalid_descriptor;
    invalid_descriptor.id = "register.invalid-behavioral.composed";
    invalid_descriptor.contract_id = "register.invalid-behavioral";
    invalid_descriptor.fidelity = circuit::Fidelity::Behavioral;
    invalid_descriptor.evidence = behavioralEvidence();
    invalid_descriptor.factory = [](
        const std::string& name,
        const circuit::ParameterMap&,
        const std::shared_ptr<circuit::BuildContext>& context) {
        return Component::createWithContext<HalfAdder>(context, name);
    };
    invalid.registerImplementation(std::move(invalid_descriptor));
    invalid.freeze();
    const circuit::ComponentBuildRequest invalid_request{
        "register.invalid-behavioral", "invalid", {}, {}, {}, {}};
    requireThrows<std::runtime_error>([&] {
        auto profile = circuit::strictAllBehavioral();
        (void)invalid.createRoot(invalid_request, profile);
    }, "Catalog must reject a composed class registered as behavioral fidelity");
}

std::string BuiltinComponentCatalogInventoryTest::getTestName() const {
    return "BuiltinComponentCatalogInventoryTest";
}

void BuiltinComponentCatalogInventoryTest::verifyResults() {
    const auto catalog = circuit::createBuiltinComponentCatalog();
    require(catalog->frozen(), "Built-in catalog must be immutable before use");

    std::set<std::string> registered_types;
    const auto registered_test_names = circuit::cases::names();
    const std::set<std::string> registered_tests(
        registered_test_names.begin(), registered_test_names.end());
    std::map<std::string, std::set<std::string>>
        logical_tests_by_contract, contracts_by_case;
    for (const auto& test : circuit::cases::all()) {
        require(
            !test.logical_test_id.empty(),
            "Registered test lacks a logical test ID: "
                + test.name);
        require(
            !test.labels.empty(),
            "Registered test lacks labels: " + test.name);
        for (const auto& contract_id : test.contract_ids) {
            contracts_by_case[test.name].insert(contract_id);
            logical_tests_by_contract[contract_id].insert(
                test.logical_test_id);
        }
    }
    size_t implementation_count = 0;
    for (const auto& contract : catalog->contracts()) {
        const auto implementations = catalog->implementationsFor(contract.id);
        require(!implementations.empty(),
                "Built-in contract lacks an implementation: " + contract.id);
        implementation_count += implementations.size();
        for (const auto& implementation : implementations) {
            require(!implementation.concrete_type_name.empty(),
                    "Built-in implementation lacks its concrete type name: "
                        + implementation.id);
            registered_types.insert(implementation.concrete_type_name);

            const auto requireRegisteredEvidence = [&](const auto& evidence_ids,
                                                       const char* evidence_kind) {
                for (const auto& test_id : evidence_ids) {
                    require(registered_tests.count(test_id) != 0,
                            "Built-in implementation '" + implementation.id
                                + "' names unknown " + evidence_kind + " '"
                                + test_id + "'");
                }
            };
            requireRegisteredEvidence(implementation.evidence.contract_tests,
                                      "contract test");
            // cases/*.json says which case checks which contract; the catalog agrees.
            for (const auto& test_id : implementation.evidence.contract_tests)
                require(contracts_by_case[test_id].contains(contract.id),
                        "cases/*.json: " + test_id + " does not name the contract " + contract.id);
            requireRegisteredEvidence(implementation.evidence.equivalence_tests,
                                      "equivalence test");
            requireRegisteredEvidence(implementation.evidence.representative_tests,
                                      "representative test");

            if (implementation.fidelity == circuit::Fidelity::Behavioral) {
                require(!implementation.evidence.equivalence_tests.empty()
                            || !implementation.evidence.representative_tests.empty(),
                        "Behavioral implementation lacks equivalence or representative evidence: "
                            + implementation.id);
            }
        }

        const auto owners =
            logical_tests_by_contract.find(contract.id);
        require(
            owners != logical_tests_by_contract.end(),
            "Built-in contract lacks a logical component test: "
                + contract.id);
        require(
            owners->second.size() == 1,
            "Built-in contract has multiple logical component tests: "
                + contract.id);
    }

    for (const auto& [contract_id, owners] :
         logical_tests_by_contract) {
        require(
            catalog->hasContract(contract_id),
            "Test registry names an unknown component contract: "
                + contract_id);
        require(
            owners.size() == 1,
            "Component contract has ambiguous logical ownership: "
                + contract_id);
    }

    std::set<std::string> expected_types{
        "FFMemory8", "FFMemory16", "FFMemory32", "FFWord<8>", "FFWord<16>", "FFWord<32>",
        "FFStorageBank<8>", "FFStorageBank<16>", "FFStorageBank<32>",
        "SRAMCell", "SRAMRow", "SRAMBitlinePair", "SRAMRowDecoder",
        "SRAMPrecharge", "SRAMWriteDriver", "SRAMSenseAmplifier",
        "SRAMStorageBank<8>", "SRAMStorageBank<16>", "SRAMStorageBank<32>",
        "SRAMColumnSelector<8>", "SRAMColumnSelector<16>", "SRAMColumnSelector<32>",
        "SRAMAccessControl<8>", "SRAMAccessControl<16>", "SRAMAccessControl<32>",
        "SRAMOutputBuffer<8>", "SRAMOutputBuffer<16>", "SRAMOutputBuffer<32>",
        "SRAM<8>", "SRAM<16>", "SRAM<32>",
        "MatrixRowDecoder", "StaticReadColumn",
        "MatrixColumnMux<8>", "MatrixColumnMux<16>", "MatrixColumnMux<32>",
        "MatrixWriteDistributor<8>", "MatrixWriteDistributor<16>", "MatrixWriteDistributor<32>",
        "MemoryOutputBuffer<8>", "MemoryOutputBuffer<16>", "MemoryOutputBuffer<32>",
        "DRAMCell", "DRAMRow", "DRAMSenseColumn",
        "DRAMStorageBank<8>", "DRAMStorageBank<16>", "DRAMStorageBank<32>",
        "DRAMCommandControl<8>", "DRAMCommandControl<16>", "DRAMCommandControl<32>",
        "DRAM<8>", "DRAM<16>", "DRAM<32>",
        "ROMCell", "ROMRow", "ROMAddressControl",
        "ROMStorageBank<8>", "ROMStorageBank<16>", "ROMStorageBank<32>",
        "ROM<8>", "ROM<16>", "ROM<32>",
        "NORFlashCell", "NORFlashRow",
        "NORFlashStorageBank<8>", "NORFlashStorageBank<16>", "NORFlashStorageBank<32>",
        "NORFlashCommandControl<8>", "NORFlashCommandControl<16>", "NORFlashCommandControl<32>",
        "NORFlash<8>", "NORFlash<16>", "NORFlash<32>",
        "ANDGate", "ALUControlDecoder",
        "RV32IALU", "RV32IALUControl", "RV32IALUAddSub", "RV32IALULogic",
        "RV32IALUShifter", "RV32IALUCompare", "RV32IALUResultSelect",
        "Register<32>", "RegisterFile32x32",
        "BitJoiner", "BitSplitter",
        "ClockGenerator", "ClockedStateBit", "ConstantValue",
        "DFlipFlop", "Decoder<5>",
        "FullAdder",
        "GatedDLatch", "HalfAdder",
        "FlipFlopCell",
        "Mux<2,1>", "Mux<2,32>", "Mux<2,4>",
        "Mux<32,1>", "Mux<32,32>", "Mux<4,1>",
        "Mux<4,32>", "Mux<8,1>", "Mux<8,32>",
        "Mux<8,8>", "NANDGate", "NORGate",
        "NOTGate", "ORGate", "RV32IBitPatternMatcher",
        "RV32IDecodeControlUnit",
        "RV32IExecutionControlStatusUnit", "RV32ISingleCycleCore",
        "RV32ISingleCycleFetchStage", "RV32ISingleCycleDecodeStage", "RV32ISingleCycleExecuteStage",
        "RV32ISingleCycleMemoryStage", "RV32ISingleCycleWritebackStage", "RV32ISingleCycleNextPCStage",
        "RV32ISingleCycleSystem", "RV32IFiveStageCore",
        "RV32IBaselineFetchStage", "RV32IBaselineDecodeStage",
        "RV32IBaselineExecuteStage", "RV32IBaselineMemoryStage",
        "RV32IBaselineDependencyUnit", "RV32IBaselineControl",
        "RV32IBaselinePipelineCore", "RV32IPipelineExecutionStatus",
        "RV32IIFIDPipelineRegister", "RV32IIDEXPipelineRegister",
        "RV32IEXMEMPipelineRegister", "RV32IMEMWBPipelineRegister",
        "RV32IForwardingUnit", "RV32IHazardDetectionUnit",
        "RV32IPredictionCounter", "RV32IBranchPredecode",
        "RV32IBranchRecovery", "RV32IBranchPredictor", "RV32IPredictionPath",
        "RV32IMemoryAlignmentUnit",
        "RV32IMemoryLanes", "RV32IMemoryRequest",
        "RV32IPipelineRetirementUnit", "RV32IPipelineCoordinator",
        "RV32IFetchStage", "RV32IDecodeStage", "RV32IExecuteStage",
        "RV32IMemoryStage", "RV32IWritebackStage",
        "Rewire", "SRLatch",
        "XORGate"
    };

    for (const auto width : {"8", "16", "32"}) {
        expected_types.insert(std::string("Cache<") + width + ">");
        expected_types.insert(std::string("CacheBankController<") + width + ">");
        expected_types.insert(std::string("TwoPortMemoryArbiter<") + width + ">");
        expected_types.insert(std::string("MemoryTransactionPort<") + width + ">");
        expected_types.insert(std::string("MemoryResponseBuffer<") + width + ">");
        for (const auto technology : {"ff", "sram", "dram", "rom", "nor-flash"}) {
            const std::string suffix = "<" + std::string(technology) + "," + width + ">";
            expected_types.insert("MemoryController" + suffix);
            expected_types.insert("MemoryEndpoint" + suffix);
        }
    }
    for (const auto width : {"1", "2", "3", "4", "5", "8", "16", "32"})
        expected_types.insert(std::string("Register<") + width + ">");
    for(const auto* type:{"MultiplyStep<4>","MultiplyStep<32>","DivideStep<4>","DivideStep<32>",
        "Multiplier<32>","Divider<32>","MulDivUnit<32>","RV32IMDecodeControlUnit","RV32IMDecodeStage","RV32IMExecuteStage",
        "RV32IMPipelineCoordinator","RV32IMFiveStageCore","DeviceRegisterPort<32>",
        "ClockedCounter<4>","ClockedCounter<32>","SynchronousFifo<8>","SynchronousFifo<32>",
        "ConsoleDevice","TimerDevice","ButtonDevice","FramebufferDisplay","LedPanel","MemorySubsystem","ComputerSystem"})expected_types.insert(type);
    // Public parameterized contracts, independently enumerated by their schema.
    for(const std::string w:{"8","16","32"}){
        for(const std::string unit:{"ALU","AddSub","ArithmeticUnit","LogicUnit","BarrelShifter","CompareSelect",
                "ALUFlagUnit","ALUResultSelector","RippleCarryAdder","ParallelPrefixAdder","ZeroDetect"})
            expected_types.insert(unit+"<"+w+">");
        for(const std::string count:{"2","4","8","16","32"})for(bool zero:{false,true}){
            if(w=="32"&&count=="32"&&zero)continue;
            expected_types.insert("RegisterFile<"+w+","+count+(zero?",zero>":",writable-zero>"));
        }
        for(const std::string unit:{"BusRouter","Bus","BusBridge","BusPortChecker"})expected_types.insert(unit+"<"+w+">");
        if(w=="32")continue;
        expected_types.insert("DeviceRegisterPort<"+w+">");
        expected_types.insert("MultiplyStep<"+w+">");expected_types.insert("DivideStep<"+w+">");expected_types.insert("ClockedCounter<"+w+">");
    }
    expected_types.insert("SynchronousFifo<16>");
    for(const std::string w:{"4","8","16"})for(const std::string unit:{"Multiplier","Divider","MulDivUnit"})expected_types.insert(unit+"<"+w+">");
    for(const std::string w:{"1","4","8","16","32"})for(const std::string n:{"2","4","8","16","32"})
        expected_types.insert("Mux<"+n+","+w+">");
    for(size_t bits=1;bits<=5;++bits)for(bool suppress:{false,true})
        expected_types.insert("Decoder<"+std::to_string(bits)+(suppress?",zero-disabled>":">"));
    // Chapter 6: the accelerator parts.
    for(const std::string w:{"4","8","16","32"}){expected_types.insert("ArrayMultiplier<"+w+">");expected_types.insert("ArrayMulDivUnit<"+w+">");}
    expected_types.insert("MacCell");expected_types.insert("Requantizer");expected_types.insert("RequantizerPipelined");
    for(const std::string n:{"2","4","8","16"})expected_types.insert("SystolicArray<"+n+">");
    for(const std::string n:{"4","8","16"})expected_types.insert("MatrixUnit<"+n+">");
    // Chapter 7: the float blocks at the sizes the FP16/FP32 units use, and the units.
    for(size_t w:circuit::floating::leadingZeroWidths())expected_types.insert("LeadingZeroCounter<"+std::to_string(w)+">");
    for(size_t w:circuit::floating::alignShiftWidths())expected_types.insert("AlignShifter<"+std::to_string(w)+">");
    for(size_t w:circuit::floating::normalizeShiftWidths())expected_types.insert("NormalizeShifter<"+std::to_string(w)+">");
    for(size_t p:circuit::floating::rounderPrecisions())expected_types.insert("Rounder<"+std::to_string(p)+">");
    expected_types.insert("FloatExecuteUnit");
    for(const std::string t:{"FloatRegisterFile","RV32IMFDecodeControlUnit","RV32IMFDecodeStage","RV32IMFExecuteStage","RV32IMFFiveStageCore"})
        expected_types.insert(t);
    // Part III: the GPU's hardware units.
    expected_types.insert("GpuIntegerLane");
    expected_types.insert("GpuFloatLane");
    expected_types.insert("GpuSlowUnit");
    expected_types.insert("GpuSimtCore<4,2,16>");
    expected_types.insert("GpuSimtCore<8,4,32>");
    expected_types.insert("GpuSimtCore<32,16,32>");
    // Part III stages 9-12 and campaign 3: sub-partitions, SMs, memory path and the GPU.
    for(const auto* type:{"GpuSubPartition<2,32,16,32,4>","GpuSubPartition<4,4,2,16,4>","GpuSubPartition<8,8,4,32,1>",
            "GpuSubPartition<8,8,4,32,4>","GpuSubPartition<8,8,4,32,16>","GpuSm<1,2,32,16,32,4,1>","GpuSm<1,4,4,2,16,4,1>",
            "GpuSm<1,8,8,4,32,16,1>","GpuSm<4,8,8,4,32,16,2>","GpuSharedMemory<4,1>","GpuSharedMemory<8,1>","GpuSharedMemory<8,2>",
            "GpuSharedMemory<32,1>","GpuL1<4>","GpuL1<6>","GpuL2<5>","GpuL2<6>","GpuPortMux<4,4>","GpuSharedMux<4,8>","GpuSfu",
            "GpuTensorUnit","GpuMemoryController","GpuCrossbar<2,2>","GpuCrossbar<4,2>","GpuCommandProcessor<1>",
            "GpuCommandProcessor<2>","GpuCommandProcessor<4>","GpuDevice","GpuDevice<1>","GpuDevice<4>"})expected_types.insert(type);
    expected_types.insert("DotProductUnit<2>");expected_types.insert("DotProductUnit<4>");
    expected_types.insert("DotProductUnitPipelined<2>");expected_types.insert("DotProductUnitPipelined<4>");
    expected_types.insert("TensorCore<2,2,2>");expected_types.insert("TensorCore<4,4,4>");
    expected_types.insert("FloatConvert<FP16,FP32>");expected_types.insert("FloatConvert<FP32,FP16>");
    for(const std::string unit:{"FloatAdder","FloatMultiplier","FloatFma","FloatFmaPipelined","FloatDivSqrt","FloatCompare","FloatClassify","FloatToInt","IntToFloat"})
        for(const std::string f:{"FP16","FP32"})expected_types.insert(unit+"<"+f+">");
    // Word gates exist at every width 2..32 (§ 1.3).
    for(unsigned w=2;w<=32;++w)for(const std::string kind:{"AND","NAND","OR","NOR","XOR","NOT"})
        expected_types.insert(kind+"Gate<"+std::to_string(w)+">");
    for (const auto& type : expected_types)
        require(registered_types.count(type) != 0,
                "Built-in catalog is missing production module TypeName: " + type);
    for (const auto& type : registered_types)
        require(expected_types.count(type) != 0,
                "Production module TypeName is missing from the expected inventory: " + type);
    require(implementation_count >= expected_types.size(),
            "Built-in catalog unexpectedly lost implementation variants");
}

std::string RecursiveBuildProfileTest::getTestName() const {
    return "RecursiveBuildProfileTest";
}

void RecursiveBuildProfileTest::verifyResults() {
    const auto catalog = circuit::createBuiltinComponentCatalog();
    const auto architecture_profile =
        rv32i::architectureStructuralProfile(
            *catalog, "rv32i-architecture-profile-test");
    const std::set<std::string> behavioral_memory_contracts{
        std::string(circuit::storage::registerFile(32,32).id()),
        std::string(circuit::families::registerWord(32).id()),
        std::string(circuit::families::FlipFlopCell.id()),
    };
    size_t rv32i_contracts = 0;
    size_t reusable_contracts = 0;
    for (const auto& contract : catalog->contracts()) {
        const auto decision = architecture_profile.decide(
            "probe", 0, contract.id, {});
        require(
            decision.fidelity.has_value(),
            "RV32I architecture profile left a contract undecided: "
                + contract.id);
        if (behavioral_memory_contracts.contains(contract.id)) {
            require(
                *decision.fidelity
                    == circuit::Fidelity::Behavioral,
                "RV32I architecture profile did not compact memory "
                "contract " + contract.id);
        } else if (contract.id.starts_with("rv32i.")) {
            ++rv32i_contracts;
            require(
                *decision.fidelity
                    == circuit::Fidelity::Structural,
                "RV32I architecture profile did not preserve "
                "structural contract " + contract.id);
        } else {
            ++reusable_contracts;
            require(
                *decision.fidelity
                    == circuit::Fidelity::Behavioral,
                "RV32I architecture profile did not compact reusable "
                "contract " + contract.id);
        }
    }
    require(
        rv32i_contracts > 0 && reusable_contracts > 0,
        "RV32I architecture profile audit lacked both contract groups");

    const circuit::ComponentBuildRequest request{
        "rv32i.core.educational-single-cycle", "core", {}, {}, {}, {}};
    auto profile = circuit::structuralThroughDepth(
        0, circuit::UnavailableFidelityPolicy::UseOnlyAvailableAndRecordException);
    const auto result = catalog->createRoot(request, std::move(profile));

    require(result.root->getSelectedFidelity() == "structural",
            "Depth-zero profile must keep the RV32I core structural");
    const std::map<std::string, std::string> expected_children{
        {"FETCH", "RV32ISingleCycleFetchStage"},
        {"DECODE", "RV32ISingleCycleDecodeStage"},
        {"EXECUTE", "RV32ISingleCycleExecuteStage"},
        {"MEMORY", "RV32ISingleCycleMemoryStage"},
        {"WRITEBACK", "RV32ISingleCycleWritebackStage"},
        {"NEXT_PC", "RV32ISingleCycleNextPCStage"},
        {"EXECUTION_STATUS", "RV32IExecutionControlStatusUnit"},
    };
    for (const auto& [name, type] : expected_children) {
        const auto found = std::find_if(
            result.root->getChildren().begin(), result.root->getChildren().end(),
            [&](const auto& child) { return child->getName() == name; });
        require(found != result.root->getChildren().end(),
                "Profile-built RV32I core omitted child " + name);
        require((*found)->getTypeName() == type,
                "Profile selected wrong implementation for " + name);
        require((*found)->getSelectedFidelity() == "behavioral",
                "Selected RV32I child lacks behavioral instance metadata");
        require((*found)->getChildren().empty(),
                "Behavioral RV32I child must remain a black box");
    }

    const auto entries = result.manifest->entries();
    const auto root_entry = std::find_if(entries.begin(), entries.end(),
        [](const auto& entry) { return entry.path == "core"; });
    require(root_entry != entries.end(), "Build manifest omitted RV32I root");

    auto strict_profile = circuit::strictAllStructural();
    const auto strict = catalog->createRoot(request, std::move(strict_profile));
    std::vector<std::shared_ptr<Component>> pending{strict.root};
    size_t visited = 0;
    while (!pending.empty()) {
        auto component = std::move(pending.back());
        pending.pop_back();
        ++visited;
        require(component->getSelectedFidelity() != "behavioral",
                "Strict structural RV32I core contains a behaviorally selected "
                "descendant at " + component->getID());
        pending.insert(pending.end(), component->getChildren().begin(),
                       component->getChildren().end());
    }
    require(visited > result.root->getChildren().size(),
            "Strict structural RV32I profile did not expand its lower-level topology");
    const auto strict_entries = strict.manifest->entries();
    const auto strict_root = std::find_if(strict_entries.begin(), strict_entries.end(),
        [](const auto& entry) { return entry.path == "core"; });
    require(strict_root != strict_entries.end(),
            "Strict structural RV32I manifest omitted the root");

    auto mixed_profile =
        circuit::BuildProfileBuilder("behavioral-below-alu")
            .addRule(circuit::preferFidelity(
                circuit::Fidelity::Behavioral,
                circuit::ProfileSelector::subtree("alu"),
                "make the ALU subtree behavioral"))
            .addRule(circuit::preferFidelity(
                circuit::Fidelity::Structural,
                circuit::ProfileSelector::exactPath("alu"),
                "keep the ALU itself structural"))
            .unavailablePolicy(
                circuit::UnavailableFidelityPolicy::
                    UseOnlyAvailableAndRecordException)
            .build();
    const auto mixed_alu = catalog->createRoot(
        circuit::families::rv32iALU().request("alu"),
        std::move(mixed_profile));
    require(
        mixed_alu.root->getSelectedFidelity() == "structural",
        "Exact ALU root selection was overridden by its descendant profile");
    // The ALU's arithmetic, logic, shift and zero-detect units are catalog
    // families: a profile that makes the ALU subtree behavioral selects each
    // unit's compact form where it has one, and leaves a unit without one
    // gate-level (never an empty black box).
    const std::set<std::string> gate_level_alu_units{
        "ARITHMETIC", "LOGIC", "SHIFT", "ARITHMETIC_ZERO"};
    size_t found_units = 0;
    // ARITHMETIC_ZERO lives inside the compare unit: a compact compare unit
    // has no gate-level descendants to find.
    size_t hidden_units = 0;
    std::vector<std::shared_ptr<Component>> pending_alu{mixed_alu.root};
    while (!pending_alu.empty()) {
        auto child = pending_alu.back();
        pending_alu.pop_back();
        if (child->getName() == "COMPARE" && child->getSelectedFidelity() == "behavioral") ++hidden_units;
        if (gate_level_alu_units.count(child->getName()) == 0) {
            pending_alu.insert(pending_alu.end(), child->getChildren().begin(), child->getChildren().end());
            continue;
        }
        ++found_units;
        const auto available = child->getAvailableFidelities();
        const bool compact = std::find(available.begin(), available.end(), "behavioral") != available.end();
        require(
            compact ? child->getSelectedFidelity() == "behavioral"
                    : (child->getSelectedFidelity() != "behavioral" && !child->getChildren().empty()),
            "ALU unit did not follow the behavioral ALU subtree rule: " + child->getName());
    }
    require(
        found_units + hidden_units == gate_level_alu_units.size(),
        "Structural ALU omitted one of its units");

    auto mixed_system_profile =
        circuit::BuildProfileBuilder("behavioral-core")
            .addRule(circuit::preferFidelity(
                circuit::Fidelity::Behavioral,
                circuit::ProfileSelector::subtree("system"),
                "compact system subtree"))
            .addRule(circuit::preferFidelity(
                circuit::Fidelity::Structural,
                circuit::ProfileSelector::exactPath("system"),
                "visible system wrapper"))
            .unavailablePolicy(
                circuit::UnavailableFidelityPolicy::
                    UseOnlyAvailableAndRecordException)
            .build();
    const auto mixed_system = catalog->createRoot(
        circuit::families::RV32ISingleCycleSystem.request("system"),
        std::move(mixed_system_profile));
    const auto structural_system =
        std::dynamic_pointer_cast<RV32ISingleCycleSystem>(
            mixed_system.root);
    require(
        structural_system != nullptr,
        "Profile did not keep the system wrapper structural");
    require(
        structural_system->core() != nullptr
            && structural_system->core()->getSelectedFidelity()
                == "behavioral",
        "One recursive profile did not select the nested core");
    require(
        structural_system->snapshotArchitecturalState()
                .toKnownState().pc == 0,
        "Structural system could not observe its selected core through "
        "the fidelity-independent state capability");
}

std::string ComponentTestModelTest::getTestName() const {
    return "ComponentTestModelTest";
}

void ComponentTestModelTest::verifyResults() {
    using namespace circuit::test;

    ComponentTestSpec spec{
        "FlipFlopCellTest",
        std::string(circuit::families::FlipFlopCell.id()),
        "FLIP_FLOP_CELL_ROOT",
        {},
        {},
    };
    ActionScenario scenario{
        "contract",
        {},
        {
            {
                "reset",
                CheckpointKind::AfterEdge,
                {
                    {"D", logicBit(false)},
                    {"WE", logicBit(false)},
                    {"CLK", logicBit(false)},
                    {"RST", logicBit(true)},
                },
                {{"Q", logicBit(false)}},
            },
            {
                "armed",
                CheckpointKind::Settled,
                {
                    {"D", logicBit(true)},
                    {"WE", logicBit(true)},
                    {"RST", logicBit(false)},
                },
                {{"Q", logicBit(false)}},
            },
            {
                "write-one",
                CheckpointKind::AfterEdge,
                {{"CLK", logicBit(true)}},
                {{"Q", logicBit(true)}},
            },
            {
                "falling-edge",
                CheckpointKind::AfterEdge,
                {{"CLK", logicBit(false)}},
                {{"Q", logicBit(true)}},
            },
            {
                "prepare-unknown",
                CheckpointKind::Settled,
                {{"D", logicBit(LogicValue::UNKNOWN)}},
                {{"Q", logicBit(true)}},
            },
            {
                "write-unknown",
                CheckpointKind::AfterEdge,
                {{"CLK", logicBit(true)}},
                {{"Q", logicBit(LogicValue::UNKNOWN)}},
            },
        },
        {10'000, 100'000},
    };
    spec.scenarios.push_back(scenario);

    ComponentTestRunner runner;
    auto runs = runner.runAll(spec, spec.scenarios.front());
    require(runs.targets.size() == 2,
            "Unified component test must run both FlipFlopCell fidelities");
    require(runs.targets[0].root != runs.targets[1].root,
            "Fidelity runs must use independent component trees");
    require(runs.targets[0].simulator != runs.targets[1].simulator,
            "Fidelity runs must use independent simulators");
    for (const auto& target : runs.targets) {
        require(target.completed, "Run artifact must be immutable-ready");
        require(target.checkpoints.size() == scenario.actions.size(),
                "Run artifact omitted checkpoints");
        for (size_t index = 1; index < target.checkpoints.size(); ++index) {
            require(
                target.checkpoints[index].actual_time
                    > target.checkpoints[index - 1].actual_time,
                "Checkpoint times must be strictly increasing");
        }
        require(
            target.profile != nullptr
                && target.profile->name().starts_with(
                    "canonical-default-"),
            "Component test did not preserve its recursive base profile");
        require(target.manifest != nullptr
                    && !target.manifest->entries().empty(),
                "Run artifact omitted its build manifest");
    }

    auto corrupted = runs.targets.back();
    corrupted.checkpoints.back().pins.outputs.at("Q") =
        logicBit(LogicValue::LOW);
    requireThrows<std::runtime_error>(
        [&] { ComponentTestRunner::compare(runs.targets.front(), corrupted); },
        "Automatic public-pin comparison failed to detect corruption");

    auto named_profile =
        circuit::BuildProfileBuilder("explicit-profile").build();
    auto configured = runner.run(
        spec,
        spec.scenarios.front(),
        std::move(named_profile));
    require(
        configured.root_fidelity == circuit::Fidelity::Structural,
        "Explicit run configuration did not preserve the forced DUT fidelity");
    require(
        configured.profile
            && configured.profile->name()
                == "explicit-profile",
        "Explicit run did not preserve the recursive profile");
}
