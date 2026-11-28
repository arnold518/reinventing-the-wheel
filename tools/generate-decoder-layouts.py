"""Write the hand floorplan of the Decoder<5> scenario (`decoder-address5`).

Why a floorplan: Decoder<5> has 32 output pins. At the default pin size (10 %
of the box width) the browser's minimum height for 32 pins makes the box
about four times taller than wide, and the automatic placement then shrinks
the 59 parts into a thin, unreadable strip. This floorplan uses smaller pins
(3.5 % of the width), a box 1.5 times taller than wide, and reads left to
right in signal order:

    address split and inverters -> LOW_0..3 (bits 0-1)
    -> HIGH_PAIR_j and HIGH_j (bits 2-4), each beside the four MATCH gates it feeds
    -> MATCH_0..31, each level with its output pin OUTk
    -> MATCH_WORD -> ENABLE (with ENABLE_WORD) -> OUT_BITS -> OUT0..OUT31

Only the scenario-root entries (`root_layouts["decoder-address5"]` and its
profile-fingerprinted copies) are written and marked `layout_mode: manual`, so
the automatic refresh and the browser migration leave them alone. The
`Decoder<5>` type layout, used where a decoder is a child of a larger part,
is unchanged.

The geometry rules are the browser's (`visualizer-v2/static/app.js`,
`computeGeometry`/`layoutPins`, and `wasm_worker.js`, `enrichPayload`): a
child's `rel_pos` is its top-left corner as a fraction of the parent box, its
height is `rel_width * child aspect` in parent-width units, and an aspect is
at least `max(0.35, title + pin * 1.15 * (pins + 1))`. Child names and pin
counts follow `src/modules/basic/Decoder.cpp` (N = 5).

Usage: python3 tools/generate-decoder-layouts.py [--check]
"""

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LAYOUT = ROOT / "visualizer-v2/layout.json"
ALIAS = "decoder-address5"

ASPECT = 1.5          # root height / width
PIN = 0.035           # root pin size, fraction of the width
TITLE = 0.15          # default title bar ratio
MARGIN = 0.055        # default boundary area ratio
OUTPUTS = 32

# Child type, layout key, and the larger of its input and output pin counts.
CHILD_TYPES = {
    "ADDR_SPLIT": ("BitSplitter", 5),
    "NOT_ADDR": ("NOTGate<5>", 1),
    "NOT_ADDR_BITS": ("Rewire", 5),
    "MATCH_WORD": ("Rewire", 32),
    "ENABLE_WORD": ("Rewire", 1),
    "ENABLE": ("ANDGate<32>", 2),
    "OUT_BITS": ("Rewire", 32),
}
for i in range(4):
    CHILD_TYPES[f"LOW_{i}"] = ("ANDGate", 2)
for j in range(8):
    CHILD_TYPES[f"HIGH_PAIR_{j}"] = ("ANDGate", 2)
    CHILD_TYPES[f"HIGH_{j}"] = ("ANDGate", 2)
for k in range(OUTPUTS):
    CHILD_TYPES[f"MATCH_{k}"] = ("ANDGate", 2)


def child_aspect(type_layouts, name):
    key, pins = CHILD_TYPES[name]
    entry = type_layouts.get(key, {})
    title = float(entry.get("title_bar_ratio", TITLE))
    pin = float(entry.get("pin_size_ratio", 0.1))
    minimum = max(float(entry.get("aspect_ratio_floor", 0.35)), title + pin * 1.15 * (pins + 1))
    minimum = max(minimum, float(entry.get("min_aspect_ratio", minimum)))
    return max(minimum, float(entry.get("aspect_ratio", minimum)))


def output_y(k):
    """Centre of output pin k, in root-width units (layoutPins)."""
    return TITLE + (ASPECT - TITLE) * (k + 1) / (OUTPUTS + 1)


def input_y(i, count=2):
    return TITLE + (ASPECT - TITLE) * (i + 1) / (count + 1)


def floorplan(type_layouts):
    """{name: (left, centre y, width)} in root-width units."""
    boxes = {}
    # Literals: the address split and the inverted address, level with ADDR.
    addr = input_y(0)
    boxes["NOT_ADDR"] = (0.075, addr + 0.06, 0.06)
    boxes["ADDR_SPLIT"] = (0.16, addr - 0.06, 0.07)
    boxes["NOT_ADDR_BITS"] = (0.16, addr + 0.06, 0.07)
    # Bits 0-1: four LOW terms, spread over the height (each feeds 8 matches).
    for i in range(4):
        boxes[f"LOW_{i}"] = (0.255, TITLE + (ASPECT - TITLE) * (2 * i + 1) / 8, 0.07)
    # Bits 2-4: HIGH_PAIR_j then HIGH_j, centred on the four matches HIGH_j feeds.
    for j in range(8):
        y = (output_y(4 * j) + output_y(4 * j + 3)) / 2
        boxes[f"HIGH_PAIR_{j}"] = (0.36, y, 0.07)
        boxes[f"HIGH_{j}"] = (0.465, y, 0.07)
    # One match per output, level with its output pin.
    for k in range(OUTPUTS):
        boxes[f"MATCH_{k}"] = (0.585, output_y(k), 0.07)
    middle = (output_y(0) + output_y(OUTPUTS - 1)) / 2
    boxes["MATCH_WORD"] = (0.69, middle, 0.04)
    boxes["ENABLE_WORD"] = (0.755, middle - 0.1, 0.045)
    boxes["ENABLE"] = (0.77, middle, 0.05)
    boxes["OUT_BITS"] = (0.865, middle, 0.04)
    return boxes


def placements(type_layouts):
    result = {}
    for name, (left, centre, width) in floorplan(type_layouts).items():
        height = width * child_aspect(type_layouts, name)
        result[name] = {"rel_pos": [round(left, 6), round((centre - height / 2) / ASPECT, 6)],
                        "rel_width": width}
    return result


def check(type_layouts, children):
    if set(children) != set(CHILD_TYPES):
        raise SystemExit(f"children differ from Decoder<5>: {sorted(set(children) ^ set(CHILD_TYPES))}")
    rects = {}
    for name, item in children.items():
        x, y = item["rel_pos"][0], item["rel_pos"][1] * ASPECT
        w = item["rel_width"]
        h = w * child_aspect(type_layouts, name)
        # Inside the content area, with room for each child's pin stubs.
        stub = w * MARGIN
        if x - stub < MARGIN - 1e-9 or x + w + stub > 1 - MARGIN + 1e-9 or y < TITLE - 1e-9 or y + h > ASPECT + 1e-9:
            raise SystemExit(f"{name} lies outside the content area")
        rects[name] = (x - stub, y, x + w + stub, y + h)
    names = sorted(rects)
    for i, a in enumerate(names):
        for b in names[i + 1:]:
            ra, rb = rects[a], rects[b]
            if ra[0] < rb[2] and rb[0] < ra[2] and ra[1] < rb[3] and rb[1] < ra[3]:
                raise SystemExit(f"{a} overlaps {b}")
    # 32 output pins of size PIN must fit one above another.
    if (ASPECT - TITLE) / (OUTPUTS + 1) < PIN:
        raise SystemExit("output pins overlap")
    if ASPECT < TITLE + PIN * 1.15 * (OUTPUTS + 1):
        raise SystemExit("aspect ratio below the browser's pin minimum")


def save(data):
    """The format of visualizer-v2/server.py LayoutManager.save()."""
    pretty = json.dumps(data, indent=4)

    def compact(match):
        if match.group(1) is None:
            return match.group(0)
        return "[" + re.sub(r"\s+", "", match.group(1)).replace(",", ", ") + "]"

    LAYOUT.write_text(re.sub(r'"(?:\\.|[^"\\])*"|\[(.*?)\]', compact, pretty, flags=re.DOTALL))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="verify the saved entries without writing")
    args = parser.parse_args()
    data = json.loads(LAYOUT.read_text())
    types = data["type_layouts"]
    children = placements(types)
    check(types, children)
    keys = [k for k in data["root_layouts"] if k == ALIAS or k.startswith(ALIAS + "@")]
    if not keys:
        raise SystemExit(f"no root layout for {ALIAS}")
    wanted = {"aspect_ratio": ASPECT, "min_aspect_ratio": ASPECT, "pin_size_ratio": PIN,
              "layout_mode": "manual", "children": children}
    stale = [k for k in keys if data["root_layouts"][k] != wanted]
    if args.check:
        if stale:
            raise SystemExit("outdated: " + ", ".join(stale))
        print(f"{len(keys)} {ALIAS} root layouts match the floorplan")
        return
    for key in stale:
        data["root_layouts"][key] = json.loads(json.dumps(wanted))
    if stale:
        save(data)
    print(f"wrote {len(stale)} of {len(keys)} {ALIAS} root layouts")


if __name__ == "__main__":
    sys.exit(main())
