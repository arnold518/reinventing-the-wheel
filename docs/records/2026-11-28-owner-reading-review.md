# Owner's reading of the site, and documentation fixes found on the way

Started: 2026-11-28. Status: open. Code state: `alpha` at `97f58d4`, plus the
uncommitted `AGENTS.md` update of 2026-11-27.

## Summary

The owner is reading the public site chapter by chapter, starting at § 2,
asking questions as they go. Every place where a question shows that a page
is unclear, wrong or missing something is listed below as a proposal, and
the owner is asked before any page is changed. Current position: start of § 3 (2026-12-01).
Chapter 2 is finished, including a second pass (11–15 and 18 done, 16 and 17
not taken up).

## Proposals

| # | Page | Problem | Proposed change | Owner's decision |
| --- | --- | --- | --- | --- |
| 1 | § 2.1.4 `ParallelPrefixAdder<W>` | The page never names the network. It is Kogge–Stone: every bit combines with the bit `distance` below at every level (`src/modules/composite/ParallelPrefixAdder.cpp:43-50`) | Say "a Kogge–Stone prefix network" in the opening paragraph, and mention its cost (about W log₂W combining cells) | approved and done 2026-11-28 |
| 2 | § 2.1.4 `ParallelPrefixAdder<W>` | The whole idea (generate/propagate/stop, combining two blocks, doubling the look-back distance) is packed into one paragraph of "Structural implementation" | Add a short "The idea" subsection before Implementation, with a 4-bit worked example (7 + 1: per-bit g/p, two levels, carries, sum) | approved and done 2026-11-28 |
| 3 | § 2.1 opening and § 2.6 "Construction and selection" | The pages disagree: § 2.1 says the word units have a compact form at every width; § 2.6 says compact forms exist for every unit at W = 8 and for both adders at every width | Check the catalog, then make both pages state the same, true list | approved and done 2026-11-28 |
| 4 | § 1.5.1 `Mux<N,W>` | Only `Mux<2,1>` is shown, so the tree that every larger mux is built from is never seen. The scenarios `mux-4-w1`, `mux-2-w4`, `mux-8-w8` and others exist with tests and saved layouts; `mux-4-w1` is a clean three-mux tree | Add `mux-4-w1` (`Mux4Width1Test`) as a second recorded example and embed; optionally `mux-2-w4` for the per-bit form. Needs a focused example-row regeneration for the new scenario | approved and done 2026-11-28 (`Mux<4,1>` and `Mux<2,4>`) |
| 5 | § 1.5.2 `Decoder<5>` embed | The saved layout is unreadable: the root layout `decoder-address5` has `aspect_ratio` 3.945 (four times taller than wide), so 102 parts are squeezed into a thin strip; "Reset Layout" gives the same picture (screenshots taken 2026-11-28 on the 8893 preview) | Write a clean fixed layout: columns in signal order (address split and inverters, the 4 + 8 + 8 predecoding gates, the 32 `MATCH` gates in two columns, `MATCH_WORD` → `ENABLE` → `OUT_BITS`) in a box wider than tall; check with screenshots and the layout tests | approved and done 2026-11-28 |
| 6 | Simulator menu (`scenarios.json`) | Mux titles use the wrong type names: "Mux<2,1> 4bit" is `Mux<2,4>`, "Mux<8,1> 8bit" is `Mux<8,8>`, etc., contradicting `Mux<N,W>` on the page | Title each as its real type (`Mux<2,4>`, `Mux<8,8>`, …) | approved and done 2026-11-28 |
| 7 | § 2.3 opening | The page never says why a CPU needs shifts at all (the owner asked "why is 2.3 needed?") | Add a short opening paragraph: what shifts and rotations are for (multiply/divide by powers of two, bit fields, sign handling, rotations in hashing and CRC), that RV32I has SLL/SRL/SRA, and why it must be one combinational step for any distance | approved and done 2026-11-28 |
| 8 | § 2.3.1 Implementation | The structure (distance in binary, one optional stage per bit, reversal for left shifts, fills) is packed into one dense paragraph, as § 2.1.4 was | Add "The idea" before "Structural implementation" with the 8-bit example `0x81` SRL 5 = 1 + 4, stage by stage, and the cost against one big mux per output bit ($W \log_2 W$ against $W(W-1)$ two-input muxes: 160 against 992 at W = 32) | approved and done 2026-11-28 |
| 9 | § 2.4.2 `CompareSelect<W>` | The rules `Lu = NOT CARRY_IN` and `Ls = DIFF[W−1] XOR OVERFLOW_IN` are stated without reasons; the `0x80`/`0x01` case is one sentence under Examples; the pin name `CARRY_IN` reads like a carry going in | Add "The idea": the subtraction is shared with the arithmetic unit; carry-out 1 means no borrow (A ≥ B unsigned); the sign bit is wrong exactly when the signed subtraction overflows, so XOR fixes it; table of `0x80` and `0x01` as unsigned (128, 1) and signed (−128, 1) with `DIFF = 0x7F`, carry 1, overflow 1 | declined 2026-11-28 ("no, this is okay"): page left as it is |
| 10 | § 2.5 opening | The page never says what flags are for, nor that no machine in the project uses them: `ALU<W>` (the only user of `ALUFlagUnit`) is not instantiated outside its own tests and scenarios, and the RV32I cores use `RV32IALU`, which has no flags (§ 4.3) | Add an opening paragraph: flags describe the last result for flag-based processors (branch after compare: equal = Z, unsigned less = NOT C, signed less = N XOR V; multi-word add with ADC; overflow checks); RISC-V compares inside the branch and has no flags, so this project's cores do not use them; § 2.5 serves the chapter's general `ALU<W>` | approved and done 2026-11-28 |
| 11 | § 2.4.1 `ZeroDetect<W>` | Says the compact form exists at W = 8 and 32 and the 16-bit detector is structural. All three widths have one (`src/modules/composite/WordBehavioral.cpp:106-114`, a `word.zero-detect.16.behavioral` delay table, `src/tests/CompactFormEquivalenceTests.cpp:60`) | State W = 8, 16 and 32 | approved and done 2026-11-30 |
| 12 | § 2.6 opening (note under the table) | Says `ALU<16>` and `ALU<32>` have a compiled gate-list form chosen only by an exact path rule. They have the same kind of compact form as `ALU<8>` (same factory; no `word.alu` entry in `GateListCompacts.generated.inc`). The page's own "Behavioral implementation" says W = 8, 16 and 32 | Say all three widths have a compact form; only `ALU<8>` has delays per operation code (the 16- and 32-bit tables have none) | approved and done 2026-11-30 |
| 13 | § 2.1.1, § 2.1.2 | "has only this structural implementation" stands just above a "Behavioral implementation" that describes a compiled gate-list form | Remove the two sentences' claim; keep what they say about the visible gates | approved and done 2026-11-30 |
| 14 | § 2.6.3 tests and the other test tables | `ALUFidelityContractTest` is said to compare every compact Chapter 2 form; it covers the 8-bit forms and the 16/32-bit adders (`src/tests/WordFidelityTests.cpp:86-91`). `CompactFormEquivalenceTest`, which compares the other 16/32-bit forms, is named on no Chapter 2 page; § 2.4.1 also omits `ZeroDetectWidth32Test` | Correct the row and add the two tests where they apply | approved and done 2026-11-30 |
| 15 | § 2.4.2 | "The extended complete ALU" is a leftover name; there is one `ALU<W>` | "The complete ALU" | approved and done 2026-11-30 |
| 16 | § 2.1.5 `AddSub<W>` | No opening sentence, and nothing says why inverting B and adding 1 subtracts, or why the overflow formula works | Add an opening and "The idea": two's complement with a small worked example, and overflow as two like-signed inputs giving the other sign | not taken up 2026-11-30 ("go only for 11-15"): page left as it is |
| 17 | § 2.1.6 `ArithmeticUnit<W>` | No opening; how one adder serves seven operations is one packed paragraph | Add "The idea" with a table of what reaches the adder (A, B, SUB, carry in) for each operation | not taken up 2026-11-30 ("go only for 11-15"): page left as it is |
| 18 | § 2.6.3 `ALU<W>` | No plain account of how the ALU works; the owner had to ask for a summary | Add "The idea": every unit computes, the decoder enables one result, comparisons reuse the subtraction, flags come from the result and the enabled group | not taken up 2026-11-30; approved and done 2026-12-01, after the owner asked how the ALU works and how long an operation takes |
| 19 | § 3.1 Memory Architecture | The owner found parts of it unnecessary. It repeats detail owned by later pages (transaction reset, profile sources, `record_history`, the page-layout list, the meaning of "not checked", general four-state rules) | Shorten to what the reader needs before § 3.2–3.8, keeping every fact that is not stated elsewhere and both anchors other pages link to | approved and done 2026-12-01 ("review and revise") |

## 2026-11-28 — Start

Reading order: § 2.1 → § 2.6, then the following chapters in order.

## 2026-11-28 — Proposals 1 and 2 done

Approved by the owner ("go"). `site-docs/alu/2.1.md` § 2.1.4: the opening
paragraph names the Kogge–Stone network and its size; a new "The idea"
subsection, first under Implementation, explains generate/propagate/stop,
the block combination and the doubling distances, with the 7 + 1 example at
4 bits (checked by hand: level-1 and level-2 group values, carries into
bits 3 to 0 of 1, 1, 1 and 0, sum `1000`) and the cell
count (W − d per level, 129 at W = 32, from the loop at
`src/modules/composite/ParallelPrefixAdder.cpp:43-50`).

Checks: `tests/checks/DocumentationStyleTest.py` passes (4 tests, the C++
example reproduction skipped: no `VisualizerSessionProbe` given);
`mkdocs build --strict` with `~/venv` MkDocs and the existing
`build-wasm/pages/simulator/example-rows.json` passes with no warnings in
119 s; the built page contains the new heading, the Kogge–Stone name and the
rendered formulas. The build output was deleted afterwards (disk 99 % full,
5.9 GB free). `tools/build-pages.sh` and the browser checks were not run;
the published site is unchanged until the next Pages build.

Question answered on the way (no page change): hardware computes both sides
of a choice and a mux picks one (the ALU's result selector, the next-PC
choice); `AddSub` instead has no mux, it turns B into NOT B with XOR and
adds the 1 through the carry, so one adder serves both operations.

## 2026-11-28 — Proposals 4–6 done, and a search for similar views

Approved by the owner ("go, fix similar issues").

**`Decoder<5>` view.** The squeeze had a different cause than first written in
proposal 5. The browser's minimum box height is
`max(0.35, title + pin × 1.15 × (pins + 1))` box widths
(`visualizer-v2/static/wasm_worker.js`, `enrichPayload`); with 32 output pins
at the default pin size 0.1 that is 0.15 + 0.1 × 1.15 × 33 = 3.945, exactly the
saved root aspect, so the box had to be tall and its children tiny. A new
generator, `tools/generate-decoder-layouts.py`, writes a hand floorplan to the
three `decoder-address5` root entries (plain and two profile fingerprints):
pins 0.035 of the width, aspect 1.5 (minimum 1.478), `layout_mode: manual`,
columns in signal order with each `MATCH_<k>` level with `OUT<k>`. Only these
three entries change (checked by comparing the parsed JSON; Git's default diff
misaligns them as 40,832 lines, `--minimal` shows +417/−2,415, mostly the
dropped automatic history). The `Decoder<5>` type layout, used where the
decoder is a child, is unchanged. The script reproduces
`LayoutManager.save()` formatting byte for byte (checked on the unchanged
file), needs no native backend, and checks bounds, overlaps and pin room;
`--check` is registered as CTest `DecoderLayoutGenerationTest`. The native
Python backend (`visualizer-v2/circuit_backend*.so`, 2026-10-24) predates the
2026-11-03 decoder rewrite, so `tools/check-static-layouts.py` was not used;
the geometry was taken from the current WebAssembly build in the browser
(59 children, their types and aspects, 134 wires). Pin labels at fit-to-view
stay unreadable at any aspect: 32 stacked pins are about 1/38 of the view
height each.

**Mux examples.** § 1.5.1 now records `Mux<2,1>`, `Mux<4,1>` (the tree, 14
rows) and `Mux<2,4>` (per-bit, 6 rows), each with its own marker and embed.
Rows were generated for only those two tests with
`tools/generate-example-rows.mjs … '^(Mux4Width1Test|Mux2Width4Test)$'` on the
existing WASM package (2026-11-24 build); the other 185 scenarios' rows were
unchanged. (The filter matches test names, not scenario aliases.)

**Menu titles.** Six titles in `visualizer-v2/static/scenarios.json` now name the
real type (`Mux<2,4>`, `Mux<2,32>`, `Mux<4,32>`, `Mux<8,8>`, `Mux<8,32>`,
`Mux<32,32>`); no test or document used the old titles.

**Similar views.** Every chapter 1–2 embed (31 scenarios) was screenshotted at
embed size on the 8893 preview. Only `decoder-address5` was unreadable.
`alu-control-decoder`, `barrel-shifter-w8` and `parallel-prefix-adder-w16` look
busy at embed size but read left to right at full size; left as they are. A
scan of all 123 embedded scenarios for saved root aspects above 2 also found
`rv32i-if-id`, `rv32i-id-ex`, `rv32i-ex-mem`, `rv32i-mem-wb` (2.6, § 4.5) and
`rv32im-decode-control` (2.68, § 5.1): to look at when the reading reaches
them. Roots without a saved aspect were not covered by that scan.

Checks: `DocumentationStyleTest.py` passes (C++ reproduction skipped, no
probe); `generate-decoder-layouts.py --check` passes; strict `mkdocs build`
passes with the updated rows (the 1.5 page has 4 tables of 10, 14, 6 and 40
rows and 4 embeds); on the 8893 preview, after copying `layout.json`,
`scenarios.json` and the rows into `build-wasm/pages/simulator`, the decoder
view, the page and the menu titles were checked in screenshots. Not run:
`tools/build-pages.sh`, the registered browser suites and CTest as a whole.

## 2026-11-28 — Proposals 7 and 8 done

Approved by the owner ("go"). `site-docs/alu/2.3.md`: an opening paragraph
says what shifts and rotations are for, that RV32I's SLL/SRL/SRA are done by
the RV32I ALU's own shifter (§ 4.3, `RV32IALUShifter`), and why the shift must
be one combinational step. A new "The idea" subsection, first under
Implementation, explains the binary decomposition of the distance with the
`0x81` SRL 5 example (stages 1 and 4 move, 2 passes; result `0000 0100` = 4,
checked by hand and against 129 >> 5) and the mux counts $W(W-1)$ against
$W \log_2 W$ (56/24 at W = 8, 992/160 at W = 32).

Checks: `DocumentationStyleTest.py` passes (C++ reproduction skipped, no
probe); strict `mkdocs build` passes with no warnings, and the built page has
the new heading, rendered formulas and the § 4.3 link. Not run:
`tools/build-pages.sh` and the browser suites.

Noted, not proposed: 126 embeds use `&embed=1` and 15 pages (including
§ 2.2–2.5) omit it; `visualizer-v2/static/app.js` detects embedding from the
frame (`window.self !== window.top`), not the flag, so the difference has no
effect.

## 2026-11-28 — Proposals 3 and 10 done

Proposal 3 checked against source: `src/modules/composite/WordBehavioral.cpp`
(lines 106–114) gives every word unit a compact form at W = 8, 16 and 32, and
`registerComponents` in `WordDatapath.cpp` registers it wherever the family
supports it; `ALUControlDecoder` has its own compact form. § 2.1's statement
was right; § 2.6 "Construction and selection" said compact forms existed only
for every unit at W = 8, both adders at every width and `ZeroDetect<32>`. That
sentence now states the current set. Proposal 10: § 2.5 opens with what flags
are for on flag-based processors (equal = `ZERO`, unsigned less = NOT
`CARRY`, signed less = `NEGATIVE` XOR `OVERFLOW`, `ADC` for longer numbers),
why RISC-V has none, and that this project's RISC-V cores use `RV32IALU`; the
unit serves `ALU<W>`. Approved by the owner ("go both").

Checks: `DocumentationStyleTest.py` passes (C++ reproduction skipped); strict
`mkdocs build` passes with no warnings; the targets of the two new section
links (`242-compareselectw`, `263-aluw`) exist in the built pages. Not run:
`tools/build-pages.sh` and the browser suites.

## 2026-11-29 — Second pass over chapter 2

The owner asked whether chapter 2 is stated well enough. All six pages were
read again and the doubtful claims compared with the source (code reading
only; no test or build was run, and no page was changed). Proposals 11–18
are the result. Proposals 11 and 12 are of the same kind as proposal 3 and
were missed then: that pass corrected one sentence of § 2.6 and did not
search the rest of the chapter. Code state: `alpha` at `61e4006`.

## 2026-11-30 — Proposals 11–15 done

The owner approved 11–15 only ("go only for 11-15"). Changes in
`site-docs/alu/`: § 2.4.1 states compact forms at W = 8, 16 and 32 (11);
the note under § 2.6's first table says the same for every part and that only
`ALU<8>` has delays per operation code (12; the `word.alu.16` and
`word.alu.32` tables have no per-operation arcs); the two "only this
structural implementation" claims of § 2.1.1–2.1.2 are gone (13); the § 2.6.3
row for `ALUFidelityContractTest` names what it covers, and
`CompactFormEquivalenceTest` is listed in § 2.1.5, 2.1.6, 2.2–2.5, 2.6.2 and
2.6.3, with `ZeroDetectWidth32Test` in § 2.4.1 (14; vector counts read from
`sweep` in `src/tests/CompactFormEquivalenceTests.cpp`); "extended complete
ALU" is "complete ALU" (15).

Checks: `tests/checks/DocumentationStyleTest.py` passes (4 tests, one
skipped). `mkdocs build --strict` stops on two warnings, both outside chapter
2: `gpu/8.1.md` and `gpu/8.7.md` link to a `gpu/8.8.md` that does not exist
yet (other uncommitted work in the tree). The six built chapter 2 pages
contain the new test rows, and the output was deleted. The component tests
named in the rows were not run, and neither was `tools/build-pages.sh`.

## 2026-12-01 — Proposal 18 done

The owner asked whether the ALU computes every operation and lets muxes
choose, then whether it takes the longest operation's time, and approved
putting the answers in § 2.6.3 ("update 2.6.3 to reflect the basic ideas of
alu"). New "The idea", first under Implementation: all units compute at once;
`CONTROL` gives six enables and `RESULT_SELECT` masks and ORs
(`src/modules/composite/WordExtended.cpp:4-45`); how each unit serves its own
operations (logic computes all and picks, arithmetic chooses its adder's
inputs at `WordExtended.cpp:52-55`, the shifter's stages, compare reading
the shared subtraction); flags last; energy as the price; and timing. The
delays are the `unit`-profile per-opcode arcs of `word.alu.8.behavioral` in
`src/components/selection/ProvenPartDelays.generated.inc` (A → OUT: PASS_A
3, AND 11, SLL 15, ADD 19, EQ 29, MINS/MAXS 31); the 16/32-bit tables have no
per-opcode arcs.

Checks: `DocumentationStyleTest` finds nothing in chapter 2; it fails only on
two formula lines of `site-docs/gpu/8.8.md`, the campaign 3 session's new
page. The strict MkDocs build was not run: the campaign's memory-heavy runs
leave too little free memory under the agreed margin. The link to
`2.1.md#ripple-versus-prefix-carry` targets an anchor that page already uses.

## 2026-12-01 — Proposal 19: § 3.1 shortened

The owner asked for § 3.1 to be reviewed and revised. Every claim was
checked first: the `words_per_row` limits (`src/modules/memory/MemoryProtocol.cpp:37`,
`DigitalMemory.cpp:61`, `SRAM.cpp:47`) and the 4,096-cell limit
(`SRAM.cpp:50`) hold. The page went from 185 to about 130 lines. Removed, with
where the reader finds each instead:

- the last sentence on rows wider than a word and DRAM-style row opening
  (§ 3.3's technology pages);
- the transaction reset paragraph (`transactions.md` "RST resets the
  transaction interface");
- `BehavioralMemoryEndpoint` and its cycle claim, reduced to one sentence
  linking § 3.5 (`controllers.md` covers it);
- the FO4/CACTI/datasheet sources of the profiles (§ 3.6 and the SRAM, DRAM
  and NOR-flash pages);
- general four-state rules already in chapter 1;
- `MemoryStateView`, initial images and `record_history` (the flip-flop and
  scalable pages document `record_history`);
- "How the component pages are organized": chapter 2 has no such list, the
  "not checked" cells carry their own tooltip (`tools/mkdocs_examples.py:16`),
  and each C++ example states its own scope.

The derived rows of the geometry table became one sentence with LaTeX
formulas, and the address kinds one paragraph. Kept: the section table, both
diagrams, the layer table, the roles paragraph, the parameter table, the
anchors `#storage-layers` and `#width-capacity-and-geometry` (linked from five
pages), devices/controllers/endpoints, primitives, time, memory-specific
unknown values and a short "In the simulator".

Checks: `DocumentationStyleTest` passes (one skipped); every relative link
target exists. The strict MkDocs build was not run: with campaign 3's job
running, free memory is below the agreed margin.

