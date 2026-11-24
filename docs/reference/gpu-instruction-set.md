# GPU instruction set

Status: **implemented in software (Part III stage 7); no hardware yet.**
The encoding (§3), the opcodes (§5) and the assembly text (§9) are in
`include/gpu/GpuIsa.hpp` and `include/gpu/GpuAssembler.hpp`
(`GpuAssemblerTest`); the reference simulator (§10,
`include/gpu/GpuReferenceSimulator.hpp`) runs both binaries
(`GpuReferenceSimulatorTest`); the PTX translator and interpreter (§11) are
in `include/gpu/PtxTranslator.hpp` and `include/gpu/PtxInterpreter.hpp`
(`GpuKernelListTest`). The design and its decisions are in the
[stage 7 record](../records/2026-11-20-part3-stage7-software-foundation.md).

The GPU runs its own machine code, shaped after NVIDIA Volta's (SASS).
CUDA kernels compile to PTX with `clang`, and our translator turns PTX into
this code, as NVIDIA's `ptxas` does. The rules follow Volta wherever they
are public or measured. Sources:

- [J] Jia, Maggioni, Staiger, Scarpazza, "Dissecting the NVIDIA Volta GPU
  Architecture via Microbenchmarking", arXiv:1804.06826 (2018): format,
  control bits, register banks, latencies, opcode numbers (appendix).
- [B] NVIDIA CUDA 11.8 Binary Utilities, Table 6 "Volta Instruction Set"
  and Table 5 "Maxwell and Pascal Instruction Set": opcode names.
- [T] NVIDIA Volta Tuning Guide: register and occupancy limits.

Where something is our own choice, the text says so. Volta's bit layout is
not published, so ours is our own.

## 1. What a thread and a warp hold

| State | Count | Notes |
| --- | --- | --- |
| General registers `R0`–`R254` | up to 255 per thread [T] | 32 bits; a 64-bit value uses an even/odd pair `R2:R3` |
| `RZ` (index 255) | — | reads 0, ignores writes |
| Predicates `P0`–`P6` | 7 per thread [J] | 1 bit each |
| `PT` (index 7) | — | always true; writes ignored |
| Dependency barriers `SB0`–`SB5` | 6 per warp [J] | count outstanding variable-latency results (§4) |
| Pascal binary: reconvergence stack | per warp | entries pushed by `SSY`, `PBK` and divergent branches (§6) |
| Volta binary: convergence barriers `B0`–`B15` | per warp | 16 is Volta's count as remembered, not yet checked against a source |
| Program counter | per warp (Pascal binary); per thread (Volta binary, stage 13) | byte address of a 16-byte instruction |
| Active mask | per warp | one bit per thread |

Special registers, read with `S2R`: `SR_TID.X/Y/Z`, `SR_CTAID.X/Y/Z`,
`SR_LANEID`, `SR_CLOCKLO`.

Register file: 64 KB per sub-partition, 64 K registers per SM [T]. Registers
are allocated per warp in units of 256, so per thread a multiple of 8
(secondary source). A launch whose block does not fit fails. Two banks,
64 bits wide; a register's bank is its index mod 2; an instruction whose
three register sources are all in one bank takes an extra cycle [J].

## 2. Memory spaces

| Space | Instructions | Addressing |
| --- | --- | --- |
| Global | `LDG`, `STG`, `ATOMG`, `RED` | 32-bit byte address (Volta: 64-bit; ours is 32-bit, decision D3) |
| Shared | `LDS`, `STS`, `ATOMS` | offset in the block's shared window; 0–96 KB of a 128 KB L1/shared [T] |
| Local | `LDL`, `STL` | per-thread offset; stored in global memory, interleaved across the 32 lanes so one address across a warp is one request |
| Constant | `LDC`, or an operand `c[bank][offset]` | banks of up to 64 KB |
| Generic | `LD`, `ST` | the address chooses global, shared or local by window |

Constant bank 0 layout (compiler convention seen in CUDA 11 sm_70 code,
not documented by NVIDIA; ours to keep):

| Offset | Content |
| --- | --- |
| `0x00`, `0x04`, `0x08` | `blockDim.x/y/z` |
| `0x0c`, `0x10`, `0x14` | `gridDim.x/y/z` |
| `0x28` | initial stack pointer; every kernel starts with `MOV R1, c[0x0][0x28]` |
| `0x160` onward | the kernel's parameters, in order, each aligned to its size |

## 3. Instruction format

Every instruction is 128 bits, one per 16-byte address, carrying its own
control bits [J]. The hardware fetches it as two 64-bit words (a wire
carries at most 64 bits). The fields marked "Volta" sit where Volta has
them: [J] §2 shows one real word, `FFMA R140, R11, R4, R142` =
`0x000fc4000000008e_000000040b8c7223`, and our encoder reproduces it bit
for bit (`GpuAssemblerTest`). The rest of the layout is ours.

| Bits | Field | Meaning | Position |
| --- | --- | --- | --- |
| 0–11 | opcode | Volta's opcode number where [J]'s appendix lists one; ours (`0xFxx`) otherwise (§5) | Volta |
| 12–15 | guard | bits 12–14 a predicate index (7 = `PT`), bit 15 negate: the instruction runs only in threads where the guard holds | Volta |
| 16–23 | `Rd` | destination register (255 = `RZ`) | Volta |
| 24–31 | `Ra` | first source register | Volta |
| 32–63 | B operand | register form: `Rb` in bits 32–39 (Volta); immediate: the 32-bit value; constant `c[bank][offset]`: offset in 32–47, bank in 48–52. Memory instructions: a signed byte offset added to `Ra`; branches: the target relative to the next instruction | Volta for `Rb` |
| 64–71 | `Rc` | third source register | Volta |
| 72–73 | B form | 0 register, 1 immediate, 2 constant (Volta folds this into the opcode number) | ours |
| 74–76 | `Pd` | destination predicate | ours |
| 77–79 | `Pd2` | second destination predicate | ours |
| 80–83 | `Ps` | source predicate (bits 80–82) and its negate bit (83): `SEL`, compare combining, `VOTE` | ours |
| 84–85 | — | zero | |
| 86–104 | modifiers | 19 bits per opcode (§5): comparison, type, size, rounding, operand negation and absolute value, lookup table, shift, special register, barrier index | ours |
| 105–108 | stall | 0–15 cycles before this warp's next instruction [J] | Volta |
| 109 | yield | 1: the scheduler prefers to stay on this warp; 0: prefers another warp, costing a cycle and voiding the reuse flags [J] | Volta |
| 110–112 | write barrier | barrier released when this instruction's result is written (7 = none) [J] | Volta |
| 113–115 | read barrier | barrier released when this instruction's sources have been read (7 = none) [J] | Volta |
| 116–121 | wait mask | barriers this instruction waits for before issuing [J] | Volta |
| 122–125 | reuse | keep source operand slot 0 (`Ra`), 1 (B), 2 (`Rc`) in the reuse cache [J] | Volta |
| 126–127 | — | zero | |

A field the opcode does not use is zero, so an `FFMA` has zeros in bits
72–104 as Volta's word does. A word with a bit outside its opcode's fields
is not an instruction (the decoder rejects it).

## 4. Dependencies: who waits for what

The translator, not the hardware, schedules dependencies, as `ptxas` does
on Volta [J]:

- **Fixed-latency instructions** (table below) are covered by stall
  counts: the translator places enough stall cycles between a producer and
  its first consumer.
- **Variable-latency instructions** (memory, atomics, shuffles, votes,
  `S2R`, the special-function unit, the tensor core) set a write barrier;
  each consumer waits on it with its wait mask. A store that reads
  registers while it runs sets a read barrier; a later instruction that
  overwrites those registers waits on it.
- **Checking.** [J] does not say whether Volta's hardware checks
  fixed-latency hazards. Ours does not stall for them, but the reference
  simulator reports every register read that happens before its value is
  ready, so a translator mistake is an error, not a silent wrong value.

Latencies (cycles, [J] Table 4.1). Which instructions count as fixed is our
rule: the 4-, 5- and 6-cycle groups, and `LEA`, `IMNMX`, `FSEL`, `PLOP3` at
4 cycles from [J]'s general statement "most integer and single-precision
instructions have a latency of 4 cycles" (§4.1; not measured individually;
owner, 2026-11-21).

| Fixed latency | Cycles |
| --- | ---: |
| `IADD3`, `SHF`, `LOP3`, `SEL`, `MOV`, `FADD`, `FFMA`, `FMUL`, `ISETP`, `FSET`, `FSETP`; `LEA`, `IMNMX`, `FSEL`, `PLOP3` (from the general statement) | 4 |
| `IMAD`, `FMNMX` | 5 |
| `HADD2`, `HMUL2`, `HFMA2` | 6 |

| Variable latency (measured on Volta; ours come from our own parts) | Cycles |
| --- | ---: |
| `POPC` | 10 |
| `FLO`, `BREV`, `MUFU` | 14 |
| `LDS` (no conflict) | 19 |
| `LDG` L1 hit / L2 hit / L2 miss | 28 / ~193 / 375 |
| `ATOMS` / `ATOMG` (no contention) | 6 / 36 |

Issue: one instruction per cycle per sub-partition, no dual issue; warp
*w* runs on sub-partition *w* mod 4 [J].

## 5. Opcodes

The set the starting kernel list needs (it grows with the list). "Both"
means both binaries; "Pascal" and "Volta" are the branch instructions only
one binary uses (§6). Opcode numbers are Volta's from [J]'s appendix;
`0xFxx` marks ours.

| Group | Opcode | Number | Operation | Binary |
| --- | --- | --- | --- | --- |
| FP32 | `FADD` | `0x221` | `Rd = Ra + B` | both |
| | `FMUL` | `0x220` | `Rd = Ra * B` | both |
| | `FFMA` | `0x223` | `Rd = Ra * B + Rc`, one rounding | both |
| | `FMNMX` | `0x209` | min or max (by `Ps`) | both |
| | `FSETP` | `0x20b` | `Pd = (Ra cmp B) op Ps` | both |
| | `FSEL` | `0x208` | `Rd = Ps ? Ra : B` | both |
| | `MUFU` | `0x308` | approximate reciprocal, square root, exp2, log2, sin, cos | both |
| | `FDIV` | `0xF01` | `Rd = Ra / B`, rounded as `div.rn.f32` (**not Volta**: D8) | both |
| | `FSQRT` | `0xF02` | `Rd = sqrt(Ra)`, rounded as `sqrt.rn.f32` (**not Volta**: D8) | both |
| FP16 / tensor | `HMMA` | `0x236` | `HMMA.Tq Rd, Ra, Rb, Rc`: one step of a 32-thread warp's 16 × 16 × 16 multiply-add: every thread's `D = A[i][0..3] · B[0..3][j] + C` with the V100's dot-product numerics, `i, j` its element of C/D register q (§7's fragment layout; `GpuTensorStep.hpp`) | both |
| Integer | `IADD3` | `0x210` | `Rd = ±Ra ± B ± Rc` | both |
| | `IMAD` | `0x224` | `Rd = Ra * B + Rc` (low or `.HI` 32 bits) | both |
| | `LEA` | `0x211` | `Rd = (Ra << s) + B` | both |
| | `LOP3` | `0x212` | any 3-input logic function by an 8-bit table | both |
| | `SHF` | `0x219` | funnel shift left or right | both |
| | `ISETP` | `0x20c` | `Pd = (Ra cmp B) op Ps`, signed or unsigned | both |
| | `IMNMX` | `0xF03` | integer min or max (Volta has it [B]; [J] lists no number) | both |
| | `POPC` | `0x309` | count of one bits | both |
| | `FLO` | `0x300` | position of the leading one | both |
| Conversion | `I2F` | `0xF04` | integer to float (Volta has it [B]; no number in [J]) | both |
| | `F2I` | `0xF05` | float to integer | both |
| Movement | `MOV` | `0x202` | `Rd = B` | both |
| | `SEL` | `0x207` | `Rd = Ps ? Ra : B` | both |
| | `SHFL` | `0x989` | read a register of another lane: `IDX`, `UP`, `DOWN`, `BFLY` | both |
| Predicate | `PLOP3` | `0xF06` | any 3-input function of predicates (Volta has it [B]) | both |
| Load/store | `LDG`, `STG` | `0x381`, `0x386` | global; sizes `U8`, `S8`, `U16`, `S16`, 32, 64, 128 | both |
| | `LDS`, `STS` | `0x984`, `0x388` | shared | both |
| | `LDL`, `STL` | `0x983`, `0x387` | local | both |
| | `LDC` | `0xb82` | constant, register-indexed | both |
| | `LD`, `ST` | `0x980`, `0x385` | generic | both |
| | `ATOMG` | `0x3a8` | global atomic returning the old value: `ADD`, `MIN`, `MAX`, `EXCH`, `CAS`, `AND`, `OR`, `XOR` | both |
| | `ATOMS` | `0x38c` | shared atomic | both |
| | `RED` | `0x98e` | global atomic with no result | both |
| | `MEMBAR` | `0x992` | memory ordering | both |
| Control | `BRA` | `0x947` | relative branch (guarded) | both |
| | `EXIT` | `0x94d` | the thread ends | both |
| | `SSY` | `0xF10` | push a reconvergence point | Pascal |
| | `SYNC` | `0xF11` | reconverge at the stack's top point | Pascal |
| | `PBK` | `0xF12` | push a loop-break point | Pascal |
| | `BRK` | `0xF13` | leave the loop to the break point | Pascal |
| | `BSSY` | `0x945` | set convergence barrier `Bn` and its join address | Volta |
| | `BSYNC` | `0x941` | wait at `Bn` until its threads arrive | Volta |
| | `BREAK` | `0x942` | remove threads from `Bn` | Volta |
| | `WARPSYNC` | `0x348` | wait until the mask's threads converge | Volta |
| Other | `S2R` | `0x919` | read a special register | both |
| | `BAR` | `0x31d` | block-wide barrier (`__syncthreads`) | both |
| | `VOTE` | `0x806` | `ALL`, `ANY`, `EQ`, and the ballot mask into `Rd` | both |
| | `NOP` | `0x918` | nothing | both |

## 6. Two binaries: branch reconvergence

The translator emits one of two binaries per kernel, as `ptxas` does for
`sm_60` and `sm_70`. They share this format and every opcode above except
the branch-reconvergence ones:

- **Pascal-style (stage 8):** one program counter per warp and a stack.
  `SSY L` pushes the reconvergence address `L`. A guarded `BRA` that splits
  the warp pushes the not-taken threads and runs the taken ones; `SYNC`
  ends a path and pops the next one; when the stack's top is `L`, all
  threads continue together at `L`. `PBK`/`BRK` do the same for loop exits.
- **Volta-style (stage 13):** one program counter per thread. `BSSY Bn, L`
  records which threads must meet at `L`; `BSYNC Bn` waits until they have
  all arrived; `BREAK` removes threads that leave early; the scheduler may
  interleave the paths. `WARPSYNC` serves `__syncwarp` and the `*_sync`
  intrinsics.

The `if_else` kernel (`tools/gpu/kernels/divergent.cu`) both ways, with a
branch kept for the example (`ptxas` would predicate a body this short):

```
; Pascal binary                         ; Volta binary
        SSY   L_join                            BSSY  B0, L_join
  @P0   BRA   L_odd                       @P0   BRA   L_odd
        SHF.R.S32.HI R2, RZ, 0x1, R2            SHF.R.S32.HI R2, RZ, 0x1, R2
        SYNC                                    BSYNC B0
L_odd:  LEA   R2, R2, R2, 0x1           L_odd:  LEA   R2, R2, R2, 0x1
        IADD3 R2, R2, 0x1, RZ                   IADD3 R2, R2, 0x1, RZ
        SYNC                                    BSYNC B0
L_join: STG.32 [R4], R2                 L_join: STG.32 [R4], R2
```

## 7. From PTX: the kernel list's 67 forms

`tools/gpu/kernels/compile-ptx.sh` lists them. The translator maps them so:

| PTX | Machine code |
| --- | --- |
| `add.s32`, `add.u32`, `sub.s32`, `neg.s32` | `IADD3` (negated operands; `RZ` for unused) |
| `mul.lo.s32`, `mad.lo.s32`, `mul.wide.u16` | `IMAD` (`RZ` addend for a multiply) |
| `shl.b32`, `shr.s32`, `shr.u32` | `SHF` (or `IMAD.SHL`, `LEA`) |
| `and.b32` (and other logic) | `LOP3` |
| `max.s32` / `max.f32` | `IMNMX` / `FMNMX` |
| `popc.b32` | `POPC` |
| `div`, `rem` (`.s32`, `.u32`) | a sequence, as `ptxas` emits one (Volta has no integer divide); §11 |
| `add.f32`, `mul.f32`, `fma.rn.f32` | `FADD`, `FMUL`, `FFMA` |
| `div.rn.f32`, `sqrt.rn.f32` | `FDIV`, `FSQRT` (exact, D8) |
| `setp.*` | `ISETP` / `FSETP` |
| `selp.b32`, `selp.f32` | `SEL` / `FSEL` |
| `or.pred` | `PLOP3` |
| `mov.*` between registers | `MOV` |
| `mov` from `%tid`, `%ctaid` | `S2R` |
| `mov` from `%ntid`, `%nctaid` | `MOV` from `c[0x0][0x0..0x14]` |
| `ld.param.*` | `MOV` from `c[0x0][0x160 + offset]` (no load) |
| `cvta.to.global.u32`, `cvta.global.u32` | `IADD3` of 0 (global addresses are generic addresses in the global window); `cvta.local`/`.shared` add or subtract the window |
| `ld/st.global.*` | `LDG` / `STG` |
| `ld/st.shared.*` | `LDS` / `STS` |
| `ld/st.local.*`, `%SP`, `__local_depot` | `LDL` / `STL` relative to `R1` |
| `atom.global.add.u32` | `ATOMG.ADD`, or `RED.ADD` when the result is unused |
| `atom.shared.add.u32` | `ATOMS.ADD` |
| `bar.sync` | `BAR.SYNC` |
| `shfl.sync.down.b32` | `SHFL.DOWN` |
| `vote.sync.ballot.b32` | `VOTE.ANY Rd, PT, P` |
| `bra`, `bra.uni`, `ret` | `BRA` (with §6's reconvergence for a divergent one), `EXIT` |
| `wmma.load.{a,b}.sync.row.m16n16k16.f16`, `wmma.load.c` / `wmma.store.d ... .f32` | one 32-bit `LD`/`ST` (`LDG`/`STG` with `.global`, `LDS`/`STS` with `.shared`) per fragment register, at the thread's address in the layout below |
| `wmma.mma.sync.row.row.m16n16k16.f32.f32` | 32 `HMMA` steps: for each C/D register q, the four k chunks in order (the first reads C, the others D) |

The fragment layout is ours (PTX leaves it unspecified) and assumes
32-thread warps. A and B have 4 registers (PTX's other 4 are unused), C
and D 8:

| Fragment | Thread t of register r holds |
| --- | --- |
| A (FP16, row-major) | A[t/2][4r + 2(t mod 2)] and the next column (low, high half) |
| B (FP16, row-major) | B[4r + t/8][2(t mod 8)] and the next column |
| C, D (FP32, row-major) | element (4⌊r/2⌋ + t/8, 8(r mod 2) + t mod 8) |

Column-major fragments, FP16 C and D, `satfinite` and shapes other than
m16n16k16 are refused.

## 8. Differences from Volta, stated

- The bit layout (§3) is Volta's where [J]'s FFMA word shows it and ours
  elsewhere; opcode numbers are Volta's where [J] lists them.
- `HMMA` is one 4-deep step of ours, not Volta's `HMMA.884` (8 × 8 × 4 per
  instruction with A and B duplicated across threads); a `wmma.mma` is 32
  of ours, 16 of Volta's, and Volta's order of accumulation inside it is
  not published.
- Addresses are 32-bit (D3); Volta's are 64-bit.
- `FDIV` and `FSQRT` compute `div.rn`/`sqrt.rn` exactly in one unit (D8);
  Volta runs a software sequence.
- Fixed-latency hazards are reported by the reference simulator.
- The Pascal-style binary uses Volta's 128-bit format (Pascal's own is 64
  bits with one control word per three instructions [J]).

## 9. Assembly text

`assemble()` and `disassemble()` (`include/gpu/GpuAssembler.hpp`) read and
write one instruction per line, in nvdisasm's operand order with the
control prefix written the way community assemblers for Volta show it:

```
label:  [B01----:R-:W2:Y:S04] @!P0 FFMA.FTZ R1, -R2.reuse, c[0x0][0x160], R3 ;  // comment
```

- **Control prefix** (optional; default: no waits, no barriers, no yield,
  stall 1): `B` then six places, digit *i* at place *i* when barrier *i* is
  waited on; `R` and `W` the read and write barrier (digit or `-`); `Y` to
  yield to another warp (yield bit clear) or `-`; `S` and two digits of
  stall.
- **Guard**: `@P0` … `@!PT`.
- **Opcode and modifiers**: `ISETP.GE.U32.AND`; required groups (the
  comparison, `AND`/`OR`/`XOR`, `SHF`'s direction, `MUFU`'s function, an
  atomic's operation) must be written, the others default (`RN`, size
  `32`, type `S32` for conversions).
- **Operands**: `R0`–`R254`, `RZ`; `P0`–`P6`, `PT`, `!` negates a source;
  `B0`–`B15`; `c[bank][offset]`, and `c[bank][Rn+offset]` for `LDC`;
  addresses `[Rn]`, `[Rn+0x10]`, `[Rn-0x4]`, `[0x10]`; integers in decimal
  or `0x` hex; float literals (`0.5`, `-2e3`, `INF`) for FP32 operands, which
  disassemble as hex; special registers `SR_TID.X` and the others of §1.
- **Operand prefixes**: `-R2` negates and `|R2|` takes the absolute value
  where the opcode has the modifier bit; `.reuse` marks an operand slot for
  the reuse cache.
- **Branch targets**: a label or an absolute address (a multiple of 16).

## 10. The reference simulator

`runKernel()` runs a program over a grid and is the meaning of every
instruction above. It is not a model of the hardware's speed: blocks run one
after another; the warps of a block take turns one instruction at a time;
each warp keeps its own cycle count from its control bits.

**Launch.** Constant bank 0 is filled as in §2 (`blockDim`, `gridDim`, the
stack pointer = local bytes per thread, the parameters from `0x160`); other
banks are empty. Each block gets zeroed shared memory, each thread zeroed
local memory; registers and predicates start at 0. A block holds at most
1,024 threads; the warp size is 4, 8, 16, 32 or 64.

**Dependency check** (on by default; the rules of §4):

- an instruction issues no earlier than the previous one plus its stall
  (at least 1), and no earlier than the release of every barrier in its wait
  mask;
- a fixed-latency result is ready its latency after issue; reading it
  earlier is an error ("too few stall cycles");
- a variable-latency instruction that writes a register or predicate must
  set a write barrier; reading, or writing again, such a register before an
  instruction has waited on that barrier is an error;
- a register an instruction reads while it sets a read barrier must not be
  written before an instruction waits on that barrier. The simulator does
  not require read barriers (which Volta instructions need one is not
  known); it holds the code to the ones it sets.

Variable latencies (they set only cycle counts and barrier release times):
global memory 200, shared 19, local 28, constant 27, global/shared atomics
36/6, `MUFU` and `FLO` 14, `POPC` 10 (Jia et al.); `FDIV`/`FSQRT` 30 and
every other instruction without a measured fixed latency 6 (placeholders).
Under this rule `S2R` and the conversions need barriers.

**Reconvergence, Pascal-style.** A warp has a program counter, an active
mask and a stack:

- `SSY L` / `PBK L` push a reconvergence (break) entry for `L` with the
  active mask;
- a guarded `BRA` that splits the active threads pushes the not-taken
  threads at the next instruction and runs the taken ones at the target;
- `SYNC` ends the current path: the top entry runs next (another path's
  threads, or all threads of a reconvergence entry at its `L`);
- `@P BRK` parks the threads that break until their break entry pops;
  `@P EXIT` ends threads; when no thread is active, entries pop until one
  has a thread left;
- `BAR.SYNC` must be reached by all the warp's active threads; it waits for
  every warp of the block that has not exited.

**Reconvergence, Volta-style.** Every thread has its own program counter
and a state (ready, waiting at `BSYNC`, waiting at `WARPSYNC`, at
`BAR.SYNC`, exited):

- each step runs the ready threads that share the lowest program counter
  (a deterministic choice; Volta's scheduler is not published);
- `BSSY Bn, L` sets convergence barrier `Bn` to the threads running it;
  `BREAK Bn` takes the guarded threads out of it;
- `BSYNC Bn` makes the threads wait until every thread in `Bn` that has not
  exited waits there too, then all continue together;
- `WARPSYNC mask` does the same for the threads of the mask;
- `BAR.SYNC` waits until every thread of the block that has not exited is
  at a `BAR.SYNC`; threads waiting for each other forever are reported as a
  deadlock.

**Meanings that are our choice** (Volta's are not published, or not
checked):

| Instruction | Meaning here |
| --- | --- |
| any FP32 result that is NaN | `0x7fffffff` (NVIDIA's canonical NaN as remembered; not checked) |
| `.FTZ` | subnormal inputs and results become a zero of the same sign |
| `.SAT` | NaN and negative results become `+0`, results above 1 become 1 |
| `MUFU` | `RCP` and `SQRT` correctly rounded; `RSQ`, `EX2`, `LG2`, `SIN`, `COS` the host's double result rounded (until the special-function unit is designed) |
| `FMNMX`, `IMNMX` | `Ps` true: minimum, false: maximum; NaN gives the other operand |
| `FSETP`, `ISETP` | `Pd = (a cmp b) op Ps`, `Pd2 = (not (a cmp b)) op Ps`; `PLOP3`'s `Pd2` is the complement of `Pd` |
| `IMAD.HI` | the high 32 bits of the 64-bit product (signed, or `.U32`) plus `Rc` |
| `SHF` | `{Rc:Ra}` shifted by B clamped to 32 (64 for `.U64`/`.S64`); `.HI` takes the high word; `.S32`/`.S64` shift right arithmetically |
| `FLO` | index of the highest one bit, `0xffffffff` if none; `.S32` looks at the highest bit unlike the sign; `.SH` returns 31 minus the index |
| `F2I` | PTX's `cvt` rules: NaN gives 0, out-of-range values saturate |
| `SHFL` | PTX's `shfl.sync` rule with `c = clamp | segment mask << 8`; an out-of-range source lane gives the lane's own value and `Pd` false |
| `VOTE` | the ballot covers lanes 0–31 |
| memory | one warp instruction's accesses and atomics take effect lane by lane in lane order; `INC`/`DEC` as CUDA's `atomicInc`/`atomicDec`; `CAS` compares with `Rc` and stores `Rc+1` (pairs for 64 bits) |
| generic addresses | `0xFF000000`–`0xFFFFFFFF` shared, `0xFE000000`–`0xFEFFFFFF` local, the rest global |

## 11. The PTX translator and interpreter

`translate()` (`include/gpu/PtxTranslator.hpp`; the tool `gpu_translate`)
turns one PTX kernel into either binary, as `ptxas` does:

1. **Control flow.** Basic blocks; natural loops (one entry, one exit
   target); the reconvergence point of each conditional branch (its
   immediate post-dominator within its innermost loop, edges leaving the
   loop and edges back to the header excluded). A branch to a block that only
   returns becomes a guarded `EXIT`. A branch nested in another with the same
   reconvergence point gets no marks of its own.
   - Pascal-style: `SSY join` before the branch, `SYNC` on every edge into
     the join from inside the branch's region; `PBK exit` in a stub before
     the loop header, `BRK` on every edge leaving the loop; a conditional
     branch with a loop exit on one side becomes a guarded `BRK` and an
     unconditional branch (`@!P0 BRK; BRA head`), so leaving the loop pushes
     no stack entry for a divergent branch. When a loop's
     exit is also the join of a branch around the loop (clang's zero-trip
     check), `BRK` leads to a stub holding that branch's `SYNC`.
   - Volta-style: `BSSY Bn, join` before the branch or in the loop's stub,
     one `BSYNC Bn` at the start of the join (innermost first), `WARPSYNC`
     before every `SHFL` and `VOTE`. Barriers are numbered by nesting depth.
2. **Instruction selection** by §7's table. Parameters are read with `MOV`
   from constant bank 0; `R1` is loaded from `c[0x0][0x28]` and lowered by
   the local frame. Integer division of 32-bit values (our sequence, after
   the well-known reciprocal method): `I2F.U32.RP` and `MUFU.RCP` of the
   divisor, `+0x0ffffffe` to the result's bits, `F2I.U32.TRUNC` gives an
   estimate of 2³²/d below the true value; one refinement with
   `IMAD.HI.U32`; the quotient from `IMAD.HI.U32`, the remainder from `IMAD`;
   two corrections; a zero divisor gives quotient `0xffffffff` and remainder
   the dividend. Signed division divides the magnitudes and applies the signs
   (truncating, as C). 107 instructions for the four forms together.
3. **Register allocation:** liveness over the emitted code (a guarded write
   counts as a read), graph colouring over `R0`, `R2`–`R254` and `P0`–`P6`.
   No spilling: a kernel needing more fails with an error.
4. **Control bits:** in program order, no reordering: stall counts for
   fixed-latency results, a write barrier (round robin over the six) for
   each variable-latency result, waits before reads and rewrites; at every
   block boundary all outstanding results are waited for.

Not supported (an error names the PTX line): device functions, 64-bit
values, vector loads, `wmma` forms other than §7's, loops with several entries or
exit targets, leaving two loops at once, guarded instructions that expand to
guarded steps (integer division under a guard).

`interpret()` (`include/gpu/PtxInterpreter.hpp`) runs the PTX itself,
thread by thread, switching threads only at `bar.sync` and at warp-wide
`shfl.sync`/`vote.sync`. It is the referee for the translator (D5's first
check): a translated kernel must leave GPU memory byte for byte as the
interpreter does. Results PTX leaves undefined take §10's meanings
(canonical NaN, division by zero as above). The kernel list is also
compiled for the host (`tools/gpu/kernels/cuda_host.h`: a host thread per
CUDA thread), D5's second check.

Build path (stage 7c): `tools/gpu/kernels/build-kernel.sh KERNEL.cu OUT_DIR
BUILD_DIR` runs clang to PTX and `gpu_translate` to both binaries'
assembly.
