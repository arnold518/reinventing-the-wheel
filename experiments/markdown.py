"""What the tables.py files share."""
import json
from pathlib import Path


def table(head, rows, left=1):
    """A Markdown table; the first `left` columns are text, the others numbers."""
    lines = ["| " + " | ".join(head) + " |",
             "| " + " | ".join(["---"] * left + ["---:"] * (len(head) - left)) + " |"]
    return "\n".join(lines + ["| " + " | ".join(str(c) for c in row) + " |" for row in rows])


def n(value, digits=0):
    return "–" if value is None else f"{value:,.{digits}f}"


def result(records, case):
    """The result of a case, or None when the experiment has no such case."""
    return records[case]["result"] if case in records else None


def committed(experiment):
    """Another experiment's records by case (they must be published first)."""
    path = Path(__file__).parent / experiment / "results.jsonl"
    if not path.is_file():
        raise SystemExit(f"publish {experiment} first: its results are needed here")
    return {r["case"]: r for r in map(json.loads, path.read_text().splitlines())}


def scientific(value):
    """2.7e-8, but 0.10 and 19 as they are."""
    if value == 0:
        return "0"
    if value < 0.0995:
        mantissa, exponent = f"{value:.1e}".split("e")
        return f"{mantissa}e{int(exponent)}"
    return f"{value:.2f}" if value < 0.995 else f"{value:.1f}" if value < 9.95 else f"{value:.0f}"
