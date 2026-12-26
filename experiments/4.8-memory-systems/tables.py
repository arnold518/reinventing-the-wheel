"""The memory-system tables of § 4.8: speed against B, one shared memory without caches."""
from markdown import table

PROGRAMS = ("calls", "sort", "stream", "pointer-chase")
BEHAVIORS = {"write-through": "Write-through", "write-buffer": "Write buffer", "write-back": "Write-back",
             "write-back-4way": "Write-back, 4 ways"}


def speed(records, program, arrangement, caches):
    embedded, desktop = (records[f"{program}/B/none/{p}"]["result"]["cycles"] / records[f"{program}/{arrangement}/{caches}/{p}"]["result"]["cycles"]
                         for p in ("embedded", "desktop"))
    return f"{embedded:.2f}× ({desktop:.2f}×)"


def separate(records):
    return table(["Program", "A"], [[f"`{p}`", speed(records, p, "A", "none")] for p in PROGRAMS])


def caches(records):
    return table(["Program", "Arrangement", *BEHAVIORS.values()],
                 [[f"`{p}`", a, *(speed(records, p, a, b) for b in BEHAVIORS)] for p in PROGRAMS for a in ("C-ID", "D-0", "D-ID")], left=2)


TABLES = {"separate": separate, "caches": caches}
