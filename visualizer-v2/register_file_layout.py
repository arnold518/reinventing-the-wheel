"""FF register-file floorplans: decode -> storage -> two parallel read muxes."""
import math
import re

from rv32i_layout import Floorplan

REVISION = "register-file-ff-v1"
KINDS = {"RegisterFile32x32": 1.07, "RegisterFileStorageBank": 1.2,
         "FFStorageBank<32,31>": 1.2, "FFWord<32>": .8,
         "MemoryStorageBank<FFArray,32,31>": 1.2, "MemoryWord<FFArray,32>": .8}


def _known(kind):
    # The bank's type carries its width and word count.
    return "RegisterFileStorageBank" if kind.startswith("RegisterFileStorageBank<") else kind


def defaults(kind):
    kind = _known(kind)
    if kind not in KINDS:
        return {}
    return dict(aspect_ratio=KINDS[kind], min_aspect_ratio=.08, aspect_ratio_floor=.08,
                title_bar_ratio=.10, pin_size_ratio=.018, boundary_area_ratio=.025)


def placements(kind, aspects, parent_aspect):
    kind = _known(kind)
    if kind not in KINDS or not aspects:
        return None
    p = Floorplan(aspects, parent_aspect, .10)
    if kind == "RegisterFile32x32":
        if "STORAGE" not in aspects:
            return None
        for name, rect in {
            "RD_DECODER": (.03,.10,.22,.66), "STORAGE": (.28,.07,.38,.72),
            "RS1_MUX": (.69,.07,.27,.42), "RS2_MUX": (.69,.53,.27,.42),
            "X0_ZERO": (.38,.82,.18,.12),
        }.items():
            p.slot(name, *rect)
    elif "StorageBank" in kind:
        p.grid(sorted((name for name in aspects if name.startswith("WORD_")), key=lambda name: int(name[5:])), (.05,.05,.90,.91), 4)
    else:
        p.slot("DATA", .06,.05,.30,.15)
        p.slot("MASK", .42,.05,.25,.15)
        p.slot("ZERO", .74,.05,.15,.15)
        for byte in range(4):
            p.slot(f"BYTE_{byte}", .03,.23+byte*.18,.14,.15)
            p.grid([f"CELL_{byte*8+bit}" for bit in range(8)], (.20,.23+byte*.18,.63,.15), 8)
        p.slot("OUTPUT", .87,.22,.10,.72)
    return p.result


def word_mux(aspects, parent_aspect, title):
    """A multiplexer of wide words: every input split into its bits, level with
    its pin, one multiplexer per bit in a grid, the bits joined. Every splitter
    feeds every multiplexer, so no order of columns keeps the wires apart; the
    grid draws the multiplexers as large as the box allows. None for other parts."""
    splits = [name for name in aspects if re.fullmatch(r"IN\d+_SPLIT", name)]
    bits = [name for name in aspects if re.fullmatch(r"MUX_BIT_\d+", name)]
    if len(bits) < 16 or len(splits) + len(bits) + 1 != len(aspects) or "OUT_JOIN" not in aspects:
        return None
    result = {}

    def stand(name, x, centre, width):
        result[name] = {"rel_pos": [x - width / 2, centre - width * aspects[name] / parent_aspect / 2], "rel_width": width}

    body = 1 - title
    row = body / (len(splits) + 2)
    aspect = max(aspects[name] for name in splits)
    for name in splits:
        stand(name, .105, title + row * (int(name[2:-6]) + 1), min(.075, .8 * row * parent_aspect / aspect))
    aspect = aspects[bits[0]]

    def size(columns):
        rows = math.ceil(len(bits) / columns)
        return min(.70 / columns * .78, .94 * body / rows * .8 * parent_aspect / aspect)

    columns = max((2, 4), key=size)
    rows = math.ceil(len(bits) / columns)
    for name in bits:
        across, down = divmod(int(name[8:]), rows)
        stand(name, .165 + .70 * (across + .5) / columns, title + .03 * body + .94 * body * (down + .5) / rows, size(columns))
    stand("OUT_JOIN", .905, title + body / 2, min(.055, .5 * body * parent_aspect / aspects["OUT_JOIN"]))
    return result
