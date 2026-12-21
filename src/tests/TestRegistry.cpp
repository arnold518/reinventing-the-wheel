#include "tests/AcceleratorTests.hpp"
#include "tests/FloatTests.hpp"
#include "tests/GpuTests.hpp"
namespace circuit::rv32f_test { void appendRV32IMFTests(std::vector<TestRegistryEntry>&); }
#include "tests/TestRegistry.hpp"
#include "tests/RV32IMPhase3Tests.hpp"
#include "tests/WordALUTests.hpp"
#include "tests/SimulationTimeTests.hpp"
#include "tests/RV32IMRecordedTests.hpp"

#include "tests/ArithmeticLogicTests.hpp"
#include "tests/ALUUnitTests.hpp"
#include "tests/ALUIntegrationTests.hpp"
#include "tests/CorePrimitiveTests.hpp"
#include "tests/ComponentSelectionTests.hpp"
#include "tests/FullCircuitTest.hpp"
#include "tests/MemoryComponentTests.hpp"
#include "tests/FFMemoryTests.hpp"
#include "tests/SRAMTests.hpp"
#include "tests/MemoryDeviceTests.hpp"
#include "tests/MemoryEndpointTests.hpp"
#include "tests/CacheTests.hpp"
#include "tests/RV32IALUTests.hpp"
#include "tests/PipelineControlSweepTests.hpp"
#include "tests/WordGateTests.hpp"
#include "tests/CompactFormEquivalenceTests.hpp"
#include "tests/SystemTests.hpp"
#include "tests/RV32IBlockStandaloneTests.hpp"
#include "tests/RV32IMemoryAccessTests.hpp"
#include "tests/RV32IControlTests.hpp"
#include "tests/RV32IDecoderTests.hpp"
#include "tests/RV32IElfTests.hpp"
#include "tests/RV32IExternalValidationTests.hpp"
#include "tests/RV32IFiveStageTests.hpp"
#include "tests/RV32IPredictionTests.hpp"
#include "tests/RV32IInstructionLockstepTests.hpp"
#include "tests/RV32IInstructionOracleTests.hpp"
#include "tests/RV32IPipelineBlockTests.hpp"
#include "tests/RV32IProgramCases.hpp"
#include "tests/RV32IProgramTests.hpp"
#include "tests/RV32ISingleCycleTests.hpp"
#include "tests/RV32ISingleCycleStageTests.hpp"
#include "tests/RV32IBaselinePipelineTests.hpp"
#include "tests/UtilityComponentTests.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "modules/rv32i/RV32IFiveStageCore.hpp"
#include <algorithm>
#include <set>

namespace {
template<typename TestT>
TestRegistryEntry entry(const std::string& name) {
    return {
        name,
        name,
        RegisteredTestKind::Infrastructure,
        {},
        {},
        {"simulation"},
        [] { return std::make_unique<TestT>(); },
    };
}

RegisteredTestKind componentKind(
    const std::string& contract_id) {
    static const std::set<std::string> sequential{
        "timing.clock",
        "sequential.sr-latch",
        "sequential.gated-d-latch",
        "sequential.d-flip-flop",
        "memory.ff.cell",
        "rv32i.memory-request",
        "rv32i.execution-status",
        "rv32i.single-cycle.fetch",
        "rv32i.single-cycle.decode",
        "rv32i.pipeline-register.if-id",
        "rv32i.pipeline-register.id-ex",
        "rv32i.pipeline-register.ex-mem",
        "rv32i.pipeline-register.mem-wb",
        "memory.shared.response-buffer.8",
        "memory.shared.response-buffer.16",
        "memory.shared.response-buffer.32",
        "rv32i.pipeline.stage.fetch",
        "rv32i.pipeline.stage.decode",
        "rv32i.baseline.fetch",
        "rv32i.baseline.decode",
        "rv32i.prediction.predictor",
        "rv32i.prediction.path",
    };
    static const std::set<std::string> memory{
        "rv32i.register-file",
        };
    static const std::set<std::string> program{
        "rv32i.core.educational-single-cycle",
        "rv32i.core.educational-five-stage",
        "rv32i.system.educational-single-cycle",
        "rv32i.core.baseline-pipeline",
        "rv32im.core.educational-five-stage",
    };
    if (sequential.count(contract_id) != 0 || contract_id.starts_with("memory.ff.word.") ||
        contract_id.starts_with("storage.register.") || contract_id.starts_with("device.") ||
        contract_id.starts_with("bus.") || contract_id == "arithmetic.iterative.multiplier.32" ||
        contract_id == "arithmetic.iterative.divider.32" || contract_id == "arithmetic.iterative.mul-div.32" ||
        contract_id == "rv32im.pipeline.stage.decode" || contract_id == "rv32im.pipeline.stage.execute") {
        return RegisteredTestKind::Sequential;
    }
    const bool memory_part = contract_id != "memory.ff.cell" &&
        std::ranges::any_of(std::initializer_list<std::string_view>{"memory.ff.", "memory.sram.", "memory.dram.",
            "memory.rom.", "memory.nor-flash.", "memory.shared.", "memory.cache."},
            [&](std::string_view prefix) { return contract_id.starts_with(prefix); });
    if (memory.count(contract_id) != 0 || memory_part) {
        return RegisteredTestKind::Memory;
    }
    if (program.count(contract_id) != 0) {
        return RegisteredTestKind::Program;
    }
    return RegisteredTestKind::TruthTable;
}

void appendUnique(
    std::vector<std::string>& values,
    const std::string& value) {
    if (std::find(values.begin(), values.end(), value)
        == values.end()) {
        values.push_back(value);
    }
}

void attachComponentMetadata(
    std::vector<TestRegistryEntry>& entries) {
    const auto& catalog = circuit::builtinComponentCatalog();
    for (const auto& contract : catalog.contracts()) {
        std::set<std::string> evidence_ids;
        for (const auto& implementation :
             catalog.implementationsFor(contract.id)) {
            evidence_ids.insert(
                implementation.evidence.contract_tests.begin(),
                implementation.evidence.contract_tests.end());
        }
        for (const auto& evidence_id : evidence_ids) {
            const auto found = std::find_if(
                entries.begin(), entries.end(),
                [&](const auto& candidate) {
                    return candidate.name == evidence_id;
                });
            if (found == entries.end()) {
                continue;
            }
            appendUnique(found->contract_ids, contract.id);
            found->kind = componentKind(contract.id);
            appendUnique(found->labels, "contract");
            appendUnique(
                found->labels,
                toString(found->kind));
        }
    }
}

void classify(
    std::vector<TestRegistryEntry>& entries,
    const std::set<std::string>& names,
    RegisteredTestKind kind) {
    for (auto& entry : entries) {
        if (names.count(entry.name) == 0 || !entry.contract_ids.empty()) {
            continue;
        }
        entry.kind = kind;
        appendUnique(entry.labels, toString(kind));
    }
}

void attachNonComponentMetadata(
    std::vector<TestRegistryEntry>& entries) {
    classify(
        entries,
        {
            "FullCircuitTest",
            "RV32IInstructionLockstepHarnessTest",
            "RV32IExternalValidationSmokeTest",
            "RV32IProfileToggleSweepTest",
        },
        RegisteredTestKind::Integration);
    classify(
        entries,
        {
            "RV32IALUSliceTest",
            "RewireValidationTest",
            "RV32IDecoderTest",
            "RV32IControlTest",
            "RV32IElfLoaderTest",
            "RV32IProgramLoaderTest",
            "RV32IInstructionOracleTest",
            "RV32IInstructionLockstepMismatchDetectionTest",
        },
        RegisteredTestKind::Semantic);
    classify(
        entries,
        {"NativeMemoryDeviceTest", "CacheDirectMappedScenarioTest", "CacheScalableScenarioTest",
         "CacheTwoLevelScenarioTest"},
        RegisteredTestKind::Memory);
    for (auto& entry : entries) {
        if (entry.kind == RegisteredTestKind::Infrastructure) {
            appendUnique(entry.labels, "infrastructure");
        }
    }
}

void markVisualizable(
    std::vector<TestRegistryEntry>& entries) {
    static const std::set<std::string> additional{
        "FullCircuitTest",
        "WireTemplateTest",
        "RewireValidationTest",
        "RV32IProgramLoaderTest",
        "FFAlwaysReadyControllerTest",
        "RegisterTest",
        "NativeMemoryDeviceTest",
        "CacheDirectMappedScenarioTest",
        "CacheScalableScenarioTest",
        "CacheTwoLevelScenarioTest",
    };
    static const std::set<std::string> headless{
        "RegisterWidthsTest", "ClockedStateBitTest", "DecoderWidth5ZeroDisabledTest",
        "ALUWidthContractTest", "WidthComponentsTest", "ALUFidelityContractTest", "AdderWidthSweepTest", "WordGateSweepTest", "CompactFormEquivalenceTest", "GateListCompactEquivalenceTest",
        "SystemDescriptionTest", "BusInterconnectTest", "LedPanelTest", "GuestHeaderContentTest", "BusPortCheckerTest",
        "CacheReadTest", "CacheControllerLockstepTest", "TwoPortMemoryArbiterTest",
        // § 6: the checks behind the recorded accelerator scenarios.
        "ArrayMultiplierTest", "ArrayMulDivUnitTest", "MacCellTest", "RequantizerTest", "SystolicArrayTest", "MatrixUnitTest",
        // § 7: the sweeps behind the recorded float scenarios, and the RV32F checks.
        "LeadingZeroCounterTest", "AlignShifterTest", "NormalizeShifterTest", "RounderTest", "FloatAdderTest", "FloatMultiplierTest",
        "FloatFmaTest", "FloatFmaPipelinedTest", "FloatDivSqrtTest", "FloatCompareTest", "FloatClassifyTest", "FloatToIntTest",
        "IntToFloatTest", "FloatConvertTest", "DotProductUnitTest", "TensorCoreTest", "FloatExecuteUnitTest",
        "RV32FInstructionOracleTest", "RV32IMFCoreTest",
        // Programs on the new cores (the RV32IMF core; the RV32IM core as the machines build it).
        "RV32IMFRandomProgramTest", "RV32IMFDiscardTest", "RV32IMFCompiledProgramTest", "RV32IMMachineCoreProgramTest",
        "RV32IMFGateLevelTest",
        // Part III: the GPU hardware.
        "GpuIntegerLaneTest", "GpuFloatLaneTest", "GpuSlowUnitTest", "GpuSimtCoreTest", "GpuSimtCoreGateLevelTest", "GpuSimtCoreW32Test",
        // Stages 9-12 and campaign 3: checks that register their parts; their scenarios are the *ScenarioTest entries.
        "GpuSubPartitionTest", "GpuLatencyHidingTest", "GpuSharedMemoryTest", "GpuL1Test", "GpuSmTest", "GpuSfuTest", "GpuFullSmTest",
        "GpuTensorTest", "GpuDeviceTest", "GpuDeviceSizesTest",
    };
    for (auto& entry : entries) {
        if (headless.count(entry.name) != 0) {
            entry.visualizable = false;
            continue;
        }
        entry.visualizable =
            entry.visualizable
            || !entry.contract_ids.empty()
            || additional.count(entry.name) != 0;
    }
}
}

const char* toString(RegisteredTestKind kind) {
    switch (kind) {
        case RegisteredTestKind::Infrastructure:
            return "infrastructure";
        case RegisteredTestKind::Semantic:
            return "semantic";
        case RegisteredTestKind::Integration:
            return "integration";
        case RegisteredTestKind::TruthTable:
            return "truth-table";
        case RegisteredTestKind::Sequential:
            return "sequential";
        case RegisteredTestKind::Memory:
            return "memory";
        case RegisteredTestKind::Program:
            return "program";
    }
    return "unknown";
}

const std::vector<TestRegistryEntry>& getTestRegistry() {
    static const std::vector<TestRegistryEntry> registry = [] {
        std::vector<TestRegistryEntry> entries{
        entry<FullCircuitTest>("FullCircuitTest"),
        entry<WireTemplateTest>("WireTemplateTest"),
        entry<SimulatorAdvanceAndRecordTest>("SimulatorAdvanceAndRecordTest"),
        entry<SimulatorUnwiredOutputPinHistoryTest>("SimulatorUnwiredOutputPinHistoryTest"),
        entry<SimulatorDrainUntilIdleTest>("SimulatorDrainUntilIdleTest"),
        entry<SettlingAnalysisTest>("SettlingAnalysisTest"),
        entry<BuildProfileTest>("BuildProfileTest"),
        entry<ComponentCatalogSelectionTest>("ComponentCatalogSelectionTest"),
        entry<BuiltinComponentCatalogInventoryTest>("BuiltinComponentCatalogInventoryTest"),
        entry<RecursiveBuildProfileTest>("RecursiveBuildProfileTest"),
        entry<ComponentTestModelTest>("ComponentTestModelTest"),
        entry<NOTGateTest>("NOTGateTest"),
        entry<ANDGateTest>("ANDGateTest"),
        entry<ORGateTest>("ORGateTest"),
        entry<XORGateTest>("XORGateTest"),
        entry<NANDGateTest>("NANDGateTest"),
        entry<NORGateTest>("NORGateTest"),
        entry<SRLatchTest>("SRLatchTest"),
        entry<GatedDLatchTest>("GatedDLatchTest"),
        entry<DFlipFlopTest>("DFlipFlopTest"),
        entry<ClockGeneratorTest>("ClockGeneratorTest"),
        entry<FlipFlopCellTest>("FlipFlopCellTest"),
        entry<MemoryStorageTest>("MemoryStorageTest"),
        entry<MemoryTransactionPortTest>("MemoryTransactionPortTest"),
        entry<MemoryResponseBufferTest>("MemoryResponseBufferTest"),
        entry<RegisterWidthsTest>("RegisterWidthsTest"),
        entry<ClockedStateBitTest>("ClockedStateBitTest"),
        entry<MemoryControllerTest>("MemoryControllerTest"),
        entry<MemoryArbiterTest>("MemoryArbiterTest"),
        entry<TwoPortMemoryArbiterTest>("TwoPortMemoryArbiterTest"),
        entry<FFAlwaysReadyControllerTest>("FFAlwaysReadyControllerTest"),
        entry<MemoryEndpointFFTest>("MemoryEndpointFFTest"),
        entry<MemoryEndpointSRAMTest>("MemoryEndpointSRAMTest"),
        entry<MemoryEndpointDRAMTest>("MemoryEndpointDRAMTest"),
        entry<MemoryEndpointROMTest>("MemoryEndpointROMTest"),
        entry<MemoryEndpointFlashTest>("MemoryEndpointFlashTest"),
        entry<ScalableMemoryEndpointTest>("ScalableMemoryEndpointTest"),
        entry<NativeMemoryDeviceTest>("NativeMemoryDeviceTest"),
        entry<NativeMemoryDeviceContractTest>("NativeMemoryDeviceContractTest"),
        entry<MemoryEndpointContractTest>("MemoryEndpointContractTest"),
        entry<MemoryEndpointTimingTest>("MemoryEndpointTimingTest"),
        entry<CacheReadTest>("CacheReadTest"),
        entry<CacheControllerLockstepTest>("CacheControllerLockstepTest"),
        entry<CacheComponentScenarioTest>("CacheComponentScenarioTest"),
        entry<CacheDirectMappedScenarioTest>("CacheDirectMappedScenarioTest"),
        entry<CacheScalableScenarioTest>("CacheScalableScenarioTest"),
        entry<CacheTwoLevelScenarioTest>("CacheTwoLevelScenarioTest"),
        entry<FFMemoryTest>("FFMemoryTest"),
        entry<FFWordTest>("FFWordTest"),
        entry<FFWordContractTest>("FFWordContractTest"),
        entry<FFStorageBankTest>("FFStorageBankTest"),
        entry<FFStorageBankContractTest>("FFStorageBankContractTest"),
        entry<FFMemoryFidelityTest>("FFMemoryFidelityTest"),
        entry<SRAMCellTest>("SRAMCellTest"),
        entry<SRAMRowTest>("SRAMRowTest"),
        entry<SRAMBitlinePairTest>("SRAMBitlinePairTest"),
        entry<SRAMRowDecoderTest>("SRAMRowDecoderTest"),
        entry<SRAMPrechargeTest>("SRAMPrechargeTest"),
        entry<SRAMWriteDriverTest>("SRAMWriteDriverTest"),
        entry<SRAMSenseAmplifierTest>("SRAMSenseAmplifierTest"),
        entry<SRAMColumnSelectorTest>("SRAMColumnSelectorTest"),
        entry<SRAMAccessControlTest>("SRAMAccessControlTest"),
        entry<SRAMOutputBufferTest>("SRAMOutputBufferTest"),
        entry<SRAMStorageBankTest>("SRAMStorageBankTest"),
        entry<SRAMTest>("SRAMTest"),
        entry<SRAMSubarrayTest>("SRAMSubarrayTest"),
        entry<SRAMClockedTest>("SRAMClockedTest"),
        entry<SRAMClockedSubarrayTest>("SRAMClockedSubarrayTest"),
        entry<SRAMContractTest>("SRAMContractTest"),
        entry<SRAMTimingTest>("SRAMTimingTest"),
        entry<MatrixRowDecoderTest>("MatrixRowDecoderTest"),
        entry<MatrixColumnMuxTest>("MatrixColumnMuxTest"),
        entry<MatrixWriteDistributorTest>("MatrixWriteDistributorTest"),
        entry<StaticReadColumnTest>("StaticReadColumnTest"),
        entry<MemoryOutputBufferTest>("MemoryOutputBufferTest"),
        entry<ROMCellTest>("ROMCellTest"),
        entry<ROMRowTest>("ROMRowTest"),
        entry<ROMAddressControlTest>("ROMAddressControlTest"),
        entry<ROMStorageBankTest>("ROMStorageBankTest"),
        entry<ROMTest>("ROMTest"),
        entry<DRAMCellTest>("DRAMCellTest"),
        entry<DRAMRowTest>("DRAMRowTest"),
        entry<DRAMSenseColumnTest>("DRAMSenseColumnTest"),
        entry<DRAMStorageBankTest>("DRAMStorageBankTest"),
        entry<DRAMCommandControlTest>("DRAMCommandControlTest"),
        entry<DRAMTest>("DRAMTest"),
        entry<NORFlashCellTest>("NORFlashCellTest"),
        entry<NORFlashRowTest>("NORFlashRowTest"),
        entry<NORFlashStorageBankTest>("NORFlashStorageBankTest"),
        entry<NORFlashCommandControlTest>("NORFlashCommandControlTest"),
        entry<NORFlashTest>("NORFlashTest"),
        entry<MemoryHelperContractTest>("MemoryHelperContractTest"),
        entry<MemoryDeviceContractTest>("MemoryDeviceContractTest"),
        entry<MemoryDeviceTimingTest>("MemoryDeviceTimingTest"),
        entry<FFMemoryContractTest>("FFMemoryContractTest"),
        entry<RegisterTest>("RegisterTest"),
        entry<RegisterFileWidth32Count32Test>("RegisterFileWidth32Count32Test"),
        entry<RewireTest>("RewireTest"),
        entry<RewireValidationTest>("RewireValidationTest"),
        entry<BitSplitter1Test>("BitSplitter1Test"),
        entry<BitSplitter2Test>("BitSplitter2Test"),
        entry<BitSplitter3Test>("BitSplitter3Test"),
        entry<BitSplitter4Test>("BitSplitter4Test"),
        entry<BitSplitter5Test>("BitSplitter5Test"),
        entry<BitSplitter8Test>("BitSplitter8Test"),
        entry<BitSplitter16Test>("BitSplitter16Test"),
        entry<BitSplitter32Test>("BitSplitter32Test"),
        entry<BitJoiner1Test>("BitJoiner1Test"),
        entry<BitJoiner2Test>("BitJoiner2Test"),
        entry<BitJoiner3Test>("BitJoiner3Test"),
        entry<BitJoiner4Test>("BitJoiner4Test"),
        entry<BitJoiner5Test>("BitJoiner5Test"),
        entry<BitJoiner8Test>("BitJoiner8Test"),
        entry<BitJoiner16Test>("BitJoiner16Test"),
        entry<BitJoiner32Test>("BitJoiner32Test"),
        entry<ConstantValue1Test>("ConstantValue1Test"),
        entry<ConstantValue2Test>("ConstantValue2Test"),
        entry<ConstantValue4Test>("ConstantValue4Test"),
        entry<ConstantValue8Test>("ConstantValue8Test"),
        entry<ConstantValue32Test>("ConstantValue32Test"),
        entry<HalfAdderTest>("HalfAdderTest"),
        entry<FullAdderTest>("FullAdderTest"),
        entry<Mux2Width1Test>("Mux2Width1Test"),
        entry<Mux4Width1Test>("Mux4Width1Test"),
        entry<Mux8Width1Test>("Mux8Width1Test"),
        entry<Mux32Width1Test>("Mux32Width1Test"),
        entry<Mux2Width4Test>("Mux2Width4Test"),
        entry<Mux2Width32Test>("Mux2Width32Test"),
        entry<Mux4Width32Test>("Mux4Width32Test"),
        entry<Mux8Width8Test>("Mux8Width8Test"),
        entry<Mux8Width32Test>("Mux8Width32Test"),
        entry<Mux32Width32Test>("Mux32Width32Test"),
        entry<DecoderWidth5Test>("DecoderWidth5Test"),
        entry<DecoderWidth5ZeroDisabledTest>("DecoderWidth5ZeroDisabledTest"),
        entry<RippleCarryAdderWidth8Test>("RippleCarryAdderWidth8Test"),
        entry<ZeroDetectWidth8Test>("ZeroDetectWidth8Test"),
        entry<AddSubWidth8Test>("AddSubWidth8Test"),
        entry<ArithmeticUnitWidth8Test>("ArithmeticUnitWidth8Test"),
        entry<LogicUnitWidth8Test>("LogicUnitWidth8Test"),
        entry<BarrelShifterWidth8Test>("BarrelShifterWidth8Test"),
        entry<CompareSelectWidth8Test>("CompareSelectWidth8Test"),
        entry<ALUFlagUnitWidth8Test>("ALUFlagUnitWidth8Test"),
        entry<ALUContractTest>("ALUContractTest"),
        entry<ALUFidelityContractTest>("ALUFidelityContractTest"),
        entry<ALUControlDecoderTest>("ALUControlDecoderTest"),
        entry<ALUResultSelectorWidth8Test>("ALUResultSelectorWidth8Test"),
        entry<ALUHierarchyTest>("ALUHierarchyTest"),
        entry<ParallelPrefixAdderWidth32Test>("ParallelPrefixAdderWidth32Test"),
        entry<ZeroDetectWidth32Test>("ZeroDetectWidth32Test"),
        entry<RV32IMemoryLanesTest>("RV32IMemoryLanesTest"),
        entry<RV32IMemoryRequestTest>("RV32IMemoryRequestTest"),
        entry<RV32IALUControlTest>("RV32IALUControlTest"),
        entry<RV32IALUAddSubTest>("RV32IALUAddSubTest"),
        entry<RV32IALULogicTest>("RV32IALULogicTest"),
        entry<RV32IALUShifterTest>("RV32IALUShifterTest"),
        entry<RV32IALUCompareTest>("RV32IALUCompareTest"),
        entry<RV32IALUResultSelectTest>("RV32IALUResultSelectTest"),
        entry<RV32IALUTest>("RV32IALUTest"),
        entry<RV32IALUSliceTest>("RV32IALUSliceTest"),
        entry<RV32IDecodeControlUnitTest>("RV32IDecodeControlUnitTest"),
        entry<RV32IExecutionControlStatusUnitTest>(
            "RV32IExecutionControlStatusUnitTest"),
        entry<RV32IIFIDPipelineRegisterTest>(
            "RV32IIFIDPipelineRegisterTest"),
        entry<RV32IIDEXPipelineRegisterTest>(
            "RV32IIDEXPipelineRegisterTest"),
        entry<RV32IEXMEMPipelineRegisterTest>(
            "RV32IEXMEMPipelineRegisterTest"),
        entry<RV32IMEMWBPipelineRegisterTest>(
            "RV32IMEMWBPipelineRegisterTest"),
        entry<RV32IForwardingUnitTest>(
            "RV32IForwardingUnitTest"),
        entry<RV32IHazardDetectionUnitTest>(
            "RV32IHazardDetectionUnitTest"),
        entry<RV32IPipelineControlSweepTest>(
            "RV32IPipelineControlSweepTest"),
        entry<WordGateSweepTest>("WordGateSweepTest"),
        entry<CompactFormEquivalenceTest>("CompactFormEquivalenceTest"),
        entry<GateListCompactEquivalenceTest>("GateListCompactEquivalenceTest"),
        entry<RV32IMemoryAlignmentUnitTest>(
            "RV32IMemoryAlignmentUnitTest"),
        entry<RV32IPipelineRetirementUnitTest>(
            "RV32IPipelineRetirementUnitTest"),
        entry<RV32IPipelineCoordinatorTest>(
            "RV32IPipelineCoordinatorTest"),
        entry<RV32IFetchStageTest>(
            "RV32IFetchStageTest"),
        entry<RV32IDecodeStageTest>(
            "RV32IDecodeStageTest"),
        entry<RV32IExecuteStageTest>(
            "RV32IExecuteStageTest"),
        entry<RV32IMemoryStageTest>(
            "RV32IMemoryStageTest"),
        entry<RV32IPipelineExecutionStatusTest>("RV32IPipelineExecutionStatusTest"),
        entry<RV32IWritebackStageTest>(
            "RV32IWritebackStageTest"),
        entry<RV32IFiveStageCoreTest>(
            "RV32IFiveStageCoreTest"),
        entry<RV32IPredictionCounterTest>("RV32IPredictionCounterTest"),
        entry<RV32IBranchPredecodeTest>("RV32IBranchPredecodeTest"),
        entry<RV32IBranchPredictorTest>("RV32IBranchPredictorTest"),
        entry<RV32IBranchRecoveryTest>("RV32IBranchRecoveryTest"),
        entry<RV32IPredictionPathTest>("RV32IPredictionPathTest"),
        entry<RV32IBitPatternMatcherTest>("RV32IBitPatternMatcherTest"),
        entry<RV32IDecoderTest>("RV32IDecoderTest"),
        entry<RV32IControlTest>("RV32IControlTest"),
        entry<RV32IElfLoaderTest>("RV32IElfLoaderTest"),
        entry<RV32IExternalValidationSmokeTest>(
            "RV32IExternalValidationSmokeTest"),
        entry<RV32IProgramLoaderTest>("RV32IProgramLoaderTest"),
        entry<RV32IInstructionOracleTest>("RV32IInstructionOracleTest"),
        entry<RV32IInstructionLockstepHarnessTest>("RV32IInstructionLockstepHarnessTest"),
        entry<RV32IInstructionLockstepMismatchDetectionTest>("RV32IInstructionLockstepMismatchDetectionTest"),
        entry<RV32ISingleCycleCoreTest>("RV32ISingleCycleCoreTest"),
        entry<RV32ISingleCycleFetchStageTest>("RV32ISingleCycleFetchStageTest"),
        entry<RV32ISingleCycleDecodeStageTest>("RV32ISingleCycleDecodeStageTest"),
        entry<RV32ISingleCycleExecuteStageTest>("RV32ISingleCycleExecuteStageTest"),
        entry<RV32ISingleCycleMemoryStageTest>("RV32ISingleCycleMemoryStageTest"),
        entry<RV32ISingleCycleWritebackStageTest>("RV32ISingleCycleWritebackStageTest"),
        entry<RV32ISingleCycleNextPCStageTest>("RV32ISingleCycleNextPCStageTest"),
        entry<RV32ISingleCycleStageIntegrationTest>("RV32ISingleCycleStageIntegrationTest"),
        entry<RV32IBaselineFetchStageTest>("RV32IBaselineFetchStageTest"),
        entry<RV32IBaselineDecodeStageTest>("RV32IBaselineDecodeStageTest"),
        entry<RV32IBaselineExecuteStageTest>("RV32IBaselineExecuteStageTest"),
        entry<RV32IBaselineMemoryStageTest>("RV32IBaselineMemoryStageTest"),
        entry<RV32IBaselineDependencyUnitTest>("RV32IBaselineDependencyUnitTest"),
        entry<RV32IBaselineControlTest>("RV32IBaselineControlTest"),
        entry<RV32IBaselinePipelineCoreTest>("RV32IBaselinePipelineCoreTest"),
        entry<RV32IProfileToggleSweepTest>(
            "RV32IProfileToggleSweepTest"),
        };
        for (size_t program_number = 1;
             program_number <= RV32IProgramCaseCount;
             ++program_number) {
            const auto name =
                rv32iProgramScenarioName(program_number);
            std::vector<std::string> labels{
                "simulation", "contract", "program", "rv32i",
                "system", "slow"};
            if (rv32iProgramCaseIsPerformance(program_number)) {
                labels.push_back("performance");
            }
            entries.push_back({
                name,
                "RV32ISingleCycleSystemTest",
                RegisteredTestKind::Program,
                {},
                "program-"
                    + std::string(program_number < 10 ? "0" : "")
                    + std::to_string(program_number),
                std::move(labels),
                [program_number] {
                    return std::make_unique<
                        RV32ISingleCycleSystemTest>(
                            program_number);
                },
            });
        }
        for (size_t program_number = 1;
             program_number <= RV32IProgramCaseCount;
             ++program_number) {
            const auto name =
                rv32iFiveStageProgramScenarioName(
                    program_number);
            std::vector<std::string> labels{
                "simulation", "integration", "program", "rv32i",
                "pipeline", "slow"};
            if (rv32iProgramCaseIsPerformance(program_number)) {
                labels.push_back("performance");
            }
            entries.push_back({
                name,
                "RV32IFiveStageCoreProgramTest",
                RegisteredTestKind::Program,
                {},
                "program-"
                    + std::string(
                        program_number < 10 ? "0" : "")
                    + std::to_string(program_number),
                std::move(labels),
                [program_number] {
                    return std::make_unique<
                        RV32IFiveStageCoreProgramTest>(
                            program_number, false, std::nullopt);
                },
                true,
            });
        }
        for(size_t n=1;n<=RV32IProgramCaseCount;++n) {
            const std::string scenario="program-"+std::string(n<10?"0":"")+std::to_string(n);
            std::vector<std::string> labels{"simulation","integration","program","rv32i","pipeline","baseline","slow"};
            if (n > RV32ICorrectnessProgramCaseCount) labels.push_back("performance");
            entries.push_back({"RV32IBaselinePipelineProgramTest/"+scenario,"RV32IBaselinePipelineProgramTest",
                RegisteredTestKind::Program,{},scenario,std::move(labels),
                [n]{return std::make_unique<RV32IBaselinePipelineProgramTest>(n);},true});
        }
        for (auto policy : {rv32i::PredictionPolicy::NotTaken,rv32i::PredictionPolicy::Taken,
                            rv32i::PredictionPolicy::BackwardTaken,rv32i::PredictionPolicy::OneBit,rv32i::PredictionPolicy::TwoBit}) {
            for (size_t n = 1; n <= RV32IProgramCaseCount; ++n) {
                const std::string scenario=std::string(rv32i::predictionPolicyName(policy))+"/program-"+std::string(n<10?"0":"")+std::to_string(n);
                std::vector<std::string> labels{"simulation","integration","program","rv32i","pipeline","prediction","slow"};
                if (n > RV32ICorrectnessProgramCaseCount) labels.push_back("performance");
                entries.push_back({"RV32IPredictionProgramTest/"+scenario,"RV32IPredictionProgramTest",RegisteredTestKind::Program,
                    {},scenario,std::move(labels),
                    [n,policy]{return std::make_unique<RV32IFiveStageCoreProgramTest>(n,false,rv32i::PredictionConfig{policy,16});},true});
            }
        }
        // The advanced core over one shared memory (two caches, the arbiter):
        // arrangement C-ID of §4.7, and the unified memory view of the visualizer.
        entries.push_back({"RV32ISharedMemoryProgramTest", "RV32ISharedMemoryProgramTest",
            RegisteredTestKind::Program, {}, "program-21",
            {"simulation","integration","program","rv32i","pipeline","cache","memory","slow"},
            []{return std::make_unique<RV32IFiveStageCoreProgramTest>(21,false,std::nullopt,RV32IMemoryArrangement::SharedL1);},true});
        // The other shared arrangements of §4.7 (A is the advanced core's own
        // program scenario): no caches, a shared cache, both.
        for (auto arrangement : {RV32IMemoryArrangement::Shared, RV32IMemoryArrangement::SharedL2, RV32IMemoryArrangement::SharedL1L2}) {
            const auto name = rv32iMemoryArrangementTestName(arrangement);
            entries.push_back({name, name, RegisteredTestKind::Program, {}, "program-21",
                {"simulation","integration","program","rv32i","pipeline","cache","memory","slow"},
                [arrangement]{return std::make_unique<RV32IFiveStageCoreProgramTest>(21,false,std::nullopt,arrangement);},true});
        }
        appendWordALUTests(entries);
        appendWordGateScenarios(entries);
        appendRV32IMPhase3Tests(entries);
        appendSimulationTimeTests(entries);
        appendRV32IMRecordedTests(entries);
        appendSystemTests(entries);
        appendAcceleratorTests(entries);
        circuit::floating::test::appendFloatTests(entries);
        circuit::rv32f_test::appendRV32IMFTests(entries);
        circuit::gpu_test::appendGpuTests(entries);
        circuit::gpu_test::appendGpuMemoryTests(entries);
        circuit::gpu_test::appendGpuDeviceTests(entries);
        attachComponentMetadata(entries);
        attachNonComponentMetadata(entries);
        markVisualizable(entries);
        for (auto& entry : entries)
            if (std::ranges::find(entry.labels,"phase4") != entry.labels.end()) entry.visualizable=false;
        for (auto& entry : entries)
            if (entry.name == "SimulationTimeTest" || entry.name == "SimulationTimePlaybackTest")
                entry.visualizable = false;
        for(auto& entry:entries) if(std::ranges::find(entry.labels,"phase3")!=entry.labels.end()) entry.visualizable=false;
        return entries;
    }();
    return registry;
}

std::unique_ptr<SimulationTest> createTestByName(const std::string& name) {
    const auto& registry = getTestRegistry();
    auto it = std::find_if(registry.begin(), registry.end(),
        [&](const TestRegistryEntry& entry) {
            return entry.name == name;
        });
    if (it == registry.end()) {
        return nullptr;
    }
    return it->create();
}

std::vector<std::string> getRegisteredTestNames() {
    std::vector<std::string> names;
    for (const auto& entry : getTestRegistry()) {
        names.push_back(entry.name);
    }
    return names;
}
