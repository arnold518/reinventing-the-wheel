# Middle-Scale Compiled Equivalence

[Compiled workload catalogue](index.md) · [Campaigns](../campaigns.md) · [Fidelity equivalence](../verification/equivalence.md)

## Purpose

Run real compiled algorithms completely in both structural-reference and behavioral cores, between the tiny 64-instruction C fixture and multi-million-instruction full Embench runs. These are **reduced-work equivalence workloads, not full Embench results**. They do not replace the full suite or its timing data.

## Setup

| Property | Contract |
| --- | --- |
| Suite | `embench-middle-v1`, defined in `tools/rv32i-benchmarks/embench-middle.json` |
| Upstream | Embench 1.0, commit `0466a18e4f6b47e19598d7c6ba72916d54b68f65` |
| Compiler | Pinned xPack GCC 12.4.0-2, GCC 12.4.0, `rv32i/ilp32`, `-O2`; newlib/libm/libgcc as needed |
| Work | One complete upstream kernel invocation; original input data and verifier |
| Warmup | No in-program warmup; default campaign has no host warmup |
| Memory/startup | Existing 256 KiB ELF contract, 16 KiB stack, zero-wait FF endpoints |
| Completion | Retired `tohost=1` verdict store after the original verifier succeeds |
| Default targets | Single-cycle, baseline, advanced/two-bit with 16 predictor entries: three targets, not seven |

The three ELF names are distinct from the full suite. For example, the common run record identifies CRC32 as `elf/embench-middle-crc32.elf`, not `elf/crc32.elf`.

| Source | Complete work retained | ELF | Executed instructions[^preflight] |
| --- | --- | --- | ---: |
| `crc32` | CRC over 1,024 deterministic pseudo-random bytes, including generator initialization | `embench-middle-crc32.elf` | 35,907 |
| `nettle-sha256` | SHA-256 initialization, message processing, digest generation and comparison | `embench-middle-nettle-sha256.elf` | 8,767 |
| `sglib-combined` | Array quicksort, linked-list sorting, hash table, queue, heap and red-black tree operations | `embench-middle-sglib-combined.elf` | 105,470 |

[^preflight]: Instruction-reference preflight counts for this pinned build, including startup and verification. They are not structural run results or simulated cycle counts.

## Implementation

`tools/rv32i-benchmarks/embench/middle.c` includes the selected, unchanged upstream C translation unit. This gives the wrapper access to its private `benchmark_body` without copying or patching the algorithm. It replaces only the full-suite entry point:

```cpp
int main(void) {
    initialise_board();
    initialise_benchmark();
    start_trigger();
    int result = benchmark_body(1);
    stop_trigger();
    return verify_benchmark(result) != 1;
}
```

The full port instead performs one warmup and calls the upstream `benchmark()`, which applies its local repetition factor. The middle wrapper skips warmup entirely and fixes the repetition count to one; it does not shrink the input, stop at an execution prefix, supply a precomputed output, or accept a missing verifier. The ordinary startup code still publishes the verdict.

The native workload loader and CPU implementation are unchanged. These images enter through the existing ELF path, use the same core profiles and emit the same `benchmark_run` schema as other processor workloads. No second simulator or special middle-suite execution engine is involved.

The middle build saves intermediates with deterministic object names. This removes random temporary names from ELF symbol metadata, permitting byte-identical ELF rebuilds without stripping useful symbols. The full-profile build flags remain unchanged.

## Expected result

| Source | Original verifier retained |
| --- | --- |
| `crc32` | Returned CRC value modulo 32,768 is 11,433 |
| `nettle-sha256` | All 32 digest bytes equal the upstream expected digest |
| `sglib-combined` | Result is 15,050; sorted array, list order, hash-table membership and heap-integrity checks pass |

Each checked structural and behavioral run independently checks architectural state against the instruction oracle and checks the complete final data-memory image. Their aggregate signatures must then agree: cycles, instruction accounting, observation counters, workload fingerprint and final-state fingerprint. Different core designs must agree on architectural results, not cycle counts.

This is complete-program aggregate equivalence, **not a cycle-by-cycle wire-trace comparison or a formal proof**. The structural reference expands the CPU datapath but keeps the existing compact register/storage abstractions. The short differential suite remains responsible for settled cycle-trace checks.

The [current result coverage](../../experiments.md#completed-campaign-coverage)
separates the checked-in ELF fixtures from the projected full Embench suite.
This reduced-work middle suite has not been rerun on the current source, so
§ 4.8 does not present its older measurements as current results.

## Measurement and running

Build the three programs explicitly from the pinned source checkout and verified multilib compiler; neither ordinary tests nor the experiment download or compile anything.

```sh
python3 tools/rv32i-benchmarks/build-embench-multilib.py --profile middle \
  --compiler ~/build/reinventing-the-wheel/toolchains/xpack-riscv-none-elf-gcc-12.4.0-2/bin/riscv-none-elf-gcc \
  --output runs/rv32i-embench-middle/artifacts

python3 tools/experiments/run.py run 4.2-reduced-embench
```

The experiment has **three programs × three targets × two fidelities = 18 cases**. Each checks every instruction and the final memory against the oracle, at the clock certified for a binary startup, with limits of 500,000 cycles and 20 billion events. Then the two fidelities of each program and target must agree (`agree` in the definition). A structural case can take hours.

## Source and tests

- `tools/rv32i-benchmarks/embench-middle.json`: exact suite inventory and scaling contract.
- `tools/rv32i-benchmarks/embench/middle.c`: reduced-work entry point; unchanged upstream sources remain under `runs/`.
- `tools/rv32i-benchmarks/build-embench-multilib.py`: serial, pinned full/middle builds and provenance.
- `experiments/4.2-reduced-embench/experiment.json`: the cases and what must agree.
- `tests/checks/ExperimentRunnerTest.py`: the runner and every definition.

```sh
python3 tests/checks/RV32IMiddleBenchmarkTest.py --build-dir ~/build/reinventing-the-wheel/release \
  --artifacts runs/rv32i-embench-middle/artifacts
```

Without `--artifacts`, `RV32IMiddleBenchmarkTest` runs the bounded configuration tests and explicitly skips the real-ELF preflight. Full structural comparisons are an explicit campaign, not a hidden addition to every CTest run.
