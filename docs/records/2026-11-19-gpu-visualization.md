# Visualizing the GPU in depth: what recordings can reuse

Started: 2026-11-19. Status: open (analysis; nothing built). Code state:
`alpha` at `2785081` plus the uncommitted Part I/II fixes and Part III
budget work ([budget record](2026-11-17-part3-simulation-budget.md)).
Source: owner, 2026-11-19: "more interested in visualizing the GPU
components in depth than raw compact mode".

## Summary

The owner chose both views linked, with the behaviour view (warps, masks,
scoreboard, memory queue) as the main one, and no tiny gate-level GPU
for now. The long games' recording method (a machine save after each frame,
the browser simulating on from the nearest save) carries over to a GPU
almost unchanged in its engine and viewer parts. Three things must be added
or changed: a GPU runner with saves (today's save plumbing lives in the
games runner), a behaviour trace recorded natively for the whole kernel
(nothing like it exists; the browser can simulate only short windows), and
a way to open one unit deeper than the recording was made at (saves fit
only the exact build they came from). Recommended: an architecture trace
plus saves at fixed cycle intervals at Block, and a "unit replay" that
opens one unit at gates driven by its recorded input pins.

## 2026-11-19 — Owner decisions

- Both views, linked; the behaviour view is the main one.
- No tiny gate-level GPU configuration now; design it when it is needed.
- Asked for: how recording was done before, how it applies, and whether
  it must be updated (this record).

## 2026-11-19 — How recording works today

Read from `docs/reference/machine-state-saves.md`,
`docs/reference/recorded-circuit-checkpoints.md`, the
[replayable recordings record](2026-11-06-replayable-recordings.md) and
source (`include/runtime`, `include/visualizer`,
`include/components/capabilities`).

Three forms were built, in this order:

| Form | What is stored | Cost measured | Used now |
| --- | --- | --- | --- |
| Checkpoints (`circuitsim-circuit-recording`) | every pin and wire value, plus device and register observations, at each PRESENT | bounded to 24 MiB / 64 checkpoints per part | only as frames for Play |
| Every tick (`circuitsim-tick-recording`) | every signal change, chunked, gzip | about 5.7 KB per cycle in Visual (about 12 GB for Pong) | no published game |
| Saves and recompute (game sessions) | the whole machine state after each frame; the browser restores the nearest save and simulates on | 38 KB (Compact) / 90 KB (Visual) per save; 35 / 89 MB for six games | all published long games |

The third form works because the simulation is deterministic: store the
causes (program, inputs, a state now and then) and recompute the effects.
Its parts:

- **Engine, generic:** `circuit::state::saveMachine/restoreMachine` save
  any tree whose leaf parts all declare `stateSupport()` (`Stateless` or
  `Saved`); an undeclared part fails by name. A restore refuses a different
  structure (counts plus a hash of names, types and pin widths).
- **Runner, game-specific:** `runRecordedGuest` (`RecordedGuestOptions`:
  `save_at`, `on_save`, `resume`, `resume_in_place`, `stop_after_cycles`)
  wraps the machine save with its own checks: the ISA reference, device
  model, input cursors, PRESENT frames. `runAcceleratorGuest` (chapter 6,
  chapter 7 machines) has no saves at all.
- **Session, game-specific:** `GuestScenarioTest::gameAdvance`, `gameJump`,
  `gameFastForward`; `VisualizerSession::gameAdvanceJson/gameJumpJson`
  return the timeline as a change.
- **Viewer, mostly generic:** the frame bar (jumps restore a save), the
  event bar (what was simulated since), ▶ simulating on at the end, a
  rolling history window. The Fidelity menu switches to another recording
  of the same game, made separately at that fidelity, at the same frame.
- **What a panel can show:** the canvas (any part opened or closed), the
  inspectors for parts with a capability view (`RegisterStateView`,
  `MemoryStateView`, `MemoryActivityView`, `FrameStateView`) and a fixed
  list of device kinds by type name (`DeviceInspector.cpp`: display,
  keyboard, console, LEDs, timer, queue, bus). `RV32IPipelineStateView`
  exists but only tests read it; no architecture-level panel (pipeline
  diagram, timeline) exists in the visualizer.

Measured limits that matter for a GPU (all from the games):

- History costs about 360 KB per simulated cycle in Visual (26,833
  components); a browser window is about 1,000 cycles, under a minute.
- Visual simulates 12–16 cycles per second in the page, with or without
  history; a seek far into a frame costs about 1 s per 13 cycles.
- Most of a save is the gate-list timing twins' state (about 7.5 KB per
  32-bit compact register), not the values on wires (7 KB compressed for
  the whole machine).
- Play by event in Visual moved about 174,000 values per step (0.75 s),
  so Play was changed to step events and simulate on, not to animate frames.

## 2026-11-19 — Applying it to a GPU

**What carries over unchanged.** The save format and its declared-state
rule; restoring into a fresh build; simulating on in the page with history;
the frame bar and event bar; the canvas, opening parts, the register and
memory inspectors; publishing saves with an index and a test that the
published saves still open (`PublishedSavesTest`).

**What a GPU breaks.**

1. *No frames.* The games had PRESENT; a kernel has none. Frames become
   saves at a fixed cycle interval plus named moments (kernel start and end,
   barriers, a warp finishing).
2. *The browser cannot show a whole kernel.* At Block an SM is estimated
   (not measured) at about 65 cycles per second natively with the ALU's
   twin, several hundred without; the page is 2–3 times slower. A
   million-cycle kernel is hours natively. A window of a few hundred cycles
   is what the page can recompute, so the main view cannot come from
   recomputation alone.
3. *Save size.* An SM holds 256 KB of registers (64 K × 32 bits) plus shared
   memory; with timing twins on compact parts a save would be several MB.
   Without twins (the host-value parts have none) it is about the
   architectural state, a few hundred KB compressed. Saves every 1,000 cycles
   of a million-cycle kernel: about 1,000 saves, a few hundred MB: fine
   locally, too much to publish many kernels.
4. *Deeper than recorded.* A save opens only in the build that made it.
   Today "another fidelity" means another full recording; running a whole
   kernel with even one sub-partition at gates would be far below one cycle
   per second.

**What must be added.**

- **A behaviour trace (new).** Native, every cycle, small: per warp its PC,
  active mask, state (ready, waiting on scoreboard, on memory, at a
  barrier, done) and the instruction issued; scoreboard bits; memory
  requests in and out. Order of a few hundred bytes per SM cycle before
  compression (estimate). Read through capability views on the parts
  (`WarpStateView`, `ScoreboardView`, `MemoryQueueView`, like
  `RegisterStateView`), so the same trace comes out of any fidelity, and a
  test can require that (Block against Compact against gates on a small
  kernel). The main view draws the whole kernel from it with no simulation.
- **Saves through a GPU runner.** Move the save plumbing (`save_at`,
  `on_save`, `resume`, `stop_after_cycles`) out of the games runner into a
  generic machine runner, so the GPU runner (and the accelerator runner)
  gets it; declare every GPU leaf part's state.
- **Linking.** Clicking a moment in the behaviour view restores the nearest
  save and simulates to that cycle with history; the canvas and inspectors
  then show that moment (the game session's jump plus fast forward, already
  built). Selecting a warp or a lane in the behaviour view selects its
  hardware on the canvas, and the reverse.
- **Behaviour panels in the viewer.** A warp timeline (rows = warps,
  columns = cycles, colour = state), a mask view per issue, the scoreboard,
  the memory queue; all reading the trace for the whole kernel, and the
  live capability views inside a recomputed window.

**Opening one unit deeper: unit replay (recommended over cross-level
saves).** Inside a recomputed window every pin of the unit has history.
Build that one unit alone at gates (a single family, as a component scenario
does), drive its inputs from the recorded pins, and compare its outputs with
the recording:

- Pipelines with no long-lived state (FMA lanes, the tensor core, the ALU)
  reach the right internal state after their latency in cycles of driven
  inputs (4 cycles for the pipelined FP32 FMA, 6 for FP16), so no state transfer is needed:
  start the replay a few cycles early.
- Stateful units (register file, scheduler, memory queue) need their state
  seeded from the contract's state (a `RegisterStateView` image), which
  needs a setter per family; or the unit stays at Block.
- Equality of the replayed outputs with the recording is checked and shown,
  so a difference between the levels is visible, not hidden.

A cross-level save (a Compact save restored into a build with one subtree at
gates) would need a mapping of every part's internal state between
implementations; the unit replay avoids it.

## 2026-11-19 — Must the previous version be updated?

- **Engine saves:** no change; extended only by new parts declaring state.
- **Games runner and session:** refactor without behaviour change (the save
  plumbing becomes shared); the published game saves must still open
  (`PublishedSavesTest`, `GameReplayBrowserTest`).
- **Every-tick recordings and checkpoints:** not needed for the GPU; keep
  as they are.
- **Viewer:** extended (behaviour panels, the link, the unit replay), not
  replaced; the frame bar takes cycle intervals and named moments as well as
  PRESENT.

## 2026-11-19 — Is a recording needed at Block?

Owner question. It depends on how many cycles are to be watched, not on
the level. Per SM cycle, from the measured parts (estimates for a whole SM;
the page taken as 2–3 times slower than native):

| SM built as | Native | In the page | 10,000 cycles in the page |
| --- | ---: | ---: | ---: |
| Block today (steps run compiled gate lists; 64 FMA lanes about 0.3 s per cycle) | about 3 cycles/s | about 1 | about 3 hours |
| Block with steps on host values (not built, not measured) | tens to a hundred? | | |
| Compact on host values (2026-11-19 estimate) | about 65; several hundred without the ALU twin | about 20–150 | 1–8 minutes |

So without a recording: short kernels, or the first few hundred cycles of a
long one, can run live, and the page can build the behaviour view as it
goes (the trace read from the same capability views). A recording is needed
to see a whole kernel of real length, to jump to any moment without
simulating up to it, and for readers of the published site. This is the
games' split: short versions live, long games recorded.

## Open

- Owner: the behaviour trace's content (the list above is a proposal); the
  save interval; whether the unit replay is wanted before stage 8; whether
  GPU parts drop the timing twin (it multiplies save size and costs speed).
- Not measured: an SM at Block natively and in the page; trace and save
  sizes on a real kernel. These need the first SM pieces.
