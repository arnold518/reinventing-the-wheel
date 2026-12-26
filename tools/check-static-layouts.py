"""Check every saved layout the visualizer can draw: each scenario, in its own
profile and in every fidelity preset, at every depth.

The native server computes a missing child placement when it builds a session;
the static (WebAssembly) site cannot, and falls back to a plain grid. A child
on top of another or outside its parent is drawn that way by both. Reported,
with the browser's own lookup of `visualizer-v2/layout.json` (see
`visualizer-v2/layout_checks.py`):

  MISSING   a child without a saved placement
  OUTSIDE   a child over the title bar, in a side margin or below the bottom
  OVERLAP   two children of one parent that cover one another
  NARROW    a memory matrix squeezed into a thin strip

Topologies only, no simulation, in parallel processes: about a minute.
Repair with tools/refresh-all-layouts.py.

These find broken drawings, not poor ones. --sparsest N lists, for each type of
part, the drawing whose children cover the least of its box: tiny parts in an
empty box, floorplans and nested parts included. Look at those by eye.

Usage: python3 tools/check-static-layouts.py [--views FILE] [--sparsest N] [SCENARIO_ALIAS ...]
Exit status 1 when there is a problem. Run with the isolated build's
`circuit_backend` first on the path (PYTHONPATH=~/build/reinventing-the-wheel/release:visualizer-v2).
--views reads the drawings refresh-all-layouts.py --views kept.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import pickle
import sys

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT / "visualizer-v2") not in sys.path:
    sys.path.append(str(ROOT / "visualizer-v2"))


def main() -> int:
    import circuit_backend  # The isolated build, before server adds visualizer-v2.
    import layout_checks
    import layout_views
    import server

    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("scenarios", nargs="*", metavar="SCENARIO_ALIAS")
    parser.add_argument("--layout", type=Path, default=ROOT / "visualizer-v2/layout.json")
    parser.add_argument("--views", type=Path)
    parser.add_argument("--sparsest", type=int, default=0, metavar="N")
    options = parser.parse_args()
    unknown = set(options.scenarios) - {option["key"] for option in server.SCENARIO_OPTIONS}
    if unknown:
        raise ValueError("Unknown scenario aliases: " + ", ".join(sorted(unknown)))
    if options.views:
        collection = pickle.loads(options.views.read_bytes())
    else:
        collection = layout_views.collect(scenarios=set(options.scenarios) or None)
    manager = server.LayoutManager(options.layout.resolve())
    for share, scope, count, scenario in layout_checks.sparsest(manager, collection)[:options.sparsest]:
        print(f"{100 * share:5.1f} % covered by {count:4} parts  {scope} ({scenario})")
    problems = layout_checks.problems(manager, collection)
    for line in problems:
        print("PROBLEM", line)
    print(f"{len(problems)} layout problems in {len(collection.views)} distinct drawings")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
