# Part III stage 10: the SM's memory

Started: 2026-11-24. Status: closed (2026-11-24). Code state: `alpha` at `0fc30e4`.

## Summary

Stage 10 of the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md):
"SM memory: shared memory, coalescer, L1, several requests in flight;
memory-heavy kernels measured". Several requests in flight came with the
[memory-protocol stage](2026-11-24-part3-memory-protocol.md); this stage
adds the shared memory, the L1 data cache (where a warp's accesses to a
line are merged) and the SM that joins them to one sub-partition. Part of
the owner's goal of 2026-11-24 (stages 9 to 12).

## 2026-11-24 — Plan and decisions (mine)

- **Shared memory** `GpuSharedMemory<W>`: 1 KB (the kernel list's largest
  block needs `s[256]` floats), 32 banks of 4-byte words as Volta, one
  warp-wide port. Each cycle each bank serves one word to every pending
  thread that wants it (broadcast; of a store to one word the highest
  thread wins, as lanes run in order); conflicts take further cycles. Only
  32-bit `LDS`/`STS` (another size is reported as an access size not
  built); a generic access in the shared window stays a fault.
- **The coalescer is the L1's miss table.** The sub-partition sends one
  request per thread (one per cycle); a miss takes a miss entry, which
  sends one line fill, and later misses to the line wait in that entry.
  Volta forms sector requests per warp instruction before the L1; here the
  effect on memory traffic is the same (one fill per line), the cost a
  cycle per thread at the L1. Recorded as a simplification.
- **L1** `GpuL1<U>`: 8 sets × 2 ways × 32-byte lines (512 bytes), 4 miss
  entries of up to 8 waiters, write-through (stores answered when memory
  answers), no write-allocate, local accesses passed through uncached
  (Volta caches them; ours would need a per-thread address map). A store
  to a line with a fill or answers under way waits, so loads keep program
  order per address. Both ports speak § 8.5's protocol; a fill returns 8
  words with `MRSP_BEAT` and `MRSP_LAST`.
- **SM** `GpuSm`: one sub-partition, the shared memory, the L1. Stage 11
  puts four sub-partitions on it.
- **Sub-partition:** the decode learns `LDS`/`STS` (a shared variant of
  the stage-8 decode step: the stage-8 core's gates unchanged), a
  warp-wide shared port (registered: `SHQ`), the load/store unit's shared
  path (send, wait, write all threads through one write port), the write
  port taking a mask and a word per thread from the load/store unit, and
  fault cause bit 9 (a bad shared address).

## 2026-11-24 — Built and checked

- `GpuSharedMemoryTest` (new): random warp-wide requests (all threads in
  one bank, one word for all, random) at gates (W 4, 40), compact (W 4,
  200; W 8, 200) and Block (W 8, 200): every loaded word and every
  request's cycle count equal a model of the banks; a misaligned address
  faults. Passes (79 s; 71 of 200 W 8 requests had conflicts).
- `GpuL1Test` (new): random global and local loads and stores of 1, 2
  and 4 bytes over 2 KB (four times the cache), up to 16 in flight,
  random back-pressure on both sides, a memory answering fills word by
  word after 0–5 cycles, out of order: every load's answer equals what
  memory held when the L1 took the request; no downstream tag reused in
  flight. Passes (compact: 600 requests, 69 hits, 292 misses, 267 fills;
  Block: 300 requests). A first run over 512 bytes never evicted a line
  (340 hits, 23 misses, 16 fills); the region was widened.
- `GpuSmTest` (new): the shared-memory reduction `block_sum` (`LDS`,
  `STS`, `BAR.SYNC`) on the small SM (compact and Block: 630 warp
  instructions, 3,300 cycles, 6 memory requests of which 4 line fills) and
  the large one (1,564 warp instructions, 8,045 cycles; its last block's
  64 load misses took 16 fills). The other kernels: below.

## 2026-11-24 — Memory-heavy kernels measured

`GpuSmMemoryTest` (new, label `slow`): 64 threads in one block of 8 warps
of 8 on the (8, 8, 4, 32, 16 tags) units with compact children, memory
answering 100 cycles after taking a request; GPU memory checked against
the reference in every run (3,049 s).

| Kernel | Unit | Cycles | Memory requests | Line fills | L1 hits | L1 misses |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `saxpy` | sub-partition | 2,058 | 192 | | | |
| `saxpy` | SM | 2,349 | 80 | 16 | 0 | 128 |
| `conv3x3_relu` | sub-partition | 16,129 | 1,280 | | | |
| `conv3x3_relu` | SM | 10,573 | 81 | 17 | 1,110 | 106 |
| `block_sum` | SM | 4,458 | 9 | 8 | 0 | 64 |

- `saxpy` reads each word once: the L1 merges its 128 load misses into 16
  line fills (memory sees 80 requests instead of 192: the fills and the
  64 stores), but the extra stage costs cycles (2,349 against 2,058).
- `conv3x3_relu` reads each pixel up to nine times: 1,110 of its loads
  hit, memory sees 81 requests instead of 1,280, and the kernel takes
  35 % fewer cycles.
- `block_sum` keeps its partial sums in shared memory: 8 fills and one
  store reach memory.

## 2026-11-24 — The kernel list on the SM

`GpuSmTest`: all 27 runs pass (5,881 s under load; 436 MB). The test
memory behind the L1 refuses a quarter of the requests at random and
answers after 0–3 cycles, out of order; fills come word by word. Cycles,
and requests that reached memory (all blocks):

| Kernel | Small SM (N 4, W 4) cycles / requests | Large SM (N 8, W 8) |
| --- | ---: | ---: |
| `saxpy` | 1,309 / 50 | 689 / 50 |
| `collatz_steps` | 32,796 / 45 | 19,972 / 45 |
| `if_else` | 1,229 / 45 | 576 / 45 |
| `normalize4` | 1,829 / 45 | 1,780 / 45 |
| `dense` | 888 / 12 | 628 / 12 |
| `conv3x3_relu` | 3,905 / 28 | 3,104 / 24 |
| `stencil5` | 1,737 / 128 | 1,260 / 128 |
| `barrier_neighbour` | 828 / 68 | 1,767 / 272 |
| `block_sum` | 3,300 / 6 | 8,045 / 18 |

The small SM ran each at Block with the same cycles. Against the
sub-partition alone (stage 9 and the memory-protocol stage, 120 to 1,280
requests per kernel), memory sees from about a third (`saxpy`: 50
against 120) to a fiftieth of the requests (`conv3x3_relu`).

## 2026-11-24 — Checks and close

- Step tables: `part_delay_tables --write-steps` for the three profiles
  (606 tables in the unit profile; the memory-protocol stage's and this
  stage's steps included).
- `GpuL1Test` rerun after the two-entry queue moved to
  `GpuCoreParts.hpp` (same results); `DocumentationStyleTest` (without the
  probe) and a strict MkDocs build pass.
- Not run: the gate-level SM, `DocumentationExamplesTest`,
  `tools/build-pages.sh`, the WebAssembly checks, the full suite. No
  visualizer scenario for the SM yet: its pins change in stage 11 (four
  sub-partitions).

Closed; stage 11 continues in its
[own record](2026-11-24-part3-stage11-full-sm.md).
