#include "suite/Suite.hpp"

#include "cases/ALUUnitTests.hpp"
#include "suite/CompactFormEquivalenceTests.hpp"
#include "suite/ComponentSelectionTests.hpp"
#include "cases/GpuTests.hpp"
#include "cases/MemoryDeviceTests.hpp"
#include "cases/MemoryEndpointTests.hpp"
#include "suite/PipelineControlSweepTests.hpp"
#include "suite/RV32IControlTests.hpp"
#include "suite/RV32IElfTests.hpp"
#include "suite/RV32IExternalValidationTests.hpp"
#include "suite/RV32IInstructionOracleTests.hpp"
#include "suite/RV32IMPhase3Tests.hpp"
#include "suite/SimulationTimeTests.hpp"
#include "cases/TestRegistry.hpp"
#include "suite/RV32IInstructionLockstepTests.hpp"

namespace {
template<typename Check>
void add(std::vector<TestRegistryEntry>& entries, const std::string& name) {
    entries.push_back({name, name, RegisteredTestKind::Infrastructure, {}, {}, {"simulation"},
                       [] { return std::make_unique<Check>(); }});
}

void appendSuite(std::vector<TestRegistryEntry>& entries) {
    add<BuildProfileTest>(entries, "BuildProfileTest");
    add<ComponentCatalogSelectionTest>(entries, "ComponentCatalogSelectionTest");
    add<BuiltinComponentCatalogInventoryTest>(entries, "BuiltinComponentCatalogInventoryTest");
    add<RecursiveBuildProfileTest>(entries, "RecursiveBuildProfileTest");
    add<ComponentTestModelTest>(entries, "ComponentTestModelTest");
    add<TwoPortMemoryArbiterTest>(entries, "TwoPortMemoryArbiterTest");
    add<MemoryHelperContractTest>(entries, "MemoryHelperContractTest");
    add<ALUFidelityContractTest>(entries, "ALUFidelityContractTest");
    add<RV32IPipelineControlSweepTest>(entries, "RV32IPipelineControlSweepTest");
    add<CompactFormEquivalenceTest>(entries, "CompactFormEquivalenceTest");
    add<GateListCompactEquivalenceTest>(entries, "GateListCompactEquivalenceTest");
    add<RV32IControlTest>(entries, "RV32IControlTest");
    add<RV32IElfLoaderTest>(entries, "RV32IElfLoaderTest");
    add<RV32IExternalValidationSmokeTest>(entries, "RV32IExternalValidationSmokeTest");
    add<RV32IInstructionOracleTest>(entries, "RV32IInstructionOracleTest");
    add<RV32IInstructionLockstepHarnessTest>(entries, "RV32IInstructionLockstepHarnessTest");
    add<RV32IInstructionLockstepMismatchDetectionTest>(entries, "RV32IInstructionLockstepMismatchDetectionTest");
    appendRV32IMPhase3Tests(entries);
    appendSimulationTimeTests(entries);
    circuit::gpu_test::appendGpuDeviceTests(entries);
}
}

void useTestSuite() {
    static const bool added = (addCaseSource(appendSuite), true);
    (void)added;
}
