# Site documentation revision: math, C++ examples, behavioral sections

Started: 2026-11-18. Status: open. Code state: `alpha` at `2785081` plus the
uncommitted Part I/II follow-ups.

## Summary

Every component page now follows one pattern (`DocumentationStyleTest`,
new, passes over the whole site): formulas in LaTeX; one self-contained C++
example per component, written for the reader, compiled with each page's
other examples and, where a page has an example table, replayed against
its rows (21 tables); and a Behavioral implementation section of one of
three kinds, the compiled-gate-list kind with generated size and delay
facts (`documentation_part_facts`, new). Next: the owner's review of the
pages; the per-component "Source and tests" sections of chapters 6 and 7
were not restructured.

## 2026-11-18 — Investigation

**Math.** MathJax is loaded (`pymdownx.arithmatex`, generic) but only § 1.3,
§ 2.1, § 2.6 and the flip-flop page use `$…$`. Every page from chapter 4 on
writes formulas as text or Unicode, for example § 6.1
`OUT = clamp((ACC × SCALE + 2^(SHIFT−1)) >> SHIFT, −128, 127)` in a code
block, § 6.2 `Σ_i x[i] × W[i][j]`, § 7.1 `2^(field − bias)` in a table,
§ 7.8 `a₁b₁ + … + c`.

**C++ examples.** Chapter 2's pattern: one example per component under
Behavior; standard headers only; a function named after the part with
pin-named arguments and results; the settled outputs (or one clock edge);
the sentence that it is not a registered behavioral implementation; and
`DocumentationExamplesTest` compiles it and replays every binary example row
of the page. Elsewhere: components with an example per chapter were float
2 of 18 (both calling `fp/FloatReference.hpp`), system 5 of 14, RV32I 24 of
25 (dense stage classes, none compiled), accelerator 2 (unchecked), memory
47 of 47 (only flip-flop and SRAM checked). The test reads only § 2.1–2.6,
flip-flop and SRAM.

**Behavioral sections.** 97 sections; 34 under 40 words; chapter 7's median
is 9 words ("The same gates as a compiled gate list."). Several chapter 7
pages (7.5, 7.7, 7.8) and § 5.1 pipeline, § 5.4 have no Implementation
headings at all.

## 2026-11-18 — Decisions (owner: "revise all")

- Math: any formula with a variable, exponent, sum or subscript is LaTeX
  (`$…$` inline, `$$…$$` display); plain sizes and products of numbers
  ("4 × 4 tile") stay text; pin names inside math as `\mathrm{C\_IN}`.
- C++ example: chapter 2's pattern on every component page, written for the
  reader's understanding: self-contained, no project headers, the rule the
  part implements rather than a call into the project's reference. A big
  unit shows the rule in readable form, restricted where needed (for
  example to round-to-nearest-even), and says so.
- Behavioral implementation: one of three kinds. A, compiled gate list: a
  link to § 1.2 plus generated facts about this part. B, hand-written rule:
  the state and rule, how equality with the gates is proven, differences.
  C, no compact form of its own: which children go compact.

## 2026-11-18 — Tools, rules and chapters 7 and 6

- Rules written into `docs/guides/adding-a-component.md` § 7 (formulas,
  C++ example, the three kinds of behavioral section); § 1.2 now explains
  the compiled gate list once ("Compiled gate list").
- `tests/checks/DocumentationStyleTest.py` (new): LaTeX lint, the template
  headings of every component section (a heading whose next level has "IO
  pins"), every page's C++ examples compiled together in page order with
  `-Wall -Wextra -Werror` (after pages named by `cpp-example-uses`,
  snippet includes expanded), and `cpp-example-rows` comments that replay
  every binary row of a scenario's exported table through the example. Its
  first run listed 174 template gaps, 46 examples that do not compile alone
  and 38 lines of Unicode math.
- `documentation_part_facts` (new, `tools/timing/DocumentationPartFacts.cpp`)
  writes `tools/timing/part-facts.generated.json`: a part's gate form size
  (parts, one-bit gates, flip-flops). The timing hook renders
  `<!-- compact-facts: KEY -->` (that size, the compact form as one part,
  the slowest proven path, clock facts) and `<!-- gate-form: KEY -->` (the
  size alone, for hand-written rules).
- Chapter 7: every unit has a self-contained example. § 7.2's blocks are
  functions; § 7.3 adds `unpack`, `add_exact` (the far bits folded into one
  sticky bit, as the hardware does) and `round_to_format`; the other units
  build on them. `DotProductUnitPipelined<K>` got its own section (7.8.2;
  the tensor core is 7.8.3). Checked: 17 example tables replayed through
  the examples; a scratch harness compared add, subtract, multiply, FMA,
  divide, square root, compare, min/max, classify, both integer
  conversions and both format conversions with `fp::` on 9,600,000 random
  and special inputs in both formats and five modes: 0 differences.
- Chapter 6: MAC cell and requantizer examples renamed and completed (the
  requantizer replays its rows), `RequantizerPipelined` its own § 6.1.3,
  a matrix unit example (the buffers after each command), formulas in
  LaTeX. Corrected: § 6.2 said a cell has "about 700 gates"; the gate form
  has 2,142 one-bit gates (`documentation_part_facts`), so a cell of the
  array is about 2,100.

## 2026-11-18 — Chapters 5 to 1, and verification

- Chapter 5: examples for every part (the M unit's steps, multiplier,
  divider, handshake shared by the iterative units, Baugh-Wooley array
  sum, the M decode override, the execute stage's launch and wait, the
  coordinator's hold, the core's retirement of an M instruction, the
  router's decode, the arbiter tree's grant order, the registered bridge,
  the port checker, the register port and front end, the counter and
  queue, the five devices, the memory subsystem, the description's window
  checks). Corrected: § 5.2.2 said every arbiter is compact; the arbiter
  has no compact form.
- Chapter 4: the § 4.4 examples compile with the § 4.3 pages they use;
  § 4.6's examples are under "C++ example" headings and compiled; dense
  examples reflowed by a whitespace-only tool that compares token streams
  (no token changed; `clang-format` was not available and installing it
  was refused); `ClockedStateBit` and § 4.6's core have examples; 23
  hand-written behavioral sections state the equivalence check.
- Chapter 3: the transaction port and the scalable FF device examples are
  self-contained (their own four-state `Bits`); the two fixtures that run
  them were adapted; 18 parts without a compact form say so.
- Chapters 1–2: leaves say they have no compact form; § 2.2–2.5 name § 2.1
  for `WordReference`; the half and full adder show their facts.
- Tests changed to the new rule (each now requires the behavioral section
  and checks it says "No compact form" exactly for parts without one):
  `DocumentationExamplesTest`, `MemoryDeviceDocumentationTest`;
  `RegisterDocumentationTest` reads both register-page examples;
  `MemoryEndpointIntegrationTest`'s harness includes `<string>` itself.

Checks run (2026-11-18): `ctest -L documentation` (21 tests, one job,
1.7 GB cap) passed after the three test updates above, including
`DocumentationStyleTest` (21 example tables replayed) and
`DocumentationPartFactsTest`; scratch harnesses compared chapter 7's
examples with `fp::` (9,600,000 cases, 0 differences) and the M-extension
examples with independently written RISC-V rules (16,000,000 cases, 0
differences); `tools/build-pages.sh build-wasm-milestone` with
`CIRCUITSIM_EXAMPLE_FILTER='^half-adder$'` (the other tables from the
verified 2026-11-17 bundle; no scenario changed) built in 71 s, 0.2 GB;
the rendered pages hold the facts paragraphs, and the test-only comments
are removed. In headless Chrome (served locally, simulator blocked) § 7.1,
§ 7.3, § 6.1, § 6.2, § 5.1.1 and § 7.8 rendered 184 formulas with no
MathJax error and none left unrendered; screenshots of § 6.1 and § 7.1
were inspected. Not run: the full suite, the registered browser and
WebAssembly web tests (no simulator change).
