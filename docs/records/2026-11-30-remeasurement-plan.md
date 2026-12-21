# Remeasurement after the changes since the experiments

Started: 2026-11-30. Status: open. Code state: `alpha` at `61e4006` (the
owner-reading-review record has uncommitted changes that are not part of
this work).

## Summary

The owner asked (2026-11-30) to remeasure and rerun the experiments that
later work may have affected, with a plan first; Part III stage 13 comes
after. This record holds the plan. **Nothing has been run.** Next: the
owner's agreement, then step 0.

## 2026-11-30 — What may be stale

Found by reading the published pages, records, `git log` and old campaign
outputs. "May be affected" means code under the measurement changed after
it was taken; whether a number moved is not known until rerun.

| Published | Measured | Changed since | State |
| --- | --- | --- | --- |
| § 4.8 core comparison (FF panel, long branches, predictor sizes, compiled programs) | 2026-10-14, `448e4e3` | RV32I five-stage blueprint and memory request, shared parts (component replacement), engine; clocks moved from 166 / 80 / 100 to 142 / 68 / 80 (`unit`) | Cycles may be affected; times already use current clocks |
| § 4.8 full Embench (19 workloads × 7 targets) | 2026-09-27 | Everything since | Published as a projection, never measured on current source |
| § 4.8 memory systems; § 3.8 caches | about 2026-10-17 to 20 (clocks 4,104 / 2,858 ps, still the current ones) | Component replacement (10-22) and later | May be affected |
| § 5.7 short games, memory comparison, clock table | 2026-11-13 | Core requesters (`2785081`, `878f649`), engine | May be affected |
| § 6.6 accelerator campaign | 2026-11-17 | Shared compiled-part code, engine | Expected unchanged; check first |
| § 7.9 cost table | 2026-11-15, tensor rows 2026-11-17 | `FloatLogic` (12 lines) | Expected unchanged; check first (45 s) |
| § 7.9 accuracy and numerics (host references) | 2026-11-13 | none known in `fp` since 2026-11-20 | Check first (cheap) |
| § 7.9 floats on the CPU, RV32IMF rows | 2026-11-13 to 16 | The float load-use stall (2026-11-17, `FloatLoadUseHazard`) | Affected in principle; the record says "not rerun" |
| § 8.3 to 8.6 cycle tables | 2026-11-21 to 24 | Stage 11's tensor and local-memory changes | Compare the tests' printed cycles with the pages |

Also stale, in `STATUS.md` "Open items": the 18-case timed-memory panel
(§ 4.8 no longer publishes it), the "period 98 against 100" note (the page
now gives 80), and suite counts from `448e4e3`.

## 2026-11-30 — Plan (proposed)

Rules for every step: one Release build from one committed revision, its
hash recorded with every result; one heavy job at a time, capped below free
memory; results compared cycle for cycle with the published ones before any
page changes; setups unchanged (no tuning after seeing results).

**0. Check the base (half a day).** Release build; disk check (`/` had
4.9 GB free; `build-milestone` alone holds 25 GB and is not to be deleted
without the owner). Full native suite, then the browser checks. Neither has
run since the GPU work. Tests known not to fit this host
(`SettlingBoundTest`, `TensorCore4ScenarioTest`,
`PartDelayTablesCompleteTest`) are listed as not run. The clock tests
(`RV32IProfileSweepTest`, `ComputerSystemTimingTest`,
`AcceleratorMachineTimingTest`) decide whether any certified period moved.

**1. Cheap checks (under an hour).** `float_experiment --cost`,
`--numerics` and the accuracy run against § 7.9; a few short cases of each
campaign below, compared exactly; one host-speed probe each for a behavioral
RV32I core and the RV32IM and RV32IMF machines.

**2. Full reruns, cheapest first.**

| Order | Campaign | Tool | Host time (from the old runs) |
| --- | --- | --- | --- |
| 2a | § 4.8 FF core panel, long branches, predictor sizes, compiled programs | `rv32i_experiment` via `tools/benchmarks/run.py` | about 1.5 h for the non-Embench panel |
| 2b | § 3.8 and § 4.8 memory systems | `tools/rv32i-performance/cache_policy_campaign.py` and the topology runs | not recorded |
| 2c | § 5.7 | `tools/system/run-experiments.py`, `machine-clocks.py` | a few hours |
| 2d | § 7.9 RV32IMF programs (`fdivsqrt`, `fmlp`, `fmatmul`) | `float_experiment --program … --core hard` | about 14 h at the old speed |
| 2e | § 6.6, only if step 1 finds a difference | `tools/accelerator/run-campaign.py` | about 22 h |
| 2f | § 4.8 full Embench | `tools/benchmarks/run-full-embench-background.py` | about 100 h for one pass at the old speed (209 h with the verification pass) |

The RV32IM software-float rows of § 7.9 are rerun only if step 1 finds a
difference (the fix is in the RV32IMF decode stage alone).

**3. Publish.** Update the tables and figures (`plot-current-results.py`
pins the old source and binary hashes and periods), the pages, `STATUS.md`
(including the stale open items above), `CHANGELOG.md` and this record;
strict site build. Then stage 13.

**Not in this plan:** experiment campaign 3 (a new measurement, not a
rerun); re-recording the long games (recordings, about 36 h); the
simulation-speed figures in design records (host speed is not a published
result).

**Owner decision:** full Embench (2f). Proposed: decide after step 1's
speed probe; run it if one pass takes under about two days, otherwise keep
the labelled projection.

## 2026-11-30 — Order changed: campaign 3 first

The owner (2026-11-30): "work on campaign 3 fully first". This replaces the
order above. [Campaign 3](2026-11-30-campaign-3.md) runs first, then what
this plan still needs, then stage 13. Campaign 3's base checks are step 0
here, and its fresh CPU and accelerator runs may cover parts of 2d and 2e;
what remains is decided after it.

## 2026-12-01 — What campaign 3 already settled

Campaign 3 ([record](2026-11-30-campaign-3.md)) reran, on its build of
2026-11-30 (`61e4006` plus the campaign's uncommitted changes, binaries
frozen in `build/campaign3/bin/`), these published runs; each gave the
published cycles exactly:

- § 6.6: `matmul-cpu-sram` 3,228,143 (sections 73,721 / 555,762 /
  2,221,723), `matmul-n16-sram` 671,537, `mlp-cpu-sram` 1,638,908,
  `mlp-n16-sram` 247,427.
- § 7.9 floats on the CPU, RV32IMF: `fmatmul` 3,890,870, `fmlp` 2,044,720.
  The float load-use stall added on 2026-11-17 did not change them.

So step 2d is done (the RV32IMF `fdivsqrt` row aside), and step 2e's spot
check finds § 6.6 unchanged on these four runs; the other 16 runs of § 6.6
were not rerun.
