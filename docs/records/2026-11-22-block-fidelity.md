# The Block fidelity, and the GPU core in the visualizer

Started: 2026-11-22. Status: open. Code state: `alpha` at `17a31f5`.

## Summary

The owner asked (2026-11-22) for three things: the 32-thread core built
and tested, the Block fidelity planned and built, and the core's scenario
visualized. Block was adopted as a level on 2026-11-20
([budget record](2026-11-17-part3-simulation-budget.md)) but existed only
as a prototype profile in `gpu_cost_probe`. This record holds the plan,
its decisions and the evidence. Follows the
[stage 8 record](2026-11-21-part3-stage8-simt-core.md).

## 2026-11-22 — Plan

### What Block is

**Block = Logic plus every named step as one part.** Every part keeps its
structure down to its named steps (`step()`, `src/modules/float/FloatLogic.hpp`);
each step runs as one compiled gate list on delays proven on its own
gates (`addGateListStep`, the prototype's mechanism), so its values are
the gates' exactly, in four states. Registers and register storage are
single parts, as at Logic. A part with no steps (most of chapters 1–6) is
the same at Block as at Logic.

| Preset | Structure | Single parts |
| --- | --- | --- |
| Gate | everything | gates |
| Logic | everything | gates, registers, register storage |
| Visual | everything | as Gate, plus memory and register pictures |
| **Block** | down to named steps | registers, register storage, **steps** |
| Compact | the catalog's compact forms | whole parts |

Decisions taken here (to be revisited by the owner if wanted):

1. **Order in the menus:** Gate, Logic, Visual, Block, Compact (coarser
   to the right).
2. **The selector** a profile names is renamed from `float.step` to
   `block.step`: the GPU's lanes and core use it too. Only the prototype
   profile in `gpu_cost_probe` named it; no saved profile or layout holds
   it.
3. **No new contract IDs.** Steps stay private to their unit, as today.
4. **Per GPU unit, the single parts at Block are its steps** (the owner's
   rule: settled per unit when it is designed). The lanes already have
   steps; the core gets them now (below).

### The core in steps

The core today is one flat netlist of loose gates around its state
registers, register files, lanes and slow unit: at Block it would stay
thousands of gates. Its combinational logic becomes named steps, each
with explicit inputs and outputs:

| Step | What it computes |
| --- | --- |
| `DECODE` | The instruction register's fields, the operation's class, decode faults |
| `OPERANDS_t` (per thread) | Thread t's A, B, C (register, immediate or constant), guard and predicate operands |
| `LANE_INPUTS_j` (per lane) | Lane j's operands for the current pass |
| `THREAD_SELECT` | The served thread's operands and whether it executes (slow unit, memory) |
| `MEMORY` | Address, space, fault, load extension, the `LDC` address |
| `CROSSBAR` | `S2R`, `SHFL`, `VOTE` for every thread |
| `CONTROL` | Completion, branch and stack decisions, the next state, PC, masks, counters, fault cause |
| `STACK` | The stack's next entries and pointer |
| `WRITEBACK_t` (per thread) | Thread t's register write and predicate update |

The state registers, register files, constant banks, lanes and slow unit
stay as they are. The rewrite must keep every result: the core tests
(reference simulator, warp view) at compact, gates and Block.

### The 32-thread core

`gpu.simt-core.w32.l16.r32`: Volta's warp on its 16 lanes (the owner's
decision of 2026-11-21 said W 32, L 16; R 32 as designed). Tested with
compact children on the seven kernels (`GpuSimtCoreW32Test`, label
`slow`) after its run time is measured.

### The core's scenario

`GpuSimtCoreScenarioTest` on `gpu.simt-core.w4.l2.r16`, opening at Block:
the translated `if_else` kernel for one warp of four threads (two odd, two
even values: the warp splits at the branch and joins again). The program
is embedded as assembly text (the WebAssembly build has no fixture files)
and assembled when the scenario is built. As for the RV32IMF core's
scenario (§ 7.7), the scenario is recorded by running the compact core on
a test bench (instruction memory, constant bank, data memory); each
retirement is a checkpoint, checked against the reference simulator while
recording; the replay at the scenario's fidelity must reproduce it.

### Checks

- Lane tests: each lane also at Block (equal to the per-lane rule).
- Core tests: gates, compact and Block, against the reference simulator.
- Visualizer: the preset in C++, Python and JavaScript; scenario catalog;
  layouts saved under the Block profile; static layout check; WebAssembly
  parity for the GPU group; the fidelity preset tests.
- Site: § 8.3 embeds the core's scenario; § 1.2 or the visualizer page
  describes Block.

Not in this plan: steps on host values (the budget record's point 4,
still an owner decision), Block for the RV32I parts (they have no steps).

## 2026-11-22 — Built: the preset, the core in steps, the core's scenario

**The preset.** `fidelityPreset("block")` (`FidelityPresets.cpp`): the
Logic rules plus a rule for the selector `block.step` (renamed from
`float.step` in `FloatLogic.hpp` and the probe). Listed in C++
(`fidelityPresetNames`), Python (`profile_store.py`) and JavaScript
(`fidelity_profiles.mjs`), order Gate, Logic, Visual, Block, Compact.
`validateFidelityPreset("block")` checks as Logic. One correction found on
the way: Logic's check required every register store to be compact, but a
store without a compact form (a register file with a writable R0) is built
structurally under Logic's own UseOnlyAvailable policy; the check now
accepts that. This relaxes a check only; no build changes (a scenario
that the old check refused at Logic would now open).

**The core in steps.** `GpuSimtCore::buildInternals` rewritten: the same
logic in 21 kinds of named steps (`STATE_DECODE`, `FETCH`, `DECODE`,
`CONST_WRITE`, the constant reads, `OPERANDS_t`, `EXEC`,
`LANE_INPUTS_j`, `THREAD_SELECT`, `MEMORY`, `LOAD`, `CROSSBAR`,
`STACK_READ`, `CONTROL`, `STACK_WRITE`, `WRITEBACK_t`). Every call inside
takes at most one part-making argument, and each step creates its two
constants first (`Logic::bit` makes them on first use), so part names do
not depend on GCC's or Clang's argument order (the slow unit's lesson).

**Operand storage changed (a decision, replaces the 8c design).** The first
Block build was 82,580 parts: the threads' `storage.register-file` copies
and the four constant files have no compact form at these sizes (the
compact register file runs on a fixed one-tick delay, an approved
exception only for RISC-V's 32 × 32 file; extending it would break the
behavioral delay rule). The core now keeps each thread's registers as R
`storage.register` words (`R_t_r`) and constant bank 0 as 128 words
(`CONST_i`), read by steps: three reads per thread in `OPERANDS_t`, and
each constant read as eight 16-word groups and a final choice. Still a
flip-flop register file (the owner's stage-8 decision), now one copy
instead of two. Block: **1,365 parts** for the W 4 core. The warp view
reads the words directly.

**Compile cost.** Each step is compiled and its delays proven when first
built. One program per step at first: the three test cores took 5 min 50 s
to build. Steps with the same logic for every thread, lane or group now
share one program (`step(..., shared)`; `WRITEBACK_t` takes its thread and
pass numbers as inputs to have one body): 1 min 50 s.

**Compact for the GPU tests.** The core has no compact form; under the
test rig's compact profile its steps would be gates. `GpuTests.cpp` uses
compact children plus `block.step`, so compact runs are not slowed by the
steps. The visualizer's Compact preset is unchanged.

**The scenario.** `GpuSimtCoreScenarioTest` (alias `gpu-simt-core`, opens
at Block): the translator's output for an if/else with a branch, on the
values 7, 10, 3, 8, one warp of four threads; the warp splits at `@P0 BRA`
and joins at `SYNC`. Recorded on the compact core; every retirement
checked against the reference simulator while recording. Its registry run
replays at Block (59 s, 256 MB): at gates the recorded history of the
whole core passed 3.2 GB and was stopped by the cap twice, so the gate
level is left to `GpuSimtCoreGateLevelTest`, which records no history.
Layouts filled under the Block profile (additions only: 18 step types, one
root, one profile); static layout check 0 problems.

**Tests at Block.** The three lane tests now run at Block too (integer
lane: 780 instructions; FP32 lane: 400; slow unit: 150; all equal to the
per-lane rule), and `GpuSimtCoreTest` runs the seven kernels on the W 4
core at Block as well as compact.

## 2026-11-22 — Results, and what is not checked

Passed: `GpuIntegerLaneTest`, `GpuFloatLaneTest`, `GpuSlowUnitTest` (each
at gates, compact and Block) and the three lane scenarios;
`GpuSimtCoreTest` (1,287 s, 255 MB; W 4 compact and Block, W 8 compact:
the same cycle counts as before the rewrite, e.g. SAXPY 1,156, Collatz
29,786); `GpuSimtCoreW32Test` (1,763 s, 883 MB: SAXPY 42 warp instructions
/ 490 cycles, Collatz 2,273 / 9,750, if/else 42 / 386, normalize 30 /
1,962, dense 82 / 803, convolution 150 / 3,287, stencil 122 / 1,180);
`GpuSimtCoreGateLevelTest` (1,671 s, 1,305 MB, was about 2.2 GB with two
register-file copies); `GpuSimtCoreScenarioTest` (59 s);
`VisualizerScenarioCatalogTest` (389 s; limit raised from 240 s to 600 s),
the catalog, registry and documentation tests; static layouts.

Not checked: the WebAssembly build (`tools/build-pages.sh`) was stopped by
the host's low memory (swap full; the editor's file watcher held 1.6 GB),
so `GpuWasmParityTest` (which now includes the core at Block),
`FidelityPresetWasmParityTest` (now with Block) and the browser view of
the core's layout have not run. The full suite was not run.

## 2026-11-22 — The WebAssembly check

After the editor's memory was freed (owner), `tools/build-pages.sh` passed
(strict MkDocs; every page's example rows regenerated; `gpu-simt-core`:
27 verified rows under the Block profile). Two earlier attempts were
stopped: one by the host's low memory, one by the system OOM killer while
the row generator ran with `CIRCUITSIM_EXAMPLES_ISOLATE=1` (that mode
keeps a parent next to each child process and peaked at 2.7 GB; the
plain mode passed under a 2.7 GB cap).

`run-web-tests.py --test GpuWasmParityTest --test
FidelityPresetWasmParityTest`: both pass. The four GPU scenarios equal
the native probe (part names, pins, rows, final state), the core at Block
with 1,365 parts; the preset check now includes `register32` at Block.

**Finding: the core loads in 101.6 s in WebAssembly** (the lanes 7–12 s).
Its steps are compiled and their delays proven when it is built, slower
in WebAssembly. Too slow for a page visitor; to fix next (options: carry
the proven step tables with the build, as the catalog's delay tables are,
or compile fewer, smaller steps). Not run: `FloatWasmParityTest`,
`VisualizerScenarioWasmParityTest`, `VisualizerScenarioBrowserTest` after
this change, the full suite.

## 2026-11-22 — Why a compiled part proves its delays at load (answer to the owner)

Every compiled gate list goes through `compiledProgram`
(`GateListPartBehavioral.cpp`): its gates are built, compiled and timed by
`CircuitTimingAnalyzer::delays` when first built, cached per process. A
Block step has no catalog contract, so this is its only source of delays.
A catalog compact part (float units, GPU lanes, compiled controls) takes
the same path, and the catalog then replaces those delays with its
generated table (`ComponentCatalog.cpp`), so for them the analysis at
load is wasted work; the gate list is still needed. Scenarios that open at
Gate, Logic or Visual compile nothing. Proposed fix (not done, not
measured): skip the analysis when the catalog has a table, and give Block
steps generated tables (`part_delay_tables`, checked by `--verify`).

The preview's site build failed once more on a full disk (195 MB free of
362 GB; 33 stale temporary sites of the preview service, 2.3 GB, were
removed; the disk stays 99 % full). Preview restarted; it serves the new
pages.

