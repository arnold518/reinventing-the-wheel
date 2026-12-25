"""Every distinct drawing the visualizer can open: a part with children, under
one saved-layout scope, frozen into plain records that need no backend.

A scenario is built in its catalog profile and in each fidelity preset (with
the shipped profile overrides), without simulating. A frozen part answers the
calls the layout code makes on a live component, so floorplans, automatic
placement and the checks run on it unchanged.
"""
from __future__ import annotations

from concurrent.futures import ProcessPoolExecutor
from dataclasses import dataclass, field, replace
import gc
import json
import os
from pathlib import Path

PRESETS = ("catalog", "logic", "visual", "block", "compact", "gate")
DEFAULT_PROFILES = Path(__file__).with_name("profiles.defaults.json")


class FrozenPin:
    __slots__ = ("owner", "name")

    def __init__(self, owner, name):
        self.owner, self.name = owner, name

    def get_owner(self):
        return self.owner

    def get_name(self):
        return self.name


class FrozenWire:
    __slots__ = ("source", "sinks")

    def __init__(self, source, sinks):
        self.source, self.sinks = source, sinks

    def get_source_pin(self):
        return self.source

    def get_sink_pins(self):
        return self.sinks


class FrozenPart:
    """A component as the layout code sees it. `saved_layout_type` is what
    `_component_layout_type` in server.py found on the live one."""

    def __init__(self, identity, name, kind, layout_type, fingerprint, inputs, outputs, composite):
        self.identity, self.name, self.kind = identity, name, kind
        self.saved_layout_type, self.fingerprint = layout_type, fingerprint
        self.inputs, self.outputs, self.composite = inputs, outputs, composite
        self.children, self.wires = [], []

    def get_id(self):
        return self.identity

    def get_name(self):
        return self.name

    def get_type_name(self):
        return self.kind

    def get_profile_fingerprint(self):
        return self.fingerprint

    def get_input_pins(self):
        return dict.fromkeys(self.inputs)

    def get_output_pins(self):
        return dict.fromkeys(self.outputs)

    def get_children(self):
        # A frozen child keeps only the fact that it has children.
        return self.children or ([None] if self.composite else [])

    def get_wires(self):
        return self.wires

    def shape(self):
        return self.saved_layout_type, self.fingerprint, self.inputs, self.outputs, self.composite


@dataclass
class View:
    part: FrozenPart
    scenario: str
    preset: str
    path: str
    root_key: str | None = None  # `scenario_layout_key` of a scenario root
    uses: int = 1
    depth: int = 0

    @property
    def scope(self) -> str:
        if self.root_key is not None:
            return f"root/{self.root_key}"
        if self.part.fingerprint != "explicit":
            return f"profile/{self.part.fingerprint}/{self.part.saved_layout_type}"
        return f"type/{self.part.saved_layout_type}"

    @property
    def structure(self) -> tuple[tuple[str, str], ...]:
        return tuple(sorted((child.name, child.kind) for child in self.part.children))


@dataclass
class Collection:
    views: dict = field(default_factory=dict)  # (scope, structure) -> View
    parts: dict = field(default_factory=dict)  # shape -> FrozenPart, leaves included

    def add(self, view: View) -> None:
        known = self.views.setdefault((view.scope, view.structure), view)
        if known is not view:
            known.uses += view.uses
            known.depth = min(known.depth, view.depth)

    def merge(self, other: "Collection") -> None:
        for view in other.views.values():
            self.add(view)
        for shape, part in other.parts.items():
            self.parts.setdefault(shape, part)


    def add_roots_as_parts(self) -> None:
        """A root opened under another name - a recorded game, a circuit with
        explorer overrides - is drawn from the entry of its type. Where one
        type name stands for circuits with other children (RV32IProgramRoot),
        no single entry can draw them; the browser then arranges a grid."""
        twins = [replace(view, root_key=None) for view in self.views.values() if view.root_key is not None]
        structures: dict[str, set] = {}
        for view in (*self.views.values(), *twins):
            structures.setdefault(view.part.saved_layout_type, set()).add(tuple(name for name, _ in view.structure))
        for twin in twins:
            if len(structures[twin.part.saved_layout_type]) == 1:
                self.views.setdefault((twin.scope, twin.structure), twin)


def _freeze(server, component):
    def pins(getter):
        try:
            return tuple(sorted(getattr(component, getter)(), key=server._natural_key))
        except (AttributeError, RuntimeError):
            return ()
    return FrozenPart(component.get_id(), component.get_name(), server._component_type(component),
                      server._component_layout_type(component), server._component_profile_fingerprint(component),
                      pins("get_input_pins"), pins("get_output_pins"), bool(component.get_children()))


def _with_children(server, component, part):
    part.children = [_freeze(server, child) for child in component.get_children()]
    owners = {child.identity: child for child in part.children}
    owners[part.identity] = part

    def pin(live):
        owner = owners.get(server._component_owner_id(live))
        return FrozenPin(owner, server._pin_name(live)) if owner is not None else None

    for wire in component.get_wires():
        source = wire.get_source_pin()
        frozen = pin(source) if source else None
        sinks = [found for sink in wire.get_sink_pins() if (found := pin(sink)) is not None]
        part.wires.append(FrozenWire(frozen, sinks))
    return part


def _collect_some(jobs) -> Collection:
    import circuit_backend
    import server

    profiles = json.loads(DEFAULT_PROFILES.read_text())["scenarios"]
    found = Collection()
    for alias, class_name, catalog, preset in jobs:
        fidelity = catalog if preset == "catalog" else preset
        overrides = profiles.get(f"{alias}::{fidelity}", {}).get("exact_overrides", {})
        variants = [{}, overrides] if overrides else [{}]
        for chosen in variants:
            root = circuit_backend.create_layout_topology(class_name, chosen, fidelity)
            if root is None:
                raise RuntimeError(f"No topology for {class_name}")
            root_key = server.scenario_layout_key(alias, root)
            stack = [(root, 0, root.get_name())]
            while stack:
                component, depth, path = stack.pop()
                part = _freeze(server, component)
                found.parts.setdefault(part.shape(), part)
                if not part.composite:
                    continue
                children = list(component.get_children())
                view = View(part, alias, preset, path, root_key if depth == 0 else None, depth=depth)
                part.children = [FrozenPart("", child.get_name(), server._component_type(child), "", "", (), (), False)
                                 for child in children]
                known = found.views.get((view.scope, view.structure))
                if known is None:
                    _with_children(server, component, part)
                found.add(view)
                stack += [(child, depth + 1, f"{path}.{child.get_name()}") for child in children]
            # Release this hierarchy before the next one is built.
            root = component = children = part = view = known = None
            gc.collect()
    return found


def collect(presets=PRESETS, scenarios=None, workers=None) -> Collection:
    """All views, catalog first, built in parallel processes."""
    import server

    options = [option for option in server.SCENARIO_OPTIONS if scenarios is None or option["key"] in scenarios]
    result = Collection()
    for preset in presets:
        jobs = [(option["key"], option["className"], option["fidelity"], preset) for option in options
                if preset == "catalog" or preset != option["fidelity"]]
        count = max(1, min(workers or os.cpu_count() or 1, len(jobs)))
        # Neighbouring scenarios are of similar cost: deal them round.
        shares = [jobs[start::count] for start in range(count)]
        if count == 1:
            parts = map(_collect_some, shares)
        else:
            pool = ProcessPoolExecutor(count)
            parts = pool.map(_collect_some, shares)
        for part in parts:
            result.merge(part)
        if count > 1:
            pool.shutdown()
        print(f"{preset}: {len(jobs)} scenarios, {len(result.views)} distinct views so far", flush=True)
    result.add_roots_as_parts()
    order = {option["key"]: index for index, option in enumerate(server.SCENARIO_OPTIONS)}
    rank = {preset: index for index, preset in enumerate(PRESETS)}
    result.views = dict(sorted(result.views.items(), key=lambda item: (
        rank[item[1].preset], order[item[1].scenario], item[1].depth, item[1].scope, item[1].structure)))
    return result
