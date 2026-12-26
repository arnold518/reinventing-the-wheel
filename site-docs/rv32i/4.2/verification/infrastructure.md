# Benchmark Infrastructure Tests

[Verification index](index.md)

## BenchmarkModelTest

**Input:** common workload/target/metric/run records, the native catalogue, and prepared fixed/generated cases.

**Checks:** schema validation and serialization, preservation of simulated ticks and host seconds, rejection of duplicate metrics, 37 unique catalogue entries, preparation of fixed program 20, and the presence of the independent expected result for scan.

**Boundary:** metadata validation does not execute every catalogue entry or establish CPU correctness.

**Source:** `tests/cpp/BenchmarkModelTest.cpp`; production `include/benchmark/Benchmark.hpp`, `src/benchmark/Benchmark.cpp`, `src/workloads/RV32IWorkloads.cpp`.

## ExperimentRunnerTest

**Input:** a made-up experiment of four cases with a tiny program, and every definition in `experiments/`.

**Checks:** combinations and list arguments; a case that breaks its expectation fails; an unfinished or failed run cannot be published; resuming keeps finished cases and repeats failed ones only on request; a changed program is refused; cases that must agree are compared; a second run differs in host time only. Each real definition expands to uniquely named cases whose page and program exist.

**Boundary:** it runs none of the real experiments' cases.

**Source:** `tests/checks/ExperimentRunnerTest.py`, `tools/experiments/run.py`.

## RV32ICycleEstimateTest

**Input:** five fixed programs. **Checks:** `rv32i_cycle_estimate`, which only executes instructions, gives the baseline core's exact cycle and instruction counts.

**Source:** `tests/checks/RV32ICycleEstimateTest.py`, `tools/rv32i-benchmarks/RV32ICycleEstimate.cpp`.

## RV32IExternalBenchmarkRunnerSmoke

**Input:** the checked-in self-checking ELF through the compatibility
`rv32i_benchmark_elf` command, selecting both single-cycle and advanced cores.

**Checks:** the behavioral runner loads the image, executes it to its retired
`tohost` verdict and returns success for both selected cores.

**Boundary:** this is one short external-image smoke test, with no structural
reference comparison or Embench workload.

**Source:** `tests/CMakeLists.txt`,
`tools/rv32i-benchmarks/RV32IBenchmarkRunner.cpp`.

## RV32IExperimentTest

**Input:** an absolute experiment clock, tiny timing circuits, and the shared default workload on all three cores.

**Checks:** edge/falling/end times; invalid odd/zero periods and overflow rejection; unknown sequential modules fail closed; DFF-to-gate-to-DFF timing; real combinational-loop detection; independent Rewire bit mappings do not create false loops; both asynchronous register-file read paths remain visible.

It also checks the common distinction between 51 attempts, 50 successful retirements, and one terminal attempt; core-specific cycle counts; invariance of cycles/event counts when only an already-safe scheduling period is lengthened; and event-budget rejection.

**Boundary:** the cycle goldens apply to that fixture/configuration, not all programs. A compact behavioral core is not accepted as a gate-level critical-path reference.

**Source:** `tests/cpp/RV32IExperimentTest.cpp`.

## RV32IExperimentCLITest

**Input:** clock reports, fixed programs, three legacy generated loops, explicit measurement windows, predictor choices, and FF/SRAM/DRAM memory on the advanced core.

**Checks:** valid/unsupported clock reports, model contract evidence, all fixed-program completions on the three core kinds, deterministic predictor observations, ordinary and delayed-memory oracle checks, legacy-loop completion, and retirement-window counts. Delayed instruction/data endpoints must produce response-wait observations. An advanced SRAM clock certificate must match its expected bound; structural program-20 runs with FF, SRAM and DRAM at `--period auto` must encounter only handshake states included in the timing analysis and report zero setup violations.

**Boundary:** the SRAM case validates the advanced wait path, while the state-coverage regression checks FF, SRAM and DRAM. This CTest does not dynamically cover every memory technology and predictor combination. Delayed memory remains unsupported on single-cycle/baseline cores; see the [certificate scope](../timing.md#core-and-memory-scope).

**Source:** `tests/checks/RV32IExperimentCLITest.py`. The [timing test page](timing.md) distinguishes safe certificates from candidate analysis.

## Documentation tests

`RV32IReferenceDocumentationTest` compares published encodings, answer sheets, assembly, initial state, and fixed-program expectations with compiled probes. `RV32IBenchmarkDocumentationTest` checks this chapter's catalogue coverage, page pattern, source references, navigation, and local links. Existing building-block/core documentation tests check their source examples and embedded scenarios after section renumbering.

These tests guard against documentation drift; they do not replace simulation. The browser test additionally checks rendered tables and visualizer embeds, which a Markdown-only test cannot establish.
