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
set is drafted in `docs/reference/gpu-instruction-set.md`. Next: the
owner's review of the draft, then the assembler and reference simulator.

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

## Open

- Owner review of the instruction-set draft and its own choices (listed
  2026-11-20).
- The kernels' inputs and expected results (with D5's host build); a
  check that `compile-ptx.sh` keeps working (not in CTest).
- Stage 7a's code: assembler, reference simulator with the hazard check.
