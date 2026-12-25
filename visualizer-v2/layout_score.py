"""How good a drawing is, measured on its wires as the browser draws them.

Geometry only, like graph_layout. A wire leaves its source to the right at the
pin's height, runs to the stub of its sink and bends there (`routeForward` in
static/wire_geometry.js); one that must go back turns round half way between
its two ends. All lengths are in units of the parent's width.
"""
from __future__ import annotations

from bisect import bisect_left, bisect_right, insort
from collections import defaultdict
from dataclasses import dataclass
import math


@dataclass
class Score:
    size: float = 0       # mean side of a child (geometric)
    wires: int = 0        # connections, one for each sink
    length: float = 0     # drawn wire, runs shared by the sinks of a signal once
    crossings: int = 0    # one signal over another
    passes: int = 0       # a signal over a part it does not belong to
    shared: float = 0     # length on which two signals are drawn as one line
    pairs: int = 0        # parts connected with one another
    bends: int = 0        # pairs without a straight wire, not side by side
    tilt: float = 0       # mean height between a part and the middle of the parts that feed it
    lean: float = 0       # the drawing's middle above or below that of its box, in box heights

    def cost(self) -> float:
        """Lower is better: what a reader has to untangle for each wire,
        against how large the parts are drawn."""
        wires = max(1, self.wires)
        return (1.2 * self.passes / wires + .22 * math.log1p(self.crossings / wires) + .5 * self.length / wires
                + .5 * self.shared / wires + .35 * self.bends / max(1, self.pairs) + 2 * self.tilt + 4 * max(0, self.lean - .04)
                - .9 * math.log(max(self.size, 1e-6)))


def routes(nodes, nets, boxes, aspect, margin, parent_in, parent_out):
    """Per net: the parts at its ends, its level runs (y, left, right), its
    upright runs (x, top, bottom), overlapping runs of one net joined, its
    number of sinks, and the parts it reaches in a straight line."""
    known = {node.key: node for node in nodes}
    result = []
    for net in nets:
        source, pin = net.source
        if source is None:
            if pin not in parent_in:
                continue
            start = (margin, parent_in[pin] * aspect)
        else:
            if pin not in known[source].outputs:
                continue
            x, y, w, h = boxes[source]
            start = (x + w * (1 + known[source].stub), y + known[source].outputs[pin] * h)
        level, upright, ends, straight = defaultdict(list), defaultdict(list), 0, set()
        for sink, sink_pin in net.sinks:
            if sink is None:
                if sink_pin not in parent_out:
                    continue
                end = (1 - margin, parent_out[sink_pin] * aspect)
            else:
                if sink_pin not in known[sink].inputs:
                    continue
                x, y, w, h = boxes[sink]
                end = (x - w * known[sink].stub, y + known[sink].inputs[sink_pin] * h)
            ends += 1
            if end[0] >= start[0] and abs(end[1] - start[1]) < 1e-4:
                straight.add((source, sink))
            if end[0] >= start[0]:
                level[start[1]].append((start[0], end[0]))
                upright[end[0]].append((min(start[1], end[1]), max(start[1], end[1])))
            else:
                turn = (start[1] + end[1]) / 2
                level[turn].append((end[0], start[0]))
                upright[start[0]].append((min(start[1], turn), max(start[1], turn)))
                upright[end[0]].append((min(end[1], turn), max(end[1], turn)))
        if ends:
            join = lambda runs: [(at, first, last) for at, spans in runs.items() for first, last in _joined(spans)]
            result.append(({source, *(sink for sink, _ in net.sinks)}, join(level), join(upright), ends, straight))
    return result


def branches(nets) -> dict:
    """Part -> the parts that feed it alone. It stands in their middle, as in
    a tree; a splitter or a select that feeds many does not pull at it."""
    fed = defaultdict(set)
    for net in nets:
        if net.source[0] is not None:
            fed[net.source[0]].update(sink for sink, _ in net.sinks if sink != net.source[0])
    result = defaultdict(list)
    for source, sinks in fed.items():
        if len(sinks) == 1 and None not in sinks:
            result[next(iter(sinks))].append(source)
    return result


def _joined(spans):
    spans = sorted(spans)
    result = [list(spans[0])]
    for first, last in spans[1:]:
        if first <= result[-1][1] + 1e-9:
            result[-1][1] = max(result[-1][1], last)
        else:
            result.append([first, last])
    return result


def score(nodes, nets, placements, aspect, margin, parent_in=None, parent_out=None) -> Score:
    """`placements` as graph_layout.place returns them, by child name."""
    boxes = {}
    for node in nodes:
        (x, y), w = placements[node.name]["rel_pos"], placements[node.name]["rel_width"]
        boxes[node.key] = (x, y * aspect, w, w * node.aspect)
    found = Score()
    if not nodes:
        return found
    found.size = math.exp(sum(.5 * math.log(max(w * h, 1e-12)) for _, _, w, h in boxes.values()) / len(boxes))
    drawn = routes(nodes, nets, boxes, aspect, margin, parent_in or {}, parent_out or {})
    level, upright, level_pairs = [], [], set()
    for index, (_, across, down, ends, straight) in enumerate(drawn):
        found.wires += ends
        level_pairs |= straight
        level += [(y, first, last, index) for y, first, last in across if last - first > 1e-9]
        upright += [(x, first, last, index) for x, first, last in down if last - first > 1e-9]
    found.length = sum(last - first for _, first, last, _ in level + upright)

    feeding = branches(nets)
    middle = {key: y + h / 2 for key, (_, y, _, h) in boxes.items()}
    pairs = {(net.source[0], sink) for net in nets if net.source[0] is not None
             for sink, _ in net.sinks if sink not in (None, net.source[0])}
    found.pairs = len(pairs)
    # Branches that join cannot all be straight: tilt measures those.
    joining = {(source, sink) for sink, sources in feeding.items() if len(sources) > 1 for source in sources}
    found.bends = sum(pair not in level_pairs and abs(middle[pair[0]] - middle[pair[1]]) > 1e-4
                      for pair in pairs - joining)
    found.tilt = sum(abs(middle[key] - sum(middle[other] for other in others) / len(others))
                     for key, others in feeding.items() if len(others) > 1) / len(boxes)

    # Pins are spread evenly over the height below the title.
    ends = [height for pins in (parent_in, parent_out) if pins for height in (min(pins.values()), max(pins.values()))]
    if ends:
        body = 2 * (1 - sum(ends) / len(ends))
        middle_of_all = (min(y for _, y, _, _ in boxes.values()) + max(y + h for _, y, _, h in boxes.values())) / 2
        found.lean = abs(middle_of_all / aspect - sum(ends) / len(ends)) / max(body, .01)

    # Crossings: sweep from left to right over the heights of the level runs.
    # A run touching the end of another is a bend, not a crossing.
    near = 1e-6
    events = [(first + near, 0, y, 0) for y, first, last, _ in level]
    events += [(last - near, 2, y, 0) for y, first, last, _ in level]
    events += [(x, 1, first + near, last - near) for x, first, last, _ in upright]
    heights: list[float] = []
    for _, kind, y, end in sorted(events):
        if kind == 0:
            insort(heights, y)
        elif kind == 2:
            place = bisect_left(heights, y)
            if place < len(heights) and heights[place] == y:
                del heights[place]
        else:
            found.crossings += max(0, bisect_right(heights, end) - bisect_left(heights, y))

    level.sort()
    upright.sort()
    at_y, at_x = [run[0] for run in level], [run[0] for run in upright]
    for key, (x, y, w, h) in boxes.items():
        over = {index for _, first, last, index in level[bisect_right(at_y, y + near):bisect_left(at_y, y + h - near)]
                if first < x + w - near and last > x + near and key not in drawn[index][0]}
        over |= {index for _, first, last, index in upright[bisect_right(at_x, x + near):bisect_left(at_x, x + w - near)]
                 if first < y + h - near and last > y + near and key not in drawn[index][0]}
        found.passes += len(over)

    for runs in (level, upright):
        lines = defaultdict(list)
        for at, first, last, _ in runs:
            lines[round(at, 5)].append((first, last))
        for spans in lines.values():
            if len(spans) > 1:
                found.shared += (sum(last - first for first, last in spans)
                                 - sum(last - first for first, last in _joined(spans)))
    return found
