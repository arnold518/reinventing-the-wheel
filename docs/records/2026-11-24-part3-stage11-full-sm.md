# Part III stage 11: the full SM

Started: 2026-11-24. Status: closed (2026-11-26). Code state: `alpha` at
`94b44b4` and the step-table verify that closes it (stage 10 record:
[2026-11-24-part3-stage10-sm-memory](2026-11-24-part3-stage10-sm-memory.md)).

## Summary

Stage 11 of the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md):
"Full SM: 4 sub-partitions, barriers, atomics, special-function unit,
tensor cores → one Volta-shaped SM". Part of the owner's goal of
2026-11-24 (stages 9 to 12).

Done:

- An SM of four 8-thread sub-partitions (`gpu.sm.p4.n8.w8.l4.r32.t16.k2`)
  with the block barrier across them, port and shared multiplexers,
  atomics, and the special-function unit. Every kernel of the list except
  `wmma_gemm` matches the reference simulator on it.
- Tensor cores: `HMMA` and our fragment layout, `wmma` in the translator,
  and `GpuTensorUnit` on Part II's 4 × 4 × 4 core. It runs in a 32-thread
  sub-partition and in its SM (`gpu.sm.p1.n2.w32.l16.r32.t4.k1`), where
  `wmma_gemm` matches the reference simulator. On the reference itself,
  `wmma_gemm` matches a host model bit for bit.
- Step tables: 727 per profile, all three recomputed identical.

Not built, with the reason:

- An SM of four 32-thread sub-partitions: one already takes 950 MB to
  simulate here.
- The tensor unit at gate level: 16 dot-product units.
- `SIN` and `COS`, `CAS`, and 64-bit and FP32 atomics.

These are possible follow-ups, each for a new record.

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

## 2026-11-25 — Tensor cores: design (mine)

Taken up after stage 12, at the owner's "go". This replaces the plan's
tensor-core paragraph above where they differ.

**The fragment layout is ours.** PTX leaves which thread holds which
fragment element unspecified, so the translator chooses, for 32-thread
warps only (fragment registers named by PTX but not listed here are left
unused):

| Fragment | Registers | Thread t of register r holds |
| --- | --- | --- |
| A (16 × 16 FP16, row-major) | 4 | A[t/2][4r + 2(t mod 2) + {0, 1}] |
| B (16 × 16 FP16, row-major) | 4 | B[4r + t/8][2(t mod 8) + {0, 1}] |
| C, D (16 × 16 FP32, row-major) | 8 | element (4⌊r/2⌋ + t/8, 8(r mod 2) + t mod 8) |

The two halves of an A or B word are neighbours in memory, so every
fragment register is one 32-bit load per thread; the C and D words of
eight neighbouring threads are a row's eight neighbours.

**`HMMA.Tq Rd, Ra, Rb, Rc`** (opcode 0x236): one step. Rc and Rd hold C/D
register q (4 rows × 8 columns), Ra and Rb an A and a B register of the
same k chunk (4 values of k). Every thread's
D = Σ_{k<4} A[i][k] × B[k][j] + C with the V100's numerics
(`fp::voltaDotProduct`, Part II § 7.8.1) — the tensor core's dot product.
`wmma.mma.m16n16k16` is 32 steps: for each q, the four k chunks in order,
the first from C and the others from D.

**Hardware.** `GpuTensorUnit` (`gpu.unit.tensor`): the 4 × 4 × 4 tensor
core of Part II (`tensor.core.4`) and a gather of the warp's operands. A
step's 32 outputs are two 4 × 4 tiles, given to the tensor core on two
edges; D is held until taken. In the sub-partition (only at 32 threads),
`HMMA` is a slow instruction: the slow unit's control keeps a third
operand copy (C), starts the tensor unit once, and writes all 32 threads'
D through the slow unit's write grant in one cycle, then releases the
write barrier.

**Not Volta.** Volta's `HMMA.884` splits the work differently (each
instruction feeds 8 × 8 × 4 to two tensor cores per sub-partition, A and
B duplicated across threads); its accumulation order inside a
m16n16k16 is not published. Ours runs one 4 × 4 × 4 core per
sub-partition, so a step takes two edges.

## 2026-11-25 — Tensor cores: built

**Code.** `HMMA` in the instruction table (opcode 0x236, `T0`–`T7`,
variable latency); its rule `include/gpu/GpuTensorStep.hpp` (one owner:
the reference simulator and the tests use it); the reference simulator's
`HMMA` (a fault unless warps are 32 threads); the translator's `wmma`
(row-major m16n16k16, FP16 A and B, FP32 C and D: one 32-bit load or
store per fragment register, the address from `%laneid` and the leading
dimension; `wmma.mma` as 32 `HMMA`); `GpuTensorUnit` (`gpu.unit.tensor`:
`GATHER`, `tensor.core.4`, `CONTROL`, 32 result registers); the
sub-partition at 32 threads (`gpu.sub-partition.n2.w32.l16.r32.t4`):
`HMMA` decoded as slow, a third slow operand copy, the tensor unit's start
and its one warp-wide write through the slow unit's grant
(`FINISH_NOW`). Every change to the sub-partition is made only at 32
threads, except that `SPECIAL_ROUTE` and `SPECIAL_START` gained a tensor
output that is constant 0 at 4 and 8 threads.

**Tests.** `GpuKernelListTest`: `wmma_gemm` (32 × 32) translated to both
binaries (135 and 134 instructions, 27 registers) runs on the reference
simulator with its dependency check on, and D equals a host model
(each element's k chunks of 4 in order, each a `fp::voltaDotProduct`)
bit for bit; it replaces the check that `wmma_gemm` was refused.
`GpuTensorTest` (new): the tensor unit alone, 200 compact and 100 Block
steps of random operands (FP16 of every kind, FP32 C with infinities)
equal to the rule, `DONE` 6 edges after `START`; `wmma_gemm` on the
32-thread sub-partition with compact children: 796 warp instructions,
11,675 cycles, 4,096 memory requests, every warp's dispatches and GPU
memory equal to the reference simulator's (1,829 s, 949 MB).

**Not done.** The tensor unit at gate level (16 dot-product units; the
2 × 2 × 2 core alone needed 1.1 GB at gates); the tensor unit in a full
SM or in the GPU of stage 12 (both have 8- or 4-thread warps); the
translator's other `wmma` forms.

## 2026-11-25 — The tensor unit in an SM

At the owner's "continue fully to complete until stage 12": an SM of
32-thread warps, so the tensor unit sits in an SM.
`gpu.sm.p1.n2.w32.l16.r32.t4.k1` (one sub-partition with the tensor
unit, `gpu.shared-memory.w32.k1` with 32 banks, the L1); both are new
instances of the existing parts, no part changed. `GpuTensorTest` adds
`wmma_gemm` (32 × 32) and `block_sum` (two warps of 32) on it with compact
children, against the reference simulator: `wmma_gemm` 796 warp
instructions, 18,254 cycles, 1,792 memory requests (768 line fills);
`block_sum` 452 warp instructions, 2,949 cycles, 18 requests (16 fills).
The whole test passes (3,934 s, 950 MB).

Not built, for this machine's memory: an SM of four 32-thread
sub-partitions (one takes 950 MB to simulate with compact children), and
the stage 12 GPU with such SMs. A first run of this test was stopped by
a watchdog at 337 MB free when the editor's file watcher grew; the second
ran through.

## 2026-11-25 — Step tables with the tensor unit

The three profiles' step tables rewritten after the tensor unit, the
32-thread instances and stage 12's local-memory mapping: 727 tables each
(669 before); unit 6,728 s, embedded 6,713 s, desktop 6,719 s, 1.54 GB
each. The unit profile's `--verify-steps` recomputed all 727 from the
gates, identical (6,721 s, 1.54 GB). The embedded and desktop verifies
were not run: the same binary wrote all three from the same source.

## 2026-11-25 — The other kernels on the full SM

`GpuFullSmTest`'s remaining kernels on `gpu.sm.p4.n8.w8.l4.r32.t16.k2`,
run one at a time (`GPU_CORE_FILTER`; a whole run was stopped by the
watchdog after 2 h 40 min when the editor's file watcher grew, and its
buffered output was lost). Each passes (dispatches per warp, GPU memory,
final registers against the reference simulator), about 610 MB:

| Kernel | Warp instructions | Cycles | Requests (fills) | Time |
| --- | ---: | ---: | ---: | ---: |
| `saxpy` | 113 | 333 | 50 (10) | 91 s |
| `if_else` | 105 | 290 | 45 (5) | 79 s |
| `collatz_steps` | 4,496 | 7,181 | 45 (5) | 1,292 s |
| `normalize4` | 60 | 1,390 | 45 (5) | 202 s |
| `dense` | 82 | 656 | 12 (6) | 115 s |
| `conv3x3_relu` | 300 | 1,979 | 24 (8) | 295 s |
| `stencil5` | 240 | 886 | 128 (2) | 154 s |
| `barrier_neighbour` | 1,216 | 3,596 | 1,090 (66) | 499 s |
| `block_sum` | 7,404 | 11,080 | 66 (64) | 1,717 s |

`matmul_tiled` was not rerun after the tensor work (it passed on
2026-11-24; every sub-partition change since is made only at 32 threads,
and the 4- and 8-thread sub-partitions gave the same cycles after it).

## 2026-11-26 — Last checks; closed

The embedded and desktop profiles' `--verify-steps` recomputed all 727
tables from the gates, each identical to the stored file (11,159 s and
10,929 s on a machine with load 6–7, 1.53 GB each), so all three
profiles are verified. `histogram256` on the full SM, rerun after the
tensor work, gives the same 2,336 warp instructions and 3,965 cycles as
on 2026-11-24 (825 s, 626 MB). The host rebooted between the earlier
runs and these; the cause is not in the log (no system out-of-memory
kill), and all work was committed before it.

The record is closed. Its summary lists what was not built.
