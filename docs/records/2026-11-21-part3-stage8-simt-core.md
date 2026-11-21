# Part III stage 8: the minimal SIMT core

Started: 2026-11-21. Status: closed (2026-11-22). Code state:
`alpha` at `e7a6d7a`.

## Summary

Stage 8 of the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md):
the first GPU hardware. One sub-partition running one warp of the
Pascal-style binary (docs/reference/gpu-instruction-set.md), with the
mask stack; "ends with divergent kernels on hardware". The plan below is
agreed (decisions of 2026-11-21). 8a is done: the per-lane meaning has
one owner (`gpu::laneValue`) and the reference simulator records a
retirement trace. 8b is done: the integer lane, the FP32 lane and the slow
unit. 8c–8f are built and pass (2026-11-22): `GpuSimtCore` at (W 4, L 2,
R 16) and (W 8, L 4, R 32) runs the seven stage 8 kernels with GPU memory
and every warp's retirement sequence equal to the reference simulator's,
in compact form at both sizes and at gate level (W 4, SAXPY and Collatz).
Delay tables, the warp state view, lane scenarios and layouts, the site
chapter (§ 8) and the WebAssembly check followed (2026-11-22). The owner
then asked for the 32-thread core, Block and the core's scenario: done in
the [Block fidelity record](2026-11-22-block-fidelity.md). Closed.

## 2026-11-21 — Plan (proposal)

### What the core is

```
 instruction ──► fetch ──► decode ──► issue ─────────────► execute ─────────► write back
 memory (ROM)     PC        128-bit    stall counter        integer lanes       fixed-latency results
                  of the    word to    barriers SB0–SB5      FP32 lanes (FMA)   at their latency;
                  warp      fields     wait mask            slow unit (div,     variable-latency results
                                       mask stack, branch     sqrt, convert)    through an arbiter,
                                       operands: register    load/store unit    releasing their barrier
                                         file, constants,      to a memory
                                         special registers     endpoint
```

- **Parameters** (as every size elsewhere): warp size W, lanes L (a warp
  instruction takes W/L passes; Volta: 32 threads on 16 FP32 lanes),
  registers per thread R, predicates 7, mask-stack depth, instruction and
  constant memory sizes.
- **The timing contract is the instruction set's**: a fixed-latency result
  must be readable exactly its latency after issue (FFMA, IADD3, ... 4 cycles;
  IMAD, FMNMX 5), because the hardware, like Volta's, does not check them;
  the translator's stall counts rely on it. Part II's pipelined FP32 FMA
  already has Volta's 4 edges. Variable-latency results (memory, the slow
  unit, S2R, and every instruction without a measured fixed latency) count
  up a dependency barrier at issue and down at write-back; an instruction
  issues only when its wait mask's barriers are zero and its stall count has
  run out.
- **No hazard detection in hardware beyond the barriers** (Volta's way); the
  reference simulator's dependency check is what proves the translator's
  code safe.

### Sub-stages

| | Builds | Checked by |
| --- | --- | --- |
| **8a** Contracts and the meaning's owner | The core's pins and parameters; the pipeline and its latencies; contract IDs (`gpu.*`); the per-lane meaning of every opcode moved out of the reference simulator into one function (`gpu::lane_value`, the behavioral rule's single owner, as `rv32i::alu_value`); a retirement trace from the reference simulator (pc, active mask, registers written) | the reference simulator's tests unchanged |
| **8b** Lane units | Integer lane (IADD3, IMAD on Part I's array multiplier, LEA, LOP3, SHF, ISETP, IMNMX, SEL, MOV, POPC, FLO), FP32 lane (FFMA/FADD/FMUL from Part II's pipelined FMA, FMNMX and FSETP from its compare unit, FSEL), predicate unit (PLOP3), and a slow unit from Part II's parts (FDIV, FSQRT, MUFU.RCP/SQRT from the divide/square-root unit; I2F, F2I from the converters); each a family with gates and a compact form | every opcode against `gpu::lane_value` on edge and random values, gates and compact |
| **8c** Operand storage | Register file W threads × R registers, three reads and one write per pass; predicate file; special registers (lane, thread and block numbers); constant memory (bank 0) | contents against the reference simulator's after writes |
| **8d** Front end | Fetch from an instruction memory (128-bit words as two 64-bit halves), decoder (fields and control from the opcode table), issue control (stall counter, six barrier counters, wait mask), the Pascal-style reconvergence stack (SSY, SYNC, PBK, BRK, divergent BRA, EXIT) and the active mask | instruction sequences against the reference simulator's stack and mask, step by step |
| **8e** Load/store unit | Per-lane addresses, lanes served one by one through the chapter-3 memory endpoint (global and local memory), sizes and sign extension, write-back through the arbiter | loads and stores against the reference simulator with memory that answers after random waits |
| **8f** The core | `gpu.simt-core` assembled; a test bench that launches a kernel warp by warp (one warp at a time; no command processor yet); translated kernels: vector add, SAXPY, if/else, Collatz, dense, normalize, convolution and max pooling (division) | memory equal to the reference simulator's; the retirement trace equal, instruction by instruction; at gates for the small configuration, compact for W = 32; first cycle counts recorded |

Then, as for every part (D9): delay tables, scenarios with saved layouts,
a site page (a new GPU chapter), a WebAssembly check, focused tests and a
commit.

### Kernels and units by stage

| Kernel | Needs | Runs at |
| --- | --- | --- |
| vector add, SAXPY, if/else, Collatz | integer and FP32 lanes, branches, mask stack, global memory | stage 8 |
| dense | loops, FFMA | stage 8 |
| normalize, convolution, max pooling | FDIV/FSQRT, the division sequence (I2F, MUFU.RCP, F2I) | stage 8, if the slow unit is in (decision 3) |
| warp sum and ballot | SHFL, VOTE | stage 8 if included (decision 3), else 11 |
| stencil | local memory | stage 8 (through the endpoint) |
| block sum, histogram, tiled matrix multiply | several warps, BAR.SYNC, shared memory, atomics | stages 9–11 |
| tensor-core matrix multiply | tensor cores | stage 11 |

### Size (estimates from the budget record's measured parts)

| Configuration | FMA lanes | Integer lanes | Register file | Front end, slow unit, load/store (not designed) | Total |
| --- | ---: | ---: | ---: | ---: | ---: |
| W 4, L 2, R 32 (the roadmap's example) | 73,600 | 4,700 | 152,000 | 20,000–40,000 | 250,000–270,000 |
| W 4, L 2, R 16 | 73,600 | 4,700 | about 76,000 | 20,000–40,000 | 175,000–195,000 |
| W 4, L 1, R 16 | 36,800 | 2,400 | about 76,000 | 20,000–40,000 | 135,000–155,000 |

The stage-8 kernels use at most 15 registers (dense), so R = 16 suffices
here. Every gate-level option is above what a browser opens today (about
90,000–100,000 parts); in the browser the core would open at Block or
Compact, with any one unit at gates.

## Decisions for the owner

1. **Fixed latencies:** whether `LEA`, `IMNMX`, `FSEL`, `PLOP3` are fixed
   4-cycle instructions (realistic, unmeasured) or keep the strict rule
   (barriers). It decides which lane pipes must time their results.
2. **The gate-level configuration:** W 4 with L 2 or L 1, and R 16
   (recommended: W 4, L 2, R 16, so a warp instruction takes two passes as on
   Volta).
3. **Units in stage 8:** the slow unit from Part II's parts (recommended:
   in, so the division sequence and normalize run now); SHFL and VOTE
   (recommended: in, small at W 4).
4. **Register file:** flip-flop register files now and Volta's two banks
   of SRAM in stage 9 with the banked file (recommended), or SRAM from the
   start.
5. **Visualization in stage 8:** a capability view of the warp (pc, active
   mask, stack, barriers) and the retirement trace now, the behaviour panels
   in stage 9 when there are several warps (recommended); and whether the
   core gets a scenario at Block in the browser.

## 2026-11-21 — Owner decisions

- **Fixed latencies:** `LEA`, `IMNMX`, `FSEL`, `PLOP3` are fixed 4-cycle
  instructions, from Jia et al.'s §4.1 "most integer and single-precision
  instructions have a latency of 4 cycles" (not measured individually).
  Applied to the opcode table and the reference §4; the three GPU tests
  pass.
- **Sizes:** every size is a template parameter (2026-11-10). Instances:
  gates W 4, L 2, R 16; compact W 32, L 16, R 255 (the stage-8 kernels need
  at most 15 registers).
- **Units in stage 8:** the slow unit (FDIV, FSQRT, MUFU.RCP/SQRT, I2F,
  F2I from Part II's parts) and SHFL/VOTE are in.
- **Register file:** flip-flop register files now; Volta's two SRAM banks
  with the banked register file in stage 9.
- **Visualization:** a warp capability view (pc, active mask, stack,
  barriers) and the retirement trace now; behaviour panels in stage 9.
  A Block scenario of the core: when 8f exists.

## 2026-11-21 — 8a: the meaning's owner, the trace, the contract

**Code.** `include/gpu/GpuLaneValue.hpp`: `laneValue(instruction, a, b, c,
ps, pq, pr)` is the per-lane meaning of FADD, FMUL, FFMA, FDIV, FSQRT,
FMNMX, FSETP, FSEL, SEL, MUFU, IADD3, IMAD, LEA, LOP3, SHF, ISETP, IMNMX,
POPC, FLO, I2F, F2I, MOV and PLOP3, moved unchanged out of the reference
simulator, which now calls it (the hardware's compact lane units will too).
`ReferenceOptions::onRetire` receives one `Retirement` per issued warp
instruction: block, warp, pc, opcode, active and executing threads, issue
cycle, and every executing lane's values of the registers and predicates
written. Checks: `GpuAssemblerTest`, `GpuReferenceSimulatorTest` (new: the
SAXPY trace has one record per warp instruction and every lane's FFMA
result) and `GpuKernelListTest` pass.

**The core's contract** (design; built in 8b–8f):

| Unit | Contract | Inputs → outputs | Latency |
| --- | --- | --- | --- |
| integer lane | `gpu.lane.integer` | opcode fields, A, B, C, predicates → result, Pd, Pd2 | IADD3, LOP3, SHF, LEA, SEL, MOV, ISETP, IMNMX, PLOP3: 4; IMAD: 5; POPC, FLO: variable |
| FP32 lane | `gpu.lane.fp32` | as above | FADD, FMUL, FFMA, FSETP, FSEL: 4; FMNMX: 5 |
| slow unit (one per sub-partition, lanes served in turn) | `gpu.unit.slow` | opcode, A, B, start → result, done | variable (barrier) |
| register file | `gpu.register-file` (W, R) | three read addresses, one write (address, value, lane mask) per pass | write visible to a read in the next cycle |
| front end | `gpu.front-end` | instruction words, barrier releases → issued instruction, active mask | — |
| load/store unit | `gpu.load-store` | per-lane addresses and data → memory endpoint requests; results, barrier release | variable |
| core | `gpu.simt-core` (W, L, R) | launch registers, instruction and constant memory, a memory endpoint → done | — |

**The timing rule the pipeline must keep:** an instruction issued at cycle
t whose latency is n must have its result in the register file (or
forwarded) for an instruction issued at t + n; with W/L passes, pass k of
the producer and pass k of the consumer are both one cycle later per pass,
so the rule holds per pass. A variable-latency instruction raises its
barrier's count at issue and lowers it at write-back; an instruction
waiting on a barrier issues when the count is zero. Part II's pipelined
FP32 FMA (4 edges) fits the FFMA rule; IMAD's 5 cycles come from a
multiplier pipeline built in 8b.

## 2026-11-21 — 8b, first unit: the integer lane

`gpu.lane.integer` (`GpuIntegerLane`, `include/modules/gpu/GpuLanes.hpp`):
one combinational unit for IADD3, IMAD, LEA, LOP3, SHF, ISETP, IMNMX,
POPC, FLO, SEL, FSEL, MOV and PLOP3, from named steps (Block level):
DECODE, ADD3 (three negatable operands), LOGIC (an 8-input table per bit),
FUNNEL (a 64-bit shifter with Volta's clamping), LEA, COMPARE (signed by
flipping the sign bits), PREDICATE (ISETP's comparison and boolean
combination; PLOP3's table), MULTIPLY (Part I's array multiplier, signed
for IMAD.HI), POPCOUNT, LEADING_ONE (Part II's leading-zero counter) and
RESULT. 31,691 parts at gate level; the compact form is its compiled gate
list, as for Part II's units. FSEL sits here (a select) rather than in the
FP32 lane.

Tests (registry, labels `simulation;gpu`): `GpuIntegerLaneTest` sweeps 60
random instructions per opcode (random valid modifiers, edge and random
operands, random predicates) against `gpu::laneValue`, gates and compact,
the compact form also against the gates (780 vectors, 52 s); a first
standalone run with 150 per opcode (1,950 vectors) also passed.
`GpuIntegerLaneScenarioTest` records 15 rows. `BuiltinComponentCatalogInventoryTest`
lists the new type. `TestRegistryCoverageTest` was already failing on two
ordering differences unrelated to the GPU (the array multiplier's scenarios
and `RV32IMFCoreTest` in `tests/CMakeLists.txt`); the CMake lists now follow
the registry's order and it passes.

Not yet: delay tables for the new contract (regenerated once at the end of
stage 8), a saved layout and the site page.

## 2026-11-21 — 8b, second unit: the FP32 lane

`gpu.lane.fp32` (`GpuFloatLane`): FADD, FMUL and FFMA on Part II's
pipelined FP32 FMA (FADD as a·1 + b, FMUL as a·b + (−0, or +0 when rounding
down, so the sign of a zero product survives), FFMA directly), FSETP and
FMNMX on Part II's compare unit; operand negation, absolute value and
`.FTZ` flushing before, flushing, the canonical NaN (`0x7fffffff`) and
`.SAT` after. Clocked: every result four edges after `VALID_IN` (the compare
results through four registers to meet the FMA); the core adds FMNMX's
fifth cycle. Steps: OPERANDS, SETP_MNMX, RESULT.

`GpuFloatLaneTest` (registry): 400 random instructions issued on
consecutive edges (random valid modifiers, special and random values),
each result four edges later against `gpu::laneValue`, at gates and
compact: passed (67 s).

## 2026-11-21 — 8b, third unit: the slow unit

`gpu.unit.slow` (`GpuSlowUnit`): FDIV, FSQRT, MUFU.RCP (1 / B) and
MUFU.SQRT on Part II's divide/square-root unit (27 edges), I2F (the low 8
or 16 bits extended first) and F2I (PTX's rules: NaN gives 0, saturation to
8-, 16- or 32-bit ranges, on top of Part II's RISC-V converter) in one
edge; the canonical NaN on division results. START for one edge; DONE holds
the result until TAKE; BUSY while occupied. MUFU's other functions (COS,
SIN, EX2, LG2, RSQ) are not in stage 8 (DONE with Y = 0); no kernel of the
list uses them.

`GpuSlowUnitTest` (registry): 150 random operations against
`gpu::laneValue`, at gates and compact: passed (57 s).

## 2026-11-21 — 8c–8f: the core's structure (design decisions)

Decided while building (my choices; each stated so it can be revisited):

- **One instruction at a time.** The stage-8 core issues a warp instruction,
  completes it (every pass, every slow-unit and memory operation, every
  write-back), then fetches the next, no earlier than its stall count
  allows. Results are therefore always ready before any later instruction
  reads them, so the dependency barriers need no counters yet. This is the
  roadmap's split: stage 9 brings the scheduler and the scoreboard, and with
  them overlapped issue under the stall counts and barriers. (As the RV32I
  path went from a single-cycle core to a pipeline.) Consequence: cycle
  counts are longer than the reference simulator's; results and the order
  of retired instructions are the same.
- **Register files per thread** from the existing `storage.register-file`
  family (32-bit words, up to 32 registers, gates and a compact form that
  computes on host values): two copies per thread written together, so
  three operands read in one cycle (replication, a real register-file
  technique). Every thread's registers are readable at once, which SHFL's
  crossbar uses. Instances: W 4, L 2, R 16 at gates; W 32, L 16, R 32
  compact (32 registers covers the kernel list, which needs at most 19;
  Volta's 255 comes with the banked SRAM file of stage 9).
- **Passes:** each pass runs L threads through L integer and L FP32 lanes;
  W / L passes per instruction. One slow unit serves the executing threads
  in turn.
- **Interfaces of the stage-8 core** (the test bench plays the rest of the
  machine until the command processor and the SM memory exist): an
  instruction port (address out, 128-bit word in, same cycle, as an
  instruction ROM); a data port (request with address, space, size, data
  and thread; ready and read data back after any number of cycles; global
  and local memory); a constant port to fill constant bank 0 before launch;
  per-thread thread numbers and the block number as inputs.
- **Not in the stage-8 core:** shared memory and BAR.SYNC across warps (one
  warp), atomics, 64- and 128-bit loads and stores, MUFU's transcendental
  functions, the Volta-style binary (stage 13). An instruction it does not
  execute stops the core with an error output.

## 2026-11-21 — 8c–8f built: the core and its test bench

`gpu.simt-core.w4.l2.r16` and `gpu.simt-core.w8.l4.r32`
(`GpuSimtCore<W,L,R>`, `include/modules/gpu/GpuCore.hpp`), structural, its
children selectable (lanes and slow unit: gates or compiled gate lists;
register files: gates or host values):

- state: a 7-state controller (idle, fetch, execute, pop, stall, done,
  fault), PC, the 128-bit instruction register, active and exited masks,
  an 8-entry reconvergence stack (kind, pc, mask) with its pointer, a step
  counter, the slow unit's phase, a stall counter and a cycle counter (for
  `SR_CLOCKLO`), and seven predicates per thread;
- storage: per thread two `storage.register-file` copies (32-bit, R words,
  writable R0), written together, read for Ra and B (copy A) and Rc (copy
  B); constant bank 0 as four 32-word files (bytes 0–511), filled through
  the constant port, read uniformly for B's constant and per thread for
  LDC;
- execution: L integer and L FP32 lanes, pass by pass; the slow unit and
  the data port thread by thread (skipping threads whose guard is false);
  S2R, SHFL (PTX's rule, a crossbar over the warp) and VOTE for all threads
  at once; control in one cycle (BRA with divergence, EXIT, SSY, PBK, SYNC,
  BRK, BAR within the one warp, NOP, MEMBAR), popping one entry per cycle;
- outputs a retirement per completed instruction (pc, executing threads)
  for comparison with the reference simulator, DONE and a fault output
  (unsupported instruction, register beyond R, constant outside bytes
  0–511, 64/128-bit memory, shared-window address, MUFU's other functions,
  stack overflow or misuse, BAR in divergent code).

`GpuSimtCoreTest` (registry): the translated Pascal-style kernels
(SAXPY, Collatz, if/else, normalize, dense, convolution, stencil) launched
warp by warp on the core, the test bench playing instruction memory and a
data memory answering after 0–2 random waits; GPU memory and each warp's
retirement sequence must equal the reference simulator's (same binary, same
warp size).

## 2026-11-22 — First runs of the core; a translator fix

First run (`build-accel`, compact children): all seven kernels at W 4, L 2,
R 16 left GPU memory and every warp's retirement sequence equal to the
reference simulator's (SAXPY 1,156 cycles, Collatz 27,895, if/else 1,042,
normalize 1,930, dense 871, convolution 4,785, stencil 1,809; 13 min 54 s
for the whole test including what follows). At W 8 SAXPY passed and Collatz
faulted: a control fault (the core's new `FAULT_CAUSE` output names it),
the reconvergence stack overflowing. The translator ended the loop with a
conditional back edge falling through to `BRK`; in the Pascal-style
binary every iteration in which some threads left pushed a divergent
branch's entry, one per distinct trip count (about 10 entries for 8
threads, more than the core's 8; 6 at W 4). Real compilers emit the exit as
a guarded `BRK`, so the translator now does: a conditional branch with a
loop exit (BRK alone) on one side and nothing on the other becomes
`@g BRK` plus the branch to the other side. `GpuKernelListTest`,
`GpuReferenceSimulatorTest` and `GpuAssemblerTest` pass with it. Also: a
faulting BRA no longer moves the PC (the fault report now shows the
faulting instruction).

## 2026-11-22 — The core passes at both sizes and at gate level

Rerun after the translator fix (`build-accel`, one job, capped at 2.1 GB):
`GpuSimtCoreTest` passed. Every launch left GPU memory and every warp's
retirement sequence equal to the reference simulator's.

| Kernel | W4 L2 R16 compact: warp instr. / cycles | W8 L4 R32 compact | W4 gates |
|---|---|---|---|
| saxpy | 218 / 1,156 | 113 / 716 | 63 / 324 (10 elements) |
| collatz_steps | 7,061 / 29,786 | 4,496 / 19,029 | 844 / 3,577 (10 threads) |
| if_else | 210 / 1,042 | 105 / 602 | — |
| normalize4 | 90 / 1,930 | 60 / 1,868 | — |
| dense | 164 / 859 | 82 / 515 | — |
| conv3x3_relu | 600 / 4,785 | 300 / 3,477 | — |
| stencil5 | 358 / 1,800 | 240 / 1,394 | — |

Collatz, dense and stencil differ from the first run's cycles because the
translator change rewrote their loop exits (Collatz now runs more warp
instructions at W 4, but no longer overflows the stack at W 8). The whole
run took 54 min 3 s, close to the CTest limit of one hour, so the
gate-level part is now its own registry test, `GpuSimtCoreGateLevelTest`
(label `slow`, limit two hours); `GpuSimtCoreTest` keeps the compact runs.
The split itself was checked by `TestRegistryCoverageTest`,
`ComponentCatalogSelectionTest`, `BuiltinComponentCatalogInventoryTest`
and `VisualizerScenarioCatalogTest` (pass); the two halves were not rerun
separately after the split (the code they run is unchanged).

## 2026-11-22 — Delay tables, the warp state view, lane scenarios

**Delay tables.** `part_delay_tables --profile=P --write ... --clocked`
for unit, embedded and desktop (1,148 s, 1,100 s, 1,108 s; one job, capped
at 2.2 GB): 1,119 tables each; the diff is only the three new ones
(`gpu.lane.integer`, `gpu.lane.fp32`, `gpu.unit.slow`), every existing
table unchanged. `--check` of the three after the rebuild: 0 differ. The
core has no compact form, so no table. The full `--verify` of the three
files was not rerun (`PartDelayTablesComplete*Test`, label `slow`).

**Warp state view.** New capability `GpuWarpStateView`
(`include/components/capabilities/GpuWarpStateView.hpp`): pc, active and
exited masks, the stack (kind, pc, mask), every thread's predicates and
registers, the stall count, done/fault and the fault cause, read from the
core's state registers and register files (held as `weak_ptr`s, not by
part names). This is the owner's "warp capability view" for stage 8;
barriers are not in it because the stage-8 core has none (one instruction
at a time). The core tests now check it: after every retirement, the
registers and predicates the reference simulator wrote must be in the
view. Results: `GpuSimtCoreTest` passed in 2,099 s (cycle counts as in the
previous section; one view check per warp instruction, 13,998 in all),
`GpuSimtCoreGateLevelTest` passed in 1,609 s (63 and 844 view checks).

**Scenarios.** New `GpuFloatLaneScenarioTest` (four instructions on
consecutive edges, results four edges later) and `GpuSlowUnitScenarioTest`
(FDIV, FSQRT, MUFU.RCP at 27 edges; I2F, F2I at one; TAKE). Both are the
lanes' behavioral evidence in the catalog now; the three lane scenarios
pass. A GPU menu group (`gpu-lane-integer`, `gpu-lane-fp32`,
`gpu-unit-slow`) is added to `scenarios.json`.

**Not done, with reasons.**

- *A scenario of the core.* The owner's decision was "a Block scenario of
  the core when 8f exists". Block is not a visualizer preset yet (budget
  record), and the core at gates (W 4) is above what the browser opens, so
  the core stays headless until the Block preset exists.
- *The compact instance's size.* The decisions of 2026-11-21 said compact
  W 32, L 16 (R 255, then R 32 in the design section). The built instance
  is W 8, L 4, R 32; this record did not say why. It is a deviation from
  the owner's decision, to be confirmed or changed (a W 32 instance needs
  only a new family instance; its run time is not measured).

## 2026-11-22 — Layouts, the site chapter, the WebAssembly check

**Layouts.** `recalculate_layouts.py --fill-missing gpu-lane-integer
gpu-lane-fp32 gpu-unit-slow` (run with `build-accel`'s module first on the
path: the script's own directory holds an older deployed module that
lacks today's tests and stops on a retired scenario name). Only additions:
19 GPU step types, three scenario roots and six types in the gate
profile; no existing layout changed (11,168 added lines by the histogram
diff; the default diff shows a misleading 51,080/39,912). Gate-fidelity
sizes: integer lane 31,691 parts, FP32 lane 47,167, slow unit 35,568.
`check-static-layouts.py` on the three: 0 problems.

**Site.** New chapter § 8 (`site-docs/gpu/`): index, 8.1 (from CUDA to the
binary), 8.2 (the three lane units, each with pins, a C++ example,
structure, compact facts and its recorded rows), 8.3 (the core: pins,
behaviour, the reconvergence rule as the C++ example, structure, the
kernel runs). Compact facts generated with `documentation_part_facts` for
the three lanes. `DocumentationStyleTest`, `DocumentationExamplesTest`,
`DocumentationPartFactsTest` and `DocumentationDiagramsTest` pass; the
page's C++ models were also run on sample inputs (LOP3 `0x96`, IADD3
with negations, the FP32 lane's four-edge result, the slow unit's DONE at
edge 27). `tools/build-pages.sh` (strict MkDocs, WebAssembly, example
rows) passed; the GPU pages have their generated rows.

**WebAssembly check.** New `GpuWasmParityTest` (the float one's method
for the `gpu` menu group). First run: the integer and FP32 lanes equal to
the native probe; the slow unit's part names differed. Cause: a call in
the slow unit's `OPERANDS` step with two gate-making arguments, which GCC
and Clang evaluate in opposite orders. Fixed by one statement per
argument; the gates are the same (`part_delay_tables --check
gpu.unit.slow`: 0 differ; `GpuSlowUnitTest` and its scenario pass), only
three gate names inside `OPERANDS` changed, and its saved layout was
reflowed (`--reflow-types GpuSlowOperands`; 0 static-layout problems).
The core tests were not rerun after this rename (same gates, same table).

The rebuilt module then differed in two more places, found one after the
other: a second call in the slow unit (`choose(isNaN32(...), ...,
constantBits(...))`: three gate names at its top level, layout reflowed),
and the saturation limits of `F2I` in `CONVERT` (nested calls making
constants in two arguments: the same values on wires created in a
different order, seen as a different final state). Each part-making
expression is now its own statement. After each fix: `--check
gpu.unit.slow` 0 differ, `GpuSlowUnitTest` and its scenario pass, static
layouts 0 problems. Final run of the rebuilt site (`build-pages.sh`, strict,
passed) with `run-web-tests.py --test GpuWasmParityTest --test
FloatWasmParityTest --test VisualizerScenarioWasmParityTest --test
VisualizerScenarioBrowserTest` (browser Python `/usr/bin/python3`, which
has Playwright): 4/4 pass; the three GPU scenarios equal the native probe
in part names, pins, example rows and final state. Rerun afterwards:
`VisualizerScenarioCatalogTest`, the catalog and registry tests and the
three documentation tests pass. One call of the same shape in the FP32
lane's `SETP_MNMX` step already builds identically under both compilers
(the FP32 lane's parity passes); it was left as it is.
The core (`GpuCore.cpp`) was not audited for this; it is not in the
browser.

**Stage 8 state.** Every part of the plan is built and checked (lanes,
operand storage, front end with the stack, load/store, the core, delay
tables, scenarios, layouts, the site chapter, the WebAssembly check).
Two owner questions remain before the record closes: the compact
instance's size (W 8 built, W 32 decided) and the core's scenario (waits
for the Block preset). The full suite was not run.

## 2026-11-22 — The two owner questions answered (owner: build both)

The owner asked for the 32-thread core, the Block fidelity and the core's
scenario. Done in the [Block fidelity record](2026-11-22-block-fidelity.md):
`gpu.simt-core.w32.l16.r32` passes the seven kernels
(`GpuSimtCoreW32Test`), the core is rebuilt in named steps with its own
register and constant words, and `GpuSimtCoreScenarioTest` opens at Block.
Stage 8 is complete; this record is closed. Status: closed.

