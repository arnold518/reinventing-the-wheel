# Cases

A **case** is one run that checks itself: a component against its expected
rows, a program against its instruction oracle, or a check of the
infrastructure. The same case is a CTest test, a scenario of the visualizer
and an entry of the Python and WebAssembly bindings. An
[experiment](experiments.md) is a question with its own list of runs.

`cases/*.json` is the only list of cases, one file per area. C++ says only how
to build each one.

```json
{"name": "NOTGateTest", "kind": "truth-table",
 "contracts": ["logic.not"],
 "labels": ["contract"],
 "menu": {"group": "logic", "title": "NOT Gate", "order": 0, "fidelity": "gate"}}
```

| Field | Meaning |
| --- | --- |
| `name` | The test's name in CTest, `circuitsim check` and the visualizer |
| `test` | The logical test it belongs to, when that is another case (a recorded scenario of `FloatAdderTest`, one program of a set) |
| `workload` | The scenario or program within the logical test |
| `kind` | `truth-table`, `sequential`, `memory`, `program`, `semantic`, `integration` or `infrastructure`; also a label |
| `contracts` | The component contracts the case checks. Every contract in the catalog needs exactly one logical test |
| `labels` | More CTest labels. `simulation` and the kind are added |
| `timeout` | CTest's limit in seconds, when the default is too short |
| `menu` | Its place in the visualizer: `group`, `title`, `order`, `fidelity` (the profile it opens in), and optionally `aliases` (URL names), `root`, `programNumber`, `hidden`. No `menu`: it runs, but is not offered |
| `visible` | Offered without its own menu row: the RV32I programs, whose titles are in `menu.json` |
| `for` | Every combination of these values makes a case; `{field}` is replaced in `name`, `workload` and `labels`, as in experiments |
| `ctest` | `false` when another test runs it (`GameReplayScenarioTest` needs a save) |

`cases/menu.json` holds the menu groups, in their order, and the titles of the
22 RV32I programs.

## What is made from it

`tools/cases.py` reads the definitions:

| Command | Output | When |
| --- | --- | --- |
| `cpp` | `generated/CaseDefinitions.inc`, compiled into the registry | the build |
| `ctest` | `tests/Cases.cmake`, the CTest entries | CMake's configure step (a changed definition configures again) |
| `menu` | `visualizer-v2/static/scenarios.json`, committed because the site reads it | by hand, after changing a `menu` |
| `list [REGEX]` | names, areas and labels | |

## The C++ side

- `src/cases/CaseRegistry.cpp` and the files it calls pair each name with a
  function that builds the case (`CaseFactory`). They repeat nothing else.
- `tests/cpp/suite` adds the cases that need no circuit on screen (contract
  sweeps, reference models). Only check programs link them (`useTestSuite()`),
  so the visualizer and WebAssembly builds stay smaller.
- A factory without a definition stops the program at start.
  `CaseDefinitionsTest` finds a definition without a factory, a wrong
  visibility and a stale `scenarios.json`.
- `BuiltinComponentCatalogInventoryTest` checks that every contract has one
  logical test, and that the contract tests named in a component's
  registration list that contract here.

## Layers

`core` (simulator, components, reference models) < `cases` (workloads,
drivers, scenarios, the visualizer session) < `suite` and `src/cli`. They are
the libraries `circuit_core`, `circuit_cases` and `circuit_tests`; `LayerTest`
rejects an include that points upwards.

| Folder | Content |
| --- | --- |
| `harness/` | Drivers and checkers that run a circuit: component test model, sweeps, lockstep, experiment runner |
| `workloads/` | Programs and their expected results |
| `runtime/` | Guest programs for the computer system, the accelerator and the GPU |
| `cases/` | The scenarios and the registry |
| `cli/` | `circuitsim`: `list`, `check CASE` and `measure WHAT` |
