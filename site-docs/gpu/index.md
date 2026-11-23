# § 8. The GPU

The tensor core of [chapter 7](../float/index.md) is one unit of a GPU.
This chapter builds the GPU around it, starting from the program: CUDA
kernels compiled to NVIDIA's intermediate language (PTX), translated to a
binary in a Volta-shaped instruction set, and run by a core built from
gates. The machine grows in stages, as the RISC-V processor of
[chapter 4](../rv32i/4.1/index.md) did from a single-cycle core to a
pipeline.

Three ideas carry the chapter.

1. **Real rules, small sizes.** The instruction set follows Volta's
   published facts: 128-bit instructions, latencies measured on a V100,
   stall counts and dependency barriers set by the compiler. Every size
   (threads per warp, lanes, registers) is a parameter, so the same design
   is built small enough to simulate at gate level.
2. **One warp, many threads.** A GPU runs 32 threads in lockstep (a warp)
   on one instruction stream. When they disagree at a branch, the warp
   runs one side at a time and joins them again ([8.1](8.1.md)).
3. **Software is the reference.** A reference simulator runs the same
   binary one warp instruction at a time; every piece of hardware is
   checked against it, instruction by instruction.

## Contents

| Section | What it covers |
| --- | --- |
| [8.1. From CUDA to the Binary](8.1.md) | The kernel list, PTX, the translator, the 128-bit instruction format, branch reconvergence, the reference simulator |
| [8.2. Lane Units](8.2.md) | The integer lane, the FP32 lane and the slow unit (divide, square root, conversions) |
| [8.3. The SIMT Core](8.3.md) | One warp of the Pascal-style binary on gates: fetch, register files, passes over the lanes, the reconvergence stack, memory |
| [8.4. Many Warps on a Sub-partition](8.4.md) | Several warps of a block on one sub-partition: the warp scheduler, the dependency barriers as a scoreboard, the banked register file, `BAR.SYNC`, and what latency hiding needs |
| [8.5. The Memory Path](8.5.md) | The GPU's memory protocol: numbered requests, several in flight, answers in any order; the register rule that lets pipelined units meet |

## Reading this chapter

Component sections follow the pattern of the earlier chapters: **IO pins →
behavior → implementation → examples → source and tests**. The lane units
and the core open in the simulator's **GPU** menu group, after Floating
point. The core opens at **Block**, the fidelity between gates and compact
parts: each named step of a unit is one part, so the 4-thread core is
about 1,400 parts instead of every gate.

What exists today is stage 9 of the plan: one core running one warp at a
time (8.3), and a sub-partition running several warps of a block with a
scheduler and a scoreboard (8.4), with up to 16 memory requests in
flight (8.5). Shared memory, the caches and the whole GPU come next.
