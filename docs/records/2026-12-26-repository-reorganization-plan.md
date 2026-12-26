# Repository reorganization: one case model for tests, scenarios and experiments

Started: 2026-12-26. Status: open. Code state: `alpha` at `7199125`, plus the
uncommitted layout refresh of 2026-12-24.

## Summary

Approved by the owner on 2026-12-26; phases 0 and 1 are in progress on branch
`reorganize`. A test, a
visualizer scenario and an experiment all run the same thing (a circuit with an
input and an expected result), but the project describes, runs and stores them
in separate ways. The plan makes that thing a **case**, defined once, which can
be *checked*, *watched* or *measured*. Experiments become named lists of cases
with one runner, one result format and one place for results. Builds move out
of the project. Six phases follow, each leaving a working project. The hardware
modules under `modules/` stay where they are.

## 2026-12-26 — Findings

Found by reading the source and by comparing the registry, CTest, menu and
include lists by program.

### Scenarios today

A scenario is a C++ class derived from `SimulationTest`. It is compiled into
the main library, registered in `src/tests/TestRegistry.cpp`, and used three
ways:

| Use | Through |
| --- | --- |
| Pass/fail check | CTest, `SimulationTestRunner NAME` |
| Visualizer | `createTestByName`, in the native backend and in WebAssembly |
| Example tables on the site | `simulator-examples` and `simulator-program` markers |

So scenarios are handled through tests. All 578 registry entries are CTest
tests; 257 of them are in the visualizer menu and 216 feed site tables.

### Problems

1. **The same work is described more than once.** Fixed program 20 is a
   registry entry for each core and predictor, and is also
   `rv32i_experiment --program 20`, with another driver and another output. An
   experiment cannot be opened in the visualizer, and a scenario's cycle count
   never reaches a result table.
2. **One entry is listed by hand in up to four places:** the C++ registry
   (with name sets that decide its kind and visibility),
   `tests/CMakeLists.txt` (1,210 lines), `scenarios.json`, and the catalog's
   evidence strings.
3. **Product code depends on test code.** `src/tests` is part of
   `SimulatorLib`. `analysis`, `runtime`, `visualizer`, the bindings and the
   WebAssembly build include `tests/` headers; `gpu_experiment` drives the GPU
   through functions in `src/tests/GpuTests.cpp`.
4. **At least six separate ways to drive a program:** `runRV32IExperiment`,
   the lockstep program tests, `runRecordedGuest`, `runAcceleratorGuest`,
   `GpuHost`, and the GPU tests' sub-partition and SM functions. Some
   differences are real (what they check against); progress, limits, timing and
   output are not.
5. **Eleven Python runners (2,174 lines)** each have their own output layout,
   skipping of finished runs and provenance. The common `RunRecord` type exists
   but only the RV32I, memory and engine tools use it. System, accelerator,
   float and GPU tools print their own JSON by hand.
6. **Builds and results are mixed.** 113 files name `build/…`,
   `build-cleanup`, `build-accel` or `build-milestone` inside the project. Raw
   results are written there too, and those of every campaign are missing from
   this checkout.
7. **Many published numbers are typed or copied by hand.** Only § 5.6, § 5.7
   and § 8.8 fill their result tables from result files.
8. **Results are not always reproducible from what was recorded.** The
   accelerator and cache runners record neither revision nor program hash. The
   seed of § 4.8's 64-iteration `irregular` row was not found in the records
   searched (see the next section).
9. **Mid-run saves cover only some machines.** SRAM, DRAM, ROM and NOR-flash
   endpoints and many compact parts do not declare their state, and saving
   refuses such a machine. Only the long-game runner resumes from a save.
10. **`docs/CHANGELOG.md` holds a block of about 2,840 lines twice** (offset
    2,843 lines; 14 date headings repeat).
11. **Leftovers:** `tools/engine-performance` (21 files) names a
    `build-milestone` archive that is not here; ten tools have no reference
    from code, tests or guides; `visualizer/` is the superseded Pygame viewer.

### What is sound and stays

- The engine, component families, fidelity profiles and `modules/<family>/`.
- Declared actions and expectations (`ActionScenario`).
- The independent reference models.
- Existing names: saved layouts, page URLs and site markers depend on them.

One layering fault there: `components/` and `modules/` include each other,
because the built-in catalog, which lists every module, is in
`components/selection`.

### Measurements made the same day

Run from `~/build/reinventing-the-wheel-capcheck` (binaries of 2026-12-24), for
the [remeasurement plan](2026-11-30-remeasurement-plan.md):

- Same cycles as published: `cnn-n8-sram` 86,722 and `cnn-n16-sram` 69,175
  (§ 6.6); RV32IMF `fdivsqrt` 245,480 (§ 7.9); `calls` C-ID write-through
  26,321 and `pointer-chase` D-ID write buffer 79,289 (§ 4.8, `embedded`);
  Pong on SRAM 13,453 and DRAM 51,198 (§ 5.7); `matmul0` 12,744, `saxpy` with
  8 warps at latency 300 4,458, and `wmma` n = 16 at latency 1 2,664 (§ 8.8).
- § 4.8, `unit`: all 154 fixed-program cases and 28 of 35 longer branch
  cases match. The seven `irregular` cases differ with the default seed 1
  (486 / 1,529 / 752 / 612 / 628 / 614 / 614). Whether the published row used
  another seed or the generator changed is not known.

## 2026-12-26 — Proposed design

### One case, three uses

A **case** is defined once and has:

| Field | Example |
| --- | --- |
| ID | the current registry name |
| Target | a component contract with parameters, or a system description |
| Workload | declared pin actions, a program, or a GPU kernel with its data |
| Configuration | fidelity, timing profile, clock period, seed |
| Check | expected outputs, instruction oracle, reference simulator or host result |
| Presentation | menu title and group, default fidelity, or not shown |

| Use | Was called | History | Result |
| --- | --- | --- | --- |
| Check | test | off | pass or fail |
| Watch | scenario | on | visualizer view and example rows |
| Measure | experiment | off | run record |

Every measured run also performs the case's check, as today. Checks against
different references stay different; the unified part is the case, the limits,
the progress report, saves and the run record.

An **experiment** is a question and a list of cases, for example "§ 6.6: does
the matrix unit help?". It replaces the word campaign.

Not everything becomes a case. Python, JavaScript, browser and
timing-analysis tests stay ordinary tests. Measurements without a simulated
circuit (MNIST accuracy, rounding error, gate counts, certified clocks) are
**probes**: they join an experiment and write the same record, but cannot be watched.

### Layout

```text
include/, src/
  basic, simulator, components, modules, system, analysis,
  rv32i, rv32im, rv32f, fp, gpu        unchanged
  catalog/      the built-in component catalog (from components/selection)
  workloads/    programs, generated workloads, guest images, GPU kernels
  harness/      drivers, limits, progress, saves, run records
  cases/        case definitions by chapter, and the only registry
  visualizer, bindings, wasm           use cases/, never tests/
tests/          checks only: cpp/, checks/, web/, fixtures/
experiments/    one folder per experiment
  6.6-matrix-unit/
    experiment.json  question, cases, parameters, seed, site page
    results.jsonl    committed records
guests/         sources and build scripts of guest programs and GPU kernels
tools/          experiments/ (one runner), docs/, layouts/, timing/
runs/           raw output, ignored by Git
```

Three libraries: `circuit_core`, `circuit_cases` (uses core) and
`circuit_tests` (uses both). A check fails if core or cases include `tests/`.

### One program and one runner

- `circuitsim list | check | measure | probe` replaces `SimulationTestRunner`,
  the five `*_experiment` programs and the memory benchmark programs. CTest
  gets its cases from `circuitsim list`, so CMake no longer names them.
- `tools/experiments/run.py list | run | status | resume | compare | publish
  EXPERIMENT` replaces the eleven runners. It writes:

```text
runs/6.6-matrix-unit/2026-12-26-7199125/
  run.json          revision, uncommitted changes, program hash, host, settings
  bin/              the exact program used
  cases/NAME/       result.json, log.txt, resume.bin when supported
```

- A result is written to a temporary file and then renamed, so a stopped run
  never looks finished. `resume` keeps finished cases and refuses a different
  program hash.
- `compare` checks new records against the committed ones; `publish` copies
  records into `experiments/` and fills the marked tables of the page.
- Cases run in parallel up to a memory budget; experiments that report host speed
  run alone.

### Builds

`CMakePresets.json` with `release`, `debug` and `wasm`, each in
`~/build/reinventing-the-wheel/<preset>`. No script or page names a build folder
in the project; tools take the preset. This follows the owner's shared rules.

## 2026-12-26 — Proposed phases

Each phase is its own branch and commits, moves before it rewrites, and ends
with the same checks: the native suite, the strict site build, the browser
checks, and a comparison with the phase-0 baseline.

| Phase | Work | Done when |
| --- | --- | --- |
| 0. Baseline | Commit the pending layout work. Record for every registry entry its checkpoints and cycles, and the example rows | The baseline repeats exactly on a second run |
| 1. Builds and leftovers | Presets; remove in-project build paths; `runs/`; repair the changelog; remove approved leftovers | No file names an in-project build folder except dated records |
| 2. Layers | Split the libraries; move the catalog; move drivers and workloads out of `src/tests` | Core and cases include nothing from `tests/`; baseline unchanged |
| 3. Cases | Introduce the case type; convert by family: components, RV32I programs, systems, accelerator, float, GPU. Generate the CTest list and the menu from it | One definition per case; the four hand lists are gone; names, layouts and URLs unchanged |
| 4. Experiments | `circuitsim`, the runner and the record; convert § 6.6 first, then §§ 8.8, 5.7, 7.9, 4.8, 3.8, 8.3–8.6 and the long games. Import published numbers, marked as published | Every published table comes from `results.jsonl`; old runners deleted |
| 5. Resume | Declare state for SRAM, DRAM and the remaining compact parts; mid-run saves in the shared harness | A stopped § 6.6 run resumes with the same cycles and outputs as an uninterrupted one |
| 6. Remeasure and document | Run what the remeasurement plan still needs, on the new runner; rewrite `AGENTS.md`, the guides and references; shorten `STATUS.md` | Remeasurement plan closed; guides match the commands |

Phases 0 to 4 are the reorganization. Phase 5 is separate engineering and can
wait. New measurements wait for phase 4, so nothing is rerun twice.

### Risks

- **Saved layouts and page addresses** use scenario names and contract IDs, so
  neither is renamed. The layout checks run in every phase.
- **Library order and event order.** Moving code must not change results; the
  baseline comparison is exact, not approximate.
- **WebAssembly size and memory.** The browser build contains today's test
  classes; its size is compared before and after phases 2 and 3.
- **WebAssembly:** the compiler is installed in `~/.local/share/emsdk` but not
  on the path; the build script must find it.
- **Published numbers** are imported as they are. A difference found later is
  recorded, never overwritten silently.

### Decisions for the owner

1. Approve the case, experiment and probe model and the layout above.
2. Delete `visualizer/` (Pygame) and `tools/engine-performance`? Proposed: yes;
   Git keeps them, and the engine records keep their conclusions. Tests that
   refer to the Pygame folder are adjusted in the same change.
3. Commit the pending layout refresh first, as its own commit. Proposed: yes.

## 2026-12-26 — Owner's decisions

- The model is approved, with the names **case** (one run) and **experiment**
  (a question and its list of cases). The text above uses these names.
- `visualizer/` and `tools/engine-performance` are deleted.
- The pending layout refresh is committed first, by itself (`45ea95d`).
- Phases 0 and 1 are started. Work is on branch `reorganize`; nothing is pushed.
- Later the same day the owner asked that, once phases 0 and 1 are done, all
  experiments are run again and stored in the agreed format. The runner and
  the result format of phase 4 are therefore built before phases 2 and 3.

## 2026-12-26 — Order changed: all phases before any experiment

This replaces the order in "Owner's decisions" above. The owner decided that
phases 2 to 5 are finished first and that the experiments run once, afterwards,
on the finished code. No experiment had been started. The runner and the ten
definitions in `experiments/` (3,345 cases) written so far are drafts that
phase 4 completes.

## 2026-12-26 — Memory exhaustion during the phase-1 checks

At 07:23 the host ran out of memory (60 GB): the native suite with 12 jobs, the
baseline recording with 14 and the browser checks ran together.
`SettlingBoundTest` held 27.3 GB and six delay-table checks 23.6 GB. The kernel
killed the former and systemd then ended the editor's whole process group, with
every job in it. The suite had 562 of 721 tests passed and none failed; the
recording kept its 573 finished entries.

A second attempt under a 40 GB limit lost five tests to that limit: a complete
delay-table check reaches 15 to more than 23 GB, and `DelayRuleTest` more than
14 GB. Six tests now share the CTest resource lock `large_memory` and run one at
a time. Long jobs run in their own systemd user unit with a memory limit, not
inside the editor's process group.

## 2026-12-26 — Phases 0 and 1: what was done and checked

Done:

- `tests/cpp/CaseBaseline.cpp` and `tools/case-baseline.py` record what every
  registry entry does (checkpoints, cycles, printed text without host times) and
  compare two recordings.
- `CMakePresets.json` gives `release`, `debug` and `wasm` in
  `~/build/reinventing-the-wheel/<preset>`; scripts, guides, pages and the
  workflow use them. Raw output goes to `runs/`.
- `visualizer/` (Pygame) and `tools/engine-performance/` are deleted, and the
  duplicated changelog sections removed.
- A first runner, `tools/experiments/run.py`, and definitions in `experiments/`.

Checked:

- Native suite: 711 of 721 tests passed. Seven large timing-table checks were
  killed by the memory limit given to the run, without a verdict
  (`PartDelayTablesComplete_embedded_Test`, `_desktop_Test`,
  `BlockStepDelaysCompleteTest`, `BlockStepDelaysComplete_desktop_Test`,
  `DelayRuleTest`, `DelayRuleStrictSettlingTest`, `SettlingBoundTest`), and three
  tests have no result. None reported a failure.
- All 53 browser and WebAssembly checks passed; the WebAssembly and strict MkDocs
  build passed and the generated example rows were identical to the ones before.

Not finished: a host restart at 18:42 ended the repeated runs of the large checks
and removed both baseline recordings, which were kept in `/tmp`. The programs of
the original code are kept, so the recording is made again from them and compared
with the finished code after phase 5, together with a complete native run.
Results of long jobs are kept in `runs/` from here on.

## 2026-12-26 — Phases 2 to 5: what was built

- **Layers.** `circuit_core`, `circuit_cases` and `circuit_tests`; nothing outside
  `tests/` includes a test header (`tests/checks/LayerTest.py`).
- **Cases.** `cases/*.json` defines all 578 cases once. CTest, the Python binding,
  WebAssembly and `scenarios.json` are generated from it by `tools/cases.py`.
- **Program and runner.** `circuitsim list | check | measure` replaces the test
  runner and the separate experiment programs. `tools/experiments/run.py` runs
  the 11 experiments (3,363 cases) in `experiments/`; the old runners are deleted.
- **Pages.** Every measured table of §§ 3.8, 4.8, 5.6, 5.7, 6.6, 7.9 and 8.3–8.8 is
  enclosed in `<!-- results: EXPERIMENT/TABLE -->` and made by
  `experiments/*/tables.py` from the committed records. `publish` fills them and
  `ExperimentRunnerTest` checks them. Fed with the numbers published before,
  the new code gives exactly the published tables of §§ 5.6, 5.7 and 4.8 (except
  the clock and memory-system tables, for which no old records exist here).
- **Saving and resuming.** A long measurement writes its machine every five minutes
  and when it is stopped, and continues with the same cycles, events and
  outputs (`MeasurementResumeTest`).

Different from the design above:

- `runtime/` stays a folder of its own instead of joining `harness/`; guest sources
  stay under `tools/`, next to the scripts that build them.
- There is no `probe` command: accuracy, rounding error, gate counts and clocks
  are options of `measure` and ordinary cases of their experiment.
- The certified clocks of the machines come from the timing tests
  `ComputerSystemTimingTest` and `AcceleratorMachineTimingTest`, which stay
  separate programs that the runner starts.
- Published numbers were not imported. The owner asked for a full rerun, so the
  pages keep the old numbers inside the markers until new records replace them;
  the page diff is then the comparison.
- The hardware-float core (RV32IMF) cannot be saved: its stages have parts
  without declared state, and the program refuses `--save` for it.
- Host seconds are no longer in the generated tables, because they depend on what
  else the host was doing.
- The work was done for a while in a second worktree; at the owner's request
  there is one project folder again.
