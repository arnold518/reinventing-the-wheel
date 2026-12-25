"""Proportions of a cache. Its controller, store gates and per-way stores are
placed automatically, left to right."""

import re


def defaults(kind):
    if not re.fullmatch(r"Cache<(8|16|32)>(?:\[layout-[0-9a-f]{16}\])?", kind):
        return {}
    return {"aspect_ratio": 1.76, "min_aspect_ratio": 0.1,
            "aspect_ratio_floor": 0.08, "title_bar_ratio": 0.04,
            "pin_size_ratio": 0.006, "boundary_area_ratio": 0.035}

