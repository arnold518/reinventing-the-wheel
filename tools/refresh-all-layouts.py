#!/usr/bin/env python3
"""Recompute the saved layout of every part the visualizer can draw, in every
scenario and fidelity preset, and check the result.

    PYTHONPATH=BUILD:visualizer-v2 python3 tools/refresh-all-layouts.py [--dry-run]

1. Collect every distinct drawing (visualizer-v2/layout_views.py).
2. Proportions, from the inside out: a type without a style of its own gets
   pins small enough that many of them do not make it a tall strip, and the
   box shape in which its children are drawn largest.
3. Placements: the intentional floorplan when there is one, automatic
   placement (visualizer-v2/graph_layout.py) otherwise. Entries marked
   `layout_mode: manual`, colours and styles set by hand are kept.
4. Every drawing is then checked as the browser looks it up: nothing missing,
   overlapping or outside its parent. Nothing is saved if a check fails.

--views FILE keeps the collected drawings between runs (collecting takes about
a minute); delete it after rebuilding the backend. --prune also drops entries
saved for a profile that no scenario or preset uses.
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
import copy
import hashlib
import json
from pathlib import Path
import pickle
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT / "visualizer-v2") not in sys.path:
    sys.path.append(str(ROOT / "visualizer-v2"))

STYLE_KEYS = ("title_bar_ratio", "pin_size_ratio", "boundary_area_ratio")
SHAPE_KEYS = ("aspect_ratio", "min_aspect_ratio", "aspect_ratio_floor")
AUTOMATIC_STYLE = "automatic"
# Tallest box the pins alone may force on a part drawn with children, and on one without.
TALLEST, TALLEST_LEAF = 1.2, 2.0
# Bars and rails: their parent's floorplan is drawn around this shape.
SHAPED_FOR_PARENT = re.compile(r".*Pipeline(Register|Coordinator)|SRAM(Precharge|ColumnSelector)<")
# Cells their row's floorplan is drawn around: always the declared look.
DECLARED_LOOK = re.compile(r"(DRAM|NORFlash)Cell")


def pin_style(pins: int, tallest: float) -> dict:
    """The default look, or smaller pins when the default would make the box
    taller than `tallest` widths."""
    import server
    title, pin = (server.DEFAULT_SETTINGS[key] for key in ("title_bar_ratio", "pin_size_ratio"))
    if title + pin * server.PIN_SPACING_CLEARANCE_RATIO * (pins + 1) <= tallest:
        return {}
    title = .12
    pin = (tallest - title) / (server.PIN_SPACING_CLEARANCE_RATIO * (pins + 1))
    return {"title_bar_ratio": title, "pin_size_ratio": round(pin, 5),
            "boundary_area_ratio": round(min(.055, pin / 2 + .02), 5)}


def root_style(pins: int) -> dict:
    """A scenario root fills the canvas: a slim title and small pins."""
    import server
    pin = min(.04, .9 / (server.PIN_SPACING_CLEARANCE_RATIO * (pins + 1)))
    return {"title_bar_ratio": .07, "pin_size_ratio": round(pin, 5), "boundary_area_ratio": round(pin / 2 + .012, 5)}


class Refresh:
    def __init__(self, path: Path, collection):
        import server
        self.server = server
        self.manager = server.LayoutManager(path)
        self.original = copy.deepcopy(self.manager.to_jsonable())
        self.collection = collection
        self.views = list(collection.views.values())
        self.kept_manual: set[str] = set()
        self.placed: dict[tuple, dict] = {}
        self.of_type = defaultdict(list)
        for view in self.views:
            self.of_type[view.part.saved_layout_type].append(view)

    def drop_colours(self) -> None:
        """palette.json colours the parts; a saved colour hides it. Only an
        entry arranged by hand keeps its own."""
        for entry in self.entries(self.manager.to_jsonable()).values():
            if entry.get("layout_mode") != "manual":
                entry.pop("color", None)

    # --- proportions -----------------------------------------------------
    def arguments(self, view, as_root=True):
        import recalculate_layouts
        return recalculate_layouts.layout_arguments(self.manager, view.part, view.part.children,
                                                    view.root_key if as_root else None)

    def is_custom(self, view) -> bool:
        # A pipeline register is a narrow bank between two stages of a core;
        # on a canvas of its own it is placed like any other part.
        if view.root_key is not None and view.part.kind.endswith("PipelineRegister"):
            return False
        return self.server._custom_child_layout(*self.arguments(view)) is not None

    def restyle(self) -> None:
        pins = Counter()
        samples = {}
        for part in self.collection.parts.values():
            kind = part.saved_layout_type
            pins[kind] = max(pins[kind], len(part.inputs), len(part.outputs))
            samples.setdefault(kind, part)
        done, active = set(), set()

        def finish(kind):
            if kind in done or kind in active or kind not in samples:
                return
            active.add(kind)
            for view in self.of_type.get(kind, ()):
                for child in view.part.children:
                    finish(child.saved_layout_type)
            self.style_type(kind, samples[kind], pins[kind])
            done.add(kind)

        for kind in list(samples):
            finish(kind)

    def style_type(self, kind, sample, pins) -> None:
        manager, types = self.manager, self.manager.type_layouts
        manager.ensure_component_layout_defaults(sample)
        entry = types[kind]
        # The look of the plain type also reaches a structure key
        # ("Cache<8>[layout-...]").
        inherited = types.get(sample.kind, {}) if sample.kind != kind else {}
        own = "pin_size_ratio" in entry or "pin_size_ratio" in inherited
        if entry.get("layout_mode") == "manual":
            return
        if DECLARED_LOOK.fullmatch(kind):
            for key in (*STYLE_KEYS, *SHAPE_KEYS, "style_mode"):
                entry.pop(key, None)
            manager.ensure_component_layout_defaults(sample)
            return
        views = [view for view in self.of_type.get(kind, ()) if view.part.children]
        # A floorplan none of these scenarios opens is not judged by its outside.
        unopened = not views and bool(entry.get("children"))
        if (own and not unopened and not any(self.is_custom(view) for view in views)
                and not SHAPED_FOR_PARENT.match(kind)):
            # Wires are as thick as the smaller of their pins: pins far below
            # the usual size make them vanish.
            chosen = entry.get("pin_size_ratio", inherited.get("pin_size_ratio"))
            usual = pin_style(pins, TALLEST if views else TALLEST_LEAF).get(
                "pin_size_ratio", self.server.DEFAULT_SETTINGS["pin_size_ratio"])
            own = chosen >= .7 * usual
        if own and entry.get("style_mode") != AUTOMATIC_STYLE:
            if any(self.is_custom(view) for view in views) or views and SHAPED_FOR_PARENT.match(kind):
                self.restore_floorplan_shape(kind, entry)
                return
            # A chosen style with automatic placement: keep the look, unless
            # its pins force a tall strip, and fit the shape to the content.
            if not views or self.shape(sample, views, entry) <= TALLEST:
                return
        for key in (*STYLE_KEYS, *SHAPE_KEYS):
            entry.pop(key, None)
        entry.update(pin_style(pins, TALLEST if views else TALLEST_LEAF))
        entry["style_mode"] = AUTOMATIC_STYLE
        for profile in manager.profile_layouts.values():
            if kind in profile:
                for key in (*STYLE_KEYS, *SHAPE_KEYS):
                    profile[kind].pop(key, None)
        self.shape(sample, views, entry)

    def shape(self, sample, views, entry) -> float:
        """The box in which the children are drawn largest; returns the
        height its pins need."""
        for key in ("aspect_ratio", "min_aspect_ratio"):
            entry.pop(key, None)
        for profile in self.manager.profile_layouts.values():
            for key in ("aspect_ratio", "min_aspect_ratio"):
                profile.get(sample.saved_layout_type, {}).pop(key, None)
        minimum = max(self.manager.minimum_aspect_for_component(part)
                      for part in (sample, *(view.part for view in views)))
        aspect = minimum
        if views:
            # As a part in its parent, also when the drawing at hand is a root.
            aspect = self.best_aspect(max(views, key=lambda view: (view.uses, len(view.part.children))), minimum,
                                      as_root=False)
        entry["min_aspect_ratio"] = round(minimum, 3)
        entry["aspect_ratio"] = round(max(aspect, minimum), 3)
        return minimum

    def fit_device(self, view, entry) -> None:
        """A whole memory device on a canvas of its own is as tall as its parts
        need. As a part it keeps one shape for every capacity."""
        import memory_device_layout
        _, _, aspect, title, aspects, *_ = self.arguments(view)
        needed = memory_device_layout.device_aspect(
            view.part.kind, {child.name: aspects[child.identity] for child in view.part.children}, title * aspect)
        if needed is not None:
            entry["aspect_ratio"] = needed

    def restore_floorplan_shape(self, kind, entry) -> None:
        """A floorplan is drawn for the proportions declared next to it. A
        saved shape that an older, taller minimum had stretched goes back, and
        so does one saved before the floorplan was made taller."""
        import server
        fresh = server.LayoutManager.__new__(server.LayoutManager)
        fresh.type_layouts, fresh.profile_layouts, fresh.root_layouts = {}, {}, {}
        fresh.settings, fresh.is_dirty = self.manager.settings, False
        fresh.ensure_component_layout_defaults(self.of_type[kind][0].part)
        declared = fresh.type_layouts[kind]
        if "pin_size_ratio" in declared and not .95 <= entry["aspect_ratio"] / declared["aspect_ratio"] <= 1.15:
            for key in (*STYLE_KEYS, *SHAPE_KEYS):
                if key in declared:
                    entry[key] = declared[key]

    def best_aspect(self, view, minimum, as_root=True) -> float:
        import graph_layout
        server = self.server
        part, children, _, _, aspects, boundary, pin, stubs, titles = self.arguments(view, as_root)
        margin = server._stub_margin_ratio(boundary, pin)
        nodes, nets = server._layout_graph(part, children, aspects, stubs, titles, margin)
        root_key = view.root_key if as_root else None
        title = self.manager.visual_ratio_for_component(part, "title_bar_ratio", scenario_key=root_key,
                                                        is_root=root_key is not None)
        if not nets:
            return max(minimum, .6)
        return graph_layout.best_aspect(nodes, nets, minimum, title, margin,
                                        server._pin_names(part, "get_input_pins"),
                                        server._pin_names(part, "get_output_pins"), root=as_root)

    def style_root(self, view) -> None:
        entry = self.manager.root_layouts.setdefault(view.root_key, {})
        if entry.get("layout_mode") == "manual":
            return
        part = view.part
        if self.is_custom(view):
            # The floorplan is written for its type's proportions; only an
            # oversized title or pins are slimmed.
            for key, value in (("title_bar_ratio", .07), ("pin_size_ratio", .04)):
                if self.manager.visual_ratio_for_component(part, key, scenario_key=view.root_key, is_root=True) > value:
                    entry[key] = value
            self.fit_device(view, entry)
            return
        for key in (*STYLE_KEYS, *SHAPE_KEYS):
            entry.pop(key, None)
        pins = max(len(part.inputs), len(part.outputs))
        style = root_style(pins)
        entry.update(style)
        entry["style_mode"] = AUTOMATIC_STYLE
        minimum = max(.35, style["title_bar_ratio"]
                      + style["pin_size_ratio"] * self.server.PIN_SPACING_CLEARANCE_RATIO * (pins + 1))
        # The type's own minimum is for its larger pins.
        entry["min_aspect_ratio"] = round(minimum, 3)
        entry["aspect_ratio"] = 1.0
        entry["aspect_ratio"] = round(max(minimum, self.best_aspect(view, minimum)), 3)

    # --- placements ------------------------------------------------------
    def placements(self, view) -> dict:
        arguments = self.arguments(view)
        if self.is_custom(view):
            return self.server._layered_graph_layout(*arguments)
        # The same part drawn in the same proportions under another profile.
        key = (view.structure, tuple(view.part.inputs), tuple(view.part.outputs), *arguments[2:4], *arguments[5:7],
               *(tuple(sorted((child.name, table.get(child.identity)) for child in view.part.children))
                 for table in (arguments[4], *arguments[7:9])),
               tuple(sorted(str([(pin.owner.name if pin.owner is not view.part else None, pin.name)
                                 for pin in (wire.source, *wire.sinks) if pin is not None])
                            for wire in view.part.wires)))
        if key not in self.placed:
            self.placed[key] = self.server._automatic_child_layout(*arguments)
        return copy.deepcopy(self.placed[key])

    def saved(self, view) -> dict:
        import layout_checks
        key = layout_checks.saved_root_key(self.manager, view)
        return (self.manager.get_root_layout_for_component(key, view.part) if key is not None
                else self.manager.get_layout_for_component(view.part))

    def store(self, view, entry, placements) -> None:
        """Replace the children, keeping what browsers with an older saved
        copy need to recognise the placements that were shipped before."""
        import recalculate_layouts
        custom = self.is_custom(view)
        if entry.get("children") == placements:
            return
        old = entry.get("children") or {}
        entry["children"] = {name: copy.deepcopy(old[name]) for name in placements if name in old}
        mode = entry.get("layout_mode")
        recalculate_layouts.refresh_entry(entry, placements)
        if custom:
            entry["layout_mode"] = "floorplan"
        elif mode == "floorplan":
            entry["layout_mode"] = "automatic"

    def add_variant(self, view, entry, placements) -> None:
        """Another structure under the same key, such as the address decode of
        a bus with other targets: its own children take the free slots."""
        shared = entry["children"]
        extra = [child.name for child in view.part.children if child.name not in shared]
        present = {child.name for child in view.part.children}
        free = [name for name in shared if name not in present]
        for name, slot in zip(sorted(extra), sorted(free)):
            shared[name] = {key: copy.deepcopy(shared[slot][key]) for key in ("rel_pos", "rel_width")}
        for name in sorted(extra)[len(free):]:
            shared[name] = copy.deepcopy(placements[name])

    def place_types(self) -> None:
        manager = self.manager
        # Unprofiled parts write the shared entry; a profile adds its own
        # entry only where the shared one does not give the same drawing.
        written = {}
        order = sorted((view for view in self.views if view.root_key is None or view.part.kind != "Component"),
                       key=lambda view: (view.part.fingerprint != "explicit", view.root_key is not None))
        for view in order:
            if view.root_key is not None:
                continue
            kind, fingerprint = view.part.saved_layout_type, view.part.fingerprint
            entry = manager.type_layouts[kind]
            if self.saved(view).get("layout_mode") == "manual":
                self.kept_manual.add(view.scope)
                continue
            placements = self.placements(view)
            if fingerprint == "explicit" or kind not in written:
                shared = manager.get_layout_for(kind).get("children", {})
                if kind not in written:
                    self.store(view, entry, placements)
                    written[kind] = placements
                else:
                    self.add_variant(view, entry, placements)
            if fingerprint != "explicit":
                profile = manager.profile_layouts.setdefault(fingerprint, {})
                own = profile.get(kind, {})
                shared = entry.get("children", {})
                if all(shared.get(name) == place for name, place in placements.items()):
                    # The shared entry draws it: drop the duplicate.
                    for key in ("children", "automatic_layout_history", "automatic_layout_revision",
                                "layout_mode", "layout_revision", "previous_default"):
                        own.pop(key, None)
                    if not own:
                        profile.pop(kind, None)
                else:
                    self.store(view, profile.setdefault(kind, {}), placements)

    def place_roots(self) -> None:
        manager = self.manager
        catalog_first = sorted((view for view in self.views if view.root_key is not None),
                               key=lambda view: view.preset != "catalog")
        for view in catalog_first:
            alias = view.root_key.split("@", 1)[0]
            if self.saved(view).get("layout_mode") == "manual":
                self.kept_manual.add(view.scope)
                continue
            existing = view.root_key in manager.root_layouts
            self.style_root(view)
            placements = self.placements(view)
            entry = manager.root_layouts[view.root_key]
            plain = manager.root_layouts.get(alias)
            self.store(view, entry, placements)
            if view.preset == "catalog" and alias != view.root_key:
                # The browser starts a profile without an entry from this one.
                target = manager.root_layouts.setdefault(alias, {})
                for key in (*STYLE_KEYS, *SHAPE_KEYS, "style_mode", "layout_mode"):
                    target.pop(key, None)
                    if key in entry:
                        target[key] = entry[key]
                self.store(view, target, placements)
            elif not existing and plain is not None and alias != view.root_key:
                same = all(entry.get(key) == plain.get(key) for key in (*STYLE_KEYS, *SHAPE_KEYS, "children"))
                if same:
                    del manager.root_layouts[view.root_key]

    @staticmethod
    def entries(data) -> dict:
        result = {(section, key): entry for section in ("type_layouts", "root_layouts")
                  for key, entry in data.get(section, {}).items()}
        result.update({(fingerprint, key): entry for fingerprint, profile in data.get("profile_layouts", {}).items()
                       for key, entry in profile.items()})
        return result

    def record_old_styles(self) -> None:
        """Beside the placements shipped before, the proportions they were
        drawn in: an old full browser snapshot upgrades both or neither
        (`upgradeDefaultLayout` in layout_migration.mjs)."""
        before = self.entries(self.original)
        for key, entry in self.entries(self.manager.to_jsonable()).items():
            old = before.get(key)
            if old is None:
                continue
            style = {name: old[name] for name in (*STYLE_KEYS, *SHAPE_KEYS, "color")
                     if name in old and old[name] != entry.get(name)}
            if not style:
                continue
            history = entry.setdefault("automatic_layout_history", [])
            if len(history) == len(old.get("automatic_layout_history", [])):
                # Only the look changed, as for a part drawn without children.
                history.append({"revision": entry.get("automatic_layout_revision"), "children": {}})
                look = {name: entry.get(name) for name in (*STYLE_KEYS, *SHAPE_KEYS, "color")}
                digest = hashlib.sha256(json.dumps(look, sort_keys=True).encode()).hexdigest()[:12]
                entry["automatic_layout_revision"] = f"automatic-look-v1:{digest}"
                entry.setdefault("children", {})
            history[-1]["style"] = style

    # --- checks ----------------------------------------------------------
    def changed(self) -> int:
        """Entries that differ from the file as it was read."""
        before, after = self.entries(self.original), self.entries(self.manager.to_jsonable())
        return sum(before.get(key) != after.get(key) for key in before.keys() | after.keys())

    def problems(self) -> list[str]:
        import layout_checks
        return layout_checks.problems(self.manager, self.collection)

    def prune(self) -> int:
        """Entries saved for a profile that no scenario or preset draws. They
        would hide the refreshed shared entry if such a profile came back.
        Shared entries hide nothing and may serve a circuit outside the
        catalog, so they stay, as do entries arranged by hand."""
        manager = self.manager
        used = defaultdict(set)
        for part in self.collection.parts.values():
            used[part.fingerprint].update((part.saved_layout_type, part.kind))
        roots = {view.root_key for view in self.views if view.root_key}
        count = 0
        for fingerprint in list(manager.profile_layouts):
            entries = manager.profile_layouts[fingerprint]
            for kind in [kind for kind, entry in entries.items()
                         if kind not in used.get(fingerprint, ()) and entry.get("layout_mode") != "manual"]:
                del entries[kind]
                count += 1
            if not entries:
                del manager.profile_layouts[fingerprint]
        for key in [key for key, entry in manager.root_layouts.items()
                    if "@" in key and key not in roots and entry.get("layout_mode") != "manual"]:
            del manager.root_layouts[key]
            count += 1
        return count


def load(path: Path | None):
    import circuit_backend  # The isolated build, before server adds visualizer-v2.
    import layout_views
    if path is not None and path.exists():
        return pickle.loads(path.read_bytes())
    collection = layout_views.collect()
    if path is not None:
        path.write_bytes(pickle.dumps(collection))
    return collection


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--layout", type=Path, default=ROOT / "visualizer-v2/layout.json")
    parser.add_argument("--views", type=Path, help="keep the collected drawings in this file between runs")
    parser.add_argument("--dry-run", action="store_true", help="report without saving")
    parser.add_argument("--prune", action="store_true", help="drop entries of profiles nothing uses")
    options = parser.parse_args()
    refresh = Refresh(options.layout.resolve(), load(options.views))
    refresh.drop_colours()
    refresh.restyle()
    refresh.place_types()
    refresh.place_roots()
    refresh.record_old_styles()
    pruned = refresh.prune() if options.prune else 0
    problems = refresh.problems()
    for line in problems:
        print("PROBLEM", line)
    print(f"{len(refresh.views)} drawings; {refresh.changed()} entries changed; {len(refresh.kept_manual)} manual "
          f"entries kept; {pruned} unused entries dropped; {len(problems)} problems")
    if problems:
        return 1
    if not options.dry_run and refresh.manager.to_jsonable() != refresh.original:
        refresh.manager.save()
        print(f"written {options.layout}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
