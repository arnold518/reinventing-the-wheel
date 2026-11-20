# Behavioral implementations, explained

Written 2026-11-19 for `alpha` at `2785081` plus the uncommitted Part III
work. This guide explains the ways a component's compact (behavioral) form
is built, how the timing of such a form is set, how the project has chosen
between the ways, and which existing components use which. Everything here
was read from the source and the generated tables; measured numbers name
the record they come from. For the procedure of adding a component see
[Adding a component](adding-a-component.md) (§ 4, § 5 and § 7); for the
delay model in depth see [Delay model explained](delay-model-explained.md)
and [the timing reference](../reference/circuit-timing-analyzer.md).

Contents:

1. [What a behavioral form is](#1-what-a-behavioral-form-is)
2. [The three kinds](#2-the-three-kinds)
3. [Timing: the delay table and the timing twin](#3-timing-the-delay-table-and-the-timing-twin)
4. [Unknown bits: the semantic domain](#4-unknown-bits-the-semantic-domain)
5. [Saved state](#5-saved-state)
6. [What each kind costs](#6-what-each-kind-costs)
7. [How the choice has been made](#7-how-the-choice-has-been-made)
8. [Which component uses which](#8-which-component-uses-which)
9. [Where to look in the source](#9-where-to-look-in-the-source)

## 1. What a behavioral form is

A component family (`ComponentFamily`) is one public contract: an ID such as
`accelerator.requantize`, a pin schema, a structural factory and at most one
behavioral factory. The structural form is the source of truth: gates,
flip-flops and smaller families wired together. The behavioral form is a
faster stand-in with the same type name and the same pins; a build profile
chooses which one is built at each path
([profiles reference](../reference/unified-component-profiles.md)).

Compared with the structural form, every behavioral form:

- is one leaf part (`BasicComponent`) in the event queue instead of many,
  so its internal signals have no wires, no events and no history, and the
  visualizer shows it as one box;
- computes its outputs in one `evaluate()` call when an input changes;
- publishes them on delays proven on the structural form (§ 3), not on a
  number of its own;
- is proven equal to the structural form by tests, within a declared
  domain (§ 4).

What differs between behavioral forms is how `evaluate()` computes the
values. That is the "kind" of § 2.

## 2. The three kinds

[Adding a component § 7](adding-a-component.md) names three kinds; every
public component page states which one its compact form is.

### Kind A: compiled gate list

The behavioral part runs its own structural form's gates, compiled once
into a list. Nothing about the component's rules is written twice: the
gates are the only owner of the logic, and the values equal the gates' by
construction, including unknown (X) and floating (Z) bits.

There are three implementations of this kind:

- **`GateListPartBehavioral`** (`src/components/GateListPartBehavioral.cpp`,
  through `circuit::detail::createGateListPart`). It builds the family's
  structural form once per parameters and timing profile, with registers
  and state bits as their characterized cells (`referenceProfile()`),
  compiles it with `analysis::GateListModel`, and proves its delay table on
  the same gates when first built. `GateListModel` evaluates four-state
  gates and the characterized register and state-bit rules, and recomputes
  only the bits a change reaches. Parts with state are supported. Example,
  the MAC cell's family (`src/modules/accelerator/MatrixParts.cpp`):

  ```cpp
  const ComponentFamily MacCell{"accelerator.mac-cell", "MacCell", cellPins,
      [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
          return Component::createWithContext<accelerator::MacCell>(c, n); },      // structural
      [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
          return circuit::detail::createGateListPart(MacCell, n, c); }};          // behavioral
  ```

  Its `evaluate()` reads the input pins, calls `model_.step(values_)` and
  publishes each output. Three larger parts use `GateListModel` directly in
  their own class instead: the M unit (`MulDivBehavioral.cpp`), the cache
  controller (`Cache.cpp`) and the compact RV32IM core
  (`RV32IMCoreBehavioral.cpp`).
- **`GateListCompact`** (`src/components/selection/GateListCompact.cpp`).
  For a small combinational contract that has no behavioral form of its
  own, the catalog registers one automatically (`registerGateListCompacts`,
  list in `GateListCompacts.generated.inc`, 34 contracts). It takes its
  values from the timing twin's own walk over the gates (§ 3), so values
  and timing cost one walk. Only parts made of plain gates with no state
  qualify, and it is chosen only by an exact path (the visualizer's
  explorer, tests) or a parent's requirement, never by a general profile
  rule.
- **Block steps** (`addGateListStep`, prototype). Inside the float units,
  each named step (unpack, product, normalize, round …) becomes one
  gate-list part when the profile names the selector `float.step`. This
  keeps the unit's structure visible down to its steps while each step runs
  compiled. See [the simulation budget record](../records/2026-11-17-part3-simulation-budget.md),
  2026-11-17 sections.

### Kind B: hand-written rule

The behavioral part is C++ written for it. It keeps its own state and
applies a rule. Where a shared rule exists, it calls it instead of
restating it ("a behavioral rule has one owner", AGENTS.md). Two styles
exist.

**On host words.** The part converts known pins to integers, computes with
ordinary arithmetic and converts back. Example, the register
(`src/modules/storage/RegisterBehavioral.cpp`), which calls the shared
register rule:

```cpp
void RegisterBehavioral::evaluate(SimulationTime time, Simulator& simulator) {
    registerStep(stored_, previous_clock_, getInputValue("RST"), getInputValue("CLK"),
                 getInputValue("WE"), getInputPinDynamic("D")->getValueAsVector());
    _updateOutputWireDynamic(simulator, "Q", stored_, time);
}
```

Example, the plain requantizer (`MatrixParts.cpp`), whose rule is the
arithmetic itself:

```cpp
Word out{0, acc.known && scale.known && shift.known && (relu == LOW || relu == HIGH)};
if (out.known) {
    __int128 v = __int128(acc.value) * scale.value;
    if (shift.value) v += __int128(1) << (shift.value - 1);
    v >>= shift.value;
    v = v > 127 ? 127 : v < -128 ? -128 : v;
    if (relu == HIGH && v < 0) v = 0;
    out.value = int64_t(v);
}
```

Other shared rules called this way: `rv32i::alu_value::result` (the RV32I
ALU, single-cycle and baseline stages), `circuit::word::incrementWord`, the
float reference `fp::` (the GPU prototypes). The register file shows a
mixed case: a read with a fully known address indexes the registers
directly, and a read with unknown address bits walks the same mux tree as
the gates (`readWord` in `RegisterFileBehavioral.cpp`).

**Bit by bit.** The part computes each output bit with the gates' own
Boolean factoring on `LogicValue`s, so unknown and floating bits come out
as the gates give them, while still allocating no circuit objects. Example,
the chapter 2 value model (`include/modules/composite/WordALUValueModel.hpp`):

```cpp
// Settled-value abstraction of the existing Chapter 2 gate networks. Keep
// their Boolean factoring: algebraically equivalent binary expressions can
// differ for X/Z.
static Bit land(Bit a, Bit b) { return a == L || b == L ? L : a == H && b == H ? H : X; }
static Bit lor(Bit a, Bit b)  { return a == H || b == H ? H : a == L && b == L ? L : X; }
```

`WordBehavioral` and `ControlBehavioral` (`src/modules/composite/WordBehavioral.cpp`)
use it for every `word.*` unit, with the prefix or ripple carry network of
the adder they stand for (`Carry::Prefix`, `Carry::Ripple`).

### Kind C: no behavioral form of its own

The family has only a structural factory; its compact build is its own
structure with compact children. Example, the RV32F execute unit
(`src/modules/float/FloatExecuteUnit.cpp`):

```cpp
const ComponentFamily FloatExecuteUnit{"float.execute-unit.fp32", floating::FloatExecuteUnit::TypeName,
    floating::executePins,
    [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
        return Component::createWithContext<floating::FloatExecuteUnit>(c, n); }};   // no behavioral factory
```

Built compact, it is 388 parts (its float units as gate-list parts) instead
of 75,202 at gate level (budget record, 2026-11-17).

## 3. Timing: the delay table and the timing twin

How a behavioral part computes its values (§ 2) and when it publishes them
are separate. Timing comes from two pieces, both proven on the structural
form.

### The delay table (`PartDelays`)

`include/components/PartDelays.hpp`. Generated by `part_delay_tables` from
the structural form with `CircuitTimingAnalyzer::delays`, stored in
`src/components/selection/ProvenPartDelays.generated.inc` (1,116 entries;
the `.desktop` and `.embedded` files hold the other timing profiles), and attached by the catalog when it builds a
behavioral implementation (`ComponentCatalog::createChild`). Kind A parts
not in the stored file prove theirs when first built (`gateListDelays`,
`compiledProgram`). A table holds:

| Field | Meaning |
| --- | --- |
| `arcs` | for each input → output pair, the earliest and latest delay in ticks |
| `control`, `arcs_by_control` | other arcs while a control input holds a given binary value (for example one set per operation code) |
| `clock`, `launches` | for a clocked part, each output's earliest and latest change after the rising edge |
| `setup` | how long before the rising edge each sampled input must be quiet |
| `clock_outputs` | outputs that pass the clock on unchanged |
| `self_timed`, `clocked_interface` | the part changes outputs at times of its own; whether those stay inside it |
| `internal_period` | the longest register-to-register path inside the part, setup included |
| `fixed_inputs` | inputs held during the proof (usually `RST = 0`) |

Two stored examples. The plain requantizer (combinational):

```cpp
{"accelerator.requantize.behavioral", [] {
    PartDelays t;
    t.evidence = "proven on accelerator.requantize.structural";
    t.arcs = {
        Arc{"ACC", "OUT", {11, 62}},
        Arc{"RELU", "OUT", {3, 3}},
        Arc{"SCALE", "OUT", {11, 62}},
        Arc{"SHIFT", "OUT", {5, 42}},
    };
    return t;
}()},
```

The MAC cell (clocked):

```cpp
{"accelerator.mac-cell.behavioral", [] {
    PartDelays t;
    t.clock = "CLK";
    t.launches["SUM_OUT"] = {3, 4};
    t.setup["SUM_IN"] = 20;
    t.setup["X_IN"] = 41;
    t.internal_period = 45;
    t.fixed_inputs["RST"] = 0;
    ...
}()},
```

How the simulator uses it (`BasicComponent::evaluateAt`):

- An output is published at the **latest** delay of the arcs from the
  inputs that changed in this evaluation. If only `RELU` changed, `OUT`
  moves after 3 ticks; if `ACC` changed, after 62.
- An input still on its way keeps the outputs it reaches busy: a later,
  faster input cannot publish a result the slower one is still shaping.
- When the control input changes, every arc of the new control value could
  still be in flight, so the worst delay of the output applies.
- At each rising clock edge, an input that changed within its `setup` time
  counts a setup violation (`CIRCUITSIM_SETUP_TRACE` prints them).
- The earliest delays are used for hold checks, and by the optional strict
  mode below.

### The timing twin (`DelayTwin`)

`include/analysis/DelayTwin.hpp`, `src/analysis/DelayTwin.cpp`. The latest
delay of an arc is the slowest the gates can be on that path. The twin
times the change the gates would make with the values present now: on each
evaluation it walks the part's flattened gates with each input bit's value
and last change time, and gives the tick by which each output is final.
A gate with an input at its controlling value (0 into AND, 1 into OR)
settles with that input and does not wait for the other, so the time
follows the data. For example, for a 32-bit adder the table gives every
change of `B` the full carry path, while the twin gives a short time when
the carry stops after a few bits. Flip-flops are covered: the twin keeps
their bits and lets their outputs change one clock-to-output delay after
the edge. The output is published at the twin's time when the twin's value
agrees with the value the part computed, "without overtaking an earlier
pending result" (`PartDelays.hpp`). Neither the twin nor the table shows the glitches the gates
make before settling.

`CIRCUITSIM_STRICT_SETTLING` adds the window in which an output may still
be moving (from its earliest change to the twin's settled time).

### When a part gets a twin

`ComponentCatalog::delayTwin` attaches one to every behavioral part the
catalog builds with a stored table. A part that proves its own table when
first built (the cache controller, Block steps, and `GateListCompact`, which
uses its gate list as twin) gets none from the catalog. The exceptions
among parts with a stored table:

| Exception | Why (source comments) | Examples |
| --- | --- | --- |
| `CIRCUITSIM_NO_DELAY_TWIN` set | measurement switch; `CIRCUITSIM_NO_DELAY_TWIN_FOR=prefix` for one family | — |
| the table is empty or `self_timed` | a part that times itself keeps its table | DRAM and NOR-flash banks, devices, endpoints and rows |
| listed in `NoGateList.generated.inc` (28 contracts, generated by `part_delay_tables --gate-lists`) | too large, more than one clock, or "no gain" | the whole RV32I and RV32IM cores, `rv32i.register-file`, `accelerator.systolic-array.8` (578,980 graph nodes) and `.16` (2,321,444) |
| a clocked SRAM device | outputs change only after the clock edge; "measured, a cached CPU ran 3 to 40 times slower with it" | `memory.sram.device.*` with `clocked=1` |
| the twin cannot be built | `buildDelayTwin` returns null; `CIRCUITSIM_DELAY_TRACE` prints the reason | — |

Of the 1,116 stored entries, 794 get a twin, 98 are table only through
`NoGateList` and 224 are self-timed. `GateListCompact` parts always carry
their gate list as twin. The GPU prototypes in `tools/gpu` attach their
table with no twin.

## 4. Unknown bits: the semantic domain

Every contract declares the domain its equivalence evidence covers:

- **`four-state`**: the behavioral form gives the gates' values for any
  mix of 0, 1, X and Z. Kind A is four-state by construction; kind B bit by
  bit is four-state by design.
- **`known-binary`**: equal to the gates for inputs that are 0 or 1 after
  reset. With unknown inputs the behavioral form may show X where the gates
  still know a bit, never the reverse.

The domain is set at registration, for example
(`src/modules/accelerator/MatrixParts.cpp`):

```cpp
registerBehavioral(c, circuit::families::Requantizer, "RequantizerTest", "RequantizerScenarioTest",
                   {}, "stable-after-settle", "known-binary");
```

and a parent may ask for a domain (`ComponentCatalog::candidatesFor` skips
implementations whose domain differs from the request's). About 20
contracts are `known-binary`: the requantizer and systolic arrays; the
RV32I ALU; the RV32I memory lanes, memory request, decode and control,
execution status, pipeline registers, single-cycle stages, cores and system; the
RV32IM and RV32IMF decode, execute stages, coordinator and cores; the FF
memory word, bank and memory. [The single-cycle stages
reference](../reference/rv32i-single-cycle-stages.md) states the reason for
its stages: they "directly model each stage; they do not instantiate hidden
gates", and their checks compare "settled known-binary checkpoints after
reset". The owner confirmed the domain on 2026-11-19
([budget record](../records/2026-11-17-part3-simulation-budget.md)).

A known-binary part handles unknowns in one of three ways, each visible in
its source: all outputs unknown (`unknownOutputs()` in the single-cycle
stages), a whole word unknown (the requantizer's `Word{..., known}`), or a
narrow exact case kept on purpose (the systolic array: a product with a
known-zero operand is 0 even when the other operand is unknown, "as the
gates give", because an unwritten padding byte meets a zero weight in real
programs).

## 5. Saved state

A machine can be saved and restored exactly
([machine state saves](../reference/machine-state-saves.md)). Every
behavioral leaf answers `stateSupport()`: `Stateless` (everything is in its
pins and timing state), `Saved` (it writes its own members) or `Unknown`
(saving fails and names the type). Kind A parts save the gate list's node
values (`GateListModel::saveState`); kind B parts save their own members
(the register's bits and previous clock, a memory's contents). A part with
a twin also saves the twin's state, which is most of a save's size: about
7.5 KB for each 32-bit compact register (replayable recordings record,
2026-11-06).

## 6. What each kind costs

All native, busy every cycle; one probe at a time. Sources: the budget
record's 2026-11-17, 2026-11-18 and 2026-11-19 sections, and
[the general cache plan](../records/2026-10-19-general-cache-plan.md).

| Part | Gate level | Kind A | Kind B | Twin's share |
| --- | ---: | ---: | ---: | --- |
| FP32 pipelined FMA, cycles/s | 6.3 | 155 with twin, 176 without | 132,716 (prototype, table only) | 0.8 ms per cycle |
| FP32 pipelined FMA, Block (68 step parts) | | 188–215 | | |
| 2 × 2 × 2 tensor core, cycles/s | 1.0 | 63.5 | 48,947 (prototype) | |
| 4 × 4 × 4 tensor core, cycles/s | | 8.9 | 14,845 (prototype) | |
| RV32I ALU (compact), cycles/s | | | 4,719 with twin, 101,782 without | 0.2 ms per cycle, 95 % of the part's cost |
| Register file 32 × 32 (compact), cycles/s | | | about 44,000 (after the 2026-11-19 change) | table only |
| Cache controller paths | | 6.3 times faster than gates | | |

What the numbers show: kind A saves the per-gate events and wires but still
evaluates the gates, so for large arithmetic it is about 25 times faster
than gate level; kind B on host words skips the gates and is hundreds to
thousands of times faster. The twin's cost depends on the part: small
against a gate list, dominant against a hand-written rule.

## 7. How the choice has been made

The written rules (AGENTS.md, [adding a component § 4](adding-a-component.md)):

- Build the structural form first; add a behavioral form only when the
  structural one is too large, too slow or too visually noisy.
- The behavioral form is an abstraction of an existing structural form,
  never the source of truth, and needs an equivalence test before it is
  used.
- Reproduce the structural four-state and state rules, or declare a
  restricted domain in the contract and the public page.
- A behavioral rule has one owner: call the smaller part's shared rule
  instead of copying it.
- The delay table is proven, never chosen by hand; regenerate it after
  changing a structural form.

There is no written rule for choosing between kinds A and B. What the
project has done:

1. **Storage, and anything with no gate form at its size: kind B on host
   words.** Memory contents live in host arrays; memories past 4,096 cells
   have no structural form. Registers and register files follow the shared
   register rule. The systolic arrays are kind B because their gate lists
   are too large (§ 3).
2. **The early chapters: kind B.** The chapter 2 ALUs are bit by bit, to
   match the gates' X and Z exactly. The RV32I stages, cores and their
   blocks (chapter 4) are host-word rules, declared `known-binary`.
3. **Complex logic from 2026-10-19 on: kind A.** It began with the cache
   controller, "revised from a hand-written behavioral cache": a
   hand-written copy "would restate every rule of the cache: four-state
   handling, write buffer, write-back, the line-state store, replacement.
   Each later change would then need making twice." It was then used for
   the M unit and the compact RV32IM core (scripted games, 2026-10-21; "no
   host arithmetic shortcut or instruction oracle"), the bus, devices,
   the accelerator's MAC cell and pipelined requantizer, and every float
   unit and tensor core.
4. **Small combinational parts with no form of their own: kind A,
   automatically** (`GateListCompact`).
5. **A part whose compact build is enough as its children: kind C.**
6. **Timing:** the twin by default; table only where it cannot be built or
   was measured to give nothing (§ 3).

## 8. Which component uses which

"Twin" follows § 3: yes unless the contract is self-timed, in `NoGateList`,
or a clocked SRAM device.

| Component (contracts) | Kind | Class or factory | Timing | Domain |
| --- | --- | --- | --- | --- |
| Registers, state bits (`storage.register.*`, `storage.state-bit`) | B, host words | `RegisterBehavioral`, `ClockedStateBitBehavioral` (`registerStep`, the gate register's four-state rule) | table + twin | — |
| FF cell, word, bank (`memory.ff.*`) | B | `FlipFlopCellBehavioral`, `FFWordBehavioral`, `FFStorageBankBehavioral` | table + twin | word, bank, memory: known-binary |
| Register files (`rv32i.register-file`, `storage.register-file.*`) | B, host words; mux-tree walk for unknown addresses | `RegisterFileBehavioral` | `rv32i.register-file`: table only (`NoGateList`: "no gain") | four-state |
| SRAM, ROM devices and endpoints | B, host arrays | `BehavioralMemoryEndpoint`, `SRAMBehavioral` | table + twin; clocked SRAM table only | — |
| DRAM, NOR-flash devices and endpoints | B, host arrays | `BehavioralMemoryEndpoint` | table only (self-timed) | — |
| Memory controllers | B | `MemoryControllerBehavioral` | table + twin | — |
| Cache controller (`memory.cache.controller.*`) | A | `GateListModel` in `Cache.cpp` | table proven when built (`part_delay_tables` skips it); no twin | — |
| Chapter 2 word units (`word.*`: ALU, adders, shifter, logic, compare, flags, control) | B, bit by bit | `WordBehavioral`, `ControlBehavioral` (`ALUValueModel`) | table + twin | four-state (default) |
| RV32I ALU and its blocks (`rv32i.alu.*`) | B, host words | `alu_value::result` | table + twin | known-binary |
| RV32I single-cycle stages (`rv32i.single-cycle.*`) | B, host words | `BehavioralStage` | table + twin | known-binary |
| RV32I decode and control, execution status, memory lanes and request, pipeline stages, pipeline registers, forwarding, hazards, prediction (`rv32i.*.behavioral[.direct]`) | B | `src/modules/rv32i/*Behavioral.cpp` | table + twin | known-binary for those registered through `addFamilyPair` (decode and control, execution status, memory lanes and request, pipeline registers); others — |
| RV32I cores and system (single-cycle, baseline, five-stage) | B | `BehavioralCore`, `RV32IFiveStageCoreBehavioral`, reference core | table only (whole cores) | known-binary |
| RV32IM decode, pipeline coordinator, RV32IMF decode | A, automatic | `GateListCompact` | table + twin (the gate list) | known-binary |
| RV32IM five-stage core, compact (games machines) | A | `RV32IMCoreBehavioral` (`GateListModel`) | table only (whole core) | known-binary |
| M unit, array multiplier (`arithmetic.*mul-div*`, `arithmetic.array-multiplier.*`) | A | `MulDivBehavioral`, `createGateListPart` | table + twin | — |
| Bus, bridge, device bus, counters, FIFOs, register ports (`bus.*`, `device.*`) | A | `createGateListPart` | table + twin | — |
| The other 31 small parts with no form of their own (decoders, SRAM periphery, adder cells, multiply and divide steps …) | A, automatic | `GateListCompact` | table + twin (the gate list) | as declared |
| Float units (`float.*`), dot products and tensor cores (`tensor.*`) | A | `createGateListPart` | table + twin | four-state (default) |
| Float units at Block (prototype) | A, one part per step | `addGateListStep` | table proven on each step's gates when first built; no twin (not built through the catalog) | — |
| RV32F execute unit (`float.execute-unit.fp32`) | C | structural with compact float units | — | — |
| MAC cell, pipelined requantizer | A | `createGateListPart` | table + twin | four-state (default) |
| Plain requantizer (`accelerator.requantize`) | B, host words | `RequantizerBehavioral` | table + twin | known-binary |
| Systolic arrays (`accelerator.systolic-array.N`) | B, host words, registers bit by bit | `SystolicArrayBehavioral` | twin for 2 and 4; table only for 8 and 16 (`NoGateList`) | known-binary |
| GPU prototypes: FMA lanes, tensor core (`tools/gpu/HostLanesProbe.cpp`, not in the catalog) | B, host words (`fp::`) | `FmaLanesHostPrototype`, `TensorCoreHostPrototype` | table only | known-binary when they become catalog forms |

"four-state (default)": registered without naming a domain, which
defaults to four-state (`FamilyRegistration.hpp`). "—": not checked for this
guide; see the contract's registration.

## 9. Where to look in the source

| Question | Where |
| --- | --- |
| Which implementation a family has | its `ComponentFamily` definition (third and fourth constructor arguments) |
| Which one a path gets | the build profile; `BuildManifest` records the choice |
| The stored delay table | `src/components/selection/ProvenPartDelays.generated.inc` (`.desktop`, `.embedded` for the other timing profiles) |
| Why a part has no twin | `NoGateList.generated.inc`; `CIRCUITSIM_DELAY_TRACE=1` |
| The domain | the `registerBehavioral` / `registerStructural` call, or the contract's `semantic_domain` |
| How unknown inputs are handled | the class's `evaluate()`; the public component page's "Behavioral implementation" section |
| Saved state | `stateSupport()`, `saveOwnState()` |

[Guides index](README.md)
