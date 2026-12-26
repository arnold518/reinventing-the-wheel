# Test organization

The shared C++ registry owns executable component, RV32I and RV32IM scenarios. CTest,
the native visualizer and WebAssembly use the same scenario factories. Tests
that check loading, timing analysis, campaigns or frontend geometry remain
separate suites because they exercise software infrastructure rather than one
recorded component circuit.

For a practical sequence to find, run and publish an existing scenario, use
the [tests and scenarios guide](../guides/tests-and-scenarios.md).

## Visualizer catalog

`visualizer-v2/static/scenarios.json` supplies group names and order, component
titles and ranks, stable aliases, each scenario's default fidelity profile,
all 22 RV32I fixed-program titles and the dedicated RV32IM program titles. Python and JavaScript read the same file.
Display names are independent of C++ test IDs, scenario URLs and
saved layout/profile keys. An unclassified visible component fails the catalog
test instead of silently appearing in an arbitrary group.

The menu follows foundations, ALU, memory technologies/interfaces, registers,
RV32I building blocks/stages and programs, RV32IM components and programs,
then Device I/O and the short games, then the recorded long games (a group
the page adds from the published recordings, right after the short games),
then the AI accelerator of § 6, with developer circuits last. Every component has an explicit
rank within its group; supporting parts precede complete devices/cores and
widths increase numerically. Python and JavaScript apply the same ordering,
including deterministic core/prediction tie breaks for program variants. The
visible menu retains these ranks rather than alphabetizing titles. RV32I programs
are shown once in functional (01–08), fault (09–16) and performance (17–22)
groups. Separate selectors choose single-cycle, baseline or advanced execution
and the advanced core's five prediction policies. Every policy/program pair is
registered; program URLs select their declared program/core configuration.

The **RV32IM programs / Recorded execution** group has programs 23–27:
all-eight-M arithmetic, dependencies with memory/branch recovery,
division/sign boundaries, Fibonacci fast doubling and Euclidean GCD.
Their `recorded-program` CTest label selects
only these short programs. They share the I program fixture's memory wiring
with an IM core and compare commits with the independent RV32IM instruction oracle.
They retain reset, arithmetic-wait, commit and halt history for the visualizer;
the core and its children remain selectable by build profile.

Simulator-history checks, representative-slice verification and standalone
width sweeps stay in CTest but are excluded from the menu: they do not build
a visible root during setup. Recorded width scenarios expose their declared
configuration, checkpoint rows and explorer fidelity controls.

Headless sweeps (`AdderWidthSweepTest`, `RV32IALUSweepTest`, `WordGateSweepTest`,
`RV32IPipelineControlSweepTest`, `MulDivGateLevelTest` and the 16/32-bit grid in
`ALUWidthContractTest`) declare no contract of their own. A sweep that the
catalog names as a contract owner (`AdderWidthSweepTest`, `WordGateSweepTest`)
must be in the registry's headless set, or it becomes a visualizer scenario.
The checks behind the recorded § 5.1.1 array scenarios and the § 6
scenarios (`ArrayMultiplierTest`, `ArrayMulDivUnitTest`, `MacCellTest`,
`RequantizerTest`, `SystolicArrayTest`, `MatrixUnitTest`) are in that set for
the same reason. Each contract
has exactly one logical owner, and `BuiltinComponentCatalogInventoryTest`
enforces that. For the word families, `contractOwner` and `equivalenceOwner`
in `src/modules/composite/WordDatapath.cpp` choose the catalog evidence: the
recorded `ALU<W>` and 16-bit adder scenarios group under
`ALUWidthContractTest`, so it owns those contracts, while
`ALUFidelityContractTest` (`ALU<8>`) and `AdderWidthSweepTest` (16/32-bit
adders) are named as behavioral equivalence evidence.

Visible multi-component fixtures may extend `SimulationTest` instead of
`ComponentScenarioTest`. Their `setupCircuit()` must only construct and wire
the circuit: the Python layout builder calls it without running simulation and
rejects processed events. A fixture that needs adaptive, precomputed
transactions can override `preparePrecomputedSimulation()` and return true
from `isSimulationPrecomputed()`. `VisualizerSession` calls that hook after
building the topology; the fixture's native `run()` should call the same hook
before checking results. Such a fixture can publish named timeline
checkpoints, but generated component example tables require a
`ComponentScenarioTest` and its declared actions.

The generated and compiled benchmark catalogs remain under §4.2 and the common
campaign runner. Their large executions are not automatically added to the
visualizer's precomputed scenario list. Fixed-program visualizer recording
clocks remain distinct from benchmark clock certification and performance data.

## Native and benchmark checks

```sh
ctest --preset release -N
~/build/reinventing-the-wheel/release/tests/SimulationTestRunner --list
ctest --preset release -L benchmark --output-on-failure -j1
ctest --preset release -R 'ScenarioCatalog|TestRegistryCoverage|WebTestRunner' -j1
```

The benchmark label includes workload generation, campaign orchestration,
compiled/middle-suite manifest validation, recovery, differential equivalence,
clock/execution checks, documentation and the compatibility ELF CLI. These are
bounded regression tests; full Embench and middle equivalence campaigns are
explicit runs through `tools/benchmarks/run.py` and the background campaign tools.
The structural datapath and representative slices are retained.

## Browser and WebAssembly checks

Standalone checks live in three folders by how they are run: `tests/cpp/`
(C++ programs built by CMake), `tests/checks/` (Python and JavaScript run by
CTest) and `tests/web/` (browser and WebAssembly checks).

`tests/web-tests.json` inventories every standalone browser/WASM test, its
arguments, prerequisites, timeout and suite membership. `tools/run-web-tests.py`
executes them serially and writes per-test logs and `results.json` into a new
directory. A check whose external fixture is named by `requires_env` (for
example `TickRecordingBrowserTest` and `CIRCUITSIM_TICK_RECORDING_FILE`) is
reported as skipped, not failed, when that variable is unset; the summary
counts skipped checks separately. The runner passes the selected artifact's example rows to browser
checks, preventing accidental validation against another build's examples.
GitHub Pages CI and cleanup browser validation use this runner.

```sh
python3 tools/run-web-tests.py --suite all --list
python3 tools/run-web-tests.py --suite smoke --browser-python /usr/bin/python3
python3 tools/run-web-tests.py --suite parity --build-dir ~/build/reinventing-the-wheel/release \
  --wasm-dir ~/build/reinventing-the-wheel/wasm
python3 tools/run-web-tests.py --test VisualizerScenarioBrowserTest \
  --wasm-dir ~/build/reinventing-the-wheel/wasm --browser-python /usr/bin/python3
```

`smoke` is the Pages CI selection, `cleanup` includes the focused cleanup checks,
and `browser`, `parity` and `all` expose complete inventories. `--test` can select
any registered check. Parity checks require the selected native
`VisualizerSessionProbe`; browser checks require Playwright and the packaged
site. The runner can serve that site or accept `--base-url`. It stops on failure
unless `--keep-going` is supplied. A timeout terminates the test process group.
No test installs dependencies or downloads/builds compiled benchmark workloads.

`WebTestRunnerTest` guards registration completeness and execution failure/timeout
handling. `VisualizerScenarioCatalogTest` checks visible topology, all program
configurations, names, aliases, classification and Python/JS parity. The matching
WASM and browser tests check the compiled registry and actual selection flow.
The Pages packaging preflight also requires a complete root layout for every
RV32I fixed-program configuration (176: three cores plus five
prediction policies, each with 22 programs). After adding program scenarios,
publish their layouts with `tools/refresh-all-layouts.py`.
The five dedicated IM fixtures have their own reviewed roots; static layout
checks and `RV32IMInspectionBrowserTest` cover their shared hierarchy,
recorded playback, pipeline alignment and instruction-memory text.
