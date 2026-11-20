# Part III simulation budget: speed and browser size

Started: 2026-11-17. Status: open. Code state: `alpha` at `2785081` plus
the uncommitted Part I/II fixes
([fixes record](2026-11-17-part1-part2-fixes.md)) and the new probe
`tools/gpu/SimulationCostProbe.cpp` (`gpu_cost_probe`); from 2026-11-18
also `tools/gpu/HostLanesProbe.cpp` (`gpu_lanes_probe`), uncommitted.
Source: the evaluation's items P1 (no simulation budget) and P7 (no browser
size budget) ([evaluation](2026-11-16-part1-part2-evaluation.md)); the
owner asked whether GPU kernels will need recordings, as the long games
did ([recordings](2026-11-06-replayable-recordings.md)).

## Summary

No GPU part exists, so the parts an SM is made of were measured one at a
time, busy every cycle (new random inputs at every edge), and scaled up.
With today's compact forms a Volta-shaped SM would run at about 1–2 cycles
per second natively: the compact float units are compiled gate lists that
re-run all their gates on every input change (6.3 ms per cycle for one
FP32 FMA lane, 118 ms for a 4 × 4 × 4 tensor core). The smallest gate-level
SM of the roadmap (one warp of 4, two lanes) would have about 250,000
parts, 2.5 times the largest scenario a browser opens today, and keep
about 20 MB of wire history per cycle. So: yes, GPU kernels need
recordings, at every fidelity; and before recordings or campaign 3 are
practical, the SM's compact blocks must become much cheaper. Estimates
below are marked as such. A middle level, **Block** (structure down to each
unit's named steps, each step one part running its own gates' compiled
list), was prototyped: it is exactly equal to the gates on every unit
tried, has 30–600 times fewer parts and runs about as fast as Compact.
**2026-11-18:** the speed step was measured on FMA lanes: a lane that
computes on host values once per clock edge, with the float reference,
equals the gates cycle for cycle and runs about 750 times faster than
today's compact FMA. With such lanes the SM estimate becomes about 43
cycles per second (95 without the ALU's timing twin), now limited by the
register files and ALUs; a warp-wide single part is slower than one part
per lane because of the engine's per-evaluation bookkeeping.
**2026-11-19:** the register file (about 6.5 times faster) and the
engine's delay bookkeeping (a 32-lane part 9 times faster) were fixed, and
a host-value tensor core equals the gates and runs about 1,670 times
faster (4 × 4 × 4). Compact speed work then paused: the owner wants the
GPU's components shown in depth first.

## 2026-11-17 — Method

`gpu_cost_probe CONTRACT gate|compact [--cycles N] [--history]` builds one
part through the catalog (Gate: every part structural; Compact: the
behavioral form wherever one exists, the accelerator tests' rig), drives
every data input with new random values before every clock cycle, and
reports parts, events and host time per cycle, and memory growth with the
wire history on (what the visualizer keeps). Random inputs are the most
active case: a real lane's operands change less, so these are upper
bounds for a busy lane. One probe at a time, each in a 1.5–2.2 GB scope,
on the 4-core development host (load average 3–6 from other jobs, so
times may be up to about 1.5 times slow).

The browser's speed was compared on three Gate scenarios, loaded (which
runs the whole recorded scenario with history) in the WebAssembly module
under Node and natively in `VisualizerSessionProbe`.

## 2026-11-17 — Results

Per part, busy every cycle (native):

| Contract | Form | Parts | ms per cycle | Cycles per s | Events per cycle | Evaluations per cycle | History MB per cycle | MB after build |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `float.fma-pipelined.fp32` | compact | 1 | 6.27 | 159 | 19 | 7.3 | ~0 | 167 |
| `float.fma-pipelined.fp32` | gate | 36,791 | 157.9 | 6.3 | 312,016 | 81,782 | | 117 |
| `float.fma-pipelined.fp32` | gate + history | 36,791 | 242.9 | 4.1 | 312,016 | 81,782 | 7.52 | 117 |
| `float.fma.fp32` | compact | 1 | 9.64 | 104 | 12 | 4.9 | | 145 |
| `rv32i.alu` | compact | 1 | 0.17 | 5,823 | 18 | 3.0 | ~0 | 30 |
| `rv32i.alu` | gate | 2,332 | 6.18 | 162 | 15,697 | 4,027 | | 21 |
| `rv32i.alu` | gate + history | 2,332 | 8.62 | 116 | 15,697 | 4,027 | 0.33 | 21 |
| `rv32i.register-file` (32 × 32, 2 reads) | compact | 1 | 0.21 | 4,783 | 27 | 6.4 | | 22 |
| `rv32i.register-file` | gate | 38,089 | 40.4 | 24.7 | 68,254 | 24,890 | | 101 |
| `rv32i.register-file` | gate + history | 38,089 | 67.8 | 14.8 | 68,254 | 24,890 | 2.34 | 101 |
| `rv32f.register-file` (3 reads) | compact | 37 | 0.81 | 1,242 | 271 | 103 | | 35 |
| `rv32f.register-file` | gate | 44,045 | 62.7 | 15.9 | 78,021 | 28,509 | | 114 |
| `tensor.core.2` | compact | 37 | 14.7 | 68 | 178 | 88 | | 127 |
| `tensor.core.2` | gate | 103,545 | 1,026 | 1.0 | 1,844,820 | 436,165 | | 329 |
| `tensor.core.4` | compact | 213 | 118.4 | 8.4 | 851 | 471 | | 187 |

WebAssembly against native (Gate, whole scenario with history):

| Scenario | Parts | WebAssembly (Node) | Native (whole probe process) | Ratio |
| --- | ---: | ---: | ---: | ---: |
| `float-fma-pipelined-fp32` | 36,791 | 8.9 s, 560 MB | 3.3 s, 415 MB | 2.7 |
| `float-fma-fp32` | 25,077 | 15.2 s, 567 MB | 6.9 s, 418 MB | 2.2 |
| `dot-product-4` | 30,130 | 15.1 s, 571 MB | 7.1 s, 467 MB | 2.1 |

The native time includes starting the process and writing the JSON, so
the ratio is a lower bound: the browser runs these 2–3 times slower than
native.

**Why the compact float units are slow.** Their compact form is the
compiled gate list (§ 7.2–7.8): exact in four states, but each evaluation
runs every gate (about 0.86 ms for the FMA's 30,000), and the part is
evaluated on every input change, 7.3 times per cycle here. The compact
ALU and register file compute on host values and cost 0.2 ms per cycle,
mostly the engine's own work (about 10 µs per event).

## 2026-11-17 — What an SM would cost (estimates from the table)

**Smallest gate-level SM** (the roadmap's example: 1 sub-partition, warp
of 4, 2 lanes, 1 warp): 2 FMA lanes (73,600 parts), 2 integer lanes
(4,700), the 4 threads' 32 registers as four 32 × 32 register files
(152,000), plus a scheduler, decode and memory interface not yet designed
(assumed 20,000–40,000): about **250,000–270,000 parts**. The largest
scenario a browser opens today is about 90,000–100,000 parts at
1.1–1.25 GB. Busy every cycle: about 0.4–0.5 s per cycle natively (2
cycles per second; about 1 in a browser) and about 20 MB of history per
cycle (1 GB after about 50 cycles). Each further warp adds another 152,000
register-file parts.

**Compact Volta-shaped SM** (4 sub-partitions × 16 FP32 lanes and 16
integer lanes, 64 KB of registers per sub-partition, 8 tensor cores), all
lanes busy, with today's compact forms: FMA lanes 64 × 6.3 ms = 400 ms,
integer lanes 11 ms, register files 64 × 0.2 ms = 13 ms; tensor cores, when
used, 8 × 118 ms = 950 ms. About **0.4–1.4 s per cycle: 0.7–2.4 cycles per
second** per SM. A kernel of 100,000 cycles: 12–40 hours; of a million:
5–16 days. This is below the evaluation's estimate of 10–40 cycles per
second for an SM.

**Compact blocks computed on host values, once per clock edge** (not
measured; an estimate from the engine's cost per event): the existing
example is the RV32IM core as one block, whose whole machine runs about
600 cycles per second at about 270 events per cycle. An SM built from a
few such blocks (one per sub-partition's lanes, register file and
scheduler), with perhaps 1,000–3,000 events per cycle at about 6 µs each,
would run about 50–150 cycles per second: a million-cycle kernel in 2–6
hours. A prototype must measure this before the SM's blocks are chosen.

## 2026-11-17 — Answer: are recordings needed?

Yes, for every GPU kernel, at every fidelity:

- **Browser, live.** Gate level: only slices fit (one lane, one register
  file, a 2 × 2 × 2 tensor core: 37,000–104,000 parts), and for tens of
  cycles before the history passes 1 GB. A whole gate-level SM does not
  open. Compact: a whole SM would run at about 1 cycle per second (today's
  forms) or 20–60 (host-value blocks, estimate) in a browser, where the
  games' compact machine ran at about 550 natively and was still recorded.
- **Recordings** (native run, a machine save per frame, the page replays
  and continues from any frame) carry over: compact history is small (the
  probes show no measurable growth), and a save holds state, not history.
  A GPU "frame" has no display to follow; it would be a chosen cycle
  interval or each kernel phase (an owner decision).
- **Recordings need native speed first.** With today's compact float
  units, recording one SM kernel of 100,000 cycles takes 12–40 hours, and
  campaign 3 needs dozens of runs. The SM's compact forms must compute on
  host values once per edge (the float reference already holds the
  arithmetic), as `Requantizer`'s compact form computes on known values,
  with the gate-level form as the proof of equality.

## 2026-11-17 — A middle level: plan

The owner wants the GPU visible deeper than Compact. Gate level is too
large for a browser at SM size on any machine (size times switching
activity, and WebAssembly's 4 GB address space), and Logic barely helps
the float units: they are built from word gates, so Logic keeps 25,141 of
the FMA's 36,791 parts and runs at 8.9 cycles per second against 6.3.

The units already have the right middle layer: their named steps
(`UNPACK_A`, `PRODUCT`, `SUM`, `NORMALIZE`, `RESULT`, …, § 7.2) and the
pipeline registers between them. Plan for a level between Logic and
Compact, called **Block** here:

1. Every part keeps its structure down to its steps; each step and each
   register runs as one part. A step runs its own compiled gate list, on
   delays proven on its gates when first built (the mechanism the bus
   routers already use), so its values are the gates' exactly, in four
   states.
2. Any subtree can be built at gates inside a Block build (a path rule),
   for example one lane of an SM.
3. GPU parts are designed with steps from the start, so the SM's
   scheduler, scoreboard, register banks and lanes open into steps.
4. Later, for speed: a step may compute on host values once per edge,
   proven equal to its gates (the level stays the same, only the steps'
   cost changes).

## 2026-11-17 — A middle level: prototype and test

Implemented as a prototype, not yet a visualizer preset:

- `step()` (`src/modules/float/FloatLogic.hpp`) asks the profile about the
  selector `float.step`; when the profile has a rule naming it and that
  rule gives Behavioral, the step is built by
  `circuit::detail::addGateListStep` (`src/components/GateListPartBehavioral.cpp`)
  as one compiled part, shared by identity (step type and name, its pins,
  and the enclosing unit's contract and parameters). Profiles that do not
  name `float.step` build steps exactly as before, whatever their general
  rules.
- `gpu_cost_probe … block` builds a part with the prototype profile:
  structural everywhere, `float.step` and register storage Behavioral,
  and optionally `--gate-subtree PATH` structural. `--compare` builds the
  gate-level part beside it, drives both alike and requires every output
  equal after every cycle. `Rig` gained a constructor taking a profile.

Results (native, random inputs every cycle, one probe at a time):

| Unit | Gate parts | Block parts | Compact parts | Gate cycles/s | Block cycles/s | Compact cycles/s | Block equal to gates for |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `FloatFmaPipelined<FP32>` | 36,791 | 68 | 1 | 6.3 | 188–215 | 159 | 65 cycles |
| `FloatFmaPipelined<FP16>` | | 60 | | | 428 | | 155 cycles |
| `FloatDivSqrt<FP32>` | | 44 | | | 592 | | 305 cycles |
| `FloatAdder<FP32>` | | 12 | | | 840 | | 155 cycles |
| `FloatToInt<FP32>` | | 1,496 | | | 1,450 | | 155 cycles |
| `FloatExecuteUnit` (RV32F) | 75,202 | 4,006 | 388 | 15.9 | 253–379 | 336 | 85 cycles |
| `TensorCore<2,2,2>` | 103,545 | 173 | 37 | 1.0 | 75–79 | 68 | 35 cycles |
| `TensorCore<2,2,2>`, `DOT_0_0` at gates | | 23,301 | | | 3.9 | | 25 cycles |
| `TensorCore<4,4,4>` | | 981 | 213 | | 9.8–11.7 | 8.4 | 11 cycles (2.1 GB with the gate twin) |

Wire history at Block (long runs): FMA 2.7 KB per cycle (gates: 7,520),
`TensorCore<2,2,2>` 16 KB, the execute unit 34 KB. `FloatToInt` has no
steps, so Block keeps its word gates (1,496 parts).

Existing tests after the change (the `step()` path for other profiles is
unchanged): `GateListCompactEquivalenceTest`, `FloatFmaPipelinedTest`,
`FloatExecuteUnitTest`, `FloatFmaPipelinedFp32ScenarioTest`,
`FloatDivSqrtFp32ScenarioTest`, `DotProductUnit4ScenarioTest`,
`TensorCore2ScenarioTest`: pass.

What this shows:

- **Depth:** Block shows each unit as its algorithm (the FMA as 3
  unpacks, mode, product, sum, zero rules, specials, normalize, rounding
  bits, result and its pipeline registers) at 30–600 times fewer parts
  than gates, and stays exactly equal to the gates.
- **Speed:** about the same as Compact (both run compiled gate lists),
  30–80 times faster than gates. So Block answers how deep the browser
  can look, not how fast a large SM runs: 64 busy FMA lanes at Block cost
  about 0.3 s per cycle, as in Compact. Step 4 of the plan (steps on host
  values) is still needed for SM-sized runs, and must be measured.
- **A slice at gates** inside Block works and stays equal (one dot-product
  unit at gates: 23,301 parts, 3.9 cycles per second).

Scenario coverage: of the 84 step types Block runs as single parts (about
30 kinds at their sizes), 82 appeared opened to gates in an existing
scenario (each float unit's scenario opens at Gate); the two others were
in `tensor-core-4` only, which opens in Compact. The new
`dot-product-pipelined-4` scenario covers them
([fixes record](2026-11-17-part1-part2-fixes.md)).

Not done: Block as a visualizer preset (menu, saved layouts per profile,
WebAssembly, scenario tests), the choice of which non-float building
blocks are single parts at Block, steps outside the float units, delay
proofs at load time in the browser (1–8 s native per unit kind, likely
2–3 times longer in WebAssembly), and a test that runs Block against gates
for every unit in CTest. The identity of a shared step program assumes a
step's gates depend only on what it names; `--compare` checked that only
for the units above.

## 2026-11-18 — The speed step measured: FMA lanes on host values

Replaces the estimate "50–150 cycles per second" of 2026-11-17 with
measurements of its largest term (the FMA lanes), and finds the next
costs. Owner decision D1 of the
[roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md) (2026-11-18).

**Prototype.** `gpu_lanes_probe` (`tools/gpu/HostLanesProbe.cpp`, a
measuring tool, not a catalog form) holds `FmaLanesHostPrototype`: one
part for one lane or for N lanes sharing one instruction (RM,
NEG_PRODUCT, NEG_ADDEND, VALID_IN). At each rising clock edge it computes
each lane's result with Part II's reference (`fp::fusedMultiplyAdd`, the
owner of the rule) and moves a queue of `latency` slots (4 for FP32, 6
for FP16); between edges it does nothing. It publishes on the delay table
proven on the gates (taken from today's compact form), without the timing
twin. After reset the gates' registers hold 0 and the outputs during the
fill are what the rest of the datapath makes of those zeros; the
prototype takes these constants once from the gate list. An unknown input
makes that lane's result wholly unknown (more X than the gates, never
less, the compact systolic array's rule). Modes: `gate` (N structural
FMAs), `gatelist` (N of today's compact FMAs), `host` (N one-lane
prototypes), `warp` (one N-lane prototype); `--compare MODE` drives a
second build alike and requires every output equal after every cycle.

**Equal to the gates** (random operands, a quarter of them special:
zeros, infinities, quiet and signalling NaNs, subnormals, the normal
range's edges; random RM 0–7, NEG_* and VALID_IN; from the reset edge on,
the fill included; no setup violations):

| Check | Cycles compared |
| --- | ---: |
| `host`, 1 lane, FP32, against `gate` | 1,005 |
| `host`, 1 lane, FP16, against `gate` | 1,005 |
| `warp`, 2 lanes, FP32, against `gate` | 505 |
| `warp`, 32 lanes, FP32, against `gatelist` (32 compact FMAs) | 1,005 |
| `warp`, 32 lanes, FP16, against `host` (32 one-lane parts) | 2,005 |

Not checked: unknown inputs, a reset in mid-run, saving and restoring a
machine (the prototype declares no saved state), timing against the twin.

**Speed** (native, `build-accel` Release, every lane busy with new random
operands every cycle, one probe at a time; load average about 3):

| Form | Lanes | Parts | Cycles/s | Lane-cycles/s | Events/cycle | Evaluations/cycle |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `gatelist` (today's compact) | 1 | 2 | 176 | 176 | 28 | 7.1 |
| `gatelist` | 32 | 33 | 5.5 | 177 | 529 | 229 |
| `host` (one part per lane) | 1 | 2 | 132,716 | 132,716 | 28 | 7.2 |
| `host` | 32 | 33 | 3,922 | 125,510 | 533 | 233 |
| `warp` (one part) | 1 | 2 | 73,612 | 73,612 | 28 | 7.2 |
| `warp` | 16 | 2 | 2,463 | 39,408 | 208 | 52 |
| `warp` | 32 | 2 | 437 | 13,986 | 401 | 100 |
| `warp` | 64 | 2 | 63 | 4,012 | 785 | 196 |
| `warp`, FP16 | 32 | 2 | 427 | 13,669 | 403 | 100 |
| `warp`, no delay table (diagnosis) | 1 / 32 / 64 | 2 | 155,813 / 4,454 / 2,533 | 155,813 / 142,518 / 162,136 | | |

Findings:

1. **One host-value lane is about 750 times faster than today's compact
   FMA** (132,716 against 176 cycles per second), and 32 lanes as 32
   parts cost 255 µs per cycle: the FMA lanes of a Volta SM (64) would
   cost about 0.5 ms per cycle instead of 400 ms.
2. **A wide part is penalized by the engine, not by its arithmetic.** One
   part holding the whole warp is 9 times slower than 32 one-lane parts,
   and 64 lanes in one part 40 times. Without the delay table it is linear
   (about 150,000 lane-cycles per second at every width). Two causes in
   the engine: every input change schedules its own evaluation of the
   part, with no merging of evaluations at the same time
   (`src/basic/Wire.cpp:129`; 100 evaluations per cycle for 102 inputs),
   and each evaluation's delay bookkeeping visits every output against
   every input (`BasicComponent::evaluateAt`), so the cost grows with the
   square of the pins. Until that changes, GPU compact parts should be
   narrow (a lane, or a few) rather than one part per warp.
3. **The timing twin is the compact ALU's cost.** `gpu_cost_probe
   rv32i.alu compact`: 4,719 cycles per second with its twin, 101,782 with
   `CIRCUITSIM_NO_DELAY_TWIN` (same 17.8 events per cycle: 11.9 against
   0.55 µs per event). The compact register file does not depend on it
   (6,802 against 5,772 cycles per second, about 6 µs per event either
   way); its cost is not yet explained.

**An SM, re-estimated from these parts** (estimate; 4 sub-partitions with
16 FP32 and 16 integer lanes each, every lane busy, a 32 × 32 register
file per lane as on 2026-11-17, scheduler and memory not yet designed):

| Term | 2026-11-17 | Now |
| --- | ---: | ---: |
| 64 FMA lanes | 400 ms | 0.5 ms (host-value lanes) |
| 64 integer ALUs | 11 ms | 13.6 ms with twin; 0.6 ms without |
| 64 register files | 13 ms | 9.4 ms |
| Total, without tensor cores | about 420 ms (2.4 cycles/s) | 23.5 ms (about 43 cycles/s); 10.5 ms (about 95) without the ALU twin |

A million-cycle kernel then takes about 3–6.5 hours natively. The next
costs are the register file and, when used, the tensor cores (8 × 118 ms
with today's compiled lists; they need the same host-value method). Lane
parts, register files and ALUs computing at 1–10 µs per cycle would put an
SM at several hundred cycles per second, before the scheduler and memory.

## 2026-11-19 — Register file, engine bookkeeping and the tensor core

Three follow-ups from the 2026-11-18 findings, all uncommitted.

**Register file (`src/modules/storage/RegisterFileBehavioral.cpp`).** Its
cost per event was two copies of all registers on every evaluation (a
snapshot to detect a change, and a copy inside each read). Now a read
whose address bits are all known indexes the registers directly (the
mux-tree walk remains for unknown address bits), and the snapshot is taken
only when the state can change (reset not low, or a rising clock edge).
`gpu_cost_probe` on the compact 32 × 32 register file: about 6,800 →
about 44,000 cycles per second; equal to the gates for 2,005 cycles.
`RegisterFileWidth32Count32Test`, `RegisterFileFFIntegrationTest` and
`RegisterFileDocumentationTest` pass.

**Engine (`src/components/BasicComponent.cpp`).** The delay bookkeeping in
`BasicComponent::evaluateAt` visited every output against every input on
each evaluation. It now visits every output against the inputs that
changed (the same latest arrival and the same strict soonest time, so the
same published times). A 32-lane host-value FMA as one part: 437 → 3,984
cycles per second; 64 lanes: 63 → 1,203. Evaluations are still scheduled
once per changed input (`src/basic/Wire.cpp`), so one wide part remains
slower than one part per lane (125,510 lane-cycles per second); merging
evaluations at one time was not attempted.

Checks after the engine change: `PartDelayTablesTest` and 19 quick timing
and equivalence tests pass (DelayRuleSelection, SRAMCellTiming,
DFlipFlopTiming, SafeClockTiming, MemoryEndpointSafeClock,
MemoryStateTiming, MemoryFeedbackTiming, BinaryStartupTiming,
RegisterFileWidth32Count32, GateListCompactEquivalence, FloatFmaPipelined,
FloatExecuteUnit, MachineStateResume pong-short / smoke-long /
pong-short-compact, GameReplayScenario, GateInputCache,
DelayTwinIncremental, DelayTableChunks). **Not run:** DelayRuleTest,
DelayRuleStrictSettlingTest and SettlingBoundTest (about 3.5 hours
together) and the full suite.

**Tensor core on host values (prototype in `gpu_lanes_probe --unit
tensor2|tensor4`).** `TensorCoreHostPrototype` computes each output element
with `fp::voltaDotProduct` once per rising edge, through the same 3-slot
pipeline, on the delay table proven on the gates (no twin), with the
gates' fill values after reset; an unknown input makes only the elements
that use it unknown. Operands are K packed FP16 values per row and column
with a quarter special, C in FP32, a valid input three cycles in four.

| Unit | Checked against | Cycles equal | Today's compact | Host values |
| --- | --- | ---: | ---: | ---: |
| 2 × 2 × 2 | the gates | 305 | 63.5 cycles/s | 48,947 cycles/s |
| 4 × 4 × 4 | the compact gate list (the gates do not fit in memory) | 305 | 8.9 cycles/s | 14,845 cycles/s |

No setup violations; build 3–8 s; about 130–190 MB resident. The 4 × 4 × 4
host part is about 1,670 times faster than today's compact one, so eight
tensor cores add about 0.5 ms per SM cycle instead of 8 × 118 ms.

**Effect on the SM estimate** (estimate, same assumptions as 2026-11-18):
register files 64 × about 23 µs ≈ 1.5 ms instead of 9.4 ms, so the total
without tensor cores is about 15–16 ms with the ALU twin (about 65 cycles
per second) and about 2.6 ms without it (several hundred); tensor cores
add about 0.5 ms. Scheduler, memory and the operand network are not
included.

**Direction change (owner, 2026-11-19).** The owner is more interested in
seeing the GPU's components in depth than in raw Compact speed. Compact
speed work pauses here; the next topic is how a GPU is shown (which level
is the main view, a tiny gate-level configuration, opening a recording at
a deeper level). These measurements remain the basis for what can run
live and what needs a recording.

## 2026-11-19 — What "behavioral" runs today (audit)

Owner question: the intended meaning of behavioral was "computes on host
values"; what do the behavioral forms run? Read from source:

- **Host values (word arithmetic):** registers, state bits and flip-flop
  cells (`registerStep`), the register file, the behavioral memory devices
  (native arrays), the RV32I single-cycle and baseline-pipeline behavioral
  cores and their decode and status blocks (`.behavioral.direct`), the
  systolic array and the plain requantizer.
- **Hand-written, bit by bit:** the chapter 2 ALU units and adders
  (`WordBehavioral` on `ALUValueModel`): host code that keeps the gates'
  Boolean factoring per bit so unknown and floating bits come out as the
  gates give them.
- **The part's own gate list** (`createGateListPart`, `GateListModel`,
  `GateListCompact`): every float unit, the dot products and tensor cores,
  the RV32F execute unit, the MAC cell and pipelined requantizer, the array
  multiplier, the M unit, the cache controller, the games machine's compact
  RV32IM core, the bus, bridge and device bus, counters and FIFOs, and 34
  small parts with no form of their own (decoders, SRAM periphery, adder
  cells, multiply and divide steps, RV32IM decode, pipeline coordinator).

Gate lists came in with the cache controller (2026-10-19, "revised from a
hand-written behavioral cache"): a hand-written copy would restate every
rule, including four-state handling, and each change would be made twice;
the gate list keeps one owner and equals the gates by construction. Against
gates it removes one event and one wire history per gate and publishes on
the proven delay table; it still evaluates the gates (FMA: 25 times faster
than gates, against 750 for host values).

Open for the owner: whether host values become the rule for compact forms
(at least for the GPU), accepting that an unknown input bit makes the
result unknown where the gates might still give a known bit.

## 2026-11-19 — Owner principle and a proposed rule for compact forms

Owner: a behavioral implementation must mimic its structural one in delays
and behaviour as accurately as possible. Proposed rule (not yet agreed):
value source and timing source are separate choices.

- **Values, exact in four states.** Host values when every input (and
  state) bit is 0 or 1; when an operand has an unknown or floating bit,
  that result is computed by the part's gate list instead (per pipeline
  slot, since a slot depends only on its own operands). Then no X rule
  needs relaxing. To be checked per part: that the pipelined gates' result
  equals the unpipelined gate list's for the same operands.
- **Cycle behaviour, exact.** Same latency, valid bits, enables, reset fill
  values and reset rule, checked cycle by cycle against the gates,
  including a reset mid-run and unknown inputs.
- **Timing.** Always the delay table proven on the gates (worst case per
  arc, as static timing analysis). The timing twin adds data-dependent
  arrival (how far a carry really runs); keep it where a part's outputs
  depend on its inputs in the same cycle and the difference is measured to
  matter. For outputs that come from registers, the table's launch delay is
  expected to match the gates; to be measured.
- **Proof.** A new check compares when each output changes, not only its
  value, against the gates, and reports the differences.
- **Scope.** The accuracy rule is for every compact form, not only the
  GPU's. Known gaps in existing host-value parts: the RV32I single-cycle
  execute stage makes every output unknown when any input has an unknown
  bit; the systolic array and the plain requantizer make a result wholly
  unknown for a partly unknown operand; no host-value part has a check of
  when its outputs change against the gates. Gate-list parts are exact in
  values already; converting them is for speed only. A change to a part
  inside the games machines changes their published saves.
- **Where.** By cost: the GPU's hot parts first (FMA, tensor core, ALU,
  register file, special functions, address units); gate lists stay
  elsewhere until a measurement says otherwise.

## 2026-11-19 — Policy reconsidered from scratch (replaces the timing point of the proposed rule)

Owner question: is this an accuracy-against-time trade-off? Only for timing
inside a cycle:

- **Values and cycle behaviour:** no trade-off. Host values with the gate
  list for operands holding unknown or floating bits give the gates' values
  in all four states; the gate-list path runs only while such bits are
  present.
- **Timing inside a cycle:** a real and steep trade-off. The timing twin
  walks the part's gates on every change, so a host-value part with a twin
  is expected to run at about the speed of today's gate-list compact form
  (not measured): data-dependent arrival costs the whole speed-up (the
  compact ALU: 21 times).
- **What that timing changes:** with the clock certified on the proven
  table, not what any register holds at any cycle, only where in the cycle
  an output edge appears and whether a near-limit setup case is reported
  (the table's worst case reports it in every case; a data-dependent
  arrival only when this data is slow). Exceptions: self-timed parts and
  handshakes, where timing can change behaviour. Neither the twin nor the
  table shows the gates' glitches.

Proposed policy (not yet agreed), for every compact form, GPU or not:

1. Contract: the gates' values in four states at every cycle, the gates'
   cycle behaviour, and each output change inside the gates' proven delay
   range, with the clock certified on that range. Implementation free
   (host values, bit by bit, gate list), proven by tests against the gates.
2. Data-dependent timing is the deep levels' job (Block, Gate, the unit
   replay of the visualization record), not Compact's. Where the twin
   exists it becomes an explicit build-profile choice, not a per-part
   default; self-timed parts keep exact timing or prove that behaviour does
   not change.
3. GPU parts: host values with the gate-list path for unknown bits; delay
   table, no twin.
4. Non-GPU: fix the known unknown-bit gaps (RV32I single-cycle execute,
   systolic array, requantizer; not in the games machines); leave gate-list
   parts as they are; the games machines keep their twins until a
   re-recording is needed for another reason. Speed conversions only when
   wanted (the compact RV32IM core is the main candidate).
5. Checks before adopting: twin on and off give the same cycle outputs on
   the short games and the timing tests; each table-timed publication lies
   inside the range the gates' own arrival falls in; the FMA's unknown-bit
   path equals the gates.

## 2026-11-19 — Evaluation of the existing behavioral models

Owner: evaluate what exists (strong, necessary, needs a fix, redundant) and
whether it serves the GPU; no new ideas. Read from source; one measurement.

**Measured:** `gpu_lanes_probe gatelist` (one FP32 pipelined FMA, 200
cycles): 155 cycles/s with its twin, 176 without. The twin costs about
0.8 ms per cycle here against about 5.7 ms for the gate list itself. This
corrects the 2026-11-19 policy section above: a host-value part with a twin
is not expected to fall to the gate list's speed; for the FMA, the twin
alone would allow about 1,300 cycles/s (estimate from these two numbers).

| Model | Where | Verdict |
| --- | --- | --- |
| Delay table (`PartDelays`, proven by `part_delay_tables`, given by the catalog) | every compact part | strong, necessary |
| Timing twin (`DelayTwin`, attached by the catalog) | compact parts with a table, except `NoGateList` (whole cores, the register file, self-timed memories, the largest arrays) and clocked SRAM | strong (data-dependent timing), necessary under the owner's accuracy rule; cost measured 0.2 ms per cycle (ALU), 0.8 ms (FMA) |
| Table only, by decision | whole cores, `rv32i.register-file` ("no gain"), clocked SRAM ("3 to 40 times slower for no gain") | necessary; existing precedent |
| Hand-written host values | registers, register file, memories, RV32I behavioral cores and stages, systolic array, requantizer | strong and necessary (memories past 4,096 cells have no gate form); needs a fix: coarser unknown bits than the gates in the RV32I single-cycle execute stage, the systolic array and the requantizer |
| Hand-written bit by bit (`ALUValueModel`) | chapter 2 ALU units and adders | strong (exact in four states, fast without its twin); costly to maintain, keep |
| Gate list (`GateListModel`, `createGateListPart`) | float units, tensor cores, MAC, M unit, cache controller, compact RV32IM core, bus, FIFOs, counters | strong (exact, one owner of the rules), necessary; about 25 times faster than gates for large arithmetic, so slow at SM scale |
| `GateListCompact` (values from the twin's own walk) | 34 small combinational contracts; chosen only by exact path or a parent | overlaps with the gate list: a second engine for small parts; not needed for the GPU |
| Block steps (`addGateListStep`) | float units, prototype | necessary for depth; not yet a preset |
| Declared state (`stateSupport`) | every leaf | strong, necessary |

For the GPU: the table, twin, table-only precedent, host values (the FMA
and tensor prototypes are this model, calling the `fp::` reference as the
RV32I stages call `alu_value`), the gate list for control parts, Block
steps and declared state all apply unchanged. The host-value prototypes
carry the same coarse-unknown gap as the existing host parts.

## 2026-11-19 — Correction: the unknown-bit "gap" is a declared contract domain

Replaces the "needs a fix" verdict for hand-written host values in the
evaluation above. Before fixing, the source shows that coarser unknown bits
are not an oversight in three parts: every catalog contract declares a
semantic domain, `four-state` or `known-binary`, and its equivalence
evidence covers only that domain. `known-binary` is declared for about 20
contracts: the requantizer and systolic arrays; the RV32I ALU (structural
and compact); the RV32I memory lanes, memory request, decode and control,
execution status, register file, single-cycle stages, single-cycle core and
system, five-stage and baseline cores; the RV32IM and RV32IMF decode,
execute stages, coordinator and cores; the FF memory word, bank and memory.
`docs/reference/rv32i-single-cycle-stages.md` states that the compact stages
"directly model each stage; they do not instantiate hidden gates" and are
checked on "settled known-binary checkpoints after reset", and
`rv32i-single-cycle-documentation-notes.md` says the same for the core.
A gate-list path for unknown bits would contradict that stated design.
Fixing is therefore an owner decision on the domain, not a local fix; work
paused to ask.

## 2026-11-19 — Owner decision: keep known-binary

The `known-binary` domain stays as declared; no code changes. This
withdraws the unknown-bit fix of the proposed rule and of the evaluation
above. GPU parts computing on host values (the FMA lanes and the tensor
core when they become catalog forms) are declared `known-binary` the same
way: equal to the gates for known inputs after reset; with unknown inputs
they may show X where the gates still know a bit, never the reverse.

## 2026-11-19 — Correction to the known-binary list

The list in "Correction: the unknown-bit gap is a declared contract
domain" names the RV32I register file; it is registered `four-state`
(`src/modules/storage/RegisterFile.cpp`). The `known-binary` entry there is
the RV32I pipeline registers (`addFamilyPair` in
`BuiltinComponentCatalog.cpp`). The full inventory is in
[the behavioral implementations guide](../guides/behavioral-implementations.md).

## 2026-11-19 — The long timing tests after the engine change

`build-accel`, one at a time, each under a 2.5 GB memory scope:
DelayRuleTest passed (3,251 s); DelayRuleStrictSettlingTest passed
(2,877 s); SettlingBoundTest was killed by its scope's memory limit after
about 20 minutes (2.4 GB peak; the host was unaffected) and has not
completed. It needs a run with more free memory. The full suite was not
run.

## 2026-11-20 — Owner decisions: Block adopted

- Block becomes a real level next to Gate, Logic, Visual and Compact,
  named "Block". Not built yet: no visualizer preset, no profile beyond the
  float units' `float.step` rule.
- Which parts are single parts at Block is settled per GPU unit when that
  unit is designed (plan point 3), not for the whole catalog now.
- Still open: whether Block steps ever compute on host values (plan
  point 4), what a GPU frame is, and what runs live versus recorded.

## 2026-11-20 — How close the delay forms come to the gates (measured)

Owner question: are the cheaper forms' timings and results almost equal, and
is the twin worth its cost? `build-accel/tests/DelayRuleTest --report PART`
(100 situations of each kind; the gates' settling time as a share of the
compact part's, averaged over outputs both changed), run once with the twin
and once with `CIRCUITSIM_NO_DELAY_TWIN=1`, each under a 1.5–1.8 GB scope:

| Part | Typical, twin | Typical, table only | Worst case, both |
| --- | ---: | ---: | ---: |
| `rv32i.alu` | 88% | 50% | 86% / 88% |
| `float.fma.fp16` | 80% | 46% | 87% |
| `float.add.fp32` | 81% | 46% | 82% |

- Both ways: 0 rule breaks; no compact output ever changed before its
  gates'; every final value equal. Table only, a compact output arrives on
  average about twice as late as the gates settle, because the table waits for
  the slowest path even when the data settles sooner; on worst-case data the
  two forms are equally close. With the twin it arrives 12–20% late.
- What this means at a clock edge: the period is set from the slowest path,
  so a table-only output still settles before the edge, and the values at
  every edge (what the behaviour view shows) are the same either way. The
  twin changes only when a wire changes between edges. Measured for values at
  edges only on the FMA lanes (1,005 cycles) and the tensor core; not for a
  whole SM.
- Cost (earlier sections): an FMA lane on host values runs 132,716 cycles
  per second on the table, about 1,200 with a twin (estimated from the
  twin's 0.8 ms per cycle), 176 as a gate list; the ALU 101,782 vs 4,719.

## 2026-11-20 — Owner: behavioral decisions deferred

"Let's just do the GPU parts as we have done before, we will come back to
the behavioral decisions later." GPU parts get compact forms as the
catalog builds them today (gate lists or host-value rules, with the
catalog's tables and twins); whether GPU compact parts drop the twin,
compute on host values, or become Block steps on host values is not
decided and is revisited later.

## Open

- Owner decisions: whether Block steps compute on host values; what the
  browser shows live and what as recordings; what a GPU frame is; how a
  GPU is visualized in depth (2026-11-19). Block adopted 2026-11-20.
- Whether the host-value FMA and tensor core become the catalog's compact
  forms (a hand-written rule with an equivalence test in CTest); whether
  GPU compact parts keep the timing twin.
- SettlingBoundTest after the engine change (stopped by its memory cap, 2026-11-19); the full suite.
