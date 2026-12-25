"""Automatic placement on small circuits, and the overlap check."""
from itertools import combinations
from pathlib import Path
import sys
import unittest

sys.path.append(str(Path(__file__).resolve().parents[2] / "visualizer-v2"))
import graph_layout
import layout_checks
import layout_score
from graph_layout import Net, Node

ASPECT, TITLE, MARGIN = .6, .1, .055


def gate(name, inputs=("A", "B"), aspect=.6):
    return Node(name, name, "Gate", aspect, .06, graph_layout.pin_heights(inputs, aspect, .1),
                graph_layout.pin_heights(["OUT"], aspect, .1))


def wire(source, *sinks):
    return Net((source, "OUT") if source else (None, "IN"), [(name, pin) for name, pin in sinks])


def place(nodes, nets):
    return graph_layout.place(nodes, nets, ASPECT, TITLE, MARGIN,
                              graph_layout.pin_heights(["IN"], ASPECT, TITLE),
                              graph_layout.pin_heights(["OUT"], ASPECT, TITLE))


class LayoutEngineTest(unittest.TestCase):
    def boxes(self, nodes, placements):
        self.assertEqual(set(placements), {node.name for node in nodes})
        found = {}
        for node in nodes:
            (x, y), width = placements[node.name]["rel_pos"], placements[node.name]["rel_width"]
            found[node.name] = (x, y, x + width, y + width * node.aspect / ASPECT)
            self.assertGreaterEqual(x, MARGIN - 1e-6)
            self.assertLessEqual(x + width, 1 - MARGIN + 1e-6)
            self.assertGreaterEqual(y, TITLE / ASPECT - 1e-6)
            self.assertLessEqual(found[node.name][3], 1 + 1e-6)
        self.assertEqual(layout_checks.overlaps(found), [])
        return found

    def test_chain_is_one_row_in_signal_order(self):
        nodes = [gate(f"G{i}") for i in range(6)]
        nets = [wire(None, ("G0", "A"))]
        nets += [wire(f"G{i}", (f"G{i + 1}", "A")) for i in range(5)] + [wire("G5", (None, "OUT"))]
        boxes = self.boxes(nodes, place(nodes, nets))
        centres = [(box[1] + box[3]) / 2 for box in (boxes[f"G{i}"] for i in range(6))]
        self.assertLess(max(centres) - min(centres), .02)
        for i in range(5):
            self.assertLess(boxes[f"G{i}"][2], boxes[f"G{i + 1}"][0])

    def test_tree_is_centred_on_its_sources(self):
        leaves = [gate(f"L{i}") for i in range(4)]
        nodes = [*leaves, gate("M0"), gate("M1"), gate("TOP")]
        nets = [wire(None, *((leaf.name, "A") for leaf in leaves))]
        nets += [wire(f"L{i}", (f"M{i // 2}", "AB"[i % 2])) for i in range(4)]
        nets += [wire("M0", ("TOP", "A")), wire("M1", ("TOP", "B")), wire("TOP", (None, "OUT"))]
        boxes = self.boxes(nodes, place(nodes, nets))
        middle = lambda name: (boxes[name][1] + boxes[name][3]) / 2
        self.assertAlmostEqual(middle("M0"), (middle("L0") + middle("L1")) / 2, delta=.03)
        self.assertAlmostEqual(middle("TOP"), (middle("M0") + middle("M1")) / 2, delta=.03)

    def test_word_gate_is_a_table(self):
        bits = [f"D{i}" for i in range(32)]
        split = Node("SPLIT", "SPLIT", "BitSplitter", 1.8, .06, {"IN": .5}, graph_layout.pin_heights(bits, 1.8, .1))
        join = Node("JOIN", "JOIN", "BitJoiner", 1.8, .06, graph_layout.pin_heights(bits, 1.8, .1), {"OUT": .5})
        nodes = [split, *(gate(f"G{i}") for i in range(32)), join]
        nets = [wire(None, ("SPLIT", "IN")), wire("JOIN", (None, "OUT"))]
        nets += [Net(("SPLIT", f"D{i}"), [(f"G{i}", "A")]) for i in range(32)]
        nets += [Net((f"G{i}", "OUT"), [("JOIN", f"D{i}")]) for i in range(32)]
        boxes = self.boxes(nodes, place(nodes, nets))
        rows = {round(boxes[f"G{i}"][1], 6) for i in range(32)}
        columns = {round(boxes[f"G{i}"][0], 6) for i in range(32)}
        self.assertGreater(len(columns), 1)
        self.assertLess(len(rows) * len(columns), 32 + len(columns))

    def test_ripple_adder_has_no_wire_over_a_part(self):
        """Two words split above and below a carry chain of equal parts."""
        bits = [f"D{i}" for i in range(8)]
        split = [Node(name, name, "BitSplitter", 1.2, .06, {"IN": .5}, graph_layout.pin_heights(bits, 1.2, .1))
                 for name in ("A", "B")]
        adders = [Node(f"FA{i}", f"FA{i}", "FullAdder", .6, .06, graph_layout.pin_heights(["A", "B", "C"], .6, .1),
                       graph_layout.pin_heights(["CARRY", "SUM"], .6, .1)) for i in range(8)]
        join = Node("JOIN", "JOIN", "BitJoiner", 1.2, .06, graph_layout.pin_heights(bits, 1.2, .1), {"OUT": .5})
        nodes = [*split, *adders, join]
        nets = [wire(None, ("A", "IN"), ("B", "IN")), wire("JOIN", (None, "OUT"))]
        nets += [Net((word, f"D{i}"), [(f"FA{i}", word)]) for word in ("A", "B") for i in range(8)]
        nets += [Net((f"FA{i}", "SUM"), [("JOIN", f"D{i}")]) for i in range(8)]
        nets += [Net((f"FA{i}", "CARRY"), [(f"FA{i + 1}", "C")]) for i in range(7)]
        placements = place(nodes, nets)
        boxes = self.boxes(nodes, placements)
        pins = [graph_layout.pin_heights([name], ASPECT, TITLE) for name in ("IN", "OUT")]
        self.assertEqual(layout_score.score(nodes, nets, placements, ASPECT, MARGIN, *pins).passes, 0)
        steps = [boxes[f"FA{i + 1}"][1] - boxes[f"FA{i}"][1] for i in range(7)]
        self.assertLess(max(steps) - min(steps), 1e-4)

    def test_flip_flop_cell_reads_forward_and_stands_in_the_middle(self):
        """A multiplexer feeds the state and gets it back; the wires that pass
        them must not push both to the bottom of the box."""
        aspect = .725
        inputs = graph_layout.pin_heights(["CLK", "D", "RST", "WE"], aspect, .1)
        outputs = graph_layout.pin_heights(["Q"], aspect, .1)
        mux = Node("WRITE_MUX", "WRITE_MUX", "Mux<2,1>", .61, .055, graph_layout.pin_heights(["A", "B", "SEL"], .61, .15),
                   graph_layout.pin_heights(["OUT"], .61, .15), True)
        state = Node("STATE", "STATE", "DFlipFlop", .61, .055, graph_layout.pin_heights(["CLK", "D", "RST"], .61, .15),
                     graph_layout.pin_heights(["Q", "Q_BAR"], .61, .15), True)
        nets = [Net((None, "CLK"), [("STATE", "CLK")]), Net((None, "D"), [("WRITE_MUX", "B")]),
                Net((None, "RST"), [("STATE", "RST")]), Net((None, "WE"), [("WRITE_MUX", "SEL")]),
                Net(("WRITE_MUX", "OUT"), [("STATE", "D")]), Net(("STATE", "Q"), [("WRITE_MUX", "A"), (None, "Q")])]
        placed = graph_layout.place([state, mux], nets, aspect, .1, MARGIN, inputs, outputs)
        self.assertLess(placed["WRITE_MUX"]["rel_pos"][0], placed["STATE"]["rel_pos"][0])
        found = layout_score.score([state, mux], nets, placed, aspect, MARGIN, inputs, outputs)
        self.assertLess(found.lean, .08)

    def test_long_chain_of_different_parts_wraps(self):
        """Twenty steps in one row would be tiny in a mostly empty box."""
        kinds = ["ANDGate", "ORGate", "NOTGate", "XORGate"]
        nodes = [gate(f"G{i}") for i in range(20)]
        for index, node in enumerate(nodes):
            node.kind = kinds[index % 4]
        nets = [wire(None, ("G0", "A"))]
        nets += [wire(f"G{i}", (f"G{i + 1}", "A")) for i in range(19)] + [wire("G19", (None, "OUT"))]
        placements = place(nodes, nets)
        boxes = self.boxes(nodes, placements)
        self.assertGreater(len({round(box[1], 2) for box in boxes.values()}), 1)
        # In one row, 20 gates and the gaps between them cannot be wider than this.
        self.assertGreater(placements["G0"]["rel_width"], 1.4 / 20 / (1 + graph_layout.GAP_X))
        for i in range(5):   # The first of at most three rows.
            self.assertLess(boxes[f"G{i}"][0], boxes[f"G{i + 1}"][0])

    def test_rows_without_room_are_not_used(self):
        """200 parts feeding a long narrow chain, in a flat box: wrapped into
        rows, the pads and tracks would leave the parts less than no height."""
        kinds, sizes = ["ANDGate", "ORGate", "NOTGate", "XORGate"], [200] + [3] * 9
        nodes, nets = [], []
        for level, size in enumerate(sizes):
            for index in range(size):
                node = gate(f"G{level}_{index}")
                node.kind = kinds[level % 4]
                nodes.append(node)
                if level == 0:
                    nets.append(wire(None, (node.name, "A")))
                sinks = [(f"G{level + ahead}_{(index * 7 + ahead) % sizes[level + ahead]}", pin)
                         for ahead, pin in ((1, "A"), (3, "B")) if level + ahead < len(sizes)]
                if sinks:
                    nets.append(wire(node.name, *sinks))
        placements = graph_layout.place(nodes, nets, .35, .07, .03, graph_layout.pin_heights(["IN"], .35, .07), {})
        self.assertGreater(min(box["rel_width"] for box in placements.values()), 0)

    def test_wide_multiplexer_is_a_grid(self):
        import register_file_layout
        aspects = {**{f"IN{i}_SPLIT": 2.0 for i in range(32)}, **{f"MUX_BIT_{i}": 1.2 for i in range(32)}, "OUT_JOIN": 2.0}
        placed = register_file_layout.word_mux(aspects, 1.2, .1)
        self.assertEqual(set(placed), set(aspects))
        found = {name: (*box["rel_pos"], box["rel_pos"][0] + box["rel_width"],
                        box["rel_pos"][1] + box["rel_width"] * aspects[name] / 1.2) for name, box in placed.items()}
        self.assertEqual(layout_checks.overlaps(found), [])
        self.assertTrue(all(box[1] >= .1 and box[3] <= 1 and box[0] >= .025 and box[2] <= .975 for box in found.values()))
        self.assertEqual(len({round(found[f"MUX_BIT_{i}"][0], 6) for i in range(32)}), 4)
        self.assertIsNone(register_file_layout.word_mux({"A": 1.0}, 1.2, .1))

    def test_feedback_and_mixed_sizes_stay_apart(self):
        nodes = [gate(f"N{i}", aspect=(.35, 1.0, 2.4)[i % 3]) for i in range(17)]
        nets = [wire(None, ("N0", "A"))]
        nets += [wire(f"N{i}", (f"N{(i * 5 + 1) % 17}", "A"), (f"N{(i * 3 + 2) % 17}", "B"))
                 for i in range(17)] + [wire("N16", (None, "OUT"))]
        self.boxes(nodes, place(nodes, nets))
        self.assertEqual(place(nodes, nets), place(nodes, nets))

    def test_overlaps_agrees_with_every_pair(self):
        boxes = {f"B{i}": (i * .37 % .8, i * .23 % .8, i * .37 % .8 + .11, i * .23 % .8 + .13) for i in range(40)}
        boxes["TOUCHING"] = (boxes["B0"][2], boxes["B0"][1], boxes["B0"][2] + .001, boxes["B0"][3])
        limit = layout_checks.EPSILON
        wanted = {frozenset((a, b)) for a, b in combinations(boxes, 2)
                  if all(min(boxes[a][k + 2], boxes[b][k + 2]) - max(boxes[a][k], boxes[b][k]) > limit for k in (0, 1))}
        found = [frozenset(pair) for pair in layout_checks.overlaps(boxes)]
        self.assertEqual(len(found), len(set(found)))
        self.assertEqual(set(found), wanted)
        self.assertGreater(len(wanted), 5)
        self.assertNotIn(frozenset(("B0", "TOUCHING")), wanted)

    def test_score_reads_the_drawn_wires(self):
        # A wire from A over B to C, and one from D that crosses the end of it.
        nodes = [gate(name, ("A",), 1) for name in "ABCD"]
        nets = [wire("A", ("C", "A")), wire("D", ("C", "A"))]

        def score(b_top):
            spots = {"A": (.1, .3), "B": (.4, b_top), "C": (.7, .3), "D": (.4, .7)}
            return layout_score.score(nodes, nets, {name: {"rel_pos": list(spot), "rel_width": .1}
                                                    for name, spot in spots.items()}, 1, MARGIN)
        over, clear = score(.3), score(.1)
        self.assertEqual((over.passes, clear.passes), (1, 0))
        self.assertEqual((over.wires, over.crossings), (2, 0))
        self.assertGreater(over.cost(), clear.cost())
        self.assertAlmostEqual(over.size, .1)
        self.assertEqual(over.shared, 0)

    def test_signals_on_one_line_are_measured(self):
        nodes = [gate(name, ("A", "B"), 1) for name in "ABC"]
        nets = [wire("A", ("C", "B")), wire("B", ("C", "A"))]
        spots = {"A": (.1, .2), "B": (.1, .7), "C": (.7, .45)}
        found = layout_score.score(nodes, nets, {name: {"rel_pos": list(spot), "rel_width": .1}
                                                 for name, spot in spots.items()}, 1, MARGIN)
        self.assertGreater(found.shared, 0)

    def test_other_arrangements_keep_the_parts_large(self):
        # 28 equal gates beside a splitter: a table, though a single column
        # would have no wire over a gate.
        names = [f"G{index}" for index in range(28)]
        split = Node("S", "S", "BitSplitter<28>", 3, .06, graph_layout.pin_heights(["IN"], 3, .1),
                     graph_layout.pin_heights(names, 3, .1))
        nodes = [split, *(gate(name) for name in names)]
        nets = [wire(None, ("S", "IN")), *(Net(("S", name), [(name, "A")]) for name in names)]
        placed = place(nodes, nets)
        self.assertGreater(len({placed[name]["rel_pos"][0] for name in names}), 1)
        one_column = (ASPECT - TITLE) / (len(names) * .6 * 1.3)
        self.assertGreater(placed["G0"]["rel_width"], 1.5 * one_column)


if __name__ == "__main__":
    unittest.main()
