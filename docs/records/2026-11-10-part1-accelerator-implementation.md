# Part I implementation: the AI accelerator

Started: 2026-11-10. Status: open. Code state: `alpha` at `1ee0600` plus
uncommitted work (this record's and another session's SRAM main-memory work).
Plan: [GPU and AI accelerator roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md), Part I.

## Summary

Part I is built, tested and measured. Stages 1–4 (multipliers, MAC cell,
requantizer, systolic array, `MatrixUnit<N>`, the pipelined bus as
options), the MNIST programs, the § 6 site chapter and campaign 1 are done;
the Part I tests and scenarios pass. Campaign 1: all 20 runs halt with the
reference outputs; the DRAM runs use a 64 ms row retention (memory
parameter `retention_ticks`), because the `unit` profile's 1 ms is shorter
than the matrix-multiply program and its DRAM has no refresh. Owner
constraint: earlier chapters' tests are neither changed nor run yet, so
the bus speed-up and the core's array multiplier are **options, default
off**; switching them to the default comes with updating the chapter 3–5
tests. On 2026-11-11 the § 6 pages and the seven scenarios were brought to
the component-page and scenario rules (example tables, embedded
simulators, saved layouts, catalog checks), and the WebAssembly module
was rebuilt with them: rows, scenarios and browser loads match native.
The scenarios open in the finest profile a browser handles (the matrix
unit in Logic), the array and the unit have floorplans, and the unit's
internal blocks are documented. On 2026-11-12, at the owner's request, the
two chapter-2/5 build-order faults found here were fixed. On 2026-11-13
the full CTest suite passed, after the delay tables were regenerated,
`DelayRuleTest` and `SettlingBoundTest` were made to skip the largest
chapter-6 parts in their all-parts runs, and the device status-block
layouts were renamed.

Remaining:

1. Owner decisions: make the pipelined bus and array multiplier the
   default (updates chapter 3–5 tests, results and recordings); whether
   the `unit` profile's DRAM should get a longer retention or a refresh
   schedule by default.
2. Clock certificate of the accelerator machines; two-deep router; the
   full Pages build (`tools/build-pages.sh`, all example rows) before
   publishing; commit.

## 2026-11-10 — Built

- `ArrayMultiplier<W>` (`arithmetic.array-multiplier.W`, W = 4–32): AND
  partial products, Baugh-Wooley signs, Dadda tree, prefix adders
  (`src/modules/composite/ArrayMultiplier.cpp`, `MultiplierTree.hpp`).
- `ArrayMulDivUnit<W>` (`arithmetic.array-mul-div.W`): multiply in 2 edges,
  divide iterative; RV32IM core parameter `multiplier=array`.
- `MacCell`, `Requantizer`, `SystolicArray<N>` (N = 2–16, weight-stationary)
  (`src/modules/accelerator/MatrixParts.cpp`). Compact array and requantizer
  are host models (known-value domain, X × known 0 = 0 kept exact); array
  timing composed from the gate-level 2 × 2 array.
- `MatrixUnit<N>` (`device.matrix-unit.N`, N = 4/8/16): register table
  (`MATRIX`), 4-deep command queue, sequencer, copy engine (DMA master, 3-level
  gather/scatter), shift/matmul/activate engines, banked FF buffers, bias,
  lanes (`src/modules/accelerator/MatrixUnit.cpp`; registers added to
  `DeviceRegisters.cpp`).
- Pipelined bus options: bus `"pipelined": true` → router `pipelined=1`
  (accept at answer edge), arbiter `pipelined=1` (same-cycle answer, accept at
  completion; also memory subsystem `pipelined=1`), core
  `overlapped_fetch=1` (next fetch in the take cycle from FETCH_NEXT_PC).
  Default gate construction order kept unchanged.
- Machines `systems/accelerator-machine.json`, `-cpu.json`; runner
  `src/runtime/AcceleratorGuest.cpp`; tool `accelerator_experiment`.
- MNIST: `tools/accelerator/model.py` (numpy). Full 10k test set: MLP
  96.87 % float / 96.79 % int8; CNN (stride-2 convs instead of pooling, so
  the copy engine's uniform patch steps suffice) 97.39 % / 97.34 %.
  Guests: `tools/accelerator/guest/*`, 14 ELFs in `tests/fixtures/accelerator/`.
- Tests: `src/tests/Accelerator*.cpp` (registry and CTest list updated);
  site pages `site-docs/accelerator/index.md`, `6.1`–`6.4` (drafts; 6.5, 6.6
  and nav not written); two diagrams.

## 2026-11-10 — Checks run

All in `build-accel` (separate folder), one job at a time under a memory cap:

- Passed: `ArrayMultiplierTest`, `ArrayMulDivUnitTest`, `MacCellTest`,
  `RequantizerTest`, `SystolicArrayTest`, `MatrixUnitTest` (dense layers and a
  convolution at N = 4/8/16 compact; one layer on the gate-level N = 4 unit,
  110 cycles on both forms; error cases).
- **The timings above were measured on an unoptimized build** (the folder was
  configured without a build type). It was reconfigured as Release `-O1` and
  a full rebuild was started; speeds must be remeasured.
- Not run: the unknown-padding array check (new), `PipelinedBusTest`,
  `AcceleratorMachineTest`, the scenarios, `TestRegistryCoverageTest`, the
  strict MkDocs build, WASM/browser checks. No earlier-chapter test was run.

## 2026-11-10 — Optimized build; tests and fixes

`build-accel` reconfigured as the other builds are (Release, `-O1 -g0`,
hot engine files `-O2`); full rebuild. The compact machine then runs about
300–470 cycles/s (the chapter-5 games machine on the unoptimized build had
also run at about 55 cycles/s; the earlier speed numbers are void).

Changes after the first runs:

- Compact `SystolicArray<N>` and `Requantizer` are now single host models
  (the composition of 256 compiled cells and 16 compiled requantizers ran
  about 24 cycles/s at N = 16); the compact 16 × 16 array test went from
  about 11 s to 0.1 s.
- Pipelined arbiter: two gates named like the response buffers
  (`I_RESPONSE`, `D_RESPONSE`) collided and crashed the build; renamed.
- Test fixes, not hardware: the bus harness recorded a same-cycle answer
  before its request, read write answers' (unknown) data, and read never
  written memory; the padding check read one edge too early; the device
  harness's 400-cycle register-access limit was shorter than a long LOAD.
- Recorded scenarios now carry their component test's logical ID; the
  catalog inventory lists the new types.
- Programs run two images with the unit and one on the CPU alone
  (simulation time); `AcceleratorMachineTest` runs `matmul-n16` only (N = 4
  and 8 are in the campaign, which checks the same outputs).

Checks run on the optimized build (each passed): `SystolicArrayTest` (with
the unknown-padding case on gates and compact), the six recorded scenarios
(`ArrayMultiplierWidth4`, `MacCell`, `Requantizer`, `SystolicArrayWidth2`,
`MatrixUnit`, `AcceleratorMachine`; the machine scenario: 69,671 cycles),
`PipelinedBusTest`, `TestRegistryCoverageTest`,
`BuiltinComponentCatalogInventoryTest` (a whole-catalog check; no
earlier-chapter test was run), strict MkDocs build (`mkdocs.preview.yml`).

`PipelinedBusTest` results (every answer checked against a host memory):

| Memory subsystem traffic | Plain | Pipelined |
| --- | ---: | ---: |
| FF, both ports, 128 accesses | 256 cycles | 128 |
| SRAM, fetch port, 64 reads | 192 | 129 |
| SRAM, both ports, 128 accesses | 384 | 257 |
| `demo-cpu` (iterative multiplier, SRAM) | 54,455 | 47,809 (same 7,230 instructions) |
| `demo-n4` | 69,671 | 60,184 (same 10,147 instructions) |

Parts (`accelerator_experiment --parts`; gates include storage built of
gates): `ArrayMultiplier<8/16/32>` 605 / 2,049 / 7,160 gates, 1,672 /
2,242 / 2,704 ps in `embedded`; iterative `Multiplier<8/16/32>` 1,334 /
2,585 / 5,168 gates; `Requantizer` 5,365 gates, 4,082 ps; `MacCell` 2,184;
`SystolicArray<2/4/8>` 9,580 / 40,008 / 163,408.

`AcceleratorMachineTest` (optimized build) passed: every program halted
cleanly, status 0, outputs equal to the host references, no setup violations
(default bus and iterative multiplier unless named):

| Program | Cycles | Instructions |
| --- | ---: | ---: |
| `demo-n4` | 69,671 | 10,147 |
| `matmul-n16` | 853,252 | 170,799 |
| `mlp-n16` (two images and the batch) | 377,043 | 20,486 |
| `cnn-n16` (two images) | 109,656 | 7,997 |
| `demo-cpu`, array multiplier | 36,599 | 7,230 (54,455 cycles with the iterative one) |

## 2026-11-10 — Campaign 1

`tools/accelerator/run-campaign.py run` (one run at a time, each under a
1.6 GB memory cap), then `run-campaign.py table`. Every configuration uses
compact fidelity, the `unit` timing profile and a 1000-tick clock; all but
the two `-plain` runs use the array multiplier and the pipelined bus.

19 of 20 runs halted cleanly with status 0, no setup violation and the
reference outputs. The 20th, `matmul-n16-dram`, hung (next section).

Timed sections (cycles; matrix multiply: sum of the three layers; MLP and
CNN: one image):

| Workload | CPU alone | 4 × 4 | 8 × 8 | 16 × 16 | FF, 16 × 16 | DRAM, 16 × 16 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Matrix multiply | 2,851,206 | 71,167 | 29,984 | 26,614 | 18,428 | hung |
| MLP | 1,636,072 | 462,490 | 137,032 | 117,321 | 89,462 | 208,728 |
| CNN | 2,643,442 | 106,281 | 49,697 | 46,111 | 32,571 | 91,456 |

- Speedup at 16 × 16 (SRAM): matrix multiply 107×, MLP 13.9×, CNN 57×.
- 4 → 8 gains 2.1–3.4×; 8 → 16 gains 8–17 %.
- Array, shift and activate engines busy 4–17 % of each layer (table in
  § 6.6): the copy engine (one request in flight, byte stores) dominates.
- MLP batch of two (16 × 16, SRAM): 119,354 cycles against 117,321 for one
  image: weight loading dominates at batch 1.
- Chapter-5 bus and iterative multiplier (`-plain`): CPU-alone layers take
  2.1× the cycles (same 729,492 instructions); the 16 × 16 unit's 8–21 %
  more.

Per-run cycles, instructions, commands and host time are in § 6.6.

## 2026-11-10 — `matmul-n16-dram` hang

The run stopped retiring instructions at cycle 1,761,280 with 170,649
instructions retired; the cycle counter ran on for two more hours until
the run was stopped. The SRAM and FF runs of the same program retire
170,809 and 170,919 (a slower memory means fewer polling loops; the DRAM
runs of the networks retire about 100 fewer than SRAM), so the hang lies
in the program's last few dozen instructions, after the unit's last
command: the output copy, the report writes, `put("done")` and the halt.

Steps taken:

- The runner now stops a run in which no instruction retires for
  `stall_cycles` cycles (default 1,000,000; `accelerator_experiment
  --stall-cycles`) and lists the handshake pins of the machine's top three
  levels.
- `PipelinedBusTest` now also drives the memory subsystem with DRAM, and
  with requesters that refuse answers in a random third of cycles (6,000
  accesses per run), plain and pipelined. All
  pass: the memory subsystem's arbiter and the DRAM controller are not
  the cause in isolation.
- The run is repeated with `--stall-cycles 20000` to get the pin listing.

## 2026-11-10 — Cause of the `matmul-n16-dram` hang: DRAM retention

Replaces the open question of the previous section. The repeated run
stopped at the 20,000-cycle stall limit: no instruction after cycle
1,758,436 (170,649 retired, as before). The pin listing showed the core's
commit signal, program counters and every bus request **unknown (X)**,
not a handshake waiting for an answer.

Cause: the `unit` timing profile gives DRAM 2-word rows, no refresh
(`dram_refresh_interval` 0, so the memory subsystem sets no refresh
interval) and an endpoint retention of 10⁹ ticks, 1,000,000 cycles at
the 1000-tick clock. A row not opened for that long reads X (documented
DRAM behavior). The program's last code (printing `done`, the halt) is
first fetched about 1.76 million cycles after loading, reads X, and the
core goes X. MLP and CNN on DRAM end before 1,000,000 cycles.

Confirmation (`demo-cpu`, DRAM, array multiplier): at period 50,000
(retention 20,000 cycles) the run turns X at cycle 37,416 on the pipelined
bus and at 24,715 on the chapter-5 bus; at period 1000 it halts cleanly
in 78,291 cycles. So the bus options are not involved.

Not fixed in the machine: refreshing all 32,768 two-word rows within
1,000,000 cycles needs one refresh per 30 cycles, a different memory from
the one the other DRAM runs measured, and a refresh parameter would change
the chapter-5 memory subsystem that another session is editing. Recorded in
§ 6.6 as "cannot run" with the reason.

Changes: the runner also stops at once when the commit signal turns X and
lists the same pins (`AcceleratorRunOptions::stall_cycles` documented in
§ 6.5). § 6.6 results written; § 6.3's test table lists the new
`PipelinedBusTest` cases.

Checks: `PipelinedBusTest` (new DRAM and hesitant-requester cases; passed:
FF 6,960 / SRAM 12,178 / DRAM 49,916 cycles pipelined for 6,000 hesitant
accesses against 12,093 / 18,007 / 55,643 plain); the three `demo-cpu`
runs above; see the next sections for the rest.

## 2026-11-10 — Final checks

After the runner and `PipelinedBusTest` changes (optimized `build-accel`):

- `AcceleratorMachineScenarioTest` passed (69,671 cycles, unchanged).
- `AcceleratorMachineTest` passed, cycles unchanged: `demo-n4` 69,671,
  `matmul-n16` 853,252, `mlp-n16` 377,043, `cnn-n16` 109,656, `demo-cpu`
  with the array multiplier 36,599.
- `PipelinedBusTest` passed (results in the hang-cause section).
- Strict MkDocs build (`mkdocs.preview.yml`) passed.
- Not run: earlier-chapter tests (owner's instruction), WebAssembly and
  browser checks, clock certificate.

## 2026-11-10 — DRAM runs with a 64 ms retention

Replaces the "cannot run" outcome of the hang-cause section. New
`memory.subsystem.32` parameter `retention_ticks` (DRAM only; default the
profile's, so no existing machine changes; § 5.3 lists it and the earlier
`pipelined`); runner option `dram_retention`, tool flag
`--dram-retention`; `run-campaign.py` passes 64 ms (64·10⁹ ticks, a real
DRAM's refresh period) to every DRAM run.

| Run | Cycles | Instructions | Timed sections |
| --- | ---: | ---: | --- |
| `matmul-n16-dram` | 1,759,149 | 170,703 | 6,170 / 15,826 / 33,428 (sum 55,424) |
| `mlp-n16-dram` (rerun) | 641,726 | 20,394 | 208,728 / 208,689 / 212,037 |
| `cnn-n16-dram` (rerun) | 207,256 | 7,933 | 91,456 / 91,473 |

The MLP and CNN reruns equal the runs with the profile's retention in
cycles, instructions, sections, outputs and simulation event counts
(395,451,597 and 121,973,858), so retention does not affect timing and
the three DRAM runs are comparable. `run-campaign.py table`: all 20 runs
halted cleanly with the reference outputs. Matrix multiply, 16 × 16:
FF 18,428, SRAM 26,614, DRAM 55,424 timed cycles. The earlier runs' files
are kept as `build-accel/campaign/*-dram.profile-retention.json`.

Checks after the `retention_ticks` change: `PipelinedBusTest` passed with
unchanged figures (`demo-cpu` 54,455 → 47,809, `demo-n4` 69,671 → 60,184;
DRAM traffic as before); strict MkDocs build passed. No earlier-chapter
test was run; `memory.subsystem.32` without the new parameter builds as
before.

## 2026-11-11 — Documents and scenarios against the templates

Owner: the documents must follow the template rules, scenarios included.
Checked against `docs/guides/adding-a-component.md` (§ 7, the page
template), `docs/guides/tests-and-scenarios.md`, the record template and
the neighbouring § 5.1 pages.

**Found.** No § 6 page had an Examples section: no
`simulator-examples` table, no embedded simulator. `ArrayMulDivUnit<W>`
had no scenario. `MatrixUnitScenarioTest`'s checkpoints (`edge-8`,
`edge-16`, …) asserted no output, and `MacCell`, `SystolicArray<2>` and
reset rows checked only some outputs. None of the seven scenarios had
saved layouts. The new menu group broke `VisualizerScenarioCatalogTest`
(it lists every group). The router, arbiter and core pages did not list
`pipelined`, `multiplier` or `overlapped_fetch`. This record ended with an
undated section.

**Also found, a bug of 2026-11-10.** The catalog names the six § 6 checks
(`ArrayMultiplierTest` … `MatrixUnitTest`) as contract evidence, so the
registry marked them visualizable, and `server.py` stopped at import with
`KeyError: 'ArrayMultiplierTest'` (no menu entry). The native visualizer
could not start on this tree. Fixed by adding them to the registry's
headless set, as chapter 5 does for its checks.

**Changed.**

- New `ArrayMulDivUnitWidth4ScenarioTest` (`array-muldiv-w4`, Gate): MUL,
  MULH, MULHSU, MULHU (done 1 edge after launch) and DIV −7 ÷ 2 (done 4
  edges after launch), each taken; results from the independent
  `referenceM`.
- `MatrixUnitScenarioTest`: checkpoints are now each command accepted
  (`queue-1-load` … `queue-7-store`, status 0), each byte STORE writes
  (`store-byte-0` … `-5`: word address, lane mask and value from
  `referenceLayer`), `done-7` and `status-idle`. Its layer uses shift 10
  instead of 5 (with 5 every byte saturated to 0 or 127); stored bytes −1,
  11, 16, −2, 26, 0.
- `MacCell` and `SystolicArray<2>` check every output at every edge,
  including zeros after reset; the M unit checks `BUSY`.
- `AcceleratorMachineScenarioTest` belongs to the logical test
  `AcceleratorMachineTest`, as chapter-5 machine scenarios belong to
  `ComputerSystemTest`. It names no contract: `system.computer` already
  has its owner, and `BuiltinComponentCatalogInventoryTest` allows one.
- Catalog: the new scenario at rank 1, ranks 0–6 consecutive.
  `SystolicArray<2>` now opens in Logic: 6,553 parts against 13,077 at
  Gate (chapter 5 opens up to about 7,800, `muldiv-w32` in Logic). Part
  counts (Gate / Logic / Compact): `array-multiplier-w4` 320/320/1,
  `array-muldiv-w4` 1,988/822/1, `mac-cell` 2,987/1,637/1, `requantizer`
  7,311/7,311/1, `matrix-unit-4` refused at Gate (killed at its 1.5 GB
  cap) / 79,031 / 62.
- Saved layouts: `recalculate_layouts.py --fill-missing` for the seven
  aliases (36 type layouts, 7 root layouts, added only: no saved entry
  changed). `check-static-layouts.py`: 0 problems in 7 scenarios.
- `VisualizerScenarioCatalogTest`: the `accelerator` group and its seven
  aliases.
- Pages: 6.1 rewritten in the § 5.1 order per component (IO pins,
  Behavior with a C++ reference, Unknown inputs and timing,
  Implementation, Examples, then Source and tests); 6.2 and 6.4 likewise;
  6.3, 6.5 and 6.6 gained Examples or reproduction steps and source
  links; the index lists the scenarios. The C++ references compile
  (`g++ -std=c++20 -Wall`, no warnings) and give the scenario values.
  6.4's reset text corrected: reset clears the bias registers and the
  array, not the three memories. Earlier pages: `pipelined` on the router
  (only `1` is accepted), the bus description, the two-port arbiter;
  `multiplier` and `overlapped_fetch` on the core.
- Guides: a § 6 section in the tests-and-scenarios guide; the menu order
  and the headless set in the test-organization reference.

**Example rows.** The Pages build makes them from the WASM module, which
has not been rebuilt with § 6 (host memory: about 1.8 GB free with the
long-game campaign running). The rows were exported with the native
`VisualizerSessionProbe examples` (the same `exampleRowsJson` the WASM
path calls, under the catalog profile) and added to the preview bundle
`build-wasm-milestone/pages/simulator/example-rows.json`, which the live
preview builds from strictly (a copy of the old bundle is in this
session's scratchpad). The WASM generator's per-row state cross-check has
not run on them.

**Checks run (all passed).** The seven § 6 scenarios
(`AcceleratorMachineScenarioTest` 69,671 cycles, unchanged);
`VisualizerScenarioCatalogTest` (10 tests, with the `build-accel`
backend); `BuiltinComponentCatalogInventoryTest`;
`TestRegistryCoverageTest`; `check-static-layouts.py` on the seven
aliases; strict MkDocs build with the preview configuration, every new
anchor present and the six tables rendered (8, 21, 7, 8, 8 and 17 rows).
Not run: the WASM build, `generate-example-rows.mjs`, browser checks,
the rest of the earlier chapters' tests.

## 2026-11-11 — WebAssembly build and browser checks

Run after the SRAM session's campaign and suite finished (owner: run the
unrun checks when memory allows).

**Found: the machine scenario could not open in the browser.**
`acceleratorFixture()` read `tests/fixtures/accelerator/<name>.elf` from
the source directory, which the WebAssembly module does not have, so
`accelerator-machine` (and the § 6.5 embed) would have failed with
"Cannot read …". Fixed as `systems/*.json` already are: CMake embeds
every accelerator `*.elf` as hex in `AcceleratorPrograms.generated.hpp`
(14 programs), and `acceleratorFixture()` decodes it; no file is read at
run time.

**Builds.** `build-accel` (native, capped 1.6 GB); `circuitsim_wasm` in
`build-wasm-milestone` (Emscripten from `~/.cache/circuitsim-emsdk`,
capped 2.2 GB; 10 minutes, 49 files recompiled). The rebuild deleted
the preview's `example-rows.json` as usual; it was restored at once and
the 8893 preview rebuilt strictly (58 s, no errors).

**Checks (all passed unless stated).**

- Native: `AcceleratorMachineScenarioTest` 69,671 cycles (unchanged);
  `AcceleratorMachineTest` (all its programs from the embedded bytes,
  46 min).
- `generate-example-rows.mjs` with the § 6 filter on the new module, its
  per-row state cross-check included: 8, 21, 7, 8, 8 and 17 verified
  rows. They are identical to the native export already in the preview
  bundle (all 153 scenarios and 29 programs compared); the bundle now
  holds the WASM-generated file.
- WebAssembly against the native session probe, all seven § 6 scenarios
  (a scratch script): root, profile fingerprint, timestamps, checkpoints,
  statistics, example rows and the final state equal. Load times in
  Node: 0.5–1.5 s for the arithmetic parts, 8 s for `matrix-unit-4`, 209 s
  for `accelerator-machine` (it runs the whole program).
- Headless Chrome on the 8893 preview: the six component scenarios open
  from the `AI Accelerator` menu group (4–13 s) with no page errors;
  `accelerator-machine` opens in 223 s with its three checkpoints; § 6.1's
  four embedded simulators load their scenarios; the 6.1, 6.2 and 6.4
  example tables are served (6.4 with every `queue-`, `store-byte-` and
  `status-idle` row).
- `VisualizerWasmRuntimeTest` and `ALUWidth8WasmRuntimeSmoke` pass.
- `VisualizerScenarioWasmParityTest`: **fails, not because of § 6.** Its
  first part passes (395 scenario descriptors equal native, § 6
  included); its ALU16 comparison then finds the shifter's parts listed
  in a different order. `WordExtended.cpp` (unchanged since 2026-10-28)
  builds `SHIFT_n_FILL_WORD` and `SHIFT_n_OUT_JOIN` as two arguments of
  one call, and C++ leaves their order to the compiler: GCC (native)
  builds `OUT_JOIN` first, Clang (Emscripten) `FILL_WORD`. The fix
  (build them into named variables first) is a chapter-2 change and is
  left to the owner, as earlier chapters are not changed in this part.

§ 6.5 now says the machine takes about 3½ minutes to open in the
browser. Not run: the full `tools/build-pages.sh` (it regenerates every
chapter's rows), the other web tests.

## 2026-11-11 — Menu place, profiles, layouts, rows and internal blocks

Owner: (1) the AI Accelerator group below the long games; (2) scenarios
open in the finest profile that is realistic; (3) review the layouts and
rows; (4) document the necessary components, such as
`MATRIX_UNIT_4_ROOT.SEQUENCER`, and their layouts.

**1. Menu.** The page adds the recorded long games as a group of its own
before "Developer circuits", so it came after § 6. It now goes right after
the short games (`app.js`); `VisualizerScenarioBrowserTest` asserts short
games → long games → AI Accelerator instead of long games last.

**2. Profiles.** Measured (native probe, WASM in Node, Chrome; earlier
gate-level precedent: `cache-read-hit`, 10,487 parts, 17 s and 467 MB in
WASM):

| Scenario | Gate | Logic | Visual | Compact | Chosen |
| --- | --- | --- | --- | --- | --- |
| `systolic-array-2` | 13,077 parts; WASM 3.7 s, 379 MB | 6,553 | 6,553 | — | Gate (was Logic) |
| `matrix-unit-4` | killed at 1.5 GB natively | 79,030; WASM 22 s, 923 MB; Chrome 32 s (41 s as the 6.4 embed) | 71,254; WASM 21 s | 62 (one closed box) | Logic (was Compact) |
| `accelerator-machine` | refused (memory) | — | killed at 1.6 GB after 99 s | 408; Chrome 223 s | Compact |

The four arithmetic scenarios were already Gate.

**3. Layouts.** New saved layouts for the two new profiles
(`--fill-missing`, added only). Review in Chrome found two automatic
placements that hid the structure: the matrix unit's 48 children in
layered columns, and the systolic array drawn diagonally (`CELL_0_0`
bottom left). `device_layout.py` now has floorplans for `SystolicArray<N>`
(the cell grid, each row's `SKEW_i_k` to its left, each column's
`DESKEW_j_k` below) and `MatrixUnit<N>` (port and registers, queues and
sequencer, engines, then one data-path column per array column);
`MatrixUnit<4>`'s saved aspect 1.645 became 0.70 to fit it. Reflowed with
`--reflow-types` (`SystolicArray<2>`, `SystolicArray<4>`, `MatrixUnit<4>`);
every changed entry was one this work had generated (none is in the
committed `layout.json`). `check-static-layouts.py`: 0 problems in the
seven scenarios.

**Found while checking: part names differed between native and
WebAssembly.** In `matrix-unit-4`, 1,676 of 79,031 part names differed (for
example `COPY_ENGINE.ADD32_n`). The engines' builder passed two
part-building calls as arguments of one call; C++ leaves their order to the
compiler, GCC and Clang chose differently, and parts are numbered in build
order. Saved layouts are keyed by those names, so a layout made natively
did not fit the browser's parts. Fixed in `MatrixUnit.cpp` (arguments built
into named values first); one of the shared values merged two identical
NOT gates of `START`, so the unit has 79,030 parts. 15 names still differ,
all in `REGISTERS.CHECKS.STATUS`: chapter 5's `RegisterFrontEnd.cpp`
(`statusChoice(…, st.constantWord(…), st.constantWord(…))`), shared by
every chapter-5 device; not changed here (earlier chapters are not changed
in this part). The five other § 6 scenarios have identical names. The
engine layouts were reflowed for the new names.

**3. Rows.** Labels and cases upgraded:

- `array-multiplier-w4`: labels give each operand's value under its sign
  flag (`-7x3su`, was `9x3su`).
- `array-muldiv-w4` (34 rows, was 21): labels as the operation reads
  its operands (`mulh-neg3-5`, `div-neg7-2`); new `DIVU` 9 ÷ 0 = 15,
  `REM` −7 mod 3 = −1, `DIV` −8 ÷ −1 = −8 (launch, done, take each); a
  divide cancelled one step in (`CANCEL` clears `BUSY` and `DONE` at the
  edge; `READY` returns once `CANCEL` falls, since it is low while
  `CANCEL` is high). Before, no test exercised `CANCEL`.
- `requantizer`: −40,000 → −128 (the negative clamp).
- The MAC cell, array and matrix unit rows were already complete; the
  last two only changed checkpoint times under the finer profiles (their
  values are identical).

**4. Documentation of internal blocks.** Criterion: a block a reader can
open in a scenario's default view and that has behaviour of its own gets
its pins and behaviour on the page (as chapter 5's register front end);
splits, joins, constants and pass-throughs do not. Added: § 6.4 "The
control blocks" (`MatrixSequencer`, the shift, multiply and activate
engines, `MatrixBufferPorts`, `MatrixLane`, `MatrixBias`,
`MatrixStoreSelect`) and the floorplan; § 6.3.1 the copy engine's pins and
registers; § 6.1.2 the parts of `ArrayMulDivUnit<W>` and
`ArrayMultiplyUnit`'s pins. Chapter-2, 3 and 5 parts inside these
scenarios (`CarryPrefixLevel`, `FlipFlopCell`, `Divider<W>`'s parts,
`RegisterFrontEnd`) are documented in their chapters. Profile statements on
6.2, 6.4, 6.5 and the index updated.

**Checks (all passed unless stated).** `ArrayMultiplierTest`,
`ArrayMulDivUnitTest`, `RequantizerTest`, `MatrixUnitTest` (45 s), the six
component scenarios, `AcceleratorMachineScenarioTest` (69,671 cycles),
`VisualizerScenarioCatalogTest`, `BuiltinComponentCatalogInventoryTest`,
`TestRegistryCoverageTest` (ctest, `build-accel`); WASM rebuilt (twice);
`generate-example-rows.mjs` for the six tables with its per-row check;
WASM against native for the five gate scenarios (topology summary,
checkpoints, rows, final state) and for `matrix-unit-4` (rows and every
root pin by name; its state order differs by the 15 chapter-5 names);
Chrome: `VisualizerScenarioBrowserTest` (menu order), the six component
scenarios, § 6.1's four embeds, § 6.4's table and embed; 8893 preview
strict build. Not run: `tools/build-pages.sh`, the other web tests.

## 2026-11-12 — Chapter-2/5 build-order faults fixed (owner request)

Replaces the "not fixed" notes of 2026-11-11 for `WordExtended.cpp` and
`RegisterFrontEnd.cpp`. Both now build each part in its own statement, in
GCC's existing order (native part lists of ALU 8/16/32 and the four
device scenarios compared before and after: identical). After the WASM
rebuild, `VisualizerScenarioWasmParityTest` passes, and part names equal
native for ALU16, the device scenarios and `matrix-unit-4` (0 of 79,030
differ). 19 native ALU and device tests pass; regenerated ALU and device
example rows are identical; Chrome opens the four affected scenarios.

## 2026-11-12 — Colours

`VisualizerColorPaletteTest` failed (as the SRAM session reported on
2026-11-11): the chapter-6 types used the neutral fallback colour. 16
prefixes added to `visualizer-v2/palette.json`; the test passes.


## 2026-11-12 — Delay tables regenerated

The full suite's `PartDelayTablesCompleteTest` and its embedded variant
failed: Part I had not regenerated the checked-in tables. Each of
`ProvenPartDelays.generated.inc`, `.embedded` and `.desktop` was written
again with `part_delay_tables [--profile=…] --write FILE --clocked`
(about 19 minutes and 1.7 GB each). Each diff only adds 14 chapter-6
entries (MAC cell, requantizer, systolic arrays 2/4/8/16, array
multipliers and array multiply-dividers 4/8/16/32); no earlier entry
changed. `--gate-lists` adds four parts too large for a gate list
(systolic arrays 4/8/16, `arithmetic.array-mul-div.32`). It also lowers
the gate counts written as comments for four cores (RV32I baseline
pipeline 115,237 → 115,153, five-stage 136,367 → 136,339, single-cycle
91,789 → 91,705; RV32IM five-stage 189,899 → 189,390). The test compares
only the list, not these counts. This session's edits reach none of the
single-cycle core's parts, so the drift probably came from committed work
after `acaa085`; its cause was not investigated. `--gate-list-compacts`:
unchanged.

## 2026-11-12 — `DelayRuleTest` with the chapter-6 tables

With the new tables, the full suite's `DelayRuleTest` ran out of its 3 GB
cap (systemd's out-of-memory kill inside the capped scope; the host was
unaffected). Run part by part under the same cap, each chapter-6 part:

| Part | Time | Peak memory | Result |
| --- | ---: | ---: | --- |
| `accelerator.mac-cell` | 7 s | 37 MB | pass, timed from its gates (97%) |
| `accelerator.requantize` | 23 s | 65 MB | below target: typical 65%, worst 100% |
| `arithmetic.array-multiplier.4/8/16/32` | 0.4–25 s | 24–86 MB | pass, timed from its gates (91–92%) |
| `arithmetic.array-mul-div.4/8/16/32` | 0.7–7 s | 30–137 MB | pass (90–97%) |
| `accelerator.systolic-array.2` | 13 s | 92 MB | pass (99%) |
| `accelerator.systolic-array.4` | 56 s | 184 MB | pass (99%) |
| `accelerator.systolic-array.8` | 229 s | 667 MB | pass (99%) |
| `accelerator.systolic-array.16` | 1,017 s | 2.6 GB | pass (99%) |

No part breaks the rule. Two changes in `tests/cpp/DelayRuleTest.cpp`,
each adding only chapter-6 entries:

- The requantizer gets a recorded exception (`{65, 100}`, reason
  `BOUND`). It has a delay twin (checked with `CIRCUITSIM_DELAY_TRACE`),
  but the twin's settling bound is loose when several pins change at once
  (few pins 50%, all pins 49%; one pin 75%). Making that bound tighter
  would change the shared twin code, so it was not attempted.
- A new `FULL_RUN_SKIPPED` list leaves `accelerator.systolic-array.16` out
  of a run over every part. Naming it still runs it. Its table is composed
  from the 2 × 2 array, like those of the 4 × 4 and 8 × 8 arrays, which
  the full run compares.

## 2026-11-13 — `DelayRuleTest` passes over every part

The first rerun was killed again by the cap, after 7 minutes. Per-part
output (`stdbuf -oL`) and 10-second memory samples showed the kill right
after `device.fifo.8`, building `device.matrix-unit.*`. Its compact form
(`DeviceBehavioral`) has no delay table, so the test compares nothing,
but it first builds the gate form: 1.6 GB peak for `device.matrix-unit.4`
alone (18.8 s, "No selected parts were compared"). The three sizes were
added to `FULL_RUN_SKIPPED`.

Then the full `DelayRuleTest` passed in about 20 minutes, with a peak of
718 MB: 404 parts, 342,000 situations, 0 parts break the rule, 0 miss the
targets without a recorded exception (7 have one); over all parts the
gates take 95% of the compact time on average (typical), 97% worst. The
cores keep their clock certificates (single 142, baseline 68, advanced 80
ticks; equal cycle counts in gates and compact). The systolic arrays 2, 4
and 8 report values that differ between the forms after an earlier X or Z
on an input, with every input back at 0 or 1. Some outputs are 0/1 only in
the gates (180, 266, 571) and some only in the compact form (56, 220, 0);
none are opposite 0/1 values. The test does not compare timing there, and
this does not break the rule. It is open whether the compact array should
follow its gates there, as most chapter-4 parts now do.

## 2026-11-13 — `SettlingBoundTest` and the device status-block layouts

`SettlingBoundTest` was killed by the cap in the same way. It builds every
catalog part as gates twice and only then skips clocked parts. Run part
by part, every chapter-6 part it checks passes (the combinational ones:
the requantizer 26 s, `arithmetic.array-multiplier.32` 42 s, the rest
under 3 s). Building the clocked parts it then skips cost 1.2 GB for
`accelerator.systolic-array.8` and over 2.5 GB for `device.matrix-unit.4`.
A new `LARGE_CLOCKED` list (systolic arrays 8 and 16, matrix units 4, 8
and 16) is skipped before building in a run over every part. The full
test then passed in 394 s (limit 600 s), peak 505 MB: 290 parts with a
compact form, all on a proven table that matched their gates.

The rest of the suite then ran: 612 of 613 passed. One was skipped:
`RecordedTraceAssetsTest`, because MkDocs is not importable from CTest's
Python. One failed: `VisualizerStaticLayoutTest`, with 38 missing
placements, all inside `RegisterStatus<…>` of the five device scenarios
(`CONSTANT_WORD_*`, `ZERO_WORD_*`, `ANY_*`).

Cause: `layout.json` had saved these children under the names the
browser (Clang) build gave them, for example `ZERO_WORD_0`,
`CONSTANT_WORD_1`. The native GCC build has always numbered them the
other way round; the part list saved before the 2026-11-12 fix shows
`CONSTANT_WORD_0`, `ZERO_WORD_1`. So this native check was most likely
already failing before that fix, though it was not run then. The fix
made the browser build use GCC's order too, so it also no longer
matched the saved names. The 2026-11-12 Chrome check opened these
scenarios but did not open the status blocks, which is why it missed this.

Change: the 38 keys were renamed in place. Within each prefix the parts
are made in the same order in both builds, only the numbers differ, so
the n-th old key of a prefix maps to the n-th current name. The current
names were read from the native build. This was a text substitution
inside each `RegisterStatus<…>` block (76 diff lines, nothing else). The
file was checked to parse and to contain every current name.
`check-static-layouts.py` on the five device scenarios: 0 problems. The
preview copy (`build-wasm-milestone/pages/simulator/layout.json`) was
updated too.

## 2026-11-13 — Owner: the follow-up jobs

After the full suite passed, the owner asked for the follow-ups in this
order: the core gate-count drift, the systolic array's unknown values,
the accelerator machines' clock certificate, the pipelined bus and the
array multiplier as the default together with a 64 ms DRAM retention in
the `unit` profile, then the full Pages build and the browser tests. The
long games are **not** re-recorded (too long); everything else that the
new default changes is rerun.

## 2026-11-13 — The core gate counts: stale comments, not a change

Replaces the open question of the 2026-11-12 table section. No commit
after `acaa085` changes the gates of the four cores in their default
build:

- `1ee0600` and `6575c46` touch only state saving (`stateSupport`,
  save/restore functions), the memory endpoint engine and the behavioral
  RV32IM core.
- Part I's core changes are behind default-off parameters
  (`overlapped_fetch`, `multiplier=array`); the default paths of
  `RV32IMemoryRequest`, the five-stage blueprint and `RV32IMCore.cpp` are
  unchanged. `WordExtended.cpp` only builds the same parts in another
  order, and it is not inside the RV32I cores.

`acaa085` itself rewrote the RV32I ALU, its shifter, logic and result
selection, the decoder, the memory lanes and the RV32IM arithmetic groups
(343 insertions, 473 deletions in those files). The counts written in its
`NoGateList.generated.inc` therefore came from a build before those
rewrites; `--verify` compares only the list of names, so nothing flagged
them. The 2026-11-12 counts are the current ones. Not measured by
building `acaa085` again (a full build); the counts are quoted nowhere
else in the documentation.

## 2026-11-13 — The compact systolic array follows its gates on unknowns

Cause of the value differences reported by `DelayRuleTest`: the compact
array held each register as a whole word, known or unknown, while each
gate-level register keeps every bit. Two of its rules gave values the
gates do not:

- with `SHIFT` unknown at an edge it kept a weight when the incoming
  word equalled the stored one; the gate register (the shared
  `registerStep` rule) keeps only bits that are 0 in both, so equal 1 bits
  become X;
- it started with every register known 0; gate registers start X.

Change (`MatrixParts.cpp`): the compact array keeps a value and an
unknown mask per register and applies the register rule bit by bit for
reset, enable and data. The products and sums stay word-level: an
operand with any unknown bit gives an unknown result, except a product
with a known-zero operand, which the gates also give as 0 (checked on the
multiplier: every partial product and both inverted sign rows are known).
So the compact form can show X where the gates still know some bits, never
a value where the gates show X. It also saves and restores its registers
now (`StateSupport::Saved`).

`DelayRuleTest` per size, after the change (before → after, outputs
where only the compact form showed 0/1 · only the gates did):

| Array | Before | After | Delay rule |
| --- | --- | --- | --- |
| 2 × 2 | 56 · 180 | 0 · 230 | pass, 99% |
| 4 × 4 | 220 · 266 | 0 · 425 | pass, 99% |
| 8 × 8 | 0 · 571 | 0 · 571 | pass, 99% |

`SystolicArrayTest`, `SystolicArrayWidth2ScenarioTest` and `MacCellTest`
pass.

## 2026-11-13 — The pipelined bus and the array multiplier become the default

Owner decision (2026-11-10, confirmed 2026-11-13 with the follow-up jobs):
level 2 of the [bus record](2026-11-10-bus-interconnect-speedup.md) and the
array multiplier as the default; the long games are not re-recorded.

Where the default lives: in the **machine descriptions**, not in the
parts. `systems/games-machine*.json` and `systems/accelerator-machine*.json`
now set the bus's `"pipelined": true`, the memory subsystem's
`pipelined=1` and the core's `multiplier=array` and `overlapped_fetch=1`.
The parts keep their one-request default:

- the router, the arbiter and the core are taught in chapters 3–5 in that
  form, with the pipelined protocol as the § 6.3 option;
- the § 4.7–4.8 memory arrangements build the memory subsystem without a
  machine description, so they and their results are unchanged and need
  no rerun (the bus record listed them because a part-level default would
  have reached them).

Options: `bus=single` and `multiplier=iterative` (games machines,
`GameMachineOptions`); `pipelined_bus` and `array_multiplier` (accelerator
runner, now default true; `accelerator_experiment --single-bus
--iterative-multiplier`). The recorded runner adds `bus=pipelined` and
`multiplier=array` to a run's identity only when they are on, so the saves
recorded on the chapter-5 machine still match it; the six long-game
fixtures pin `single`/`iterative`, since that is what they were recorded
on, and replay on it.

## 2026-11-13 — DRAM retention: 64 ms in every profile

`TimingProfile::memory.dram_endpoint_retention` is now 64 × 10⁹ ticks in
every profile (it was 10⁹ in `unit`, already 64 ms in the realistic ones).
No refresh model was added (the recommendation of 2026-11-13: it would
take one refresh every ~30 cycles at the `unit` profile's 2-word rows, a
different memory from the one measured). The small gate-level DRAM device
keeps its 100,000-tick retention so its refresh stays visible. Tests that
exercise retention set their own value. Campaign 1's DRAM runs used 64 ms
already, so their numbers stand.

## 2026-11-13 — Clock certificate of the accelerator machines

New `AcceleratorMachineTimingTest` (CTest, labels accelerator, timing):
the chapter-5 machines' method (`CircuitTimingAnalyzer::safeClock`, inputs
one tick after the falling edge) on the CPU-alone machine with the chapter-5
bus and with the default bus, the machine with `MatrixUnit<4>` and
`<16>` (default bus and SRAM), `<16>` on the chapter-5 bus, on FF and on
DRAM. It fails if a machine is not certified within the campaign's clock
(1000 ticks in `unit`, 4.5 ns otherwise). Results below once run.

## 2026-11-13 — What the certificate found, and three changes

First run: the CPU-alone machine on the chapter-5 bus certified (160
ticks); on the pipelined bus the analysis reported a combinational
dependency cycle, printed by the test (`report.dependency_cycle`):
`CORE DMEM_REQ_READY → CORE DMEM_RSP_READY → CPU_D_ROUTER RSP_READY →
CPU_D_ROUTER REQ_READY → …`. The pipelined router takes its next request
when the current answer is taken (REQ_READY depends on RSP_READY), and
the core's requester accepts an answer for a request accepted in the same
cycle (RSP_READY, through TAKE and DONE, depends on REQ_READY), as a
zero-wait memory needs. Behind a registered router that same-cycle answer
never happens, so the cycle is false, but the analysis cannot see it.

Change 1 (`RV32IMemoryRequest`, `behind_router`): with the pipelined bus
(the core's `overlapped_fetch=1`, used only by the machines) both
requesters accept an answer only for a request already sent. Same
behavior; the false cycle is gone. CPU-alone machine: 160 ticks in
`unit`.

In `embedded` the pipelined machine then certified at 5,278 ps (chapter-5
bus: 4,254), above the games' 4.5 ns, limited by the fetch router's
address register: the bus record's "the path gets longer". Two causes,
measured one at a time with a scratch build of the games machine:

- the overlapped requester chose its address by the late "overlap now"
  decision (which waits for this cycle's answer and the core's TAKE and
  ADVANCE); change 2: chosen by the registered SENT bit instead (while a
  request is in flight the only possible next request is the overlapped
  one, for NEXT_ADDR), so only VALID stays late. Same behavior.
  → 4,842 ps;
- NEXT_ADDR was the predictor's FETCH_NEXT_PC, which includes the
  execute stage's redirect; change 3: PREDICTED_NEXT_PC, the prediction
  made at fetch. After a redirect the overlapped fetch now fetches the
  wrong address and its answer is discarded (one fetch lost per redirect
  that coincides with an overlap). → 4,254 ps, the chapter-5 bus's clock.

Results (`ComputerSystemTimingTest`, `AcceleratorMachineTimingTest`,
both profiles; tables in § 5.7 via `tools/system/machine-clocks.py`):

| Machine | Bus | `unit` | `embedded` |
| --- | --- | ---: | ---: |
| games machine, SRAM (also 128 × 96, registered bridge, LEDs) | pipelined | 160 | 4,254 ps |
| games machine, cached SRAM | pipelined | 156 | 4,254 ps |
| games machine, DRAM / cached DRAM | pipelined | 84 | 4,254 ps |
| games machine, FF / cached FF | pipelined | not certified | not certified |
| two-bus games machine | pipelined | not certified | not certified |
| games machine, SRAM / FF / cached FF; two-bus | chapter 5 | 160 / 92 / 84; 160 | 4,254 / 4,464 / 4,254; 4,254 ps |
| accelerator machine, CPU alone | either | 160 | 4,254 ps |
| accelerator machine, `MatrixUnit<4>` or `<16>` | chapter 5 | 162 | 5,518 ps (limit: the unit's activation-bank write data) |
| accelerator machine with the unit (SRAM, FF, DRAM) | pipelined | not certified | not certified |

"Not certified": the analysis finds a state-dependent combinational cycle
it cannot rule out. FF memory: the pipelined arbiter offers its next
request in the cycle the current one completes (REQ_VALID depends on
RSP_VALID), and a zero-wait FF endpoint answers in the cycle it is asked
(RSP_VALID depends on REQ_VALID). Two-bus machine: two pipelined routers
without a register between them. Unit machines: the core's and the DMA's
requests meet in a second pipelined arbiter in the bus, above the memory
subsystem's; one offers its next request when the other answers, which
passes a same-cycle answer through only when idle. Each cycle needs the
joint state of two parts to rule out; the analysis does not track that.
The tests list these configurations and fail if one becomes certified (or
an expected one stops being certified).

Also found: the matrix unit's banks (`memory.ff.device.*` with
`initial_value=unknown`) matched no proven delay table, because the
lookup refused that parameter, so they ran on fallback delays. It only
sets the cells' power-up value, so it is now an untimed parameter
(`ProvenPartDelays.cpp`): the banks use the 64/128-word tables (scaled for
256 words). This gave the unit machines a certificate on the chapter-5
bus.

In the realistic profile the unit machine needs 5.5 ns; campaign 1 ran in
`unit` (1000 ticks) and § 6.6 reports cycles, so its results stand.

## 2026-11-13 — Saved layouts of the new default machines

`tools/check-static-layouts.py` on the 14 machine scenarios after the
default change: 2,382 placements the browser could not find. The
pipelined arbiter, the pipelined routers, the core with the array
multiplier and overlapped fetch, its execute stage and its data requester
behind the router have other parts inside than the chapter-5 forms but
shared their saved-layout keys; `game-replay` (long games, recorded on
the chapter-5 machine) and `computer-system-structure` (the default) then
claimed the same keys for different structures. Each now names its
configuration as a layout variant (`ComponentLayoutView`), so the
chapter-5 forms keep their keys and layouts unchanged:
`TwoPortMemoryArbiter` `[config-pipelined]`, routers
`[config-routes-…-pipelined]`, `RV32IMFiveStageCore`
`[config-array-multiplier-overlapped-fetch]`, `RV32IMExecuteStage`
`[config-array-multiplier]`, `RV32IMemoryRequest` `[config-behind-router]`.
Missing layouts filled with `recalculate_layouts.py --fill-missing` for
the 14 scenarios (15–77 s and under 0.75 GB each).

## 2026-11-13 — Browser checks: build order and a control block's shape

`tools/run-web-tests.py --suite all` on the full Pages build
(`build-wasm-milestone`, 6,413 s): 47 of 51 passed, one skipped
(`TickRecordingBrowserTest`, needs a recording file), three failed:

- `MemoryEndpointWasmParityTest` and `RV32IMDeviceWasmParityTest`: part
  names in a different order in the WebAssembly build, the GCC/Clang
  argument-order difference fixed for other parts on 2026-11-12. Sites:
  the pipelined arbiter's state logic (`TwoPortMemoryArbiter.cpp`, four
  statements each making two parts as arguments of one call) and the SRAM
  controller's wait counter (`MemorySequencers.cpp`, two statements, from
  the SRAM main-memory work). Each part is now made in its own statement
  in the native order; the native part order of `memory-endpoint-sram`
  (3,418 parts) and `computer-system-structure` (34,655) was compared
  before and after: identical.
- `RV32IMDeviceBrowserTest`: in `computer-system-structure`, after the
  explorer's fidelity toggles the fetch router is drawn under a
  `[config-fidelity-…]` key with no saved placement, and the automatic
  placement let `CONTROL` overlap `RESPONSE_SELECT`: the new
  `DevicePipelinedRouterControl<N>` had been saved taller (aspect 1.07,
  2.22) than its siblings, while the chapter-5 `DeviceRouterControl<N>`,
  with the same pins, is 0.75. The pipelined control blocks now take the
  chapter-5 blocks' proportions, and their gates were re-placed for them
  (`recalculate_layouts.py --fill-missing computer-system-structure
  --reflow-types DevicePipelinedRouterControl<1> …<6>`, which checks for
  overlaps). The test's own flow on that scenario then passed (37 device
  hierarchy scopes).

## 2026-11-17 — The array multiplier moves to § 5.1.1 (owner decision)

Since 2026-11-13 every machine description, the chapter-5 games machines
included, sets `multiplier=array`, so chapter 5 ran on a part first
explained in chapter 6. The owner was offered two places, § 5.1.1 beside
the iterative units or a split with the multiplier in § 2.1, and chose
§ 5.1.1.

- Site: `ArrayMultiplier<W>` and `ArrayMulDivUnit<W>` are now § 5.1.1.6
  and § 5.1.1.7, after `MulDivUnit<W>`, with the iterative-against-array
  table and their tests. § 5.1.1's introduction and § 5.1's design
  choices present the iterative units first and the array after. § 6.1
  keeps `MacCell` (6.1.1) and `Requantizer` (6.1.2), and its introduction
  points back. Links from § 5.1.3, § 6 (index, 6.2, 6.3, 6.5), § 7.2 and
  § 7.3 updated. The text of the sections is unchanged apart from
  links and the sentence on why the 8-bit tree suits the multiply-add cell.
- Menu: `array-multiplier-w4` and `array-muldiv-w4` are in the **RV32IM
  multiply and divide** group after `muldiv-w32`. Their saved layouts are
  keyed by type and root, so they are unchanged.
- Tests: the four array tests carry the CTest label `rv32im` instead of
  `accelerator`. `VisualizerScenarioCatalogTest` lists the new group
  contents, and `RV32IMDeviceWasmParityTest` expects 26 § 5 example tables
  (24 before).
- Not moved: the C++ (`src/modules/composite/ArrayMultiplier.cpp` was
  already outside the accelerator directory; the tests and their registry
  entries stay in `src/tests/AcceleratorTests.cpp`, registry label
  `accelerator`, which no check reads). Contract IDs are unchanged, so
  saved profiles, layouts and recordings are unaffected. Dated records
  keep their "§ 6.1" references.

Checks (2026-11-17): strict MkDocs build; `VisualizerScenarioCatalogTest`,
`ArrayMultiplierTest`, `ArrayMulDivUnitTest` and the two array scenario
tests (CTest, `build-accel` reconfigured, not rebuilt); `tools/build-pages.sh
build-wasm-milestone`; `RV32IMDeviceWasmParityTest` (28 of 28 § 5
scenarios match native), `RV32IMDeviceBrowserTest` (26 component pages, 27
sessions, both array scenarios among them) and
`VisualizerScenarioBrowserTest`, all passed. A first run of the two browser
checks failed to start (the venv Python has no Playwright); they passed
with `--browser-python /usr/bin/python3`. Not run: the full CTest suite.

## 2026-11-17 — The pipelined bus moves to § 5.2.4 (owner decision)

Same reason as the multiplier: every machine description has set the
pipelined bus since 2026-11-13, and five chapter-5 pages linked forward to
§ 6.3.2 to explain it. Owner: move it to § 5.2.

- New page `site-docs/system/5.2/pipelined.md`, § 5.2.4 "The Pipelined
  Bus", after the bridge: the three waits, the three part options, wrong-path
  fetches, what stays, the default and `bus=single`, with `PipelinedBusTest`.
  Added beyond § 6.3.2's text: a timing paragraph (machines on this bus are
  certified in § 5.7, except where two pipelined arbiters or routers meet
  without a register), the measured effect from § 6.6 (3.23 against 6.56
  million cycles with the array multiplier), and the port rule 3 on § 5.2's
  page now names the same-edge case.
- § 6.3 keeps the copy engine (6.3.1, anchor unchanged); its intro points
  to § 5.2.4. Links from § 3.5, § 5.1.3, § 5.2.1, § 5.2.2, § 5.3, § 5.5,
  § 5.7, § 6 (index), § 6.5 and § 6.6 updated.
- `PipelinedBusTest` keeps `accelerator` and gains the CTest label `system`
  (it runs the accelerator machine's demonstration programs). Its code
  stays in `src/tests/AcceleratorMachineTests.cpp`.

Checks: strict MkDocs build; `tools/build-pages.sh build-wasm-milestone`;
`RV32IMDeviceBrowserTest` (26 component pages, 27 sessions) and
`RV32IMDeviceWasmParityTest` (28 of 28 § 5 scenarios match native), all
passed. `build-accel` reconfigured for the label; `PipelinedBusTest` itself
was not rerun (no code changed).
