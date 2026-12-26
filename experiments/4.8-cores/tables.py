"""The tables of § 4.8, zero-wait memory."""
import math

from markdown import n, table

TARGETS = {"single": "Single", "baseline": "Baseline", "advanced-not-taken": "Adv NT", "advanced-taken": "Adv T",
           "advanced-backward-taken": "Adv BT", "advanced-one-bit": "Adv 1b", "advanced-two-bit": "Adv 2b"}
PROFILES = ("unit", "embedded", "desktop")
PATTERNS = ("taken", "not-taken", "alternating", "bursts", "irregular")
LINKS = {"fixed": "[{0}](4.2/programs/{0}.md)", "generated": "[{0}](4.2/workloads/{0}.md)", "compiled": "{0}.elf"}
TRAPS = {f"program-{i:02d}" for i in range(9, 17)}   # they end in an expected trap, so they do not measure speed
CONTROLLED = {
    "dependencies": ("independent-short", "independent-long", "dependency-d1", "dependency-d2", "dependency-d4", "dependency-d8",
                     "load-use", "load-scheduled"),
    "branches": ("branch-taken", "branch-not-taken", "branch-alternating", "branch-bursts", "branch-irregular", "alias-spacing8",
                 "alias-spacing16", "branch-body-training0", "branch-body-training32"),
    "kernels": ("calls", "stream", "pointer-chase", "scan", "sort", "crc32")}


def panel(records, group, profile="embedded", field="cycles"):
    """{workload: {target: value}} of one group, in the order of the definition."""
    found = {}
    for case, r in records.items():
        parts = case.split("/")
        if parts[0] == group and parts[-2:] == [profile, "behavioral"]:
            found.setdefault(parts[1], {})[parts[2]] = r["result"][field]
    return found


def check(records):
    """A core's cycles are the same in every timing profile; the controlled tables show every controlled case."""
    problems = []
    for group in ("fixed", "generated", "controlled", "long-branches", "compiled"):
        first, *others = (panel(records, group, p) for p in PROFILES)
        problems += [f"{group}: cycles differ between timing profiles" for other in others if other != first]
    if set(panel(records, "controlled")) != {case for cases in CONTROLLED.values() for case in cases}:
        problems.append("controlled: cases without a table")
    return problems


def cycles(group, workloads=None):
    def fill(records):
        found = panel(records, group)
        return table(["Case", *TARGETS.values()],
                     [[LINKS.get(group, "{0}").format(w), *(n(found[w][t]) for t in TARGETS)] for w in workloads or found])
    return fill


def long_branches(records):
    found = panel(records, "long-branches")
    return table(["Target", *PATTERNS], [[label, *(n(found[p][t]) for p in PATTERNS)] for t, label in TARGETS.items()])


def predictor_size(records):
    rows = []
    for entries in (8, 16, 32):
        r = records[f"predictor-size/{entries}/embedded/behavioral"]["result"]
        rows.append([entries, n(r["cycles"]), n(r["observations"]["BRANCH_MISS"])])
    return table(["Entries", "Cycles", "Next-PC misses"], rows, left=0)


def geometric_mean(values):
    values = list(values)
    return math.exp(sum(map(math.log, values)) / len(values))


def summary(records):
    """Advanced two-bit against the other two cores in modeled time."""
    rows, cores = [], ("single", "baseline", "advanced-two-bit")
    for group, title, link, what in (
            ("fixed", "Fixed programs", "fixed-programs", "Short programs and instruction mixes"),
            ("generated", "Generated workloads", "generated-workloads", "One case of each workload family"),
            ("controlled", "Controlled tests", "controlled-tests", "One pressure varied at a time"),
            ("long-branches", "Longer branch patterns", "longer-branch-patterns", "Five branch patterns, 64 iterations")):
        times = [row for case, row in panel(records, group, field="modeled_time_ticks").items() if case not in TRAPS]
        fastest = [min(cores, key=row.get) for row in times]
        slower = [f"{geometric_mean(row[c] / row['advanced-two-bit'] for row in times):.2f}×" for c in cores[:2]]
        rows.append([f"[{title}](#{link})", what, len(times), " / ".join(str(fastest.count(c)) for c in cores), *slower])
    return table(["Group", "What it tests", "Cases", "Fastest core: single / baseline / advanced", "Single-cycle takes", "Baseline takes"],
                 rows, left=2)


TABLES = {"summary": summary, "fixed": cycles("fixed"), "generated": cycles("generated"),
          **{f"controlled-{part}": cycles("controlled", cases) for part, cases in CONTROLLED.items()},
          "long-branches": long_branches, "predictor-size": predictor_size, "compiled": cycles("compiled")}
