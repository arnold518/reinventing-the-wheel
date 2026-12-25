"""Automatic floorplan of a part without an intentional one: its children in
columns, left to right as signals flow.

Geometry only and free of the circuit backend, so it can be tested alone. All
lengths are in units of the parent's width. The steps:

1. order the children into levels (feedback edges are left out, constants sit
   beside the part they feed);
2. order each level so that connected children stand at similar heights;
3. split a level that is too tall into sub-columns, at the split that lets the
   children be drawn largest (one common scale, so equal parts look equal);
4. set the heights so that wires run straight where they can, keeping the
   sub-columns of a level in rows, as a table, then move any other child off
   the wires that only pass it;
5. do 1 to 4 in several ways, keep the drawing layout_score likes best, and
   shift its rows, chains and single children while that score improves.
"""
from __future__ import annotations

from bisect import bisect_left, insort
from dataclasses import dataclass, field
import math
import re

import layout_score

# In units of the common scale (a two-input gate is about 1 x 1).
GAP_X = .42          # clear width between two columns, beside the pin stubs
GAP_Y = .34          # clear height between two children of a column
MAX_WIDTH = .4       # largest child, as a fraction of the parent's width
VIEW_ASPECT = .78    # height over width of the canvas a root is fitted in
PIN_SPACING = 1.15   # as PIN_SPACING_CLEARANCE_RATIO in server.py
SWEEPS = 10
ASPECTS = (.4, .5, .6, .72, .85, 1.0, 1.2)
KEEP_SIZE = .9       # smallest scale of another arrangement, against the first
POLISH = 500         # drawings tried when parts are shifted at the end
SPLITS = 6           # divisions into columns that are drawn and compared
FOLD_LEVELS = 8      # a chain with this many levels may wrap into rows
READABLE = .06       # size of a part up to which wrapping is worth its longer wires
WIRING = ("Rewire", "BitSplitter", "BitJoiner", "ANDGate", "ORGate", "XORGate", "NOTGate")
STATE_TYPES = re.compile(r"^(DFlipFlop|FlipFlopCell|ClockedStateBit|Register<\d+>|\w*Register(Bank)?<.*)$")


@dataclass
class Node:
    """One child: its proportions and pins (name -> height as a fraction of
    the child's own height, 0 at the top)."""
    key: str
    name: str
    kind: str = ""
    aspect: float = 1.0
    stub: float = .055
    inputs: dict[str, float] = field(default_factory=dict)
    outputs: dict[str, float] = field(default_factory=dict)
    composite: bool = False

    def natural_width(self) -> float:
        """Width at scale 1: similar areas for similar parts, a little more
        for a part with parts or many pins, a little less for a constant."""
        pins = max(len(self.inputs), len(self.outputs), 1)
        weight = 1 + .12 * math.log2(max(1, pins / 2))
        if self.composite:
            weight += .3
        if not self.inputs:
            weight *= .8
        return weight / math.sqrt(min(6, max(.3, self.aspect)))


@dataclass
class Net:
    """A signal: source and sinks as (child key or None for the parent, pin)."""
    source: tuple[str | None, str]
    sinks: list[tuple[str | None, str]]


def pin_heights(names, aspect: float, title: float) -> dict[str, float]:
    """Pin name -> fraction of the part's height, as `layoutPins` in app.js."""
    top = min(.95, title / max(aspect, .01))
    return {name: top + (1 - top) * (index + 1) / (len(names) + 1) for index, name in enumerate(names)}


def _natural(text: str):
    return [int(part) if part.isdigit() else part for part in re.split(r"(\d+)", text)]


class _Graph:
    def __init__(self, nodes: list[Node], nets: list[Net]):
        self.nodes = {node.key: node for node in sorted(nodes, key=lambda n: _natural(n.name))}
        self.nets = nets
        # Large pins reach past the top and bottom of their part (by a stub at
        # most); rows are moved as close as .7 of the gap.
        self.gap = max([GAP_Y] + [2 / .7 * node.stub * node.natural_width() for node in nodes])
        edges: dict[tuple[str, str], int] = {}
        self.from_parent: set[str] = set()
        self.to_parent: set[str] = set()
        for net in nets:
            source = net.source[0]
            for sink, _pin in net.sinks:
                if sink is None:
                    if source is not None:
                        self.to_parent.add(source)
                elif source is None:
                    self.from_parent.add(sink)
                elif source != sink:
                    edges[source, sink] = edges.get((source, sink), 0) + 1
        self.edges = edges
        self.state_first = True
        self.state_loop = False   # set by levels(): the other choice differs

    def _components(self, edges) -> list[list[str]]:
        """Strongly connected components (iterative Tarjan)."""
        following: dict[str, list[str]] = {key: [] for key in self.nodes}
        for source, sink in edges:
            following[source].append(sink)
        number: dict[str, int] = {}
        low: dict[str, int] = {}
        stack: list[str] = []
        held: set[str] = set()
        found = []
        for start in self.nodes:
            if start in number:
                continue
            work = [(start, iter(following[start]))]
            number[start] = low[start] = len(number)
            stack.append(start)
            held.add(start)
            while work:
                key, rest = work[-1]
                for other in rest:
                    if other not in number:
                        number[other] = low[other] = len(number)
                        stack.append(other)
                        held.add(other)
                        work.append((other, iter(following[other])))
                        break
                    if other in held:
                        low[key] = min(low[key], number[other])
                else:
                    work.pop()
                    if work:
                        low[work[-1][0]] = min(low[work[-1][0]], low[key])
                    if low[key] == number[key]:
                        group = []
                        while True:
                            member = stack.pop()
                            held.discard(member)
                            group.append(member)
                            if member == key:
                                break
                        found.append(group)
        return found

    def forward_edges(self) -> tuple[dict[tuple[str, str], int], list[tuple[str, str]]]:
        """The edges without feedback, and the pairs of cross-coupled gates
        (a latch) that stand above one another."""
        edges = dict(self.edges)
        pairs = []
        for group in self._components(edges):
            if len(group) < 2:
                continue
            members = set(group)
            inside = {edge for edge in edges if edge[0] in members and edge[1] in members}
            if len(group) == 2 and not any(self.nodes[key].composite or STATE_TYPES.match(self.nodes[key].kind)
                                           for key in group):
                pairs.append(tuple(sorted(group, key=lambda key: _natural(self.nodes[key].name))))
                for edge in inside:
                    del edges[edge]
                continue
            # State holds last cycle's value: its inputs are the return path,
            # or, drawn after the logic that feeds it, its outputs.
            state = {key for key in group if STATE_TYPES.match(self.nodes[key].kind)}
            if state and state != members:
                self.state_loop = True
                back = 1 if self.state_first else 0
                for edge in [edge for edge in inside if edge[back] in state and edge[1 - back] not in state]:
                    del edges[edge]
                    inside.discard(edge)
            self._break_cycles(edges, inside)
        return edges, pairs

    def _break_cycles(self, edges, inside) -> None:
        """Order each remaining cycle greedily (Eades, Lin and Smyth) and drop
        the edges that point back."""
        remaining = {key for edge in inside for key in edge}
        out: dict[str, dict[str, int]] = {key: {} for key in remaining}
        into: dict[str, dict[str, int]] = {key: {} for key in remaining}
        for source, sink in inside:
            weight = self.edges[source, sink]
            out[source][sink] = weight
            into[sink][source] = weight
        first: list[str] = []
        last: list[str] = []
        rank = {key: index for index, key in enumerate(self.nodes)}

        def remove(key):
            remaining.discard(key)
            for other in out[key]:
                into[other].pop(key, None)
            for other in into[key]:
                out[other].pop(key, None)

        while remaining:
            sinks = [key for key in remaining if not out[key]]
            if sinks:
                for key in sorted(sinks, key=rank.get, reverse=True):
                    last.append(key)
                    remove(key)
                continue
            sources = [key for key in remaining if not into[key]]
            if sources:
                for key in sorted(sources, key=rank.get):
                    first.append(key)
                    remove(key)
                continue

            def lead(key):
                bias = (key in self.from_parent) - (key in self.to_parent)
                return (sum(out[key].values()) - sum(into[key].values()) + 3 * bias, -rank[key])
            key = max(remaining, key=lead)
            first.append(key)
            remove(key)
        order = {key: index for index, key in enumerate(first + last[::-1])}
        for source, sink in inside:
            if order[source] > order[sink]:
                edges.pop((source, sink), None)

    def levels(self, balanced=False) -> list[list[str]]:
        """Longest path from the inputs; `balanced` then moves every part with
        room to where its wires are shortest in all (what network simplex
        finds, here by moving one part at a time)."""
        edges, pairs = self.forward_edges()
        before: dict[str, set[str]] = {key: set() for key in self.nodes}
        after: dict[str, set[str]] = {key: set() for key in self.nodes}
        for source, sink in edges:
            before[sink].add(source)
            after[source].add(sink)
        waiting = {key: len(before[key]) for key in self.nodes}
        ready = [key for key in self.nodes if not waiting[key]]
        level = dict.fromkeys(self.nodes, 0)
        order = []
        while ready:
            key = ready.pop()
            order.append(key)
            for other in after[key]:
                level[other] = max(level[other], level[key] + 1)
                waiting[other] -= 1
                if not waiting[other]:
                    ready.append(other)
        for first, second in pairs:
            level[first] = level[second] = max(level[first], level[second])
        # A constant stands beside its first user; a part that fans out more
        # than it gathers stands beside its first user too.
        for key in reversed(order):
            if not after[key]:
                continue
            nearest = min(level[other] for other in after[key]) - 1
            gathered = len(before[key]) + (key in self.from_parent)
            if gathered == 0 or (nearest > level[key] and len(after[key]) > gathered
                                 and key not in self.to_parent):
                level[key] = nearest
        if balanced:
            tied = {key for pair in pairs for key in pair}
            deepest = max(level.values(), default=0)
            for _ in range(12):
                moved = False
                for key in order:
                    if key in tied or not (before[key] or after[key]):
                        continue
                    low = max((level[other] + 1 for other in before[key]), default=0)
                    high = min((level[other] - 1 for other in after[key]), default=deepest)
                    ends = sorted([level[other] + 1 for other in before[key] for _ in range(edges[other, key])]
                                  + [level[other] - 1 for other in after[key] for _ in range(edges[key, other])]
                                  + [0] * (key in self.from_parent) + [deepest] * (key in self.to_parent))
                    wish = max(low, min(high, ends[len(ends) // 2]))
                    if wish != level[key]:
                        level[key], moved = wish, True
                if not moved:
                    break
        self.forward = edges
        used = sorted(set(level.values()))
        result: list[list[str]] = [[] for _ in used]
        for key in self.nodes:
            result[used.index(level[key])].append(key)
        return result


def _order(graph: _Graph, levels: list[list[str]], parent_in, parent_out) -> list[list[str]]:
    """Sort each level by the mean height of its neighbours, a few sweeps in
    both directions; keep the sweep with the shortest vertical runs."""
    left: dict[str, list[tuple[str, int]]] = {key: [] for key in graph.nodes}
    right: dict[str, list[tuple[str, int]]] = {key: [] for key in graph.nodes}
    for (source, sink), weight in graph.edges.items():
        left[sink].append((source, weight))
        right[source].append((sink, weight))
    fixed_left: dict[str, list[float]] = {}
    fixed_right: dict[str, list[float]] = {}
    for net in graph.nets:
        for sink, pin in net.sinks:
            if net.source[0] is None and sink is not None and net.source[1] in parent_in:
                fixed_left.setdefault(sink, []).append(parent_in[net.source[1]])
            elif sink is None and net.source[0] is not None and pin in parent_out:
                fixed_right.setdefault(net.source[0], []).append(parent_out[pin])
    place: dict[str, float] = {}
    rank = {key: index for index, key in enumerate(graph.nodes)}

    def index(level):
        for position, key in enumerate(level):
            place[key] = (position + .5) / len(level)

    def cost():
        total = sum(weight * abs(place[a] - place[b]) for (a, b), weight in graph.edges.items())
        for key, heights in fixed_left.items():
            total += .5 * sum(abs(place[key] - height) for height in heights)
        for key, heights in fixed_right.items():
            total += .5 * sum(abs(place[key] - height) for height in heights)
        return total

    for level in levels:
        index(level)
    best = [list(level) for level in levels]
    best_cost = cost()
    for sweep in range(SWEEPS):
        forward = sweep % 2 == 0
        near, fixed = (left, fixed_left) if forward else (right, fixed_right)
        for level in (levels if forward else levels[::-1]):
            wish = {}
            for key in level:
                total = sum(place[other] * weight for other, weight in near[key]) + .5 * sum(fixed.get(key, ()))
                weight = sum(weight for _, weight in near[key]) + .5 * len(fixed.get(key, ()))
                wish[key] = total / weight if weight else place[key]
            level.sort(key=lambda key: (round(wish[key], 6), rank[key]))
            index(level)
        found = cost()
        if found < best_cost - 1e-9:
            best, best_cost = [list(level) for level in levels], found
    return best


def _order_by_crossings(graph: _Graph, levels: list[list[str]], parent_in, parent_out) -> list[list[str]]:
    """Sort each level for the fewest crossings (Sugiyama, Tagawa and Toda): a
    signal that passes a level takes a place in its order, then neighbours
    trade places while that removes crossings."""
    level_of = {key: number for number, level in enumerate(levels) for key in level}
    rows: list[list] = [list(level) for level in levels]
    links: list[dict] = [{} for _ in levels]  # links[i]: (place in i, place in i + 1) -> signals
    for number, net in enumerate(graph.nets):
        source = net.source[0]
        first = 0 if source is None else level_of[source]
        ends = [(level_of[sink], sink) for sink, _ in net.sinks if sink is not None and level_of[sink] > first]
        if source is not None and any(sink is None for sink, _ in net.sinks):
            ends.append((len(levels), None))
        if source is None or not ends:
            continue
        last = max(end for end, _ in ends)
        previous = source
        for level in range(first + 1, last + 1):
            for end, sink in ends:
                if end == level and sink is not None:
                    links[level - 1][previous, sink] = links[level - 1].get((previous, sink), 0) + 1
            if level < last and level < len(levels):
                lane = (number, level)
                rows[level].append(lane)
                links[level - 1][previous, lane] = 1
                previous = lane
    if sum(map(len, rows)) > 1500:
        return _order(graph, levels, parent_in, parent_out)
    left: dict = {key: [] for row in rows for key in row}
    right: dict = {key: [] for row in rows for key in row}
    for between in links:
        for (a, b), weight in between.items():
            right[a].append((b, weight))
            left[b].append((a, weight))
    entry: dict[str, list[float]] = {}
    leave: dict[str, list[float]] = {}
    for net in graph.nets:
        for sink, pin in net.sinks:
            if net.source[0] is None and sink is not None and net.source[1] in parent_in:
                entry.setdefault(sink, []).append(parent_in[net.source[1]])
            elif sink is None and net.source[0] is not None and pin in parent_out:
                leave.setdefault(net.source[0], []).append(parent_out[pin])
    place: dict = {}

    def index(row):
        for position, key in enumerate(row):
            place[key] = position

    def crossings(row, other, near):
        """Between a row and its neighbour (an inversion count)."""
        ends: list[int] = []
        count = 0
        for key in row:
            mine = sorted((place[to], weight) for to, weight in near[key])
            for position, weight in mine:
                count += weight * (len(ends) - bisect_left(ends, position + 1))
            for position, weight in mine:
                insort(ends, position)
        return count

    def pair(a, b, near):
        """Crossings of a above b, less those of b above a."""
        return sum(wa * wb * ((place[x] > place[y]) - (place[x] < place[y]))
                   for x, wa in near[a] for y, wb in near[b])

    for row in rows:
        index(row)
    best, least = [list(row) for row in rows], None
    for sweep in range(SWEEPS):
        forward = sweep % 2 == 0
        near, fixed = (left, entry) if forward else (right, leave)
        for number in (range(len(rows)) if forward else range(len(rows) - 1, -1, -1)):
            row = rows[number]
            beside = rows[number - 1] if forward and number else rows[number + 1] if not forward and number + 1 < len(rows) else row
            wish = {}
            for key in row:
                points = [((place[to] + .5) / len(beside), weight) for to, weight in near[key]]
                points += [(height, .5) for height in fixed.get(key, ())]
                total = sum(weight for _, weight in points)
                wish[key] = sum(at * weight for at, weight in points) / total if total else (place[key] + .5) / len(row)
            row.sort(key=lambda key: (round(wish[key], 6), place[key]))
            index(row)
            if len(row) <= 120:
                for _ in range(4):
                    moved = False
                    for at in range(len(row) - 1):
                        a, b = row[at], row[at + 1]
                        if pair(a, b, left) + pair(a, b, right) > 0:
                            row[at], row[at + 1] = b, a
                            place[a], place[b], moved = at + 1, at, True
                    if not moved:
                        break
        found = sum(crossings(rows[number], rows[number + 1], right) for number in range(len(rows) - 1))
        if least is None or found < least:
            best, least = [list(row) for row in rows], found
    return [[key for key in row if not isinstance(key, tuple)] for row in best]


def _fit(columns_of, natural_heights, extents, width, height):
    """Scale of one split: `columns_of` columns per level."""
    columns = sum(columns_of)
    across = sum(count * extent for count, extent in zip(columns_of, extents)) + GAP_X * (columns + 1)
    down = max((total / count for total, count in zip(natural_heights, columns_of)), default=1)
    return min(width / across, height / max(down, .01))


def _splits(graph, levels, width, height):
    """Ways to divide the levels into sub-columns, each as (value, scale,
    columns per level), the most promising first. A split draws every
    child larger, but its wires then pass its own sub-columns, so each split
    must earn its place, more so for parts with many pins."""
    sizes = []
    extents = []
    for level in levels:
        natural = {key: graph.nodes[key].natural_width() for key in level}
        sizes.append([natural[key] * graph.nodes[key].aspect + graph.gap for key in level])
        extents.append(max(natural[key] * (1 + 2 * graph.nodes[key].stub) for key in level))
    totals = [sum(size) for size in sizes]
    tallest = [max(size) for size in sizes]
    limits = sorted({total / count for total, size in zip(totals, sizes)
                     for count in range(1, min(len(size), 40) + 1)}, reverse=True)
    cost = [min(.45, .055 * sum(len(graph.nodes[key].inputs) + len(graph.nodes[key].outputs) for key in level)
                / len(level)) for level in levels]
    options = []
    for limit in limits:
        counts = [max(1, min(len(size), math.ceil(total / limit - 1e-9))) for total, size in zip(totals, sizes)]
        # Rows of unequal height: a column can be taller than the average.
        down = [max(total / count + (one if count > 1 else 0) * .25, one)
                * (1 if count == 1 else count) for total, count, one in zip(totals, counts, tallest)]
        scale = _fit(counts, down, extents, width, height)
        penalty = sum(weight * math.log2(count) for weight, count in zip(cost, counts))
        options.append((scale * math.exp(-penalty), scale, counts))
    return sorted(options, key=lambda option: (-option[0], sum(option[2])))


def _columns(levels, counts):
    result = []
    for level, count in zip(levels, counts):
        # Row by row, so neighbours in the order keep a similar height.
        result += [level[start::count] for start in range(count)]
    return result


def _stack(wishes, heights, gap, top, bottom):
    """Tops nearest to the wishes for children in a fixed order (least
    squares by pooling adjacent violators)."""
    blocks: list[list[float]] = []  # [sum of shifted wishes, count]
    offsets = []
    offset = 0.0
    for wish, height in zip(wishes, heights):
        offsets.append(offset)
        blocks.append([wish - offset, 1])
        offset += height + gap
        while len(blocks) > 1 and blocks[-2][0] / blocks[-2][1] > blocks[-1][0] / blocks[-1][1]:
            total, count = blocks.pop()
            blocks[-1][0] += total
            blocks[-1][1] += count
    latest = bottom - (offset - gap)
    result = []
    for total, count in blocks:
        start = max(top, min(latest, total / count))
        for _ in range(count):
            result.append(start + offsets[len(result)])
    return result


def _median(values):
    """Weighted median of (value, weight): straight for the middle wire of an
    odd number, half way between the middle two of an even one (a light third
    wire, such as the select of a multiplexer tree, does not tip it)."""
    values = sorted(values)
    half = sum(weight for _, weight in values) / 2
    total = 0
    for index, (value, weight) in enumerate(values):
        total += weight
        if abs(total - half) <= .1 * half and index + 1 < len(values):
            return (value + values[index + 1][0]) / 2
        if total > half:
            return value
    return values[-1][0]


def place(nodes: list[Node], nets: list[Net], parent_aspect: float, title: float, margin: float,
          parent_inputs: dict[str, float] | None = None, parent_outputs: dict[str, float] | None = None,
          polish: bool = True):
    """Child name -> {"rel_pos": [x, y], "rel_width": w}. `title` and `margin`
    are the title bar's height and the side margin in parent widths; the
    parent's pin heights are fractions of its height."""
    if not nodes:
        return {}
    parent_in, parent_out = parent_inputs or {}, parent_outputs or {}
    height = parent_aspect - title - 2 * _pad(parent_aspect, title)
    limit = _widest(nodes) / max(node.natural_width() for node in nodes)
    best, least, largest, wrapped = None, None, 0, None

    def measure(drawing):
        return layout_score.score(nodes, nets, drawing, parent_aspect, margin, parent_in, parent_out)

    def wrapped_cost(drawing):
        found = measure(drawing)
        found.size = min(found.size, READABLE)
        return found.cost()

    tried = set()
    for state_first, balanced in ((True, False), (True, True), (False, False), (False, True)):
        if not state_first and not graph.state_loop:
            break
        for order in (_order, _order_by_crossings):
            graph = _Graph(nodes, nets)
            graph.state_first = state_first
            levels = order(graph, graph.levels(balanced), parent_in, parent_out)
            splits = _splits(graph, levels, 1 - 2 * margin, height)
            for _, scale, counts in splits[:SPLITS]:
                # Fewer wires over parts are no reason to draw the parts small.
                largest = max(largest, splits[0][1])
                if scale < KEEP_SIZE * min(largest, limit):
                    continue
                if (key := repr((levels, counts))) in tried:
                    continue
                tried.add(key)
                found = _place(graph, levels, counts, scale, parent_aspect, title, margin, parent_in, parent_out)
                cost = layout_score.score(nodes, nets, found, parent_aspect, margin, parent_in, parent_out).cost()
                if least is None or cost < least - (.02 if len(tried) > 1 else 0):
                    best, least = found, cost
            for bands in (2, 3) if len(levels) >= FOLD_LEVELS and len(nodes) <= 700 else ():
                found = _folded(graph, levels, bands, parent_aspect, title, margin, parent_in, parent_out)
                # Wrapping is only for larger parts.
                if found is None or measure(found).size <= measure(best).size:
                    continue
                cost = wrapped_cost(found)
                if wrapped is None or cost < wrapped_cost(wrapped):
                    wrapped = found
    drawings = [best] if wrapped is None else [best, wrapped]
    if polish:
        drawings = [_polish(nodes, nets, drawing, measure(drawing).cost(), parent_aspect, title, margin,
                            parent_in, parent_out) for drawing in drawings]
    if wrapped is not None and wrapped_cost(drawings[1]) < measure(drawings[0]).cost() - .1:
        return drawings[1]
    return drawings[0]


def _folded(graph, levels, bands, aspect, title, margin, parent_in, parent_out):
    """A long chain wrapped into rows, as text is: each row its own drawing,
    all at one scale. None when there is no place to cut, when the rows have no
    room for their parts, or when most of it is a chain of equal parts (a ripple
    adder), which reads best unbroken."""
    width = 1 - 2 * margin
    level_of = {key: index for index, level in enumerate(levels) for key in level}
    if any(len(chain) >= len(levels) / 2 for chain in _chains(list(graph.nodes.values()), graph.nets, level_of)):
        return None
    extents = [max(graph.nodes[key].natural_width() * (1 + 2 * graph.nodes[key].stub) for key in level) + GAP_X
               for level in levels]
    # Cut near equal widths, where the fewest signals go on to the next row.
    spans = [(level_of[net.source[0]], max((level_of[sink] for sink, _ in net.sinks if sink is not None), default=0))
             for net in graph.nets if net.source[0] is not None]
    cuts, total = [0], sum(extents)
    before = [sum(extents[:index]) for index in range(len(levels) + 1)]
    for band in range(1, bands):
        wish = total * band / bands
        near = [index for index in range(cuts[-1] + 1, len(levels) - (bands - band) + 1)
                if abs(before[index] - wish) < .5 * total / bands / 2]
        if not near:
            return None
        cuts.append(min(near, key=lambda cut: (sum(first < cut <= last for first, last in spans)
                                               + 8 * abs(before[cut] - wish) / total, cut)))
    cuts.append(len(levels))
    rows = [levels[first:last] for first, last in zip(cuts, cuts[1:])]
    tall = [max(sum(graph.nodes[key].natural_width() * graph.nodes[key].aspect + graph.gap for key in level)
                for level in row) for row in rows]
    parts = []
    top = title
    for row, height in zip(rows, tall):
        bottom = top + (aspect - title) * height / sum(tall)
        members = {key for level in row for key in level}
        inside = _Graph([graph.nodes[key] for key in members], [
            Net(net.source, sinks) for net in graph.nets if net.source[0] is None or net.source[0] in members
            if (sinks := [end for end in net.sinks if end[0] is None or end[0] in members])])
        options = _splits(inside, row, width, bottom - top - 2 * _pad(bottom, top))
        parts.append((inside, row, options[0][2], options[0][1], top, bottom))
        top = bottom
    scale = min(part[3] for part in parts)
    for _ in range(2):
        if scale <= 0:
            return None
        result = {}
        for inside, row, counts, _scale, top, bottom in parts:
            # The row's box ends at `bottom`: heights are fractions of that.
            heights = [{pin: height * aspect / bottom for pin, height in pins.items()} for pins in (parent_in, parent_out)]
            for name, box in _place(inside, row, counts, scale, bottom, top, margin, *heights).items():
                result[name] = {"rel_pos": [box["rel_pos"][0], box["rel_pos"][1] * bottom / aspect],
                                "rel_width": box["rel_width"]}
        drawn = min(result[node.name]["rel_width"] / node.natural_width() for node in graph.nodes.values())
        if drawn > .999 * scale:
            break
        scale = drawn
    return result if drawn > 0 else None


def _widest(nodes) -> float:
    """A part alone, or beside one other, may be larger."""
    return {1: .5, 2: .44}.get(len(nodes), MAX_WIDTH)


def _polish(nodes, nets, placed, least, aspect, title, margin, parent_in, parent_out):
    """Shift rows of parts, then single parts, up or down wherever the drawing
    as a whole scores better: a chain steps aside for the wires that pass it."""
    if len(nodes) > 160:
        return placed
    pad = _pad(aspect, title) / 2
    top, bottom = title + pad, aspect - pad
    gap = .6 * max([GAP_Y] + [2 / .6 * node.stub * node.natural_width() for node in nodes])
    scale = min(placed[node.name]["rel_width"] / node.natural_width() for node in nodes)
    x = {node.key: placed[node.name]["rel_pos"][0] for node in nodes}
    y = {node.key: placed[node.name]["rel_pos"][1] * aspect for node in nodes}
    wide = {node.key: placed[node.name]["rel_width"] for node in nodes}
    high = {node.key: wide[node.key] * node.aspect for node in nodes}

    def drawing():
        return {node.name: {"rel_pos": [x[node.key], y[node.key] / aspect], "rel_width": wide[node.key]} for node in nodes}

    # Parts side by side that share a wire and a height form a row.
    links: dict[str, set[str]] = {node.key: set() for node in nodes}
    for net in nets:
        for sink, _ in net.sinks:
            if net.source[0] is not None and sink is not None and net.source[0] != sink:
                links[net.source[0]].add(sink)
                links[sink].add(net.source[0])
    centre = lambda key: y[key] + high[key] / 2
    rows, seen = [], set()
    for node in nodes:
        if node.key in seen:
            continue
        row, waiting = [], [node.key]
        seen.add(node.key)
        while waiting:
            key = waiting.pop()
            row.append(key)
            for other in links[key]:
                if other not in seen and abs(centre(other) - centre(key)) < .02 * scale:
                    seen.add(other)
                    waiting.append(other)
        rows.append(row)
    # A table keeps its rows: parts of a kind at one distance are not shifted.
    kinds: dict[tuple, int] = {}
    for node in nodes:
        kinds[node.kind, round(x[node.key], 4)] = kinds.get((node.kind, round(x[node.key], 4)), 0) + 1
    array = {node.key for node in nodes if kinds[node.kind, round(x[node.key], 4)] > 3}
    groups = sorted((row for row in rows if len(row) > 1 and not array & set(row)), key=len, reverse=True)
    # A chain of equal parts stays one figure: level, or an even staircase.
    chains = _chains(nodes, nets, x)
    chained = {key for chain in chains for key in chain}
    groups = chains + [row for row in groups if not chained & set(row)]
    groups += [[node.key] for node in nodes if node.key not in array | chained]
    groups.append([node.key for node in nodes])   # the drawing as a whole
    feeders = layout_score.branches(nets)
    tries = 0
    for _ in range(3):
        moved = False
        for group in groups:
            members = set(group)
            low, high_end = top - min(y[key] for key in group), bottom - max(y[key] + high[key] for key in group)
            for key in group:
                for other in y:
                    if other in members or x[other] >= x[key] + wide[key] or x[key] >= x[other] + wide[other]:
                        continue
                    if centre(other) < centre(key):
                        low = max(low, y[other] + high[other] + gap * scale - y[key])
                    else:
                        high_end = min(high_end, y[other] - gap * scale - y[key] - high[key])
            if high_end - low < .02 * scale:
                continue
            steps = {low, high_end, (low + high_end) / 2}
            steps |= {low + (high_end - low) * part / 12 for part in range(1, 12)}
            if len(group) == len(nodes):
                steps.add((low + high_end) / 2)
            if len(group) == 1:
                # Heights at which one of its wires is straight, or level with a neighbour.
                steps |= {centre(other) - centre(group[0]) for other in links[group[0]]}
                feeding = [centre(other) for other in feeders.get(group[0], ())]
                if feeding:
                    steps.add(sum(feeding) / len(feeding) - centre(group[0]))
                steps |= _straight(group[0], nodes, nets, y, high, aspect, parent_in, parent_out)
            best = 0.0
            before = {key: y[key] for key in group}
            if group in chains:
                tries, least, found = _slant(group, members, x, y, wide, high, top, bottom, gap * scale, least, tries,
                                             lambda: layout_score.score(nodes, nets, drawing(), aspect, margin,
                                                                        parent_in, parent_out).cost())
                moved |= found
                continue
            for step in sorted(steps):
                if not low <= step <= high_end or tries > POLISH:
                    continue
                tries += 1
                for key in group:
                    y[key] = before[key] + step
                cost = layout_score.score(nodes, nets, drawing(), aspect, margin, parent_in, parent_out).cost()
                if cost < least - .004:
                    best, least, moved = step, cost, True
            for key in group:
                y[key] = before[key] + best
        if not moved or tries > POLISH:
            break
    return drawing()


def _chains(nodes, nets, x):
    """Three or more parts of a family, each feeding the next (the full
    adders of a ripple adder, the stages of a shifter), left to right."""
    family = {node.key: re.split(r"[<\[]", node.kind)[0] for node in nodes}
    after: dict[str, set[str]] = {node.key: set() for node in nodes}
    before: dict[str, set[str]] = {node.key: set() for node in nodes}
    for net in nets:
        source = net.source[0]
        for sink, _ in net.sinks:
            if source is not None and sink is not None and source != sink and family[source] == family[sink]:
                after[source].add(sink)
                before[sink].add(source)
    result = []
    for node in nodes:
        if before[node.key] or len(after[node.key]) != 1:
            continue
        chain = [node.key]
        while len(after[chain[-1]]) == 1:
            following = next(iter(after[chain[-1]]))
            if len(before[following]) != 1 or following in chain or x[following] <= x[chain[-1]]:
                break
            chain.append(following)
        if len(chain) > 2 and not after[chain[-1]] and not family[node.key] in WIRING:
            result.append(chain)
    return result


def _slant(chain, members, x, y, wide, high, top, bottom, gap, least, tries, cost):
    """Give a chain the height and the even slope that score best."""
    before = {key: y[key] for key in chain}
    tall = max(high[key] for key in chain)
    middle = (len(chain) - 1) / 2
    others = [key for key in y if key not in members]
    best = None
    level = y[chain[0]] + high[chain[0]] / 2
    for slope in (0, .25, -.25, .5, -.5, .75, -.75, 1, -1):
        reach = abs(slope) * tall * middle + tall / 2
        low, highest = top + reach, bottom - reach
        if highest < low:
            continue
        for part in (level, *(low + (highest - low) * step / 16 for step in range(17))):
            if not low - 1e-9 <= part <= highest + 1e-9 or tries > POLISH:
                continue
            for place, key in enumerate(chain):
                y[key] = part + slope * tall * (place - middle) - high[key] / 2
            if any(x[other] < x[key] + wide[key] and x[key] < x[other] + wide[other]
                   and y[other] < y[key] + high[key] + gap and y[key] < y[other] + high[other] + gap
                   for key in chain for other in others):
                continue
            tries += 1
            # A level chain is worth a few bends.
            value = cost() + .1 * (slope != 0)
            if value < least - .004:
                least, best = value, {key: y[key] for key in chain}
    y.update(best or before)
    return tries, least, best is not None


def _straight(key, nodes, nets, y, high, aspect, parent_in, parent_out):
    """Shifts of a part that make one of its wires straight."""
    pins = {node.key: node for node in nodes}
    found = set()
    for net in nets:
        source, pin = net.source
        if source is not None and pin not in pins[source].outputs or source is None and pin not in parent_in:
            continue
        start = parent_in[pin] * aspect if source is None else y[source] + pins[source].outputs[pin] * high[source]
        for sink, sink_pin in net.sinks:
            if (sink == key) == (source == key):
                continue
            if sink is not None and sink_pin not in pins[sink].inputs or sink is None and sink_pin not in parent_out:
                continue
            end = parent_out[sink_pin] * aspect if sink is None else y[sink] + pins[sink].inputs[sink_pin] * high[sink]
            found.add(start - end if sink == key else end - start)
    return found


def best_aspect(nodes: list[Node], nets: list[Net], minimum: float, title: float, margin: float,
                inputs=(), outputs=(), root=False) -> float:
    """Height over width, at least `minimum` (what the pins need), with which
    the part reads best. Inside another part a box is given an area, on the
    canvas of a scenario a width up to VIEW_ASPECT: its children are measured
    as large as they are then drawn."""
    best, least = minimum, None
    for aspect in sorted({round(minimum, 3), *(choice for choice in ASPECTS if choice >= minimum)}):
        parent_in, parent_out = pin_heights(inputs, aspect, title), pin_heights(outputs, aspect, title)
        if aspect - title < .12:
            continue
        found = layout_score.score(nodes, nets, place(nodes, nets, aspect, title, margin, parent_in, parent_out,
                                                        polish=len(nodes) <= 12),
                                   aspect, margin, parent_in, parent_out)
        found.size *= min(1, VIEW_ASPECT / aspect) * aspect ** -.15 if root else aspect ** -.5
        cost = found.cost()
        if least is None or cost < least - .01:
            best, least = aspect, cost
    return best


def _pad(aspect, title):
    return .05 * max(.1, aspect - title)


def _place(graph, levels, counts, scale, parent_aspect, title, margin, parent_in, parent_out):
    """The drawing for one order and one division into columns."""
    pad = _pad(parent_aspect, title)
    top, bottom = title + pad, parent_aspect - pad
    width = 1 - 2 * margin
    columns = _columns(levels, counts)
    size = {}
    largest = max(node.natural_width() for node in graph.nodes.values())
    scale = min(scale, _widest(list(graph.nodes.values())) / largest)
    # Exact fit: columns after the split are uneven.
    for column in columns:
        natural = sum(graph.nodes[key].natural_width() * graph.nodes[key].aspect + graph.gap for key in column) - graph.gap
        # A child's end pins reach a little past its box.
        scale = min(scale, (bottom - top) / natural)
    for key, node in graph.nodes.items():
        w = node.natural_width() * scale
        size[key] = (w, w * node.aspect)

    # Children centred in their column, the spare width shared by the gutters.
    extents = [max(size[key][0] * (1 + 2 * graph.nodes[key].stub) for key in column) for column in columns]
    spare = (width - sum(extents)) / (len(columns) + 1)
    column_of = {}
    centre = {}
    x = margin + spare
    for index, (column, extent) in enumerate(zip(columns, extents)):
        for key in column:
            column_of[key] = index
            centre[key] = x + extent / 2
        x += extent + spare

    tables = _tables(columns, counts, size, bottom - top, .7 * graph.gap * scale)
    y = _heights(graph, columns, tables, column_of, size, scale, top, bottom, parent_aspect, parent_in, parent_out)
    return {graph.nodes[key].name: {"rel_pos": [centre[key] - size[key][0] / 2, y[key] / parent_aspect],
                                    "rel_width": size[key][0]} for key in graph.nodes}


def _tables(columns, counts, size, space, gap):
    """The split levels, each as (its column numbers, the height of each row):
    side by side, its columns are drawn as a table with level rows. A level
    whose tallest parts would not fit row by row keeps separate columns."""
    result = []
    first = 0
    for count in counts:
        group = range(first, first + count)
        first += count
        rows = [max(size[columns[number][row]][1] for number in group if row < len(columns[number]))
                for row in range(len(columns[group[0]]))]
        if count > 1 and sum(rows) + gap * (len(rows) - 1) <= space + 1e-9:
            result.append((group, rows))
    return result


def _heights(graph, columns, tables, column_of, size, scale, top, bottom, aspect, parent_in, parent_out):
    # Each connection: (other key or None, other pin height, own pin height, weight)
    left: dict[str, list] = {key: [] for key in graph.nodes}
    right: dict[str, list] = {key: [] for key in graph.nodes}
    reach: dict[str, set[str]] = {key: set() for key in graph.nodes}
    for net in graph.nets:
        if net.source[0] is not None:
            reach[net.source[0]].update(sink for sink, _ in net.sinks if sink is not None)
    for net in graph.nets:
        source, pin = net.source
        if source is not None and pin not in graph.nodes[source].outputs:
            continue
        for sink, sink_pin in net.sinks:
            if source is None and sink is not None:
                if pin in parent_in and sink_pin in graph.nodes[sink].inputs:
                    left[sink].append((None, parent_in[pin] * aspect, graph.nodes[sink].inputs[sink_pin], .3))
            elif sink is None and source is not None:
                if sink_pin in parent_out:
                    right[source].append((None, parent_out[sink_pin] * aspect, graph.nodes[source].outputs[pin], .3))
            elif source is not None and source != sink and sink_pin in graph.nodes[sink].inputs:
                a, b = graph.nodes[source].outputs[pin], graph.nodes[sink].inputs[sink_pin]
                if column_of[source] < column_of[sink]:
                    near = 1 if column_of[sink] - column_of[source] == 1 else .6
                    # One of many parts a splitter or select feeds follows
                    # its other wires first.
                    near /= math.sqrt(len(reach[source]))
                    left[sink].append((source, a, b, near))
                    right[source].append((sink, b, a, near))

    # One clear height between children for every column: as wide as the
    # fullest column allows, but no wider than a child or so.
    y: dict[str, float] = {}
    totals = [sum(size[key][1] for key in column) for column in columns]
    pitch = min([1.1 * scale] + [(.92 * (bottom - top) - total) / (len(column) - 1)
                                 for column, total in zip(columns, totals) if len(column) > 1])
    pitch = max(pitch, graph.gap * scale)
    gaps = []
    for column, total in zip(columns, totals):
        fits = (bottom - top - total) / (len(column) - 1) if len(column) > 1 else 0
        gaps.append(max(0.0, min(fits, pitch)))
        used = total + gaps[-1] * (len(column) - 1)
        start = top + (bottom - top - used) / 2
        for key in column:
            y[key] = start
            start += size[key][1] + gaps[-1]

    def wish(key, sides):
        wishes = []
        for side in sides:
            for other, other_pin, own_pin, weight in side[key]:
                own = size[key][1]
                if other is None:
                    wishes.append((other_pin - own_pin * own, weight))
                    continue
                straight = y[other] + other_pin * size[other][1] - own_pin * own
                level = y[other] + (size[other][1] - own) / 2
                # A chain of parts stands in one row, not in a staircase made
                # by the small offsets between its pins.
                near = abs(straight - level) < .4 * max(own, size[other][1])
                wishes.append((level if near else straight, weight))
        return _median(wishes) if wishes else y[key]

    def full(number):
        # A full column keeps its even pitch; the others follow their wires.
        return totals[number] + gaps[number] * (len(columns[number]) - 1) > .86 * (bottom - top)

    table_of = {number: table for table in tables for number in table[0]}

    def level_rows(table):
        # Evenly spaced rows about the middle of where the columns stood.
        group, rows = table
        keys = [key for number in group for key in columns[number]]
        first, last = min(y[key] for key in keys), max(y[key] + size[key][1] for key in keys)
        gap = 0
        if len(rows) > 1:
            gap = min(bottom - top - sum(rows), max(last - first - sum(rows), .7 * graph.gap * scale * (len(rows) - 1)))
            gap = min(gap / (len(rows) - 1), max(pitch, 1.1 * scale))
        used = sum(rows) + gap * (len(rows) - 1)
        start = max(top, min(bottom - used, (first + last - used) / 2))
        for row, height in enumerate(rows):
            for number in group:
                if row < len(columns[number]):
                    key = columns[number][row]
                    y[key] = start + (height - size[key][1]) / 2
            start += height + gap

    for table in tables:
        level_rows(table)
    passes = 8 if len(graph.nodes) <= 400 else 3
    for index in range(passes):
        last = index == passes - 1
        forward = index % 2 == 1 or last
        order = list(enumerate(columns))
        for number, column in (order if forward else order[::-1]):
            if full(number):
                continue
            heights = [size[key][1] for key in column]
            sides = (left,) if forward else (right,)
            wishes = [wish(key, sides if sides[0][key] else (left, right)) for key in column]
            for key, position in zip(column, _stack(wishes, heights, gaps[number], top, bottom)):
                y[key] = position
            table = table_of.get(number)
            if table is not None and number == (table[0][-1] if forward else table[0][0]):
                level_rows(table)
    # The drawing as a whole stands in the middle of the box, its rows moved
    # apart where it leaves most of the height empty. Moving the centres keeps
    # level parts level.
    first, last = min(y.values()), max(y[key] + size[key][1] for key in y)
    stretch = max(1.0, min(1.8, .8 * (bottom - top) / max(last - first, 1e-9)))
    for key in y:
        half = size[key][1] / 2
        y[key] = (top + bottom) / 2 + (y[key] + half - (first + last) / 2) * stretch - half
    if len(graph.nodes) <= 700:
        _clear_lanes(graph, columns, table_of, column_of, size, scale, top, bottom, aspect, y, parent_in, parent_out)
    return y


def _clear_lanes(graph, columns, fixed, column_of, size, scale, top, bottom, aspect, y, parent_in, parent_out):
    """Move children, within the free space around them, off the wires that
    only pass their column. A wire runs at its source pin's height up to its
    sink's column (`routeForward` in wire_geometry.js)."""
    lanes: list[list[float]] = [[] for _ in columns]

    def add(first, last, height):
        for index in range(max(0, first), min(last, len(columns))):
            insort(lanes[index], height)

    for net in graph.nets:
        if net.source[0] is None and net.source[1] in parent_in:
            ends = [column_of[sink] for sink, _ in net.sinks if sink is not None]
            if ends:
                add(0, max(ends), parent_in[net.source[1]] * aspect)
    outgoing: dict[str, list[tuple[float, int]]] = {}
    for net in graph.nets:
        source, pin = net.source
        if source is None or pin not in graph.nodes[source].outputs:
            continue
        ends = [len(columns) if sink is None else column_of[sink] for sink, _ in net.sinks if sink != source]
        if ends and max(ends) > column_of[source]:
            outgoing.setdefault(source, []).append((graph.nodes[source].outputs[pin], max(ends)))
    clear = .12 * scale
    neighbours: dict[str, set[str]] = {key: set() for key in graph.nodes}
    for net in graph.nets:
        for sink, _ in net.sinks:
            if net.source[0] is not None and sink is not None and abs(column_of[net.source[0]] - column_of[sink]) == 1:
                neighbours[net.source[0]].add(sink)
                neighbours[sink].add(net.source[0])
    for index, column in enumerate(columns):
        crossing = lanes[index]
        if crossing and index not in fixed:
            for place_in, key in enumerate(column):
                height = size[key][1]
                low = top if place_in == 0 else y[column[place_in - 1]] + size[column[place_in - 1]][1] + graph.gap * scale * .7
                high = (bottom if place_in == len(column) - 1 else y[column[place_in + 1]] - graph.gap * scale * .7) - height
                if high <= low:
                    continue

                def hits(start):
                    return bisect_left(crossing, start + height + clear) - bisect_left(crossing, start - clear)
                here = hits(y[key])
                if not here:
                    continue
                near = crossing[bisect_left(crossing, low - height):bisect_left(crossing, high + 2 * height)]
                choices = [y[key], low, high]
                choices += [value for lane in near for value in (lane + clear * 1.05, lane - height - clear * 1.05)
                            if low <= value <= high]
                # One wire avoided is worth a move of about one gate height,
                # but a chain of parts stays in its row.
                middle = y[key] + height / 2
                chained = any(abs(y[other] + size[other][1] / 2 - middle) < .1 * scale for other in neighbours[key])
                cost = 40 if chained else .8
                y[key] = min(choices, key=lambda start: (hits(start) + cost * abs(start - y[key]) / max(scale, 1e-9)))
        for key in column:
            for fraction, end in outgoing.get(key, ()):
                add(index + 1, end, y[key] + fraction * size[key][1])
