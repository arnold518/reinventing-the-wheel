# Future plan: storage, traps, virtual memory and data movement

Started: 2026-11-30. Status: open. Code state: `alpha` at `61e4006`, with the
uncommitted [campaign 3](2026-11-30-campaign-3.md) work in the tree.

## Summary

A future plan for a disk and the parts that make it useful, on both the CPU
machine and the GPU. **Nothing here is designed in detail, built or
scheduled.** There are three tracks: storage (a block device), CPU (traps,
interrupts, a small kernel, MMU and TLB, paging) and GPU (host link, command
queue, joining the computer system, address translation). A disk alone is a
device that copies blocks; it becomes a level of the memory hierarchy only
with resumable traps, an MMU and an OS page-fault handler. The GPU does not
need a disk: its data comes through host memory. Next: the owner decides the
open questions at the end, including when this starts.

## 2026-11-30 — Starting point

From the owner's questions about disks, virtual memory and GPU data transfer.
Read from source, public pages and records; no tests were run.

### CPU machine

| Part | Today |
| --- | --- |
| Program loading | `ComputerSystem::loadElf` writes the program into RAM before the run; no boot step |
| Storage | None. Chapter 3 has NOR-flash devices with `PROGRAM` and `ERASE_BLOCK` operations; they are not a drive |
| Bus | Any number of masters and targets; three or more masters on one target form a tree of two-port arbiters (§ 5.2) |
| DMA | The matrix unit's copy engine is a second master (§ 6.3). No general DMA |
| Completion | Polling. No interrupts |
| Traps | Terminal: no CSR bank, `mtvec` or `MRET` (§ 5.1) |
| Address translation | None: no MMU, TLB, page tables or privilege modes |
| Coherence | None. Data cache write-through; invalidation tied off unless the optional inputs exist (§ 5.3) |

### GPU

| Part | Today |
| --- | --- |
| Host | A C++ program (`runtime/GpuHost`), not the RV32 machine |
| Host link | The copy engine moves one word per three cycles; host memory answers with no link delay |
| Commands | Registers and a doorbell, one command at a time; the host watches `BUSY` |
| Ports | `HMEM_*` and `GMEM_*` are plain word accesses, not the bus protocol |
| Addresses | Physical. No GPU MMU, TLB or page faults |

On page § 8.7, `saxpy` on 100 floats moves 300 words, about 900 of its
3,472 cycles (estimated from the copy rate, not measured separately).

### Earlier decisions and plans this builds on

- [Future steps, 2026-10-21](2026-10-14-future-steps-plan.md): persistent
  storage is feasible and was not needed for the games. A first milestone is
  a structural block-command controller and a small transfer buffer over a
  separately named media image; the image must not be dense simulated RAM;
  busy, completion, error and deterministic read, write and reset contracts
  come before scalable media. A full NVMe/PCIe or physical HDD/NAND model is
  a separate, larger target.
- [Device architecture review](2026-10-27-device-architecture-review.md):
  phase P4 (interrupt devices) and P5 (machine-mode traps behind
  `traps=vector`) are planned and unbuilt.
- [Device I/O architecture](2026-10-28-device-io-architecture.md): the owner
  put interrupts and traps "later (polling stays)". Its draft goal listed an
  MMU, virtual memory and an operating system as non-goals.
- [GPU and accelerator roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md):
  interrupts optional (A6), polling first.

## 2026-11-30 — Proposed plan

Every stage follows the lower-level-first rule: structural form first, then
any compact form checked against it. Labels are local to this record.

### Track S: storage

| Stage | Build | Done when |
| --- | --- | --- |
| S1 | Block device on the device bus: registers for block number, RAM address, count, command and status; a structural controller and a small block buffer; media in a separate, sparse image | A guest writes blocks and reads them back byte for byte; error cases (range, bus error, reset mid-command) tested; polled |
| S2 | The device copies to and from RAM itself (DMA), with a coherence rule for cached systems | Contention with the CPU tested; no stale cache lines after a transfer |
| S3 | Completion interrupt; optional boot from the device | Needs C2. A program is loaded from the image by guest code instead of `loadElf` |

S1 needs nothing from the other tracks.

The media needs a lower-level form too. The candidate is a small NOR-flash
array from chapter 3 as the representative slice, with the sparse image as
its compact form. Flash must be erased before rewriting and a disk need not
be, so this choice affects the device's contract (open question 3).

### Track C: CPU

| Stage | Build | Done when |
| --- | --- | --- |
| C1 | Machine-mode traps that return (P5): a CSR subset, `mtvec`, `mepc`, `mcause`, `MRET` | The oracle has them first; cores match it; a handler resumes the program |
| C2 | Timer compare and an interrupt controller (P4) | A program waits for a device without polling |
| C3 | User mode and supervisor mode, system calls, a small kernel that loads and switches between two programs | Two programs share the machine; one cannot halt it |
| C4 | MMU and TLB (RISC-V Sv32: 4 KiB pages, two levels), a page-table walker, resumable page faults | Two programs use the same virtual addresses without seeing each other |
| C5 | Demand paging to the block device | A program larger than RAM runs to the oracle's result. Needs S1 |

C1 comes first. C2 to C4 build on it in order of usefulness, though C4 does
not depend on C2. Default systems keep `traps=halt`, so existing fixtures
stay unchanged. The oracle, the core and the timing tables all change at C1
and C4.

### Track G: GPU

| Stage | Build | Done when |
| --- | --- | --- |
| G1 | A host link with a stated delay and bandwidth between the copy engine and host memory | Copy time reported apart from kernel time; the size at which a GPU run pays off can be measured |
| G2 | A command queue in memory; copies overlap kernels | The same results as one command at a time, in fewer cycles |
| G3 | The GPU attached to the computer system: registers and copy ports on the bus, a guest driver, completion by interrupt (C2) or polling | A guest C program on the RV32 machine runs a kernel |
| G4 | GPU address translation and a TLB | Two address spaces stay apart; TLB-miss cost visible in the latency chase |
| G5 | Optional: page faults that migrate pages from host memory; a path from the block device to GPU memory | A kernel runs on data never copied explicitly |

G1 and G2 need no OS, MMU or disk. G4's reference point: for Volta, an L2
miss is about 375 cycles with a TLB hit and 1,029 with a TLB miss (Jia et
al. 2018, as recorded in campaign 3). Host-link figures have not been
researched yet.

### Suggested order

1. G1, then G2: small, and they bear on the main question about parallel
   computing, when moving the data costs more than computing on it.
2. C1 and C2: the base for everything with an OS.
3. S1 and S2.
4. C3, C4, C5.
5. G3, then G4 and G5 if wanted.

## 2026-11-30 — Open questions and limits

Owner decisions:

1. When this starts: after campaign 3 and the
   [remeasurement](2026-11-30-remeasurement-plan.md), and before or after
   Part III stages 13 and 14 (neither of which depends on it). Recommended:
   not before the measurements, since G and C stages change what they
   measure.
2. Which tracks are wanted at all, and whether C5 (a real memory-hierarchy
   level) is a goal or the storage device alone is enough.
3. Media model: flash-like (erase before write, as an SSD) or rewritable
   blocks (as a disk is seen by software).
4. Whether this becomes its own site chapter.

Limits and risks, unmeasured:

- Simulation speed. The two-SM GPU runs about 11–12 cycles per second
  (campaign 3 probe), and an OS with paging needs long CPU runs, probably
  only practical on compact forms.
- Host memory. Added CPU and GPU structures must fit the build and run
  limits of this machine.
- Out of scope: mechanical disk timing, NAND translation layers, NVMe and
  PCIe protocols, file systems, multiple CPUs and their cache coherence.

Not verified: no build or test was run for this plan.
