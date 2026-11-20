# Fixes after the Part I and II evaluation

Started: 2026-11-17. Status: open. Code state: `alpha` at `2785081` plus
uncommitted work (the delay-twin change of 2026-11-16, the evaluation
record, and the moves of the array multiplier and the pipelined bus to
chapter 5).
Source: [evaluation record](2026-11-16-part1-part2-evaluation.md), items
M1–M4, S1–S9 and H1–H3.

## Summary

M2 is done: 5 compiled programs and 5 new tests for the RV32IMF core and
the machines' RV32IM configuration, including a gate-level run and a
cancelled running divide. They found a deadlock in the RV32IMF core (a float
reader directly behind its load), fixed with a float load-use stall in
decode. M3: the tensor core in two stages (152 ticks). M1: every SRAM and
DRAM accelerator machine certified at 4,254 ps. M4: a word per copy step.
Campaign 1's 16 unit runs were rerun on the fixed hardware: 16 × 16 unit
against the CPU alone (SRAM) 168× on the matrix multiply, 87.5× on the
CNN, 20.3× on the MLP (was 107×, 57×, 14×). Saved layouts refilled, the
Pages build and the affected browser checks pass. Not yet run: the full
suite and `TensorCore4ScenarioTest` (memory). The "should fix" items
follow.

## 2026-11-17 — Owner decisions and plan

The owner accepted every recommendation of the evaluation's fix plan:

- **M1** (accelerator machine clock): split the activation path with one
  register; for the two pipelined arbiters that meet, measure a register
  between them against the plain (non-pipelined) arbiter at that place and
  keep the cheaper in cycles.
- **M4** (copy engine): whole-word transfers now; overlapping copies with
  computing, and several requests in flight, later with the GPU's memory
  protocol (evaluation P5).
- **S6**: a reserved dynamic rounding mode traps, as RISC-V and
  `rv32f::step` require.
- **S8**: 2 × 2 max pooling is dropped (recorded, not built).
- Campaign 1 is rerun after M1 and M4, so § 6.6 matches the hardware.

Order: the "must fix" items first (M1–M4). With M2 the owner asked for
more programs for the RV32IMF core and the other new cores. Every heavy job
runs alone, under a memory cap below the host's free memory.

"New cores" here means the configurations that no program test covered:
the RV32IMF core (§ 7.7), and the RV32IM core as every machine builds it
since 2026-11-13 (`multiplier=array`, `overlapped_fetch=1`), which ran
only inside whole machines (games, accelerator programs) and never under a
per-commit check against the instruction reference.

## 2026-11-17 — M2: programs for the new cores, and a deadlock they found

**Harness.** `src/tests/RV32IMFTests.cpp` now runs any program on any core
configuration: memory that refuses a request in a random quarter of the
cycles and answers after 0–2 (fetch) or 0–5 (data) cycles; every commit
compared with `rv32f::step` (PC, instruction, integer and float registers,
halted/trapped/cause), then `fcsr` and the whole memory at the end. A
`fast_fetch` program gets an instruction memory that takes the next fetch
in the cycle an answer is taken (two in flight, as the pipelined bus);
without it no instruction can sit directly behind another after a stall.

**Programs.** `tests/fixtures/rv32f/`, built by
`tools/rv32f/build-programs.py` (pinned xPack GCC 12.4.0; the script fails
if a program lacks the instructions it exists for):

| Program | Target | Instructions run | What it exercises |
| --- | --- | ---: | --- |
| `fkernels` | RV32IMF, `-ffp-contract=fast` | 1,590 | Dot product, Horner polynomial, Newton reciprocal, 4 × 4 product; all four fused instructions |
| `fsort` | RV32IMF | 1,187 | Insertion sort of special values (flt, fle), fmin/fmax with NaN and signed zeros, sign injection, fclass |
| `fconvert` | RV32IMF | 1,158 | fcvt.w(u).s in all five static modes incl. saturation, fcvt.s.w(u) under each dynamic mode, flags per value |
| `fflags` | RV32IMF | 399 | Each of the five flags alone, accumulation, fcsr = frm and fflags, 1/3 rounded down and up |
| `imuldiv` | RV32IM | 5,498 | Matrix product, 64-bit products (libgcc), Euclid, modular powers, division by constants, division edge cases |

Each returns the number of its own failed checks; the test requires 0.

**Tests added** (CTest; registry headless set):

- `RV32IMFRandomProgramTest`: 24 random programs (160 instructions after
  a prologue loading 16 special values into the float registers), half on
  the machines' configuration; 262 s.
- `RV32IMFDiscardTest`: float instructions behind a taken branch and behind
  an illegal instruction; a divide **running** when an older load faults
  (the test checks that `FLOAT_UNIT` is busy while `CANCEL` is high, on the
  overlapped-fetch core with fast fetch: with plain fetch a divide never
  directly follows the load); a float reader directly behind its `FLW`;
  86 s.
- `RV32IMFCompiledProgramTest`: the five programs on the RV32IMF core, and
  `fkernels` again on the machines' configuration; 219 s.
- `RV32IMMachineCoreProgramTest` (label `rv32im`): `imuldiv` and 8 random
  integer programs on the RV32IM core with `multiplier=array`,
  `overlapped_fetch=1`; 88 s.
- `RV32IMFGateLevelTest` (label `slow`): the hand-written program, one
  random program and the four discard cases on the core built from gates
  (the busy cancel included); 304 s, 0.71 GB. The evaluation's "the
  gate-level core never runs a program" is closed.

**Deadlock found and fixed.** `fkernels` stopped after 475 commits: `flt.s
a5, fa4, fa5` sat in execute behind `flw fa5`, which never finished. The
memory stage never forwards a load's value (`FORWARD_RESULT_READY = NOT
MEM_READ`), so the reader waits in execute for a value that arrives only
when the load moves to writeback; and that wait (`EXECUTION_WAIT`) holds
every stage, the memory stage included, which then never takes its answer.
Integer readers never meet this because the decode stage's load-use check
keeps them one cycle back; nothing checked float sources. A float reader
that reaches execute directly behind its `FLW` deadlocks; the hand-written
program passed only because its fetch timing always left a gap. A minimal
case (`float load-use on a waiting load`) reproduces it. Campaign 2 part
D's RV32IMF runs (1.15 million instructions in the CPU-alone machine) did
not deadlock. The likely reason, not verified: fetching from SRAM through
the bus never delivered a reader directly behind its load. A faster
instruction path (FF memory, a cache) would have exposed it.

Fix: `FloatLoadUseHazard` (`FLOAT_LOAD_USE` in the RV32IMF decode stage),
ORed into `LOAD_USE_HAZARD` through a new optional hook of
`buildDecodeBlueprint`. The RV32I and RV32IM decode stages pass no hook and
are unchanged. It compares the float sources (rs1, rs2, rs3, FSW's data)
with the RD of the load in ID/EX: an integer load with a matching number,
and register 0, also count (one cycle, never a wrong result). No delay
table or saved layout names the RV32IMF decode stage, so nothing was
regenerated. § 7.7 describes the stall; the core header's comment is
corrected.

**Checks.** The five new tests and `RV32IMFCoreTest` passed;
`BuiltinComponentCatalogInventoryTest`, `GateListCompactEquivalenceTest`,
`RV32IFiveStageCoreTest`, `RV32IMFiveStageCoreTest`,
`RV32IMCompiledProgramTest` and `RV32FInstructionOracleTest` passed after
the blueprint change. Campaign 2 part D's results stand (a deadlock stops
a run; it cannot change a result). Its RV32IMF cycle counts change only
where a reader sits in decode while its load is in execute, which the same
fetch timing makes rare; not rerun. Not yet run: the WebAssembly build and the full
suite.

## 2026-11-17 — M3: the tensor core in two stages

`TensorCore<4,4,4>` needed 262 ticks (`unit`), longer than the CPU's
certified 160. New `DotProductUnitPipelined<K>`
(`tensor.dot-product-pipelined.K`, K = 2, 4; gate-list compact form): the
dot product of `DotProductUnit<K>` built by the same function
(`buildDot`) with one `Stager` cut; the tensor core is built from it, with
`VALID` through a middle register. D now appears three edges after its
operands (was two); a step can still start every edge.

Cut placement, measured with `float_experiment --cost` (a temporary
switch, removed), unit / 4 × 4 × 4 core:

| Cut | Pipelined unit | Tensor core |
| --- | ---: | ---: |
| A: after the largest top (registers every summand and the largest top) | 154 | 162 |
| B: after the sum and the special-value bits | 204 | 208 |
| C: as A, with each summand's distance below the largest top and the result's top T found before the register (built) | 144 | 152 |

C moves an 11-bit subtraction per summand and one addition into the first
stage (new step `DotProductDistances<K>`; the second stage's sum step is
`DotProductAlignedSum<K>`, a separate type, since its pins differ). The
plain `DotProductUnit<K>` is unchanged: its stored tables equal a fresh
proof from its gates in all three profiles (`part_delay_tables --check`).
The unit's own table (`unit`): setup 120 ticks, clock to D 142.

Cost (`float_experiment --cost`, `unit`): pipelined unit 26,219 gates
(+4,382, 201 registered bits); tensor core 451,919 gates (+18 %), period
152; multiply-adds per tick per 10⁶ gates 0.64 → 0.93. Against the int8
systolic array: 11.3 times the gates, 3.3 times the period, 9.3 times less
work per gate and tick (was 9.5, 5.7 and 13.6). The RV32IMF core is
174,812 gates (+173, the float load-use check of M2).

Tables: `tensor.dot-product-pipelined.2/.4` proven with
`part_delay_tables --clocked --profile=unit|embedded|desktop --write …`
for these two contracts only and merged after `tensor.dot-product.4` in
the three generated files (13 s and 0.19 GB per profile; the whole-catalog
run is avoided). Tests: `TensorCoreTest` now first runs both pipelined
units, gates and compact, 300 dot products at one per edge (each D one
edge later against the model), then the tensor cores with the three-edge
latency; passed (235 s, 0.37 GB). The tensor-core scenarios now have five
rows (results at edges 3 and 4); their example rows, saved layouts and the
browser checks are redone with the WebAssembly build. § 7.8 and § 7.9
updated.

## 2026-11-17 — M1: the accelerator machine's clock

**The activation path.** The analyzer's critical path for the unit machine
on the chapter-5 bus (`embedded`, 5,518 ps) confirmed the evaluation's
reading: `SEQUENCER` MATMUL_ACTIVE → `BUFFER_PORTS` ACC_ADDR →
`ACC_BANK_0` read → `REQUANTIZE_0` → `LANE_0` → `ACT_BANK_0` write data,
in one cycle. The requantizer alone settles in 4,082 ps, so a register
after it would not do; the cut is inside it.

- New `RequantizerPipelined` (`accelerator.requantize-pipelined`, gate-list
  compact form): the requantizer's gates built by the same function
  (`buildRequantize`) with the 48-bit product, SHIFT and RELU registered
  after the 32 × 16 multiplier. The plain `Requantizer` is unchanged (its
  stored tables equal a fresh proof in all three profiles). Tables for the
  new part proven for it alone and merged (`unit`: setup 37/8, clock to
  OUT 46).
- `MatrixUnit<N>`: the requantizers are the pipelined form; the activate
  engine gains `WRITE_RUN` and `WRITE_ROW` (RUN and the activation row one
  edge late), which drive the activation banks' write enable and address
  and the lanes' byte choice; `DONE` waits for the last write. A P-row
  ACTIVATE takes P + 1 edges. The engine's unused `ACT_ROW` output is
  removed.
- Result: the unit machine on the chapter-5 bus certifies at 4,254 ps
  (limit: the memory arbiter's held answer, the CPU's own path).

**The two pipelined arbiters.** Only the accelerator machine has a bus port
shared by two masters (`MEMORY.D_`: `CPU_D` and `MATRIX_DMA`; checked over
every `systems/*.json`), so only it has a bus arbiter. Both remedies were
built (temporary switches, removed) and measured on `demo-n4` (SRAM,
default bus):

| Bus arbiter | Certificate (`unit` / `embedded`) | Cycles | Unit's timed section |
| --- | --- | ---: | ---: |
| pipelined (before) | none | 42,111 | 2,621 |
| plain | 162 / 4,254 ps | 42,128 | 2,638 |
| pipelined, registered bridge between it and the memory's arbiter | 160 / 4,254 ps | 46,352 | 3,004 |

All three halted with status 0 and 10,147 instructions. Chosen (owner's
rule: the cheaper in cycles): the plain arbiter, +17 cycles (0.04 %).
`Bus.cpp` builds a shared port's arbiter plain on every bus.

**Certificates now** (`AcceleratorMachineTimingTest`, both profiles):
CPU alone 160 / 4,254 ps; unit machines with `MatrixUnit<4>` or `<16>` on
SRAM and DRAM, either bus, 162 (DRAM 84) / 4,254 ps; FF with the unit not
certified (the memory subsystem's pipelined arbiter in front of the
zero-wait FF endpoint, the games machine's FF case). The test marks the
SRAM and DRAM unit machines certifiable; it passed in `unit` and
`embedded` (72 s each).

Campaign 1's speedups were cycle ratios on machines without a certificate;
with every SRAM and DRAM machine now at the CPU's 4,254 ps, its ratios are
also time ratios. Campaign 1 is rerun after M4 (§ 6.6). Tests:
`RequantizerTest` gained the pipelined form (gates 400, compact 3,000
values at one per edge); `MatrixUnitTest` passed (gates and compact, same
cycles). § 5.2.4, § 6.1, § 6.4 and § 6.6 updated.

## 2026-11-17 — M4: the copy engine moves words

The copy engine moved one byte per step: a LOAD spent a cycle per byte
from its held word, and a STORE sent one bus request per byte. Owner
decision: whole words now; overlapping copies with computing, and several
requests in flight, come later with the GPU's memory protocol (P5).

Each step now moves k bytes, k = min(4 − memory address mod 4,
4 − buffer address mod 4, bytes left in the row), 1 to 4: one memory word
and one aligned group of four buffer bytes (banks 4g..4g + 3 of one row,
or one bias word). Changes in `MatrixUnit.cpp`:

- `copyEngine`: k from two 3-bit "room" values and the bytes left; the
  byte counter, memory address and buffer address advance by k; memory
  lane L and buffer lane m carry the same byte when L = m + delta (mod 4),
  delta = memory lane − buffer lane; outputs `LOCAL_DATA` (32 bits, the
  four buffer lanes' bytes) and `LOCAL_MASK` (the lanes written); a STORE
  takes `LOCAL_READ` (32 bits) and writes the step's bytes on their memory
  lanes with their mask.
- `BUFFER_PORTS`: write enables from the group and `LOCAL_MASK`; bank j
  takes byte j mod 4 (weight banks' data and the lanes' `COPY_BYTE`).
- `BIAS`: a 32-bit `BYTES` input, byte register k takes byte k.
- `STORE_SELECT`: four (N/4)-to-1 byte multiplexers; byte m is bank
  4g + m.

`MatrixUnitTest` (gates and compact, dense layers, convolution patches
with unaligned addresses, STORE scatter, errors) passed with the same
results and fewer cycles:

| Case | Before M4 | After |
| --- | ---: | ---: |
| `MatrixUnit<4>` dense 5 × 8 → 3 | 227 | 158 |
| `MatrixUnit<4>` convolution 6 × 5 × 2 → 3 | 980 | 677 |
| `MatrixUnit<8>` dense 9 × 40 → 7 | 1,412 | 800 |
| `MatrixUnit<16>` dense 9 × 40 → 15 | 2,378 | 1,280 |
| `MatrixUnit<16>` convolution 8 × 7 × 3 → 8 | 3,886 | 2,254 |

(The "before" column includes M1's extra ACTIVATE edge.) Clock
certificates unchanged after it: `AcceleratorMachineTimingTest` passed in
`unit` and `embedded`, every SRAM/DRAM machine at 4,254 ps. § 6.3 and § 6.4
describe the steps; § 6.6 waits for campaign 1's rerun.

## 2026-11-17 — Campaign 1 rerun

The 16 runs with a matrix unit were run again
(`tools/accelerator/run-campaign.py run --jobs 1`, each in a 1,600 MB
scope; the first campaign's results are kept in
`build-accel/campaign/before-2026-11-17/`). The four CPU-alone runs were
kept: that machine has no shared port and no matrix unit, and `demo-cpu`
gives the same 29,953 cycles and 8,198,979 events as before.
`run-campaign.py table`: every run halted with status 0, no setup
violation, and the reference outputs. The table's busy count now gives an
m-row ACTIVATE m + 1 edges (the two-stage requantizer).

Timed cycles, before → after:

| Run | Before | After | Change |
| --- | ---: | ---: | ---: |
| matmul 4 × 4, SRAM | 71,167 | 70,778 | −0.5 % |
| matmul 8 × 8, SRAM | 29,984 | 22,923 | −24 % |
| matmul 16 × 16, SRAM | 26,614 | 16,966 | −36 % |
| matmul 16 × 16, FF | 18,428 | 12,819 | −30 % |
| matmul 16 × 16, DRAM | 55,424 | 43,180 | −22 % |
| MLP 4 × 4, SRAM | 462,490 | 468,363 | +1.3 % |
| MLP 8 × 8, SRAM | 137,032 | 125,531 | −8 % |
| MLP 16 × 16, SRAM | 117,321 | 80,564 | −31 % |
| MLP 16 × 16, FF | 89,462 | 64,166 | −28 % |
| MLP 16 × 16, DRAM | 208,728 | 187,803 | −10 % |
| CNN 4 × 4, SRAM | 106,281 | 101,223 | −5 % |
| CNN 8 × 8, SRAM | 49,697 | 38,978 | −22 % |
| CNN 16 × 16, SRAM | 46,111 | 30,199 | −35 % |
| CNN 16 × 16, FF | 32,571 | 23,469 | −28 % |
| CNN 16 × 16, DRAM | 91,456 | 76,030 | −17 % |
| matmul 16 × 16, chapter-5 bus (3 layers) | 29,642 | 18,847 | −36 % |

Speedups at 16 × 16 on SRAM: matrix multiply 107.1× → 168.1×, MLP
13.9× → 20.3×, CNN 57.3× → 87.5×. Array busy share on the largest
16 × 16 layer: 6 % → 11 %; at most 20 % (8 × 8).

Two results that are not simply faster:

- The 4 × 4 MLP is 1.3 % slower: 28,833 small commands, each ACTIVATE one
  edge longer (M1), and small tiles gain little from word copies.
- `matmul-n16-ff`'s whole run grew from 254,409 to 309,168 cycles while
  its layers shrank. The untimed part (the CPU making operands) went from
  235,981 to 296,349 cycles; on SRAM (654,571 both times) and DRAM
  (1,703,725 → 1,703,681) it is unchanged. The CPU's data port passes the
  shared port's arbiter, plain since M1; the likely cause, not measured
  separately (the experiment switch was removed), is that the pipelined
  arbiter's same-cycle answer saved a cycle per access only on zero-wait
  FF. FF is not certified either way, so the choice in M1 stands.

DRAM now costs 2.3–2.6 times SRAM's cycles (was 1.8–2.1): the word copy
removed edges inside the unit, not the wait per request. § 6.6 is
rewritten with these tables; § 7.9's comparison with the int8 MLP now uses
80,564 cycles (25 times faster than RV32F, was 17).

## 2026-11-17 — Scenario, layouts, site and browser checks

- **A scenario M4 had broken.** `MatrixUnitScenarioTest` still expected
  STORE to write one byte per request, and failed when the visualizer
  built it ("STORE wrote a different number of bytes"); the earlier M4
  checks ran `MatrixUnitTest` but not this scenario. It now computes
  STORE's writes from the copy engine's step rule (§ 6.3): three writes
  for the 2 × 4 → 3 layer (0x15C lanes 0–2, 0x15C lane 3, 0x160 lanes 0–1),
  checks each written lane against the integer reference, and records
  the whole written word (checkpoints `store-0` … `store-2`, were
  `store-byte-0` … `-5`). § 6.4's example text follows. Passed in 12 s.
- **Scenario tests:** `MacCellScenarioTest`, `RequantizerScenarioTest`,
  `SystolicArrayWidth2ScenarioTest`, `MatrixUnitScenarioTest`,
  `AcceleratorMachineScenarioTest` (232 s), `FloatExecuteUnitScenarioTest`,
  `DotProductUnit2/4ScenarioTest`, `TensorCore2ScenarioTest`: pass.
  `TensorCore4ScenarioTest` not run: it needed 2.74 GB before M3 (Part II
  record) and the tensor core grew 18 %; a 2,400 MB cap stopped it (the
  cap, not the host), and only about 3.3 GB was free with the editor and
  the docs preview open.
- **Saved layouts.** `recalculate_layouts.py --fill-missing` (through
  `runpy` with `build-accel` first on the path), one scenario at a time:
  `tensor-core-2` (103,545 components, 217 s, 1.5 GB: the new
  `DotProductDistances<2>`, `DotProductAlignedSum<2>` and
  `DotProductUnitPipelined<2>` entries), `tensor-core-4` (213, the new
  `VALID_MIDDLE_REG`), `matrix-unit-4` (80,385, 332 s, 1.2 GB) and
  `accelerator-machine` (430, the `MatrixUnit<4>` profile entries).
  `check-static-layouts.py` on those four, `requantizer` and `mac-cell`: 0
  problems. The only removed lines are aspect ratios of parts whose pins
  changed.
- **Site.** `tools/build-pages.sh build-wasm-milestone` (one job, 2,800 MB
  cap): built in 1,609 s, peak 1.2 GB.
- **Browser and WebAssembly checks** (`run-web-tests.py`, against
  `build-wasm-milestone`): `DocumentationDiagramsBrowserTest`,
  `VisualizerScenarioBrowserTest`, `VisualizerScenarioWasmParityTest`,
  `RV32IMDeviceWasmParityTest`, `RV32IMDeviceBrowserTest`,
  `DeviceSystemFidelityBrowserTest`, `FloatWasmParityTest`: 7/7 pass.
- **Layout and catalog tests** (CTest, one at a time, 2,400 MB cap):
  `VisualizerStaticLayoutTest` (761 s; 163 s in the cost data) and
  `VisualizerProfileLayoutsTest` pass. `VisualizerScenarioCatalogTest`
  timed out at its 240 s limit in CTest; run directly, every one of its ten
  checks passes in 247 s in all, 221 s of it building each menu entry
  (the eleven chapter-5 machines about 13–15 s each, the accelerator
  machine 22 s, `tensor-core-4` 9 s). The host was loaded the whole
  afternoon (load average 6.4 on 4 cores, two of the editor's background
  `rg` file scans taking about 1.2 cores), which also explains the slower
  campaign and layout runs; the limit was not changed.
- **Not run:** `PartDelayTablesCompleteTest` (re-proves every `unit`
  table): the 2,400 MB cap stopped it after 34 minutes at 2.3 GB, before it
  finished; no larger cap was safe with about 3.1 GB free. The new
  tables were proven when generated, and `part_delay_tables --check` on
  the unchanged plain units passed (above). The full suite was not run, by
  the owner's choice.

## 2026-11-17 — Review of the local changes: missing scenarios

The owner asked for a review of every uncommitted change against the rule
that each catalog component gets a rich scenario of its own (roadmap
record, 2026-11-12). Found:

- `DotProductUnitPipelined<2>`/`<4>` (M3) and `RequantizerPipelined` (M1):
  new catalog parts seen only inside the tensor-core and matrix-unit
  scenarios; their compact forms named those as their scenario evidence.
- `RV32IMFFiveStageCore` and `FloatRegisterFile` (Part II): catalog
  components with no scenario at all. This session changed the core's
  decode stage (the float load-use stall).
- `BuiltinComponentCatalogInventoryTest` failed since M3: the new
  `DotProductUnitPipelined<K>` type names were not in its expected
  inventory (my earlier inventory check predates M3). Fixed, with
  `RequantizerPipelined`.
- A coverage check for the Block prototype
  ([budget record](2026-11-17-part3-simulation-budget.md)): of the 84 step
  types Block runs as single parts, 82 appear opened to gates in an
  existing scenario; the two missing were `DotProductUnitPipelined<4>`'s
  `DotProductDistances<4>` and `DotProductAlignedSum<4>`, now in
  `dot-product-pipelined-4`.

Added, each a `ComponentScenarioTest` with generated example rows, a menu
entry, saved layouts (`check-static-layouts.py`: 0 problems) and a page
section:

| Scenario | Opens in | Parts | What it shows |
| --- | --- | ---: | --- |
| `requantizer-pipelined` (§ 6.1) | Gate | 9,112 | The plain requantizer's nine examples, one per rising edge, and one row with the next operands waiting and `OUT` held |
| `dot-product-pipelined-2`, `-4` (§ 7.8) | Gate | 23,163; 36,007 | The paper's eight probes the same way |
| `float-register-file` (§ 7.7.2) | Gate | 44,045 | Writes to f1, f0 (an ordinary register) and f31, a write with `WE` low, three ports reading one register, reset |
| `rv32imf-core` (§ 7.7.3) | Compact | 5,830 | A nine-instruction float program, recorded by running the core (overlapped fetch, a memory answering in the next cycle) with every commit checked against `rv32f::step`: the float load-use stall, the FMA unit's and the divider's waits, each commit, the store of 5.25 and the halt |

Recording the core scenario showed two things worth knowing. With plain
fetch (two cycles per instruction) and no overlapped fetch, a reader never
sits directly behind its load, so the scenario uses `overlapped_fetch=1`.
And with base register `x1`, `flw f2, 4(x1)` stalled behind `flw f1`
(register number 1), the documented number-only comparison; the program
uses `x5`.

Checks: the five new scenario tests, `RequantizerScenarioTest`,
`FloatExecuteUnitScenarioTest`, `BuiltinComponentCatalogInventoryTest`,
`PartDelayTablesTest`, `ComponentCatalogSelectionTest` and
`VisualizerScenarioCatalogTest` (187 s) pass.

Site and browser: the first WebAssembly build failed (clang refused a
narrowing from `uint64_t` to `uint32_t` in the new dot-product probe
table that GCC accepted; the field is now `uint64_t`). Then
`tools/build-pages.sh` built (786 s, 1.4 GB peak) with the new example
rows (`requantizer-pipelined` 12, `dot-product-pipelined-4` 9,
`float-register-file` 7, `rv32imf-core` 14). Native against WebAssembly,
part names, timeline, checkpoints, example rows and final state:
`dot-product-pipelined-2`/`-4`, `float-register-file`, `rv32imf-core`,
`float-execute-unit` (`FloatWasmParityTest` given those aliases), and
`requantizer`, `requantizer-pipelined` (the same script with its float
filter removed, a temporary copy): pass. `VisualizerScenarioWasmParityTest`,
`VisualizerScenarioBrowserTest`, `VisualizerStaticLayoutTest` (470 s) and
`VisualizerProfileLayoutsTest` pass. Not run: `FloatWasmParityTest` over
all float scenarios (with about 2.5 GB free, `tensor-core-2` in both forms
would not fit a safe cap; it is unchanged and passed earlier today).

