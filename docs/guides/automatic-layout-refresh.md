# Refreshing the visualizer's layouts

`visualizer-v2/layout.json` holds a saved placement for every child the
visualizer can draw. A refresh changes positions, widths and proportions, never
wiring or simulation behavior. Two tools write it: the full refresh below, and
the older selective refresh, which touches chosen automatic scopes only.

## Full refresh

Run it after changing a component's internal structure, a profile, a floorplan
or the placement algorithm:

```sh
PYTHONPATH=~/build/reinventing-the-wheel/release:visualizer-v2 python3 tools/refresh-all-layouts.py --dry-run
PYTHONPATH=~/build/reinventing-the-wheel/release:visualizer-v2 python3 tools/refresh-all-layouts.py
```

It builds the topology of every scenario in its own profile and in each fidelity
preset (`visualizer-v2/layout_views.py`), without simulating, and reduces them to
the distinct drawings (3,522 on 2026-12-24). For each drawing it then

1. chooses proportions from the inside out: pins small enough that many of them
   do not make the box a tall strip, but large enough for visible wires (a wire
   is as thick as 0.18 of the smaller pin at its ends), and the shape whose
   drawing scores best. A style set by hand or declared with a floorplan is kept;
2. places the children: the floorplan when the part has one, otherwise
   automatic placement ([below](#automatic-placement));
3. checks the drawing as the browser looks it up. Any problem is printed and
   nothing is saved.

Entries marked `layout_mode: manual` are never changed. Saved colours are dropped
from all others, as they would hide the palette ([below](#colours)). A second run
changes nothing. `--views FILE` keeps the collected drawings between runs
(delete the file after rebuilding the backend). A full run takes about nine
minutes on one core. `--prune` drops entries saved for
a profile that no scenario or preset uses; such an entry would hide the
refreshed shared one.

`tools/check-static-layouts.py` runs the same checks alone, over every scenario
and preset or the aliases given (CTest `VisualizerStaticLayoutTest`). They find
broken drawings, not poor ones. `--sparsest 40` lists the drawings whose parts
cover the least of their box, floorplans and nested parts included; look at those by
eye after a change to the engine or a floorplan.

The per-family scripts for the RV32I parts, the single-cycle core and the
advanced pipeline were removed on 2026-12-24: they covered part of this, and
running one would have undone some of the refresh.

## Automatic placement

`visualizer-v2/graph_layout.py` draws a part in several ways and keeps the best:

- two assignments of children to columns: longest path from the inputs, and one
  that then shortens the wires;
- two orders within the columns: by the mean height of the neighbours, and by the
  fewest crossings, with passing signals taking a place in the order;
- up to six divisions of tall columns into tables;
- a loop through a register with the register first, or with its logic first;
- a chain of eight or more levels wrapped into two or three rows, as text is, when
  its parts would otherwise be smaller than 0.06 of the width. A chain of equal
  parts is never wrapped.

The best is then polished: rows and single parts of up to 160 children move up or
down while the score improves. Parts of one family that each feed the next (the
full adders of a ripple adder) move as one figure, a level row or an even
staircase; tables stay as they are.

`visualizer-v2/layout_score.py` measures a drawing on its wires as the browser draws
them: signals over parts they do not belong to, crossings, length, signals drawn
on one line, neighbours without a straight wire, parts away from the middle of the
branches that join in them, a drawing visibly off the middle of its box, and the
size of the parts. Another arrangement must
keep the parts at least 0.9 times as large, or arrays would become thin columns.
Size counts against the width of the box, so the score is unfair to a flat box
that replaces a tall one, which the screen shows smaller. After changing the
engine, compare screenshots with the previous layouts, not only scores.

The score knows wires, not meaning. It prefers the engine to several floorplans
(the bus, the multiply/divide unit) because it draws a pass-through as large as a
router. Look at both drawings before retiring a floorplan.

The browser draws a wire at its source pin's height and bends it at its sink.
Signals that would then lie over one another get a track each beside the column
(`separateTracks` in `static/wire_geometry.js`).

## Colours

`visualizer-v2/palette.json` is generated:

```sh
PYTHONPATH=~/build/reinventing-the-wheel/release:visualizer-v2 python3 tools/assign-palette.py          # colour new families
PYTHONPATH=~/build/reinventing-the-wheel/release:visualizer-v2 python3 tools/assign-palette.py --check
```

`ROLES` in the tool gives every family a role, and the role its hue
([the table](../../site-docs/visualizer.md)). Lightness follows depth: a part is
the darker, the more levels of parts it holds, so that what is inside stands out.
Within that band the tone is chosen over all drawings, apart from the parts around,
inside and beside it, and from the signal colours.
Existing families keep their tone; `--all` chooses every one again. A family
without a role stops the tool and fails `VisualizerColorPaletteTest`.

## Selective refresh

### Selection and preservation

The layout engine and refresh tool share `_custom_child_layout`. A recognized
memory matrix, register-bank arrangement, CPU floorplan or other custom provider
is excluded from automatic reflow. Its descendants are still visited: preserving
a pipeline's stage arrangement does not freeze automatic circuitry inside a stage.

An entry marked `layout_mode: manual` is also excluded. Existing records whose
child names do not match an available topology are retained and reported as
unmatched, rather than overwritten using a different fidelity's structure.
Records not reached by the selected scenarios are listed as `unvisited` and
preserved as well; this includes retired component names retained in old stores.

Type, profile and scenario-root entries are evaluated independently. Profile
geometry resolves child sizes and pin styles through that profile's overrides.
Custom floorplan entries remain unchanged, including their migration metadata.

### Safe execution

Preview the inventory and validate geometry without saving:

```sh
/home/arnold/venv/bin/python visualizer-v2/recalculate_layouts.py \
  --automatic-only --dry-run --report /tmp/layout-refresh-preview.json
```

Remove `--dry-run` to save. `--scenarios rv32i-memory-lanes` restricts the refresh
for diagnosis. The old unrestricted reset mode is separate and should not be
used to preserve existing layout settings.

`server.scenario_topology` (over `create_layout_topology`) constructs the
selected scenario under its catalog fidelity profile, the profile its saved
layouts are keyed by, without executing its stimuli. RV32I program
scenarios use construction-only program roots; one representative covers each
program family. Legacy fixture setup is accepted only if it processes no
simulator events. Only one topology is retained at a time, with no visualizer
session, waveform export, or history playback.

`tools/prune-retired-layouts.py .` lists obsolete saved types and roots from
the actual registry's visualizable descriptors, including scenarios supplied
by parameterized registry generators. Review its output before `--apply`.
Pruning preserves bracketed layout keys and other JSON strings unchanged.
`tools/check-static-layouts.py ALIAS...` rejects an unknown alias instead of
skipping it. Like the browser, it gives a profile with no root entry of its own
the scenario's plain root entry, so a stale plain entry is reported.

Every refreshed arrangement is checked for child bounds, parent-input/output
stub clearance and non-overlapping child pin footprints. Vertical clearance is
converted from child width units into parent height units; the parent's compact
pin style must not substitute for a larger child's pins. Custom floorplans are
preserved and checked separately by their existing layout tests.

## Many pins: a hand floorplan

A part's minimum box height grows with its pin count (title + pin size ×
1.15 × (pins + 1), in box widths). At the default pin size of 10 % of the
width, a part with 32 outputs is at least 3.9 times taller than wide, and the
automatic placement then shrinks its children into a thin strip. The
`decoder-address5` scenario root therefore uses a hand floorplan written by
`tools/generate-decoder-layouts.py`: pins at 3.5 % of the width, a box 1.5
times taller than wide, and columns in signal order with each `MATCH` gate
level with its output. The script needs no native backend, marks its entries
`layout_mode: manual`, checks bounds and overlaps itself, and `--check` (CTest
`DecoderLayoutGenerationTest`) verifies the saved entries. At any box shape,
32 stacked pins are too small for readable labels until the view is zoomed in.

## Browser migration

Automatic geometry has a separate `automatic_layout_revision`, including a
deterministic geometry hash, and an `automatic_layout_history` of prior child
placements, each with the proportions (`style`) they were shipped in. Existing structural-layout revision metadata remains intact.

On load, the browser upgrades only child positions and widths that still match
an earlier shipped default, and proportions that still equal a shipped value.
Hand-moved or resized children and custom colors or
aspect ratios remain unchanged. A whole entry explicitly marked manual is never
migrated. Retained snapshots support browsers that skip intermediate releases.
An identical second refresh does not alter the saved file.

## Validation of the first selective refresh

Historical figures; the current ones are in the
[2026-12-24 record](../records/2026-12-24-layout-review.md).

The initial selective refresh visited 180 representative scenarios (219,315
component instances, released between scenarios). It refreshed 228 automatic
entries; 204 had changed geometry. All 267 encountered custom entries remained
identical, as did the existing styles in all 571 type/root records.

Four root records containing both current and historical child names were left
untouched: `ff-memory-container`, `sram-container`, `rom-container`, and
`rv32i-register-file` with their saved profile suffixes. Three unvisited type
records (`MemoryController<container,32>`, `MemoryTransactionPort<32>`, and
`MemoryPayloadRegister<2>`) were also retained. Construction of 16/32-bit
controllers separately confirmed that these three use custom floorplans.

The write pass took 29.91 seconds with 162.1 MiB peak RSS and no process swaps.
A full second pass produced a byte-identical `layout.json`.

The ten focused CTest layout, migration and wire/Rewire geometry tests passed.
The real WASM browser migration test upgraded 206 saved type/root entries while
preserving a manually moved ALU child, a moved SRAM cell and a custom color.
All eight memory-lane input branches route forward at overview and focused zoom,
including after saving and reloading. The screenshots were checked as well.

The SRAM browser regression also passed: rows/columns, bitline alignment,
legacy migration, colors and manually moved cells remain intact. Extended
Rewire checks passed for unpackers, all 32 memory-lane checkpoints, all 116
instruction-field checkpoints and the pipeline control packer. The first
extended run received SIGTERM after the lane checks; the remaining field and
control-packer checks passed in a fresh browser process. No cause for that
external termination was established.
