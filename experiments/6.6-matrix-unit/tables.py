"""The tables of § 6.6."""
import json
from pathlib import Path

from markdown import n, table

WORKLOADS = {"matmul": "Matrix multiply (3 layers)", "mlp": "MLP, one image", "cnn": "CNN, one image"}
LAYERS = ((4, 32, 16), (8, 64, 32), (16, 64, 64))
MODEL = Path(__file__).resolve().parents[2] / "tests/fixtures/accelerator/model.json"


def programs(records):
    return {case: r["result"] for case, r in records.items() if not case.startswith("clock/")}


def check(records):
    """The networks' scores are the reference model's; every matrix product is the CPU's."""
    model, problems = json.loads(MODEL.read_text()), []
    want = {w: [v for row in model[f"expected_{w}"] for v in row] for w in ("mlp", "cnn")}
    runs = programs(records)
    for case, r in runs.items():
        workload, unit = case.split("-")[:2]
        if workload == "matmul":
            same = r["outputs"] == runs["matmul-cpu-sram"]["outputs"]
        else:
            scores = 10 if unit == "cpu" else 20   # one image on the CPU alone, else two
            same = r["outputs"][:scores] == want[workload][:scores]
        if not same:
            problems.append(f"{case}: outputs differ from the reference")
    return problems


def work(r, workload):
    """Cycles of the timed section: all three layers, or one image."""
    return sum(r["sections"][:3]) if workload == "matmul" else r["sections"][0]


def array_size(records):
    runs, rows = programs(records), []
    for workload, label in WORKLOADS.items():
        cycles = [work(runs[f"{workload}-{unit}-sram"], workload) for unit in ("cpu", "n4", "n8", "n16")]
        rows.append([label, *map(n, cycles), f"{cycles[0] / cycles[3]:.1f}×"])
    return table(["Workload", "CPU alone", "4 × 4", "8 × 8", "16 × 16", "Speedup at 16 × 16"], rows)


def memories(records):
    runs = programs(records)
    return table(["Workload", "FF", "SRAM", "DRAM"],
                 [[label, *(n(work(runs[f"{w}-n16-{m}"], w)) for m in ("ff", "sram", "dram"))] for w, label in WORKLOADS.items()])


def limits(records):
    """The edges the array, shift and activate engines are busy, counted from the command list."""
    runs, rows = programs(records), []
    for size in (4, 8, 16):
        for (m, k, o), measured in zip(LAYERS, runs[f"matmul-n{size}-sram"]["sections"]):
            tiles, chunks = -(-o // size), -(-k // size)
            # An m-row ACTIVATE takes m + 1 edges: each row is written one
            # edge after it is read (the two-stage requantizer).
            busy = tiles * chunks * (size + m + 2 * size - 1) + tiles * (m + 1)
            rows.append([f"{size} × {size}", f"{m} × {k} → {o}", n(busy), n(measured), f"{100 * busy / measured:.0f} %"])
    return table(["Unit", "Layer", "Array, shift, activate edges", "Measured cycles", "Busy share"], rows, left=2)


def bus(records):
    runs = programs(records)
    machines = (("matmul-cpu-sram", "CPU alone"), ("matmul-cpu-sram-plain", "CPU alone, chapter-5 bus and multiplier"),
                ("matmul-n16-sram", "16 × 16"), ("matmul-n16-sram-plain", "16 × 16, chapter-5 bus and multiplier"))
    return table(["Machine"] + [f"{m} × {k} → {o}" for m, k, o in LAYERS],
                 [[label, *map(n, runs[case]["sections"][:3])] for case, label in machines])


def all_runs(records):
    order = {"cpu": 0, "n4": 1, "n8": 2, "n16": 3, "sram": 0, "ff": 1, "dram": 2}
    runs = sorted(programs(records).items(), key=lambda run: (run[0].split("-")[0], *(order.get(p, 9) for p in run[0].split("-")[1:])))
    return table(["Run", "Cycles", "Instructions", "Unit commands"],
                 [[f"`{case}`", n(r["cycles"]), n(r["instructions"]), n(r["commands"])] for case, r in runs])


TABLES = {"array-size": array_size, "memories": memories, "limits": limits, "bus": bus, "runs": all_runs}
