cmake_minimum_required(VERSION 3.15)
project(CircuitSim LANGUAGES CXX)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(CIRCUITSIM_BUILD_PYTHON "Build the native pybind11 visualizer backend" ON)
option(CIRCUITSIM_BUILD_TESTS "Build the native CTest suite" ON)
option(CIRCUITSIM_DEPLOY_PYTHON "Copy the native module to visualizer-v2/" ON)
option(CIRCUITSIM_SPLIT_DELAY_TABLES "Compile generated delay tables in smaller units (requires Python)" OFF)

if(EMSCRIPTEN)
    set(CIRCUITSIM_BUILD_PYTHON OFF CACHE BOOL "" FORCE)
    set(CIRCUITSIM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
endif()

# --- Dependencies ---
if(CIRCUITSIM_BUILD_PYTHON)
    find_package(Python3 COMPONENTS Interpreter Development REQUIRED)
    # pybind11 searches for a Python of its own; the module must match the
    # interpreter that runs the tests and the visualizer.
    set(Python_EXECUTABLE "${Python3_EXECUTABLE}" CACHE FILEPATH "Python for pybind11" FORCE)
    add_subdirectory(extern/pybind11)
elseif(CIRCUITSIM_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
endif()

# --- Source File Definitions ---
# Three layers, each using only those before it (tests/checks/LayerTest.py):
# the simulator and its components; the cases (workloads, drivers, scenarios,
# the visualizer session); and checks that only test programs link.
set(CORE_SOURCES
    src/benchmark/Benchmark.cpp
    src/analysis/SafeClockTiming.cpp
    src/analysis/CircuitTimingAnalyzer.cpp
    src/analysis/TimingGraph.cpp
    src/analysis/DelayTwin.cpp
    src/analysis/GateListModel.cpp
    src/analysis/TimingEngine.cpp
    src/analysis/TimingCircuit.cpp
    src/analysis/MemoryTimingState.cpp
    src/basic/Pin.cpp
    src/basic/Wire.cpp
    src/components/Component.cpp
    src/components/IOComponent.cpp
    src/components/BasicComponent.cpp
    src/components/GateListPartBehavioral.cpp
    src/components/TimingProfile.cpp
    src/components/ComponentBuilder.cpp
    src/components/selection/SelectionTypes.cpp
    src/components/selection/BuildManifest.cpp
    src/components/selection/BuildProfile.cpp
    src/components/selection/StandardProfiles.cpp
    src/components/selection/BuildContext.cpp
    src/components/selection/ComponentCatalog.cpp
    src/components/selection/GateListCompact.cpp
    src/components/selection/ProvenPartDelays.cpp
    src/components/selection/ProvenPartDelaysUnit.cpp
    src/components/selection/ProvenPartDelaysEmbedded.cpp
    src/components/selection/ProvenPartDelaysDesktop.cpp
    src/components/selection/ProvenStepDelays.cpp
    src/catalog/BuiltinComponentCatalog.cpp
    src/modules/basic/Gate.cpp
    src/modules/basic/Mux.cpp
    src/modules/basic/WordGate.cpp
    src/modules/basic/Decoder.cpp
    src/modules/basic/Latch.cpp
    src/modules/basic/DFlipFlop.cpp
    src/modules/basic/ClockGenerator.cpp
    src/modules/memory/FlipFlopCellBehavioral.cpp
    src/modules/memory/MemoryStorage.cpp
    src/modules/memory/MemoryProtocol.cpp
    src/modules/memory/MemoryController.cpp
    src/modules/memory/MemoryTimingParts.cpp
    src/modules/memory/MemorySequencers.cpp
    src/modules/memory/NativeMemoryDevice.cpp
    src/modules/memory/BehavioralMemoryEndpoint.cpp
    src/modules/memory/MemoryEndpointEngine.cpp
    src/modules/memory/MemoryEndpointCatalog.cpp
    src/modules/memory/Cache.cpp
    src/modules/memory/TwoPortMemoryArbiter.cpp
    src/modules/memory/FFMemoryCatalog.cpp
    src/modules/memory/FFMemory.cpp
    src/modules/memory/MemoryArrayBlocks.cpp
    src/modules/memory/SRAM.cpp
    src/modules/memory/DigitalMemory.cpp
    src/modules/memory/DRAM.cpp
    src/modules/memory/ROM.cpp
    src/modules/memory/NORFlash.cpp
    src/modules/memory/SRAMCatalog.cpp
    src/modules/storage/RegisterBehavioral.cpp
    src/modules/memory/FlipFlopCell.cpp
    src/modules/storage/ClockedStateBit.cpp
    src/modules/storage/RegisterFile.cpp
    src/modules/storage/RegisterFileBehavioral.cpp
    src/modules/storage/Register.cpp
    src/modules/rv32i/RV32IReferenceCore.cpp
    src/modules/rv32i/RV32IDecodeControlBehavioral.cpp
    src/modules/rv32i/RV32IExecutionStatusBehavioral.cpp
    src/modules/rv32i/RV32IBitPatternMatcher.cpp
    src/modules/rv32i/RV32IDecodeControlUnit.cpp
    src/modules/rv32i/RV32IExecutionControlStatusUnit.cpp
    src/modules/rv32i/RV32IPipelineRegisters.cpp
    src/modules/rv32i/RV32IPipelineControl.cpp
    src/modules/rv32i/RV32IPipelineControlBehavioral.cpp
    src/modules/rv32i/RV32IForwardingUnit.cpp
    src/modules/rv32i/RV32IMemoryAlignmentUnit.cpp
    src/modules/rv32i/RV32IPipelineRetirementUnit.cpp
    src/modules/rv32i/RV32IPipelineCoordinator.cpp
    src/modules/rv32i/RV32IPrediction.cpp
    src/modules/rv32i/RV32IPipelineStages.cpp
    src/modules/rv32i/RV32IPipelineStagesBehavioral.cpp
    src/modules/rv32i/RV32IPipelinePacking.cpp
    src/modules/rv32i/RV32IFetchStage.cpp
    src/modules/rv32i/RV32IDecodeStage.cpp
    src/modules/rv32i/RV32IExecuteStage.cpp
    src/modules/rv32i/RV32IMemoryStage.cpp
    src/modules/rv32i/RV32IWritebackStage.cpp
    src/modules/rv32i/RV32IFiveStageCoreBehavioral.cpp
    src/modules/rv32i/RV32IFiveStageCore.cpp
    src/modules/rv32i/RV32IBuildProfiles.cpp
    src/modules/rv32i/RV32ISingleCycleCore.cpp
    src/modules/rv32i/RV32ISingleCycleStages.cpp
    src/modules/rv32i/RV32ISingleCycleStagesBehavioral.cpp
    src/modules/rv32i/RV32IBaselinePipeline.cpp
    src/modules/rv32i/RV32IBaselinePipelineCore.cpp
    src/modules/rv32i/RV32IBaselinePipelineBehavioral.cpp
    src/modules/rv32i/RV32ISingleCycleSystem.cpp
    src/modules/rv32i/RV32IMemoryRequest.cpp
    src/modules/rv32i/RV32IMemoryLanes.cpp
    src/modules/rv32i/RV32IMemorySystem.cpp
    src/modules/rv32i/RV32IReferenceSystem.cpp
    src/modules/composite/HalfAdder.cpp
    src/modules/composite/FullAdder.cpp
    src/modules/composite/ParallelPrefixAdder.cpp
    src/modules/composite/Incrementer.cpp
    src/modules/composite/WordControl.cpp
    src/modules/composite/WordZero.cpp
    src/modules/composite/WordBehavioral.cpp
    src/modules/composite/WordDatapath.cpp
    src/modules/composite/WordExtended.cpp
    src/modules/composite/RippleCarryAdder.cpp
    src/modules/rv32i/RV32IALU.cpp
    src/modules/rv32i/RV32IALUAddSub.cpp
    src/modules/rv32i/RV32IALULogic.cpp
    src/modules/rv32i/RV32IALUShifter.cpp
    src/modules/rv32i/RV32IALUCompare.cpp
    src/modules/rv32i/RV32IALUResultSelect.cpp
    src/modules/utility/Rewire.cpp
    src/modules/utility/BitAdapter.cpp
    src/modules/utility/Constant.cpp
    src/rv32im/RV32IMInstruction.cpp
    src/rv32f/RV32FInstruction.cpp
    src/modules/rv32im/MulDiv.cpp
    src/modules/composite/ArrayMultiplier.cpp
    src/modules/accelerator/MatrixParts.cpp
    src/fp/FloatReference.cpp
    src/modules/gpu/GpuLanes.cpp
    src/modules/gpu/GpuCore.cpp
    src/modules/gpu/GpuSubPartition.cpp
    src/modules/gpu/GpuSharedMemory.cpp
    src/modules/gpu/GpuL1.cpp
    src/modules/gpu/GpuSm.cpp
    src/modules/gpu/GpuPortMux.cpp
    src/modules/gpu/GpuSharedMux.cpp
    src/modules/gpu/GpuSfu.cpp
    src/modules/gpu/GpuTensorUnit.cpp
    src/modules/gpu/GpuCrossbar.cpp
    src/modules/gpu/GpuL2.cpp
    src/modules/gpu/GpuMemoryController.cpp
    src/modules/gpu/GpuCommandProcessor.cpp
    src/modules/gpu/GpuDevice.cpp
    src/gpu/GpuIsa.cpp
    src/gpu/GpuAssembler.cpp
    src/gpu/GpuLaneValue.cpp
    src/gpu/GpuReferenceSimulator.cpp
    src/gpu/Ptx.cpp
    src/gpu/PtxInterpreter.cpp
    src/gpu/PtxTranslator.cpp
    src/modules/float/FloatBlocks.cpp
    src/modules/float/FloatUnits.cpp
    src/modules/float/FloatExecuteUnit.cpp
    src/modules/rv32f/RV32IMFCore.cpp
    src/modules/accelerator/MatrixUnit.cpp
    src/modules/rv32im/MulDivBehavioral.cpp
    src/modules/rv32im/RV32IMCore.cpp
    src/modules/rv32im/RV32IMCoreBehavioral.cpp
    src/modules/rv32i/RV32IFiveStageBlueprint.cpp
    src/modules/rv32i/RV32IDecodeBlueprint.cpp
    src/modules/device/DeviceBus.cpp
    src/modules/device/DeviceState.cpp
    src/modules/device/DeviceDisplay.cpp
    src/system/Json.cpp
    src/system/SystemDescription.cpp
    src/modules/device/RegisterFrontEnd.cpp
    src/modules/device/DeviceRegisters.cpp
    src/modules/device/LedPanel.cpp
    src/system/Bus.cpp
    src/system/Bridge.cpp
    src/system/BusPortChecker.cpp
    src/system/MemorySubsystem.cpp
    src/system/ComputerSystem.cpp
    src/system/GuestHeader.cpp
    src/components/selection/FidelityPresets.cpp
    src/rv32i/RV32IDecoder.cpp
    src/rv32i/RV32IControl.cpp
    src/rv32i/RV32IElfImage.cpp
    src/rv32i/RV32IProgram.cpp
    src/rv32i/RV32IFunctionalMemory.cpp
    src/rv32i/RV32IInstructionOracle.cpp
    src/simulator/Event.cpp
    src/simulator/Simulator.cpp
    src/simulator/MachineState.cpp
)
set(CASE_SOURCES
    src/workloads/RV32IBenchmarks.cpp
    src/harness/RV32IExperiment.cpp
    src/workloads/RV32IWorkloads.cpp
    src/cases/SRAMTests.cpp
    src/cases/MemoryDeviceTests.cpp
    src/cases/MemoryEndpointTests.cpp
    src/cases/CacheTests.cpp
    src/cases/FFMemoryTests.cpp
    src/cases/GpuTests.cpp
    src/cases/GpuMemoryTests.cpp
    src/cases/WordALUTests.cpp
    src/harness/SettledSweep.cpp
    src/cases/ArithmeticSweepTests.cpp
    src/cases/WordGateTests.cpp
    src/cases/SystemTests.cpp
    src/cases/AcceleratorTests.cpp
    src/cases/AcceleratorDeviceTests.cpp
    src/workloads/AcceleratorWorkloads.cpp
    src/cases/AcceleratorMachineTests.cpp
    src/cases/FloatTests.cpp
    src/cases/RV32IMFTests.cpp
    src/cases/RV32IMPhase3Scenarios.cpp
    src/cases/RV32IMProgramTests.cpp
    src/cases/RV32IMRecordedTests.cpp
    src/cases/GuestScenarioTests.cpp
    src/runtime/RecordedGuest.cpp
    src/runtime/RecordedGuestFixtures.cpp
    src/runtime/AcceleratorGuest.cpp
    src/runtime/GpuHost.cpp
    src/visualizer/DeviceInspector.cpp
    src/visualizer/VisualizerSession.cpp
    src/cases/FullCircuitTest.cpp
    src/harness/ComponentTestModel.cpp
    src/cases/CorePrimitiveTests.cpp
    src/cases/UtilityComponentTests.cpp
    src/cases/ArithmeticLogicTests.cpp
    src/cases/ALUUnitTests.cpp
    src/cases/ALUIntegrationTests.cpp
    src/cases/RV32IALUTests.cpp
    src/cases/RV32IBlockStandaloneTests.cpp
    src/cases/RV32IMemoryAccessTests.cpp
    src/cases/RV32IDecoderTests.cpp
    src/cases/RV32IProgramTests.cpp
    src/harness/RV32IInstructionLockstep.cpp
    src/harness/RV32IProgramRoot.cpp
    src/cases/RV32IFiveStageTests.cpp
    src/cases/RV32IPredictionTests.cpp
    src/cases/RV32IPipelineBlockTests.cpp
    src/cases/RV32ISingleCycleTests.cpp
    src/cases/RV32ISingleCycleStageTests.cpp
    src/cases/RV32IBaselinePipelineTests.cpp
    src/workloads/RV32IProgramCases.cpp
    src/cases/MemoryComponentTests.cpp
    src/cases/CaseRegistry.cpp
    src/harness/Rig.cpp
    src/harness/GpuUnitRun.cpp
    src/harness/RV32ISystemAnswerSheetRun.cpp
)
set(SUITE_SOURCES
    tests/cpp/suite/MemoryHelperTests.cpp
    tests/cpp/suite/TwoPortMemoryArbiterTests.cpp
    tests/cpp/suite/GpuDeviceTests.cpp
    tests/cpp/suite/PipelineControlSweepTests.cpp
    tests/cpp/suite/CompactFormEquivalenceTests.cpp
    tests/cpp/suite/RV32IMPhase3Tests.cpp
    tests/cpp/suite/SimulationTimeTests.cpp
    tests/cpp/suite/ComponentSelectionTests.cpp
    tests/cpp/suite/WordFidelityTests.cpp
    tests/cpp/suite/RV32IControlTests.cpp
    tests/cpp/suite/RV32IElfTests.cpp
    tests/cpp/suite/RV32IExternalValidationTests.cpp
    tests/cpp/suite/RV32IInstructionOracleTests.cpp
    tests/cpp/suite/Suite.cpp
    tests/cpp/suite/RV32IInstructionLockstepTests.cpp
)

set(BINDING_SOURCES
    src/bindings/export.cpp
    src/bindings/ComponentBinding.cpp
    src/bindings/IOComponentBinding.cpp
    src/bindings/BasicComponentBinding.cpp
    src/bindings/PinBinding.cpp
    src/bindings/WireBinding.cpp
    src/bindings/ModulesBinding.cpp
    src/bindings/BasicModulesBinding.cpp
    src/bindings/StorageModulesBinding.cpp
    src/bindings/PipelineModulesBinding.cpp
    src/bindings/CpuModulesBinding.cpp
    src/bindings/ArithmeticModulesBinding.cpp
    src/bindings/UtilityModulesBinding.cpp
    src/bindings/SimulationTestBinding.cpp
    src/bindings/SimulatorBinding.cpp
    src/bindings/TestsBinding.cpp
    src/bindings/RecordedGuestBinding.cpp
)

# Optional compiler-memory reduction. Preserve the canonical generated tables
# and unsplit source path; only whole initializer entries are partitioned.
if(CIRCUITSIM_SPLIT_DELAY_TABLES)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_delay_source "${PROJECT_SOURCE_DIR}/src/components/selection")
    set(_delay_output "${PROJECT_BINARY_DIR}/generated-part-delays")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/tools/build/split-delay-tables.py"
        "${_delay_source}/ProvenPartDelays.generated.inc"
        "${_delay_source}/ProvenPartDelays.embedded.generated.inc"
        "${_delay_source}/ProvenPartDelays.desktop.generated.inc")
    execute_process(COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tools/build/split-delay-tables.py" --output "${_delay_output}"
        RESULT_VARIABLE _delay_result)
    if(NOT _delay_result EQUAL 0)
        message(FATAL_ERROR "Cannot partition the generated delay tables")
    endif()
    foreach(_profile Unit Embedded Desktop)
        list(REMOVE_ITEM CORE_SOURCES "src/components/selection/ProvenPartDelays${_profile}.cpp")
        list(APPEND CORE_SOURCES "${_delay_output}/provenPartDelays${_profile}.cpp")
        foreach(_chunk RANGE 0 7)
            list(APPEND CORE_SOURCES "${_delay_output}/provenPartDelays${_profile}Chunk${_chunk}.cpp")
        endforeach()
    endforeach()
endif()

# ===================================================================
# Target 1: The libraries
# ===================================================================
# Define all core source files into a library. This is compiled once
# and then shared by the Python module, the C++ executable, and all tests.
# Built-in system descriptions (systems/*.json) are embedded as raw strings,
# so native, Python and WebAssembly builds read the same files.
file(GLOB CIRCUITSIM_SYSTEM_FILES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/systems/*.json)
list(SORT CIRCUITSIM_SYSTEM_FILES)
set(CIRCUITSIM_SYSTEMS_BODY "")
foreach(system_file ${CIRCUITSIM_SYSTEM_FILES})
    get_filename_component(system_name ${system_file} NAME_WE)
    file(READ ${system_file} system_text)
    string(APPEND CIRCUITSIM_SYSTEMS_BODY "        {\"${system_name}\", R\"circuitsim_json(${system_text})circuitsim_json\"},\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${system_file})
endforeach()
file(WRITE ${PROJECT_BINARY_DIR}/generated/BuiltinSystems.generated.hpp.in
"// Generated by CMake from systems/*.json. Do not edit by hand.
#pragma once
#include <string>
#include <utility>
#include <vector>
namespace circuit::system::generated {
inline const std::vector<std::pair<std::string, std::string>>& builtinSystems() {
    static const std::vector<std::pair<std::string, std::string>> systems{
${CIRCUITSIM_SYSTEMS_BODY}    };
    return systems;
}
}
")
configure_file(${PROJECT_BINARY_DIR}/generated/BuiltinSystems.generated.hpp.in
               ${PROJECT_BINARY_DIR}/generated/BuiltinSystems.generated.hpp COPYONLY)

# The accelerator's guest programs (tests/fixtures/accelerator/*.elf, built by
# tools/accelerator/build-guests.py) are embedded as hex, so the WebAssembly
# simulator, which has no file system, runs the same programs as native builds.
file(GLOB CIRCUITSIM_ACCELERATOR_PROGRAMS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/tests/fixtures/accelerator/*.elf)
list(SORT CIRCUITSIM_ACCELERATOR_PROGRAMS)
set(CIRCUITSIM_ACCELERATOR_PROGRAMS_BODY "")
foreach(program_file ${CIRCUITSIM_ACCELERATOR_PROGRAMS})
    get_filename_component(program_name ${program_file} NAME_WE)
    file(READ ${program_file} program_hex HEX)
    string(APPEND CIRCUITSIM_ACCELERATOR_PROGRAMS_BODY "        {\"${program_name}\", \"${program_hex}\"},\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${program_file})
endforeach()
file(WRITE ${PROJECT_BINARY_DIR}/generated/AcceleratorPrograms.generated.hpp.in
"// Generated by CMake from tests/fixtures/accelerator/*.elf. Do not edit by hand.
#pragma once
#include <string_view>
#include <utility>
#include <vector>
namespace circuit::runtime::generated {
inline const std::vector<std::pair<std::string_view, std::string_view>>& acceleratorPrograms() {
    static const std::vector<std::pair<std::string_view, std::string_view>> programs{
${CIRCUITSIM_ACCELERATOR_PROGRAMS_BODY}    };
    return programs;
}
}
")
configure_file(${PROJECT_BINARY_DIR}/generated/AcceleratorPrograms.generated.hpp.in
               ${PROJECT_BINARY_DIR}/generated/AcceleratorPrograms.generated.hpp COPYONLY)

add_library(circuit_core STATIC ${CORE_SOURCES})
# The table of case definitions compiled into the registry.
file(GLOB CASE_DEFINITIONS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/cases/*.json)
add_custom_command(OUTPUT ${PROJECT_BINARY_DIR}/generated/CaseDefinitions.inc
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/cases.py cpp ${PROJECT_BINARY_DIR}/generated/CaseDefinitions.inc
    COMMAND ${CMAKE_COMMAND} -E touch ${PROJECT_BINARY_DIR}/generated/CaseDefinitions.inc
    DEPENDS ${CASE_DEFINITIONS} ${PROJECT_SOURCE_DIR}/tools/cases.py)
add_library(circuit_cases STATIC ${CASE_SOURCES} ${PROJECT_BINARY_DIR}/generated/CaseDefinitions.inc)
target_include_directories(circuit_cases PRIVATE ${PROJECT_BINARY_DIR}/generated)
target_link_libraries(circuit_cases PUBLIC circuit_core)
# Only test programs link this one, so nothing else pays for building it.
add_library(circuit_tests STATIC EXCLUDE_FROM_ALL ${SUITE_SOURCES})
target_link_libraries(circuit_tests PUBLIC circuit_cases)
target_include_directories(circuit_tests PUBLIC ${PROJECT_SOURCE_DIR}/tests/cpp)

target_include_directories(circuit_core PUBLIC ${PROJECT_SOURCE_DIR}/include)
foreach(_library circuit_core circuit_cases circuit_tests)
    target_include_directories(${_library} PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_BINARY_DIR}/generated)
    # Cases check themselves: keep assertions active when the build type defines NDEBUG.
    target_compile_options(${_library} PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>)
    target_compile_definitions(${_library} PRIVATE
        CIRCUITSIM_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
        GPU_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/gpu")
endforeach()

# The event loop, wire fanout and primitive evaluation dominate CPU time. When
# the release flags use -O1 (kept for compiler memory on this host), these
# small files are compiled at -O2; builds with other levels keep theirs.
option(CIRCUITSIM_HOT_PATH_O2 "Compile the engine's hot files at -O2 when the release flags use -O1" ON)
if(CIRCUITSIM_HOT_PATH_O2 AND NOT EMSCRIPTEN AND CMAKE_CXX_FLAGS_RELEASE MATCHES "-O1")
    set_source_files_properties(
        src/simulator/Simulator.cpp
        src/simulator/Event.cpp
        src/basic/Pin.cpp
        src/basic/Wire.cpp
        src/components/BasicComponent.cpp
        src/components/IOComponent.cpp
        src/modules/basic/Gate.cpp
        src/modules/utility/Rewire.cpp
        src/analysis/DelayTwin.cpp
        TARGET_DIRECTORY circuit_core
        PROPERTIES COMPILE_OPTIONS "-O2")
endif()

# ===================================================================
# Target 2: The Python Module (`circuit_backend`)
# ===================================================================
# Create the Python module using all binding sources.
if(CIRCUITSIM_BUILD_PYTHON)
    pybind11_add_module(circuit_backend
        ${BINDING_SOURCES}
    )

    # Link the Python module against our core logic library.
    target_link_libraries(circuit_backend PRIVATE circuit_cases)

    # The include directories are inherited automatically from the libraries.

    if(CIRCUITSIM_DEPLOY_PYTHON)
    add_custom_command(TARGET circuit_backend POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
            $<TARGET_FILE:circuit_backend>
            ${PROJECT_SOURCE_DIR}/visualizer-v2/$<TARGET_FILE_NAME:circuit_backend>
        COMMENT "Copying circuit_backend module to visualizer-v2..."
    )
    endif()
endif()

# ===================================================================
# Target 2b: Browser WebAssembly adapter
# ===================================================================
if(EMSCRIPTEN)
    set(CIRCUITSIM_WASM_LINK_OPTIMIZATION "3" CACHE STRING
        "Emscripten final link optimization level (0, 1, 2, 3, s or z)")
    set_property(CACHE CIRCUITSIM_WASM_LINK_OPTIMIZATION PROPERTY STRINGS 0 1 2 3 s z)
    if(NOT CIRCUITSIM_WASM_LINK_OPTIMIZATION MATCHES "^[0123sz]$")
        message(FATAL_ERROR "Invalid CIRCUITSIM_WASM_LINK_OPTIMIZATION")
    endif()
    add_executable(circuitsim_memory_startup EXCLUDE_FROM_ALL tests/cpp/MemoryProvisioningStartupTest.cpp)
    target_link_libraries(circuitsim_memory_startup PRIVATE circuit_cases)
    target_compile_options(circuitsim_memory_startup PRIVATE -fexceptions)
    target_link_options(circuitsim_memory_startup PRIVATE -fexceptions -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=8388608 -sDISABLE_EXCEPTION_CATCHING=0 -sEXIT_RUNTIME=1 -sFILESYSTEM=0)
    set_target_properties(circuitsim_memory_startup PROPERTIES SUFFIX ".js")
    add_executable(circuitsim_system_timing EXCLUDE_FROM_ALL tests/cpp/ComputerSystemTimingTest.cpp)
    target_link_libraries(circuitsim_system_timing PRIVATE circuit_cases)
    target_compile_options(circuitsim_system_timing PRIVATE -fexceptions)
    target_link_options(circuitsim_system_timing PRIVATE -fexceptions -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=8388608 -sDISABLE_EXCEPTION_CATCHING=0 -sEXIT_RUNTIME=1 -sFILESYSTEM=0)
    set_target_properties(circuitsim_system_timing PROPERTIES SUFFIX ".js")
    add_executable(circuitsim_gate_list_test EXCLUDE_FROM_ALL tests/cpp/GateListObservationTest.cpp)
    target_link_libraries(circuitsim_gate_list_test PRIVATE circuit_cases)
    target_compile_options(circuitsim_gate_list_test PRIVATE -fexceptions)
    target_link_options(circuitsim_gate_list_test PRIVATE -fexceptions -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=8388608 -sDISABLE_EXCEPTION_CATCHING=0 -sEXIT_RUNTIME=1 -sFILESYSTEM=0)
    set_target_properties(circuitsim_gate_list_test PROPERTIES SUFFIX ".js")
    add_executable(circuitsim_delay_snapshot EXCLUDE_FROM_ALL tests/cpp/DelayTableSnapshot.cpp)
    target_link_libraries(circuitsim_delay_snapshot PRIVATE circuit_cases)
    target_compile_options(circuitsim_delay_snapshot PRIVATE -fexceptions)
    target_link_options(circuitsim_delay_snapshot PRIVATE -fexceptions -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=8388608 -sDISABLE_EXCEPTION_CATCHING=0 -sEXIT_RUNTIME=1 -sFILESYSTEM=0)
    set_target_properties(circuitsim_delay_snapshot PROPERTIES SUFFIX ".js")
    add_executable(circuitsim_recorded_guest EXCLUDE_FROM_ALL tests/cpp/RecordedGuestProbe.cpp)
    target_link_libraries(circuitsim_recorded_guest PRIVATE circuit_cases)
    target_compile_options(circuitsim_recorded_guest PRIVATE -fexceptions)
    target_link_options(circuitsim_recorded_guest PRIVATE
        -fexceptions -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=8388608 -sDISABLE_EXCEPTION_CATCHING=0
        -sEXIT_RUNTIME=1 -sFILESYSTEM=0)
    set_target_properties(circuitsim_recorded_guest PROPERTIES SUFFIX ".js")
    add_executable(circuitsim_verification EXCLUDE_FROM_ALL tests/cpp/SimulationTestRunner.cpp)
    target_link_libraries(circuitsim_verification PRIVATE circuit_tests)
    target_compile_options(circuitsim_verification PRIVATE -fexceptions)
    target_link_options(circuitsim_verification PRIVATE
        -fexceptions -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=8388608 -sDISABLE_EXCEPTION_CATCHING=0
        -sEXIT_RUNTIME=1 -sFILESYSTEM=0)
    set_target_properties(circuitsim_verification PROPERTIES SUFFIX ".js")
    add_executable(circuitsim_wasm src/wasm/WasmBindings.cpp)
    target_link_libraries(circuitsim_wasm PRIVATE circuit_cases)
    foreach(_library circuit_core circuit_cases circuit_tests)
        target_compile_options(${_library} PRIVATE -fexceptions)
    endforeach()
    target_compile_options(circuitsim_wasm PRIVATE -O3 -fexceptions)
    target_link_options(circuitsim_wasm PRIVATE
        --bind
        -O${CIRCUITSIM_WASM_LINK_OPTIMIZATION}
        -fexceptions
        -sMODULARIZE=1
        -sEXPORT_ES6=1
        -sEXPORT_NAME=createCircuitSimModule
        -sENVIRONMENT=web,worker,node
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=268435456
        -sMAXIMUM_MEMORY=2147483648
        -sEXCEPTION_STACK_TRACES=1
        -sSTACK_SIZE=8388608
        -sDISABLE_EXCEPTION_CATCHING=0
        -sNO_EXIT_RUNTIME=1
        -sFILESYSTEM=0
    )
    set_target_properties(circuitsim_wasm PROPERTIES SUFFIX ".js")

    set(CIRCUITSIM_PAGES_DIR "${CMAKE_BINARY_DIR}/pages")
    set(CIRCUITSIM_PAGES_SIMULATOR_DIR "${CIRCUITSIM_PAGES_DIR}/simulator")
    add_custom_command(TARGET circuitsim_wasm POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${CIRCUITSIM_PAGES_SIMULATOR_DIR}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CIRCUITSIM_PAGES_SIMULATOR_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_SOURCE_DIR}/visualizer-v2/static"
            "${CIRCUITSIM_PAGES_SIMULATOR_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy
            "${PROJECT_SOURCE_DIR}/visualizer-v2/layout.json"
            "${CIRCUITSIM_PAGES_SIMULATOR_DIR}/layout.json"
        COMMAND ${CMAKE_COMMAND} -E copy
            "${PROJECT_SOURCE_DIR}/visualizer-v2/profiles.defaults.json"
            "${CIRCUITSIM_PAGES_SIMULATOR_DIR}/profiles.json"
        COMMAND ${CMAKE_COMMAND} -E copy
            "${PROJECT_SOURCE_DIR}/visualizer-v2/palette.json"
            "${CIRCUITSIM_PAGES_SIMULATOR_DIR}/palette.json"
        COMMAND ${CMAKE_COMMAND} -E copy
            "${PROJECT_SOURCE_DIR}/visualizer-v2/static/runtime-config.pages.js"
            "${CIRCUITSIM_PAGES_SIMULATOR_DIR}/runtime-config.js"
        COMMAND ${CMAKE_COMMAND} -E copy
            "$<TARGET_FILE:circuitsim_wasm>"
            "${CIRCUITSIM_PAGES_SIMULATOR_DIR}/circuitsim_wasm.js"
        COMMAND ${CMAKE_COMMAND} -E copy
            "$<TARGET_FILE_DIR:circuitsim_wasm>/circuitsim_wasm.wasm"
            "${CIRCUITSIM_PAGES_SIMULATOR_DIR}/circuitsim_wasm.wasm"
        COMMENT "Packaging the static WebAssembly visualizer..."
    )
endif()

# ===================================================================
# Target 3: The C++ Executable (`sim`)
# ===================================================================
# This executable is for running manual simulations from main.cpp.
add_executable(sim src/main.cpp)

# Link the executable against our core logic library.
target_link_libraries(sim PRIVATE circuit_cases)

# Generic runner for committed smoke fixtures and explicitly generated ACT4
# ELF files. It is not registered as a separate test per fidelity.
add_executable(
    rv32i_validate_elf
    tools/rv32i-validation/RV32IElfValidationRunner.cpp
)
target_link_libraries(rv32i_validate_elf PRIVATE circuit_cases)

add_executable(
    rv32i_benchmark_elf
    tools/rv32i-benchmarks/RV32IBenchmarkRunner.cpp
)
target_link_libraries(rv32i_benchmark_elf PRIVATE circuit_cases)

if(NOT EMSCRIPTEN)
    add_executable(rv32i_experiment tools/rv32i-performance/RV32IExperimentRunner.cpp)
    target_link_libraries(rv32i_experiment PRIVATE circuit_cases)
    add_executable(part_delay_tables tools/timing/PartDelayTables.cpp)
    target_link_libraries(part_delay_tables PRIVATE circuit_cases)
    add_executable(system_header tools/system/SystemHeader.cpp)
    target_link_libraries(system_header PRIVATE circuit_cases)
    add_executable(system_experiment tools/system/SystemExperiment.cpp)
    target_link_libraries(system_experiment PRIVATE circuit_cases)
    add_executable(accelerator_experiment tools/accelerator/AcceleratorExperiment.cpp)
    target_link_libraries(accelerator_experiment PRIVATE circuit_cases)
    # Campaign 2 (§ 7): host float arithmetic must be IEEE single precision,
    # one rounding per operation.
    add_executable(float_experiment tools/float/FloatExperiment.cpp)
    target_link_libraries(float_experiment PRIVATE circuit_cases)
    target_compile_options(float_experiment PRIVATE -ffp-contract=off)
    # Part III sizing (P1, P7): the simulation cost of one part.
    add_executable(gpu_cost_probe tools/gpu/SimulationCostProbe.cpp)
    target_link_libraries(gpu_cost_probe PRIVATE circuit_cases)
    add_executable(gpu_lanes_probe tools/gpu/HostLanesProbe.cpp)
    target_link_libraries(gpu_lanes_probe PRIVATE circuit_cases)
    add_executable(gpu_translate tools/gpu/GpuTranslate.cpp)
    target_link_libraries(gpu_translate PRIVATE circuit_cases)
    # Campaign 3: the GPU's measurements, on the CPU programs' own data
    # (float_kernels.h computes them as the guests do, without fusing).
    add_executable(gpu_experiment tools/gpu/GpuExperiment.cpp)
    target_link_libraries(gpu_experiment PRIVATE circuit_cases)
    target_include_directories(gpu_experiment PRIVATE ${PROJECT_SOURCE_DIR}/tools/accelerator/guest)
    target_compile_definitions(gpu_experiment PRIVATE GPU_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures/gpu")
    target_compile_options(gpu_experiment PRIVATE -ffp-contract=off)
    add_executable(documentation_timing_data tools/timing/DocumentationTimingData.cpp)
    target_link_libraries(documentation_timing_data PRIVATE circuit_cases)
    add_executable(documentation_part_facts tools/timing/DocumentationPartFacts.cpp)
    target_link_libraries(documentation_part_facts PRIVATE circuit_cases)
    add_executable(delay_estimate_experiment tools/timing/DelayEstimateExperiment.cpp)
    target_link_libraries(delay_estimate_experiment PRIVATE circuit_cases)
    add_executable(rv32i_cycle_estimate tools/rv32i-benchmarks/RV32ICycleEstimate.cpp)
    target_link_libraries(rv32i_cycle_estimate PRIVATE circuit_cases)
endif()

# ===================================================================
# Target 4: CTest Integration
# ===================================================================
# Enable the CTest framework for this project.
if(CIRCUITSIM_BUILD_TESTS)
    enable_testing()

    # Add the 'tests' subdirectory, which will contain test definitions.
    add_subdirectory(tests)
endif()
