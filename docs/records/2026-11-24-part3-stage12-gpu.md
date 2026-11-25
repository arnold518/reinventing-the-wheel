# Part III stage 12: the GPU

Started: 2026-11-24. Status: closed (2026-11-26). Code state: `alpha` at
`94b44b4` and the step-table verify that closes it
([stage 11 record](2026-11-24-part3-stage11-full-sm.md)).

## Summary

Stage 12 of the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md):
"GPU: several SMs, L2 slices, memory controllers, command processor, copy
engine, host runtime → a whole CUDA program on the machine". The last
stage of the owner's goal of 2026-11-24 ("proceed until 12").

Done: `GpuDevice` (`gpu.device.s2`), which has a command processor with
the block dispatcher and copy engine, two SMs, a crossbar (which also
maps local memory), two L2 slices and two memory controllers. Four
whole programs (`saxpy`, `histogram256`, `block_sum` twice, `stencil5`)
run from a C++ host runtime and leave host memory equal to the reference
simulator's. The register rule holds for the new units.

Simplifications kept, each a possible follow-up for a new record:

- registers and a doorbell instead of a command queue;
- instructions from ports instead of instruction caches;
- an L2 that writes through;
- a host runtime in C++, not on the RV32 CPU of chapter 5;
- 4-thread SMs, so no tensor unit in the GPU (memory).

## 2026-11-24 — Plan and decisions (mine)

`GpuDevice` (`gpu.device.s2`): two SMs (`gpu.sm.p1.n4.w4.l2.r16.t4.k1`,
the small SM, so whole programs run in reasonable time), a crossbar, two
memory partitions (an L2 slice and its memory controller each) and the
command processor with its copy engine.

| Part | What it does |
| --- | --- |
| `GpuCrossbar` (`gpu.crossbar.s2.k2`) | The SMs' L1 ports to the L2 slices: line L goes to slice L mod 2; a request keeps its tag with the SM's number above it; answers (a fill's words in order) go back by tag. Queues on both sides, round robin, registered outputs. |
| `GpuL2` (`gpu.l2.u5`) | An L2 slice: the L1's design with 16 sets of 2 ways (1 KB), answering line fills with 8 words (a hit is streamed, a miss's line waiters answered word by word). Written through; atomics passed on. |
| `GpuMemoryController` (`gpu.memory-controller`) | One request at a time over four banks with an open row each (`t_CAS`, `t_RP + t_RCD + t_CAS` or `t_RCD + t_CAS`, 4 cycles each); fills, stores, and atomics (read, apply, write: the memory side's atomic unit). The DRAM's data is the test bench's. |
| `GpuCommandProcessor` (`gpu.command-processor.s2`) | The host's registers and doorbell; a launch empties the L2 slices and hands out blocks (reset an SM, write its constant bank, give it the block number, launch); the copy engine moves a word per three cycles between host memory and the DRAM. |

Decided (each a simplification, to revisit):

- **Registers and a doorbell, not a command queue.** The host writes a
  command's registers and rings; one command at a time while `BUSY`.
  Volta's host writes a push buffer in memory that the command processor
  fetches.
- **Instruction memory outside.** Each SM's instruction port is still the
  test bench's (as in stages 8 to 11); Volta fetches instructions through
  its instruction caches from GPU memory.
- **A block on an SM begins with a reset of the SM** and a rewrite of its
  constant bank (block and grid sizes, the local size, the parameters):
  simpler than freeing warps in place, and it empties the L1 each block.
- **The L2 is written through** (Volta's is written back), so emptying it
  at a launch never loses data, and the copy engine writes the DRAM's
  data directly.
- **No local memory on the device.** A local access names a thread of a
  block, and two SMs run blocks at once; mapping local memory into GPU
  memory per block is left out, and a launch that needs it is refused.
- **The host runtime is C++ in the test** (malloc, memcpy both ways,
  launch through the registers), not code on the RV32 CPU of chapter 5;
  joining the GPU to that machine's bus is a further step.

## 2026-11-24 — Built and run

**Code.** `GpuCrossbar`, `GpuL2` (generated from `GpuL1.cpp` with the
fill stream added: `REQ_LINE`, `RSP_BEAT`, `RSP_LAST`, the
`STREAM_CONTROL` step, a beat counter per miss entry),
`GpuMemoryController` (phases idle, wait, access, answer, write back;
atomics through `atomicResult`, the one owner of the atomic gates),
`GpuCommandProcessor` (registers 0–19 and the doorbell at 31; dispatcher
states idle, reset, constants, go; the copy engine in three phases),
`GpuDevice`, all registered with `GpuDeviceTest`. The test
(`src/tests/GpuDeviceTests.cpp`) is the world outside the device: the
DRAM's data, host memory, the instruction memory, and the host runtime
(`malloc` on a bump allocator, `memcpy` both ways through the copy
registers, a launch through the registers and doorbell, waiting while
`BUSY`). Each call is repeated on the reference simulator (`memcpy` into
its memory, `runKernel` with 4-thread warps); every copy back is compared
with the reference's memory, and the dispatched warp instructions with
its count.

Found while building: the L2's step and a register were both named
`STREAM` (a crash in `addGateListStep`, as in stage 11); the step is now
`STREAM_CONTROL`.

**Results** (compact children; each program alone, about 590 MB):

| Program | Warp instructions (= reference) | Cycles | L2 hits / misses (last launch) | DRAM row hits / misses | Time |
| --- | ---: | ---: | ---: | ---: | ---: |
| `saxpy`, 100 floats, 7 blocks | 549 | 3,472 | 0 / 26 | 124 / 2 | 311 s |
| `histogram256`, 256 bytes, 4 blocks, atomics from both SMs | 1,104 | 4,837 | 2 / 14 | 64 / 2 | 368 s |
| `block_sum` launched twice (4 blocks, then 1) | 1,560 | 5,299 | 0 / 1 | 12 / 2 | 478 s |

The units were not tested alone: the device test is their only test, so a
fault shows as a wrong program, not as a wrong unit. The gate-level forms
were not built or run (only compact children).

## 2026-11-24 — The register rule, and the whole test

`GpuDeviceTest` now first checks the register rule on the crossbar, the
L2, the memory controller and the command processor (every output except
the counters and the command processor's `ERROR`, the SMs' fault shown to
the host): it holds for all four (34, 17, 13 and 27 outputs). Every
program now checks its warp-instruction count (only `saxpy` did).

The whole test, unfiltered (as CTest runs it), passes in 1,656 s,
588 MB. `histogram256` differs from the table above because the programs
share one random generator, so it got other bytes when run alone: in the
whole test 4,876 cycles, L2 1 hit / 15 misses, DRAM 66 row hits /
2 misses (1,104 warp instructions, as the reference). This replaces the
`histogram256` row above as the test's result; site § 8.7 shows these.

## 2026-11-24 — Step tables

The step tables for stages 11 and 12 (`part_delay_tables --write-steps`,
into scratch, then installed): 669 tables per profile; unit 5,822 s,
embedded 4,636 s, desktop 4,630 s, about 1.5 GB each. The unit profile's
`--verify-steps` (CTest's `BlockStepDelaysCompleteTest`) recomputed all
669 from the gates, identical to the stored file (4,701 s, 1.56 GB); the
embedded and desktop verifies were not run (written by the same binary
from the same source). `GpuSfuTest` at Block passes with the tables
compiled in (277 s). The three CTest entries' timeout was 3,600 s, below
these times; it is now 10,800 s.

## 2026-11-25 — Local memory on the device

Replaces the decision "no local memory on the device" above (the owner,
2026-11-25: "continue fully to complete until stage 12").

The crossbar maps a local access (space 1) to a global one as it enters,
before choosing the slice: thread t of SM s uses slot 1024 s + t of
`LOCAL_SIZE` bytes from `LOCAL_BASE` (a `LOCAL_MAP` step per SM: the
slot times the size by shift and add, then two adds). The command
processor gains register 20 (`LOCAL_BASE`) and drives it and register 6
(the local size) to the crossbar; both come from registers. The host
runtime reserves 2 × 1,024 slots of the kernel's local size and writes
register 20 before the launch. After the crossbar a local access is an
ordinary global one (the L2 caches its line), so no other unit changed.
The test bench's DRAM grows to 1 MB.

`GpuDeviceTest` gains `stencil5` (weights in a local array; 3 blocks of
16 threads, 40 floats, mode 2, radius 2), run last so the other programs'
inputs do not change. Alone: 1,204 warp instructions (= the reference),
4,655 cycles, L2 166 hits / 37 misses, DRAM 174 row hits / 103 misses
(280 s, 549 MB); the register rule holds for the command processor's 29
outputs.

The whole `GpuDeviceTest` (2026-11-25, as CTest runs it) passes in
804 s, 543 MB: `saxpy`, `histogram256` and `block_sum` give the numbers
above, `stencil5` 1,204 warp instructions, 4,655 cycles, L2 166 / 37,
DRAM 174 / 103.

## 2026-11-26 — Closed

The step tables that cover this stage's parts are verified in all three
profiles (stage 11 record, 2026-11-26). The record is closed. Its summary
lists the simplifications kept.
