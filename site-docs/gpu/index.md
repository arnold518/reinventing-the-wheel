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
| [8.6. The Full SM](8.6.md) | Four sub-partitions on one SM, the block barrier across them, atomics, the special-function unit, the tensor unit (`wmma`) |
| [8.7. The GPU](8.7.md) | The command processor, the crossbar, L2 slices, memory controllers and the copy engine; whole CUDA programs from the host's first copy to its last |
| [8.8. Experiments](8.8.md) | Campaign 3: the CPU, the accelerator and the GPU on the same work; warps against memory delay, SMs, tensor cores, latencies against Volta |

## Reading this chapter

Component sections follow the pattern of the earlier chapters: **IO pins →
behavior → implementation → examples → source and tests**. The lane units
and the core open in the simulator's **GPU** menu group, after Floating
point. The core opens at **Block**, the fidelity between gates and compact
parts: each named step of a unit is one part, so the 4-thread core is
about 1,400 parts instead of every gate.

What exists today is stage 12 of the plan: one core running one warp at
a time (8.3); a sub-partition running several warps with a scheduler and
a scoreboard (8.4); the memory path with numbered requests, shared memory
and an L1 (8.5); the full SM of four sub-partitions with atomics and a
special-function unit (8.6), and the tensor unit for `wmma` in a
32-thread sub-partition (8.6); and the GPU that runs whole programs from
the host's commands, with 1, 2 or 4 SMs (8.7). Campaign 3 (8.8) compares
the CPU, the accelerator and the GPU on the same work. Not built: tensor
cores in the full SM or the GPU (their SMs have 8- and 4-thread warps),
per-thread program counters and graphics.
