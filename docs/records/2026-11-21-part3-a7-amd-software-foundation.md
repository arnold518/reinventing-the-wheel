# Part III stage A7: the AMD GPU's software foundation

Started: 2026-11-21. Status: closed (2026-11-21; not started, plan reverted). Code state: `alpha` at `5745fb7`.

## Summary

Closed the day it opened: the owner returned to the NVIDIA-only plan
(roadmap, 2026-11-21, "back to NVIDIA only"). No A7 work was done beyond
the checks below and obtaining AMD's manual, whose content was not used.

## 2026-11-21 — Starting point

- `clang-18` compiles HIP-style kernels for `gfx908` with no AMD software
  (`-x hip --offload-arch=gfx908 -nogpulib -nogpuinc --cuda-device-only`),
  including `v_mfma_f32_16x16x16f16` with its matrix-result registers.
- The kernel list (`tools/gpu/kernels`) compiles for `gfx906` with an AMD
  header in eight of ten files (the stage 7 record, 2026-11-21); the
  warp-operation and tensor-core kernels need AMD versions.
- The NVIDIA stage-7a code (`include/gpu`) stays; its launch, memory and
  test structure may be reused, its instruction meanings are NVIDIA's.

## 2026-11-21 — The manual's terms; closed

AMD's "AMD Instinct MI100 Instruction Set Architecture Reference Guide"
(14 December 2020, 275 pages) was downloaded to the session scratchpad
(not the repository). It opens with a specification agreement: review only
as a reference for designing a product that interfaces with an AMD product,
or to give AMD feedback; no duplication of any part; export-control terms;
access counts as agreement. Only the title, table of contents and the
agreement were read. Openly licensed alternatives (LLVM's AMD backend,
Apache 2.0; gem5's AMD GPU model, BSD) were named but not checked.

The owner then asked whether the AMD route is meaningfully simpler; it is
not on the whole (the roadmap's section of this date), and the owner
returned to NVIDIA only. This record is closed.
