"""The table of § 3.8."""
from markdown import table

PATTERNS = {"stream": "Sequential", "stride-line": "One word per cache line", "stride-row": "One word per DRAM row"}


def cycles_per_read(record):
    return next(m["value"] for m in record["result"][-1]["metrics"] if m["name"] == "cycles_per_request")


def patterns(records):
    return table(["Access pattern", "S0 DRAM", "S1 L1", "S2 L1 + L2"],
                 [[label, *(" / ".join(f"{cycles_per_read(records[f'{pattern}/{path}/{profile}']):.2f}" for profile in ("embedded", "desktop"))
                            for path in ("S0", "S1", "S2"))] for pattern, label in PATTERNS.items()])


TABLES = {"patterns": patterns}
