"""Checks of saved layouts, on the drawings layout_views collects and with the
browser's own lookup: every child placed, inside its parent's content area
(below the title bar, between the side margins where pins are drawn) and clear
of its siblings."""
from __future__ import annotations

import server
import sram_layout

EPSILON = 2e-6


def _placed(entry: dict) -> bool:
    try:
        numbers = [float(value) for value in (*entry["rel_pos"][:2], entry["rel_width"])]
    except (KeyError, TypeError, ValueError):
        return False
    return len(numbers) == 3 and all(number == number for number in numbers) and numbers[2] > 0


def saved_root_key(manager, view):
    """As `normalizeLayoutPayload` in app.js: a profile with no root entry of
    its own starts from the scenario's plain entry."""
    if view.root_key is None or view.root_key in manager.root_layouts:
        return view.root_key
    alias = view.root_key.split("@", 1)[0]
    return alias if alias in manager.root_layouts else view.root_key


def boxes(manager, view):
    """The parent's geometry and each placed child's (left, top, right,
    bottom), in fractions of the parent's width and height."""
    is_root = view.root_key is not None
    key = saved_root_key(manager, view)
    where = dict(scenario_key=key, is_root=is_root)
    layout = (manager.get_root_layout_for_component(key, view.part) if is_root
              else manager.get_layout_for_component(view.part))
    aspect = manager.aspect_for_component(view.part, **where)
    title = manager.visual_ratio_for_component(view.part, "title_bar_ratio", **where) / aspect
    margin = manager.visual_ratio_for_component(view.part, "boundary_area_ratio", **where)
    found, missing = {}, []
    for child in view.part.children:
        entry = layout.get("children", {}).get(child.name, {})
        if not _placed(entry):
            missing.append(child.name)
            continue
        (left, top), width = entry["rel_pos"][:2], entry["rel_width"]
        found[child.name] = (left, top, left + width, top + width * manager.aspect_for_component(child) / aspect)
    return title, margin, found, missing


def overlaps(found: dict) -> list[tuple[str, str]]:
    """Pairs of boxes that cover one another (a sweep from left to right)."""
    pairs, open_boxes = [], []
    for name, box in sorted(found.items(), key=lambda item: item[1][0]):
        open_boxes = [(other, rect) for other, rect in open_boxes if rect[2] > box[0] + EPSILON]
        pairs += [(other, name) for other, rect in open_boxes
                  if min(rect[3], box[3]) - max(rect[1], box[1]) > EPSILON]
        open_boxes.append((name, box))
    return pairs


def view_problems(manager, view) -> list[str]:
    title, margin, found, missing = boxes(manager, view)
    where = f"{view.scenario} ({view.preset}): "
    lines = [f"{where}MISSING {view.scope}: {name}" for name in missing]
    for name, (left, top, right, bottom) in found.items():
        if (top < title - EPSILON or bottom > 1 + EPSILON or left < margin - EPSILON or right > 1 - margin + EPSILON):
            lines.append(f"{where}OUTSIDE {view.scope}: {name} (x {left:.3f}..{right:.3f}, y {top:.3f}..{bottom:.3f}; "
                         f"content x {margin:.3f}..{1 - margin:.3f}, y {title:.3f}..1)")
    lines += [f"{where}OVERLAP {view.scope}: {first} and {second}" for first, second in overlaps(found)]
    # A matrix squeezed into a thin strip: placed before its children's
    # proportions were known.
    if sram_layout.defaults(server._component_type(view.part)) and len(found) >= 3:
        if max(box[2] for box in found.values()) - min(box[0] for box in found.values()) < .35:
            lines.append(f"{where}NARROW {view.scope}")
    return lines


def problems(manager, collection) -> list[str]:
    return sorted({line for view in collection.views.values() for line in view_problems(manager, view)})


def sparsest(manager, collection) -> list[tuple]:
    """(share of the content area its children cover, scope, children,
    scenario) of the emptiest drawing of each type, the emptiest first."""
    least: dict[str, tuple] = {}
    for view in collection.views.values():
        title, margin, found, _missing = boxes(manager, view)
        if len(found) < 3:
            continue
        covered = sum((right - left) * (bottom - top) for left, top, right, bottom in found.values())
        entry = (covered / ((1 - title) * (1 - 2 * margin)), view.scope, len(found), view.scenario)
        kind = view.part.kind.split("[", 1)[0]
        least[kind] = min(least.get(kind, entry), entry)
    return sorted(least.values())
