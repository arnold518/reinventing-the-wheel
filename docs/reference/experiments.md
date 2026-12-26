# Experiments

An **experiment** is a question and a list of **cases**; a case is one run of
one program with fixed arguments. `tools/experiments/run.py` runs them all and
keeps every result in the same form. Runs that only check
(tests and visualizer scenarios) are defined in [`cases/`](cases.md).

```sh
python3 tools/experiments/run.py list                    # every experiment
python3 tools/experiments/run.py list 6.6-matrix-unit    # its cases
python3 tools/experiments/run.py run 6.6-matrix-unit     # a new run (or: all)
python3 tools/experiments/run.py status
python3 tools/experiments/run.py resume 6.6-matrix-unit  # what is left of the newest run
python3 tools/experiments/run.py compare 6.6-matrix-unit # against the committed results
python3 tools/experiments/run.py publish 6.6-matrix-unit # into experiments/ and the page
python3 tools/experiments/run.py tables                  # fill the pages again
```

## Where things are

| Place | Content | In Git |
| --- | --- | --- |
| `experiments/NAME/experiment.json` | The question, the page and the cases | yes |
| `experiments/NAME/results.jsonl` | One record per case, from one complete run | yes |
| `experiments/NAME/tables.py` | How the records become the tables of the site pages | yes |
| `runs/NAME/DATE-REVISION/run.json` | Revision, changed files, program hashes, host, all cases | no |
| `runs/NAME/DATE-REVISION/bin/` | Copies of the programs that were run | no |
| `runs/NAME/DATE-REVISION/cases/CASE/` | `result.json` (the record), `log.txt`, and `save.bin` while a long case is stopped | no |

Programs come from the `release` build. Commit and build before starting a run,
so that `revision` names the code that was measured.

## The definition

| Key | Meaning |
| --- | --- |
| `question`, `page`, `notes` | What is asked, and where the answer is published |
| `sets` | Named lists of values for `for` |
| `cases[].name` | The case name; `{field}` is replaced |
| `cases[].program`, `args`, `env` | What runs. An argument that is one `{field}` holding a list adds all its items |
| `cases[].for` | Every combination of these values makes a case. A value is a scalar, or an object giving several fields; a string names a set |
| `cases[].fields` | Fields that are the same in the whole group |
| `cases[].output` | `json` (default), `json-lines`, or `text` |
| `cases[].expect` | Values the result must have, by path (`safe_clock.status`) |
| `cases[].seconds`, `memory_mb` | Estimates for scheduling, not limits |
| `cases[].saves` | `true`, or the field values of the cases for which it holds: the program takes `--save FILE` and continues from that file |
| `agree` | `across`: a field; `on`: result paths. Cases that differ only in that field must report equal values |
| `drop` | Result keys too large to keep |

## The record

`experiment`, `case`, `fields`, `program`, `args`, `env`, `status` (`passed` or
`failed`), `problems`, `result` (what the program reported), `revision`,
`program_sha256`, `date` and `wall_seconds`.

A case passes when its program exits with 0, prints the promised output and
meets `expect`. The programs do the real checking: each run is compared with
its instruction oracle, reference simulator or host result.

- A record is written to a temporary file and renamed, so a stopped run never
  looks finished. `resume` keeps finished cases and refuses changed programs.
- Ctrl-C or SIGTERM stops a run. A case with `saves` writes its machine every
  five minutes and once more when it is stopped ([machine state saves](machine-state-saves.md)),
  and `resume` continues it there with the same cycles, events and outputs.
  Other cases start again from their beginning. `wall_seconds` counts the last
  part only; the program's own `run_seconds` counts all parts.
- Cases run in parallel, longest first, within `--jobs` and the free memory.
  Simulated cycles do not depend on host load; host seconds do, so do not
  publish them as a speed measurement.
- `compare` ignores host times and memory use; every other value must be equal.
- `publish` refuses a run with a missing or failed case, or cases that must agree
  and do not, and then fills the pages.

## Tables on the pages

`<!-- results: NAME/TABLE -->` and `<!-- /results -->` on any site page enclose
a table made from the committed results; never edit between them.
`experiments/NAME/tables.py` holds `TABLES`, a function per table that gets the
records by case name and returns Markdown (`experiments/markdown.py` has the
shared helpers), and optionally `check(records)`, which returns what is wrong
across cases (for example outputs that differ between two machines); `publish`
refuses a run with such problems. `ExperimentRunnerTest` checks that every
marker has its table and that the pages show the committed results.

The four figures of § 4.8 are drawn from the committed results by
`uv run --with matplotlib==3.10.3 tools/rv32i-performance/plot-results.py`.
