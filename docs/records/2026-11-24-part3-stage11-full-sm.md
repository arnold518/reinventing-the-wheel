# Part III stage 11: the full SM

Started: 2026-11-24. Status: open. Code state: `alpha` after stage 10
([stage 10 record](2026-11-24-part3-stage10-sm-memory.md)).

## Summary

Stage 11 of the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md):
"Full SM: 4 sub-partitions, barriers, atomics, special-function unit,
tensor cores → one Volta-shaped SM". Part of the owner's goal of
2026-11-24 (stages 9 to 12).

## 2026-11-24 — Plan and decisions (mine)

### Four sub-partitions

- A block's warp `g` runs on sub-partition `g mod 4` as its warp
  `⌊g / 4⌋`, as Volta spreads warps over its four schedulers. Each
  sub-partition learns its index and the number of sub-partitions from
  input pins (`SP_INDEX`, `SP_SHIFT`); its launch sequencer walks the
  whole block and writes the threads of its own warps; its thread numbers
  (`REQ_THREAD`, `DISPATCH_WARP`) are the block's.
- **Block barrier across sub-partitions:** each sub-partition reports
  `BAR_QUIET` (no warp still running towards a barrier) and `BAR_ANY` (a
  warp parked); the SM releases all parked warps (`BAR_GO`) when every
  sub-partition is quiet and one has a parked warp. A sub-partition alone
  (`BAR_LOCAL`) releases on its own condition, as in stages 9 and 10.
- **Port multiplexers** with the register rule: `GpuPortMux` joins four
  data ports into the L1's (two more tag bits name the sub-partition; a
  two-entry queue per port; answers routed back by their tag), and
  `GpuSharedMux` joins four shared ports into the shared memory (one
  warp-wide request at a time, round robin).
- Shared memory 2 KB (`matmul_tiled`'s two 16 × 16 float tiles); a
  16 × 16 block is 32 warps of 8, so the SM is (4 sub-partitions, 8 warps,
  8 threads).

### Atomics

- `ATOMS` (shared) in the shared memory: threads of one request that hit
  one word are applied one per cycle in thread order, each answered with
  the value before its own update.
- `ATOMG` and `RED` (global) are sent through the L1 to the memory side
  (a protocol field names the operation); the L1 passes them on, like a
  store (waiting for a fill under way, invalidating the line it holds).
  The memory side applies them: in this stage the test memory, in stage
  12 the L2 slices.
- Operations ADD, MIN, MAX, INC, DEC, AND, OR, XOR, EXCH on U32 and S32;
  CAS, U64 and F32 are a fault (the kernel list uses ADD only).

### The special-function unit

`MUFU.RSQ`, `EX2` and `LG2` in the slow unit, each defined by an integer
algorithm whose C++ form becomes the reference simulator's meaning (the
reference now rounds the host's result); `SIN` and `COS` stay a fault.

### Tensor cores

Volta's `wmma` fragments assume 32 threads per warp: at 8 threads a
16 × 16 × 16 multiply's fragments need about 80 registers per thread.
The tensor cores are built on a 32-thread sub-partition: an `HMMA` step
(the design of item P8: which thread holds which elements, how many steps
a `wmma.mma` is) on Part II's 4 × 4 × 4 tensor core, the translator's
`wmma` mapping, the reference simulator's `HMMA`, and `wmma_gemm` run
against it.

## 2026-11-24 — Built

**Code.** `GpuPortMux` (`gpu.port-mux.p4.u4`), `GpuSharedMux`
(`gpu.shared-mux.p4.w8`), `GpuSfu` (`gpu.unit.sfu`) and its rule
(`include/gpu/GpuSpecialFunction.hpp`); `GpuSm` takes 1 or 4
sub-partitions (`gpu.sm.p4.n8.w8.l4.r32.t16.k2`; the stage-10 instances
become `gpu.sm.p1....k1`, with their pins numbered per sub-partition);
the sub-partition gains `SP_INDEX`/`SP_SHIFT` (launch numbering, block
thread and warp numbers), the barrier handshake (`BAR_QUIET`, `BAR_ANY`,
`BAR_GO`, `BAR_LOCAL`), atomics (decode: `ATOMG`/`ATOMS` as loads, `RED`
as a store, the atomic field on both ports, the size forced to 32 bits)
and the special-function unit beside its slow unit. The shared memory
takes its size as a parameter (2 KB) and runs atomics through one atomic
unit; the L1 passes global atomics on and drops the line it holds. The
atomic operation's gates have one owner (`atomicResult` in
`GpuCoreParts.hpp`).

Decided while building (mine):

- **One atomic unit in the shared memory.** A first version put one in
  every bank; the gate-level unit then needed more than 1.5 GB to build.
  One unit serving one thread per cycle (the lowest pending first) keeps
  thread order per word and fits.
- **Global atomics at the memory side.** The L1 passes them on; in this
  stage the test memory applies them, in stage 12 the memory controller.
- **The special-function unit's precision is ours.** A table of 64
  segments (RSQ 128) with linear interpolation, about 16 bits
  (`EX2` worst 1.5e-5 relative, `LG2` 4.5e-5 absolute, `RSQ` 2.3e-5
  relative over 200,000 random inputs). The reference simulator now uses
  the same rule for `EX2`, `LG2` and `RSQ` (it rounded the host's double
  result before); `SIN`/`COS` stay a fault in hardware.
- **Atomic old values are not compared.** The word an atomic returns
  depends on the order in which warps reach it, which the hardware does
  not share with the reference simulator; final-register checks skip a
  register last written by an atomic (GPU memory is compared).
- **A step's word is at most 128 bits** (two pins). The shared
  multiplexer's 399-bit request is chosen in 64-bit pieces.

**Tests.** `GpuSfuTest` (new): 300 operations at gates, 3,000 compact,
600 at Block, equal to the rule (255 s). `GpuSharedMemoryTest` with
atomic requests (every operation, U32 and S32) and the 2 KB instance:
passes (144 s; gates 850 MB). `GpuL1Test` with global atomics: passes.
`GpuSubPartitionTest` (`barrier_neighbour`) and `GpuSmTest` (`block_sum`)
after the changes: same cycles as before. `GpuFullSmTest` (new, label
`slow`): `histogram256` (two blocks of 256 threads; shared and global
atomics, `BAR.SYNC` across the four sub-partitions) passes: 2,336 warp
instructions, 3,965 cycles (603 s, 663 MB).

## 2026-11-24 — The rest of the tests

`GpuFullSmTest`'s `matmul_tiled` (2 × 2 blocks of 16 × 16 threads,
20 × 20 floats, two 16 × 16 tiles in the 2 KB shared memory) passes:
25,360 warp instructions, 52,210 cycles, 680 memory requests (280 line
fills); 7,081 s, 664 MB. The full `GpuSubPartitionTest` (gates rule
check, Block and compact at W 4, compact at W 8, every kernel) passes
after the sub-partition's changes (3,110 s, 746 MB). The other kernels of
stage 10 were not run on the four-sub-partition SM (`GpuFullSmTest` with
no filter runs them; at these speeds about 4 h more).

**Tensor cores: deferred** (mine, under the goal's time). The design
above stands; nothing of it is built. `wmma_gemm` is still refused by
the translator, which names this stage.
