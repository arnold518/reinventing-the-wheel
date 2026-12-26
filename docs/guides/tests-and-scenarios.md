# Running tests and scenarios

Read this guide before changing a component test, a visualizer scenario, or a
public example. The maintained inventory and suite boundaries are in the
[test organization reference](../reference/test-organization.md); the steps
for a new component are in [adding a component](adding-a-component.md).

## Find the existing coverage

Start with the component's contract ID and source. Search
`src/cases/TestRegistry.cpp` for its logical test, then read that test's
`ComponentTestSpec` and `ActionScenario` in `src/cases/`. The same registry
serves CTest, `create_test_by_name` in Python, and WebAssembly. The matching
name must appear in `tests/CMakeLists.txt` under `SIMULATION_TESTS`.

```sh
rg -n 'MyContract|MyTest' src/cases include/cases tests/cpp/suite tests/CMakeLists.txt
~/build/reinventing-the-wheel/release/tests/SimulationTestRunner --list
```

Use `ComponentScenarioTest` for named, repeatable input and expected-output
checkpoints. The runner builds every available fidelity and compares their
public outputs. A general `SimulationTest` may construct a multi-component
fixture, but only a component scenario with declared actions can generate the
site's example table. A test called an oracle or benchmark has its own
verification boundary; do not infer gate-level equivalence from it.

## Run the narrowest useful check

Build and test in parallel; no memory cap is needed (AGENTS.md has the measured
figures). Use the isolated build so the live Python extension is not overwritten.

```sh
cmake --preset release
cmake --build --preset release -j"$(nproc)"
~/build/reinventing-the-wheel/release/tests/SimulationTestRunner MyTest
ctest --preset release -R '^MyTest$' --output-on-failure -j1
ctest --preset release -j"$(nproc)" --output-on-failure
```

The direct runner is useful while editing one scenario. CTest also runs
standalone C++, Python and JavaScript checks from `tests/cpp/` and
`tests/checks/`. Use `ctest --preset release -N` to see the actual
configured inventory. Timing or exact-edge claims need timing tests; settled
scenario rows alone check final values. Long benchmark campaigns are explicit
`tools/benchmarks/run.py` runs; a passing bounded benchmark CTest does not
stand in for a full campaign.

`GateInputCacheTest` is native regression equipment for the primitive gate
execution cache and disabled-history value buffers. It checks four-state
gate outputs/delay histories in every timing profile, pin replacement and
wrong-width fallback, rewiring, immediate release of replaced pins, and history
epoch resets. It is a standalone CTest target, not a visualizer scenario.
Changing IO/gate class layout requires rebuilding the full native archive and
its consumers before running it; old objects cannot be used as cache controls.

### Compiler memory for generated delay tables

An optional configure flag, `-DCIRCUITSIM_SPLIT_DELAY_TABLES=ON`, compiles each
profile's canonical generated table as eight smaller units. It requires
Python and changes only build organization: whole initializer entries are
copied verbatim into the build directory, retaining the same public table
functions and values. The default native path remains available without the
flag. `tools/build-pages.sh` enables partitioning for WebAssembly.

`DelayTableChunksTest` checks deterministic, lossless partitioning and malformed
input rejection. `DelayTableSnapshot` exports every compiled table field for
native/WASM value comparison; it does not recompute timing from gates.
Regenerating the canonical `.generated.inc` files triggers repartitioning at
the next CMake build. The option is for hosts with little memory per compile
job; the default path builds in parallel here without it.

The Emscripten cache option `CIRCUITSIM_WASM_LINK_OPTIMIZATION` selects the
main browser module's final optimization level (`0`, `1`, `2`, `3`, `s`, or
`z`; default `3`). `tools/build-pages.sh` forwards the environment variable
of the same name. A local memory-constrained build may select `1` after the
final optimizer exceeds its headroom. This does not change component fidelity
or timing tables. Record the selected level with artifact hashes and rerun
WASM/native parity; throughput measurements describe that build configuration.

Set `CIRCUITSIM_EXAMPLES_ISOLATE=1` for a memory-constrained Pages build.
The same example generator then runs each requested test group in a fresh
Node process, checking every row and recorded pin as usual. A full build
regenerates all groups; a filtered build preserves only the explicitly
unselected prior exports. The destination bundle is replaced after every
selected group succeeds. `ExampleRowsIsolationTest` checks byte-identical
full/filtered output and failure preservation using a tiny engine adapter.

### Scripted device and game checks

`ComputerSystemTest` is the bounded integrated guest baseline: a tiny
bring-up ELF on the `games-machine` description. Its cached, DRAM,
`TwoBus`, `RegisteredBridge`, wide-time and unsigned-time variants cover the
other machines and configurations; `ComputerSystemLockstepTest` compares
repetition, quantum size, an expanded core and fully structural logic around
scalable native memory, and `ComputerSystemFaultTest` the traps. The system
parts have `SystemDescriptionTest`, `BusInterconnectTest` (gate-level and
compiled routers under random traffic), `LedPanelTest`,
`GuestHeaderContentTest` and the CTest-only `GuestHeaderTest` (committed
guest headers equal `system_header` output). `ComputerSystemTimingTest`
certifies each machine's clock.

The guest fixtures in `tests/fixtures/rv32im/games` are built by
`tools/rv32im/build-guests.py --compiler <riscv-none-elf-gcc>`, which also
writes `src/runtime/RecordedGuestFixtures.generated.inc` (the ELF bytes and
inputs embedded for WebAssembly). Rebuild the native and WASM targets after
regenerating. There are three kinds:

| Fixtures | Screen | Input | Run by |
| --- | --- | --- | --- |
| `bringup`, `bringup-leds` | 8 × 8 | One press at a fixed cycle | The machine scenarios `ComputerSystem*ScenarioTest` |
| `<game>-short` | 32 × 24 | One or two presses at fixed cycles | The game scenarios `Game*ScenarioTest` |
| `<game>-long` | 64 × 48 | A computer player's batches, one after each frame | `LongGameplayProbe` and the long-game campaign |

`GuestScenarioTest` (`src/cases/GuestScenarioTests.cpp`) builds
`system.computer` with the scenario's build profile, loads the fixture and
calls `runRecordedGuestOn` with wire history on: the same checked runner as
the batch probe, so every instruction, data access, device read, frame and
console byte is checked while the visualizer gets the full timeline. Its
checkpoints are `reset released`, `press …`/`release …` (when the device
samples the input), `console: …`, `frame N` and `halted`. The clock follows the active timing profile:
1000 ticks (`unit`) or 4.5 ns (`embedded`, `desktop`), the clock the SRAM
main memory is set up for and the clock certificate covers. The game scenarios
refuse Logic and Visual (with the core built from its stages a game's wire
history passed 3 GB natively, beyond a browser tab) and every whole computer
refuses Gate (its RAM is beyond the structural storage limit); `computer-system-structure` is the
program-free machine for switching profiles.

`system_experiment --guest NAME [--machine M] [--memory ...] [--fidelity ...]
[--period P] [--recording NEW.json]` runs one short fixture on any machine,
timing profile (`CIRCUITSIM_TIMING_PROFILE`) and period.
`tools/system/run-experiments.py` runs a set of them serially (`--machines
own` uses each fixture's own machine) and `tools/system/results-tables.py`
writes the result tables of § 5.6 and § 5.7 from the saved summaries.
`RecordedGuestProbe <guest> [ff|cached-ff|cached-dram] [max-cycles]
[quantum-events] [compact|expanded-core|structural] [width] [height]` exports
one checked run as JSON; `tools/rv32im/run-recorded.py` saves it with
provenance and resource evidence. `RecordedCircuitProbe <guest>
<new-output.json>` exports a short fixture's topology and PRESENT checkpoints
for the viewer's `?recording=URL` mode.

`RV32IMGameReferenceTest.py` compiles the same guest C for the host with
stand-in devices (`tests/fixtures/rv32im/games/reference-host.c`, driven by
`tools/rv32im/long_gameplay/reference.py`). For a short fixture
(`RV32IMRecorded_<fixture>_Test`) it runs the circuit through
`RecordedGuestProbe` and requires equal frames, console and report. For a
long fixture (`RV32IMReference_<game>-long_Test`, `--reference-only`) it
requires the computer player's predicted score, final state and rule
fingerprint. `RV32IMGameRulesTest` checks the rules on hand-made boards and
that `game_board` equals `game_cell`.

`RecordedCircuitTransportTest` covers the captured topology/state contract,
wide times, limits, mismatched frames and unsupported actions.
`RecordedCircuitBrowserTest` opens a packaged long-game playlist in the
original canvas and checks the retained pins and wires, display/input state,
inspector, abstraction toggle and timeline playback without a simulation
worker. Set `CIRCUITSIM_RECORDED_CIRCUIT_FILE` and
`CIRCUITSIM_RECORDED_CIRCUIT_URL` to check another capture. Run browser
checks serially under the host-memory guard.

### Long games: the background campaign

Each long fixture is a computer player's session
(`tools/rv32im/long_gameplay/plans.py`), frozen into the fixture by
`build-guests.py`: the player runs the real C rules through ctypes and stops
at its goal. `LongGameplayProbe FIXTURE NEW-DIR [--period P] [--fidelity F]
[--part-frames N] [--ticks] [--save-every CYCLES]` runs it through the checked
runner and writes the topology, one checkpoint per frame in parts, and the
result. `--save-every` also writes a machine save about every CYCLES cycles
to `saves/` ([machine state saves](../reference/machine-state-saves.md)), for
replays in the browser. Each run keeps `resume.bin`, a save with the results
so far, taken whenever a circuit part is written; `LongGameplayProbe FIXTURE
DIR --resume [same options]` continues an interrupted run from it.
`tools/rv32im/run-long-gameplays.py` runs all six serially in a background
user unit and publishes each finished game under
`site-docs/assets/system/long-games/<game>/` (playlist, parts, topology,
evidence):

```sh
cmake --build --preset release --target LongGameplayProbe -j1
python3 tools/rv32im/run-long-gameplays.py launch \
  --runner ~/build/reinventing-the-wheel/release/tests/LongGameplayProbe \
  --output runs/long-games            # compact, embedded, 4.5 ns
python3 tools/rv32im/run-long-gameplays.py status --output runs/long-games
```

`launch` first runs each fixture's host reference (frames, report and
button levels per frame) and checks it against the player's prediction. The
unit freezes the runner, Node executable, fixtures, references, layout and
packaging tools; later repository edits do not change a running campaign.
The timing profile and period are frozen with it (`--timing`, `--period`).
One game runs at a time under a memory cap (`--memory-mib`, default 1024; the
native address space is five sixths of it), no swap, 90% of one CPU and
nice 10. It waits below 1,536 MiB available and stops only owned work below
1,024 MiB. Completed games receive exact full-frame, report, input-log and
per-frame button-level checks and validated transport parts before atomic
publication. `--games pong-long,...` selects a subset; `--fidelity` and
`--ticks` publish under a separate `<preset>[-ticks]` folder (Visual:
`long-games/visual/`, listed in the viewer's menu). Published games store
their topology, scopes, parts, layout and build manifest gzip-compressed
(`.json.gz`); the viewer decompresses them, and `compress-published --output
DIR` converts games published before. The `smoke-long` fixture (Pong's first
two updates) checks the whole chain in minutes; it runs only when named,
e.g. `--games smoke-long --fidelity visual --publication runs/x`
(`--publication` keeps an equipment check out of the site). Visual runs at
about 100 cycles per second and peaked below 300 MiB on the smoke check;
use `--memory-mib 2048`.

Pass `--ticks` to record every signal-change timestamp instead of one state
per frame. It retains bounded compressed deltas and independent snapshots,
including memory bytes and register state; PRESENTs remain navigation
markers. Open its `ticks.json` rather than `playlist.json`.
`--trace-disk-gib` bounds the compressed trace bytes (default 12 GiB). The
native exporter links zlib.

`MachineStateResume_pong-short_Test` and `MachineStateResume_smoke-long_Test`
(`MachineStateProbe FIXTURE --save N --compare M [--fidelity visual]
[--out DIR]`) prove a save exact: an uninterrupted Visual run saves at
cycles N and M, a second run restores the save at N into a freshly built
machine and saves at M, and the two saves at M must be equal byte for byte;
the frames after N must also be equal. `--out` keeps the saves for size
measurements. `GameReplayScenarioTest` also runs `GameSessionProbe FIXTURE
SAVE`: a session stepped and viewed in pieces, and one that jumps back to its
save, must end byte-equal to a single run. Both take minutes (Visual runs at about 100 cycles per second).

`PublishedSavesTest` runs `GameSessionProbe` on one published save of Pong
from each long-game set (Compact and Visual). A change to any part the games
machine uses (a pin, a width, a delay table) makes the published saves no
longer fit; this check fails then, and the long games need re-recording. The
page falls back to the recorded frames (`saves=off`) when the simulator
refuses a save.

`TickRecordingTest` runs `SignalTraceProbe` and compares every tick against
retained histories, including wide time, X/Z, future pin publications, memory
writes/fills, registers, cancellation, small drain quanta and chunk rewind.
`TickRecordingBrowserTest` requires `CIRCUITSIM_TICK_RECORDING_FILE` and its
same-site `CIRCUITSIM_TICK_RECORDING_URL` query; serve that capture alongside
the simulator. Without the file, `tools/run-web-tests.py` reports the check
as skipped. It checks the full timeline, PRESENT equality, intermediate
stepping, inspectors, Play and rewind without loading WASM. The fixture must
be produced by the native exporter; no full game run is required for this check.

`launch --save-at-frames --replay-window W` (or `--save-every N`) publishes
each game's saves gzip-compressed under `<game>/saves/` with
`saves/index.json`; the playlist names the index. A Visual recording with
saves then opens in the simulator (the `game-replay` scenario, Visual only):
the frame bar restores frame saves and ▶ simulates on from the frame event by
event. `GameReplayBrowserTest` checks it on a recording named by
`CIRCUITSIM_GAME_RECORDING` (the replay window is no longer used by the
viewer).

Use `stop` with the same output to stop the owned unit, and `resume` to start
the frozen queue again after stopping or reboot. Verified completed games are
retained and checked before skipping. An interrupted game continues from its
last resume save in the same attempt (at most one circuit part is simulated
again); a campaign frozen before resume saves existed restarts the game.
Partial attempts remain available and are never labeled verified. Pressure retries
are bounded to three attempts; other game failures do not skip later games.
Live progress and logs are in `campaign.json` and `jobs/` under the output.
These long sessions can take days; a healthy launch is not a completed run.

### Accelerator checks (§ 6)

The chapter-6 tests carry the CTest label `accelerator` and run under the
`unit` profile:

```sh
ctest --preset release -L '^accelerator$' -j1 --output-on-failure
```

| Test | What it runs |
| --- | --- |
| `MacCellTest`, `RequantizerTest`, `SystolicArrayTest` | The arithmetic parts and the array, gates and compact against integer references (6.1, 6.2) |
| `MatrixUnitTest` | `MatrixUnit<N>` through its registers with a host memory on its DMA port (6.4) |
| `PipelinedBusTest` | The pipelined arbiter and whole programs on the plain and pipelined bus (§ 5.2.4; also labelled `system`) |
| `AcceleratorMachineTest` | The MLP, CNN and matrix-multiply programs on the machine; the longest of them (registry label `slow`) |
| `*ScenarioTest` (6) | The recorded scenarios of the **AI Accelerator** menu group |

The array multiplier and the array M unit belong to § 5.1.1:
`ArrayMultiplierTest`, `ArrayMulDivUnitTest` and their two scenario tests
carry the CTest label `rv32im`, and their scenarios are in the **RV32IM
multiply and divide** menu group. Their code and registry entries stay in
`src/cases/AcceleratorTests.cpp`, where they were first built, and are in
the same headless set.

The four checks above `PipelinedBusTest` are in the registry's headless set:
the catalog names them as evidence, which would otherwise make them
visualizer scenarios that `server.py` cannot place in a menu group. Five of
the scenarios are `ComponentScenarioTest`s with generated example tables; the
machine scenario is a program recording with checkpoints `reset released`,
`console: done` and `halted`, like the chapter-5 machines.

Each opens in the finest profile a browser handles: Gate for the three
arithmetic parts (`mac-cell`, `requantizer`, and `requantizer-pipelined`,
the two-stage form, one example per edge) and `systolic-array-2` (13,077 parts), Logic for
`matrix-unit-4` (79,030 parts, about 30 s and 1 GB in a browser; Gate
passes 1.5 GB natively), Compact for the machine (a finer unit over its
69,671 cycles passes 1.6 GB). `SystolicArray<N>` and `MatrixUnit<N>` have
floorplans in `visualizer-v2/device_layout.py` (the cell grid; commands
left, data path right). `tools/refresh-all-layouts.py` refreshes their saved
layouts with all others. Refreshing `matrix-unit-4` alone
(`recalculate_layouts.py --fill-missing matrix-unit-4 [--reflow-types …]`)
takes about 3 minutes and 1.1 GB. Run it from the repository root with the
build's backend first on `sys.path` (for example through `runpy`): a script
started inside `visualizer-v2/` imports the older `circuit_backend` module
kept in that folder, which can fail at import on scenarios it does not
know.
`VisualizerSessionProbe examples TEST ALIAS` prints the same row export
natively (without `--fidelity` it uses the catalog profile), which is a
quick check of a scenario's rows before a Pages build.

The guest programs are built by `tools/accelerator/build-guests.py` (GCC
`-O2`, into `tests/fixtures/accelerator/`). CMake embeds every `*.elf`
there in the build (`AcceleratorPrograms.generated.hpp`), so native,
Python and WebAssembly builds run the same bytes and no file is read at
run time; reconfigure (any build does) after rebuilding them. The § 6.6
campaign is
`tools/accelerator/run-campaign.py run`, one capped run at a time, and
`run-campaign.py table` checks and prints its tables.

### Float checks (§ 7)

The chapter-7 tests carry the CTest label `float`; the reference test also
has `reference`:

```sh
ctest --preset release -L '^float$' -j1 --output-on-failure
```

| Test | What it runs |
| --- | --- |
| `FloatReferenceTest` | The bit-exact reference (`include/fp/FloatReference.hpp`) against the host's FP32 operations in every rounding mode, binary128 for FMA and the exact dot product, and the eleven V100 probes of Fasi et al. (7.1, 7.8). Its own executable, compiled with `-frounding-math -fsignaling-nans -mfma` and linked with `libquadmath` |
| `LeadingZeroCounterTest` … `FloatConvertTest`, `DotProductUnitTest` | Each unit, gates and its compiled gate list, against the reference: special values crossed with each other, then random patterns and values near rounding boundaries (7.2–7.6, 7.8) |
| `FloatFmaPipelinedTest`, `FloatDivSqrtTest` | The clocked units through their edges: results, flags and `VALID_OUT`/`DONE` timing |
| `FloatExecuteUnitTest`, `TensorCoreTest` | The RV32F execute unit and the tensor core with compact children; the 2 × 2 × 2 core also at gate level |
| `RV32FInstructionOracleTest`, `RV32IMFCoreTest` | The F-extension oracle (`rv32f::step`) and the RV32IMF five-stage core against it, commit by commit (7.7) |
| `RV32IMFRandomProgramTest`, `RV32IMFDiscardTest`, `RV32IMFCompiledProgramTest` | Random programs, discarded and cancelled float instructions, and the compiled C programs of `tests/fixtures/rv32f` on the RV32IMF core, commit by commit (labels `float`, `rv32f`; 4, 1.5 and 4 minutes) |
| `RV32IMFGateLevelTest` | The hand-written and one random program and the discard cases on the core built from gates (label `slow`; 5 minutes, 0.7 GB) |
| `RV32IMMachineCoreProgramTest` | The RV32IM core as the machines build it (array multiplier, overlapped fetch): `imuldiv` and 8 random programs (label `rv32im`) |

The compiled programs are rebuilt with `python3 tools/rv32f/build-programs.py`
(the pinned xPack GCC 12.4.0 under `~/build/reinventing-the-wheel/toolchains`); it checks that each
program contains the instructions it exists for and regenerates
`src/cases/RV32FProgramImages.generated.inc`. The test harness
(`src/cases/RV32IMFTests.cpp`) runs any program on any core configuration
with memory that refuses requests and answers after random waits; a
`fast_fetch` program instead gets an instruction memory that accepts the
next fetch in the cycle an answer is taken (two in flight), which the
cancelled-divide case needs.
| `*ScenarioTest` (34) | The recorded scenarios of the **Floating point** menu group |

The unit tests are in the registry's headless set. `DotProductUnitTest` is
the longest (about 30 minutes; its gate-level sweep at K = 4), then
`FloatAdderTest` (3 minutes); the others take seconds to a minute and less
than 300 MB. `float_experiment` (`tools/float/FloatExperiment.cpp`) runs
§ 7.9's campaign: `--cost`, `--accuracy MNIST_DIR`, `--numerics` and
`--program NAME --core soft|hard`.

Each scenario opens in Gate except `float-execute-unit` (Logic: 53,724
parts), `tensor-core-4` (Compact: 212 parts; Gate would be 16
dot-product units of about 30,000 parts each) and `rv32imf-core` (Compact:
5,830 parts, the core's structure with each float unit as its compiled gate
list). The largest Gate scenario is `tensor-core-2` (103,545 parts since
its dot-product units have two stages; about 1.2 GB natively), about the
size of `matrix-unit-4` in Logic; the next are `float-register-file`
(44,045), `float-fma-pipelined-fp32` (36,791), `dot-product-pipelined-4`
(36,007) and `dot-product-4` (30,130).

`dot-product-pipelined-2`/`-4` and `requantizer-pipelined` run their plain
form's examples one per rising edge, with one `…-waiting` row in which the
next operands sit on the inputs before their edge and the output still
holds the previous result. `rv32imf-core` is recorded the way
`matrix-unit-4` is: building the scenario runs the core (compact children,
`overlapped_fetch=1`) on a nine-instruction float program against a memory
that answers in the next cycle, checks every commit against `rv32f::step`,
and keeps every input change as the scenario's steps; its checkpoints are
the float load-use stall, the waits for the FMA unit and the divider, each
commit, the store and the halt.
The units are built from word gates and named step parts (§ 7.2, "Word
gates and steps"); refilling a float scenario's saved layouts takes 4–133 s. The tensor-core scenarios set
`max_events_per_action` to 50 million.

`FloatWasmParityTest` (browser inventory, `parity` suite) loads every
**Floating point** scenario in the WebAssembly module and in the native
`VisualizerSessionProbe`, in the scenario's catalog profile, and requires
the same part names and pins in the same order, the same timeline,
checkpoints and example rows, and the same final state:

```sh
python3 tools/run-web-tests.py --test FloatWasmParityTest \
  --build-dir ~/build/reinventing-the-wheel/release --wasm-dir ~/build/reinventing-the-wheel/wasm
```

It is the check that catches a part-building call whose arguments GCC
and Clang evaluate in different orders (equal part lists, different
wiring behind the names); write each part-building call as its own
statement.

### GPU checks (Part III)

The GPU's reference model (`include/gpu`, contract in
`docs/reference/gpu-instruction-set.md`) has the CTest labels `gpu` and
`reference`:

```sh
ctest --preset release -L '^gpu$' -j1 --output-on-failure
```

| Test | What it runs |
| --- | --- |
| `GpuAssemblerTest` | Volta's FFMA word from Jia et al. 2018 encodes bit for bit; a program using every opcode, 200 random instructions per opcode and the reference page's examples survive encode → decode and disassemble → assemble unchanged; malformed text and words are rejected. Under a second |
| `GpuReferenceSimulatorTest` | The reference simulator: 45 single-instruction cases on 64 lanes of edge and random values against the host and the float reference; SAXPY with full control bits under the dependency check; if/else and a Collatz loop (`BRK`) at warp sizes 32 and 8; a shared-memory reduction with `BAR.SYNC`; a histogram with shared and global atomics; warp shuffles and ballot; local memory; the Volta-style binary (if/else and Collatz with `BSSY`/`BSYNC`, `BAR.SYNC` and `WARPSYNC` with shuffles, a deadlock reported); load sizes, register pairs, generic addresses, register-indexed constants and atomics in lane order; 16 error cases (each kind of dependency violation, bad memory accesses, the wrong binary's instructions, stack misuse, an endless loop). Under a second |
| `GpuKernelListTest` | The kernel list from its PTX (`tests/fixtures/gpu`): the PTX interpreter, the translated Pascal-style and Volta-style binaries on the reference simulator with the dependency check (GPU memory equal to the interpreter's byte for byte), and the `.cu` sources compiled for the host (one host thread per CUDA thread; floats within 1e-5). 28 launches of 18 kernels (campaign 3 added `matmul`, `gemm_lanes`, `transpose`, `chase` and `chase_shared`; `chase` and `chase_shared` have no host build, their words being 32-bit GPU addresses), 4,096 integer divisions in both binaries, and `wmma_gemm` (32 × 32, both binaries, 32-thread warps) against a host model of the tensor core's sums (`fp::voltaDotProduct` over k chunks of 4), bit for bit. About 2 s |

The PTX fixtures come from `clang-18`: after changing a kernel, regenerate
them with `tools/gpu/kernels/compile-ptx.sh tests/fixtures/gpu` and delete
the `.forms` files it writes beside them (the lists of PTX forms).
`tools/gpu/kernels/build-kernel.sh KERNEL.cu OUT_DIR BUILD_DIR` builds one
kernel to both binaries' assembly with `gpu_translate`.

The GPU hardware (stage 8, `include/modules/gpu`) is checked by registry
tests with the labels `simulation` and `gpu`:

| Test | What it runs |
| --- | --- |
| `GpuIntegerLaneTest` | The integer lane against `gpu::laneValue`: 60 random instructions per opcode (random modifiers, operands and predicates), gates and compact, then the same at Block |
| `GpuIntegerLaneScenarioTest` | The integer lane's recorded scenario (`contract` profile) |
| `GpuFloatLaneScenarioTest`, `GpuSlowUnitScenarioTest` | The FP32 lane's and the slow unit's recorded scenarios (`contract` profile; menu group GPU, aliases `gpu-lane-fp32`, `gpu-unit-slow`; the integer lane's is `gpu-lane-integer`) |
| `GpuFloatLaneTest` | The FP32 lane against `gpu::laneValue`: 400 random FADD, FMUL, FFMA, FSETP and FMNMX instructions (special values included), one issued every edge, each result exactly 4 edges later; gates, compact and Block |
| `GpuSlowUnitTest` | The slow unit against `gpu::laneValue`: 150 random FDIV, FSQRT, MUFU.RCP, MUFU.SQRT, I2F and F2I operations, one at a time (START, wait for DONE, TAKE frees the unit); gates, compact and Block |
| `GpuSimtCoreTest` | The core at (W 4, L 2, R 16), compact children and at Block, and at (W 8, L 4, R 32), compact children (the GPU tests' compact profile also runs the core's steps as single parts): seven translated kernels (SAXPY, Collatz, if/else, normalize, dense, convolution, stencil) warp by warp, the test bench as instruction and data memory (0–2 random waits); GPU memory and each warp's retirement sequence must equal the reference simulator's; after each retirement the core's warp state view (`GpuWarpStateView`) must hold the registers and predicates the reference wrote (the output line counts these checks) |
| `GpuSimtCoreGateLevelTest` | The same check on the gate-level W 4 core for SAXPY and Collatz with 10 threads; label `slow`, about 28 min, 1.3 GB |
| `GpuSimtCoreW32Test` | The same check on the (W 32, L 16, R 32) core, compact children, all seven kernels; label `slow`, about 29 min, 0.9 GB |
| `GpuSimtCoreScenarioTest` | The core's recorded scenario (`gpu-simt-core`, an if/else that splits one warp), replayed at Block; recorded on the compact core with every retirement checked against the reference simulator |
| `GpuSubPartitionTest` | The sub-partition at (N 4, W 4, L 2, R 16, 4 tags), compact children and at Block, and at (N 8, W 8, L 4, R 32, 16 tags), compact children. First the register rule (§ 8.5): a walk back from each data-port output finds no unit input except through registers (the walk is first shown to find the stage-8 core's unregistered `RETIRE`). Then the seven kernels in blocks of up to N × W threads and a `BAR.SYNC` program (`barrier_neighbour`), against a test memory that refuses requests at random and answers after 0–3 cycles out of order (a tag reused in flight fails); each warp's dispatch sequence (`DISPATCH_*`), GPU memory, and at the end of each block every thread's registers and predicates must equal the reference simulator's; about 41 min |
| `GpuSharedMemoryTest` | The shared memory at gates (W 4), compact (W 4, W 8; W 8 with 2 KB) and Block (W 8): random warp-wide requests (all threads in one bank, one word for all, random, and atomic requests of every operation, U32 and S32); every loaded word, every atomic's old word and every request's `CONFLICT_CYCLES` against a model of the banks and the one atomic unit; a misaligned address faults; about 150 s |
| `GpuL1Test` | The L1 with compact children (600 requests) and at Block (300): random global and local loads and stores of 1, 2 and 4 bytes over 2 KB, up to 16 in flight, random back-pressure, fills answered word by word after 0–5 cycles out of order; every load's answer must equal what memory held when the L1 took the request; about 150 s |
| `GpuSmTest` | The SM (one sub-partition, shared memory, L1) at (N 4, W 4) compact and Block, (N 8, W 8) compact: the seven kernels, `barrier_neighbour` and `block_sum` against a memory behind the L1 that refuses requests at random and answers out of order; the sub-partition test's checks; about 100 min under load |
| `GpuTensorTest` | The tensor unit alone (200 compact, 100 Block `HMMA` steps of random operands against `GpuTensorStep.hpp`'s rule) and `wmma_gemm` (32 × 32) on the 32-thread sub-partition (`gpu.sub-partition.n2.w32.l16.r32.t4`) with compact children against the reference simulator: dispatches per warp and GPU memory; then `wmma_gemm` and `block_sum` on the SM of that sub-partition (`gpu.sm.p1.n2.w32.l16.r32.t4.k1`, a 32-bank shared memory); label `slow` |
| `GpuSfuTest` | The special-function unit at gates (300), compact (3,000) and Block (600): `MUFU.EX2`, `LG2`, `RSQ` of special and random inputs with `-B` and `\|B\|` against `gpu::laneValue` (the rule of `GpuSpecialFunction.hpp`); DONE one edge after START, cleared by TAKE; about 4 min |
| `GpuFullSmTest` | The full SM (four sub-partitions, 2 KB shared memory) with compact children: stage 10's kernels in blocks of 256 threads, `histogram256` (shared and global atomics, the barrier across sub-partitions) and `matmul_tiled` (16 × 16 blocks); the sub-partition test's checks (a register last written by an atomic is not compared: its value depends on the order warps meet); label `slow`, `matmul_tiled` alone about 2 h |
| `GpuDeviceTest` | The register rule on the crossbar, L2, memory controller and command processor; then the GPU (`GpuDevice`) driven by a C++ host runtime through the command registers: `saxpy` (7 blocks over two SMs), `histogram256` (atomics from both SMs at the memory controllers), `block_sum` launched twice, `stencil5` (local memory, mapped by the crossbar); host memory after the last copy back must equal the same program on the reference simulator, and the warp instructions dispatched its count; label `slow`, about 28 min; `GPU_CORE_FILTER` names one program (the programs share a random generator, so one alone gets other inputs) |
| `GpuDeviceSizesTest` | Campaign 3's GPU sizes: the register rule on `gpu.crossbar.s4.k2`, `gpu.l2.u6` and the 1- and 4-SM command processors; `saxpy` then `stencil5` on `gpu.device.s1` and `.s4` (data preloaded through `GpuHost::preload`), GPU memory and warp instructions against the reference simulator; label `slow`, about 40 min |
| `GpuSmMemoryTest` | Memory 100 cycles away: `saxpy` and `conv3x3_relu` on the sub-partition alone and on the SM, `block_sum` on the SM; prints cycles, memory requests, fills and L1 hits; label `slow`, about 50 min |
| `GpuLatencyHidingTest` | Latency hiding on (8, 8, 4, 32) with 1, 4 and 16 tags: 64 threads of `saxpy`, `conv3x3_relu` and `collatz_steps` in blocks of 1, 2, 4 and 8 warps against a memory with a fixed latency; prints cycles; GPU memory checked against the reference in every run; label `slow`, about 2 h |

`gpu_experiment` (`tools/gpu/GpuExperiment.cpp`) runs campaign 3's GPU measurements (whole kernels on the GPU, load latency, warps against memory latency, the tensor unit against FP32 lanes, and per-unit clock certificates);
`tools/gpu/run-campaign3.py` runs them one at a time with a memory guard and tabulates § 8.8.

`GPU_CORE_FILTER=W:kernel` (for example `8:collatz_steps`) runs one kernel
at one warp size; a fault is named on the core's `FAULT_CAUSE` output. For
`GpuSubPartitionTest` and `GpuLatencyHidingTest` the filter is the kernel
name alone (`saxpy`, `barrier_neighbour`).

### Timing profiles

The native suite runs under the `unit` timing profile (the code default:
one tick per gate). Its scenarios and timing tests are written in `unit`
ticks — clock half periods, reset releases, exact edge times — so running
the whole suite with `CIRCUITSIM_TIMING_PROFILE=embedded` is not a valid
check: most of it then fails for that reason alone. Realistic profiles are
covered by tests that choose their own profile: `RV32IProfileSweepTest`
(every core on a sample of programs at its certified `embedded` and
`desktop` clock, oracle-checked), `RV32ITopologyTest` (the cache campaign's
memory systems at `embedded`), the per-profile table checks
(`PartDelayTablesComplete_embedded_Test`, `..._desktop_Test`, and for the
Block steps' tables `BlockStepDelaysCompleteTest`,
`BlockStepDelaysComplete_embedded_Test`, `..._desktop_Test`: about 16 min
and 1 GB each, label `slow`), and the
experiment and benchmark runners. A new test of timing under realistic
delays should set its profile itself and derive clocks from the analyzer's
certified period, not from tick constants.

`RV32IMTimingTest` separately certifies the new structural M-unit and IM-core
boundary under all three profiles. The new IM core's functional checks use a
fixed unit clock; they do not reuse the old I-core clock table. The scoped C
fixture can be rebuilt with
`python3 tools/rv32im/build-smoke.py --compiler /path/to/riscv-none-elf-gcc`.
Its compiler flags and artifacts are independent of the RV32I program path.
The phase 3 sweep checks are headless; `*ScenarioTest` aliases in
`src/cases/RV32IMPhase3Scenarios.cpp` retain smaller viewer examples and share
the same logical owners. See the [computer system reference](../reference/computer-system.md).
`RV32IMDeviceWasmParityTest` compares all 26 recorded component examples of
§ 5 (the array multiplier and array M unit of § 5.1.1 included) with the
native probe. `RV32IMDeviceBrowserTest` checks every public M/device/system
component page, mobile bounds and corresponding WASM checkpoint values. Run them through
`tools/run-web-tests.py --test NAME` against the chosen isolated artifacts;
neither check runs an integrated game or a live input session.
The component demos use descriptive roots and a shared structural inspection
profile. The browser check also verifies root/nested fidelity round trips,
saved `DUT` profile migration, caught explorer layout errors and visible
child bounds/overlaps. It always checks the existing `rv32i-core` as one
additional session; a scenario filter does not skip that core check.

Dedicated RV32IM programs **23–27** appear in the **RV32IM programs / Recorded
execution** group. The numbered URLs are `rv32im-program23` through
`rv32im-program27`; the first three retain their descriptive aliases
`rv32im-program-arithmetic`, `rv32im-program-dependencies` and
`rv32im-program-divide-edges`. Their registered tests are
`RV32IMArithmeticProgramTest`, `RV32IMDependenciesProgramTest` and
`RV32IMDivideEdgesProgramTest`, followed by `RV32IMFibonacciProgramTest`
and `RV32IMGcdProgramTest`. They use the shared program fixture with the
IM core, real memory endpoints and oracle-checked commits, retaining a
timeline for inspection. `setupCircuit()` builds topology only; recording
runs through `preparePrecomputedSimulation()` in both native and WASM.
The Fibonacci fixture uses fast doubling with MUL/DIVU; GCD uses Euclid's
loop with REMU/DIVU and a MUL quotient check. Both verify the output arrays
and actual retired M-operation counts. Run only these five for a small
program check:

```sh
ctest --preset release -j1 --output-on-failure -L '^recorded-program$'
```

The RV32IM component recordings separately cover the eight M encodings,
signed/unsigned arithmetic boundaries and pause/hold/take/cancel/reset
transitions. Their concise timelines complement the larger headless sweeps.
`RV32IMInspectionBrowserTest` is a bounded check of multiplier/divider group
scopes, execute groups and the dependency program's structural view and
rewind, plus the Fibonacci/GCD programs, pipeline alignment and rendered M
instruction text. `CIRCUITSIM_INSPECTION_FILTER` optionally selects those browser
sessions by alias regex; report a filtered run's session count separately.

For a bounded browser run, `CIRCUITSIM_BROWSER_SCENARIO_FILTER` selects
recorded sessions by scenario-alias regular expression. All 22 public pages
are still checked; report the selected session count separately. The default
runs every session. `CIRCUITSIM_DEVICE_SCENARIO_FILTER` similarly bounds the
Node device parity check, which still requires all 22 source example
markers and reports the selected count. `CIRCUITSIM_BROWSER_SCREENSHOTS` saves display/keyboard
previews (and the recording viewer's larger-screen views) to a chosen directory.

The visualizer scenarios are an exception: they also run under the
realistic profiles. Component scenarios mostly use settled checkpoints.
The RV32I program fixtures keep their `unit` times and, under another
profile, multiply every time by `rv32iFixtureTimeScale(core, unit_cycle)`,
the smallest whole factor that brings their cycle up to the certified clock
stored in `analysis::CERTIFIED_CORE_PERIODS` (`RV32IProfileSweepTest` checks
that table against `--period auto`). Fixed-time scenarios scale by gate
delays (`FullCircuitTest` by the slowest gate, `CacheTwoLevelScenarioTest`
by an inverter). To check them:
`CIRCUITSIM_TIMING_PROFILE=embedded ctest --preset release -R "/program-|FullCircuitTest|CacheTwoLevelScenarioTest|RV32IBaselinePipelineCoreTest"`
(179 tests). A changed certified clock means updating the stored table.

`MemoryInspectorIntegrationTest` uses compact CPU cores with structural
arbiter/cache circuits for memory observation parity. It captures plain JSON
expected states and releases the Python circuit before constructing the native
comparison. The registered shared-memory program scenarios separately check
their default structural cores. This keeps observation checks bounded without
changing the product profiles.

## Connect a scenario to the visualizer and site

The registry name identifies the test. `visualizer-v2/static/scenarios.json`
supplies its menu title, group, explicit numeric `order`, stable URL alias
and `fidelity`, the named profile the visualizer opens it in (every program
opens in `visual`). Layout tools build a scenario through
`server.scenario_topology`, under that profile, because saved layouts are
keyed by its fingerprint. `VisualizerSessionProbe` opens a scenario in the
same profile unless given `--fidelity`; `--fidelity test` keeps the test's own
build profile, which `tools/run-web-tests.py` selects for its WebAssembly
parity checks (`CIRCUITSIM_PROBE_DEFAULT_FIDELITY=test`), matching the
bridge before a page chooses a preset.
Its group array defines the overall component sequence. Give components
consecutive ranks starting at zero within each group; fixed RV32I programs
use their program number.
Python and JavaScript sort from this metadata, and the final browser menu
preserves that order. Check the visible selector as well as backend parity.
A saved layout in
`visualizer-v2/layout.json` may depend on root IDs, child names, the selected
profile and the scenario alias; refresh affected layouts with the
[layout guide](automatic-layout-refresh.md). Do not silently rename a saved
identity without checking its users.

The browser only exposes registry entries marked visualizable. Contract
evidence attaches metadata to many component tests automatically; a standalone
scenario may need an explicit kind and visualizable entry in `TestRegistry.cpp`.
Check its descriptor and run `VisualizerScenarioCatalogTest` after adding or
renaming an alias.

Public component examples use a marker such as
`<!-- simulator-examples: my-scenario MyTest -->`. The build generates its
rows from the test's checkpoints; never hand-edit those rows. Keep the page's
C++ example as an independently understandable behavioral reference, then
check it against the scenario when that page has a compilation check.

For a Markdown-only site change, run `python3 -m mkdocs build --strict` when
the generated example bundle is available. Catalog/order-only changes may
reuse an existing engine/example package: copy the changed catalog and option
builder into its simulator directory, build the site strictly and check the
actual browser selector. They require no engine compilation or new circuit
recordings. For scenario behavior, other browser behavior, WASM or
generated-example changes, build the full package with
`tools/build-pages.sh`, then run the relevant registered browser check.
`tests/web-tests.json` is the inventory; `tools/run-web-tests.py --suite all
--list` shows choices. The focused runner form is:

```sh
python3 tools/run-web-tests.py --test VisualizerScenarioBrowserTest \
  --wasm-dir ~/build/reinventing-the-wheel/wasm --browser-python /usr/bin/python3
```

Report which native, site and browser checks actually ran. A native pass does
not verify the published WebAssembly page.

### Wide-time and recorded-game web checks

`SimulationTimeWasmTest` executes the portable C++ time checks, then compares
exact large-tick playback with the native facade. `SimulationTimeBindingsTest`
checks the Python session's matching decimal-string transport. Their private
verification scenario is not added to the product menu.

For explicit portable verification, build the extra equipment serially:

```sh
cmake --build ~/build/reinventing-the-wheel/wasm --target circuitsim_verification circuitsim_recorded_guest circuitsim_delay_snapshot -j1
```

`RecordedGuestWasmParityTest` compares the same ten ELF/input runs with native
results, excluding host elapsed times. `RecordedGameViewerBrowserTest` checks
real captured pixels, exact time labels, unknown-bit rendering, empty records,
mobile bounds, superseded worker/file callbacks and a real bring-up run in its worker. The web runner checks for
the native RecordedGuestProbe and portable verifier when selected. These checks
are registered and pending execution in the milestone worktree.

For a completed native campaign, `CIRCUITSIM_NATIVE_GUEST_RECORDINGS` may point
to a directory containing `<guest>/baseline/recording.json` and `evidence.json`
from `run-recorded.py`. The parity check verifies the complete native source map,
native binary, fixture manifest, recording bytes, frame hashes and baseline
configuration before reusing each native result. A mismatch fails the check.
Without this variable the check executes all native guests before loading WASM.

`CIRCUITSIM_LARGE_NATIVE_RECORDING` may point to a `run-recorded.py` bring-up
directory created with `--width 97 --height 65`. The parity driver compares
that odd-width compiled run too; without the variable it captures the native
case before loading WASM. `CIRCUITSIM_WASM_GUEST_RECORDINGS` optionally saves
each successfully compared WASM record and hash receipt to a fresh directory.
Existing exports are never overwritten. This retains timing/capture data for
the acceptance report without another simulated game run.

### Width components

The component references in `site-docs/alu/2.1.md` through `2.6.md` specify
the Chapter 2 components, recorded mostly at 8 bits; the primary `ALU<W>`
recording is 16-bit. `site-docs/rv32i/4.3/alu.md` specifies `RV32IALU` and its
six parts. `DocumentationExamplesTest` checks the Chapter 2 examples and page
structure. `RV32IBuildingBlocksDocumentationTest` checks the RV32I ALU and the
other 4.3 references, including pin schemas and exact C++ reference replay.
`RV32ISingleCycleDocumentationTest` reads the 4.3 references before the stage
examples that call them. These checks use the existing native probe and
do not require a core or game campaign.

### Every component page

`DocumentationStyleTest` applies the page rules of
[adding a component](adding-a-component.md#7-write-the-public-component-page)
to the whole site: no Unicode or `^(` math outside LaTeX, the template
headings of every component section (one "C++ example", "Structural
implementation" and "Behavioral implementation"), every page's C++ examples
compiled together with `-Wall -Wextra -Werror`, and every
`cpp-example-rows` comment replayed against its scenario's exported rows.
Pass the native probe and the compiler as for `DocumentationExamplesTest`;
without the probe the replay is skipped. It reads only small scenarios, so it
runs in under a minute.

`DocumentationPartFactsTest` rebuilds each entry of
`tools/timing/part-facts.generated.json` at gate level and requires the same
counts. The largest entry is the RV32IM core (about 250 MB); run it alone
under a memory cap like other heavy tests. After changing a structural
circuit, regenerate its entry with `documentation_part_facts --write`.

Headless sweep tests use `circuit::test::SettledSweep` and `FidelitySweep`
(`include/harness/SettledSweep.hpp`). `FidelitySweep` builds the strict
gate-level form and, when the family has one, the behavioral form; every
vector runs on both and their outputs must match exactly. Expected values come
from an independent integer reference in the test, never from production value
functions. `requireSoundUnknown` checks a single X or Z input: an output bit may
be pessimistically `X`, but never a known value that the unknown bit could
change. `AdderWidthSweepTest` sweeps both adders at 8/16/32 bits (every carry
span at every start position, patterns, 1,024 random vectors and every
single-unknown input bit); `RV32IALUSweepTest` sweeps `RV32IALU`; and
`ALUWidthContractTest` adds a boundary grid and random vectors at 16/32 bits,
which reach every 16/32-bit sub-unit through the gate-level ALU. `WordGateSweepTest`
also checks per-bit output timing of the compact word gates against their gates
by sampling the output wire every tick in every timing profile (sample the
wire, not the pin: a basic part sets its pin at evaluation). Each new or
changed width needs such a sweep against an independent reference; a handful of
recorded example rows is not enough. Keep sweeps out of the scenarios that site
markers name, so published tables do not change.

`WidthComponentsTest` covers `ALU<W>` and both adders at 8/16/32 bits, mux/register-file geometries, narrow transport/pixel helpers
and iterative M units at 4/8/16 bits. Recorded 32-bit M checks remain separate.
The same registered semantic test can run through `circuitsim_verification.js`.
`VisualizerScenarioWasmParityTest` compares the complete topology, examples,
states and rewind of the `alu` recording with native. `GuestDisplayGeometryTest` compiles the actual
guest drawing library for host reference IO at 64x48, 320x200 and odd/padded
row strides. This host test is distinct from compiled CPU execution.

### Parameterized devices and visual observations

`SynchronousFifoTest` checks depths 1–7 at widths 8/32 and compares
structural/compact results. `FramebufferDisplayTest` exercises larger and
non-power-of-two geometry, byte addressing, capacity and padding boundaries.
`RV32IMLargerDisplayTest` executes CPU stores and PRESENT beyond the original
4 KiB video range at 128×96 and 97×65, with independent frame checks.
`DeviceInspectorTest` verifies recorded pixel/input history, rewind and
read-only observation. `VisualizerDeviceViewTest` checks four-state keys and
RGB332 conversion, including 320×200 and padded-stride frames.
The structural 16-bit FIFO is covered by `WidthComponentsTest`.

The existing device browser/parity checks also compare observer JSON and
exercise device-view toggling and inspector previews. Run native and WASM
checks serially; browser tests must use a freshly packaged site. These
procedures do not imply that the pending milestone acceptance has passed.

`RV32IMDeviceBrowserTest` also inspects each distinct functional device scope
in the twelve Device I/O sessions, checks root group names and the menu order,
and rejects missing/out-of-bounds/overlapping child placements and explorer
errors. Its filter still selects sessions by alias. With screenshots enabled,
`*-hierarchy.png` records the circuit overview after nested-scope inspection.

`DelayRuleTest` rejects an explicit part selection when no parts were compared;
zero comparisons cannot establish a pass. Diagnostic `--report`/`--floors`
outputs describe measured conservatism and do not replace the normal test's
safety and floor checks. `DelayRuleSelectionTest` covers unmatched selection.
A run over every part skips the parts in `FULL_RUN_SKIPPED`, which need too
much memory on this host: `accelerator.systolic-array.16` (2.6 GB and 17
minutes alone) and the `device.matrix-unit.*` devices (no delay table, so
nothing is compared, but their gates alone take 1.6 GB at 4 wide). Run the
array by naming it, under a memory cap and with nothing else heavy running,
after changing it or its 2 × 2 source table.

### Named fidelity presets

Normal native/WASM scenario loads accept `fidelity=scenario|gate|logic|visual|compact`
independently of timing. Manual overrides are isolated by preset and marked
custom. `FidelityPresetsTest` checks capacity boundaries, structural CPU and
compact visual devices, strict failures and per-file export budgets.
`VisualizerFidelityProfileTest` checks native/JS identities, cache isolation
and custom overrides; `VisualizerTimingProfileBrowserTest` also covers preset
URLs, timing independence and responsive selector placement.
`FidelityPresetWasmParityTest` uses the generic native probe
(`--fidelity PRESET`) to compare actual trees, profile identity and indexed
states for all four register presets and four visual device scenarios.

Long visual game recordings use schema 2 parts of at most 16 checkpoints with
a shared chunked topology. `RecordedCircuitTransportTest` covers both formats;
the browser checks a native capture. Preparing fixtures or launching a queue
is not evidence that its full native games passed.

`VisualizerProfileLayoutsTest` covers dynamic layout completion for newly
selected child structures, compatible placement reuse and preservation of
manual/unrelated saved entries. `DeviceSystemFidelityBrowserTest` switches
Logic/Visual/Compact on the actual device-system scenario,
checks repaired geometry and saved placements, and verifies readable strict
Gate rejection/recovery. A named preset may be unavailable for a contract;
that is distinct from a missing layout for a supported build.
