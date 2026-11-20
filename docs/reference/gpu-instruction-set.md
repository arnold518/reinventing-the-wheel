# GPU instruction set (draft)

Status: **draft for stage 7a, not implemented.** Nothing here exists in
code yet. The design and its decisions are in the
[stage 7 record](../records/2026-11-20-part3-stage7-software-foundation.md).
This page becomes the maintained contract once the assembler and reference
simulator implement it.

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
carries at most 64 bits). Our layout:

| Bits | Field | Meaning |
| --- | --- | --- |
| 0–12 | opcode | Volta's opcode number where [J]'s appendix lists one; ours (`0x1Fxx`) otherwise (§5) |
| 13 | — | zero |
| 14–15 | B form | 0 register, 1 32-bit immediate, 2 constant `c[bank][offset]`, 3 none |
| 16–23 | `Rd` | destination register (255 = `RZ`) |
| 24–31 | `Ra` | first source register |
| 32–63 | B operand | form 0: `Rb` in bits 32–39; form 1: the immediate; form 2: offset in 32–47, bank in 48–52. Memory instructions: a signed byte offset added to `Ra` |
| 64–71 | `Rc` | third source register |
| 72–75 | guard | bits 72–74 a predicate index (7 = `PT`), bit 75 negate: the instruction runs only in threads where the guard holds |
| 76–78 | `Pd` | destination predicate (7 = none) |
| 79–81 | `Pd2` | second destination predicate (7 = none) |
| 82–85 | `Ps` | source predicate and its negate bit (`SEL`, compare combining, `VOTE`) |
| 86–104 | modifiers | per opcode (§5): comparison, type, size, rounding, operand negation, lookup table |
| 105–108 | stall | 0–15 cycles before this warp's next instruction [J] |
| 109 | yield | 1: the scheduler prefers to stay on this warp; 0: prefers another warp, costing a cycle and voiding the reuse flags [J] |
| 110–112 | write barrier | barrier released when this instruction's result is written (7 = none) [J] |
| 113–115 | read barrier | barrier released when this instruction's sources have been read (7 = none) [J] |
| 116–121 | wait mask | barriers this instruction waits for before issuing [J] |
| 122–125 | reuse | keep source operand slot 0–3 in the reuse cache [J] |
| 126–127 | — | zero |

Control bits occupy bits 105–125 as on Volta, 21 bits in the order [J]
gives (reuse, wait, read, write, yield, stall from high to low).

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
rule: the 4-, 5- and 6-cycle groups.

| Fixed latency | Cycles |
| --- | ---: |
| `IADD3`, `SHF`, `LOP3`, `SEL`, `MOV`, `FADD`, `FFMA`, `FMUL`, `ISETP`, `FSET`, `FSETP` | 4 |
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
`0x1Fxx` marks ours.

| Group | Opcode | Number | Operation | Binary |
| --- | --- | --- | --- | --- |
| FP32 | `FADD` | `0x221` | `Rd = Ra + B` | both |
| | `FMUL` | `0x220` | `Rd = Ra * B` | both |
| | `FFMA` | `0x223` | `Rd = Ra * B + Rc`, one rounding | both |
| | `FMNMX` | `0x209` | min or max (by `Ps`) | both |
| | `FSETP` | `0x20b` | `Pd = (Ra cmp B) op Ps` | both |
| | `FSEL` | `0x208` | `Rd = Ps ? Ra : B` | both |
| | `MUFU` | `0x308` | approximate reciprocal, square root, exp2, log2, sin, cos | both |
| | `FDIV` | `0x1F01` | `Rd = Ra / B`, rounded as `div.rn.f32` (**not Volta**: D8) | both |
| | `FSQRT` | `0x1F02` | `Rd = sqrt(Ra)`, rounded as `sqrt.rn.f32` (**not Volta**: D8) | both |
| FP16 / tensor | `HMMA` | `0x236` | one step of a warp's matrix multiply-add (mapping: P8, stage 11) | both |
| Integer | `IADD3` | `0x210` | `Rd = ±Ra ± B ± Rc` | both |
| | `IMAD` | `0x224` | `Rd = Ra * B + Rc` (low or `.HI` 32 bits) | both |
| | `LEA` | `0x211` | `Rd = (Ra << s) + B` | both |
| | `LOP3` | `0x212` | any 3-input logic function by an 8-bit table | both |
| | `SHF` | `0x219` | funnel shift left or right | both |
| | `ISETP` | `0x20c` | `Pd = (Ra cmp B) op Ps`, signed or unsigned | both |
| | `IMNMX` | `0x1F03` | integer min or max (Volta has it [B]; [J] lists no number) | both |
| | `POPC` | `0x309` | count of one bits | both |
| | `FLO` | `0x300` | position of the leading one | both |
| Conversion | `I2F` | `0x1F04` | integer to float (Volta has it [B]; no number in [J]) | both |
| | `F2I` | `0x1F05` | float to integer | both |
| Movement | `MOV` | `0x202` | `Rd = B` | both |
| | `SEL` | `0x207` | `Rd = Ps ? Ra : B` | both |
| | `SHFL` | `0x989` | read a register of another lane: `IDX`, `UP`, `DOWN`, `BFLY` | both |
| Predicate | `PLOP3` | `0x1F06` | any 3-input function of predicates (Volta has it [B]) | both |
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
| | `SSY` | `0x1F10` | push a reconvergence point | Pascal |
| | `SYNC` | `0x1F11` | reconverge at the stack's top point | Pascal |
| | `PBK` | `0x1F12` | push a loop-break point | Pascal |
| | `BRK` | `0x1F13` | leave the loop to the break point | Pascal |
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
| `div.s32`, `rem.s32` | a sequence, as `ptxas` emits (Volta has no integer divide): `I2F`, `MUFU` reciprocal, `F2I`, `IMAD.HI`, corrections |
| `add.f32`, `mul.f32`, `fma.rn.f32` | `FADD`, `FMUL`, `FFMA` |
| `div.rn.f32`, `sqrt.rn.f32` | `FDIV`, `FSQRT` (exact, D8) |
| `setp.*` | `ISETP` / `FSETP` |
| `selp.b32`, `selp.f32` | `SEL` / `FSEL` |
| `or.pred` | `PLOP3` |
| `mov.*` between registers | `MOV` |
| `mov` from `%tid`, `%ctaid` | `S2R` |
| `mov` from `%ntid`, `%nctaid` | constant operand `c[0x0][0x0..0x14]` |
| `ld.param.*` | constant operand `c[0x0][0x160 + offset]` (no load) |
| `cvta.to.global.u32`, `cvta.global.u32` | nothing, or `MOV` (global addresses are generic addresses in the global window) |
| `ld/st.global.*` | `LDG` / `STG` |
| `ld/st.shared.*` | `LDS` / `STS` |
| `ld/st.local.*`, `%SP`, `__local_depot` | `LDL` / `STL` relative to `R1` |
| `atom.global.add.u32` | `ATOMG.ADD`, or `RED.ADD` when the result is unused |
| `atom.shared.add.u32` | `ATOMS.ADD` |
| `bar.sync` | `BAR.SYNC` |
| `shfl.sync.down.b32` | `SHFL.DOWN` |
| `vote.sync.ballot.b32` | `VOTE.ANY Rd, PT, P` |
| `bra`, `bra.uni`, `ret` | `BRA` (with §6's reconvergence for a divergent one), `EXIT` |
| `wmma.load.*`, `wmma.store.*` | per-lane `LDG`/`LDS`/`STG` (the fragment layout: P8, stage 11) |
| `wmma.mma.sync.*.m16n16k16.f32.f32` | a sequence of `HMMA` steps (P8, stage 11) |

## 8. Differences from Volta, stated

- The bit layout (§3) is ours; opcode numbers are Volta's where [J] lists
  them.
- Addresses are 32-bit (D3); Volta's are 64-bit.
- `FDIV` and `FSQRT` compute `div.rn`/`sqrt.rn` exactly in one unit (D8);
  Volta runs a software sequence.
- Fixed-latency hazards are reported by the reference simulator.
- The Pascal-style binary uses Volta's 128-bit format (Pascal's own is 64
  bits with one control word per three instructions [J]).
