# Evaluation of Parts I and II, and review of the Part III plan

Started: 2026-11-16. Status: open. Code state: `alpha` at `2785081` plus the
uncommitted delay-twin work of another session (CHANGELOG 2026-11-16); the
`build-accel` binaries used here were built 2026-11-16 17:37 and include it.

Evaluates the work of the
[Part I record](2026-11-10-part1-accelerator-implementation.md) (open) and the
[Part II record](2026-11-13-part2-floating-point.md) (closed 2026-11-16)
before Part III of the
[roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md) starts. Requested by
the owner. No product code, test or page was changed.

## Summary

**Parts I and II** do what their records say, and their pages state their
limits honestly. Nothing found here makes a published number wrong. Four
things must be fixed before the GPU builds on them, in this order:

1. **M1.** The accelerator machine has no clock certificate on its default
   bus, and needs 5,518 ps on the chapter-5 bus (the CPU alone: 4,254 ps).
2. **M2.** The RV32IMF core is verified by one 30-instruction program with
   no branch, on compact children only; the fused instructions are never
   produced by a compiled workload.
3. **M3.** The tensor core's period (262 ticks) is longer than the CPU's
   clock (160): it cannot sit in an SM as built.
4. **M4.** The matrix unit's copy engine moves one byte per cycle and
   writes one byte per bus request; it, not the array, sets every
   campaign 1 result.

Nine smaller items (S1–S9) and three record or page items (H1–H3) follow.

**The Part III plan** (roadmap stages 7–14) has the right order and the
right first step, and its toolchain works: the local `clang-18` emits
32-bit PTX, tensor-core instructions included, with no NVIDIA file. It is
not yet a plan one can build from. Five things are missing (P1–P5): a
simulation budget (one Volta-shaped SM is estimated at 10–40 cycles per
second), the instruction set's decisions and a bounded kernel list for
stage 7, an oracle for "correct" with no GPU at hand, a memory protocol
with more than two requests in flight, and one binary format that
survives the change to per-thread program counters at stage 13. Five
smaller items (P6–P10) follow them.

Next: the owner decides which of M1–M4 and P1–P5 to do before stage 7.
## 2026-11-16 — What was read and run

Read in full: `src/modules/accelerator/MatrixParts.cpp`, `MatrixUnit.cpp`,
`src/modules/composite/ArrayMultiplier.cpp`, `src/tests/AcceleratorTests.cpp`
(component part), `src/tests/RV32IMFTests.cpp`,
`tools/accelerator/guest/workloads.c`, `matrix.c`, `float_kernels.h`,
`float_workloads.c`, site § 6.6, the Part II record, the roadmap record.
Read in part: the Part I record, `AcceleratorDeviceTests.cpp`,
`AcceleratorMachineTests.cpp`, `FloatTests.cpp` (sweeps, tensor core,
execute unit, registration), `tools/accelerator/run-campaign.py`,
`build-guests.py`, site § 7.7 and § 7.9.

Not read: `src/modules/float/FloatUnits.cpp`, `FloatBlocks.cpp`,
`FloatLogic.hpp`, `src/fp/FloatReference.cpp` and
`src/modules/rv32f/RV32IMFCore.cpp` line by line (searched only), the
chapter 6 and 7 component pages other than those named, saved layouts,
delay tables, the WebAssembly build and the published site. This record
says nothing about them.

Run on the existing build, one at a time, each under a 2 GiB cap, while
another session's job used one core:

| Test | Result | Time |
| --- | --- | ---: |
| `ArrayMultiplierTest` | passed | 6 s |
| `MacCellTest` | passed | 3 s |
| `RequantizerTest` | passed | 15 s |
| `SystolicArrayTest` | passed | 6 s |
| `RV32FInstructionOracleTest` | passed | 0.04 s |
| `RV32IMFCoreTest` | passed (30 commits in 230 cycles, twice) | 19 s |
| `FloatAdderTest` | passed (3,676 FP16 and 2,176 FP32 vectors) | 253 s |
| `FloatDivSqrtTest` | passed (120 operations per format and form) | 93 s |
| `FloatExecuteUnitTest` | passed (300 instructions, gates and compact) | 151 s |
| `FloatFmaTest` | **no result**: stopped by this session's 900 s limit | — |

`accelerator_experiment --program demo-n4 --matrix 4 --memory sram`, twice
(with and without the 4 × 4 array's new delay twin,
`CIRCUITSIM_NO_DELAY_TWIN_FOR`): 42,111 cycles, 10,147 instructions and
19,610,237 events both times; 164 s and 161 s of simulation. This agrees
with the 2026-11-16 changelog entry (same cycles and events). In
`SystolicArrayTest` the compact 4 × 4 array takes 1.18 s with its twin and
0.005 s without; on the machine run the difference is within noise.

Not run: the full suite, any campaign run, any browser or site check.

## 2026-11-17 — What is sound

- The float reference (123 million results against the host, 0 different)
  and the tensor core's model (the 11 published V100 probes) are stronger
  evidence than most of the project has; every float unit and the tensor
  core are compared with them on gates and compact form.
- `MatrixUnit<4>` runs the same layer on gates and compact with the same
  results and the same cycle count (`AcceleratorDeviceTests.cpp`,
  `matrixUnit`).
- Campaign questions were fixed before running, nothing was tuned, and the
  pages' "Limits" sections name what the numbers are not (§ 6.6: cycles not
  seconds, no certificate on the pipelined bus, plain `-O2` C; § 7.9: `unit`
  gates not area, MNIST too easy to separate formats).
- § 6.6 itself shows that comparing against the slower chapter-5 CPU would
  have doubled the speedup (261× against 133× on the largest layer) and
  reports the lower one.

## 2026-11-17 — Must be fixed

**M1. The accelerator machine's clock.** `AcceleratorMachineTimingTest`
(Part I record, 2026-11-13) certifies the CPU-alone machine at 4,254 ps in
`embedded`, the unit machine on the chapter-5 bus at 5,518 ps, and the unit
machine on the pipelined bus (campaign 1's configuration, and the default)
not at all. Two separate causes:

- The analyzer cannot rule out a combinational cycle where two pipelined
  arbiters meet without a register. The same pattern leaves FF memory and
  the two-bus machine uncertified. A GPU has many masters meeting in
  arbiters, so this either needs a register in that path or an analysis
  that follows the joint state.
- The 5,518 ps limit is "the activation bank's write data". By this
  session's reading of `MatrixUnit.cpp` (not confirmed with the analyzer's
  path report), that is the ACTIVATE path: accumulator bank read →
  `Requantizer` (32 × 16 multiply, rounding add, five shift stages, clamp)
  → lane mux → activation bank write, all in one cycle with no register.
  One register after the requantizer's multiplier would cost one edge per
  ACTIVATE command.

Until then campaign 1's speedups are cycle ratios only. At the two
certified periods the unit machine's cycle is 30 % longer than the CPU's.

**M2. RV32IMF verification.** What CTest holds for the F core
(`RV32IMFTests.cpp`):

- one hand-written program of 30 instructions, run twice on compact
  children; it has no branch or jump, so no float instruction is ever
  fetched on a wrong path;
- the gate-level core (174,639 gates) never runs a program;
- `FloatExecuteUnitTest` drives `CANCEL` at 0 in every one of its 300
  instructions, and the core test never raises it while a float operation
  runs, so a cancelled float operation is untested;
- the instruction reference's own test checks four results and two
  illegal encodings.

Campaign 2 part D adds real evidence (three compiled programs, 1.15 million
RV32IMF instructions, every result equal to the host), but those runs take
0.5–8 hours each, compare final results only, and are not tests. They were
built with `-ffp-contract=off`, so GCC never emits `fmadd.s`: the four
fused instructions run only in the 30-instruction program (two of them)
and the execute unit's random test.

For comparison, the RV32I cores have a 420-case panel and per-commit
checks against the oracle on many programs. Needed: random instruction
streams with branches, loads and float instructions checked per commit
against `rv32f::step` (the harness in `runCore` already does the per-commit
check); a program with a float instruction behind a taken branch and
behind a trap; a short gate-level run; one compiled kernel small enough to
be a test.

**M3. The tensor core does not fit the clock.** § 7.9: `TensorCore<4,4,4>`
262 ticks (one dot-product unit's 249 plus registers) against the CPU's
160; the page says it "would need a second stage". Before stage 11 it needs
that stage, with its latency then chosen by our clock (Volta's HMMA latency
is not published).

**M4. The copy engine.** `copyEngine` in `MatrixUnit.cpp`: a LOAD reads one
word and then moves one byte per cycle; a STORE sends one bus request per
byte and waits for its answer; `sequencer` runs one engine at a time, so
copying never overlaps computing; weights are copied twice (memory →
weight bank, then N SHIFT edges into the cells). § 6.6 measures the result:
the array, shift and activate engines are busy 4–17 % of each layer; the
16 × 16 array reaches 3.9 multiply-adds per cycle of a possible 256 (0.43
on the MLP); 8 × 8 → 16 × 16 gains 8–17 %.

For the 16 × 16 MLP one image needs 200 weight tiles, 51,200 weight bytes,
and takes 117,321 cycles: 2.3 cycles per weight byte if everything is
charged to them. A rough estimate, not a measurement: moving whole words at
one word per two cycles would bring that image to 35,000–40,000 cycles,
about three times faster with the same array.

This is a design limit, not a fault: every result is correct. It is listed
here because the GPU's copy engine and memory path start from this one,
and because chapter 6 currently shows an array that is idle 83–96 % of the
time.

## 2026-11-17 — Should be fixed

**S1. Arithmetic sweeps are thin for what they cost.** Counts from this
session's runs:

| Part | Gate-level vectors | Compact vectors |
| --- | ---: | ---: |
| `ArrayMultiplier<8>` | 968 products of 262,144 possible | 2,568 |
| `ArrayMultiplier<16>`, `<32>` | 328 each | 968 each |
| `FloatAdder<FP32>` | 2,176 (both forms) | |
| `FloatFma<FP32>` | 400 random plus special values (`fmas(1500, 400)`) | |
| `FloatDivSqrt` | 120 operations per format | 120 |
| `SystolicArray<4>` | 12 vectors, one weight set | 40 |

At the measured rates an exhaustive `ArrayMultiplier<8>` sweep (all four
sign modes) takes about 130 s on gates and 20 s compact; it is not run.
This is the pattern the
[test strength review](2026-10-27-test-strength-review.md) found in
chapter 2. The array multiplier is now in the default core, every
multiply-add cell and every float multiplier. Also missing for chapters 6
and 7: a deliberate fault that the tests are shown to catch (done for the
float reference, not for the hardware).

**S2. Campaign 1's memory question is half answered.**
`run-campaign.py` runs the CPU alone on SRAM only; FF and DRAM run only
with the 16 × 16 unit. So the page gives the unit's cycles by memory, not
the speedup by memory.

**S3. Campaign 2 part D never uses the FMA as an FMA.** With
`-ffp-contract=off` every `s + x·w` is an FMUL and an FADD, each waiting
four edges. § 7.9 names this as the likely reason the RV32F MLP is 1.2
times slower than the int8 one, "not measured separately". One RV32IMF run
of the same kernel with explicit fused multiply-adds, checked against the
host's `fmaf`, would measure it.

**S4. No clock certificate for the RV32IMF machine.** The timing tests
name no RV32IMF machine; § 7.9 gives the core's gates and no period. Part D
ran at the 1000-tick `unit` clock and reports cycles.

**S5. The device test's memory never hesitates.** `DeviceHarness` accepts a
request whenever none is pending and answers on the next edge. The copy
engine's wait and answer logic sees slow and busy memories only inside
whole-machine runs with the compact unit.

**S6. A reserved dynamic rounding mode.** The hardware rounds toward zero
where RISC-V and `rv32f::step` trap (§ 7.7 states it). The tests avoid the
case by construction (`frm = rng() % 5`). Either trap or keep the
deviation by decision.

**S7. Round-to-nearest-ties-away (RMM)** has no host mode, so the reference
is checked on hand-made ties only, and the units inherit that.

**S8. Pooling was planned and not built.** The 2026-11-10 Part I plan
lists 2 × 2 max pooling on the requantize path; the CNN uses stride-2
convolutions instead (§ 6.5 says so).

**S9. The 107× is a timed section.** The whole matrix-multiply program is
4.7 times faster with the unit (3,228,143 against 681,185 cycles), because
making operands and arranging weight tiles stay on the CPU and are not
timed. § 6.6 has both numbers; its headline table has only the first.

## 2026-11-17 — Records and pages

**H1. Stale summaries.** The Part I record's Summary still says the bus
and multiplier are "options, default off" and lists as remaining the
decisions taken on 2026-11-13. The roadmap record's Summary ends "Next:
Part II, after the owner's decisions", after saying Part III is next.

**H2. The FP16 pipelined FMA's six edges** are four plus two registers
added only to match Volta's HFMA2. § 7.9's "69 % more gates" for
pipelining FP16 therefore includes registers that do no work.

**H3. The baseline CPU** takes 4.1–4.4 cycles per instruction with no
cache. § 6.6 says the CPU needs 32–45 cycles per multiply-add; it does not
say that a cached CPU was not compared.

## 2026-11-17 — Limits of this evaluation

It rests on reading the files listed above and on ten short test runs. It
did not rerun a campaign, did not inject faults, and did not check the
float units' gates against their pages. M1's requantizer path and M4's
three-times estimate are this session's inferences and are marked as such.

## 2026-11-17 — Part III plan: what was checked

The plan is the roadmap record's stage table of 2026-11-10 (stages 7–14)
and campaign 3 of 2026-11-12. No other Part III document exists, and no
Part III source. Two things were measured for this review; scratch files
are in the session scratchpad, not tracked.

**The compiler.** The roadmap lists "the local `clang` emits PTX" as not
checked. `clang-18` (installed, with the `nvptx` and `nvptx64` targets)
does, with no CUDA SDK:

```sh
clang-18 -target i386-pc-linux-gnu -x cuda --cuda-device-only -nocudainc -nocudalib \
    --cuda-gpu-arch=sm_70 -Xclang -target-feature -Xclang +ptx61 -O2 -S kernels.cu -o kernels.ptx
```

- Without NVIDIA's headers the source defines `__global__`, `__shared__`
  and `__device__` as attributes and reads thread and block numbers
  through clang's built-ins (`__nvvm_read_ptx_sreg_tid_x()` and the like):
  a small header of our own.
- A 64-bit host triple gives `.address_size 64` (64-bit registers,
  `mul.wide.s32`, `add.s64` for every pointer). The 32-bit triple above
  gives `.address_size 32`; in the five kernels below no 64-bit value
  remains.
- Warp shuffles, votes and tensor-core built-ins need the PTX feature
  named on the command line (`+ptx60`, `+ptx61`); without it clang
  refuses them.
- Five kernels (shared-memory reduction with barriers, atomic histogram,
  vector normalize with divide and square root, warp shuffle and ballot,
  stencil with a local array and a switch) compile to 44 different
  instruction forms: `add.f32 add.s32 atom.global.add.u32 bar.sync bra
  bra.uni cvt.rn.f32.s32 cvta.local.u32 cvta.to.global.u32 div.rn.f32
  div.s32 fma.rn.f32 ld.{global,shared,param,volatile}.* mad.lo.s32 mov.*
  mul.f32 mul.hi.s32 mul.lo.s32 mul.wide.u16 ret setp.{eq,ne,lt,gt,ge}.*
  shfl.sync.down.b32 shl.b32 shr.* sqrt.rn.f32 st.* sub.* vote.sync.ballot.b32`.
  Only `bra` is predicated. Registers are virtual and unlimited, with
  separate predicate, 16-bit, 32-bit and float classes; a local array is
  a stack area (`__local_depot`, `%SP`).
- `__hmma_m16n16k16_ld_a`, `…_mma_f32f32` and `…_st_c_f32` give
  `wmma.load.a.sync.row.m16n16k16.f16`, `wmma.mma.sync.row.row.m16n16k16.f32.f32`
  and `wmma.store.d…`, eight registers per thread for each fragment.

Not checked: any kernel of real size, C++ library code, double precision,
or running anything.

**Simulation cost.** `accelerator_experiment`, Compact, SRAM, default
bus, on this host with one other job running:

| Machine | Cycles | Events | Run time | Cycles per second | Events per cycle |
| --- | ---: | ---: | ---: | ---: | ---: |
| CPU alone (`demo-cpu`) | 29,953 | 8,198,979 | 48.8 s | 613 | 274 |
| CPU with `MatrixUnit<4>` (`demo-n4`) | 42,111 | 19,610,237 | 161–164 s | 259 | 466 |

Each event costs 6–8 µs here, against about 0.5 µs in the engine record's
gate-level guest (1.98 M events per second): in compact machines the
parts' own evaluation dominates, not the queue. The small unit, idle most
of the run, more than halves the speed. From the Part II record, the
RV32IMF machine, whose core is built from compact parts instead of being
one block, ran at 126–160 cycles per second. `perf` is not permitted on
this host (`perf_event_paranoid` 4), so where the time goes was not
measured.

## 2026-11-17 — Part III plan: what is sound

- Software first (stage 7), then one warp, many warps, memory, the full
  SM, the GPU: each stage ends in something that runs, and the hard
  hardware questions arrive one at a time.
- A reference simulator before any hardware repeats what worked for the
  instruction oracle and the float reference.
- Every size is a parameter, so a small gate-level SM and a Volta-shaped
  compact one are the same builder.
- One campaign at the end, with its questions already written.
- The toolchain decision (CUDA → PTX by `clang` → our translator) holds on
  this host, tensor-core instructions included.

## 2026-11-17 — Part III plan: must be settled before building

**P1. There is no simulation budget.** The 2026-11-09 "Simulation cost"
section says sizes will be chosen from evidence; none has been gathered
for a GPU. From the table above, an estimate and not a measurement: one
sub-partition built from compact parts costs at least what the RV32IMF
core does (6–8 ms per cycle); four of them with their memories give one
SM at 10–40 cycles per second, and each further SM divides that again. A
kernel of one million cycles would then take 7–28 hours, and campaign 3
varies warps, SMs and tensor cores over several kernels. Needed before
stage 8: the cost per cycle of a clocked compact part measured and
reduced (a form evaluated once per clock edge, as the RV32IM core is one
block), a rule for how large a compact block an SM is built from, and
campaign 3's kernel sizes derived from the measured speed.

**P2. Stage 7 is one line and is the largest stage.** "Instruction set,
assembler, reference simulator, PTX translator, CUDA through clang" fixes
every later hardware contract. Not yet decided anywhere:

- pointer width (recommended: 32-bit PTX, as measured above; the host is
  RV32 and device pointers then fit a host word);
- registers per thread and how unlimited virtual registers are allocated
  (Volta: a 64 KB register file per sub-partition, by NVIDIA's Volta
  whitepaper as remembered, not reread here), and predicate registers;
- the memory spaces (global, shared, local, parameter) and the stack;
- 8- and 16-bit loads and `mul.wide`, `mul.hi`, integer divide;
- warp instructions (shuffle, vote), barriers, atomics;
- how `wmma.*.m16n16k16` (a 16 × 16 × 16 product per warp) maps to steps
  of the 4 × 4 × 4 tensor core and to registers;
- which PTX the translator accepts. The honest bound is a kernel list:
  fix campaign 3's and the tests' kernels first, compile them, and accept
  exactly the forms they use (44 for the five kernels above).

Recommended split: 7a the instruction set, assembler and reference
simulator on hand-written kernels; 7b the kernel list and the translator
for its forms; 7c the header and the build script.

**P3. "Correct" has no oracle.** Stage 7 ends with "CUDA kernels correct
on the reference simulator", and there is no NVIDIA GPU. Two independent
checks are available and neither is in the plan: a thread-by-thread PTX
interpreter (no warps, no instruction set) compared with the translated
program on the reference simulator, which tests the translator; and the
same kernel source compiled for the host and run as loops over the
threads, which tests the interpreter (integer kernels exactly; float
kernels with the fused operations written explicitly, see S3).

**P4. Stage 13 would change the binary.** Stage 8 builds a per-warp stack
of masks, stage 13 Volta's per-thread program counters. If the control
instructions are designed for the stack at stage 7, stage 13 changes the
instruction set, the translator, the reference simulator and every
compiled kernel, not only the hardware. Decide at stage 7 that one binary
runs on both: the translator marks each reconvergence point and each
join, and the two hardware schemes read the same marks.

**P5. The GPU's memory path is not designed.** The plan names a
crossbar, L2 slices, memory controllers and "several requests in flight"
(stages 10 and 12). The project's protocol carries one request per port,
two in order on the pipelined bus, and no transaction number; the safe
clock analysis cannot certify two pipelined arbiters that meet (M1), and
every SM-to-L2 path is such a meeting. A protocol version with numbered
or queued requests, and the analyzer or register rule that certifies it,
are prerequisites of stage 10 and should be a stage of their own. Also
unstated: how large the GPU's memory is and whether it is separate from
the CPU's 256 KiB.

## 2026-11-17 — Part III plan: should be settled

**P6. Divide and square root.** Decision 3 of 2026-11-12 gives the GPU no
hardware for them (Volta computes them on the special-function unit and
the translator expands them). The compiler emits `div.rn.f32` and
`sqrt.rn.f32`, which must be correctly rounded, and `div.s32`. A
correctly rounded sequence from reciprocal estimates needs its own proof
and tests; `FloatDivSqrt<FP32>` already exists, proven, at 27 edges.
Using it inside the special-function unit first, and Volta's expansion
later if wanted, removes that risk from stage 7.

**P7. The gate-level SM has no size budget.** One `FloatFmaPipelined<FP32>`
is 28,026 gates; the largest scenario opened so far is the 2 × 2 × 2
tensor core at 89,048 parts and 1.1 GB. A sub-partition of two lanes with
integer and float units, a register file slice and a scheduler is near or
above that. State which parts of the smallest SM are gates in the browser
and which are compact.

**P8. The tensor core in the SM** needs M3 (a second stage) and the
`wmma` mapping of P2; both are design work the stage-11 line does not
show.

**P9. The per-part cost.** Each new part needs gates, a compact form,
delay tables in three profiles (22–27 minutes each today), a saved
layout, a page with generated examples, a scenario and a
native-against-WebAssembly check; the full suite takes about ten hours
under load. Part II added 60 table entries and 29 scenarios; Part III has
six hardware stages. Decide which checks run at every stage and which
once per part, and commit per stage (Parts I and II are one commit each).

**P10. The realism check is partly circular.** Campaign 3 compares "our
cache and memory latencies against published Volta measurements". The
instruction latencies were set from those measurements (FFMA 4, HFMA2 6;
H2), so they cannot be compared with them. Name the quantities that our
design produces and Volta's paper measures (cache latencies in cycles,
what added warps hide) before running.

## 2026-11-17 — Recommended order

1. Fix M1 and M2 (the base the GPU's baseline and lanes stand on).
2. P1: measure and reduce the cost of clocked compact parts; set the
   block rule.
3. Stage 7a (instruction set with P2's decisions, P4 and P6 settled),
   then 7b and 7c with P3's two checks.
4. M4 with P5: the copy engine and the numbered-request protocol are the
   same work, done once on the accelerator and reused by the GPU.
5. Stage 8 onward as planned, M3 before stage 11.

P1's estimate, P4's claim about one binary and the Volta register-file
figure are this session's reasoning or memory, not measurements or
reread sources.
