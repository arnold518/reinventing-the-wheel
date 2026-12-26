# § 4.2.7. Experiments and Reproducibility

[Benchmark reference](index.md) · [Execution contract](execution.md) · [Verification](verification/index.md)

## Experiments and cases

An **experiment** is a question and a list of **cases**; a case is one run of one program with fixed arguments. Each experiment is one file, `experiments/NAME/experiment.json`, and `tools/experiments/run.py` runs them all in the same way.

| Experiment | Question | Cases |
| --- | --- | ---: |
| `4.8-cores` | Which core runs programs fastest? The fixed programs, every generated family, controlled branch and dependency patterns and small compiled programs, on seven targets, three timing profiles and two fidelities; also the cores' clocks | 2,853 |
| `4.8-embench` | The 19 full Embench programs on the seven targets, compact cores | 133 |
| `4.8-memory-systems` | Shared memory, caches and cache behaviors | 136 |
| `4.2-reduced-embench` | Do the compact and the structural cores agree on [three whole compiled programs](compiled/middle-equivalence.md)? | 18 |

The seven targets are single-cycle, baseline, and advanced with each of five predictor policies: seven configurations, not seven different cores.

## Running

```sh
python3 tools/experiments/run.py list 4.8-cores          # every case, with its arguments
python3 tools/experiments/run.py run 4.8-cores --only '^fixed/program-0[1-3]/'
python3 tools/experiments/run.py status 4.8-cores
python3 tools/experiments/run.py resume 4.8-cores        # what is left of the newest run
python3 tools/experiments/run.py compare 4.8-cores       # against the committed results
python3 tools/experiments/run.py publish 4.8-cores       # into experiments/4.8-cores/results.jsonl
```

One case is one command, so it can also be run alone:

```sh
~/build/reinventing-the-wheel/release/circuitsim measure rv32i --core advanced \
  --policy two-bit --entries 16 --workload scan --iterations 16 --size 16 --seed 1 --period auto
```

Cases run in parallel, the longest first, within `--jobs` and the free memory. Simulated cycles do not depend on the host's load. Every case starts a fresh machine with a cold predictor. External ELFs are built explicitly beforehand; follow [the ELF contract and build notes](compiled/index.md).

## What a passing case has shown

- The program exited normally and printed its result.
- The result meets the experiment's `expect`: the run completed, every retired instruction and the final memory agreed with the instruction oracle, and no flip-flop saw a setup violation.
- `agree` compares cases that differ only in fidelity: the compact and the structural core must report equal cycles, instruction counts, observation counters and final state. This is **not** the per-cycle comparison in [RV32IDifferentialTest](verification/equivalence.md).

`publish` refuses a run in which a case is missing, has failed, or disagrees.

## Recorded results

| File | Contents |
| --- | --- |
| `experiments/NAME/results.jsonl` (in Git) | One record per case: its fields and arguments, the result, the source revision, the program's SHA-256, the date and the host time |
| `runs/NAME/DATE-REVISION/run.json` | Revision, changed files, program hashes, host, and every case |
| `runs/NAME/DATE-REVISION/bin/` | Copies of the programs that were run; a changed program is refused |
| `runs/NAME/DATE-REVISION/cases/CASE/` | `result.json`, written only when the case has finished, and `log.txt` |

## Interpreting results

Compare the same image, input, measurement window, memory configuration, and startup contract. Use cycles/CPI for scheduling and modeled ticks for clock-adjusted simulated execution; use host seconds/events/RSS for simulator cost only. Observation counters overlap and cannot be added as a CPI breakdown. An explicit common `--period` is a scheduling experiment, not a certified hardware-speed claim.

The measured values, clocks and conclusions are in [§ 4.8](../experiments.md).

## Source and tests

- `tools/experiments/run.py`: the runner; `experiments/`: definitions and results.
- `src/cli/MeasureRV32I.cpp`: `circuitsim measure rv32i`, one run.
- `ExperimentRunnerTest`: failure, resuming, agreement, publishing and comparison on a made-up experiment, and the form of every real definition.
- `RV32IBenchmarkCLITest`: the options and results of single runs.
