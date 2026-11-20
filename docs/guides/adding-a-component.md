# Adding a component

This is the current path for a component that can appear in a circuit, a
recorded test scenario, and the public site. Start with the structural design;
add a behavioral form when scale or visual clarity calls for one. A public
contract may have one structural implementation and at most one behavioral
implementation. The [fidelity reference](../reference/unified-component-profiles.md)
explains profile selection; the
[timing reference](../reference/circuit-timing-analyzer.md) explains the delay
model. The [older complete workflow](../archive/complete-circuit-workflow.md)
describes a retired API.
For finding and running existing coverage, read [running tests and scenarios](tests-and-scenarios.md).

For a small example, trace `RippleCarryAdder<W>` from
`include/modules/composite/RippleCarryAdder.hpp`, its family/registration in
`src/modules/composite/WordDatapath.cpp` and its structural construction in
`src/modules/composite/RippleCarryAdder.cpp`. `WordALUTests.cpp` supplies
width-driven recorded scenarios; `WordFidelityTests.cpp` compares the compact
forms with the gates. Its public reference is
[`site-docs/alu/2.1.md`](../../site-docs/alu/2.1.md).

## 1. Decide the contract and lower-level design

Write down the component's stable contract before implementing it:

- Its catalog ID, public `TypeName`, purpose, pin names, directions and
  supported widths. Check neighboring families before choosing an ID. IDs are
  saved in profiles and layouts; replacing one requires migrating current
  callers, profiles and layouts. Retired IDs have no aliases.
  Memory contracts use `memory.<technology>.<what>.<width>`; state without an
  address uses `storage.*`.
- Settled outputs for normal and boundary inputs, including `X` and `Z` where
  applicable. For stateful parts, specify startup, reset, clock edge, enable,
  retention, and illegal or unknown controls. State any parameter limits and
  clock or request/response protocol.
- The gates, slices or smaller components that establish the behavior. If a
  complete gate-level design is impractical, implement and test a representative
  cell, word or slice before using a behavioral abstraction at scale. Keep a
  temporary functional oracle separate from the product implementation.

Choose the existing `include/modules/<area>/` and `src/modules/<area>/` that
own this contract. Use a primitive gate only for a true terminal primitive;
ordinary composites inherit `IOComponent`. A directly evaluated leaf inherits
`BasicComponent`. Fidelity is a catalog choice, not a C++ base class.

## 2. Build the structural component

Declare the public class in `include/modules/<area>/<Name>.hpp` and its
`circuit::families::<Name>` when it is a selectable family. Define the shared
pin initializer and family in `src/modules/<area>/<Name>.cpp`. The family owns
the public ID, display type, pin initializer and factories. Its structural
factory normally uses `circuit::structuralFactory<T>()` or
`Component::createWithContext<T>(context, name)`. A family with only a
structural form leaves its behavioral factory empty.

Implement `buildInternals(ComponentBuilder&)` using smaller components. Add
children through the builder; use `builder.add(families::Child, "CHILD")` when
the child is selectable by profile. A direct `addNewComponent<T>` is suitable
when that exact structural child is intentional. Use
`circuit::detail::StructuralWiring` from
`include/components/StructuralNetBuilder.hpp`: connect sources to sinks, then
call `finish()` to create deterministic nets. A component input cannot be
wired directly to its own output; use `Rewire` for a pass-through. Include
`ComponentBuilder.tpp` in the `.cpp`, not the public header.

For bit-level recipes, `circuit::structural::Logic`
(`include/components/StructuralLogic.hpp`) builds gates from bit vectors. It
adds a split or join Rewire only where gates need the bits. A one-bit split or
join, a repeated split of one source and a join of a complete split in order
return the existing pin. The underlying `StructuralNetBuilder` never splits a
join's output again (it reuses the join's bits), builds one Rewire for a join
of bits from several words, and `finish()` removes adapters that drive
nothing, so no split is wired straight into a join. A parent input that
reaches a parent output through `wire`, `drive` or `out` gets one zero-delay
`PASS_<output>` Rewire. Skipped adapters still use up their `SPLIT_n`/`JOIN_n`
numbers, so the other child names stay stable. The former full split/join
("Legacy") construction is retired. A new register device is a register table
(`deviceRegisterTable`) plus its core; see [§ 5.4](../../site-docs/system/5.4/index.md). A new adapter child needs a saved layout
placement; run `tools/check-static-layouts.py` for the affected scenarios.

Create components through `Component::create<T>()`,
`Component::createWithContext<T>()` or the builder. A plain
`std::make_shared<T>` bypasses pin and internal construction. Keep names and
wire identities stable when changing an existing component because saved
layouts and profile paths use them.

Build each part in its own statement. Builders number parts (`CONSTANT_WORD_n`,
`ANY_n`, `SPLIT_n`) and list them in creation order, and C++ leaves the order
of a call's arguments to the compiler: GCC (native) and Clang (WebAssembly)
differ. So `f(l.constantWord(3, 0), l.constantWord(3, 3))` gives the two
builds different names or part orders, and a layout saved natively no longer
fits the browser. Put each part-building argument in a named value first. In
existing code, keep the order the native build already uses (GCC usually builds the
last argument first; compare the native part list before and after) so saved
layouts stay valid. Braced lists (`l.land({a,
b})`) are evaluated left to right and are safe. `VisualizerScenarioWasmParityTest`
and the per-scenario WASM parity tests catch a difference.

Add new `.cpp` files, including scenario sources, to `CORE_LOGIC_SOURCES` in
the root `CMakeLists.txt`. Header-only templates need their concrete
instantiations or owning source wired into the build as appropriate.

## 3. Register the contract and make a structural scenario

Register the contract in
`src/components/selection/BuiltinComponentCatalog.cpp`, or in its existing
area-specific catalog (memory does this). Use `addStructural` for a fixed
composite and `addPrimitive` only for a terminal primitive. A two-fidelity
family uses `addSelectableFamily` where its parameters fit that helper;
parameterized families use explicit descriptors. A registered implementation
needs truthful verification evidence. The catalog checks pin schemas on
construction and rejects duplicate fidelities for one contract.

Write one logical component scenario in `include/tests/` and `src/tests/`:

- For a simple sequence of settled input/output rows, follow
  `TruthTableComponentTest` and its `TestRow` expectations.
- For clocked parts, multi-step transactions, parameter sets or named
  checkpoints, use `ComponentScenarioTest` with `ComponentTestSpec`,
  `ActionScenario` and `ScenarioAction`. Drive reset and preparation changes
  explicitly; record checkpoints after the relevant edge or transaction.

Give the scenario independent expected outputs. Check every public output at
useful checkpoints, normal and boundary values, selected `X`/`Z` cases,
reset/retention, invalid requests and parameter boundaries as relevant. A
settled checkpoint checks final values; add a focused timing test when an
exact transition time, setup, hold or intermediate pulse matters. The shared
`ComponentTestRunner` builds separate trees for available fidelities, checks
expectations, and compares their public output snapshots.

A few recorded rows are not enough for a word-wide or multi-width part. Add a
headless sweep with `FidelitySweep` (`include/tests/SettledSweep.hpp`) for
every supported width: directed boundary and carry/propagation patterns,
seeded random vectors and single X/Z inputs, against an independent integer
reference and between both forms. Check once that it can fail: introduce a
deliberate local fault that the recorded rows miss, confirm the sweep fails,
then revert it. Keep the sweep out of the scenario that a site marker names,
so the published table stays unchanged.

Add its `entry<...>` in `src/tests/TestRegistry.cpp` and its name in the
matching `SIMULATION_TESTS` list in `tests/CMakeLists.txt`, in the same order.
`TestRegistryCoverageTest` checks this CTest/registry pairing.
`BuiltinComponentCatalogInventoryTest` requires one logical test owner per
contract, registered evidence IDs and every production `TypeName` in its
expected inventory. Update that inventory for a new public type. A test used
only as lower-level or timing evidence is separate from that logical owner.

## 4. Add a behavioral form when justified

Keep the behavioral class private to `src/modules/<area>/`, usually named
`<Name>Behavioral`. It normally derives from `BasicComponent`, has the same
public `TypeName` and exact pin schema, and implements `evaluate()` without
building child gates. Publish results with `_updateOutputWire`. Reproduce the
structural four-state and state-transition rules, including unknown controls
and clock edges; a binary arithmetic shortcut alone does not establish that
contract. Let larger behavioral parts call the smaller part's shared
behavioral rule instead of copying it. The RV32I instruction oracle stays
independent for comparison.

Add the behavioral factory and catalog descriptor only after the structural
test or representative slice exists. Record the lower-level design, contract
test and equivalence or representative test in the descriptor's
`VerificationEvidence`; catalog `freeze()` requires them. Run the scenario in
both fidelities and add targeted equivalence cases for the states or values
that a single scenario cannot cover. State any restricted equivalence domain
in the contract and public page.

The constructor's scalar delay is only a fallback when there is no applicable
proven table. Do not choose that number as the new component's timing model.

## 5. Generate and validate behavioral delays

For a catalog-backed behavioral `BasicComponent`, the catalog looks up a
`PartDelays` table by implementation ID and parameters and attaches it with
`BasicComponent::setDelays`. `CircuitTimingAnalyzer::delays` derives the
table from the built structural form. It contains earliest and latest
input-to-output arcs, and, for clocked parts, clock-to-output launches and
setup requirements. Its earliest values matter to hold checks; its latest
values bound publication. A supported delay twin can time current values
from a flattened gate list within that table; the table remains the contract.
The simulator counts setup violations when a watched input changes too near
the edge. See `include/components/PartDelays.hpp` and
`src/components/selection/ComponentCatalog.cpp`.

After the new family and tests build, use the generator from the isolated
native build. Generate the **complete** checked-in table file with `--clocked`;
without that flag `--write` skips clocked candidates and would replace the
file with an incomplete one. Rebuild so the catalog compiles the new file,
then verify it:

```sh
cmake -S . -B build-cleanup -DCIRCUITSIM_DEPLOY_PYTHON=OFF
prlimit --as=4294967296 cmake --build build-cleanup -j1
build-cleanup/part_delay_tables --write src/components/selection/ProvenPartDelays.generated.inc --clocked
prlimit --as=4294967296 cmake --build build-cleanup -j1
build-cleanup/part_delay_tables --verify src/components/selection/ProvenPartDelays.generated.inc
build-cleanup/part_delay_tables --coverage
```

Inspect the generated diff and the coverage line for the new implementation.
`--check <contract-id>` is a shorter check of an already compiled, stored
default table. `--verify FILE` recomputes the whole generated file, including
parameter variants, and compares the separately generated no-gate-list
inventory. If gate-list availability changed, regenerate
`src/components/selection/NoGateList.generated.inc` with
`part_delay_tables --gate-lists FILE`, review it and rebuild. Never hand-edit
either generated file.

The generator handles known parameter variants explicitly in
`tools/timing/PartDelayTables.cpp`; add a variant there when construction or
timing really depends on it. `provenPartDelays()` accepts only matching
parameters. Large memory tables may be estimates extrapolated from proven
64- and 128-word circuits; label them as estimates. For loops or self-timed
primitives that ordinary path analysis cannot prove, establish an explicit
lower-level timing contract and tests before catalog use. An empty table or a
`--coverage` gap needs a documented reason and a suitable verification path.

Run a focused delay comparison for the contract without `--report`, which is
diagnostic only:

```sh
build-cleanup/tests/DelayRuleTest <contract-id>
build-cleanup/tests/SettlingBoundTest --verbose <contract-id>
```

The full `PartDelayTablesCompleteTest` and `DelayRuleTest` are slower release
checks. For clocked parts, also run the relevant safe-clock, setup/hold and
system tests; verify `setup_violations == 0` in the intended operating
configuration. A table and sampled delay comparison do not by themselves
prove a system clock or an untested memory parameter set.

## 6. Make the scenario available to frontends

The Python binding and WebAssembly visualizer construct scenarios through
`TestRegistry`; test classes do not need individual Python bindings. Add a
direct `bindCompositeModule<T>` in the relevant `src/bindings/*ModulesBinding.cpp`
group only if callers need to instantiate that C++ class directly from Python.
The private templates are in `ModuleBindingHelpers.hpp`; `ModulesBinding.cpp`
calls the bounded compilation groups in registration order.

For a visible scenario, add a stable alias, title, group and `fidelity` (the
profile it opens in) in `visualizer-v2/static/scenarios.json`. Choose the
profile that shows the part as it is meant to be read at a size the browser
plays well: `gate` for small parts built from gates; `logic` when compact
registers keep a stage or device readable; `visual` when memory, register or
device pictures carry the meaning; `compact` when the part's compact children
are the point. Compare part counts of the candidates
(`server.scenario_topology`) before choosing. Its saved layouts are keyed to that
profile, so fill them after choosing it. Check
`VisualizerScenarioCatalogTest` so the new registry entry is classified and
resolves by alias. When the topology or profile changes, generate and review
its saved layout using `visualizer-v2/recalculate_layouts.py`; preview with
`--dry-run` first when existing manual layouts could be affected. Add palette
styling only when the new type needs a distinct appearance. Browser or WASM
behavior outside the common scenario path gets a focused test under
`tests/web/` and an entry in `tests/web-tests.json`.

For a demonstration that wires several existing components, a registered
`SimulationTest` fixture can publish a timeline without adding a new product
contract. Keep `setupCircuit()` topology-only; put adaptive precomputed
transactions in `preparePrecomputedSimulation()` and invoke the same method
from its native `run()`. A page may embed this timeline, while generated
example tables still require declared `ComponentScenarioTest` actions.

## 7. Write the public component page

Put the page in the relevant chapter of `site-docs/`, link it from that
chapter's index and add it to `mkdocs.yml` navigation when the chapter uses
explicit entries. Document the implemented component, not a design plan.
Existing component pages use this order; follow the neighboring page's
numbering and heading level:

```markdown
# § <chapter>. <Component group>

| Component | Description | Structural | Behavioral |
| --- | --- | :---: | :---: |
| `<Name>` | <one-sentence purpose> | Yes | Yes |

## <number>. `<Name>`

### IO pins

| Pin | Direction | Width | Description |
| --- | --- | ---: | --- |
| `A` | Input | 32 | <meaning> |

### Behavior

<Settled outputs, state/handshake, reset and edge rules, and edge cases.>

#### C++ example

<One self-contained reference function or struct, written for the reader.>

#### Unknown inputs and timing

<X/Z scope, timing contract, clock assumptions and limitations.>

### Implementation

#### Structural implementation

<Children and signal path.>

#### Behavioral implementation

<Kind A, B or C below.>

### Examples

<!-- simulator-examples: <scenario-alias> <RegisteredTestName> -->

#### Embedded simulation

<Embed and open link using the same alias and the page's relative simulator path.>

### Tests

<Contract, equivalence, timing and integration tests, with their actual scope.>
```

**Formulas.** Write a formula (an equation or an expression in variables,
an exponent, a sum, a subscript) in LaTeX: `$…$` inline, `$$…$$` on its own
lines (MathJax through `pymdownx.arithmatex`). Pin names inside a formula
are `\mathrm{C\_IN}`; outside one they stay in code font. Plain numbers,
sizes and parameter values stay text ("a 4 × 4 tile", "P + 4 bits",
"K = 4", "16,384"); so do numbers in scientific notation inside tables
("2.7e-8"). Do not write `2^(k−1)`, `Σ_i`, `x₁` or `2⁻¹⁴` in prose or
tables; `DocumentationStyleTest` rejects them, but it cannot see a formula
written with plain letters, so read the page.

**C++ example.** Every component section has exactly one, under Behavior,
for the reader's understanding: it states the rule the part implements in
the plainest C++ that is still exact.

- Self-contained: standard headers only, never a project header and never a
  call into the project's own reference model; the reader should not need
  the repository to follow it.
- A function (combinational part) or a struct with an `edge()` or
  `step()` method (clocked part) named after the part with a `_ref` suffix;
  arguments and results named after the pins (`half_adder_ref(a, b)` gives
  `{Sum, Carry}`).
- Binary values only; the next subsection covers X and Z.
- One idea per line, normal formatting, short comments where a step is not
  obvious. A large unit may show its rule restricted (for example one
  rounding mode); say what is left out under the code.
- Close with the sentence that it describes settled outputs (or one clock
  edge) and is not a registered behavioral implementation.
- An example may build on the ones before it on its page, and on another
  page's examples named by `<!-- cpp-example-uses: PATH -->` (relative to
  the page), as a reader meets them: chapter 7's units build on § 7.2's
  blocks and § 7.3's rounding.
- `DocumentationStyleTest` compiles each page's examples together, in that
  order, with `-Wall -Wextra -Werror`. Where the part has an exported
  example table on the page, add a
  `<!-- cpp-example-rows: SCENARIO CALL -> OUTPUTS -->` comment after the
  code block (see that test) so every binary row is replayed through it.
  Both comments are removed from the rendered page.

**Behavioral implementation.** State which of three kinds the compact form
is ([behavioral implementations](behavioral-implementations.md) explains
each kind, its timing and which components use it), then give that kind's
content:

- **A. Compiled gate list** (`GateListPartBehavioral`, `GateListCompact`,
  and the private steps of `addGateListStep`): one sentence linking
  [§ 1.2 Compact parts](../../site-docs/basic/1.2.md#compact-parts), then a
  `<!-- compact-facts: CONTRACT[@KEY=VALUE,...] -->` marker. It renders the
  gate form's size and the slowest proven path from
  `tools/timing/part-facts.generated.json`; add the entry with
  `documentation_part_facts --write tools/timing/part-facts.generated.json
  CONTRACT` (one large part per run, under a memory cap). Add what the
  reader should notice: when profiles choose it, what stays visible.
- **B. Hand-written rule**: the state the class keeps, the rule it applies
  (a short excerpt or the shared function it calls, linked to the source),
  how it is proven equal to the gates (the equivalence test), and where it
  differs (X handling, glitches, sizes the gates do not reach).
- **C. No compact form of its own**: say so, and which children go compact
  and under which profile.

Match the IO table to the catalog pin schema, including widths and directions.
Explain any structural/behavioral difference in transient signals or supported
four-state domain. Use actual test expectations for examples: the
`simulator-examples` marker is replaced with verified scenario rows by
`tools/mkdocs_examples.py`. `tools/build-pages.sh` regenerates rows from the
WASM scenario before the strict MkDocs build, under the scenario's catalog
fidelity profile, so the table matches what the embedded simulator opens. Do not type or copy a second
example table by hand. Match the alias to `scenarios.json`, and use the exact
registered test name. Follow a neighboring page's simulator iframe/link
pattern and run its relevant documentation test if the chapter has one.

## 8. Verify the complete path

Build serially on this host. The default `build/` also holds experiment
evidence, so use the isolated directory above. First run the new scenario,
catalog inventory and registry checks; then the relevant timing and system
checks. For example:

```sh
build-cleanup/tests/SimulationTestRunner <RegisteredTestName>
ctest --test-dir build-cleanup -R 'BuiltinComponentCatalogInventoryTest|TestRegistryCoverageTest|VisualizerScenarioCatalogTest' --output-on-failure -j1
ctest --test-dir build-cleanup -j1 --output-on-failure
```

After a public page change, run a strict MkDocs build with current example
data. For a new marker or WASM-visible scenario, use `tools/build-pages.sh`
to regenerate and verify the WASM example bundle before claiming the site
works. Run `tools/run-web-tests.py` for browser or WASM changes. Check the
rendered page, its simulator link, pin table, generated rows and relevant
chapter documentation tests. Record which checks ran and their limits in the
topic record and changelog, as required by `AGENTS.md`.

### Parameter-dependent visual floorplans

A new component whose parameters change its internal layout can implement the
optional `ComponentLayoutView` capability. Return an empty variant to preserve
the default key, or a canonical configuration string for another layout.
Native/Python/WASM topology then uses `Type[config-variant]`. Those placements
are stored separately; the type's colors still apply. No pins or simulation
state belong in this observer. Preserve existing default keys and provide a
migration before renaming a persisted variant. Device queue/router/display
checks exercise this path in both viewer adapters.

### Intentional floorplans

Automatic layout keeps every child placed, not readable: a one-bit constant
can come out as large as a datapath. A part whose children have a natural
flow gets an intentional floorplan. Computer-system parts use
`visualizer-v2/device_layout.py`: `placements()` returns child positions for
the machine, a bus, the memory subsystem, the device roots, and small fixed
grids (`_PART_GRIDS`) such as the register port, FIFO and clocked counter;
each slot fits and centres its child. Keep the slots inside the parent's
content area (the static check flags `OUTSIDE`), then refill with
`recalculate_layouts.py --fill-missing <aliases> --reflow-types <types>`.
Give a group of a new family its own palette prefix ahead of any broader
prefix: the palette takes the first matching prefix, and a child drawn in its
parent's colour cannot be told apart.

### Optional register and device views

Register files implement `RegisterStateView` to expose their register image at
the selected recorded time. Topology carries `registerView`; the inspector
derives row count and word width from the returned image. A new width or
register count should not require another type-name check in the frontend.

Devices can implement `DeviceView` to advertise `deviceViewKind()` and, for
a display, `deviceSurfaceShape()` (width, height, byte stride and storage-word
bytes). Current kinds are `display`, `keyboard`, `queue`, `console`,
`timer`, `leds` and `bus`. A device contract whose compact form should show
its picture under the Visual preset is also listed in
`visualAbstractionKind` (`FidelityPresets.cpp`). This selects an existing observer; the implementation must also
retain that observer's pin/state contract in `DeviceInspector.cpp`. A new
kind needs a matching inspector and shared `device_view.js` renderer, with
native/WASM and recorded-rewind checks. Preserve four-state/known-bit data
and validate geometry before allocating a frame. Type-name fallbacks support
older modules and recordings; new implementations use the capability.

These views observe state. They do not advance the simulator or inject input.
See the public [basic parts](../../site-docs/basic/index.md)
and [computer system contracts](../reference/computer-system.md) for supported
widths, parameters and the fixed game-register ABI.

Behavioral IO compositions require explicit `BehavioralComposition` validation.
Reuse proven smaller models and structural control builders; reject ordinary
structural gate children in the compact composition. Keep public observer
boundaries, compare both fidelities in the contract tests and derive delays
for each compiled control model. A composed root does not invent a second
whole-device delay table. See the named-preset reference for the four device
compositions.
