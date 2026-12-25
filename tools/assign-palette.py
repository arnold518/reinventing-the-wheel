#!/usr/bin/env python3
"""Give every component family its colour: hue by role, tone by neighbours.

    PYTHONPATH=BUILD:visualizer-v2 python3 tools/assign-palette.py [--check] [--all]

ROLES says what each family does (first match wins), so a register is pink and
a decoder teal wherever it stands. Within a role, the tone is the one that
keeps the family apart from the parts it is drawn in, the parts drawn in it and
the other families beside it, over every drawing of every scenario and preset
(visualizer-v2/layout_views.py). No fill comes near a signal colour, so a wire
stays visible on every part, and white titles stay readable.

Writes visualizer-v2/palette.json. Families already in it keep their tone; only
new ones get one, unless --all chooses all of them again. A family without a
role is an error: add it to ROLES. --check reports without writing, with exit
status 1 when the palette is incomplete or two neighbours are too alike.
--views FILE reads the drawings refresh-all-layouts.py --views kept.
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import pickle
import random
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT / "visualizer-v2") not in sys.path:
    sys.path.append(str(ROOT / "visualizer-v2"))
PALETTE = ROOT / "visualizer-v2/palette.json"
ALPHA = 190

# Role -> hue and chroma (OKLCH). Few enough hues to be learnt.
HUES = {
    "system": (256, .055),      # cores and whole machines: grey blue
    "memory": (268, .145),      # memory devices, their arrays and caches: indigo
    "state": (346, .145),         # registers, flip-flops, queues, counters: pink
    "arithmetic": (308, .150),  # adders, multipliers, shifters, float: purple
    "check": (184, .095),       # decode, compare, match, validate: teal
    "select": (48, .120),       # multiplexers, crossbars, forwarding: copper
    "control": (92, .105),      # sequencing, status, hazards, arbitration: olive
    "transport": (142, .095),   # buses, bridges, routers, ports, requests: sage
    "clock": (218, .105),       # clocks, dividers, timers: cyan
}
# Dark outside, bright inside: lightness by the levels of parts a family has
# below it, so that what stands in a box stands out from it.
LIGHTNESS = ((.52, .56, .60, .64), (.46, .50, .54, .58), (.38, .42, .46, .50), (.32, .35, .38, .42), (.27, .30, .33, .36))
TURNS = (-13, 0, 13)
STRENGTHS = (1.1, .85)
# Parts met everywhere have one colour each, a word of them a darker one.
FIXED = {
    "ANDGate": (54, 150, 235), "ORGate": (38, 166, 120), "XORGate": (240, 150, 20), "NOTGate": (236, 92, 92),
    "NANDGate": (96, 130, 190), "NORGate": (70, 140, 116),
    "Rewire": (100, 116, 139), "BitSplitter": (124, 58, 237), "BitJoiner": (160, 84, 206),
    "ConstantValue": (132, 122, 108),
}
WORDS = {"ANDGate": (30, 92, 158), "ORGate": (22, 100, 72), "XORGate": (150, 90, 8), "NOTGate": (146, 50, 52),
         "NANDGate": (54, 78, 122), "NORGate": (38, 84, 68)}
WIRING = ("Rewire", "BitSplitter", "BitJoiner", "ConstantValue")
SIGNALS = {"1": (76, 175, 80), "0": (211, 47, 47), "X": (158, 158, 158), "Z": (3, 155, 229), "mixed": (255, 193, 7)}

# Read in order; the first pattern that matches the whole family name decides.
ROLES = [(role, re.compile(pattern)) for role, pattern in (
    ("neutral", r"Component|IOComponent"),
    # Stages and devices stand side by side: each has the hue of its work.
    ("transport", r"RV32\w*FetchStage|ConsoleDevice|ButtonDevice"),
    ("check", r"RV32\w*DecodeStage"),
    ("arithmetic", r"RV32\w*ExecuteStage|MatrixUnit|GpuCoreExec"),
    ("memory", r"RV32\w*MemoryStage|FramebufferDisplay"),
    ("state", r"RV32\w*WritebackStage"),
    ("control", r"RV32\w*(NextPCStage|PredictionPath)"),
    ("clock", r"TimerDevice|LedPanel"),
    ("system", r"ComputerSystem|CompactModel|CacheFixture|RV32\w*(Core|ProgramRoot)|GpuSimtCore"),
    ("clock", r"Clock(Generator|Divider\w*|Tick\w*)|MemoryTimer|MemoryDelayLine|PowerOnReset|LedBlink"
              r"|DisplayFrameCounter"),
    ("state", r"Register|RegisterFile\w*|FloatRegisterFile|\w*PipelineRegister|DFlipFlop|FlipFlopCell|SRLatch|GatedDLatch"
              r"|ClockedStateBit|ClockedCounter|Synchronizer|ProtocolStableData|SynchronousFifo|Fifo(Storage|Pointers|Occupancy)"
              r"|CacheLineState|CacheReplacementState|MemoryArbiterState|MemoryResponseBuffer|FF(Word|StorageBank|Memory|Array)"
              r"|MemoryStorageBank|MemoryWord|RV32IPrediction(Counter|Entry|Table)|RV32IBranchPredictor|MatrixBias"
              r"|RegisterStatus|GpuCoreStack(Read|Write)|GpuCoreConstWrite"),
    ("check", r"\w*[Dd]ecode\w*|\w*Compare(Magnitude|Relation|Result)?|CompareSelect"
              r"|\w*(Match(er)?|KnownBits|ZeroDetect|ZeroTest|Validation|Classify|Recognition|Differ)|\w*Checks?|\w*Specials"
              r"|\w*ZeroRules|FloatToInt(Range|Window)|LeadingZeroCounter|GpuFindLeadingOne|GpuPredicates|ALUFlagUnit"
              r"|DeviceAddress(Window|ByteMatch)|BusPortChecker\w*|FloatUnpack|DotProduct(Max|Distances)"
              r"|CacheAddressPath|RV32IALUControl|ButtonEventEncoding"),
    ("control", r"\w*(Control|Coordinator|Sequencer|HoldControl|HazardDetectionUnit|LoadUseHazard|DependencyUnit|Recovery)"
                r"|\w*(Status|StatusUnit|StatusPriority|ExecutionStatus|RetirementUnit|Grant|LookupPhases|BankController)"
                r"|MemoryController|RV32IStatusPriority|ButtonInputUpdate|ButtonStatusBits|FloatRoundingMode"
                r"|RV32IForwardingUnit|GpuCoreThreadSelect|DeviceRegisterExecution|RegisterWrites"),
    ("select", r"Mux|\w*(Selector|ResultSelect|ResultSelection|StoreSelect|ConstSelect|ReadSelect|CompareSelect|ResultBit)"
               r"|MatrixColumnMux|MatrixWriteDistributor|DeviceStatusMux|MemoryPayloadMux|\w*Crossbar|RV32IForwardedOperands"
               r"|RV32IWritebackBypass|MemoryArbiterResponseRoute|DeviceRouteChannel|RegisterReads|RV32ILoad(Byte|Extender)"
               r"|RV32IMemory(Lanes|Address)|RV32IMemoryAlignmentUnit|RV32IByteWriteMask|GpuCoreLaneInputs"
               r"|Gpu(Lane|Float)Result|FloatResult|Gpu(Float|Slow|Core)Operands|MatrixBufferPorts"),
    ("transport", r"Bus|BusBridge|RegisteredBridge|Bus\w*Router|DeviceRouter\w*|TwoPortMemoryArbiter|MemoryTransactionPort"
                  r"|DeviceRegister(Port|Request)|RegisterFrontEnd|RV32I\w*(Request|MemoryPort)|ConsoleTxByte"
                  r"|GpuCore(Fetch|Load|Memory|Writeback|ConstRead)|MatrixCopyEngine"),
    ("memory", r"(SRAM|DRAM|ROM|NORFlash)\w*|Cache|Memory(Subsystem|Endpoint|OutputBuffer)|StaticReadColumn"),
    ("arithmetic", r"\w*Adder\w*|AddSub|(RV32I)?ALU\w*|ArithmeticUnit|LogicUnit|BarrelShifter|Align\w+|Array(MulDiv|Multipl)\w+"
                   r"|Mul\w+|Divi\w+|Float\w+|IntToFloat\w*|DotProduct\w+|Normalize\w+|ResultNormalizer|Round\w+"
                   r"|SignificandMultiplier|Requantizer\w*|MacCell|SystolicArray|TensorCore|Matrix(Multiply|Activate|Shift)Engine"
                   r"|MatrixLane|Carry\w+|CounterIncrement|Incrementer|Gpu\w+(Lane|Unit)|Gpu(Add3|FunnelShift|Lea|Lop3|MultiplyAdd"
                   r"|PopCount|SlowConvert)"),
)]


# Families named with their width (FFArray8), found under every width.
NUMBERED = ("FFArray", "FFMemory")


def family(kind: str) -> str:
    """Without width and structure; a compact form or a form without checks
    has the colour of its component."""
    name = re.split(r"[<\[]", kind)[0]
    name = re.sub(r"(?<!Compact)Model$|DataOnly$", "", name)
    return next((base for base in NUMBERED if re.fullmatch(base + r"\d+", name)), name)


def node(kind: str) -> str:
    """The unit that gets one colour: a family; a multiplexer of single bits
    by its number of inputs, as larger ones are built from smaller ones."""
    name = family(kind)
    match = re.match(r"Mux<(\d+),1>", kind)
    if match:
        return match.group(0)
    if name in WORDS and "<" in kind:
        return name + "<"
    return name


def role(name: str) -> str | None:
    name = family(name)
    if name in FIXED:
        return "fixed"
    return next((role for role, pattern in ROLES if pattern.fullmatch(name)), None)


def oklch(lightness, chroma, hue):
    a, b = chroma * math.cos(math.radians(hue)), chroma * math.sin(math.radians(hue))
    l, m, s = ((lightness + x * a + y * b) ** 3 for x, y in
               ((.3963377774, .2158037573), (-.1055613458, -.0638541728), (-.0894841775, -1.2914855480)))
    linear = (4.0767416621 * l - 3.3077115913 * m + .2309699292 * s,
              -1.2684380046 * l + 2.6097574011 * m - .3413193965 * s,
              -.0041960863 * l - .7034186147 * m + 1.7076147010 * s)
    return tuple(round(255 * min(1, max(0, 12.92 * v if v <= .0031308 else 1.055 * v ** (1 / 2.4) - .055)))
                 for v in linear)


def lab(rgb):
    channels = [v / 255 / 12.92 if v / 255 <= .04045 else ((v / 255 + .055) / 1.055) ** 2.4 for v in rgb[:3]]
    f = [v ** (1 / 3) if v > .008856 else 7.787 * v + 16 / 116 for v in (
        sum(w * c for w, c in zip(row, channels)) for row in
        ((.43396, .37622, .18991), (.2126, .7152, .0722), (.01772, .10947, .87268)))]
    return 116 * f[1] - 16, 500 * (f[0] - f[1]), 200 * (f[1] - f[2])


def contrast_with_white(rgb) -> float:
    channels = [v / 255 / 12.92 if v / 255 <= .04045 else ((v / 255 + .055) / 1.055) ** 2.4 for v in rgb[:3]]
    return 1.05 / (.2126 * channels[0] + .7152 * channels[1] + .0722 * channels[2] + .05)


# Smallest colour distance (CIE76) between a part and its parent, two families
# side by side, and a fill and a signal.
PARENT, SIBLING, SIGNAL = 13, 9, 22
ROUNDS = 150


def role_tones() -> dict[str, list[list[tuple]]]:
    """Role -> for each band of LIGHTNESS its tones."""
    result = {}
    for name, (hue, chroma) in HUES.items():
        bands = [[oklch(lightness, chroma * strength, hue + turn)
                  for lightness in band for turn in TURNS for strength in STRENGTHS] for band in LIGHTNESS]
        result[name] = [[tone for tone in band if contrast_with_white(tone) >= 3
                         and all(math.dist(lab(tone), lab(other)) >= SIGNAL for other in SIGNALS.values())]
                        for band in bands]
    return result


class Assignment:
    def __init__(self, collection, types):
        self.inside, self.beside = Counter(), Counter()
        names = {node(kind) for kind in types}
        for view in collection.views.values():
            parent = node(view.part.kind)
            children = sorted({node(child.kind) for child in view.part.children})
            names.update((parent, *children))
            for child in children:
                self.inside[parent, child] += 1
            for index, first in enumerate(children):
                for second in children[index + 1:]:
                    self.beside[first, second] += 1
        self.names = sorted(names)
        # RV32IMemoryLanesDataOnly, LedBlinkModel: own names, their family's colour.
        kinds = {*types, *(part.kind for view in collection.views.values() for part in (view.part, *view.part.children))}
        self.variants = {name: family(name) for name in (re.split(r"[<\[]", kind)[0] for kind in kinds)
                         if family(name) != name and family(name) not in NUMBERED}
        self.roles = {name: role(name) for name in self.names}
        self.near = defaultdict(list)
        for pairs, limit in ((self.inside, PARENT), (self.beside, SIBLING)):
            for (first, second), count in pairs.items():
                if first != second:
                    weight = 1 + math.log2(count)
                    self.near[first].append((second, limit, weight, limit == PARENT))
                    self.near[second].append((first, limit, weight, None if limit == SIBLING else False))
        below = {}

        def depth(name, inside=()):
            if name not in below:
                parts = [part for (parent, part) in self.inside if parent == name and part not in (*inside, name)
                         and self.roles.get(part) != "neutral" and part not in WIRING]
                below[name] = 1 + max((depth(part, (*inside, name)) for part in parts), default=-1)
            return below[name]

        tones = role_tones()
        self.depth = {name: depth(name) for name in self.names}
        self.tones = {name: tones[role][min(self.depth[name], len(LIGHTNESS) - 1)]
                      for name, role in self.roles.items() if role in tones}
        self.lab = {}

    def measure(self, first, second) -> float:
        for tone in (first, second):
            if tone not in self.lab:
                self.lab[tone] = lab(tone)
        return math.dist(self.lab[first], self.lab[second])

    def fixed(self, name):
        if name.endswith("<"):
            return WORDS[name[:-1]]
        return FIXED.get(name)

    def assign(self, kept: dict[str, tuple]) -> dict[str, tuple]:
        missing = [name for name, found in self.roles.items() if found is None]
        if missing:
            raise SystemExit("No role in tools/assign-palette.py for: " + ", ".join(missing))
        colours = {name: self.fixed(name) for name in self.names if self.roles[name] == "fixed"}
        colours.update({name: tone for name, tone in kept.items() if name in self.roles and name not in colours})
        free = [name for name in self.names if name not in colours and self.roles[name] != "neutral"]

        def cost(name, tone):
            total = 0
            for other, limit, weight, holds in self.near[name]:
                if other not in colours:
                    continue
                short = limit - self.measure(tone, colours[other])
                if short > 0:
                    total += weight * short * short
                if holds is not None:
                    # What is inside is a little lighter than what holds it.
                    lighter = self.lab[colours[other]][0] - self.lab[tone][0]
                    total += .5 * weight * max(0, 8 - (lighter if holds else -lighter))
            return total

        tones = role_tones()
        for band in self.tones.values():
            for tone in band:
                self.measure(tone, tone)
        # The most connected first, then improve one at a time until nothing moves.
        free.sort(key=lambda name: (-len(self.near[name]), name))
        for name in free:
            colours[name] = min(self.tones[name], key=lambda tone: cost(name, tone))

        def settle(names):
            for _ in range(60):
                moved = False
                for name in names:
                    best = min(self.tones[name], key=lambda tone: cost(name, tone))
                    if best != colours[name] and cost(name, best) < cost(name, colours[name]) - 1e-9:
                        colours[name], moved = best, True
                if not moved:
                    return

        def total():
            return sum(cost(name, colours[name]) for name in free)

        settle(free)
        # Neighbourhoods that settled badly are drawn anew; better ones stay.
        chance = random.Random(1)
        best, least = dict(colours), total()
        for _ in range(ROUNDS if free else 0):
            worst = sorted(free, key=lambda name: -cost(name, colours[name]))[:12]
            around = {chance.choice(worst)}
            around.update(other for name in tuple(around) for other, *_ in self.near[name]
                          if other in free and chance.random() < .5)
            for name in sorted(around):
                colours[name] = chance.choice(self.tones[name])
            settle(sorted(around))
            settle(free)
            if total() < least - 1e-9:
                best, least = dict(colours), total()
            else:
                colours.update(best)
        # A family still too close to a neighbour may borrow the tones of the
        # depth above or below its own.
        stuck = sorted({name for pair in self.close(colours) for name in pair[:2] if name in free})
        for name in stuck:
            bands, level = tones[self.roles[name]], min(self.depth[name], len(LIGHTNESS) - 1)
            self.tones[name] = [tone for band in bands[max(0, level - 1):level + 2] for tone in band]
            for tone in self.tones[name]:
                self.measure(tone, tone)
        settle(stuck)
        settle(free)
        return colours

    def close(self, colours, scale=.7) -> list[tuple]:
        """Neighbours closer than seven tenths of the wanted distance."""
        found = []
        for pairs, limit, word in ((self.inside, PARENT, "in"), (self.beside, SIBLING, "beside")):
            for (first, second), count in sorted(pairs.items()):
                if first == second or first not in colours or second not in colours:
                    continue
                distance = self.measure(colours[first], colours[second])
                if distance < limit * scale:
                    found.append((second, first, word, distance, count))
        return found

    def alike(self, colours) -> list[str]:
        return [f"{second} {word} {first}: distance {distance:.1f} in {count} drawings"
                for second, first, word, distance, count in self.close(colours)]


def read(path: Path) -> dict[str, tuple]:
    data = json.loads(path.read_text())
    colours = {name.rstrip("[") if name.endswith("[") else name: tuple(tone[:3])
               for name, tone in data["type_colors"].items()}
    for prefix, tone in reversed(data["prefix_colors"].items()):
        name = prefix if family(prefix) in WORDS and prefix.endswith("<") or prefix.startswith("Mux<") and prefix != "Mux<" else family(prefix)
        colours.setdefault(name, tuple(tone[:3]))
    return colours


def written(colours: dict[str, tuple], variants: dict[str, str]) -> str:
    """The palette both viewers read: exact names, then `Name<` and `Name[`
    for every width and structure of the family. No prefix hides another."""
    types, prefixes = {}, {}
    colours = {**colours, **{name: colours[base] for name, base in variants.items()}}
    for name in sorted(colours, key=lambda name: (not name.startswith("Mux<"), name)):
        tone = [*colours[name], ALPHA]
        if name.endswith("<") or name.startswith("Mux<"):
            prefixes[name] = tone
        else:
            if name in NUMBERED:
                prefixes[name] = tone
                continue
            types[name] = tone
            if name not in WORDS:
                prefixes[name + "<"] = tone
                prefixes[name + "["] = tone
    row = lambda items: ",\n".join(f"    {json.dumps(name)}: {json.dumps(tone)}" for name, tone in items.items())
    return ('{\n  "schema_version": 1,\n  "default_color": [61, 90, 128, 190],\n  "prefix_colors": {\n'
            + row(prefixes) + '\n  },\n  "type_colors": {\n' + row(types) + "\n  }\n}\n")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="report without writing; exit status 1 on a problem")
    parser.add_argument("--all", action="store_true", help="choose every tone again")
    parser.add_argument("--views", type=Path)
    parser.add_argument("--palette", type=Path, default=PALETTE)
    options = parser.parse_args()
    import circuit_backend  # The isolated build, before server adds visualizer-v2.
    import layout_views
    collection = (pickle.loads(options.views.read_bytes()) if options.views and options.views.exists()
                  else layout_views.collect())
    types = json.loads((ROOT / "visualizer-v2/layout.json").read_text())["type_layouts"]
    assignment = Assignment(collection, types)
    old = read(options.palette)
    if options.check:
        missing = [name for name in assignment.names if assignment.roles[name] != "neutral" and name not in old]
        alike = assignment.alike(old)
        for name in missing:
            print("NO COLOUR", name)
        for line in alike:
            print("ALIKE", line)
        print(f"{len(assignment.names)} families, {len(missing)} without a colour, {len(alike)} pairs too alike")
        return 1 if missing or alike else 0
    colours = assignment.assign({} if options.all else old)
    alike = assignment.alike(colours)
    for line in alike:
        print("ALIKE", line)
    print(f"{len(colours)} colours, {len(set(colours.values()))} different, {len(alike)} pairs too alike")
    options.palette.write_text(written(colours, assignment.variants))
    return 0


if __name__ == "__main__":
    sys.exit(main())
