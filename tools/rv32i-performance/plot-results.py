#!/usr/bin/env python3
"""Draw the four figures of § 4.8 from the committed results.

    uv run --with matplotlib==3.10.3 tools/rv32i-performance/plot-results.py [--preview DIRECTORY]

Reads experiments/4.8-cores and experiments/4.8-embench (times at the
`embedded` clocks) and writes site-docs/rv32i/results/*.svg; --preview also
writes PNG files to look at.
"""
import argparse
import importlib.util
import json
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.colors import LinearSegmentedColormap, Normalize, TwoSlopeNorm
from matplotlib.patches import Rectangle

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "site-docs/rv32i/results"
sys.path.insert(0, str(ROOT / "experiments"))
spec = importlib.util.spec_from_file_location("cores", ROOT / "experiments/4.8-cores/tables.py")
cores = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cores)
from markdown import committed  # noqa: E402

TARGETS, NAMES = tuple(cores.TARGETS), tuple(cores.TARGETS.values())
# The site's figure palette (tools/render_documentation_diagrams.py).
INK, MUTED, RULE, ACCENT, TINT = "#202735", "#566174", "#c8ced8", "#4051b5", "#eef0fc"
SEQUENTIAL = LinearSegmentedColormap.from_list("site-sequential", [TINT, "#9aa5e0", ACCENT, "#1f2a6b"])
DIVERGING = LinearSegmentedColormap.from_list("site-diverging", [ACCENT, TINT, "#ffffff", "#e3e6eb", MUTED])
plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 10, "svg.fonttype": "none", "svg.hashsalt": "rv32i-results",
                     "savefig.facecolor": "white"})


def rows(ax, values, limits):
    """One marker per target against a dashed line at 1."""
    ax.axvline(1, color=MUTED, lw=1, ls="--", zorder=0)
    for y, (target, value) in enumerate(zip(TARGETS, values)):
        color, marker = {"single": (MUTED, "o"), "baseline": ("#8a94a6", "s")}.get(target, (ACCENT, "D"))
        ax.scatter(value, y, s=52, color=color, marker=marker, zorder=3)
        ax.text(value + (limits[1] - limits[0]) * 0.014, y, f"{value:.3f}×", va="center", fontsize=8.6, color=INK)
    ax.set_yticks(range(len(TARGETS)), NAMES)
    ax.set_ylim(len(TARGETS) - 0.5, -0.5)
    ax.set_xlim(*limits)
    ax.grid(axis="x", color=RULE, lw=0.8)
    ax.set_axisbelow(True)
    ax.spines[["top", "right", "left"]].set_visible(False)
    ax.tick_params(axis="y", length=0)


def save(fig, name, title, preview):
    fig.savefig(OUTPUT / f"{name}.svg", format="svg", bbox_inches="tight", pad_inches=0.22, metadata={"Title": title, "Date": None})
    if preview:
        preview.mkdir(parents=True, exist_ok=True)
        fig.savefig(preview / f"{name}.png", dpi=120, bbox_inches="tight", pad_inches=0.22)
    plt.close(fig)


def overview(records, preview):
    groups = (("Fixed programs without expected traps", "fixed"), ("Generated workloads", "generated"), ("Controlled tests", "controlled"),
              ("Longer branch patterns", "long-branches"), ("Checked-in ELF fixtures", "compiled"))
    fig, axes = plt.subplots(5, 1, figsize=(11.7, 15.4), sharex=True)
    for ax, (title, group) in zip(axes, groups):
        times = [row for case, row in cores.panel(records, group, field="modeled_time_ticks").items() if case not in cores.TRAPS]
        rows(ax, [cores.geometric_mean(row[t] / row["single"] for row in times) for t in TARGETS], (0.55, 1.75))
        ax.set_title(f"{title}  ·  {len(times)} matched cases", loc="left", fontsize=11.5, fontweight="bold", pad=9)
    fig.suptitle("Measured FF timing across workload groups · embedded clocks", fontsize=17, fontweight="bold", y=0.995)
    fig.supxlabel("Geometric mean of modeled time / single-cycle modeled time  ·  lower is faster", y=0.022)
    fig.subplots_adjust(left=0.13, right=0.96, top=0.963, bottom=0.055, hspace=0.34)
    save(fig, "measured-ff-overview", "Measured FF timing across workload groups", preview)


def contrasts(records, preview):
    found = cores.panel(records, "controlled")
    fig, axes = plt.subplots(2, 1, figsize=(11.4, 8.3))
    for ax, (title, stressed, control, limits) in zip(axes, (
            ("Distance-one dependency / independent long", "dependency-d1", "independent-long", (0.88, 3.82)),
            ("Load-use / scheduled loads", "load-use", "load-scheduled", (0.96, 1.48)))):
        rows(ax, [found[stressed][t] / found[control][t] for t in TARGETS], limits)
        ax.set_title(title, loc="left", fontsize=12, fontweight="bold", pad=10)
        ax.set_xlabel("Stressed case cycles / control case cycles  ·  above 1 means more time")
    fig.suptitle("Matched workload contrasts · measured FF cycles", fontsize=16, fontweight="bold", y=0.997)
    fig.subplots_adjust(left=0.15, right=0.96, top=0.92, bottom=0.08, hspace=0.39)
    save(fig, "measured-core-gap-contrasts", "Matched workload contrasts", preview)


def grid(values, labels, names, outlined, size, colors, bar, title, name, preview):
    """A colored table: rows are workloads, columns the seven targets."""
    fig, ax = plt.subplots(figsize=size)
    image = ax.imshow(values, aspect="auto", **colors)
    ax.set_xticks(range(len(TARGETS)), NAMES)
    ax.set_yticks(range(len(names)), names)
    ax.xaxis.tick_top()
    ax.tick_params(length=0, pad=8)
    for y, row in enumerate(values):
        for x, value in enumerate(row):
            red, green, blue, _ = image.cmap(image.norm(value))
            dark = 0.299 * red + 0.587 * green + 0.114 * blue < 0.55
            ax.text(x, y, labels[y][x], ha="center", va="center", fontsize=9, color="white" if dark else INK)
            if x in outlined[y]:
                ax.add_patch(Rectangle((x - 0.5, y - 0.5), 1, 1, fill=False, edgecolor=INK, lw=2))
    ax.spines[:].set_visible(False)
    fig.colorbar(image, ax=ax, pad=0.02).set_label(bar)
    ax.set_title(title, fontsize=15, fontweight="bold", pad=30)
    save(fig, name, title, preview)


def fastest(row):
    return [x for x, value in enumerate(row) if value == min(row)]


def branches(records, preview):
    found = cores.panel(records, "long-branches", field="modeled_time_ticks")   # picoseconds in `embedded`
    times = [[found[p][t] for t in TARGETS] for p in cores.PATTERNS]
    grid([[v / min(row) for v in row] for row in times], [[f"{v / 1000:,.0f} ns" for v in row] for row in times], cores.PATTERNS,
         [fastest(row) for row in times], (11.4, 5.8), {"cmap": SEQUENTIAL, "norm": Normalize(vmin=1, vmax=2.2)},
         "Time / the pattern's fastest", "Longer branch patterns · embedded clocks", "measured-long-branches", preview)


def embench(records, preview):
    workloads = list(dict.fromkeys(case.split("/")[0] for case in records))
    times = [[records[f"{w}/{t}"]["result"]["modeled_time_ticks"] for t in TARGETS] for w in workloads]
    ratios = [[v / row[0] for v in row] for row in times]
    ratios.append([cores.geometric_mean(column) for column in zip(*ratios)])
    grid(ratios, [[f"{v:.3f}" for v in row] for row in ratios], [*workloads, "geometric mean"], [fastest(row) for row in ratios], (11.4, 11),
         {"cmap": DIVERGING, "norm": TwoSlopeNorm(vmin=0.5, vcenter=1, vmax=1.7)}, "Time / single-cycle time",
         "Full Embench, 19 workloads · embedded clocks", "measured-embench", preview)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--preview", type=Path)
    preview = parser.parse_args().preview
    measured = committed("4.8-cores")
    overview(measured, preview)
    contrasts(measured, preview)
    branches(measured, preview)
    embench(committed("4.8-embench"), preview)


if __name__ == "__main__":
    main()
