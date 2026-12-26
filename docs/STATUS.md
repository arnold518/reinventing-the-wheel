# Status

Updated: 2026-12-26.

This is the living project-wide view. Rewrite it when the implementation or
work state changes. Keep dated decisions and validation results in
[topic records](records/README.md), and completed changes in the
[changelog](CHANGELOG.md). Working rules are in [AGENTS.md](../AGENTS.md).

## What exists

- Every saved visualizer layout was
  [reviewed and refreshed](records/2026-12-24-layout-review.md) on 2026-12-24:
  3,522 distinct drawings over all scenarios and fidelity presets, none with
  overlapping, misplaced or missing children. Colours follow a part's role
  (`tools/assign-palette.py`), and signals entering a column are drawn side by
  side. `tools/refresh-all-layouts.py`
  repeats it; see the [layout guide](guides/automatic-layout-refresh.md). The
  published site has the old layouts until the next Pages build.
- [Campaign 3](records/2026-11-30-campaign-3.md) (closed 2026-12-03, site
  § 8.8): the CPU, the accelerator and the GPU on the same work, with the GPU
  at 1, 2 and 4 SMs, latency hiding, tensor unit against FP32 lanes and load
  latency against Volta; 81 checked runs. Certified clocks (`embedded`): CPU
  and accelerator 4,254 ps, GPU 10,062 ps (unit by unit); the RV32IMF CPU has
  none. A [review](records/2026-12-03-campaign-3-review.md) corrected three
  points on § 8.8, among them the shared-memory latency (re-measured: 11.9
  cycles, not 22.1). Full native suite on 2026-12-02/03: 708 of 715 passed; failing:
  `VisualizerColorPaletteTest` (no colours for GPU stage 8 and Part II types; fixed 2026-12-24);
  stopped at this host's memory: `DelayRuleTest`,
  `DelayRuleStrictSettlingTest` (now over 2 GB), two
  `PartDelayTablesComplete` profiles; skipped `RecordedTraceAssetsTest` (no
  MkDocs in CTest's Python). Browser and WebAssembly checks not run.
- The normal visualizer offers named `gate`, `logic`, `visual` and `compact`
  fidelity presets beside timing, preserving scenario defaults and isolated
  custom overrides. Native and WASM use the same policy. Full device views
  have validated compact compositions. Structural gameplay recordings share
  streamed topology files and retain every PRESENT in bounded state windows;
  full-tick capture adds compressed signal, memory and register deltas with
  seekable snapshots and PRESENT markers. Scoped native/browser checks pass;
  full game recapture is pending below. Replay keeps its recorded fidelity
  fixed. Supported device-system presets
  now complete structure-specific browser layouts, preserve saved geometry
  and report unsupported Gate storage capacity clearly. See the
  [implementation and running campaign](records/2026-10-24-fidelity-presets-and-visual-gameplays.md).

- The [RV32IM/device milestone checkpoint](records/2026-10-22-rv32im-milestone-wrap-and-integration.md)
  is merged into `alpha`: structural/compact M components, a scripted device
  platform, game fixtures and recorded display/keyboard views. Current scoped
  native, portable and strict package checks pass; phase-6 acceptance remains
  open below. The primary pending work and deployed modules are preserved.
  The [game RAM review](records/2026-10-26-game-memory-layout-review.md) records
  the linker budgets and current ELF footprints; peak stack use is unmeasured.
- CircuitSim has an event-driven C++20 engine, structural and behavioral
  component families, memory devices and RV32I cores. The public component
  and simulator reference is the [MkDocs source](../site-docs/index.md).
- The browser visualizer runs with a native backend or WebAssembly. The
  `github-pages` workflow now triggers from `alpha` and builds and tests the
  combined documentation and simulator site before deployment. Its trigger
  commit was pushed; the final live URL was not checked. See the closed
  [Pages readiness record](records/2026-10-16-github-pages-readiness.md).
  Its toolbars and panels use one dark theme with icon buttons since the
  closed [visual refresh record](records/2026-10-21-visualizer-visual-refresh.md);
  the published site still has the old look until the next Pages build.
- Development uses `alpha` directly in the main repository; no linked Git
  worktrees remain. Builds live in `~/build/reinventing-the-wheel/<preset>`
  and raw results in the ignored `runs/`. Port 8880 serves the main documentation directory and current
  simulator package, with [shared package selection](records/2026-10-29-local-preview-recovery.md)
  for assets and example rows. The replacement ALU references now use `/alu/`; the
  original canvas now has current native recordings for all ten packaged
  game fixtures, with 47 exact-reference checkpoints. The refreshed record
  index, system page and simulator pass live route checks, and all 79 checked
  recording/evidence/simulator assets match their hashes. The grouped
  M-unit/execute views and dedicated program playback pass focused browser
  checks; live Fibonacci inspection also passes halt and rewind. Its strict
  preview build passes with the per-build
  timing-cache fix loaded; scoped acceptance is in the completed records below.
  Bring-up/2048 frame-only exports retain their source snapshots.
  The ten fixtures and their acceptance campaign were retired on 2026-11-03
  ([game scenarios](records/2026-11-03-game-scenarios-plan.md)).
  The preview service is capped at 768 MiB with no swap and builds in a managed
  disk cache after the [tmpfs/OOM recovery](records/2026-10-26-preview-memory-recovery.md).
  See the closed
  [main checkout consolidation](records/2026-10-22-main-alpha-checkout.md) and
  earlier [local preview record](records/2026-10-22-alpha-local-preview.md).
- Scalable memory endpoints use a visible controller with each technology's
  behavioral native device. The redundant memory container contract is
  retired; current profiles use native-device IDs and retired IDs are rejected. The [retirement record](records/2026-10-16-native-memory-device-retirement.md)
  reports 28 focused native and seven local web checks plus the Pages build.
- The [test and scenario guide](guides/tests-and-scenarios.md) documents the
  registry, focused checks, visualizer aliases and generated examples; its
  [record](records/2026-10-16-tests-and-scenarios-guide.md) is closed.
- The completed [component replacement](records/2026-10-22-general-component-retirement.md)
  implements shared word/mux/decoder/register-file/M-unit/bus/pixel recipes,
  removes fixed components and retired-ID aliases, and updates public ALU/RV32I
  references, scenarios and saved layouts. The current ISA exceptions are
  `RegisterFile32x32` and `RV32IALU`. Its checkpoint passed focused
  native/API/reference/portable/browser checks, all 158 then-current example
  groups and complete unit timing-file verification. The three profiles had 809 entries
  each. The [width record](records/2026-10-22-width-component-audit.md) is closed;
  full game acceptance remains below.
- The completed [ALU interface review](records/2026-10-22-alu-exposure-review.md)
  exposes width-only Chapter 2 components at 8/16/32 bits with prefix
  arithmetic and a separate fixed-width `RV32IALU` with six parts. References,
  contracts, bindings, scenarios and saved identities follow that interface.
  Serial native/WASM builds, focused native checks, all 156 current example
  groups, strict package/preview builds and nine selected web checks pass.
  The 18 affected table families verify in every timing profile; compiled
  native/WASM snapshots match at 809 entries per profile. Migrated 44 layout
  scopes: 367 scenarios cleared the complete scan, and the final fetch-root
  correction passes a focused recheck. Full suites and game acceptance remain
  outside that selection.
- The completed [device parameter/view work](records/2026-10-21-device-parameters-and-visuals.md)
  covers configurable geometry/queues, declarative maps and observational
  display/keyboard views. Current native/API checks cover direct 320x200 and
  CPU high-address presentation at 128x96/97x65. Broader game/performance and
  interactive acceptance remain in the game milestone.
- The completed [RV32IM scenario visualization fixes](records/2026-10-23-rv32im-scenario-visualization-fixes.md)
  give 22 component demos descriptive roots and structural architecture
  defaults, repair missing expansion layouts, preserve saved `DUT` profile
  paths and give MulDiv a readable engine floorplan. The native build, 28
  focused registrations, 25 static layouts, 22 native/WASM comparisons,
  strict site with all 156 example groups and 22-page/23-session browser
  selection pass. The final MulDiv/I-core recheck and live 8893 checks pass.
- The completed [RV32IM grouping and program scenarios](records/2026-10-23-rv32im-grouping-and-program-scenarios.md)
  replace flat arithmetic/extension views with structural groups and expand
  the ten M component recordings to 7–49 rows each. Three dedicated programs
  cover all M operations, memory/branch dependencies and divide/sign edges,
  with oracle-checked commits and retained timelines. The focused native,
  timing, migration/layout, 14 WASM example groups and four browser sessions
  pass, followed by a two-session floorplan recheck and current 8893 acceptance.
  The standalone MulDiv unit period is now 68 ticks; the core remains 94.
  The complete native and browser suites pass (2026-11-03); the game
  campaign was not run.
- The completed [RV32IM algorithms and inspection fixes](records/2026-10-23-rv32im-program-expansion-and-inspection.md)
  center EXECUTE in the pipeline, decode M instructions in memory views for
  structural/compact M machines and number programs 23–27. New fast-doubling
  Fibonacci and Euclidean GCD programs use real multiply/divide instructions,
  verify memory arrays and check retired M-operation counts. Eight focused
  native checks, six static layouts, alias/layout migrations, five WASM
  program exports and two browser sessions pass. The strict combined site
  and 8893 preview rebuilds pass, with eight routes and 26 exact asset hashes.
  No hardware/timing-table change, full suite or game campaign was needed.
- The completed [structural constant cleanup](records/2026-10-24-structural-constant-words.md)
  shares scalar ties and builds fixed buses from constant words across
  arithmetic/device wiring; SRAM/ROM response wiring also shares its zero
  source. Both 32-bit arithmetic datapaths have one zero-word source and
  14 children instead of 46. Step references show `<W>` and the menu shows
  their recorded `<4>` width. Focused native, unchanged timing, layout,
  native/WASM and browser checks pass, with the strict site and 8893 preview
  updated. Complete suites remain outside this selection.
- The completed [Device I/O hierarchy and layout review](records/2026-10-24-device-io-hierarchy-and-layouts.md)
  groups all twelve device scenarios into functional structural parts and
  gives the integrated system an explicit overview floorplan. The later
  [complete menu review](records/2026-10-24-scenario-menu-order.md) applies
  the overall component order while retaining these functional groups.
  Twenty-seven focused native checks, timing-table
  comparisons, sixteen static layouts, saved-setting migrations, twelve
  native/WASM comparisons and the device browser selection pass. Strict
  site/preview builds and final live system geometry checks pass on 8893;
  fourteen routes and 26 exact assets are verified. Full suites, expanded-core
  timing certification and the game campaign remain outside this acceptance.
- The completed [scenario menu review](records/2026-10-24-scenario-menu-order.md)
  orders all 26 groups and 219 visible rows from foundations/ALU/memories
  through RV32I/programs, RV32IM/programs and Device I/O, with developer
  circuits last. Explicit ranks replace browser alphabetization; names,
  aliases and saved identities are retained. Five focused catalog checks,
  strict packaging/preview builds and the complete live WASM menu check
  pass on 8893. The frozen long-game campaign continues independently.
- Games (§ 5.6, 2026-11-03): each game has a short version, a live scenario
  run with every check under **Computer System / Games** that reaches its
  key event in one or two presses on a 32 × 24 screen, and a long version, a
  computer player's session recorded at every frame and published in
  Compact and Visual with a machine save after every frame. The ten
  earlier fixtures, their recordings and gameplay record set were retired;
  see the closed [game scenarios](records/2026-11-03-game-scenarios-plan.md).
- Main memory (decided by the owner on 2026-11-09, done 2026-11-11): the
  games machines' 256 KiB main memory is the on-chip clocked SRAM, set up for
  the games' 4.5 ns clock (it answers one cycle after each request), instead
  of a zero-wait flip-flop memory that no real chip of this size has; FF and
  DRAM remain options (`memory=sram|ff|dram`). All machines are certified at
  4,254 ps (embedded); the § 5.6/5.7 results were rerun (then, on the
  chapter-5 bus: SRAM 1.28–1.32× FF's cycles, 5.3–5.7 cycles per
  instruction; since 2026-11-13 the pipelined bus is the default, see
  "In progress") and the six long games were
  re-recorded in Compact (5.9 h) and Visual (30.1 h) with the same frames.
  `PublishedSavesTest` fails when a change stops the published saves from
  fitting; the page then shows the recorded frames. The SRAM's analog
  intervals in `embedded` are placeholders. See the closed
  [SRAM record](records/2026-11-09-sram-main-memory.md) and
  [comparison](records/2026-11-08-games-machine-main-memory.md).
- The pipelined in-order bus (level 2 of the closed
  [bus record](records/2026-11-10-bus-interconnect-speedup.md)) is the
  games and accelerator machines' default since 2026-11-13, with the
  array multiplier; `bus=single` and `multiplier=iterative` select the
  chapter-5 machine.
- Current internal guidance is indexed in [docs/README.md](README.md).
  Historical plans, retired guides and completed reports are listed in the
  [archive index](archive/README.md).
- The completed [RV32I test and experiment evidence review](records/2026-10-13-rv32i-test-experiment-review.md)
  distinguishes current test coverage from dated campaign results.
- The completed [RV32I experiment results audit](records/2026-10-14-rv32i-experiment-results-audit.md)
  inventories all complete local campaign directories and the rerun boundary
  for current performance claims.
- The [structural-run feasibility review](records/2026-10-14-rv32i-structural-run-feasibility.md)
  estimates the 35 long branch checks as practical and full compiled-program
  structural sweeps as multi-day or longer on this host.
- The [current-source long branch rerun](records/2026-10-14-rv32i-branch64-structural-rerun.md)
  completed 35/35 oracle, expected-result and structural checks at certified
  FF periods of 166/80/100 ticks.
- The rewritten [§4.8 results report](../site-docs/rv32i/experiments.md)
  gives 497 completed current-source panel case/target rows: 420 broad FF
  cases, 35 long branches, 18 compatible FF/timed-memory pairs, seven focused
  program-20 memory pairs, three predictor-capacity cases and 14 checked-in
  ELF cases. Its [completed documentation record](records/2026-10-13-rv32i-test-experiment-documentation-update.md)
  covers the performance analysis. The [structure rewrite](records/2026-10-14-rv32i-results-structure-rewrite.md)
  organizes results by the §4.2 workload groups, with matching tables and
  interpretations together. The [earlier presentation record](records/2026-10-14-rv32i-results-presentation.md)
  documents four figures withdrawn by the [chart reset](records/2026-10-14-rv32i-chart-reset.md).
  The [chart implementation](records/2026-10-14-rv32i-chart-implementation.md)
  adds four replacement figures with all seven comparable FF targets visible
  in each core comparison. The former public clock-development narrative is
  in the internal archive. Full Embench uses older cycles, not a current run.
- The [three-core performance comparison](records/2026-10-14-rv32i-three-core-performance-comparison.md)
  interprets current branch and program-20 results alongside historical
  core-gap and compiled evidence, with their clock and source limits.
- The [Embench core comparison](records/2026-10-14-rv32i-embench-core-comparison.md)
  quantifies the completed 133-case historical full suite and nine reduced
  structural cases; the full suite has not been rerun at final clocks.

- The closed [general cache plan](records/2026-10-19-general-cache-plan.md)
  made the cache's behavior configurable: write buffer, write-back and
  write-allocate, a line-state store (up to 4,096 sets), and 1/2/4/8 ways
  with lru, plru, fifo or random replacement. `controller=behavioral` runs
  the controller's own gate list as one compact part, cycle-identical and
  4–7× faster. A 96-run behavior campaign is published in the §4.8 memory-systems results:
  a two-entry write buffer gives 1.18–1.57× and removes most of the L2
  penalty. Prefetch is deferred (one request at a time).
- The closed [memory chapter rewrite](records/2026-10-18-memory-docs-rewrite.md)
  covers `site-docs/memory/` (3.1–3.8). Its site build, browser and parity
  checks pass after deterministic gate order in the memory controllers
  (native and WebAssembly had listed parts differently) and figure label
  fixes. The closed [shared layout keys record](records/2026-10-19-shared-layout-keys.md)
  gave each internal structure its own saved floorplan; cache controller
  placements were regenerated.

- The closed [memory systems record](records/2026-10-20-memory-systems-section.md)
  added §4.7 Memory Systems: the advanced core's five memory arrangements
  (separate, shared through the arbiter, L1s, L2, both), each with a
  visualizer scenario. The results page is now §4.8, with one memory-systems
  section (arrangements × cache behaviors). §3.8 keeps the cache-alone
  access-pattern experiment.

- The closed [Device I/O architecture record](records/2026-10-28-device-io-architecture.md)
  built chapter 5 (it replaces the RV32IM and Device I/O chapters). A machine
  is a JSON description (`systems/*.json`) built by `system.computer`: buses
  of per-master routers and two-port arbiters, pass-through or registered
  bridges, a memory subsystem (§ 4.7's shared arrangements and the § 4.8
  experiments build on it too), devices on generated register-table front
  ends, a port checker for every link and an LED panel added by description
  only; guest headers are generated. The one-bus machine equals the retired
  fixed system cycle for cycle; two buses cost one cycle per device access, a
  registered bridge three. Every scenario opens in a named fidelity profile
  (`scenarios.json`); § 5 layouts and colours were reviewed. The machine
  runs and clock certificates were redone on 2026-11-02 after the last
  structural changes; the games and the machine comparison moved to new
  fixtures on 2026-11-03 (below). Status choices use word
  gates (2026-11-02). Checks: one full native suite run (15 stale failures
  fixed and rerun), targeted tests after each later change, and the web
  checks covering the changes. On 2026-11-03 the full native suite (607/607)
  and the complete browser suite pass (48 checks; `TickRecordingBrowserTest`
  skipped, as it needs an external capture), after 11 stale checks, two
  layout lookup gaps, a no-op shipped profile and the games page default
  were fixed.
  The closed [chapter completeness review](records/2026-10-29-computer-system-documentation-review.md)
  adds precise interfaces, reference code and generated timing rows. It also
  records narrower checker/register-test coverage and the configurations
  needing additional timing or execution evidence.
  Its [catalog follow-up](records/2026-10-29-computer-system-compact-availability.md)
  corrects explicit compact step/decode/coordinator availability.

- [Part II implementation](records/2026-11-13-part2-floating-point.md)
  (closed 2026-11-16):
  floating point is built, tested and measured (site § 7). A bit-exact
  reference (0 differences in 123 million results against the host);
  FP16/FP32 blocks and units generated from the format (adder,
  multiplier, FMA and its pipelined form with Volta's 4/6-cycle latencies,
  divide/square root, compare, classify, conversions), each with its gate
  list as compact form; RV32F in the five-stage core as an option
  (`rv32imf.core.educational-five-stage`); the Volta-faithful dot-product
  unit (reproduces the 11 published V100 probes) and the 4 × 4 × 4 tensor
  core; 29 scenarios with saved layouts; delay tables for every new
  compact form. Campaign 2: an int8 multiply-add does 13–26 times the work
  per gate and tick of the float units; FP16 with FP32 sums (Volta or
  IEEE) gives FP32's MNIST prediction on all 10,000 images (int8 −0.05 to
  −0.08 points); Volta's truncation makes long same-sign sums 26 times
  less accurate than an FP32 FMA chain. Part D: RV32F against software
  floats 29.5× on divide/square root, 13.4× on the MLP (RV32F's MLP 1.2×
  slower than the int8 one), 16.8× on matrix multiply; campaign 2 is
  complete. The units were rebuilt on 2026-11-15 (owner)
  from word gates and named step parts (same delays, gates within 1 %).
  Since 2026-11-16 the delay twin counts only the nodes a change walks
  (zero-delay wiring is read through), so all float and tensor units, the
  array multiplier/divider and the 4 × 4 systolic array are timed from
  their gates; whole cores stay on their tables by rule. Full suite 2026-11-14: 674/681, the six failures fixed and
  rerun; float, table, layout and timing checks rerun after the rebuild;
  the browser and parity checks pass (`FloatWasmParityTest`).

- [Part III stage 8: minimal SIMT core](records/2026-11-21-part3-stage8-simt-core.md)
  (closed 2026-11-22): the GPU's first hardware (site § 8). Lane units
  (`gpu.lane.integer`, `gpu.lane.fp32`, `gpu.unit.slow`, with delay tables
  and scenarios) and `GpuSimtCore` at (4, 2, 16), (8, 4, 32) and
  (32, 16, 32): one warp of the Pascal-style binary, one instruction at a
  time, with the reconvergence stack. Seven translated kernels leave GPU
  memory and every warp's retirements equal to the reference simulator's
  at compact, at Block and (W 4, two kernels) at gates; a warp state view
  (`GpuWarpStateView`) is checked after every retirement. The translator
  emits loop exits as guarded `BRK`. `GpuWasmParityTest` holds the GPU
  scenarios equal in the browser.

- [Part III stage 9: many warps](records/2026-11-24-part3-stage9-many-warps.md)
  (closed 2026-11-24): `GpuSubPartition` (site § 8.4) runs N warps of a
  block on one sub-partition: launch sequencer, instruction buffers, warp
  scheduler, the dependency barriers as a scoreboard, two register banks
  with one read port each, load/store and slow units working while other
  warps issue, `BAR.SYNC` across warps. Seven kernels and a barrier
  program match the reference simulator (dispatches per warp, GPU memory,
  final registers) on (4, 4, 2, 16) (compact and Block) and (8, 8, 4, 32).
  Latency hiding measured on `saxpy`: with one request in flight, more
  warps do not hide memory latency. For the owner: the register banks are
  flip-flops, not the SRAM banks the stage-8 decision named (reason in
  the record).

- [The GPU memory protocol](records/2026-11-24-part3-memory-protocol.md)
  (closed 2026-11-24) and [Part III stage 10: the SM's memory](records/2026-11-24-part3-stage10-sm-memory.md)
  (closed 2026-11-24): the sub-partition's data port is a tagged protocol
  with up to 16 requests in flight, answers in any order, every output
  from a register (site § 8.5; `saxpy` with memory 100 cycles away: 2,058
  cycles with 16 tags against 20,323 with one request at a time). The SM
  (`GpuSm`) joins one sub-partition, a 1 KB banked shared memory and a
  512-byte non-blocking L1 that merges a warp's misses to a line; nine
  kernels including the shared-memory reduction match the reference
  simulator; `conv3x3_relu` sends memory 81 requests instead of 1,280.
- [Part III stage 11: the full SM](records/2026-11-24-part3-stage11-full-sm.md)
  (closed 2026-11-26; site § 8.6): an SM of four sub-partitions
  (`gpu.sm.p4.n8.w8.l4.r32.t16.k2`) with the block barrier across them,
  atomics and the special-function unit; every kernel of the list except
  `wmma_gemm` matches the reference simulator on it. Tensor cores: `HMMA`,
  our fragment layout, `wmma` in the translator, and `GpuTensorUnit` on
  Part II's 4 × 4 × 4 core, in a 32-thread sub-partition and its SM, where
  `wmma_gemm` matches the reference simulator. Not built (this machine's
  memory): an SM of four 32-thread sub-partitions, and the tensor unit at
  gate level.
- [Part III stage 12: the GPU](records/2026-11-24-part3-stage12-gpu.md)
  (closed 2026-11-26; site § 8.7): `GpuDevice`, which has a command
  processor (block dispatcher, copy engine), two SMs, a crossbar (it also
  maps local memory), two L2 slices and two memory controllers. Four
  whole CUDA programs from a C++ host runtime leave host memory equal to
  the reference simulator's. Kept simple: register commands, instruction
  ports, a write-through L2, the host in C++ (not chapter 5's RV32 CPU),
  4-thread SMs. Step tables: 727 per profile, all three recomputed
  identical. This completes the owner's goal of 2026-11-24 ("proceed
  until 12"). Not run: the full suite and the WebAssembly checks.

## In progress

- [Repository reorganization](records/2026-12-26-repository-reorganization-plan.md)
  (open, 2026-12-26): phases 0 to 5 are written, on branch `reorganize`: three
  libraries, one list of cases (`cases/`), one program (`circuitsim`), one
  experiment runner whose records fill the pages, and long measurements that
  stop and resume. Being checked: the complete native suite, the comparison
  with the original code, and the site and browser checks. Then every
  experiment is run again and published.
- [Remeasurement after the changes since the experiments](records/2026-11-30-remeasurement-plan.md)
  (open, 2026-11-30): next, now that campaign 3 is done. Campaign 3 already
  reran § 6.6's four int8 CPU/16 × 16 runs and § 7.9's RV32IMF `fmatmul`
  and `fmlp` (identical cycles) and ran the full native suite. Left: the
  browser checks, cheap comparisons, then reruns of § 3.8, 4.8 and 5.7; full
  Embench depends on those checks. Part III stage 13 follows.
- [Future plan: storage, traps, virtual memory and data movement](records/2026-11-30-storage-and-virtual-memory-plan.md)
  (open, 2026-11-30): proposed, not scheduled, nothing built. A block device
  with DMA; CPU traps, interrupts, a small kernel, MMU/TLB and paging; a GPU
  host link, command queue, attachment to the computer system and address
  translation. The owner's open questions are in the record.
- [Owner's reading review](records/2026-11-28-owner-reading-review.md)
  (open, 2026-11-28): the owner reads the site from § 2 on; page problems
  found by their questions are proposed there and changed only on approval.
- [The Block fidelity and the GPU core in the visualizer](records/2026-11-22-block-fidelity.md)
  (open, 2026-11-22): Block is a preset (Gate, Logic, Visual, Block,
  Compact): Logic plus every named step as one compiled part. The GPU
  core is rebuilt in named steps with its own register and constant words
  (1,365 parts at Block for W 4), its scenario `gpu-simt-core` (an if/else
  splitting one warp) opens at Block, and the lanes and core are tested at
  Block. `gpu.simt-core.w32.l16.r32` (Volta's warp on 16 lanes) passes the
  seven kernels. WebAssembly: the site builds and the GPU scenarios equal
  native. Steps take stored delay tables (`ProvenStepDelays.*`,
  `--write-steps`/`--verify-steps`) and catalog compact parts their catalog
  table instead of proving them at load: the core loads in the browser in
  31 s (was 102 s). Open: the WebAssembly simulator needs about 2 GB for
  any Logic or Compact build (older than this work; grows with link
  optimization). The full suite not run.
- [Part III stage 7: software foundation](records/2026-11-20-part3-stage7-software-foundation.md)
  (open, 2026-11-20): the starting kernel list is agreed (ten kernels from
  vector add to MLP/CNN inference; it can and will grow). The instruction
  set follows Volta's real rules (128-bit instructions with compiler-set
  stalls and dependency barriers); two binaries, Pascal-style for stage 8
  and Volta-style for stage 13 (replaces D6), in one format. Facts checked
  against Jia et al. 2018 and the Volta Tuning Guide. The ten kernels are
  in `tools/gpu/kernels/` and compile with `clang-18` to 67 PTX forms
  (results not yet checked); the instruction set is drafted in
  `docs/reference/gpu-instruction-set.md`. 2026-11-21: the encoding (Volta's
  field positions where known; Volta's FFMA word reproduced bit for bit),
  assembler and disassembler are built (`include/gpu`, `GpuAssemblerTest`
  passes), and the reference simulator runs the Pascal-style binary with
  the dependency check (`GpuReferenceSimulatorTest` passes). Stage 7's
  software is done (2026-11-21): Volta-style reconvergence, a PTX
  interpreter, the PTX translator (`gpu_translate`) and the build path;
  nine of the ten kernels run from CUDA source in both binaries, equal to
  the interpreter and to a host build (`GpuKernelListTest`); `wmma_gemm`
  runs since stage 11's tensor unit (2026-11-25), against a host model. Next: stage 8, the minimal SIMT core in hardware.
  (A two-GPU plan with an AMD GPU first was chosen and reverted on
  2026-11-21; AMD stays a possible later option.)
- [Documentation revision](records/2026-11-18-documentation-revision.md)
  (open, 2026-11-18): every component page has LaTeX formulas, one
  self-contained C++ example and a real behavioral section, checked by
  `DocumentationStyleTest` and `DocumentationPartFactsTest`. Waiting for
  the owner's review.

- [GPU and AI accelerator roadmap](records/2026-11-09-gpu-and-ai-accelerator-roadmap.md):
  Parts I and II built (Part I below; Part II, closed, above). Goal: a
  Volta-shaped GPU (compute, then graphics) at reduced, parameterized size with every real component,
  running CUDA kernels through PTX and our own translator into a SASS-like
  instruction set. Order in 14 stages: Part I, an integer TPU-style
  accelerator on the chapter-5 computer; Part II, floating point, RV32F and
  the tensor core (site chapter 7); Part III, the GPU from software
  foundation to several SMs, then per-thread program counters and graphics
  (site chapter 8). Three experiment campaigns, at the end of each part,
  compared with published Volta figures. Part III decisions D1–D9
  agreed 2026-11-18 (32-bit pointers, separate GPU memory, stage 7 split
  into 7a/7b/7c, a memory-protocol stage before stage 10). Next: the
  compact SM parts on host values (measured on a warp's FMA lanes), then
  stage 7a.

- [Part I implementation](records/2026-11-10-part1-accelerator-implementation.md):
  the integer accelerator is built, tested and measured (site § 6).
  Campaign 1 (unit runs rerun 2026-11-17 after the fixes below), 16 × 16
  unit against the CPU alone (SRAM, cycles): matrix multiply 168×, CNN
  88×, MLP 20×; the array is busy only 5–20 % of each layer, so data
  movement limits the unit. Follow-up jobs done 2026-11-13:
  the pipelined bus and array multiplier are the machines' default (the
  parts keep the one-request default, so § 3–4.8 are unchanged); DRAM
  retention is 64 ms in every profile; the compact systolic array keeps X
  where its gates do; clock certificates for the games and accelerator
  machines (`ComputerSystemTimingTest`, `AcceleratorMachineTimingTest`):
  4,254 ps on SRAM and DRAM after three changes to the core's requesters.
  Not certified: FF memory and the two-bus machine on the pipelined bus
  (a state-dependent combinational cycle); the unit machines are
  certified since 2026-11-17 (below). FF
  without caches also does not keep 4.5 ns in simulation (setup violations
  up to 5.4 ns; § 5.7's FF runs use 5.5 ns). The § 5.6–5.7 short-game
  results were rerun on the new default (26–32 % fewer cycles on SRAM,
  4.1–4.4 cycles per instruction); the long games were not re-recorded
  and replay on the chapter-5 machine. Open: a two-deep router (to hide
  SRAM's wait).

- [Visualizing the GPU in depth](records/2026-11-19-gpu-visualization.md)
  (open, 2026-11-19; analysis, nothing built): owner chose a behaviour view
  (warps, masks, scoreboard, memory queue) as the main view, linked to the
  circuit; no tiny gate-level GPU for now. The long games' method (saves,
  recompute in the page) carries over; to add: a native behaviour trace for
  the whole kernel, saves in a shared runner (now only in the games
  runner), and a unit replay that opens one unit at gates driven by its
  recorded pins. Awaiting owner answers.
- [Part III simulation budget](records/2026-11-17-part3-simulation-budget.md)
  (open, 2026-11-17): the parts of an SM measured one at a time
  (`gpu_cost_probe`). With today's compact float units (compiled gate
  lists) a Volta-shaped SM would run about 1–2 cycles per second; the
  smallest gate-level SM would be about 250,000 parts, 2.5 times what a
  browser opens. GPU kernels will need recordings, and the SM's compact
  blocks must compute on host values once per edge first (estimate:
  50–150 cycles per second, not measured). A middle level, Block (each
  unit's named steps as single parts), is prototyped: equal to gates on
  every unit tried, 30–600 times fewer parts, Compact's speed; adopted as
  a level by the owner (2026-11-20; which parts are single parts is chosen
  per GPU unit), not yet a visualizer preset. 2026-11-18: the speed step measured on FMA lanes
  (`gpu_lanes_probe`): a host-value lane equals the gates cycle for cycle
  (1,005 cycles each, FP32 and FP16, special operands) and runs about 750
  times faster than today's compact FMA; the SM estimate becomes about 43
  cycles per second (95 without the ALU's timing twin), limited next by
  register files and ALUs. One part per warp is slower than one per lane
  (engine cost grows with the square of a part's pins). Not checked:
  unknown inputs, mid-run reset, saving. 2026-11-19: the compact register
  file (about 44,000 cycles per second, was 6,800) and the engine's delay
  bookkeeping (now only the changed inputs; a 32-lane part 437 → 3,984)
  were fixed, and a host-value tensor core equals the gates (2 × 2 × 2) and
  the compact list (4 × 4 × 4) at 48,947 and 14,845 cycles per second
  (today 63.5 and 8.9). PartDelayTablesTest and 19 quick timing tests pass;
  after the engine change DelayRuleTest and DelayRuleStrictSettlingTest
  passed; SettlingBoundTest hit its 2.5 GB memory cap and **has not
  completed**; the full suite was **not run**. Compact speed work is paused: the owner wants the
  GPU's components visualized in depth first (how, still to decide).
  2026-11-19 audit of the behavioral models: delay tables, twins, host
  values, gate lists, Block steps and declared state all serve the GPU
  unchanged; owner kept the `known-binary` domain (no X fix), and GPU
  host-value parts will be declared the same way. 2026-11-20: on the ALU, FP16
  FMA and FP32 add, table-only outputs arrive about twice as late as the
  gates settle (twin: 12–20% late), same final values, 0 rule breaks
  (DelayRuleTest per part). Owner deferred the behavioral
  decisions; GPU parts are built as parts are today.
- [Fixes after the evaluation](records/2026-11-17-part1-part2-fixes.md)
  (open, 2026-11-17): the four "must fix" items are built. M2: compiled
  and random programs for the RV32IMF core and the machines' RV32IM core,
  a gate-level run and a cancelled divide; they found and fixed a deadlock
  (a float reader directly behind its load). M3: the tensor core in two
  stages, 152 ticks within the CPU's 160. M1: every SRAM/DRAM accelerator
  machine certified at 4,254 ps (pipelined requantizers; a plain arbiter
  where the core and the DMA share the memory). M4: the copy engine moves
  up to a word per step. Campaign 1's unit runs were rerun (§ 6.6): all
  reference outputs, 16 × 16 speedups 168× / 88× / 20×. Saved layouts,
  the Pages build and the affected browser checks pass. Not yet run: the
  full suite, `TensorCore4ScenarioTest` (needs over 2.7 GB) and
  `PartDelayTablesCompleteTest` (over 2.3 GB); `VisualizerScenarioCatalogTest`
  passes but needed 247 s against its 240 s limit on a loaded host. Five
  scenarios added for components that had none (`requantizer-pipelined`,
  `dot-product-pipelined-2`/`-4`, `float-register-file`, `rv32imf-core`),
  with layouts, pages and browser checks. The
  "should fix" items (S1–S9, H1–H3) follow.
- [Evaluation of Parts I and II, and review of the Part III plan](records/2026-11-16-part1-part2-evaluation.md)
  (audit, no code changed): both built parts do what their records say and
  no published number is wrong. Four items to fix before the GPU builds on
  them: the accelerator machine has no clock certificate on its default
  bus and needs 5,518 ps on the chapter-5 bus; the RV32IMF core is
  verified by one 30-instruction program without a branch, on compact
  children; the tensor core's 262-tick period exceeds the CPU's 160; the
  matrix unit's copy engine (one byte per cycle, one byte per write
  request) sets every campaign 1 result. Nine smaller items and three
  record or page items. Part III plan: the order is sound and `clang-18`
  emits 32-bit PTX (tensor-core instructions included) with no NVIDIA
  file; five things are unsettled: a simulation budget (one Volta-shaped
  SM estimated at 10–40 cycles per second), stage 7's instruction-set
  decisions and kernel list, an oracle with no GPU, a memory protocol
  with more requests in flight, and one binary across the change to
  per-thread program counters. Awaiting the owner's choice of what to do
  before stage 7.

- [Replayable recordings](records/2026-11-06-replayable-recordings.md): a
  whole machine saves and restores exactly (`circuit::state`); the six long
  games are published in Compact and in Visual with a save after every frame
  (35 MB and 89 MB of saves, re-recorded on SRAM on 2026-11-10/11, all
  version 2), and such a recording opens in the page's simulator: frames by
  the frame bar, events by ▶ and Play, memory (and in Visual the registers)
  inspectable. Open: ◀ cannot go back past a frame's start.

- [Word grouping review](records/2026-10-28-word-grouping-review.md) and
  [behavioral gap review](records/2026-10-28-behavioral-gap-review.md):
  implemented. Repeated one-bit parts in the RV32I ALU, Chapter 2 shift,
  compare and result units, memory read and payload muxes, caches,
  sequencers, decoders and the pipeline's comparators now use word gates
  (any width 2–32) and word muxes with the same gates; compact forms exist for
  the RV32I ALU's six parts, and a generic compiled gate-list form serves 33
  listed contracts when a profile asks for it exactly. Every delay table is
  unchanged except the new ones; the complete delay-table verification passes
  in all three profiles (2026-10-29). Layouts are migrated: the full static
  check finds 0 problems in 374 scenarios and the layout tests pass. The full
  native suite passes (2026-11-03).
- [Visualizer: explorer tree and fidelity](records/2026-10-28-visualizer-fidelity-pictures.md):
  the explorer tree is the planned fidelity (expanded = structural,
  collapsed = behavioral, Apply & Run rebuilds to match; badges show the
  built fidelity); the canvas follows the tree at once for built parts, and
  parts that exist only after Apply are previewed in gray (build-only C++
  preview). On the 8893 preview. The running visualizer never writes
  `layout.json` (port 8765 retired); browser layout saves store only edits;
  two hover-picking bugs are fixed. Device View returns as a separate canvas
  toggle, initially off: show only outermost visual abstractions regardless
  of fidelity, preserving the session, timeline, draft and layout. With it
  off, behavioral parts retain their visual abstractions. All component
  outlines are solid; the explorer S/B badges identify fidelity. Focused
  device/memory-cell checks, the updated explorer/recorded-circuit browser
  checks on 8893 and the feature's strict site build pass.
  The complete browser suite, `VisualizerWasmBrowserTest` included, passes
  (2026-11-03).

- [Non-device improvement plan](records/2026-10-27-non-device-improvement-plan.md):
  the owner-selected order is test sweeps, then the `Logic` adapter fix, then
  word-wide gates with a gate-symbol visual, with engine work alongside
  (run-time pin width included). Done: phase A (test sweeps), B1 (Logic
  adapters for non-device recipes), C (24 word gate families with a gate-symbol
  visual, used for the M units' inversions; tables 809 → 833, existing entries
  identical in all profiles) and exact engine steps: adapter pin caching and env
  lookups (2–21% less CPU on gate-level tests), inline queue keys, allocation-
  free no-op wire updates, cached sink routes and the incremental clocked twin
  (equal to the old twin on 72,000 steps; `DelayRuleTest` passes). One paired
  A/B/B/A block per test: gate-level tests 21–33% less CPU, the compact 32-bit
  M unit 59% less, the five-stage core test 4.4% less; a one-byte `LogicValue`
  adds about 2%; typed fanout copies up to 6.6% more. On the record's Visual
  guest (2,000 cycles) execution falls 36% against the frozen 2026-10-26
  baseline (1.04 M → 1.56 M events/s); the 10 M events/s target remains open.
  Twelve key tests also pass in the WebAssembly test runner, and a native
  browser check confirms word gates draw closed and open on selection; the
  browser WASM module and web parity tests are not rebuilt. B2 via `AddSub`
  was rejected for changing core timing; word gates in Chapter 2 components
  are now used too, after the owner made the bus splitter zero-delay in `unit`
  (it already was in the realistic profiles): `embedded`/`desktop` tables are
  byte-identical, `unit` was regenerated and re-certified in two table passes (cores 142/68/80,
  RV32IM 84). All 373 scenarios pass the static layout check.
  D2 (run-time pin width) is done: values of 1–64 bits are packed in two
  words, one wire event class serves every width, and the fixed width list is
  gone. The broad non-slow native suite passes 362/365; the three failures
  predate D2 (`DeviceParametersBindingsTest` from the uncommitted device work,
  two visualizer palette/profile tests), and `DelayRuleTest` passes. Test-level speed is unchanged within
  noise (load 3–4); the Visual guest is 2% faster with 12.5% more events.
  The `unit` tables needed a second pass (the first proved parts on stale
  storage tables): 117 entries fell, a third pass is identical, and the
  advanced core's certificate is now 80. The last unused splits (inside the
  multiply/divide steps) are removed. Pooled events are in: the Visual
  guest runs 6.3% faster with the same events (1.98 M events/s). The WASM
  rebuild passes 16 runner tests; all 161 example groups verify and the
  strict site build passes; native/WASM parity passes 16 of 16 (all ten
  recorded guests exact) after two stale test expectations were fixed; the
  three visualizer browser checks pass (one after updating word-gate
  component counts).
  Still open: the published §4.8 results at the old `unit` periods (owner
  decision). The full native suite passes (2026-11-03).

- [Device architecture review](records/2026-10-27-device-architecture-review.md)
  and [Device I/O and bit-adapter review](records/2026-10-27-device-io-review.md):
  their findings (fixed map, hand-wired system, no bridge, legacy adapters in
  device recipes) are addressed by the Device I/O architecture above; the
  device recipes now use the minimal adapters in their new parts. Interrupts,
  DMA and trap handling remain outside the scope. Both records stay open
  until the architecture record closes.

- [Test strength review](records/2026-10-27-test-strength-review.md): the
  audit of 464 registered tests found thin 16/32-bit word arithmetic
  (`ParallelPrefixAdderWidth16Test` has 8 cases), gate-level multiply/divide and
  small RV32I control blocks. Phases 1–4 are done: adder, ALU and RV32IALU
  sweeps, fully gate-level M units (`MulDivGateLevelTest`, slow), forwarding/
  hazard enumeration and ROM extras, each catching a deliberate fault that the
  old tests miss, plus a fix for a pre-existing catalog ownership conflict.
  Focused CTests pass; the full suite, WASM and strict site build were not
  run. Bus/router sweeps are deferred with Device I/O.

- [Engine performance investigation](records/2026-10-26-engine-performance.md)
  (its tools, `tools/engine-performance`, were deleted on 2026-12-26 and remain
  in Git at `45ea95d`):
  primitive gate input caches with immediate invalidation and headless value
  reuse pass a full isolated native rebuild, thirteen focused native checks,
  full-tick decoding and exact stored-delay comparison. Earlier private wire
  and selected-file compiler comparisons show roughly 3% lower CPU in limited
  stable brackets; wire allocation requests fall 32%.
  Stateless memo gets no hits, guarded clocked memo gets 0.3% and adds allocations;
  both are rejected for this workload. Timing scratch reuse has negligible
  allocation impact. Production remains at the cache-enabled baseline.
  Ordered-mask incremental clocked twins now skip 66.1% of modeled evaluations
  with about 79 KiB cumulative metadata. The latest phase passes 58 focused
  checks, 82 guests and 41 golden-matching traces. Stable `-O1` guest blocks
  show 4.9% / 4.2% lower CPU without/with capture, but there is only one stable
  block per mode; all `-O2` blocks are unstable. Large register-kernel gains
  are separate from whole-engine throughput. These remain private prototypes;
  broader fallback/workload/WASM validation and integration are pending.
  Other candidates are typed propagation, behavioral execution routes and
  bounded event reuse. Hybrid scheduling needs equivalence work; the old
  bucket prototype regresses sparse queues 2.2–3.4x. Lossless verification
  archiving preserves evidence with about 2.36 GiB net disk savings.
  Latest experiment peak RSS is 262 MiB with no experiment OOM/swap.
  Broader workload/WASM validation and 10 million events/second remain open.
  Live modules/recordings and the stopped gameplay queue are preserved.
  The 2026-10-27 review puts native cost at about 1 µs CPU per event,
  10–12× from the target; measured allocation savings explain only a few
  percent. It lists new exact-cleanup candidates and a six-phase plan with
  seven pending owner decisions. No new measurement was run.

- [FF controller startup](records/2026-10-21-memory-controller-startup.md):
  initialization preserves provisioned images in structural, fused and mixed
  profiles. Current native startup and all three large SRAM subarray/clocked/
  contract checks pass; the latter peak at 764,540 KiB RSS. Current WASM
  acceptance is in progress.

- [Compiler memory prerequisites](records/2026-10-21-delay-table-compile-memory.md):
  optional table partitions and split binding registrations build within the
  local caps. The preceding checkpoint preserved the 175-name legacy Python
  snapshot and five later additions, with three new exports. The ALU interface
  change intentionally replaces its configuration API. Current native/WASM
  timing snapshots match at 809 entries per profile, and all 156 current
  example groups regenerate in isolated processes; see the ALU record above.

- [64-bit simulation time prerequisite](records/2026-10-21-simulation-time-width.md):
  explicit ticks, checked scheduling, wide histories and exact JS transport
  pass focused native/Python/WASM checks, including device runs above 2^53
  and 2^63. The full current-source suite is not claimed.

- [RV32IM and device foundation implementation](records/2026-10-20-rv32im-phase0-3-implementation.md)
  implements phases 0–3 of the [adopted roadmap](records/2026-10-19-device-io-games-plan.md#rv32im-scripted-roadmap).
  The separate M pipeline and structural device contracts retain the existing
  RV32I families and recorded playback. Current scoped core/device/transport
  checks pass; full milestone acceptance is tracked above. There is
  no longer a Git worktree. No live viewer module was overwritten.
  See the [foundation contract](reference/computer-system.md).

- [Realistic leaf delays and gate-level memory control](records/2026-10-16-realistic-timing-plan.md),
  executed on branch `realistic-timing` with a [progress log](records/2026-10-16-realistic-timing-progress.md):
  phases 1–6 are done. Leaf delays come from a timing profile (`unit`, the
  default for tests; `embedded` 65 nm and `desktop` 32 nm, 1 tick = 1 ps)
  with inertial gate delay and per-profile delay tables at a fixed point. All
  memory controllers are gates, the devices time themselves, and compact
  forms take their timing from the gates; the delay rule passes in the CTest
  configuration. External DRAM (SDR SDRAM for `embedded`, DDR4-3200 for
  `desktop`) and NOR flash use datasheet intervals; the experiments' on-chip
  SRAM (`--memory sram`) is a clocked macro (the future cache bank), with the
  asynchronous chip kept as `sram-async`. Endpoints take requests from
  registered state only, so every memory, the FF reference included,
  certifies at the core's own clock (4,104 ps `embedded`, 2,858 ps
  `desktop`). A core sweep (all cores, predictors and programs, every memory
  the cores accept) verified 306 runs. Residuals, reported and not tuned: the
  clocked macro is 3.1× CACTI at 512 B; DRAM end-to-end latency is +23–33 %
  over a counted controller (one synchronizer edge per command). Cycle counts
  differ from the published ones, which hold at tag `timing-legacy`. The owner
  directed realistic memory models that are not tuned to favor caches.
  The STM32F7 system check is a plausibility estimate from secondary
  sources (RM0385 itself could not be read here): the DRAM row hit fits,
  closed and conflicting rows are 1–5 cycles high, as already recorded.
  Tick-driven tests (CacheReadTest, MemoryDeviceTimingTest,
  MemoryEndpointTimingTest) are `unit`-only. Phase 7: the cache looks
  up every way at once in directly driven banks (L1 hit two cycles, 7a), and
  burst reads (op 4) exist end to end (7b): SRAM, ROM and DRAM endpoints
  return a line from the requested word, and the cache fills lines with one
  burst (`fill=burst`). The cache experiment has run (exploratory, not
  published): Step 1 holds in both profiles (L1 hit 2, L2 hit 8, DRAM 8–22
  cycles); standalone S0–S2 and locality traces (sequential access 2.5×
  faster than row-hopping without caches, about 5× with an L1; caches slow
  down access with no spatial locality); the five-topology CPU panel and
  pointer-chase, all 40 runs verified: the L1 pair is 3–4× faster than the
  shared uncached bus, the L2 alone nearly as fast, and the L2 under the L1s
  2–8 % slower (write-through through two levels). The safe-clock analyzer
  now certifies every topology (A, B, C-ID, D-0, D-ID) at the core's clock
  (4104 / 2858 ps), the clock the campaign used: the caches hand their clock
  on through zero-delay wires, which the analyzer accepts, and the arbiter
  no longer gates its clock. Below that clock the setup checks report the
  cache's late inputs (389 at `embedded` 3300 ps for C-ID). Phase 8 under way: the gate-level clocked
  SRAM macro's write disturb (a finished write's drivers and word line still
  on when the next access's address arrived) is fixed by sizing its settle
  line; compact and gate-level banks agree again. The visualizer chooses the
  timing profile (native and WebAssembly). Final full native suite under
  `unit` at `dff56d5`: 467 of 470 (the three `site-docs` checks, since
  rewritten); all 13 browser smoke checks pass (run one at a time in a
  memory-capped scope). The suite is a `unit` suite by design; realistic
  profiles are covered by `RV32IProfileSweepTest` and other profile-selecting
  tests. The documentation phase is done (the memory chapter record above).

- [Future steps plan](records/2026-10-14-future-steps-plan.md): current CPU,
  memory and viewer boundaries assessed against interactive games, a
  general-purpose GPU and AI accelerators. The owner chose cache work,
  then games, then AI accelerators; GPU and accelerator planning now
  continues in the roadmap record above. Scalable FF timing is address-independent within one
  configuration; DRAM latency depends on row state and refresh.
  The owner selected RV32IM and predetermined device input first. The
  adopted roadmap starts scripted games with 2048, then Sokoban, Snake,
  Pong and Tetris, after the integrated machine and capture adapters. See
  the [device/game roadmap](records/2026-10-19-device-io-games-plan.md#rv32im-scripted-roadmap).

- [Cache system plan](records/2026-10-14-cache-system-plan.md): the
  standalone `Cache<W>` for W=8/16/32 and the five-topology cache campaign,
  published in [3.8](../site-docs/memory/cache-experiments.md). The L1 pair
  gives 3–4× over shared uncached DRAM; with write-through caches, adding the
  L2 under the L1s is 4–8 % slower in three of four workloads. The cache's
  current settings are those of the general cache plan above. There is no cache coherence; the new device platform
  routes MMIO outside caches. The two-port arbiter is documented in §3.5.3, and
  shared code and data images that overlap are refused.
- [Behavioral delays and the memory clock-edge rule](records/2026-10-12-behavioral-delays-and-memory-clock-edge.md):
  code and checks are done locally and not pushed. Published results for
  the selected SRAM, DRAM, ROM and NOR-flash workloads have been rerun; other
  configurations remain outside that measured panel.

- [Documentation audit](records/2026-10-13-documentation-audit.md): public
  component behavior and inventory corrections are checked. Behavioral delay
  and clock-contract descriptions now reflect the current implementation;
  public landing/visualizer pages and minor non-component findings remain
  open. The RV32I results page is tracked in the separate record below.


## Open items

- The 18-case timed-memory panel gives current results only for its selected
  compatible workloads and advanced/two-bit setting; other memory/core/policy
  combinations need separate checks before claiming their performance.
- The delay record flags advanced/FF measurements at period 98, while the
  current certified period is 100. This audit found no completed
  campaign at 98; identify the original measurements
  before revising that published claim. Verify unchanged cycles before
  scaling modeled time.
- The current broad FF panel completed 420/420 cases on `448e4e3`, while the
  full 19-workload Embench result is projected from historical cycles and
  still needs a current-source rerun to become a measurement.
- A prior full native suite passed after a clean rebuild at `448e4e3` (451 of
  451). The latest non-Embench native invocation accounted for 450 tests
  across a 449/450 sandbox run and a separate 1/1 retry outside the sandbox.
  The current focused Pages/WASM build and memory endpoint browser check pass
  on the uncommitted cache work. The full native and browser suites have not
  been rerun for this worktree.
