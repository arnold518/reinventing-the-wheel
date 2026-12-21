# Campaign 3 review: three corrections to § 8.8

Started: 2026-12-03. Status: closed (2026-12-03). Code state: `alpha` at
`78cdb70` plus the uncommitted campaign 3 changes. Follows the closed
[campaign 3 record](2026-11-30-campaign-3.md), whose text stays as it was.

## Summary

The owner asked for a review of campaign 3's results in plain words. The
review found three faults on site § 8.8, all now fixed:

1. The per-cycle claim "5–7 times the CPU's work" held for the matrix
   multiplies (5.7–6.7×) but not the MLP (4.0× against the integer CPU,
   4.9× against the float CPU). The page now gives both ranges. The closed
   campaign record's summary repeats the old "5–7×"; this record replaces it.
2. The shared-memory latency (22.1 cycles) included two address
   instructions per load (`SHF.L` and `IADD3`, 4-cycle stalls each) that the
   global-memory chases do not have. `chase_shared` now stores
   shared-memory addresses and loads through them: 11.9 cycles per load,
   the same as an L1 hit (12.0). Against Volta's 19: 0.63, not 1.16.
3. The clock table named the SM as the GPU's slowest unit. It is, in `unit`
   ticks (170 against the crossbar's 166), but in `embedded` picoseconds the
   crossbar sets the period (10,062 ps against the SM's 9,890). The table
   and the text now say both.

## 2026-12-03 — Checks of the numbers

Every ratio on the page was recomputed from its table. Besides the three
faults, all held: GPU cycles per multiply-add 5.93–6.22 (matrix) and 7.99
(MLP); float CPU 39.1–40.1; integer CPU 32.2–36.0; time ratios 1.70–2.45×
and 11.9–92.8×; latency hiding (`collatz_steps` +10 % with 8 warps, +52 %
with 1; `conv3x3_relu` 21–36 % fewer cycles from 1 to 8 warps; the 16-tag
floor of about 3,600 cycles for `saxpy`); SM speedups 3.65×, 2.13×, 3.97×;
tensor speedups 5.8×, 2.8×, 8.1×, 4.1× and 10.9–13.1× fewer warp
instructions.

## 2026-12-03 — The shared-memory chase

The translated loop of the old `chase_shared` (`p = s[p]`) was, per load:

```
SHF.L.U32 R2, R2, 0x2, RZ    ; stall 4
IADD3 R2, R5, R2, RZ         ; stall 4
LDS R2, [R2]
```

`chase` (global memory) is one `LD` per load. The new kernel converts the
element numbers into shared-memory addresses before the timed loop and
loads through an address-space-3 pointer, so the loop is eight `LDS` in a
row. clang's own casts of `s` keep its generic address (they emit
`cvta.shared`), so the shared address comes from one inline
`cvta.to.shared.u32`. The kernel therefore has no host build, like `chase`;
`GpuKernelListTest` checks it against the interpreter on both binaries
(`nullptr` host). The result stored is still the element number reached.

PTX regenerated with the campaign's clang command
(`tests/fixtures/gpu/pointer_chase.ptx`).

Run through `run-campaign3.py run --only chase-shared --build build-accel`
(revision `78cdb70` plus changes, binary SHA-256 `ca615985…`): cycles
13,480 (32 turns) and 16,536 (64 turns), 11.94 cycles per load, no setup
violations. The old result is kept beside it as
`build/campaign3/chase-shared.json.2026-11-30-index-form` (13,436 and
19,084; 22.06 per load). The other 80 runs are unchanged;
`table --write` left every generated table on the page as it was.

## 2026-12-03 — Verification

- `GpuKernelListTest`: passed.
- `DocumentationStyleTest` and the strict MkDocs build: see the changelog
  entry of 2026-12-03.
