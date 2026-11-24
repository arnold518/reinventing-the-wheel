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
