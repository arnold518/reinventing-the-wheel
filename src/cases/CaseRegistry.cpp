#include "cases/AcceleratorTests.hpp"
#include "cases/FloatTests.hpp"
#include "cases/GpuTests.hpp"
namespace circuit::rv32f_test { void appendRV32IMFTests(std::vector<circuit::cases::CaseFactory>&); }
#include "cases/CaseRegistry.hpp"
#include "cases/WordALUTests.hpp"
#include "cases/RV32IMRecordedTests.hpp"
#include "cases/RV32IMProgramTests.hpp"

#include "cases/ArithmeticLogicTests.hpp"
#include "cases/ALUUnitTests.hpp"
#include "cases/ALUIntegrationTests.hpp"
#include "cases/CorePrimitiveTests.hpp"
#include "cases/FullCircuitTest.hpp"
#include "cases/MemoryComponentTests.hpp"
#include "cases/FFMemoryTests.hpp"
#include "cases/SRAMTests.hpp"
#include "cases/MemoryDeviceTests.hpp"
#include "cases/MemoryEndpointTests.hpp"
#include "cases/CacheTests.hpp"
#include "cases/RV32IALUTests.hpp"
#include "cases/WordGateTests.hpp"
#include "cases/SystemTests.hpp"
#include "cases/RV32IBlockStandaloneTests.hpp"
#include "cases/RV32IMemoryAccessTests.hpp"
#include "cases/RV32IDecoderTests.hpp"
#include "cases/RV32IFiveStageTests.hpp"
#include "cases/RV32IPredictionTests.hpp"
#include "cases/RV32IPipelineBlockTests.hpp"
#include "workloads/RV32IProgramCases.hpp"
#include "cases/RV32IProgramTests.hpp"
#include "cases/RV32ISingleCycleTests.hpp"
#include "cases/RV32ISingleCycleStageTests.hpp"
#include "cases/RV32IBaselinePipelineTests.hpp"
#include "cases/UtilityComponentTests.hpp"
#include "modules/rv32i/RV32IFiveStageCore.hpp"
#include <map>
#include <stdexcept>

void appendRV32IMPhase3Scenarios(std::vector<circuit::cases::CaseFactory>&);

namespace circuit::cases {
namespace {

struct Definition {
    std::string name;
    std::string logical_test_id;
    CaseKind kind;
    std::vector<std::string> contract_ids;
    std::string scenario_id;
    std::vector<std::string> labels;
    bool visualizable;
};

const std::vector<Definition>& definitions() {
    static const std::vector<Definition> table{
#include "CaseDefinitions.inc"
    };
    return table;
}

std::vector<CaseSource>& caseSources() {
    static std::vector<CaseSource> sources;
    return sources;
}
bool registry_built = false;

template<typename TestT>
CaseFactory entry(const std::string& name) {
    return {name, [] { return std::make_unique<TestT>(); }};
}

std::vector<CaseFactory> factories() {
    std::vector<CaseFactory> entries{
    entry<FullCircuitTest>("FullCircuitTest"),
    entry<WireTemplateTest>("WireTemplateTest"),
    entry<SimulatorAdvanceAndRecordTest>("SimulatorAdvanceAndRecordTest"),
    entry<SimulatorUnwiredOutputPinHistoryTest>("SimulatorUnwiredOutputPinHistoryTest"),
    entry<SimulatorDrainUntilIdleTest>("SimulatorDrainUntilIdleTest"),
    entry<SettlingAnalysisTest>("SettlingAnalysisTest"),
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
    entry<RV32IExecutionControlStatusUnitTest>("RV32IExecutionControlStatusUnitTest"),
    entry<RV32IIFIDPipelineRegisterTest>("RV32IIFIDPipelineRegisterTest"),
    entry<RV32IIDEXPipelineRegisterTest>("RV32IIDEXPipelineRegisterTest"),
    entry<RV32IEXMEMPipelineRegisterTest>("RV32IEXMEMPipelineRegisterTest"),
    entry<RV32IMEMWBPipelineRegisterTest>("RV32IMEMWBPipelineRegisterTest"),
    entry<RV32IForwardingUnitTest>("RV32IForwardingUnitTest"),
    entry<RV32IHazardDetectionUnitTest>("RV32IHazardDetectionUnitTest"),
    entry<WordGateSweepTest>("WordGateSweepTest"),
    entry<RV32IMemoryAlignmentUnitTest>("RV32IMemoryAlignmentUnitTest"),
    entry<RV32IPipelineRetirementUnitTest>("RV32IPipelineRetirementUnitTest"),
    entry<RV32IPipelineCoordinatorTest>("RV32IPipelineCoordinatorTest"),
    entry<RV32IFetchStageTest>("RV32IFetchStageTest"),
    entry<RV32IDecodeStageTest>("RV32IDecodeStageTest"),
    entry<RV32IExecuteStageTest>("RV32IExecuteStageTest"),
    entry<RV32IMemoryStageTest>("RV32IMemoryStageTest"),
    entry<RV32IPipelineExecutionStatusTest>("RV32IPipelineExecutionStatusTest"),
    entry<RV32IWritebackStageTest>("RV32IWritebackStageTest"),
    entry<RV32IFiveStageCoreTest>("RV32IFiveStageCoreTest"),
    entry<RV32IPredictionCounterTest>("RV32IPredictionCounterTest"),
    entry<RV32IBranchPredecodeTest>("RV32IBranchPredecodeTest"),
    entry<RV32IBranchPredictorTest>("RV32IBranchPredictorTest"),
    entry<RV32IBranchRecoveryTest>("RV32IBranchRecoveryTest"),
    entry<RV32IPredictionPathTest>("RV32IPredictionPathTest"),
    entry<RV32IBitPatternMatcherTest>("RV32IBitPatternMatcherTest"),
    entry<RV32IDecoderTest>("RV32IDecoderTest"),
    entry<RV32IProgramLoaderTest>("RV32IProgramLoaderTest"),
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
    entry<RV32IProfileToggleSweepTest>("RV32IProfileToggleSweepTest"),
    };
    for (size_t program_number = 1;
         program_number <= RV32IProgramCaseCount;
         ++program_number) {
        const auto name =
            rv32iProgramScenarioName(program_number);
        entries.push_back({name, [program_number] {
                return std::make_unique<
                    RV32ISingleCycleSystemTest>(
                        program_number);
            }});
    }
    for (size_t program_number = 1;
         program_number <= RV32IProgramCaseCount;
         ++program_number) {
        const auto name =
            rv32iFiveStageProgramScenarioName(
                program_number);
        entries.push_back({name, [program_number] {
                return std::make_unique<
                    RV32IFiveStageCoreProgramTest>(
                        program_number, false, std::nullopt);
            }});
    }
    for(size_t n=1;n<=RV32IProgramCaseCount;++n) {
        const std::string scenario="program-"+std::string(n<10?"0":"")+std::to_string(n);
        entries.push_back({"RV32IBaselinePipelineProgramTest/"+scenario, [n]{return std::make_unique<RV32IBaselinePipelineProgramTest>(n);}});
    }
    for (auto policy : {rv32i::PredictionPolicy::NotTaken,rv32i::PredictionPolicy::Taken,
                        rv32i::PredictionPolicy::BackwardTaken,rv32i::PredictionPolicy::OneBit,rv32i::PredictionPolicy::TwoBit}) {
        for (size_t n = 1; n <= RV32IProgramCaseCount; ++n) {
            const std::string scenario=std::string(rv32i::predictionPolicyName(policy))+"/program-"+std::string(n<10?"0":"")+std::to_string(n);
            entries.push_back({"RV32IPredictionProgramTest/"+scenario, [n,policy]{return std::make_unique<RV32IFiveStageCoreProgramTest>(n,false,rv32i::PredictionConfig{policy,16});}});
        }
    }
    // The advanced core over one shared memory (two caches, the arbiter):
    // arrangement C-ID of §4.7, and the unified memory view of the visualizer.
    entries.push_back({"RV32ISharedMemoryProgramTest", []{return std::make_unique<RV32IFiveStageCoreProgramTest>(21,false,std::nullopt,RV32IMemoryArrangement::SharedL1);}});
    // The other shared arrangements of §4.7 (A is the advanced core's own
    // program scenario): no caches, a shared cache, both.
    for (auto arrangement : {RV32IMemoryArrangement::Shared, RV32IMemoryArrangement::SharedL2, RV32IMemoryArrangement::SharedL1L2}) {
        const auto name = rv32iMemoryArrangementTestName(arrangement);
        entries.push_back({name, [arrangement]{return std::make_unique<RV32IFiveStageCoreProgramTest>(21,false,std::nullopt,arrangement);}});
    }
    appendWordALUTests(entries);
    appendWordGateScenarios(entries);
    appendRV32IMPhase3Scenarios(entries);
    appendRV32IMProgramTests(entries);
    appendRV32IMRecordedTests(entries);
    appendSystemTests(entries);
    appendAcceleratorTests(entries);
    circuit::floating::test::appendFloatTests(entries);
    circuit::rv32f_test::appendRV32IMFTests(entries);
    circuit::gpu_test::appendGpuTests(entries);
    circuit::gpu_test::appendGpuMemoryTests(entries);
    for (const auto source : caseSources()) source(entries);
    return entries;
}

const std::map<std::string, size_t>& positions() {
    static const std::map<std::string, size_t> table = [] {
        std::map<std::string, size_t> result;
        for (size_t i = 0; i < all().size(); ++i) result.emplace(all()[i].name, i);
        return result;
    }();
    return table;
}

}  // namespace

const char* toString(CaseKind kind) {
    switch (kind) {
        case CaseKind::Infrastructure: return "infrastructure";
        case CaseKind::Semantic: return "semantic";
        case CaseKind::Integration: return "integration";
        case CaseKind::TruthTable: return "truth-table";
        case CaseKind::Sequential: return "sequential";
        case CaseKind::Memory: return "memory";
        case CaseKind::Program: return "program";
    }
    return "unknown";
}

void addCaseSource(CaseSource source) {
    if (registry_built) throw std::logic_error("addCaseSource must come before the first use of the registry");
    caseSources().push_back(source);
}

const std::vector<Case>& all() {
    static const std::vector<Case> registry = [] {
        registry_built = true;
        std::map<std::string, std::function<std::unique_ptr<SimulationTest>()>> builders;
        for (auto& factory : factories())
            if (!builders.emplace(factory.name, std::move(factory.create)).second)
                throw std::logic_error("Two factories for the case " + factory.name);
        std::vector<Case> cases;
        for (const auto& d : definitions()) {
            const auto found = builders.find(d.name);
            if (found == builders.end()) continue;
            cases.push_back({d.name, d.logical_test_id, d.kind, d.contract_ids, d.scenario_id, d.labels, d.visualizable,
                             std::move(found->second)});
            builders.erase(found);
        }
        if (!builders.empty()) throw std::logic_error("cases/*.json does not define the case " + builders.begin()->first);
        return cases;
    }();
    return registry;
}

std::vector<std::string> withoutFactory() {
    std::vector<std::string> result;
    for (const auto& d : definitions())
        if (!positions().contains(d.name)) result.push_back(d.name);
    return result;
}

std::unique_ptr<SimulationTest> create(const std::string& name) {
    const auto found = positions().find(name);
    return found == positions().end() ? nullptr : all()[found->second].create();
}

std::vector<std::string> names() {
    std::vector<std::string> result;
    for (const auto& c : all()) result.push_back(c.name);
    return result;
}

}  // namespace circuit::cases
