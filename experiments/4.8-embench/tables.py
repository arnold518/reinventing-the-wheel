"""The full Embench table of § 4.8."""
from markdown import n, table

TARGETS = {"single": "Single", "baseline": "Baseline", "advanced-not-taken": "Adv NT", "advanced-taken": "Adv T",
           "advanced-backward-taken": "Adv BT", "advanced-one-bit": "Adv 1b", "advanced-two-bit": "Adv 2b"}


def cycles(records):
    workloads = dict.fromkeys(case.split("/")[0] for case in records)
    return table(["Workload", *TARGETS.values()],
                 [[f"[{w}](4.2/compiled/{w}.md)", *(n(records[f"{w}/{t}"]["result"]["cycles"]) for t in TARGETS)] for w in workloads])


TABLES = {"cycles": cycles}
