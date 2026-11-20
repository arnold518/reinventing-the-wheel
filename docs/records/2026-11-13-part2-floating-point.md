# Part II implementation: floating point and the tensor core

Started: 2026-11-13. Status: closed (2026-11-16). Code state: `alpha` at
`b9edb2a` plus uncommitted work (this record's, and the Part I follow-up
jobs of the [Part I record](2026-11-10-part1-accelerator-implementation.md));
the 2026-11-16 section on `2785081` plus uncommitted work.
Plan: [GPU and AI accelerator roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md),
"Part II plan (agreed)" and the two owner sections of 2026-11-12 that
follow it (RV32F in Part II, campaign 2, page and scenario rules).

## Summary

Part II is built: the bit-exact float reference (5a), FP16/FP32 blocks and
units with gate-list compact forms (5b/5c), the pipelined FMA with Volta's
latencies (5d), divide/square root, RV32F in the five-stage core as an
option (5e), the Volta-faithful dot-product unit and the 4 × 4 × 4 tensor
core (6); 29 scenarios with saved layouts; site § 7.1–7.9; delay tables.
Campaign 2 parts A–C are measured; part D has one finished pair
(`fdivsqrt`: 29.5× fewer cycles with RV32F); its other runs were stopped by
the low-memory guard or are still running (sections of 2026-11-13/14).
Full suite 2026-11-14: 674/681, the six failures fixed and rerun.
Native-vs-WebAssembly found a build-order fault in 18 float call sites,
fixed with the native order unchanged; the final Pages build and the
browser checks on it pass, `FloatWasmParityTest` included. Campaign 2
is complete (part D: RV32F 29.5×, 13.2× and 16.8× fewer cycles than
software floats). The delay twin now counts only the nodes a change
walks (2026-11-16, owner decision): every float and tensor unit, the array
multiplier/divider and the 4 × 4 systolic array are timed from their
gates, whole cores stay on their tables, and the six `TWIN` exceptions are
gone. Nothing is open; Part III continues in the roadmap record.

## 2026-11-13 — Stage 5a: the reference

`include/fp/FloatReference.hpp`, `src/fp/FloatReference.cpp`: plain
integer C++, any format (E exponent bits, F fraction bits), RISC-V F rules
(five rounding modes, the five flags in fflags order, tininess after
rounding, canonical NaNs, invalid for ∞ × 0 even with a quiet NaN addend,
FMIN/FMAX as minimumNumber/maximumNumber, saturating conversions with
invalid only). One exact step, `roundExact(sign, magnitude, exponent)`,
ends every operation. A summand far below the other (below a quarter of
any rounding place) is replaced by a tiny value of the same sign, which
rounds the same way; this keeps every operation inside 128-bit integers.

`FloatReferenceTest` (CTest; compiled with `-frounding-math`):

- FP32 add, subtract, multiply, FMA (host FMA instruction), divide, square
  root, comparisons and int32 conversions in the four host rounding modes,
  on special values and random patterns biased to cancellation, overflow
  and underflow;
- FP16: all 65,536 values to FP32 and back; FP32 → FP16; add, multiply,
  divide, square root and FMA computed exactly (or with 53 ≥ 2·11 + 2
  bits) in binary64/binary128 and converted once in the rounding mode;
- RMM (no host mode): hand-made ties.

With 2,000,000 random cases per group: 123,321,084 results, 0 differ.
Deliberate faults are caught: ties always up (2,023 differences at 20,000
cases), no underflow flag (87,047).

Two host differences are not faults and are excluded with their reason:
x86 does not raise invalid for ∞ × 0 + quiet NaN (RISC-V does), and the
host quiets a signalling FP16 NaN while widening it before the flags are
cleared.

## 2026-11-13 — The Volta tensor core's numerics (Fasi et al.)

Source: M. Fasi, N. J. Higham, M. Mikaitis, S. Pranesh, "Numerical
behavior of NVIDIA tensor cores", MIMS EPrint 2020.10 (preprint read; the
paper appeared in PeerJ Computer Science, 2021), § III and the
conclusion, measured on a Tesla V100 SXM2 through `wmma::mma_sync`:

- subnormal FP16 and FP32 inputs and outputs are supported;
- the FP16 products are exact and kept in full precision;
- the five summands (four products and c) are accumulated "starting with
  the largest in absolute value", aligned to it, with no guard digits:
  "tensor cores use truncation in the additions";
- "only the final result … is normalized; the partial sums are not, but
  the accumulator uses two extra bits for carries" (at least two were
  shown; three are needed for five summands);
- the final normalization rounds toward zero (FP32 output); the FP16
  output conversion rounds to nearest (likely in software);
- the dot product is not monotonic (their example: c = 1 − 2⁻²⁴ plus four
  2⁻²⁴ gives 1 + 2⁻²³, c = 1 gives 1).

Model: `fp::voltaDotProduct(a, b, k, c)`: exact products, every summand
cut toward zero at binary32 precision relative to the largest summand's
exponent, an exact sum, one round toward zero. The paper's probes are in
`FloatReferenceTest` with the outputs it reports for the V100: subnormal
input, subnormal output, a subnormal cut, exact products, the five-case
rounding test, toward zero (both signs), no guard bits, normalization at
the end, carry bits (two orders). All eleven give the reported outputs.
`exactDotProduct` (one rounding of the exact sum) is the comparison for
campaign 2; it is checked against binary128 on the host, adding c with
round-to-odd so a tie of the four products is not lost (the first
version of the check rounded twice and wrongly reported 34 of 200,000).

Not stated by the paper and assumed: an overflow gives the largest finite
value (the rule of round toward zero); NaN and ∞ follow IEEE; an exact
zero sum is +0 unless every summand is −0.

## 2026-11-13 — Volta instruction latencies (Jia et al.)

Source: Z. Jia, M. Maggioni, B. Staiger, D. P. Scarpazza, "Dissecting
the NVIDIA Volta GPU architecture via microbenchmarking",
arXiv:1804.06826, Table 4.1 (dependent issue latency, cycles), V100:
IADD3, SHF, LOP3, SEL, MOV, FADD, FFMA, FMUL, ISETP, FSET, FSETP: 4;
IMAD, FMNMX, DSET, DSETP: 5; HADD2, HMUL2, HFMA2: 6; DADD, DMUL, DFMA: 8;
POPC: 10; FLO, BREV, MUFU: 14. (Pascal: FFMA and HFMA2 6, DFMA 8, MUFU 14.)
§ 4.3 shows the `HMMA.884.F32.F32.STEP0–3` sequence of a 16 × 16 × 16
`wmma` multiply but gives no HMMA latency.

Use: stage 5d's pipelined forms take these latencies (FP32 FMA 4 cycles,
FP16 FMA 6).

## 2026-11-13 — Stage 5b/5c design

`include/modules/float/FloatUnits.hpp`, `src/modules/float/`. Every part
is gates; each is one builder generated over the format or width
(families `float.<unit>.fp16/.fp32`, blocks `float.<block>.<width>`). The
compact form of each is its own gate list (`createGateListPart`, as
Part I's multipliers): exact on unknown inputs and timed from its gates.

Blocks: `LeadingZeroCounter<W>` (a tree over the input padded with one 1
so the count stops at W), `AlignShifter<W>` (right, one stage per shift
bit, each stage's dropped bits ORed into STICKY), `NormalizeShifter<W>`
(left), `Rounder<P>` (the RISC-V modes; codes 5–7 round toward zero).

Units (P = F + 1):

- adder: larger magnitude first (one subtractor over exponent and
  fraction), alignment with two guard bits and a sticky bit, one adder,
  right by one on a carry or left by the leading zeros but not below the
  subnormal exponent, one rounding; a tiny sum is exact, so no underflow;
- multiplier: the significand product by § 6.1.1's tree; normalized left
  by its leading zeros, or right with sticky below the smallest exponent;
  tininess after rounding from a second rounding decision one place lower;
- FMA: the product normalized first; a window of 3P + 4 bits with the
  addend placed above the product and shifted right by P + 2 + EP − EC
  (clamped at 0: an addend that far above leaves the product below a
  quarter of its last place); a signed sum; the multiplier's normalizer
  and rounding; a zero product passes the addend exactly;
- compare (EQ, LT, LE, MIN, MAX, UNORDERED, SIGNALLING), classify;
- float → int32/uint32 (the significand 34 places up a window, shifted
  right, a `Rounder<33>`, range check, saturation), int → float (the
  normalizer from a 32-bit magnitude), FP16 ↔ FP32 (the same normalizer).

## 2026-11-13 — Stage 5d: pipelined FMA

`FloatFmaPipelined<FMT>`: the FMA's builder with three cut points (after
the normalized product and the operand decoding, after the sum, after
normalization) that become registers, plus an output register: Y four
edges after the operands (Jia et al.'s FFMA). The FP16 form adds two delay
registers to reach HFMA2's six, its datapath being shorter. Signals alive
at a cut are packed into 32-bit register words. `VALID_IN`/`VALID_OUT`
travel through the same number of registers.

## 2026-11-13 — Divide and square root

`FloatDivSqrt<FMT>`: START/BUSY/DONE/TAKE; at START the operands are
normalized and the result's exponent and the special cases held; then
P + 2 restoring steps, one per edge (divide: compare and subtract the
divisor; square root: the digit-by-digit recurrence on a radicand of the
significand, doubled for an odd exponent, times 2^(P+3)); the remainder
is the sticky bit; the shared normalizer and rounder finish. DONE at the
P + 3rd edge counting the START edge (FP32: 27).

## 2026-11-13 — Stage 5e: RV32F

Reference: `rv32f::step` (`include/rv32f/RV32FInstruction.hpp`): F and the
Zicsr instructions on CSRs 1–3, everything else by `rv32im::step`; illegal
for a reserved rounding mode in the instruction or in `frm` used
dynamically, and for another CSR number.

Hardware (`src/modules/rv32f/RV32IMFCore.cpp`), an option, family
`rv32imf.core.educational-five-stage`:

- `FloatExecuteUnit`: one F instruction with MulDivUnit's handshake;
  FADD = FMA(a, 1, b), FSUB = FMA(a, 1, −b), FMUL = FMA(a, b, ±0) with the
  zero's sign the product's (so a zero product keeps its sign in every
  mode) on `FloatFmaPipelined<FP32>`; FDIV/FSQRT on `FloatDivSqrt<FP32>`;
  the rest one edge after START. A reserved `frm` rounds toward zero here
  (deviation: RISC-V traps; recorded on § 7.7).
- Decode: FLW/FSW enter the RV32IM decoder as LW/SW (opcode bit 2
  cleared); the other F/CSR words get their own control.
- Execute: the float register file is read in execute with forwarding
  from EX/MEM and MEM/WB, so the ID/EX packet is unchanged; a float
  load-use waits there.
- Writeback writes the float register file when an instruction whose
  word has a float destination commits (the word travels in MEM/WB).
- fcsr changes when an F or CSR instruction leaves execute, which in this
  core is its commit point (older terminal instructions cancel it first;
  branches resolve in execute).

The first plan carried a float-write control bit and the flags in spare
packet bits; the compact pipeline registers store only the bits in use
(control 0–30, status bit 0), so that would have changed the registers of
every core. Decoding from the instruction word at writeback, and
committing fcsr at the execute exit, needs no packet change.

## 2026-11-13 — Stage 6: the tensor core

`DotProductUnit<K>` (K = 2, 4): the products exactly (11 × 11 trees,
normalized), the largest exponent by a comparison tree, every summand
shifted to it in a 24-bit frame with the shifter's sticky bit unused (no
guard digits), a signed sum with carry bits, the shared normalizer, one
rounding toward zero: `fp::voltaDotProduct` in gates. `TensorCore<N,N,N>`
(N = 2, 4): registered operands, N² dot-product units, registered results:
one step per edge, D two edges after its operands. The 4 × 4 × 4 core has
no behavioral form of its own; its compact build uses the units' compiled
gate lists (plan decision 6: the full core Compact, "proven equal" here
unit by unit, since the compact core is the same structure).

## 2026-11-13 — Campaign 2, part C: tensor-core numerics

`float_experiment --numerics --trials 2000` (host, bit-exact model and
reference): chained dot products of length 4–256 of FP16 values, the sum
carried in FP32 four products at a time through the Volta model (as
kernels chain HMMA steps), against an FP32 IEEE FMA chain (one product per
step, round to nearest even) and FP16 throughout (an FP16 FMA chain); the
relative error against the exact sum (an exact 2^-48 fixed-point sum).
Value families: uniform [0, 1); normal (0, 1); wide exponents (operands
2^-12 … 2^3, random signs); near-cancelling pairs x·y, −x·y(1 + ε) with
ε below 2^-8. Fixed before running: these families and lengths, 2,000
trials each, seed 20261113. A first version of the wide family (operands
up to 2^12) overflowed FP16 (products to 2^24) and was narrowed before
any result was used; overflows are now counted (none).

| Length | Values | Volta mean | Volta max | FP32 FMA chain mean | FP32 FMA chain max | FP16 throughout mean | FP16 throughout max |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | uniform | 2.70e-8 | 1.42e-7 | 1.79e-8 | 1.21e-7 | 2.40e-4 | 9.11e-4 |
| 4 | normal | 4.95e-8 | 1.12e-5 | 2.93e-8 | 5.88e-6 | 6.03e-4 | 1.04e-1 |
| 4 | wide | 6.93e-8 | 2.08e-6 | 3.43e-8 | 2.14e-6 | 4.12e-4 | 1.06e-1 |
| 4 | cancelling | 0 | 0 | 0 | 0 | 5.18e-1 | 1.09e2 |
| 16 | uniform | 1.36e-7 | 4.04e-7 | 4.49e-8 | 2.09e-7 | 4.02e-4 | 1.98e-3 |
| 16 | normal | 2.62e-7 | 7.95e-5 | 1.39e-7 | 1.93e-5 | 1.53e-3 | 1.51e-1 |
| 16 | wide | 7.21e-7 | 8.74e-4 | 5.86e-7 | 8.74e-4 | 2.74e-3 | 3.34e0 |
| 16 | cancelling | 0 | 0 | 0 | 0 | 1.01e0 | 5.11e2 |
| 64 | uniform | 9.11e-7 | 1.50e-6 | 8.94e-8 | 4.80e-7 | 7.50e-4 | 3.78e-3 |
| 64 | normal | 7.03e-7 | 9.67e-5 | 6.86e-7 | 4.46e-4 | 5.57e-3 | 3.53e0 |
| 64 | wide | 8.13e-7 | 3.13e-4 | 3.53e-7 | 1.07e-4 | 2.91e-3 | 7.51e-1 |
| 64 | cancelling | 0 | 0 | 0 | 0 | 4.71e-1 | 4.65e1 |
| 256 | uniform | 4.60e-6 | 5.80e-6 | 1.75e-7 | 8.58e-7 | 1.50e-3 | 6.37e-3 |
| 256 | normal | 5.66e-6 | 8.27e-3 | 4.46e-6 | 6.41e-3 | 1.70e-2 | 1.91e1 |
| 256 | wide | 2.33e-6 | 2.32e-3 | 6.14e-7 | 6.79e-5 | 4.25e-3 | 7.65e-1 |
| 256 | cancelling | 0 | 0 | 0 | 0 | 6.63e-1 | 2.59e2 |

Findings:

- With uniform values the Volta model's error grows about linearly with
  the length (mean 2.7 × 10⁻⁸ at 4, 4.6 × 10⁻⁶ at 256) while the IEEE
  chain grows slowly (1.8 × 10⁻⁸ to 1.8 × 10⁻⁷): truncation toward zero
  errs always the same way, so its errors add up instead of cancelling.
  At 256 the tensor core is 26 times less accurate on average.
- Normal values (mixed signs) bring both closer (5.7 × 10⁻⁶ against
  4.5 × 10⁻⁶ at 256): truncation errors of both signs partly cancel.
- FP16 throughout is 10³–10⁴ times worse, and loses everything on
  cancelling sums (errors up to 260 times the result).
- The cancelling family is exact in FP32 for both methods at these
  magnitudes; it separates only FP16.

## 2026-11-13 — Campaign 2, part B: accuracy

`float_experiment --accuracy build-accel/mnist/raw --images 10000 --bench 16`
(436 s, 146 MB). The trained float model of Part I (`model.json`, no
retuning), evaluated over the full MNIST test set from the bit-exact host
references in three arithmetics: FP32 (multiply, then add, each rounded;
`-ffp-contract=off`); FP16 inputs and weights with FP32 sums through the
Volta dot-product model, four products per step as kernels chain HMMA;
the same FP16 values with an exact product and an IEEE FP32 add per term.
The int8 figures are Part I's (same model, quantized).

| Network | FP32 | FP16, Volta sums | FP16, IEEE sums | int8 (Part I) |
| --- | ---: | ---: | ---: | ---: |
| MLP | 96.87 % | 96.87 % | 96.87 % | 96.79 % |
| CNN | 97.39 % | 97.39 % | 97.39 % | 97.34 % |

- The two FP16 arithmetics give the FP32 answer on every one of the 10,000
  images for both networks (agreement 1.0000): neither the halved input
  precision nor Volta's truncating sums move a single prediction.
- int8 loses 0.08 points (MLP) and 0.05 points (CNN) against floats.
- Test bench: the first 16 hidden-unit sums of the first image's MLP layer
  (784 terms each) through the simulated `DotProductUnit<4>` (196 chained
  steps each, Compact) and `FloatFma<FP32>` (12,544 steps) equal the host
  model bit for bit. The plan named 2–4 whole images; one image's 16 sums
  were run instead, as each simulated step takes milliseconds.

## 2026-11-13 — Wide blocks become parts (two-pin words)

Found while filling saved layouts: the FP32 FMA's top level had 7,653
direct children. Its window (76 bits) and sum (77 bits) are wider than a
pin (64 bits), so its alignment shifters, normalizing shifter and
leading-zero counter had been built inline from the blocks' logic; the
layout tool did not finish that level in 10 minutes, and a reader could
not open those blocks as parts. Now a block wider than 64 bits takes and
gives its word as two pins, `IN` (low 64 bits) and `IN_HIGH` (the rest),
likewise `OUT`/`OUT_HIGH`, and the FMA uses `AlignShifter<76>`,
`AlignShifter<77>`, `NormalizeShifter<77>` and `LeadingZeroCounter<77>`
as parts (catalog widths added). The FP32 FMA's top level now has 1,839
children (23,240 parts in all, 45 more for the new pins' wiring); the
gates and the results are the same. The block sweeps run on 128-bit
values: `LeadingZeroCounterTest`, `AlignShifterTest` and
`NormalizeShifterTest` pass at the new widths (220, 512 + 512 and 384
vectors, gates and compact).

The other units' top levels hold 46–1,579 parts (largest:
`FloatDivSqrt<FP32>` 1,579, `DotProductUnit<4>` 1,539,
`FloatMultiplier<FP32>` 1,221); the blocks' own levels up to 1,763
(`AlignShifter<77>`: seven stages of 77 multiplexers). These are left as
they are.

## 2026-11-13 — Scenario profiles and saved layouts

Part counts per candidate profile (`VisualizerSessionProbe topology`,
native): every unit and block is under 35,000 parts in Gate (largest
`float-fma-pipelined-fp32` 34,897, `dot-product-4` 27,335,
`float-fma-fp32` 23,195), so each opens in Gate; `tensor-core-2` in Gate is
81,676 parts (11 s, 0.9 GB natively; Logic 0.8 GB, Compact 0.1 GB), kept
in Gate as the chapter's one gate-level tensor core, about the size of
`matrix-unit-4` in Logic; `tensor-core-4` opens in Compact (212 parts),
`float-execute-unit` in Logic (49,302).

Saved layouts filled with `recalculate_layouts.py --fill-missing` for the
29 scenarios, one scenario per capped run (largest: `tensor-core-2`
275 s, 1.2 GB; `float-execute-unit` 286 s, 0.9 GB; after the wide-block
change above). `tools/check-static-layouts.py` on the 29 aliases: 0 layout
problems. The changed games-machine core (array multiplier, overlapped
fetch) is checked by `VisualizerStaticLayoutTest` in the full suite.

## 2026-11-13 — Campaign 2, part A: hardware cost

`float_experiment --cost` (`unit` timing profile; 51 s, 3.1 GB, the
tensor core's clock analysis being most of it). Gates: leaf gates of the
all-structural build (Rewires and constants not counted). Delay: the
latest input-to-output settling (`CircuitTimingAnalyzer::delays`) for a
combinational part; for a clocked part the safe clock period
(`safeClock`) with every input launched one tick after a rising edge and
every output captured at the next, i.e. the part between registers. The
tensor core needs the analyzer's node limit raised (500,000 → 4,000,000).
Throughput: multiply-adds per edge; "per gate-tick" = multiply-adds per
tick per million gates at that period (combinational parts: one result
per delay).

| Part | Gates | Delay or period (ticks) | MACs per edge | MACs per tick per 10⁶ gates |
| --- | ---: | ---: | ---: | ---: |
| `MacCell` (int8 × int8 + int32, registered) | 2,184 | 46 | 1 | 9.95 |
| `FloatFma<FP16>` | 9,813 | 188 | 1 | 0.54 |
| `FloatAdder<FP16>` | 2,516 | 105 | — | — |
| `FloatMultiplier<FP16>` | 3,527 | 97 | — | — |
| `FloatFmaPipelined<FP16>` (6 edges) | 16,629 | 78 | 1 | 0.77 |
| `FloatFma<FP32>` | 19,270 | 214 | 1 | 0.24 |
| `FloatAdder<FP32>` | 5,519 | 123 | — | — |
| `FloatMultiplier<FP32>` | 9,528 | 111 | — | — |
| `FloatFmaPipelined<FP32>` (4 edges) | 28,026 | 90 | 1 | 0.40 |
| `DotProductUnit<4>` | 21,859 | 249 | 4 | 0.73 |
| `SystolicArray<4>` (int8) | 40,008 | 46 | 16 | 8.69 |
| `TensorCore<4,4,4>` | 382,138 | 262 | 64 | 0.64 |
| `FloatExecuteUnit` | 57,745 | 92 | — | — |
| `FloatRegisterFile` | 33,757 | — | — | — |
| `RV32IMFiveStageCore` (array multiplier) | 79,654 | — | — | — |
| `RV32IMFFiveStageCore` (array multiplier) | 174,436 | — | — | — |

Findings:

- An int8 multiply-add costs a fourth of an FP16 FMA's gates and a
  ninth of an FP32 FMA's; per gate and tick the int8 cell does 13 times
  the FP16 dot product's work and 25 times the pipelined FP32 FMA's.
- Fusing: the FP32 FMA has 28 % more gates than an adder plus a
  multiplier (19,270 against 15,047) and is 9 % faster than the two in
  series (214 against 234 ticks), with one rounding; at FP16, 62 % more
  gates (9,813 against 6,043), 7 % faster (188 against 202). It pays when
  a unit must do both, as an RV32F or GPU lane does: one FMA instead of
  two units.
- Pipelining with Volta's latencies (4 edges FP32, 6 FP16, Jia et al.):
  2.4 times the clock for 45 % more gates (FP32), 2.4 times for 69 %
  (FP16). The stages are not balanced: the FP32 FMA's 214 ticks would
  allow 54 per stage; the slowest stage takes 90. At the CPU's certified
  160-tick clock (`unit`) the pipelined FMA fits a cycle, the
  combinational one would not.
- Tensor core against systolic array: 9.6 times the gates for 4 times the
  multiply-adds per edge, at a 5.7 times longer period; per gate and tick
  the int8 array does 13.6 times as much. The tensor core's period (262)
  is one dot-product unit's delay plus registers; at the 160-tick CPU clock
  it would need a second stage. V100's HMMA latency is not published
  (Jia et al. give none), so there is nothing to compare its latency with.
- RV32F more than doubles the core (79,654 → 174,436 gates): the execute
  unit 57,745 and the float register file 33,757 (three read ports of 32
  words).

## 2026-11-13 — Delay tables

`part_delay_tables --profile=P --write … --clocked` for `unit`, `embedded`
and `desktop` (22–27 minutes and 1.73 GB each, one at a time) and
`--gate-lists`. Each table only adds 60 entries, the chapter-7 parts'
compact forms (the blocks at every catalog width, including the new 76/77,
the units at FP16 and FP32, the pipelined FMAs, divide/square root and
the dot-product units); no existing entry changed (737 added lines, none
removed, in each profile). `NoGateList.generated.inc` adds the five float
parts above the delay twin's size: `float.fma.fp32` (101,794 gate nodes),
`float.fma-pipelined.fp16` and `.fp32` (64,413; 112,087),
`tensor.dot-product.2` and `.4` (83,881; 127,691). `--coverage`: 471 of
523 compact implementations on a table (the rest built from several
parts, needing route parameters, proving their own when built, or never
changing).

The full suite's `PartDelayTablesCompleteTest` then found the third
generated inventory out of date: 1,113 entries recomputed from the gates
equal the stored tables, but `GateListCompacts.generated.inc` (contracts
that get an automatic `.gate-list` compact form) lacked
`rv32imf.decode-control`. Regenerated with `part_delay_tables
--gate-list-compacts` (61 s, 1.8 GB); it adds that one entry.

## 2026-11-13 — Delay rule and settling bounds on the float parts

`DelayRuleTest` on the 60 float contracts with a table (3,167 s, 228 MB):
42,359 situations, 0 parts break the rule (no compact output ever before
its gates'), gates at 93 % of the compact time on average (typical), 90 %
worst. Three miss the targets: `float.fma.fp32` (typical 43 %, worst
86 %), `tensor.dot-product.2` (51 %, 85 %) and `.4` (49 %, 82 %), the
combinational parts too large for a delay twin (NoGateList), which answer
at their table's time; recorded as floors with a new reason `TWIN`, like
the whole cores' `DATA`, at the shares `--floors` prints (truncated:
43/85, 50/84, 48/82). The pipelined FMAs (also in NoGateList) are
clocked and meet the targets (94–95 %). `tensor.core.4` has no compact
form of its own and takes 1.3 GB to build as gates: added to
`FULL_RUN_SKIPPED` (its units are compared as `tensor.dot-product.4`).

`SettlingBoundTest` on the same contracts (1,453 s, 298 MB): passed; 56
gate-level parts confirmed against the simulator, 56 compact forms on a
proven table matching their gates. Peak memory of the largest parts'
gate builds, by `DelayRuleTest PART` alone: `tensor.core.4` 1.33 GB,
`rv32imf.core.educational-five-stage` 0.55 GB, `float.execute-unit.fp32`
0.21 GB.

## 2026-11-13 — Site and browser checks

`tools/build-pages.sh build-wasm-milestone` (Emscripten from
`~/.cache/circuitsim-emsdk`, MkDocs from `~/venv`; 2,265 s, 1.18 GB):
the WebAssembly module, 177 verified example groups (every chapter-7
scenario among them) and the strict MkDocs build passed. `tools/run-web-tests.py
--suite all`: 47 of 51 passed, one skipped (no tick recording given), three
failed on the machines' build order and a control block's shape (see the
[Part I record](2026-11-10-part1-accelerator-implementation.md), same
day); after the fixes and a second Pages build (983 s) the three passed.
No registered browser check covers chapter 7: the example generator
checks each WebAssembly row against the WebAssembly run's own timeline
(and the scenario's own checks against the reference run inside the
module), not against native. Native against WebAssembly is checked
separately below.

## 2026-11-13 — Campaign 2, part D: floats on the CPU (in progress)

`float_experiment --program NAME --core soft|hard`: the CPU-alone
accelerator machine (SRAM, its default pipelined bus and array multiplier,
Compact) with the RV32IM core (software floats; the square root a
bit-by-bit integer routine in the guest, `fk_sqrt`, as libgcc has none) or
the RV32IMF core; each result checked bit for bit against the host's run
of the same kernels (`float_kernels.h`, `-ffp-contract=off` on both).
Simulation speed on this host: about 340 cycles per second for RV32IM
(its compact core is one block), about 126 for RV32IMF (built from
compact parts).

| Program | Core | Cycles | Instructions | Timed sections (cycles) | Host |
| --- | --- | ---: | ---: | --- | ---: |
| `fdivsqrt` | RV32IMF | 245,480 | 38,824 | normalize 51,491; distances 116,228 | 1,942 s |
| `fdivsqrt` | RV32IM, software | 7,244,834 | 2,026,203 | normalize 1,546,481; distances 5,119,400 | 21,434 s |

`fdivsqrt` with hardware floats takes 29.5 times fewer cycles in all (30
times on the normalize kernel, 44 times on the distances), and 52 times
fewer instructions; both results equal the host's.

Interrupted: the RV32IMF `fmatmul` run was stopped after about 10 hours by
Claude Code's low-memory guard (swap full on the host while other
sessions ran), and RV32IMF `fmlp` had not started. They were not
restarted (the guard's rule: only on the owner's request). The software
`fmlp` and `fmatmul` runs continue.

## 2026-11-14 — Full suite findings

`RV32FReferenceTest` is renamed `RV32FInstructionOracleTest` (as
`RV32IInstructionOracleTest`): `VisualizerModuleBindingsTest` rejects
registered tests whose names contain "Reference" (component tests run
every fidelity, so no test may look like a per-fidelity copy). Earlier
sections keep the old name.

Full CTest suite (`build-accel`, one test at a time under a 3.3 GB cap,
34,883 s while three float programs ran beside it): 674 of 681 passed,
`RecordedTraceAssetsTest` skipped (no MkDocs in CTest's Python), six
failed:

- three timeouts under that load, with longer limits now in
  `tests/CMakeLists.txt`: `PartDelayTablesComplete_desktop_Test` (3,720 s;
  33 minutes alone earlier), `SettlingBoundTest` (600 s; the chapter-7
  parts add about 24 minutes, now 3,600 s), `AcceleratorMachineTest`
  (3,600 s; now 7,200 s, also `DotProductUnitTest`); `DelayRuleTest`
  passed in 5,035 s against its old 5,400 s (now 9,000 s, as
  `DelayRuleStrictSettlingTest`);
- `VisualizerModuleBindingsTest`: the test name, above;
- `VisualizerColorPaletteTest`: 70 new types had the neutral colour; 22
  prefixes added to `visualizer-v2/palette.json` (the float blocks and
  units, the pipelined router control, the core, execute stage and
  requester variants) and `RV32IOverlappedFetchRequest`;
- `VisualizerStaticLayoutTest`: `ArrayMultiplyUnit` (inside
  `ArrayMulDivUnit<W>`) had no width in its type name, so the 4-bit
  scenario's saved layout and the default core's 32-bit unit shared one
  key; it is now `ArrayMultiplyUnit<W>` (§ 6.1 updated), the saved layout
  moved to `ArrayMultiplyUnit<4>` and the 32-bit one filled
  (`check-static-layouts.py` and an overlap scan of both scenarios: 0
  problems).

2026-11-14: the owner approved rerunning the two RV32IMF programs the
memory guard stopped; `fmatmul` and then `fmlp` restarted in one serial
chain, beside the software runs.

2026-11-14: the memory guard stopped the software `fmatmul` run after
about 11 hours (swap full; a respawned code-server file watcher had grown
to 1.6 GB). Not restarted; it needs the owner's request.

Reruns of the six and of the tests the fixes touch (`ctest -R`, 11 tests):
10 passed, among them `PartDelayTablesComplete_desktop_Test` (1,915 s),
`SettlingBoundTest` (2,251 s) and `VisualizerStaticLayoutTest`;
`AcceleratorMachineTest` timed out again at 7,200 s beside the float
programs and then passed run directly (5,191 s; limit now 10,800 s). Its
runs reproduce campaign 1's cycles on the new defaults: `matmul-n16`
681,185, `mlp-n16` 358,446, `cnn-n16` 100,987; `demo-cpu` 54,455 on the
chapter-5 machine and 29,953 on the default.

## 2026-11-14 — Native against WebAssembly

A scratch comparison of the 29 float scenarios (WebAssembly module of the
final Pages build against `VisualizerSessionProbe`) found 21 differing: 5
in part names (int → float, the dot-product units, the 2 × 2 × 2 tensor
core, the execute unit) and 16 with equal part lists but a different
final state. The cause in both: calls that build two parts as arguments
of one function call, e.g. `alignLogic(l, readWord(…), l.split(SHIFT))`,
whose arguments GCC evaluates right to left and Clang left to right, so
`SPLIT_0` and `SPLIT_1` swapped roles (same names, different wiring) or
names shifted. A scan for calls with two or more part-building arguments
(`argscan.py` in the session scratchpad; braced lists are ordered and
skipped) found 18 sites in `FloatBlocks.cpp`, `FloatUnits.cpp` and
`FloatExecuteUnit.cpp`; each is now one statement per part in GCC's order.
The native part and pin order of all 29 scenarios is identical before and
after (448,521 lines compared), so saved layouts and delay tables stand.
The comparison is now a registered browser check, `FloatWasmParityTest`
(part names and pins, timeline, checkpoints, example rows, final state).

2026-11-14, later: the low-memory guard stopped the RV32IMF chain again
(`fmatmul` after about 4 hours) and the job running the final Pages build
and the browser checks; the Pages build itself had finished (997 s, strict
MkDocs passed), the browser and parity checks had not started. Swap was
full (other long-running sessions); the code-server watchers were paused.
Not restarted (owner's request needed). Only the software `fmlp` run
continues.

## 2026-11-14 — Browser checks on the final build

Run in the foreground, one at a time, on the final Pages build:
`FloatWasmParityTest` (all 29 float scenarios: part names and pins,
timeline, checkpoints, example rows, final state; the 2 × 2 × 2 tensor
core in Gate 81,676 parts, 1.06 GB), `VisualizerScenarioWasmParityTest`,
`MemoryEndpointWasmParityTest` (20 comparisons), `RV32IMDeviceWasmParityTest`
(26 of 26 § 5 scenarios), `RV32IMDeviceBrowserTest` (in three parts by
`CIRCUITSIM_BROWSER_SCENARIO_FILTER`; 27 recorded sessions, the 24
component pages each time), `VisualizerScenarioBrowserTest` and
`VisualizerWasmBrowserTest`: all passed. The first `FloatWasmParityTest`
run failed only on example rows: the runner sets
`CIRCUITSIM_PROBE_DEFAULT_FIDELITY=test`, so the test now passes the
catalog profile to the native probe explicitly.

2026-11-14: software `fmlp` finished: 26,906,682 cycles, 6,829,432
instructions, the timed MLP 26,559,722 cycles (one image; 50,816
multiply-adds, about 523 cycles each), equal to the host; 73,916 s on the
host. That is 16.2 times campaign 1's int8 MLP on the same CPU-alone
machine (1,636,072 cycles).

2026-11-15: RV32IMF `fmatmul`: 3,890,870 cycles, 748,246 instructions,
layers 82,084 / 647,280 / 2,588,296 cycles (28,272 s on the host); RV32IMF
`fmlp`: 2,044,720 cycles, 365,598 instructions, the timed MLP 1,985,052
(12,625 s); both equal the host. Against software floats the MLP takes
13.4 times fewer cycles (26,559,722); against campaign 1's int8 MLP on the
same machine (1,636,072) it is 1.2 times slower; a likely reason, not
measured separately: each float multiply and add waits for the four-edge FMA unit (`-ffp-contract=off` keeps them two
dependent operations), while the int8 loop uses the one-edge array
multiplier and integer adds. The matrix multiply takes about 40 cycles
per multiply-add on RV32IMF at every layer size. The software `fmatmul`
run continues.

## 2026-11-15 — Rebuilt from word gates and steps (owner request)

Owner: "review the components you built, think again if it was built the
best. Maybe can we try grouping, or using multi-width logic gates we built
before?" Measured before: the units' top levels were mostly loose one-bit
gates (FP32 adder 582 and 13 parts, multiplier 554 with the 24 × 24 array
inline as 483 full adders, FMA 1,119, divider 1,456, dot-product unit
1,329; `AlignShifter<13>` 178). Chosen (owner, of four options): word
gates, step groups and the shared significand multiplier, in one pass.

- Word gates (`FloatLogic.hpp`): `choose` at an odd width is two
  `ANDGate<W>` and an `ORGate<W>` around one shared select inverter (a
  `Mux<2,W>` at 4/8/16/32 as before); XOR with a bit, inversion and OR/AND
  of many bits (a halving tree, n − 1 gates) are word gates; 32-bit pieces
  above 32. The same one-bit gates inside, so depth and delays per gate
  are unchanged. `Logic` gained a `builder()` accessor (no part changes).
- Steps: a generic `FloatStep` part (named pins, words over 64 bits as two
  pins) built by a function. Shared steps `MODE` (`FloatRoundingMode`),
  `UNPACK_x` (`FloatUnpack<FMT>`), `NORMALIZE` (`ResultNormalizer<W,T,E>`),
  `ROUND_BITS` (`RoundingBits<W,P>`), `…_ZERO` (`ZeroTest<W>`), `RESULT`
  (`FloatResult<FMT,…>`, the field width in the name when it is not E + 2);
  each unit's own steps (adder `ORDER`, `SUM`, `NORMALIZE`, `SPECIALS`; FMA
  `SPECIALS`, `PRODUCT`, `SUM`, `ZERO_RULES`; divider `START`,
  `RECURRENCE`, `LOAD`, `CONTROL`; dot product `TERM_i`, `ADDEND`,
  `LARGEST`, `SUM`, `SPECIALS`; compare `MAGNITUDE`, `RELATION`, `SELECT`;
  float → int `WINDOW`, `RANGE`, `VALUE`; int → float `MAGNITUDE`; convert
  `EXPONENT`). Shifter stages are `AlignStage<W,D>`/`NormalizeStage<W,D>`
  parts; the leading-zero tree builds each level as word gates. The FP32
  multiplier and FMA use `SignificandMultiplier<24>`.
- Removed: the float → int unit's rounding-mode decoder, whose outputs
  nothing used. Gate wiring differs where OR/AND trees became halving
  trees; gate counts change slightly (campaign A re-measured below).
- After: top levels FP32 adder 8 parts and 1 gate, multiplier 9 and 1,
  FMA 12, divider 20 (with its registers) and 4 gates, dot-product unit 12,
  int → float 5; remaining loose gates sit inside steps as their own
  special-case logic. Total parts rose 8–10 % (step parts and the spread
  Rewires the word gates need): `float-fma-fp32` 25,346, `dot-product-4`
  30,028, `float-fma-pipelined-fp32` 37,060, `float-execute-unit` (Logic)
  53,995.
- Checks: `ctest -L float` 49/49 (every unit and block sweep against the
  reference, the 29 scenario tests, execute unit, tensor core, RV32IMF
  core). Saved layouts: 155 old float entries removed, all 29 refilled
  (4–133 s each, against up to 288 s before), `check-static-layouts.py`
  0 problems, overlap scan 0; one clash found and fixed on the way
  (`FloatResult<FP16,tiny>` shared by the FP16 multiplier and the
  FP32 → FP16 conversion, whose field is 10 bits).
- Pages §§ 7.2–7.8 gained the step tables; § 7.2 a "Word gates and steps"
  section and § 7.2.5 "Shared steps" with their pins; 35 palette prefixes.

Delay tables regenerated after the rebuild (`part_delay_tables` for the
three profiles, 22.5 minutes and 1.75 GB each, plus both inventories):
10 lines change in `unit`, 14 in each realistic profile, all chapter-7
entries and all earliest arrivals (for example `float.leading-zeros.77`
`IN → ALL_ZERO` {8, 8} → {6, 8}; the dot-product units' earliest arrival
9 → 8 ticks); no latest arrival changed, so clock periods do not move.
`GateListCompacts.generated.inc` is unchanged. `NoGateList.generated.inc`
gains three parts: `float.div-sqrt.fp32` (82,507 graph nodes),
`float.fma.fp16` (79,590) and `float.multiply.fp32` (67,484), and the
others grow (`float.fma.fp32` 101,794 → 151,836). The cause: a Rewire
becomes one zero-delay buffer node per bit in the timing graph, and each
word gate has split/join wiring around its gates, so the same gates make
about 50 % more nodes than as loose gates, and the delay twin's limit
(60,000 nodes, `DelayTwin.cpp`) counts them. Those three parts' compact
forms therefore answer at their tables' times instead of following their
gates (safe, more conservative). Counting only gate nodes against the
limit would restore them, but it is shared analysis code that would change
which parts of other chapters get a twin; not done here (an open item).

`DelayRuleTest --floors` on the 60 float contracts after the rebuild
(1,620 s, 288 MB): 0 parts break the rule; the three earlier floors are
unchanged (`float.fma.fp32` 43/85, the dot-product units 50/84 and
48/82); the three parts that lost their twin get floors with reason
`TWIN`: `float.div-sqrt.fp32` 58/49, `float.fma.fp16` 45/86,
`float.multiply.fp32` 42/79. `SettlingBoundTest` on the same contracts
(1,400 s): passed, 56 gate-level parts confirmed, 56 compact forms on a
proven table matching their gates.

Campaign A re-measured after the rebuild (`float_experiment --cost`,
45 s, 1.7 GB): every delay and clock period is unchanged (adders 105/123,
multipliers 97/111, FMAs 188/214, pipelined 78/90, dot product 249, tensor
core 262, execute unit 92); gate counts within 1 % (FMA FP32 19,270 →
19,470, multiplier FP32 9,528 → 9,613, tensor core 382,138 → 381,786,
RV32IMF core 174,436 → 174,639). The tensor core's period is now
certified with its 16 dot-product units on their proven tables: on all
gates the analysis ran past 8 minutes (the word gates' wiring nodes); the
result is the 262 ticks the all-gates analysis gave before. § 7.9's table
and ratios updated (fusing 29 % more gates at FP32, 64 % at FP16; the
pipelined FP32 FMA 0.39 multiply-adds per tick per 10⁶ gates).

Final checks after the rebuild (2026-11-15): the float tests 48/48 on the
regenerated tables; the three delay-table verifications, palette,
catalog, inventory and `VisualizerStaticLayoutTest` (490 s) pass; Pages
build (1,021 s, 177 example groups, strict MkDocs); `FloatWasmParityTest`
on all 29 scenarios (native and WebAssembly equal, part names and pins
included; `tensor-core-2` now 89,048 parts, 12 s and 1.1 GB natively),
`VisualizerScenarioWasmParityTest`, `VisualizerScenarioBrowserTest` and
`VisualizerWasmBrowserTest` pass.

2026-11-16: software `fmatmul` finished: 65,509,052 cycles, 17,563,177
instructions, layers 1,468,379 / 11,711,925 / 46,821,911 cycles (about
715 per multiply-add at every size), equal to the host; 122,173 s on the
host. RV32IMF takes 17.9–18.1 times fewer cycles per layer, 16.8 times in
all. Campaign 2 part D is complete:

| Program | RV32IM, software | RV32IMF | Ratio |
| --- | ---: | ---: | ---: |
| `fdivsqrt` | 7,244,834 | 245,480 | 29.5× |
| `fmlp` | 26,906,682 | 2,044,720 | 13.2× (MLP section 13.4×) |
| `fmatmul` | 65,509,052 | 3,890,870 | 16.8× (each layer 18×) |

## 2026-11-16 — The delay twin counts the nodes it walks (owner decision)

Replaces the open item of 2026-11-15 ("counting only gate nodes ... not
done here"). Owner's choice, of four (only the three units that lost
their twin; only the chapter-7 units; all but whole cores; revert): every
part that fits gets a twin, except whole cores.

Finding: the twin's 60,000-node limit counted every timing-graph node,
and most of them are zero-delay wiring (Rewires, word gates' splits and
joins): `float.fma.fp16` 79,590 graph nodes, 9,532 walked (9,813 gates);
`float.multiply.fp32` 67,484 → 9,376; the RV32I single-cycle core 91,705
→ 21,490. So the limit meant about 9,000 gates, not 60,000.

Change (`src/analysis/DelayTwin.cpp`): a zero-delay buffer gives its
input's value at its input's time (`Kind::Buf`, delay 0), so each gate
now reads through such buffers to their source; a buffer stays in the
walked list only where an output, a flip-flop or a leaf reads it (root
input nodes are never passed through). The limit applies to the walked
list; a graph above 240,000 nodes is refused before the list is made.
Results are identical by construction: the dropped nodes copied value
and time unchanged. A saved state's change mask is resized to the new
list (it is always empty between changes). `tools/timing/PartDelayTables.cpp`:
whole RV32I cores (`rv32*.core.*`) stay on their tables by rule, as the
code's comment intended: their lists (21,490–40,172 nodes) would be walked
at every change of their inputs and their flip-flops would join every
saved machine.

Probe of the 16 parts listed for size (one process each, ≤ 276 MB):

| Part | Graph nodes | Walked | Now |
| --- | ---: | ---: | --- |
| `float.multiply.fp32` | 67,484 | 9,376 | twin |
| `float.fma.fp16` | 79,590 | 9,532 | twin |
| `float.div-sqrt.fp32` | 82,507 | 9,788 | twin |
| `float.fma-pipelined.fp16` | 87,904 | 11,482 | twin |
| `arithmetic.array-mul-div.32` | 68,295 | 12,607 | twin |
| `tensor.dot-product.2` | 119,663 | 13,887 | twin |
| `float.fma.fp32` | 151,836 | 18,972 | twin |
| `tensor.dot-product.4` | 180,673 | 21,157 | twin |
| `float.fma-pipelined.fp32` | 162,522 | 21,474 | twin |
| `accelerator.systolic-array.4` | 144,068 | 24,320 | twin |
| 4 whole cores | 91,705–189,390 | 21,490–40,172 | table (rule) |
| `accelerator.systolic-array.8`, `.16` | 578,980, 2,321,444 | — | table (graph too large) |

`NoGateList.generated.inc` regenerated (`--gate-lists`, 92 s, 2.74 GB
peak): exactly those 10 parts leave it. `GateListCompacts.generated.inc`
regenerated: unchanged. Delay tables and clock periods do not depend on
the twin and are unchanged.

A first `--gate-lists` run, capped at 3,000 MB while only 2,200 MB was
free and swap was full, ran the host out of memory and it rebooted
(14:51); the cap script now refuses a cap above the free memory less
400 MB.

Verification (2026-11-16, `build-accel`):

- `DelayRuleTest --floors` on the 10 parts: 0 break the rule; all are
  "timed from its gates", typical shares 76–99 % (multiply FP32 84 %,
  FMA FP16 80 %, FMA FP32 78 %, divide/square root 88 %, pipelined FMAs
  95/94 %, dot products 81/76 %, array multiplier/divider 90 %, systolic
  array 99 %). The six `TWIN` floors (and the `TWIN` reason) are removed
  from `DelayRuleTest.cpp`. `--strict-settling` on the same 10: 0 break
  the rule, typical 73–98 %.
- `SettlingBoundTest` on the 5 combinational ones (multiply FP32, FMA
  FP16/FP32, dot products): passed.
- The 49 float-labelled tests, `ArrayMultiplierTest` and
  `AcceleratorMachineTimingTest`: 51/51 (`TensorCore4ScenarioTest` needs
  2.74 GB with or without twins: 57 s on the committed code, 61 s now;
  my first 2,500 MB cap killed it). Twin and component tests (13, among
  them `DelayTwinIncrementalTest`, `GateListCompactEquivalenceTest`,
  `ArrayMulDivUnitTest`, `SystolicArrayTest`, `PartDelayTablesTest`): pass.
- Machines: `accelerator_experiment` `demo-cpu` (array multiplier) and
  `demo-n4` (4 × 4 array), each with and without the new twin
  (`CIRCUITSIM_NO_DELAY_TWIN_FOR`): identical cycles (29,953; 42,111),
  events, outputs and 0 setup violations; run time within 3 %. In the
  default profile those parts sit inside compact wholes, so their twins
  are not used there.
- Saves: `PublishedSavesTest`, the three `MachineStateResume` tests,
  `GameReplayScenarioTest`, `RecordedCircuitTransportTest`, recording
  tests: pass.
- Cost, same host back to back: scenario runs 6–15 % longer with the
  twin (FMA FP32 8.6 → 9.2 s, dot product 4 10.0 → 10.9 s, multiply FP32
  2.0 → 2.3 s), the pipelined FMA's incremental twin 2 %; memory +1–7 MB.
  (Earlier test times 2.5–3× above their record were the host: load 8
  from other processes, not the twins.)
- Pages build (`tools/build-pages.sh build-wasm-milestone`, 638 s,
  1.27 GB, strict MkDocs passed): of 177 example groups only
  `tensor-core-4` (§ 7.8, opened in Compact, so its 16 dot-product units
  are compact and now timed from their gates) changes: its four rows are
  reached at 248, 429, 493 and 500 ticks instead of 514, 770, 1,026 and
  1,033, with the same inputs and outputs. `FloatWasmParityTest` on all
  29 scenarios (native and WebAssembly equal), and
  `VisualizerScenarioWasmParityTest`, `VisualizerScenarioBrowserTest`,
  `VisualizerWasmBrowserTest`: pass. The full CTest suite was not rerun.
- `PartDelayTablesCompleteTest` (`--verify`, the generated tables and the
  no-gate-list inventory recomputed): passed, 1,169 s, 2.80 GB.

Record closed.
