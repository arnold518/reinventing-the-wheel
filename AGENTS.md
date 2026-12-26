# Working in CircuitSim

This file is the working rule set for coding agents. Before changing code or
documentation, read [the current status](docs/STATUS.md), the
[internal documentation index](docs/README.md), and the relevant public pages
under `site-docs/`. Check current source and tests before relying on an older
plan or report. Read the open record for a topic before continuing its work.

## Project Overview

CircuitSim is a digital logic circuit simulator: an event-driven engine in C++20, a browser visualizer (native Python backend or serverless WebAssembly), and a documentation site. It simulates circuits at gate level with propagation delays and builds complex parts from simpler ones (composite pattern).

What exists today, by site chapter (`site-docs/index.md` has the full table):

- **Basic** (chapter 1): the engine, delays, gates, word gates, wiring, constants, muxes, decoders and the clock.
- **ALU<W>** (chapter 2): 8/16/32-bit structural ALUs with 29 operations and flags, built from parallel-prefix addition, logic, shift, compare and flag units. Ripple-carry and parallel-prefix adders are separate components. The RV32I cores use their own 32-bit `RV32IALU` (chapter 4.3).
- **Memories** (chapter 3): flip-flop, SRAM, DRAM, ROM and NOR-flash devices, each with detailed structural storage and a scalable behavioral form of the same native device; controllers; a common request/response endpoint; and caches.
- **RV32I** (chapter 4): building blocks, a single-cycle core, a baseline five-stage pipeline (stall only) and an advanced pipeline (forwarding, load-use hazards, branch prediction, memory waits), memory systems with caches, plus an instruction oracle, benchmark and verification equipment.
- **Computer system** (chapter 5): an RV32IM core (multiply and divide units), buses and bridges, a memory subsystem, register-table devices (console, timer, buttons, display, LED panel) and a `ComputerSystem` built from a JSON description that also generates the guest C header. Small C games run on it.
- **AI accelerator** (chapter 6, roadmap Part I): int8 multiply-add cells and a requantizer on an array multiplier, a weight-stationary systolic array, a copy engine, and a TPU-style matrix unit that is a chapter-5 bus device driven from C, running small MNIST networks.
- **Floating point** (chapter 7, Part II): a bit-exact integer reference (`include/fp`), FP16/FP32 units from gates (add, multiply, fused multiply-add, compare, convert, divide, square root), RISC-V's F extension in the five-stage RV32IM core (`include/modules/rv32f`), and Volta's 4 × 4 × 4 tensor core.
- **GPU** (chapter 8, Part III stages 7–12): CUDA kernels compiled by `clang` to PTX and translated (`gpu_translate`) into a Volta-shaped 128-bit instruction set, with a PTX interpreter and a reference simulator as referees (`include/gpu`, `tools/gpu`). Hardware: integer, FP32 and slow lane units; the SIMT core with branch reconvergence; a sub-partition of several warps; shared memory and L1; the full SM with atomics, the special-function unit and a tensor unit; and `GpuDevice` (command processor, two SMs, crossbar, L2 slices, memory controllers) running whole CUDA programs from a C++ host. Sizes are parameters and kept small enough to simulate.

The plan for chapters 6–8 and what remains (Part III stages 13–14: per-thread program counters, then graphics) is the [GPU and AI accelerator roadmap](docs/records/2026-11-09-gpu-and-ai-accelerator-roadmap.md); `docs/STATUS.md` lists what each stage left unbuilt.

## Architectural Rule: Lower-Level First

This project prioritizes learning hardware by building lower-level structures before hiding them behind behavioral code.

- Implement gates, slices, and composite components first whenever feasible.
- Add behavioral modules only when the equivalent lower-level implementation would be too large, too slow, or too visually noisy to use everywhere.
- A behavioral module must be treated as an abstraction of an existing lower-level component or representative lower-level slice, not as the original source of truth.
- Before adding a product-facing behavioral module, add tests for the lower-level implementation and equivalence tests proving the behavioral module matches the same external contract.
- If a full lower-level implementation is impractical, build a representative slice first, such as a 1-bit ALU cell, 4-bit ALU slice, one register cell, one register word, or tiny memory array.
- Temporary functional or behavioral code may be used as a reference oracle or bring-up tool, but it must be clearly named and must not replace the lower-level design path.

## Build System

Build and test in parallel, with no memory cap. Measured 2026-12-24 (24 threads,
60 GB): a clean Release build takes under two minutes, and one compiler process
needs up to 1.7 GB. On a host with less than about 2 GB per thread, lower `-j`.

```bash
cmake --preset release          # also: debug; the wasm preset is used by build-pages.sh
cmake --build --preset release
ctest --preset release -j"$(nproc)"

# One scenario
~/build/reinventing-the-wheel/release/circuitsim check FullAdderTest
~/build/reinventing-the-wheel/release/circuitsim list
```

- Every build lives in `~/build/reinventing-the-wheel/<preset>` (`release`, `debug`, `wasm`), outside the project, and can be deleted and rebuilt. Never build inside the project.
- Raw results of runs and checks go to `runs/` in the project (gitignored). Copy results worth keeping into a committed file; do not delete `runs/` as scratch.
- Measurements are experiments: definitions and committed results in `experiments/`, run by `tools/experiments/run.py`. See `docs/reference/experiments.md`.
- `tools/case-baseline.py` records what every registry entry does and compares it with `tests/fixtures/case-baseline.json`. Use it to show that a reorganization changed no behavior.
- The presets do not deploy the Python module; put the build directory on `PYTHONPATH` to use it. Without `CIRCUITSIM_DEPLOY_PYTHON=OFF`, a build copies `circuit_backend*.so` into `visualizer-v2/`.
- The published site (docs plus WebAssembly simulator) is built by `tools/build-pages.sh` into `~/build/reinventing-the-wheel/wasm/site` (one compile job unless `CIRCUITSIM_BUILD_JOBS` is set); browser and parity checks run through `tools/run-web-tests.py` (inventory in `tests/web-tests.json`).
- Pushing `alpha` deploys the site (`.github/workflows/github-pages.yml`).

## Code Architecture

### Engine

- `include/basic`: a pin or wire holds one four-state (0, 1, X, Z) value of 1 to 64 bits, packed in two words (`PackedLogic`). `Pin<W>` and `Wire<W>` are typed handles on `PinBase`/`WireBase` for a width fixed at compile time; any width from 1 to 64 works. Which widths a component family offers is that family's contract choice.
- `include/simulator`: a priority queue ordered by time, then wire updates before component evaluations, then scheduling order. Wire and pin history is recorded for time scrubbing and can be disabled for headless runs.
- Each pin has an external wire (parent scope) and an internal wire (child scope). A component input cannot be wired directly to its own output; a zero-delay `Rewire` bridges it.

### Components

```
Component
  └─ IOComponent        (pins; composites implement buildInternals())
      └─ BasicComponent (delay; leaves implement evaluate())
```

- Create components with `Component::create<T>()`, `createWithContext`, or a `ComponentBuilder`; never `std::make_shared`, or pins and internals are not built.
- `ComponentBuilder` templates live in `ComponentBuilder.tpp`; include it in `.cpp` files, not headers.
- Wire structural circuits with `circuit::detail::StructuralWiring` (`include/components/StructuralNetBuilder.hpp`): call `connect(source, sink)` and then `finish()`.

### Fidelity selection (`include/components/selection`)

- A `ComponentFamily` is one public contract: an ID, pins, a structural factory and a behavioral factory. There is at most one implementation of each kind.
- Parents ask for a family, not a class: `builder.add(circuit::families::alu(16), "ALU")`.
- One `BuildProfile` (ordered rules, last match wins) chooses structural or behavioral per path; a parent may require one child fidelity when its contract needs it. A `BuildManifest` records what was built. See `docs/reference/unified-component-profiles.md`.
- Behavioral classes are usually named `...Behavioral`; their headers are private, under `src/modules`.
- A behavioral rule has one owner. Larger behavioral implementations call the smaller component's function (for example `rv32i::alu_value::result`) instead of restating it. The instruction oracle in `src/rv32i` is deliberately independent.
- A behavioral part runs on the delays proven on its gate-level form: a `PartDelays` table per input-output pair, generated by `part_delay_tables` and given to the part by the catalog. See `docs/reference/circuit-timing-analyzer.md`. After changing a structural circuit, regenerate the tables.
- Large units (float units, GPU lanes and cores) are written as named steps (`step()`, selector `block.step`). The `block` preset is `logic` plus every named step built as one part running its compiled gate list. Steps take stored delay tables (`ProvenStepDelays.*`, written and checked with `--write-steps`/`--verify-steps`), not proofs at load; regenerate them after changing a step's gates.
- Memory contracts are named `memory.<technology>.<what>.<width>`; registers and state bits are `storage.*`. Retired contract IDs are rejected; current profiles use exact IDs.
- Contract IDs are stored in saved profiles and layouts. The owner requires complete replacement of retired IDs, with repository callers/layouts migrated. `RegisterFile32x32` and `RV32IALU` are approved fixed-width architectural exceptions. See `docs/records/2026-10-22-general-component-retirement.md` and `docs/records/2026-10-22-alu-exposure-review.md`.

### Tests and scenarios

- Before changing a test or scenario, read [running tests and scenarios](docs/guides/tests-and-scenarios.md). Keep that guide current when test or scenario procedures change.
- Three libraries, each using only those before it (`tests/checks/LayerTest.py`): `circuit_core` (engine, components, reference models), `circuit_cases` (`workloads`, `harness`, `runtime`, `cases`, `visualizer`), `circuit_tests` (`tests/cpp/suite`). Nothing outside `tests/` includes a test header.
- `cases/*.json` is the one list of cases (tests and visualizer scenarios); CTest, the Python binding, WebAssembly and `scenarios.json` are generated from it by `tools/cases.py`. `src/cases/CaseRegistry.cpp` only says how to build each one. See `docs/reference/cases.md`.
- Component tests run every available fidelity and compare them. Program tests compare cores against the instruction oracle.
- See `docs/reference/test-organization.md` and `docs/reference/benchmark-system.md`.

### Visualizer

- `visualizer-v2/`: `server.py` (native backend and layout computation) and `static/` (canvas app). The same UI runs without a server through `src/wasm/WasmBindings.cpp` and `VisualizerSession`.
- `visualizer-v2/static/scenarios.json` (generated: edit `cases/*.json`, then run `tools/cases.py menu`) defines menu titles, groups and the fidelity profile each scenario opens in (`gate`, `logic`, `visual`, `block` or `compact`; there is no scenario-defined profile in the visualizer); `layout.json` holds saved layouts keyed by type, by profile fingerprint and by scenario root, so a scenario's layouts belong to its chosen profile.

## Documentation and automatic recording

Maintain documentation as part of the work, without waiting for a separate
request. Keep each change and its documentation independently reviewable.

- `site-docs/` is the public MkDocs source. Describe the implemented behavior
  of components and the visualizer there. Component pages cover IO pin names,
  directions and widths, behavior, internal structure, examples, edge cases and
  tests. Update the relevant page in the same change as a public contract or
  behavior change. Rewrite outdated descriptions instead of appending project
  history to a current reference page. Example tables come from recorded
  scenarios through `<!-- simulator-examples: SCENARIO TEST -->` markers; never
  type their generated rows by hand.
- `docs/README.md` indexes internal documentation. Put procedures and guided
  explanations in `docs/guides/`; put maintained contracts, architecture,
  interfaces, and test or benchmark specifications in `docs/reference/`.
  Review a guide's steps and a reference's claims against current source when
  related behavior changes. State the code version on a guide that deliberately
  explains a specific revision. Put dated work evidence in `docs/records/`,
  and finished historical plans and reports in `docs/archive/`. Index archived
  material in `docs/archive/README.md`; preserve its original claims as dated
  evidence rather than presenting them as current behavior. Keep only the
  index, living status, and changelog at the root of `docs/`.
- `docs/STATUS.md` is the one living project-wide status. Keep a concise view
  of what exists, what is in progress and what remains open. Rewrite it when
  those facts change, and link every open topic record under "In progress".
  Move history to the changelog or a topic record instead of accumulating it
  here. Mark unverified claims and validation gaps explicitly.
- `docs/CHANGELOG.md` records each meaningful completed code, site or
  documentation change, newest first, in the same change. State what changed
  and why, the checks actually run, their limits, and important decisions or
  deliberate omissions. Do not add the entry's own commit hash; Git history
  supplies it. Do not reconstruct old changes from memory.
- `docs/records/YYYY-MM-DD-topic.md` holds one substantive topic: a design,
  implementation, audit, validation run or investigation. Start or reuse its
  record automatically when work begins; a multi-day topic stays in one file.
  Include the start date, `open` or `closed` status, and code state. Keep a short
  current `Summary` at the top. Add dated sections for evidence, decisions,
  changes and verification; earlier dated sections are append-only. Correct an
  earlier assessment in a new section that says what it replaces. Close the
  record when the topic is finished and freeze it; follow-up work gets a new
  linked record. Copy key results into the tracked file instead of relying on
  ignored output in `runs/`. See [the record template](docs/records/README.md).
- For a substantive change, update its record as work proceeds, then update
  `STATUS.md` and `CHANGELOG.md` before finishing. For an audit or unfinished
  investigation, update the record and status; add a changelog entry when the
  repository itself changes meaningfully. A spelling or formatting correction
  only needs its affected page. Record failed or unrun checks accurately.
- After site changes, run the strict MkDocs build or `tools/build-pages.sh` as
  appropriate. The latter packages the WebAssembly simulator and generated
  example rows; use `tools/run-web-tests.py` for browser or WASM changes. Do
  not claim the published site was checked from a Markdown-only inspection.

## Adding New Components

Before creating or changing a component, read and follow
[the adding a component guide](docs/guides/adding-a-component.md). It covers
the current structural, behavioral, scenario-test, delay-table and public
documentation path. The older walkthrough is in
`docs/archive/complete-circuit-workflow.md`.

## File Organization

```
include/
  basic/          Pin, Wire, LogicValue
  components/     Component hierarchy, builders, selection/ (families, catalog, profiles)
  modules/
    basic/        Gates, muxes, decoders, latches, flip-flop, clock
    composite/    Width-parameterized adders, ALUs and iterative arithmetic
    memory/       Storage cells, devices, controllers, endpoints
    storage/      Register<W> and ClockedStateBit: state with no address
    rv32i/        Building blocks, stages, cores
    rv32im/       Multiply/divide units and the RV32IM core (chapter 5)
    device/       Register tables, device bus and devices (chapter 5)
    accelerator/  MAC cell, systolic array, matrix unit (chapter 6)
    float/        FP16/FP32 units and the tensor core (chapter 7)
    rv32f/        The F extension in the five-stage core (chapter 7)
    gpu/          Lanes, SIMT core, sub-partition, SM, memory path, GpuDevice (chapter 8)
    utility/      Rewire, bit adapters, constants
  rv32i/          Instruction decoder, oracle, ELF loader (reference model)
  rv32im/, rv32f/ Reference models of the M and F instructions
  fp/             Bit-exact floating-point reference
  gpu/            GPU instruction set, assembler, reference simulator, PTX interpreter and translator
  system/         Buses, bridge, memory subsystem, JSON system description, ComputerSystem
  runtime/        Recorded and accelerator guest programs
  analysis/       Timing analysis, workloads, experiments
  simulator/      Event, Simulator, SimulationTest
  visualizer/     VisualizerSession and inspectors
  catalog/        The built-in component catalog
  workloads/      Programs and inputs: RV32I programs, benchmarks, accelerator layers
  harness/        Drivers and test benches that cases and experiments share
  cases/          Scenario classes and the registry
src/              Mirrors include/, plus bindings/ (pybind11), wasm/, cli/ (the `circuitsim` program)
tests/            cpp/ (C++ test programs; cpp/suite: cases without a circuit on screen), checks/ (Python and JavaScript run by CTest),
                  web/ (browser and WebAssembly checks listed in web-tests.json), fixtures/
cases/            The one list of cases (tests and scenarios), one JSON file per area
tools/            Experiment runner (experiments/), site build, delay tables (timing/), guest programs and kernels per
                  chapter (rv32im/, system/, accelerator/, float/, gpu/), benchmarks,
                  validation and layout scripts
experiments/      Experiment definitions (experiment.json) and results (results.jsonl)
visualizer-v2/    Browser visualizer
site-docs/        Public documentation source
docs/             Internal index, status and changelog; guides/, reference/,
                  records/ and archive/
```

## Memory Management

- `std::shared_ptr` for ownership; `std::weak_ptr` for back-references (pin to component, wire to component, component to parent).
- Never store raw pointers to components, pins or wires.

## Known Limitations

- No clock-domain modelling; everything runs in one global time.
- Structural (gate-level) cores simulate at tens of cycles per second; behavioral cores at thousands. Large workloads need the behavioral forms.
- Detailed memory devices are limited to 4,096 cells; larger memories select the native device's behavioral implementation.
- No VCD or waveform export.
- GPU hardware is built at reduced sizes (for example 4-thread SMs in `GpuDevice`); an SM of four 32-thread sub-partitions and the tensor unit at gate level exceed this host's memory.
- The WebAssembly simulator needs about 2 GB for any `logic` or `compact` build.

The current plan is the [GPU and AI accelerator roadmap](docs/records/2026-11-09-gpu-and-ai-accelerator-roadmap.md).
The former three-year gate-to-GPU plan is preserved as
[historical context](docs/archive/gate-level-to-gpu-three-year-roadmap.md). It
is not an inventory of implemented features or a replacement for the
lower-level-first rule above.
