# Part III stage 8: the minimal SIMT core

Started: 2026-11-21. Status: open. Code state:
`alpha` at `e7a6d7a`.

## Summary

Stage 8 of the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md):
the first GPU hardware. One sub-partition running one warp of the
Pascal-style binary (docs/reference/gpu-instruction-set.md), with the
mask stack; "ends with divergent kernels on hardware". The plan below is
agreed (decisions of 2026-11-21). 8a is done: the per-lane meaning has
one owner (`gpu::laneValue`) and the reference simulator records a
retirement trace. Next: 8b, the lane units.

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
