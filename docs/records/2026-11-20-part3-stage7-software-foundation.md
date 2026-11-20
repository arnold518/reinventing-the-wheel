# Part III stage 7: the GPU's software foundation

Started: 2026-11-20. Status: open. Code state: `alpha` at `2785081` plus
the uncommitted Part I/II fixes and Part III budget work
([budget record](2026-11-17-part3-simulation-budget.md)).

## Summary

Stage 7 (decision D2 of the
[roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md), 2026-11-18) is
split into 7a (instruction set, assembler, reference simulator), 7b (PTX
translator) and 7c (CUDA build script), and starts with a kernel list. The
owner accepted the starting list below on 2026-11-20; it can and will
grow. The instruction set follows Volta's real rules (128-bit
instructions with compiler-set stalls and dependency barriers, 255
registers, 7 predicates, separate memory spaces), and the translator emits
two binaries, Pascal-style for stage 8 and Volta-style for stage 13
(replacing D6), in one format. The facts were checked against Jia et al.
2018 and NVIDIA's Volta Tuning Guide (one correction: the yield flag; two
conventions not documented: the parameter offset and stack-pointer slot).
The ten kernels are written and compile to 67 PTX forms; the instruction
set is drafted in `docs/reference/gpu-instruction-set.md` (accepted by the
owner, "looks good"). Stage 7a has the encoding (Volta's field positions
where Jia et al.'s FFMA word shows them), the assembler and the
disassembler, checked by `GpuAssemblerTest`, and the reference simulator
for both binaries, checked by `GpuReferenceSimulatorTest`; the PTX
interpreter, the PTX translator and the build path are done, and nine of
the ten kernels run from CUDA source on the reference simulator in both
binaries, equal to the interpreter and the host build (`GpuKernelListTest`).
`wmma_gemm` waits for stage 11. Next: stage 8 (the minimal SIMT core in
hardware). (A two-GPU plan with AMD first was chosen and reverted on
2026-11-21.)

## 2026-11-20 — Owner: the starting kernel list

The GPU supports exactly the PTX forms these kernels compile to (D2): the
list sets stage 7a's instructions, 7b's accepted PTX, which hardware each
stage 8–12 needs, the tests (each kernel against the same source run on the
host, D5) and what campaign 3 measures.

**The list is a starting point. It can and will grow** (owner, 2026-11-20):
adding a kernel adds the PTX forms it uses to the instruction set and the
translator, and its test to the stage that first runs it. Anything not on
the list is left out on purpose until a kernel needs it.

| Kernel | What it does | What it requires | First stage |
| --- | --- | --- | --- |
| Vector add, SAXPY (`y = a*x + y`) | one element per thread | thread IDs, global load and store, add, FMA | 8 |
| Divergent kernel | `if`/`else` per thread; a loop of different trip counts per thread | the per-warp mask stack | 8 |
| Reduction | sums an array in shared memory in rounds | shared memory, barriers (`bar.sync`) | 9–11 |
| Histogram | many threads add into the same bins | global atomics (`atom.global.add`) | 9–11 |
| Normalize | `x / sqrt(sum)` | `div.rn.f32`, `sqrt.rn.f32` in the special-function unit (D8) | 9–11 |
| Shuffle and ballot | threads of a warp exchange values and vote | `shfl.sync`, `vote.sync.ballot` (correct only at warp size 32) | 9–11 |
| Stencil | each output from its neighbours; a local array and a `switch` | local memory (stack, `%SP`), jump tables | 9–11 |
| Tiled matrix multiply | tiles loaded into shared memory | coalescer, L1, several requests in flight | 10 |
| Tensor-core matrix multiply (`wmma`) | a warp multiplies 16 × 16 tiles | tensor cores in the SM, the `wmma` mapping (P8) | 11 |
| MLP and CNN inference | Parts I and II's MNIST networks | a whole CUDA program on the GPU; campaign 3 | 12 |

The five middle kernels (reduction, histogram, normalize, shuffle and
ballot, stencil) were compiled on 2026-11-17 with `clang-18` to 32-bit
PTX: 44 instruction forms, listed in the evaluation record. The others are
not written or compiled yet. Each kernel declares the warp sizes it
supports (2026-11-10).

## 2026-11-20 — Owner: follow real-world rules

On the instruction-set choices (width, registers, predicates, memory
spaces): "let's try to use real-world rules". The instruction set follows
Volta's machine code (SASS) wherever its rules are public or measured
(NVIDIA's CUDA Binary Utilities instruction list; Jia et al. 2018), and
says where it cannot (bit encodings and some semantics are unpublished).
The details are being explained to the owner; nothing is fixed yet.

## 2026-11-20 — The instruction set follows Volta's rules

Following the previous section, the four choices take Volta's rules. The
facts below were recalled from NVIDIA's CUDA Binary Utilities instruction
list and Jia et al. 2018, **not yet checked against those sources**; each
is checked before the instruction set is written down.

- **Format and dependencies.** 128-bit instructions (fetched as two
  64-bit halves: wires carry at most 64 bits), each carrying compiler-set
  control information: stall count, yield, write and read dependency
  barrier, wait mask over 6 barriers per warp, operand reuse. Fixed-latency
  results are covered by stall counts that the hardware does not check;
  variable-latency results (memory, special-function unit, shuffles) by the
  dependency barriers. Stage 9's scoreboard becomes these barriers. The
  translator computes stalls and barriers; the reference simulator reports a
  register read before its value is ready instead of silently using the old
  value. The bit layout is ours (Volta's is unpublished).
- **Registers.** `R0`–`R254` plus `RZ`; 64-bit values in even/odd pairs;
  64 KB per sub-partition; allocated per warp in units of 256 (per thread a
  multiple of 8); a launch that does not fit fails. The translator allocates
  physical registers and spills to local memory; a register cap per kernel
  as `-maxrregcount` and `__launch_bounds__`. Two register banks with
  conflict cycles (Jia et al.), relieved by the reuse bits.
- **Predicates.** `P0`–`P6` plus `PT`; a guard on every instruction
  (`@P`, `@!P`); compares that combine with a second predicate; `SEL`. The
  translator may if-convert short branches.
- **Memory spaces.** `LDG`/`STG`, `LDS`/`STS`, `LDL`/`STL`, `LDC` and
  constant operands `c[bank][offset]`, generic `LD`/`ST`, atomics `ATOMG`,
  `ATOMS`, `RED`; special registers through `S2R`. Kernel parameters in
  constant bank 0 from `0x160`, block sizes from `0x0`, the stack pointer
  `R1` loaded from `c[0x0][0x28]`. Local memory interleaved across lanes.

## 2026-11-20 — Owner: two binaries, as real compilers emit (replaces D6)

Replaces decision D6 of 2026-11-18 ("one binary for both schemes"). As on
real hardware, the pre-Volta and Volta branch schemes get different
machine code, and the translator emits either, as `ptxas` does for
`sm_60` and `sm_70`:

- stage 8 runs Pascal-style code: `SSY`/`SYNC` and a per-warp mask stack;
- stage 13 runs Volta code: convergence barriers (`BSSY`/`BSYNC`,
  `WARPSYNC`) and per-thread program counters.

Not copied from Pascal: its 64-bit encoding with one control word per
three instructions. Both binaries use the one Volta-style 128-bit format
and register model; they differ in the branch and convergence
instructions (confirmed by the owner, 2026-11-20: "same format for
both").

Each kernel's test runs both binaries once stage 13 exists; the
translator's divergence analysis (where threads split and rejoin) is shared
by both outputs.

## 2026-11-20 — The Volta facts checked against sources

Checks the recalled facts of "The instruction set follows Volta's rules"
above; where this section differs, it replaces them. Sources:

- [J] Jia, Maggioni, Staiger, Scarpazza, "Dissecting the NVIDIA Volta GPU
  Architecture via Microbenchmarking", arXiv:1804.06826 (2018), read in
  full text: §2 (instructions), §3 (memory hierarchy), §4 (latency),
  appendix (opcodes of Pascal and Volta).
- [T] NVIDIA Volta Tuning Guide (CUDA 9.1 archive), §1.4.1.2 and §1.4.3.2.
- [B] sm_70 `cuobjdump -sass` listings in NVIDIA's CUDA 11.0/11.2 Binary
  Utilities documents (examples only), found by web search, not read in
  full; the current Binary Utilities page lists opcodes only from Turing on.
- [N] An NVIDIA forum reply quoting Nsight Compute's occupancy data
  (secondary).

| Fact | Result | Source |
| --- | --- | --- |
| One 128-bit word per instruction with its own control information; Pascal and Maxwell: 64-bit instructions, one control word per 3 (Kepler 7) | confirmed | [J] §2 |
| Use of the 128 bits | at least 91 instruction bits, at least 23 control bits, 14 unused; opcode 10–13 bits in the low bits | [J] §2, §2.3 |
| Control fields | confirmed, 21 bits: reuse 4, wait barrier mask 6, read barrier 3, write barrier 3, yield 1, stall 4 | [J] §2.1 |
| Stall | 0–15 cycles before the warp's next instruction | [J] §2.1 |
| Yield | **corrected**: set = the scheduler prefers to stay on this warp; cleared = prefers another warp, which costs one cycle and voids the reuse flags | [J] §2.1 |
| Dependency barriers | confirmed: 6; variable-latency writers set a write barrier, consumers wait by mask; read barriers protect registers being stored | [J] §2.1 |
| Fixed-latency results are covered only by stall counts, unchecked by hardware | **not stated** by the paper; it says they "can be statically scheduled by the assembler". Our reference simulator will report such a read either way | [J] §2.1 |
| Register banks | confirmed and refined: 2 banks, 64 bits wide, bank = register index mod 2; an FFMA conflicts only when all three sources are in one bank | [J] §3.5 |
| Reuse cache | 4 caches, one per source operand slot | [J] §2.1 |
| Predicates | confirmed: guard of 4 bits (negate + 3-bit index), so P0–P6 and PT | [J] §2.3 |
| Issue | one dispatcher per processing block, no dual issue; scheduler = warp id mod 4 | [J] §2.1, §2.2 |
| Registers per thread | confirmed: at most 255 | [T] |
| Register file | 64 K 32-bit registers per SM (64 KB per sub-partition) | [T], [J] fig. 3.1 |
| Warps, blocks per SM | 64 warps, 32 blocks | [T] |
| Allocation | 256 registers per warp, so per thread a multiple of 8 | [N] only |
| Shared memory | 0, 8, 16, 32, 64 or 96 KB of a 128 KB combined L1/shared | [T] |
| Branch instructions | confirmed: Volta has `BSSY`, `BSYNC`, `BREAK`, `BMOV`, `WARPSYNC`, `CALL`; Pascal has `SSY`, `SYNC`, `BRK`, `PBK`, `CONT`, `PCNT`, `CAL`, absent on Volta | [J] appendix |
| Memory instructions | confirmed on Volta: `LD`, `LDG`, `LDL`, `LDS`, `LDC`, `ST`, `STG`, `STL`, `STS`, `ATOM`, `ATOMG`, `ATOMS`, `RED`, `S2R`, `CS2R`, `SHFL`, `VOTE`, `MATCH`, `BAR` | [J] appendix |
| Kernel parameters at `c[0x0][0x160]` | **not documented**: seen in sm_70 listings of CUDA 11.x; later toolkits' sm_70 listings differ. A compiler convention, not hardware; ours to fix | [B] |
| Stack pointer `R1` from `c[0x0][0x28]` | **not documented**: seen in compiled listings (sm_80, CUDA 12.x sm_70) | [B] |

Latencies on Volta, in cycles ([J] Table 4.1–4.2, Table 3.1, fig. 3.2):

| What | Cycles |
| --- | ---: |
| `IADD3`, `SHF`, `LOP3`, `SEL`, `MOV`, `FADD`, `FFMA`, `FMUL`, `ISETP`, `FSET`, `FSETP` | 4 |
| `IMAD`, `FMNMX`, `DSET`, `DSETP` | 5 |
| `HADD2`, `HMUL2`, `HFMA2` | 6 |
| `DADD`, `DMUL`, `DFMA` | 8 |
| `POPC` | 10 |
| `FLO`, `BREV`, `MUFU` | 14 |
| Shared memory load, no conflict | 19 |
| L1 constant broadcast | ~27 |
| L1 hit | 28 |
| L2 hit | ~193 |
| L2 miss, TLB hit | 375 |
| Shared atomic, no contention / global atomic | 6 / 36 |

Consequences: the format and rules of the earlier section stand, with the
yield flag corrected and the bank rule refined. The parameter offset and
stack-pointer slot are compiler conventions, not hardware: we take
`c[0x0][0x160]` and `c[0x0][0x28]` as seen in CUDA 11.x sm_70 code and say
so. Still to read for the instruction set's full opcode list: the CUDA
11.x Binary Utilities "Volta instruction set" table.

## 2026-11-20 — The kernel list written and compiled; the instruction set drafted

**Kernels.** The ten kernels of the list are in `tools/gpu/kernels/`, one
file per row (vector add and SAXPY; `if_else` and `collatz_steps`;
`block_sum`; `histogram256` with shared then global atomics; `normalize4`;
`warp_sum_and_count`; `stencil5`; `matmul_tiled`; `wmma_gemm`; `dense`,
`conv3x3_relu`, `maxpool2`), with `cuda_min.h` (CUDA spellings on clang's
built-ins, no NVIDIA SDK) and `compile-ptx.sh`, which compiles each to
32-bit PTX for `sm_70` and lists its instruction forms. The five kernels
compiled on 2026-11-17 were in an old session's scratchpad and are gone;
these are new sources of the same kinds. Each file states what it
requires, its first stage and its warp sizes.

Result (`clang-18`, `-O2`, `+ptx61`): all ten compile; **67 PTX forms**
in all (per file: vector add 14, divergent 19, reduction 20, histogram 20,
normalize 15, warp operations 19, stencil 24, tiled matrix multiply 22,
`wmma` 16, MLP/CNN 29). New against 2026-11-17's 44: `atom.shared.add`,
`ld.global.u8`, `max.s32`/`max.f32`, `neg.s32`, `or.pred`, `rem.s32`,
`selp`, the five `wmma.*` forms and a few more comparison types. The stencil
keeps its weights in local memory (`__local_depot`, `%SP`); its switch
compiled to branches, not a jump table. Not checked yet: that the kernels
compute the right results (that needs the reference simulator and D5's
host build).

**Instruction set.** Drafted in
[the GPU instruction set](../reference/gpu-instruction-set.md) (marked
draft, not implemented): thread and warp state; memory spaces and the
constant bank 0 layout; the 128-bit layout (ours) with Volta's control
bits at bits 105–125; the dependency rule; 52 opcodes the list needs, with
Volta's opcode numbers from [J]'s appendix where it lists them; the two
binaries' reconvergence instructions with the `if_else` example both ways;
the PTX-to-machine-code mapping for all 67 forms; the stated differences
from Volta. Choices made in the draft that are ours (to review):

- which instructions count as fixed latency (the 4-, 5- and 6-cycle
  groups; everything else uses a dependency barrier);
- an explicit operand-form field (Volta folds the form into the opcode
  number; [J] lists only the register forms' numbers);
- our numbers `0x1Fxx` for `FDIV`, `FSQRT` (D8, not Volta), `IMNMX`, `I2F`,
  `F2I`, `PLOP3` (Volta has them but [J] gives no number) and the
  Pascal-only `SSY`, `SYNC`, `PBK`, `BRK`;
- `div.s32`/`rem.s32` expanded into a sequence as `ptxas` does (Volta has
  no integer divide).

Not checked against a source: Volta's 16 convergence barriers.

## 2026-11-21 — Stage 7a: encoding, assembler and disassembler

The work committed so far was committed first (`878f649`, owner's "go").

**Layout corrected to Volta's positions (replaces the draft's §3).** Jia
et al. §2 print one real Volta word, `FFMA R140, R11, R4, R142` =
`0x000fc4000000008e_000000040b8c7223`. Read field by field it gives
Volta's positions: opcode bits 0–11 (`0x223`), guard 12–15 (`0x7`, `PT`),
`Rd` 16–23 (`0x8c` = 140), `Ra` 24–31 (`0x0b`), `Rb` 32–39 (`0x04`), `Rc`
64–71 (`0x8e` = 142), and the control bits from bit 105 (stall 2, yield
clear, no barriers), with zeros between. The layout now uses those
positions and keeps ours only for what the word does not show (B form,
`Pd`, `Pd2`, `Ps`, modifiers); a field an opcode does not use is zero, as in
Volta's word. Our opcode numbers became `0xFxx` (12 bits).

**Code** (in `SimulatorLib`):

- `include/gpu/GpuIsa.hpp`, `src/gpu/GpuIsa.cpp`: 51 opcodes (the draft's
  52 without `HMMA`, left for stage 11) with format, binary, fixed or
  variable latency, allowed operand forms, modifier groups; `encode()`
  rejects out-of-range fields and fields the format does not use;
  `decode()` rejects unknown opcodes and any bit `encode()` would not set.
- `include/gpu/GpuAssembler.hpp`, `src/gpu/GpuAssembler.cpp`: text to
  instructions with labels and relative branch targets; instructions to
  text; the syntax is in the reference's new §9.
- `tests/cpp/GpuAssemblerTest.cpp` (CTest labels `gpu`, `reference`).

**Check** (`build-accel`, under a 2.2 GB cap): `GpuAssemblerTest` passed:
Volta's FFMA word encodes bit for bit and disassembles to the same text; a
program using all 51 opcodes, 200 random instructions per opcode (10,200)
and the reference's SAXPY and `if_else` listings survive encode → decode
and disassemble → assemble unchanged; 22 malformed lines and words are
rejected. The first run found one parser error (a negated absolute
constant, `-|c[..]|`), fixed. No other test was run; the full suite was
not run.

## 2026-11-21 — Stage 7a: the reference simulator (Pascal-style)

`include/gpu/GpuReferenceSimulator.hpp`, `src/gpu/GpuReferenceSimulator.cpp`
(in `SimulatorLib`): `runKernel(program, launch, memory, options)` runs a
grid; `GlobalMemory` is the GPU's own memory with a bump allocator;
`KernelLaunch` holds grid, block, shared and local sizes and the
parameters. Its rules are in the reference's new §10:

- every opcode's meaning, FP32 through the float reference
  (`include/fp/FloatReference.hpp`); the meanings that are our choice are
  listed (canonical NaN, `MUFU` precision, `IMAD.HI`, `SHF` clamping, `FLO`,
  `F2I` saturation, `SHFL`, atomics in lane order, generic windows);
- the Pascal-style reconvergence stack (`SSY`/`SYNC`/`PBK`/`BRK`, divergent
  `BRA`, `EXIT`), `BAR.SYNC` across the block's warps; the Volta-style
  instructions are rejected for now;
- the dependency check: stall counts against fixed latencies, write
  barriers on variable-latency results, waits before reads and rewrites,
  read barriers held to.

A consequence of the fixed-latency rule (only instructions Jia et al.
measured are fixed): `LEA`, `IMNMX`, `FSEL`, `PLOP3`, `S2R` and the
conversions need write barriers. Real Volta code very likely treats `LEA`
and the others as fixed 4-cycle instructions; a measurement or the owner
may widen the fixed list.

**Check:** `GpuReferenceSimulatorTest` (labels `gpu`, `reference`)
passed, 220 checks in 0.02 s: 45 single-instruction cases on 64 lanes
against the host and the float reference; SAXPY (1,000 elements, 4 blocks,
with control bits as a translator must write them) passes the dependency
check and equals the host's FMA bit for bit; if/else and a Collatz loop
with `BRK` at warp sizes 32 and 8; a 256-thread shared-memory reduction
equal to the same tree on the host bit for bit; a 3-block histogram with
shared and global atomics; warp shuffle sums and ballot counts; local
memory with a run-time index; load sizes and sign extension, register
pairs, generic addresses, register-indexed constants, atomics in lane
order; 16 error cases. The first runs found four mistakes in the test's
own expectations (an `LDC` index in lanes not bytes, a Collatz start that
overflows 32 bits, atomics expected in lane order across a divergent
branch, a lookup table), none in the simulator. `GpuAssemblerTest` still
passes. The full suite was not run.

## 2026-11-21 — Comparison with AMD; NVIDIA stage 7 paused

The owner asked how the AMD route would compare. Eight of the ten kernels
(all but the warp-operation and tensor-core ones, which use NVIDIA-only
built-ins) were compiled for AMD's `gfx906` with the local `clang-18 -x hip
--offload-arch=gfx906 -nogpulib -nogpuinc --cuda-device-only -O2` and an
AMD variant of the header (scratchpad only): all compile, using **105
distinct AMD opcodes** (scalar, vector, LDS, global, waits) against 57 PTX
forms for the same kernels. Static instruction counts per kernel, AMD
against PTX: vector add 55/42, divergent 73/45, reduction 54/45, histogram
43/34, normalize 90/29 (a correctly rounded divide is a six-instruction
sequence), stencil 115/111, tiled matrix multiply 114/125, MLP/CNN 340/194
(64-bit addresses). Divergence appears as `EXEC`-mask instructions the
compiler writes (`s_and_saveexec_b64`, `s_or_b64 exec`), not hardware
reconvergence.

The owner chose to build both GPUs, AMD (CDNA1) first, on one shared back
half (the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md),
2026-11-21). This record's NVIDIA work is **paused** at `5745fb7` and
resumes as stage N7 after the AMD GPU.

## 2026-11-21 — Resumed: back to NVIDIA only

The two-GPU plan of the previous section was reverted the same day (the
roadmap, "back to NVIDIA only"). This record's work resumes: next, the
Volta-style reconvergence in the reference simulator, then 7b.

## 2026-11-21 — Stage 7 software complete: Volta-style reconvergence, PTX interpreter, translator, build path

The owner asked for all the software pieces of stage 7 ("do all until
software stages"). Two choices made on the way, both easy to change:
the strict fixed-latency rule is kept (`LEA`, `IMNMX`, `FSEL`, `PLOP3` use
barriers; the owner's question stays open), and `wmma_gemm` waits for
stage 11 (its translation needs the tensor-core mapping, P8), so stage 7
covers the other nine files.

**1. Volta-style reconvergence** in the reference simulator: a program
counter and a state per thread; each step runs the ready threads sharing the
lowest program counter; `BSSY`/`BSYNC`/`BREAK`/`WARPSYNC`; `BAR.SYNC` per
thread across the block; deadlocks reported. Reference §10.
`GpuReferenceSimulatorTest` gained the Volta-style if/else and Collatz loop
(warp sizes 32 and 8), `BAR.SYNC` with `WARPSYNC` and shuffles across 64
threads, and a deadlock (394 checks, passed).

**2. PTX parser and interpreter** (`include/gpu/Ptx.hpp`,
`PtxInterpreter.hpp`): the PTX of the kernel list; threads run one at a
time and meet at `bar.sync` and the warp-wide `shfl.sync`/`vote.sync`.

**3. PTX translator** (`include/gpu/PtxTranslator.hpp`, tool
`gpu_translate`): control flow (loops, reconvergence points, Pascal-style
`SSY`/`SYNC`/`PBK`/`BRK`, Volta-style `BSSY`/`BSYNC`/`WARPSYNC`),
instruction selection for every form the nine files use, an integer
division sequence (107 instructions for the four forms), graph-colouring
register allocation without spilling, and control bits (stalls and
barriers, waits at every block boundary). Reference §11.

**4. Build path and host build:** `tools/gpu/kernels/build-kernel.sh`
(clang, then `gpu_translate` for both binaries); `cuda_host.h` compiles the
same `.cu` files for the host with a host thread per CUDA thread (D5's
second check); the PTX is kept in `tests/fixtures/gpu` so tests need no
clang.

**Check:** `GpuKernelListTest` passed (about 2 s): 25 launches of 13
kernels (vector add, SAXPY, if/else, Collatz, block sum, histogram,
normalize, warp sum and ballot, stencil in 5 modes × 2 radii, tiled matrix
multiply 40 × 40, dense with and without ReLU, convolution, max pooling).
For each: the interpreter; both translated binaries on the reference
simulator with the dependency check on, GPU memory equal to the
interpreter's byte for byte; the host build equal (integers) or within a
relative 1e-5 (floats). 4,096 division pairs (edge values and random) in
both binaries equal to the rule, which equals C's for nonzero divisors.
`wmma_gemm` is rejected with the stage-11 message. `GpuAssemblerTest` and
`GpuReferenceSimulatorTest` pass. The full suite was not run.

Translated sizes (Pascal / Volta instructions, registers): vector add 24 /
24, 6; SAXPY 22 / 22, 5; Collatz 34 / 35, 5; block sum 58 / 63, 8;
histogram 42 / 43, 10; normalize 31 / 31, 7; warp sum 38 / 44, 9; stencil
132 / 143, 12; tiled matrix multiply 137 / 136, 19; dense 89 / 93, 15;
convolution 151 / 151, 15; max pooling 127 / 127, 14.

Found on the way:

- clang turns `if_else` into a select (`selp`), so after optimization it
  has no branch; the Collatz loop, the reduction, histogram, stencil and
  matrix multiply do diverge.
- clang's loop shape (a zero-trip check before a rotated loop) makes the
  loop's exit also the reconvergence point of the check; the Pascal-style
  binary handles it with a `BRK` to a `SYNC` stub.
- A first Volta-style version put a `BSYNC` on every edge into a
  reconvergence point; threads released at different addresses stayed
  apart, a later `BSSY` overwrote the barrier, and the tiled matrix
  multiply deadlocked. One `BSYNC` at the reconvergence point itself (as
  real code does) fixed it.
- Test-side fixes: `[%r+-4]` offsets, vector operands and instructions
  spread over lines in the parser; the irreducible-flow check now uses a
  depth-first search.

## Open

- Owner review of the instruction-set draft and its own choices (listed
  2026-11-20).
- `compile-ptx.sh` and `build-kernel.sh` are not run by CTest (they need
  clang).
- Owner review of stage 7's software and a commit.
- Translator limits that later kernels may hit: spilling, 64-bit values,
  vector loads, `wmma` (stage 11), guarded division.
- Owner: whether unmeasured simple instructions (`LEA`, `IMNMX`, `FSEL`,
  `PLOP3`) count as fixed 4-cycle instructions.
