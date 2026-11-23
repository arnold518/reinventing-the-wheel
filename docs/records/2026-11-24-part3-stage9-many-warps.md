# Part III stage 9: many warps

Started: 2026-11-24. Status: closed (2026-11-24). Code state: `alpha` at `9dafc81`.

## Summary

Stage 9 of the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md):
several warps on one sub-partition, with a warp scheduler, the dependency
barriers as a scoreboard, and a banked register file; latency hiding is
measured. **Done:** `GpuSubPartition` (site § 8.4) passes the seven
kernels and a `BAR.SYNC` program against the reference simulator at both
sizes; with one memory request in flight, more warps do not hide memory
latency (`saxpy`: about 192 × (latency + 1) cycles at any warp count).
The owner set the goal on 2026-11-24 ("proceed until 12"):
stages 9, the memory-protocol stage (D7), 10, 11 and 12, one after
another, committing after each. Follows the
[stage 8 record](2026-11-21-part3-stage8-simt-core.md) and the
[Block fidelity record](2026-11-22-block-fidelity.md).

## 2026-11-24 — Plan

### What stays from stage 8

`GpuSimtCore` stays as stage 8 built it (one warp, one instruction at a
time); its tests, scenario and page are unchanged. Stage 9 is a new
family, `GpuSubPartition`, made of the same named steps where the rule is
the same (decode, crossbar, load extension, the reconvergence stack, the
constant bank), moved into a shared file so each step has one owner and
the stage-8 core's gates stay identical.

### The sub-partition

`gpu.sub-partition.n{N}.w{W}.l{L}.r{R}`: N warps of W threads, L lanes,
R registers per thread. One block runs at a time; its warps are the
block's threads in order (warp k holds threads kW … kW + W − 1).

| Part | What it does |
| --- | --- |
| Launch sequencer | On `LAUNCH`, walks the block's threads one per cycle and writes each thread's `tid.x/y/z` and valid bit from the block's shape in constant bank 0 (`c[0x0][0x0..0x8]`), as the hardware's warp allocation does. Warps with a valid thread start at address 0. |
| Per-warp state | PC, active and exited masks, the reconvergence stack (8 entries), predicates, the stall countdown, one instruction buffer (128 bits and a valid bit), the six dependency-barrier counters, and the warp's state (running, waiting at `BAR`, reconverging, done). |
| Fetch | One instruction fetch per cycle through the instruction port, for one warp whose buffer is empty (round robin). |
| Scheduler | Each cycle, picks one eligible warp: buffer full, stall countdown at zero, every barrier in the instruction's wait mask at zero, and the unit it needs free. Policy: stay on the last warp while it is eligible and its last instruction's yield bit is set (Volta's control bit), otherwise the next eligible warp in round-robin order. |
| Scoreboard | The six dependency-barrier counters per warp (Volta's SB0–SB5, Jia et al. 2018 §2.1). An instruction sent to the load/store unit or the slow unit adds one to its write barrier; the unit subtracts one when its last result is written. Sources are copied when the instruction is dispatched, so read barriers are released at once. |
| Banked register file | Each thread's registers in two banks (even and odd register numbers), each with one read port per cycle, as Volta's two banks (Jia et al. §3.2). The operand collector reads A, B and C in as many cycles as the busiest bank needs: one with no conflict, two or three when the sources share a bank. Three write ports: the lanes, the load/store unit, the slow unit. |
| Datapath | One instruction at a time, as in stage 8: the integer and FP32 lanes pass by pass, the crossbar, control on the issuing warp's stack. |
| Load/store unit | Takes a memory instruction's per-thread addresses, store data and execute mask when it is dispatched, then serves the threads one request at a time on the data port while other instructions issue; writes each loaded value to its warp's register. |
| Slow unit | The same for `FDIV`, `FSQRT`, `MUFU`, `I2F`, `F2I`: copies its operands, serves the threads in turn, writes back. |
| Block barrier | `BAR.SYNC` parks the warp until every launched warp not yet done is parked, then releases them all. |

### Decisions taken while planning (mine; each can be revisited)

- **Flip-flop banks, not SRAM.** The stage 8 owner decision named
  "Volta's two SRAM banks" for this stage. The project's SRAM device is a
  memory chip or macro with a multi-phase access and a `READY` handshake,
  limited to 4,096 cells at gate level; a sub-partition of 4 warps × 8
  threads × 32 registers already holds 32,768 bits. The banks are built as
  register words with one read port per bank, which keeps what the banks
  mean for timing (one read per bank per cycle, so conflicting sources cost
  cycles). Recorded for the owner's review.
- **One instruction in the datapath at a time.** Volta issues one warp
  instruction per cycle into pipelined lanes. Here an instruction holds the
  lanes until its results are written (as in stage 8), and the overlap
  comes from the load/store and slow units working while other warps issue.
  Fixed-latency results are therefore always ready, as before. Pipelined
  issue is left for the full SM (stage 11).
- **One memory request at a time.** The load/store unit serves one thread
  at a time; several requests in flight are the next stage's subject (D7).
  So stage 9's latency hiding is arithmetic hidden behind memory, not
  memory behind memory.
- **The operand reuse cache** (the reuse bits) is not built: every source
  is read from the banks.
- **The trace compared** is the issue order per warp (address and execute
  mask), which equals the reference simulator's order; loads now finish
  after later instructions, so the stage 8 check "after each retirement"
  becomes a check of every thread's registers and predicates at the end,
  plus GPU memory.

### Instances and tests

- `gpu.sub-partition.n4.w4.l2.r16` (small: gate level possible) and
  `gpu.sub-partition.n8.w8.l4.r32` (compact and Block).
- The seven stage-8 kernels with blocks of several warps, against the
  reference simulator: issue trace per warp, GPU memory, final registers
  and predicates. Plus a `BAR.SYNC` kernel across warps.
- **Measurement:** cycles and issue-slot use for one kernel per kind
  (memory-bound, arithmetic-bound, mixed) with 1, 2, 4 and 8 warps and a
  memory answering after 1, 20 and 100 cycles.
- Delay tables for the new steps (`--write-steps`), the site page § 8.4,
  and a scenario.

## 2026-11-24 — Built

**Code.** `include/modules/gpu/GpuSubPartition.hpp`,
`src/modules/gpu/GpuSubPartition.cpp`: the family
`gpu.sub-partition.n{N}.w{W}.l{L}.r{R}`, instances (4, 4, 2, 16) and
(8, 8, 4, 32). The stage-8 core's helpers and the step bodies both units
use (decode, lane inputs, memory address, load extension, crossbar, stack
read and write) moved verbatim into `src/modules/gpu/GpuCoreParts.hpp`;
`GpuSimtCore` calls them, so its steps keep their types, pins and gates.
`GpuWarpStateView` gained `warpCount()`, `snapshotWarpState(warp)`, the
barrier counts and the parked flag.

Decided while building (mine):

- **Three write paths, one port per bank.** The datapath, the load/store
  unit and the slow unit each want to write registers; each bank has one
  write port and a fixed priority (datapath, load/store, slow). A unit
  holds its value until its bank is free, so nothing is lost and the
  datapath never waits.
- **One instruction buffer per warp**, refilled after the warp's
  instruction leaves the datapath; a warp's next instruction cannot issue
  before that, so one warp alone runs about as the stage-8 core does.
- **The cycle counter reaches the crossbar only during `S2R`**
  (`CLOCK_READ`), and counts in a step of its own (`CLOCK_COUNT`):
  otherwise every cycle re-runs the crossbar's whole compiled program,
  even while every warp waits for memory. `S2R SR_CLOCKLO` reads the same
  value at the same time.

**Tests.** `GpuSubPartitionTest` (new): stage 8's seven kernels, in blocks
of at most N × W threads, and a hand-written `BAR.SYNC` program
(`barrier_neighbour`: each thread writes, waits at the barrier, then reads
a value another warp wrote), on (4, 4, 2, 16) with compact children and
at Block, and on (8, 8, 4, 32) with compact children. Each run checks
every warp's dispatches (address and execute mask, in order) against the
reference simulator's, GPU memory, and at the end of each block every
thread's registers and predicates against the last values the reference
wrote. The test memory answers after 0–2 random waits. First run: all
pass (2,511 s).

**First latency numbers** (saxpy, 64 threads, (8, 8, 4, 32), before the
cycle-counter change; cycles):

| Latency | 1 warp per block | 2 | 4 | 8 |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 1,464 | 1,324 | 1,318 | 1,315 |
| 20 | 5,112 | 4,972 | 4,966 | 4,963 |
| 100 | 20,472 | 20,332 | 20,326 | 20,323 |

192 requests one at a time: about 192 × (latency + 1) cycles whatever the
number of warps. More warps hide arithmetic behind memory, not memory
behind memory: that needs several requests in flight, the next stage.

## 2026-11-24 — Checks, and what was left

- `GpuSubPartitionTest` after the cycle-counter change: all 24 runs pass,
  with the same cycles as before it (2,484 s, 340 MB). Small unit:
  `saxpy` 226 warp instructions / 1,396 cycles, `collatz_steps` 7,077 /
  32,765, `if_else` 226 / 1,189, `normalize4` 90 / 1,831, `dense` 164 /
  944, `conv3x3_relu` 600 / 4,229, `stencil5` 358 / 1,734,
  `barrier_neighbour` 152 / 857 (the same at Block). Large unit: 113 /
  877, 4,496 / 19,973, 105 / 618, 60 / 1,785, 82 / 696, 300 / 3,752,
  240 / 1,287, 304 / 2,090. (The first run's small-unit rows were lost
  to a truncated log; this run is the evidence.)
- `GpuSimtCoreTest` after the step bodies moved to `GpuCoreParts.hpp`:
  passes with the stage-8 cycles exactly (1,212 s).
- Step tables: `part_delay_tables --write-steps` for the three profiles:
  461 tables (72 new, the sub-partition's steps); the 389 earlier ones
  unchanged line for line (unit profile 18 min).
- `DocumentationStyleTest` (without the probe), `DocumentationDiagramsTest`,
  strict MkDocs build of the site (`mkdocs.preview.yml`): pass.
- Not run: `GpuLatencyHidingTest`'s `conv3x3_relu` and `collatz_steps`
  rows, the gate-level sub-partition, `DocumentationExamplesTest` (needs
  the session probe rebuilt), `tools/build-pages.sh`, the WebAssembly
  checks, the full suite.
- **Not built, deliberately:** a visualizer scenario for the
  sub-partition. Its contract IDs change in the next stage (the number of
  tags joins them); a scenario and layout come once they settle. The
  behaviour panels the stage-8 decision placed in stage 9 wait for that
  scenario too.
- **For the owner:** flip-flop register banks instead of SRAM banks (the
  plan section above).

Closed: the follow-up is the
[memory-protocol record](2026-11-24-part3-memory-protocol.md).
