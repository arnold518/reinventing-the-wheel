add_executable(MemoryProvisioningStartupTest cpp/MemoryProvisioningStartupTest.cpp)
target_link_libraries(MemoryProvisioningStartupTest PRIVATE circuit_tests)
add_test(NAME MemoryProvisioningStartupTest COMMAND MemoryProvisioningStartupTest)
set_tests_properties(MemoryProvisioningStartupTest PROPERTIES LABELS "memory;compatibility;phase6")
add_executable(GateListObservationTest cpp/GateListObservationTest.cpp)
target_link_libraries(GateListObservationTest PRIVATE circuit_tests)
add_test(NAME GateListObservationTest COMMAND GateListObservationTest)
set_tests_properties(GateListObservationTest PROPERTIES LABELS "analysis;unit;rv32im;phase6")
add_executable(SimulationTestRunner cpp/SimulationTestRunner.cpp)
# What every registry entry does, for tools/case-baseline.py.
add_executable(CaseBaseline cpp/CaseBaseline.cpp)
target_link_libraries(CaseBaseline PRIVATE circuit_tests)
add_executable(RV32IMTimingTest cpp/RV32IMTimingTest.cpp)
target_link_libraries(RV32IMTimingTest PRIVATE circuit_tests)
add_test(NAME RV32IMTimingTest COMMAND RV32IMTimingTest)
set_tests_properties(RV32IMTimingTest PROPERTIES LABELS "rv32im;timing;analysis;phase3" TIMEOUT 600)
add_executable(ComputerSystemTimingTest cpp/ComputerSystemTimingTest.cpp)
target_link_libraries(ComputerSystemTimingTest PRIVATE circuit_tests)
add_test(NAME ComputerSystemTimingTest COMMAND ComputerSystemTimingTest)
set_tests_properties(ComputerSystemTimingTest PROPERTIES LABELS "system;timing;analysis" TIMEOUT 900)
add_executable(AcceleratorMachineTimingTest cpp/AcceleratorMachineTimingTest.cpp)
target_link_libraries(AcceleratorMachineTimingTest PRIVATE circuit_tests)
add_test(NAME AcceleratorMachineTimingTest COMMAND AcceleratorMachineTimingTest)
set_tests_properties(AcceleratorMachineTimingTest PROPERTIES LABELS "accelerator;timing;analysis" TIMEOUT 900)
# The float reference against the host processor: host operations must run
# in the rounding mode set at run time, and binary128 FMA comes from libquadmath.
add_executable(FloatReferenceTest cpp/FloatReferenceTest.cpp)
target_link_libraries(FloatReferenceTest PRIVATE circuit_tests quadmath)
target_compile_options(FloatReferenceTest PRIVATE -frounding-math -fsignaling-nans -mfma)
add_test(NAME FloatReferenceTest COMMAND FloatReferenceTest)
set_tests_properties(FloatReferenceTest PROPERTIES LABELS "float;reference" TIMEOUT 300)
# The GPU's instruction encoding, assembler and disassembler (Part III stage 7a).
add_executable(GpuAssemblerTest cpp/GpuAssemblerTest.cpp)
target_link_libraries(GpuAssemblerTest PRIVATE circuit_tests)
add_test(NAME GpuAssemblerTest COMMAND GpuAssemblerTest)
set_tests_properties(GpuAssemblerTest PROPERTIES LABELS "gpu;reference" TIMEOUT 120)
add_executable(GpuReferenceSimulatorTest cpp/GpuReferenceSimulatorTest.cpp)
target_link_libraries(GpuReferenceSimulatorTest PRIVATE circuit_tests)
add_test(NAME GpuReferenceSimulatorTest COMMAND GpuReferenceSimulatorTest)
set_tests_properties(GpuReferenceSimulatorTest PROPERTIES LABELS "gpu;reference" TIMEOUT 300)
# The kernel list end to end: PTX interpreter, translated binaries on the
# reference simulator, and the kernels compiled for the host.
find_package(Threads REQUIRED)
add_executable(GpuKernelListTest cpp/GpuKernelListTest.cpp)
target_link_libraries(GpuKernelListTest PRIVATE circuit_tests Threads::Threads)
target_include_directories(GpuKernelListTest PRIVATE ${PROJECT_SOURCE_DIR}/tools/gpu/kernels)
target_compile_definitions(GpuKernelListTest PRIVATE GPU_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/gpu")
target_compile_options(GpuKernelListTest PRIVATE -ffp-contract=off)
add_test(NAME GpuKernelListTest COMMAND GpuKernelListTest)
set_tests_properties(GpuKernelListTest PROPERTIES LABELS "gpu;reference" TIMEOUT 600)
add_executable(MemoryArchitectureCleanupTest cpp/MemoryArchitectureCleanupTest.cpp)
target_link_libraries(MemoryArchitectureCleanupTest PRIVATE circuit_tests)
add_test(NAME MemoryArchitectureCleanupTest COMMAND MemoryArchitectureCleanupTest)
set_tests_properties(MemoryArchitectureCleanupTest PROPERTIES LABELS "memory;integration;cleanup" TIMEOUT 60)
add_executable(SafeClockTimingTest cpp/SafeClockTimingTest.cpp)
# A sample of the stored delay tables, recomputed from the gates. The full
# check is `part_delay_tables --check` (about ten minutes).
add_test(NAME PartDelayTablesTest COMMAND part_delay_tables --check
    word.parallel-prefix-adder.32 rv32i.alu.add-sub logic.mux.32.32 logic.decoder.5.full
    rv32i.alu.shifter word.zero-detect.32 rv32i.decode-control rv32i.pipeline.forwarding
    rv32i.pipeline.hazard-detection word.alu.8 rv32i.prediction.predictor rv32i.memory-lanes)
set_tests_properties(PartDelayTablesTest PROPERTIES LABELS "timing;analysis" TIMEOUT 600)
add_test(NAME PartDelayTablesCompleteTest COMMAND part_delay_tables --verify
    ${CMAKE_SOURCE_DIR}/src/components/selection/ProvenPartDelays.generated.inc)
set_tests_properties(PartDelayTablesCompleteTest PROPERTIES LABELS "timing;analysis;slow" TIMEOUT 3600)
# The same for each realistic timing profile (components/TimingProfile.hpp).
foreach(timing_profile embedded desktop)
    add_test(NAME PartDelayTablesComplete_${timing_profile}_Test COMMAND part_delay_tables --profile=${timing_profile} --verify
        ${CMAKE_SOURCE_DIR}/src/components/selection/ProvenPartDelays.${timing_profile}.generated.inc)
    set_tests_properties(PartDelayTablesComplete_${timing_profile}_Test PROPERTIES LABELS "timing;analysis;slow" TIMEOUT 3600)
endforeach()
# The named steps' tables (the Block fidelity's single parts), per profile:
# about 80 to 100 minutes each since stages 11 and 12 (1.5 GB).
add_test(NAME BlockStepDelaysCompleteTest COMMAND part_delay_tables --profile=unit --verify-steps
    ${CMAKE_SOURCE_DIR}/src/components/selection/ProvenStepDelays.generated.inc)
set_tests_properties(BlockStepDelaysCompleteTest PROPERTIES LABELS "timing;analysis;slow" TIMEOUT 10800)
foreach(timing_profile embedded desktop)
    add_test(NAME BlockStepDelaysComplete_${timing_profile}_Test COMMAND part_delay_tables --profile=${timing_profile} --verify-steps
        ${CMAKE_SOURCE_DIR}/src/components/selection/ProvenStepDelays.${timing_profile}.generated.inc)
    set_tests_properties(BlockStepDelaysComplete_${timing_profile}_Test PROPERTIES LABELS "timing;analysis;slow" TIMEOUT 10800)
endforeach()
# The documentation's timing numbers (profiles, clocks, access latency) (tools/timing/DocumentationTimingData.cpp):
# measured again in every profile, and the compact endpoints against the gates.
add_test(NAME DocumentationTimingDataTest COMMAND documentation_timing_data --check
    ${CMAKE_SOURCE_DIR}/tools/timing/documentation-timing.generated.json)
set_tests_properties(DocumentationTimingDataTest PROPERTIES LABELS "timing;memory;documentation" TIMEOUT 1800)
add_test(NAME MemoryLatencyGatesTest COMMAND documentation_timing_data --compare-gates)
set_tests_properties(MemoryLatencyGatesTest PROPERTIES LABELS "timing;memory" TIMEOUT 1800)
add_executable(SRAMSubarrayFormulaTest cpp/SRAMSubarrayFormulaTest.cpp)
target_link_libraries(SRAMSubarrayFormulaTest PRIVATE circuit_tests)
add_test(NAME SRAMSubarrayFormulaTest COMMAND SRAMSubarrayFormulaTest)
set_tests_properties(SRAMSubarrayFormulaTest PROPERTIES LABELS "timing;memory")

add_executable(DelayRuleTest cpp/DelayRuleTest.cpp)
target_link_libraries(DelayRuleTest PRIVATE circuit_tests)
add_test(NAME DelayRuleTest COMMAND DelayRuleTest)
add_test(NAME DelayRuleSelectionTest COMMAND ${CMAKE_COMMAND}
    -DEXECUTABLE=$<TARGET_FILE:DelayRuleTest>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/checks/DelayRuleSelectionTest.cmake)
set_tests_properties(DelayRuleSelectionTest PROPERTIES LABELS "timing;analysis;infrastructure" TIMEOUT 30)
# About 75 minutes alone: the 60 chapter-7 parts add about 53; room for a loaded host.
set_tests_properties(DelayRuleTest PROPERTIES LABELS "timing;analysis;slow" TIMEOUT 9000)
# The same comparison with X shown while an output may still move (an option
# of the engine, off by default): a compact output must not look settled
# before its gates, pulses included.
add_test(NAME DelayRuleStrictSettlingTest COMMAND DelayRuleTest --strict-settling)
set_tests_properties(DelayRuleStrictSettlingTest PROPERTIES LABELS "timing;analysis;slow" TIMEOUT 9000)
add_executable(SRAMCellTimingTest cpp/SRAMCellTimingTest.cpp)
target_link_libraries(SRAMCellTimingTest PRIVATE circuit_tests)
add_test(NAME SRAMCellTimingTest COMMAND SRAMCellTimingTest)
set_tests_properties(SRAMCellTimingTest PROPERTIES LABELS "timing;analysis;memory" TIMEOUT 300)
add_executable(DFlipFlopTimingTest cpp/DFlipFlopTimingTest.cpp)
target_link_libraries(DFlipFlopTimingTest PRIVATE circuit_tests)
add_test(NAME DFlipFlopTimingTest COMMAND DFlipFlopTimingTest)
set_tests_properties(DFlipFlopTimingTest PROPERTIES LABELS "timing;analysis" TIMEOUT 120)
add_executable(SettlingBoundTest cpp/SettlingBoundTest.cpp)
target_link_libraries(SettlingBoundTest PRIVATE circuit_tests)
add_test(NAME SettlingBoundTest COMMAND SettlingBoundTest)
# About 31 minutes alone: the chapter-7 parts add about 24.
set_tests_properties(SettlingBoundTest PROPERTIES LABELS "timing;analysis" TIMEOUT 3600)
add_executable(ArithmeticTimingOptimizationTest cpp/ArithmeticTimingOptimizationTest.cpp)
add_executable(RV32ILogicOptimizationTest cpp/RV32ILogicOptimizationTest.cpp)
target_link_libraries(RV32ILogicOptimizationTest PRIVATE circuit_tests)
add_test(NAME RV32ILogicOptimizationTest COMMAND RV32ILogicOptimizationTest)
set_tests_properties(RV32ILogicOptimizationTest PROPERTIES LABELS "rv32i;timing" TIMEOUT 120)
target_link_libraries(ArithmeticTimingOptimizationTest PRIVATE circuit_tests)
add_test(NAME ArithmeticTimingOptimizationTest COMMAND ArithmeticTimingOptimizationTest)
set_tests_properties(ArithmeticTimingOptimizationTest PROPERTIES LABELS "arithmetic;timing" TIMEOUT 120)
target_link_libraries(SafeClockTimingTest PRIVATE circuit_tests)
add_test(NAME SafeClockTimingTest COMMAND SafeClockTimingTest)
set_tests_properties(SafeClockTimingTest PROPERTIES LABELS "timing;analysis" TIMEOUT 60)
add_executable(MemoryEndpointSafeClockTest cpp/MemoryEndpointSafeClockTest.cpp)
target_link_libraries(MemoryEndpointSafeClockTest PRIVATE circuit_tests)
add_test(NAME MemoryEndpointSafeClockTest COMMAND MemoryEndpointSafeClockTest)
set_tests_properties(MemoryEndpointSafeClockTest PROPERTIES LABELS "memory;timing;analysis" TIMEOUT 60)
add_executable(MemoryStateTimingTest cpp/MemoryStateTimingTest.cpp)
target_link_libraries(MemoryStateTimingTest PRIVATE circuit_tests)
add_test(NAME MemoryStateTimingTest COMMAND MemoryStateTimingTest)
set_tests_properties(MemoryStateTimingTest PROPERTIES LABELS "memory;timing;analysis" TIMEOUT 60)
add_executable(MemoryFeedbackTimingTest cpp/MemoryFeedbackTimingTest.cpp)
target_link_libraries(MemoryFeedbackTimingTest PRIVATE circuit_tests)
add_test(NAME MemoryFeedbackTimingTest COMMAND MemoryFeedbackTimingTest)
set_tests_properties(MemoryFeedbackTimingTest PROPERTIES LABELS "memory;timing;analysis" TIMEOUT 60)
add_executable(BinaryStartupTimingTest cpp/BinaryStartupTimingTest.cpp)
target_link_libraries(BinaryStartupTimingTest PRIVATE circuit_tests)
add_test(NAME BinaryStartupTimingTest COMMAND BinaryStartupTimingTest)
set_tests_properties(BinaryStartupTimingTest PROPERTIES LABELS "memory;timing;analysis" TIMEOUT 60)
add_executable(RV32IExperimentTest cpp/RV32IExperimentTest.cpp)
add_executable(BenchmarkModelTest cpp/BenchmarkModelTest.cpp)
target_link_libraries(BenchmarkModelTest PRIVATE circuit_tests)
add_test(NAME BenchmarkModelTest COMMAND BenchmarkModelTest)
set_tests_properties(BenchmarkModelTest PROPERTIES LABELS "benchmark;rv32i;memory" TIMEOUT 60)
if(TARGET system_header)
    add_test(NAME GuestHeaderTest COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/checks/GuestHeaderTest.py $<TARGET_FILE:system_header>)
    set_tests_properties(GuestHeaderTest PROPERTIES LABELS "system;device" TIMEOUT 120)
endif()
add_test(NAME BenchmarkCampaignCLITest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/BenchmarkCampaignCLITest.py ${PROJECT_BINARY_DIR})
set_tests_properties(BenchmarkCampaignCLITest PROPERTIES LABELS "benchmark;rv32i;memory" TIMEOUT 150)
add_test(NAME FullEmbenchCampaignTest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/FullEmbenchCampaignTest.py ${PROJECT_BINARY_DIR})
set_tests_properties(FullEmbenchCampaignTest PROPERTIES LABELS "benchmark;rv32i" TIMEOUT 180)
add_test(NAME BackgroundCampaignResumeTest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/BackgroundCampaignResumeTest.py)
set_tests_properties(BackgroundCampaignResumeTest PROPERTIES LABELS "benchmark;recovery" TIMEOUT 30)
add_test(NAME CleanupValidationRunnerTest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/CleanupValidationRunnerTest.py)
set_tests_properties(CleanupValidationRunnerTest PROPERTIES LABELS "cleanup;infrastructure" TIMEOUT 30)
add_test(NAME WebTestRunnerTest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/WebTestRunnerTest.py)
set_tests_properties(WebTestRunnerTest PROPERTIES LABELS "cleanup;infrastructure;visualizer" TIMEOUT 30)
add_test(NAME VisualizerScenarioCatalogTest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerScenarioCatalogTest.py)
set_tests_properties(VisualizerScenarioCatalogTest PROPERTIES LABELS "visualizer;framework;cleanup" TIMEOUT 600 RUN_SERIAL TRUE)
add_test(NAME RV32IMiddleBenchmarkTest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IMiddleBenchmarkTest.py --build-dir ${PROJECT_BINARY_DIR})
set_tests_properties(RV32IMiddleBenchmarkTest PROPERTIES LABELS "benchmark;rv32i;equivalence" TIMEOUT 120 RUN_SERIAL TRUE)
add_executable(RV32IBenchmarkTest cpp/RV32IBenchmarkTest.cpp)
target_link_libraries(RV32IBenchmarkTest PRIVATE circuit_tests)
add_test(NAME RV32IBenchmarkTest COMMAND RV32IBenchmarkTest)
set_tests_properties(RV32IBenchmarkTest PROPERTIES LABELS "benchmark;rv32i;experiment" TIMEOUT 60)
add_test(NAME RV32IBenchmarkCLITest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IBenchmarkCLITest.py $<TARGET_FILE:rv32i_experiment>)
set_tests_properties(RV32IBenchmarkCLITest PROPERTIES LABELS "benchmark;rv32i;experiment" TIMEOUT 360)
add_test(NAME RV32IDifferentialTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IDifferentialTest.py $<TARGET_FILE:rv32i_experiment>)
set_tests_properties(RV32IDifferentialTest PROPERTIES LABELS "benchmark;rv32i;experiment;equivalence" TIMEOUT 600 RUN_SERIAL TRUE)
target_link_libraries(RV32IExperimentTest PRIVATE circuit_tests)
add_test(NAME RV32IExperimentTest COMMAND RV32IExperimentTest)
set_tests_properties(RV32IExperimentTest PROPERTIES LABELS "benchmark;rv32i;experiment;timing" TIMEOUT 60)
add_test(NAME RV32IExperimentCLITest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IExperimentCLITest.py $<TARGET_FILE:rv32i_experiment>)
set_tests_properties(RV32IExperimentCLITest PROPERTIES LABELS "benchmark;rv32i;experiment;timing" TIMEOUT 240)
add_test(NAME RV32IProfileSweepTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IProfileSweepTest.py $<TARGET_FILE:rv32i_experiment>)
set_tests_properties(RV32IProfileSweepTest PROPERTIES LABELS "rv32i;experiment;timing;profiles" TIMEOUT 1800)
add_test(NAME RV32ITopologyTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32ITopologyTest.py $<TARGET_FILE:rv32i_experiment>)
set_tests_properties(RV32ITopologyTest PROPERTIES LABELS "benchmark;rv32i;experiment;cache;memory" TIMEOUT 1200)
add_test(NAME RV32IBinaryClockCLITest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IBinaryClockCLITest.py $<TARGET_FILE:rv32i_experiment>)
set_tests_properties(RV32IBinaryClockCLITest PROPERTIES LABELS "benchmark;rv32i;experiment;timing" TIMEOUT 300)
add_executable(MemoryInspectorTest cpp/MemoryInspectorTest.cpp)
target_link_libraries(MemoryInspectorTest PRIVATE circuit_tests)
add_test(NAME MemoryInspectorTest COMMAND MemoryInspectorTest)
set_tests_properties(MemoryInspectorTest PROPERTIES LABELS "memory;visualizer" TIMEOUT 30)
target_link_libraries(SimulationTestRunner PRIVATE circuit_tests)
add_test(NAME DocumentationDiagramsTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/DocumentationDiagramsTest.py)
set_tests_properties(DocumentationDiagramsTest PROPERTIES LABELS "documentation;diagrams" TIMEOUT 30)
add_test(NAME RV32IBenchmarkDocumentationTest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IBenchmarkDocumentationTest.py $<TARGET_FILE:rv32i_experiment>)
set_tests_properties(RV32IBenchmarkDocumentationTest PROPERTIES LABELS "documentation;rv32i;benchmark" TIMEOUT 30)
add_executable(RegisterFFIntegrationTest cpp/RegisterFFIntegrationTest.cpp)
target_link_libraries(RegisterFFIntegrationTest PRIVATE circuit_tests)
add_test(NAME RegisterFFIntegrationTest COMMAND RegisterFFIntegrationTest)
set_tests_properties(RegisterFFIntegrationTest PROPERTIES LABELS "memory;register;rv32i;integration" TIMEOUT 180)
add_test(NAME LayerTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/LayerTest.py)
set_tests_properties(LayerTest PROPERTIES LABELS "framework;cleanup" TIMEOUT 30)
add_test(NAME RegisterDocumentationTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RegisterDocumentationTest.py ${CMAKE_CXX_COMPILER} $<TARGET_FILE:circuit_cases> $<TARGET_FILE:circuit_core>)
set_tests_properties(RegisterDocumentationTest PROPERTIES LABELS "memory;register;documentation")
add_test(NAME RegisterLayoutGenerationTest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/generate-register-layouts.py --check)
set_tests_properties(RegisterLayoutGenerationTest PROPERTIES LABELS "memory;register;layout;visualizer" TIMEOUT 30)
add_test(NAME DecoderLayoutGenerationTest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/generate-decoder-layouts.py --check)
set_tests_properties(DecoderLayoutGenerationTest PROPERTIES LABELS "layout;visualizer" TIMEOUT 30)
add_executable(RegisterFileFFIntegrationTest cpp/RegisterFileFFIntegrationTest.cpp)
target_link_libraries(RegisterFileFFIntegrationTest PRIVATE circuit_tests)
add_test(NAME RegisterFileFFIntegrationTest COMMAND RegisterFileFFIntegrationTest)
set_tests_properties(RegisterFileFFIntegrationTest PROPERTIES LABELS "memory;register-file;integration" TIMEOUT 180)
add_test(NAME RegisterFileDocumentationTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RegisterFileDocumentationTest.py ${CMAKE_CXX_COMPILER} $<TARGET_FILE:circuit_cases> $<TARGET_FILE:circuit_core>)
set_tests_properties(RegisterFileDocumentationTest PROPERTIES LABELS "memory;register-file;documentation")
add_test(NAME RV32IBuildingBlocksDocumentationTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IBuildingBlocksDocumentationTest.py $<TARGET_FILE:VisualizerSessionProbe> ${CMAKE_CXX_COMPILER} $<TARGET_FILE:circuit_cases> $<TARGET_FILE:circuit_core>)
set_tests_properties(RV32IBuildingBlocksDocumentationTest PROPERTIES LABELS "rv32i;documentation")
add_test(NAME RV32ISingleCycleDocumentationTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32ISingleCycleDocumentationTest.py $<TARGET_FILE:VisualizerSessionProbe> ${CMAKE_CXX_COMPILER} $<TARGET_FILE:circuit_cases> $<TARGET_FILE:circuit_core>)
set_tests_properties(RV32ISingleCycleDocumentationTest PROPERTIES LABELS "rv32i;documentation" TIMEOUT 240)
add_executable(RV32IMemoryMigrationTest cpp/RV32IMemoryMigrationTest.cpp)
add_executable(RV32IBaselineExamplesTest cpp/RV32IBaselineExamplesTest.cpp)
target_link_libraries(RV32IBaselineExamplesTest PRIVATE circuit_tests)
add_test(NAME RV32IBaselineExamplesTest COMMAND RV32IBaselineExamplesTest)
set_tests_properties(RV32IBaselineExamplesTest PROPERTIES LABELS "rv32i;documentation;baseline")
add_executable(RV32IAdvancedExamplesTest cpp/RV32IAdvancedExamplesTest.cpp)
target_link_libraries(RV32IAdvancedExamplesTest PRIVATE circuit_tests)
add_test(NAME RV32IAdvancedExamplesTest COMMAND RV32IAdvancedExamplesTest)
set_tests_properties(RV32IAdvancedExamplesTest PROPERTIES LABELS "rv32i;documentation;prediction")
add_test(NAME RV32IBaselineDocumentationTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IBaselineDocumentationTest.py $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(RV32IBaselineDocumentationTest PROPERTIES LABELS "rv32i;documentation;baseline")
add_test(NAME RV32IAdvancedDocumentationTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IAdvancedDocumentationTest.py $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(RV32IAdvancedDocumentationTest PROPERTIES LABELS "rv32i;documentation;prediction" TIMEOUT 120)
target_link_libraries(RV32IMemoryMigrationTest PRIVATE circuit_tests)
add_test(NAME RV32IMemoryMigrationTest COMMAND RV32IMemoryMigrationTest)
set_tests_properties(RV32IMemoryMigrationTest PROPERTIES LABELS "rv32i;memory;integration" TIMEOUT 600)
add_test(NAME RV32IMemoryLayoutTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IMemoryLayoutTest.py)
set_tests_properties(RV32IMemoryLayoutTest PROPERTIES LABELS "rv32i;memory;visualizer")
add_test(NAME RV32ISingleCycleLayoutTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32ISingleCycleLayoutTest.py)
set_tests_properties(RV32ISingleCycleLayoutTest PROPERTIES LABELS "rv32i;visualizer;layout")
add_test(NAME RV32IBuildingBlockLayoutTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IBuildingBlockLayoutTest.py)
set_tests_properties(RV32IBuildingBlockLayoutTest PROPERTIES LABELS "rv32i;visualizer" TIMEOUT 120)
add_executable(MemoryStorageBenchmark cpp/MemoryStorageBenchmark.cpp)
target_link_libraries(MemoryStorageBenchmark PRIVATE circuit_tests)
add_executable(MemoryEndpointBenchmark cpp/MemoryEndpointBenchmark.cpp)
target_link_libraries(MemoryEndpointBenchmark PRIVATE circuit_tests)
add_executable(FFMemoryBenchmark cpp/FFMemoryBenchmark.cpp)
target_link_libraries(FFMemoryBenchmark PRIVATE circuit_tests)
add_executable(CachePerformanceBenchmark cpp/CachePerformanceBenchmark.cpp)
target_link_libraries(CachePerformanceBenchmark PRIVATE circuit_tests)
add_executable(SRAMBenchmark cpp/SRAMBenchmark.cpp)
target_link_libraries(SRAMBenchmark PRIVATE circuit_tests)

add_test(NAME SRAMBindingsTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/SRAMBindingsTest.py)
set_tests_properties(SRAMBindingsTest PROPERTIES ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2" LABELS "memory;sram;bindings")
add_test(NAME SRAMLayoutTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/SRAMLayoutTest.py)
set_tests_properties(SRAMLayoutTest PROPERTIES LABELS "memory;sram;visualizer")
add_test(NAME MemoryDeviceLayoutTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/MemoryDeviceLayoutTest.py $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(MemoryDeviceLayoutTest PROPERTIES LABELS "memory;new-memory;visualizer;bindings")
add_test(NAME MemoryEndpointIntegrationTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/MemoryEndpointIntegrationTest.py $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(MemoryEndpointIntegrationTest PROPERTIES LABELS "memory;memory-endpoint;visualizer;bindings;documentation")
add_test(NAME MemoryInspectorIntegrationTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/MemoryInspectorIntegrationTest.py $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(MemoryInspectorIntegrationTest PROPERTIES LABELS "memory;visualizer;bindings" TIMEOUT 180)
add_test(NAME MemoryDeviceDocumentationTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/MemoryDeviceDocumentationTest.py $<TARGET_FILE:VisualizerSessionProbe> ${CMAKE_CXX_COMPILER})
set_tests_properties(MemoryDeviceDocumentationTest PROPERTIES LABELS "memory;new-memory;documentation")
add_test(NAME CacheDocumentationTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/CacheDocumentationTest.py ${CMAKE_CXX_COMPILER})
set_tests_properties(CacheDocumentationTest PROPERTIES LABELS "memory;cache;documentation")
add_test(NAME CacheLayoutTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/CacheLayoutTest.py $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(CacheLayoutTest PROPERTIES
    ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
    LABELS "memory;cache;visualizer")

add_executable(
    VisualizerSessionProbe
    cpp/VisualizerSessionProbe.cpp
)
target_link_libraries(VisualizerSessionProbe PRIVATE circuit_tests)
target_compile_definitions(VisualizerSessionProbe PRIVATE CIRCUITSIM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

add_test(
    NAME RV32IExternalBenchmarkRunnerSmoke
    COMMAND
        $<TARGET_FILE:rv32i_benchmark_elf>
        ${PROJECT_SOURCE_DIR}/tests/fixtures/rv32i/external-smoke/self-check.elf
        0x3ffc0
        1000
        both
)
set_tests_properties(
    RV32IExternalBenchmarkRunnerSmoke
    PROPERTIES LABELS "simulation;integration;rv32i;benchmark"
)

# Every case of cases/*.json runs as one CTest entry.
execute_process(COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/cases.py ctest ${CMAKE_CURRENT_BINARY_DIR}/Cases.cmake
    COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CASE_DEFINITIONS} ${PROJECT_SOURCE_DIR}/tools/cases.py)
include(${CMAKE_CURRENT_BINARY_DIR}/Cases.cmake)

add_test(
    NAME VisualizerModuleBindingsTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerModuleBindingsTest.py
)

add_test(NAME DeviceParametersBindingsTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/DeviceParametersBindingsTest.py)
set_tests_properties(DeviceParametersBindingsTest PROPERTIES
    ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
    LABELS "visualizer;device;contract" TIMEOUT 120)

add_test(NAME FFMemoryBindingsTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/FFMemoryBindingsTest.py
        $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(FFMemoryBindingsTest PROPERTIES
    ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
    LABELS "visualizer;memory;contract")

add_test(
    NAME VisualizerSessionContractTest
    COMMAND
        ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerSessionContractTest.py
        $<TARGET_FILE:VisualizerSessionProbe>
)
add_test(NAME VisualizerPinIdentityTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerPinIdentityTest.py
        $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(VisualizerPinIdentityTest PROPERTIES
    ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
    LABELS "visualizer;unit;rv32i")
add_test(NAME VisualizerAutomaticLayoutTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerAutomaticLayoutTest.py)
set_tests_properties(VisualizerAutomaticLayoutTest PROPERTIES LABELS "visualizer;layout")
add_test(NAME VisualizerLayoutEngineTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerLayoutEngineTest.py)
set_tests_properties(VisualizerLayoutEngineTest PROPERTIES
    ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
    LABELS "visualizer;layout;unit")
add_test(
    NAME DocumentationExamplesTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/DocumentationExamplesTest.py
        $<TARGET_FILE:VisualizerSessionProbe> ${CMAKE_CXX_COMPILER}
)
set_tests_properties(DocumentationExamplesTest PROPERTIES LABELS "documentation;visualizer")
# Site-wide page rules: LaTeX formulas, template headings, C++ examples that
# compile (and replay their example rows), docs/guides/adding-a-component.md § 7.
add_test(
    NAME DocumentationStyleTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/DocumentationStyleTest.py
        $<TARGET_FILE:VisualizerSessionProbe> ${CMAKE_CXX_COMPILER}
)
set_tests_properties(DocumentationStyleTest PROPERTIES LABELS "documentation" TIMEOUT 600)
# The gate-form sizes the pages show (compact-facts markers) must match the circuits.
if(TARGET documentation_part_facts)
    add_test(NAME DocumentationPartFactsTest
        COMMAND documentation_part_facts --check ${PROJECT_SOURCE_DIR}/tools/timing/part-facts.generated.json)
    set_tests_properties(DocumentationPartFactsTest PROPERTIES LABELS "documentation;timing" TIMEOUT 600)
endif()
add_test(NAME TimingTableDocumentationTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/TimingTableDocumentationTest.py)
set_tests_properties(TimingTableDocumentationTest PROPERTIES LABELS "documentation;timing;unit")
add_executable(RV32IReferenceProbe cpp/RV32IReferenceProbe.cpp)
target_link_libraries(RV32IReferenceProbe PRIVATE circuit_tests)
add_test(
    NAME RV32IReferenceDocumentationTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IReferenceDocumentationTest.py
        $<TARGET_FILE:RV32IReferenceProbe>
        ${CMAKE_CXX_COMPILER} $<TARGET_FILE:circuit_core>
)
set_tests_properties(RV32IReferenceDocumentationTest PROPERTIES LABELS "documentation;rv32i")
set_tests_properties(
    VisualizerSessionContractTest
    PROPERTIES
        ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
        LABELS "visualizer;system;wasm"
)

add_test(
    NAME VisualizerProfileStoreTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerProfileStoreTest.py
)
add_test(
    NAME VisualizerColorPaletteTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerColorPaletteTest.py
)
set_tests_properties(
    VisualizerColorPaletteTest
    PROPERTIES
        ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
        LABELS "visualizer;unit"
)
find_program(CIRCUITSIM_NODE_EXECUTABLE NAMES node nodejs)
if(CIRCUITSIM_NODE_EXECUTABLE)
    add_test(NAME TickRecordingTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/TickRecordingTest.mjs $<TARGET_FILE:SignalTraceProbe>)
    set_tests_properties(TickRecordingTest PROPERTIES LABELS "visualizer;device;recorded-games" TIMEOUT 90)
    add_test(NAME VisualizerAutomaticLayoutMigrationTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerAutomaticLayoutMigrationTest.mjs)
    set_tests_properties(VisualizerAutomaticLayoutMigrationTest PROPERTIES LABELS "visualizer;layout;unit")
    add_test(NAME VisualizerLayoutChangesTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerLayoutChangesTest.mjs)
    set_tests_properties(VisualizerLayoutChangesTest PROPERTIES LABELS "visualizer;layout;unit")
    add_test(NAME VisualizerTopologyIdentityTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerTopologyIdentityTest.js)
    set_tests_properties(VisualizerTopologyIdentityTest PROPERTIES LABELS "visualizer;unit")
    add_test(NAME VisualizerDeviceViewTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerDeviceViewTest.js)
    set_tests_properties(VisualizerDeviceViewTest PROPERTIES LABELS "visualizer;device;unit")
    add_test(NAME ExampleRowsIsolationTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/ExampleRowsIsolationTest.mjs)
    set_tests_properties(ExampleRowsIsolationTest PROPERTIES LABELS "documentation;visualizer;unit" WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
    add_test(NAME VisualizerMemoryCellViewTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerMemoryCellViewTest.js)
    add_test(NAME VisualizerMemoryViewTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerMemoryViewTest.js)
    set_tests_properties(VisualizerMemoryViewTest PROPERTIES LABELS "memory;visualizer;unit")
    add_test(NAME RegisterFileProfileMigrationTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RegisterFileProfileMigrationTest.mjs)
    add_test(
        NAME VisualizerReferenceProfileTest
        COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerReferenceProfileTest.mjs
    )
    set_tests_properties(VisualizerReferenceProfileTest PROPERTIES LABELS "visualizer;documentation")
    add_test(
        NAME VisualizerCameraAnimationTest
        COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerCameraAnimationTest.js
    )
    set_tests_properties(
        VisualizerCameraAnimationTest
        PROPERTIES LABELS "visualizer;unit"
    )
    add_test(
        NAME VisualizerWireGeometryTest
        COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerWireGeometryTest.js
    )
    set_tests_properties(
        VisualizerWireGeometryTest
        PROPERTIES LABELS "visualizer;unit"
    )
    add_test(
        NAME VisualizerRewireGeometryTest
        COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerRewireGeometryTest.js
    )
    add_test(NAME SRAMLayoutMigrationTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/SRAMLayoutMigrationTest.mjs)
    add_test(NAME RV32ILayoutMigrationTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32ILayoutMigrationTest.mjs)
    set_tests_properties(RV32ILayoutMigrationTest PROPERTIES LABELS "rv32i;visualizer;unit")
    set_tests_properties(
        VisualizerRewireGeometryTest
        PROPERTIES LABELS "visualizer;unit"
    )
endif()
# Every drawing of every scenario, in its own profile and in each fidelity
# preset: children placed, inside their parent and clear of one another.
add_test(
    NAME VisualizerStaticLayoutTest
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/check-static-layouts.py
)
set_tests_properties(
    VisualizerStaticLayoutTest
    PROPERTIES
        ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
        LABELS "visualizer;layout"
        TIMEOUT 3600
)
add_test(
    NAME VisualizerTimingProfileTest
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerTimingProfileTest.py
)
set_tests_properties(
    VisualizerTimingProfileTest
    PROPERTIES
        ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
        LABELS "visualizer;system;timing"
)
set_tests_properties(
    VisualizerProfileStoreTest
    PROPERTIES
        ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
        LABELS "visualizer;system"
)
set_tests_properties(
    VisualizerModuleBindingsTest
    PROPERTIES
        ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
        LABELS "visualizer;system"
)

add_test(NAME CaseDefinitionsTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/CaseDefinitionsTest.py
    $<TARGET_FILE:SimulationTestRunner>)
set_tests_properties(CaseDefinitionsTest PROPERTIES LABELS "framework")

# All Python checks must import this build's backend, including tests that
# exercise source-side layout helpers. An isolated build must never silently
# validate the older module deployed to the running preview.
get_property(circuitsim_directory_tests DIRECTORY PROPERTY TESTS)
set_property(TEST ${circuitsim_directory_tests} APPEND PROPERTY ENVIRONMENT
    "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2")

# Native CLI for the recorded device/game runtime. The portable counterpart is
# circuitsim_recorded_guest in the Emscripten build.
add_executable(RecordedGuestProbe cpp/RecordedGuestProbe.cpp)
target_link_libraries(RecordedGuestProbe PRIVATE circuit_tests)
add_executable(RecordedCircuitProbe cpp/RecordedCircuitProbe.cpp)
target_link_libraries(RecordedCircuitProbe PRIVATE circuit_tests)
add_executable(LongGameplayProbe cpp/LongGameplayProbe.cpp)
find_package(ZLIB REQUIRED)
target_link_libraries(LongGameplayProbe PRIVATE circuit_tests ZLIB::ZLIB)
# A saved machine resumes exactly: the resumed run's save at a later cycle
# equals the uninterrupted run's, byte for byte (circuit::state).
add_executable(MachineStateProbe cpp/MachineStateProbe.cpp)
target_link_libraries(MachineStateProbe PRIVATE circuit_tests ZLIB::ZLIB)
add_test(NAME MachineStateResume_pong-short_Test COMMAND MachineStateProbe pong-short --save 2500 --compare 5000)
add_test(NAME MachineStateResume_smoke-long_Test COMMAND MachineStateProbe smoke-long --save 20000 --compare 22000)
add_test(NAME MachineStateResume_pong-short-compact_Test COMMAND MachineStateProbe pong-short --save 2500 --compare 5000 --fidelity compact)
# The recording viewer's stepping: a replay session stepped, viewed and
# jumped ends in the state of one uninterrupted run.
add_executable(GameSessionProbe cpp/GameSessionProbe.cpp)
target_link_libraries(GameSessionProbe PRIVATE circuit_tests)
add_test(NAME GameReplayScenarioTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/GameReplayScenarioTest.py
    --probe $<TARGET_FILE:MachineStateProbe> --runner $<TARGET_FILE:SimulationTestRunner> --session $<TARGET_FILE:GameSessionProbe>)
set_tests_properties(GameReplayScenarioTest PROPERTIES LABELS "engine;rv32im;games;visualizer" TIMEOUT 900)
# The published long-game saves still open in this build (one per set).
add_test(NAME PublishedSavesTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/PublishedSavesTest.py
    --session $<TARGET_FILE:GameSessionProbe>)
set_tests_properties(PublishedSavesTest PROPERTIES LABELS "rv32im;games;published" TIMEOUT 1800)
set_tests_properties(MachineStateResume_pong-short_Test MachineStateResume_smoke-long_Test MachineStateResume_pong-short-compact_Test PROPERTIES
    LABELS "engine;rv32im;games;slow" TIMEOUT 1800 ENVIRONMENT "CIRCUITSIM_TIMING_PROFILE=embedded")
add_executable(SignalTraceProbe cpp/SignalTraceProbe.cpp)
target_link_libraries(SignalTraceProbe PRIVATE circuit_tests ZLIB::ZLIB)
add_executable(GateInputCacheTest cpp/GateInputCacheTest.cpp)
target_link_libraries(GateInputCacheTest PRIVATE circuit_tests)
add_test(NAME GateInputCacheTest COMMAND GateInputCacheTest)
set_tests_properties(GateInputCacheTest PROPERTIES LABELS "engine;unit;timing")

add_executable(SignalWidthTest cpp/SignalWidthTest.cpp)
target_link_libraries(SignalWidthTest PRIVATE circuit_tests)
add_test(NAME SignalWidthTest COMMAND SignalWidthTest)
set_tests_properties(SignalWidthTest PROPERTIES LABELS "engine;unit")
add_executable(DelayTwinIncrementalTest cpp/DelayTwinIncrementalTest.cpp)
target_link_libraries(DelayTwinIncrementalTest PRIVATE circuit_tests)
target_include_directories(DelayTwinIncrementalTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpp ${PROJECT_SOURCE_DIR}/src/analysis)
add_test(NAME DelayTwinIncrementalTest COMMAND DelayTwinIncrementalTest)
set_tests_properties(DelayTwinIncrementalTest PROPERTIES LABELS "engine;unit;timing" TIMEOUT 600)
add_test(NAME RecordedTraceAssetsTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RecordedTraceAssetsTest.py)
set_tests_properties(RecordedTraceAssetsTest PROPERTIES LABELS "docs;recorded-games" SKIP_RETURN_CODE 77)
add_executable(FidelityPresetsTest cpp/FidelityPresetsTest.cpp)
target_link_libraries(FidelityPresetsTest PRIVATE circuit_tests)
add_test(NAME FidelityPresetsTest COMMAND FidelityPresetsTest)
set_tests_properties(FidelityPresetsTest PROPERTIES LABELS "visualizer;profile")
add_test(NAME VisualizerFidelityProfileTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerFidelityProfileTest.py)
set_tests_properties(VisualizerFidelityProfileTest PROPERTIES LABELS "visualizer;profile"
    ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2")
if(CIRCUITSIM_NODE_EXECUTABLE)
    add_test(NAME RecordedCircuitTransportTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RecordedCircuitTransportTest.mjs)
    set_tests_properties(RecordedCircuitTransportTest PROPERTIES LABELS "visualizer;device;recorded-games")
endif()

# These C sources are valid C++ as well. Keep the project compiler languages
# unchanged; the strict C11 cross-check is run by the reference check helper.
set_source_files_properties(cpp/RV32IMGameRulesTest.c
    ${PROJECT_SOURCE_DIR}/tools/rv32im/guest/games.c PROPERTIES LANGUAGE CXX)
add_executable(RV32IMGameRulesTest cpp/RV32IMGameRulesTest.c
    ${PROJECT_SOURCE_DIR}/tools/rv32im/guest/games.c)
target_include_directories(RV32IMGameRulesTest PRIVATE ${PROJECT_SOURCE_DIR}/tools/rv32im/guest)
add_test(NAME RV32IMGameRulesTest COMMAND RV32IMGameRulesTest)
set_tests_properties(RV32IMGameRulesTest PROPERTIES LABELS "rv32im;games;phase5;unit")
# Short fixtures: the circuit run against the host-compiled guest.
foreach(guest bringup bringup-leds 2048-short sokoban-short snake-short pong-short tetris-short snake-leds-short)
    add_test(NAME RV32IMRecorded_${guest}_Test
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IMGameReferenceTest.py
            --runner $<TARGET_FILE:RecordedGuestProbe> --guest ${guest})
    set_tests_properties(RV32IMRecorded_${guest}_Test PROPERTIES
        LABELS "rv32im;device;games;phase4;phase5;integration;slow" TIMEOUT 3600)
endforeach()
# Long fixtures: the host run against the computer player's prediction (their
# circuit runs take hours; see tools/rv32im/run-long-gameplays.py).
foreach(guest 2048-long sokoban-long snake-long pong-long tetris-long snake-leds-long)
    add_test(NAME RV32IMReference_${guest}_Test
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/RV32IMGameReferenceTest.py
            --reference-only --guest ${guest})
    set_tests_properties(RV32IMReference_${guest}_Test PROPERTIES LABELS "rv32im;games;unit")
endforeach()

add_test(NAME DelayTableChunksTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/DelayTableChunksTest.py)
set_tests_properties(DelayTableChunksTest PROPERTIES LABELS "build;timing;unit")
add_executable(DelayTableSnapshot cpp/DelayTableSnapshot.cpp)
target_link_libraries(DelayTableSnapshot PRIVATE circuit_tests)

add_test(NAME SimulationTimeBindingsTest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/checks/SimulationTimeBindingsTest.py $<TARGET_FILE:VisualizerSessionProbe>)
set_tests_properties(SimulationTimeBindingsTest PROPERTIES
    ENVIRONMENT "PYTHONPATH=${PROJECT_BINARY_DIR}:${PROJECT_SOURCE_DIR}/visualizer-v2"
    LABELS "simulation;time;visualizer;contract;phase4" TIMEOUT 180)

# Compile the freestanding library with its actual language for geometry checks.
enable_language(C)
add_executable(GuestDisplayGeometryTest cpp/GuestDisplayGeometryTest.c
    ${CMAKE_SOURCE_DIR}/tools/rv32im/guest/platform.c)
target_include_directories(GuestDisplayGeometryTest PRIVATE ${CMAKE_SOURCE_DIR}/tools/rv32im/guest)
set_target_properties(GuestDisplayGeometryTest PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES)
target_compile_definitions(GuestDisplayGeometryTest PRIVATE CIRCUITSIM_GUEST_REFERENCE)
target_compile_options(GuestDisplayGeometryTest PRIVATE -fno-builtin -Wall -Wextra -Werror)
foreach(geometry IN ITEMS "64;48;64" "320;200;320" "97;65;97" "97;65;101")
    string(REPLACE ";" "x" key "${geometry}")
    add_test(NAME GuestDisplayGeometryTest/${key} COMMAND GuestDisplayGeometryTest ${geometry})
    set_tests_properties(GuestDisplayGeometryTest/${key} PROPERTIES LABELS "rv32im;device;phase6")
endforeach()

if(CIRCUITSIM_NODE_EXECUTABLE)
    add_test(NAME VisualizerProfileLayoutsTest COMMAND ${CIRCUITSIM_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/checks/VisualizerProfileLayoutsTest.mjs)
    set_tests_properties(VisualizerProfileLayoutsTest PROPERTIES LABELS "visualizer;profile")
endif()

# Each of these reaches 15 to 30 GB, and ctest has no memory limit: several at
# once exhausted a 60 GB host. The lock runs one at a time beside the others.
set_tests_properties(SettlingBoundTest DelayRuleTest DelayRuleStrictSettlingTest
    PartDelayTablesCompleteTest PartDelayTablesComplete_embedded_Test
    PartDelayTablesComplete_desktop_Test PROPERTIES RESOURCE_LOCK large_memory)
