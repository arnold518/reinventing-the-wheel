"""The tables of § 7.9."""
from markdown import n, scientific, table

PARTS = {"MacCell": "`MacCell` (int8 × int8 + int32, registered)", "FloatAdder<FP16>": "", "FloatMultiplier<FP16>": "", "FloatFma<FP16>": "",
         "FloatFmaPipelined<FP16>": "`FloatFmaPipelined<FP16>` (6 edges)", "FloatAdder<FP32>": "", "FloatMultiplier<FP32>": "",
         "FloatFma<FP32>": "", "FloatFmaPipelined<FP32>": "`FloatFmaPipelined<FP32>` (4 edges)",
         "DotProductUnit<4>": "`DotProductUnit<4>` (FP16, Volta)", "DotProductUnitPipelined<4>": "`DotProductUnitPipelined<4>` (2 stages)",
         "SystolicArray<4>": "`SystolicArray<4>` (int8)", "TensorCore<4,4,4>": "`TensorCore<4,4,4>` (two-stage units)",
         "FloatExecuteUnit": "", "FloatRegisterFile": "", "RV32IMFiveStageCore": "`RV32IMFiveStageCore` (array multiplier)",
         "RV32IMFFiveStageCore": "`RV32IMFFiveStageCore` (array multiplier)"}


def cost(records):
    parts = {p["part"]: p for p in records["cost"]["result"]["parts"]}
    assert parts.keys() == PARTS.keys()
    rows = []
    for name, label in PARTS.items():
        p = parts[name]
        ticks, macs = p.get("safe_period") or p.get("latest_delay") or 0, p["macs_per_edge"]
        rows.append([label or f"`{name}`", n(p["gates"]), n(ticks) if ticks else "", macs or "",
                     f"{macs / ticks / p['gates'] * 1e6:.2f}" if macs and ticks else ""])
    return table(["Part", "Gates", "Delay or period (ticks)", "MACs per edge", "MACs per tick per million gates"], rows)


def accuracy(records):
    r = records["accuracy"]["result"]
    kinds = [k.removeprefix("mlp_") for k in r if k.startswith("mlp_") and not k.endswith("_agrees_fp32")]
    # The int8 networks are Part I's, quantized from the same model (§ 6.5).
    int8 = {"mlp": 0.9679, "cnn": 0.9734}
    return table(["Network", "FP32", "FP16, Volta sums", "FP16, IEEE sums", "int8 (Part I)"],
                 [[net.upper(), *(f"{100 * r[f'{net}_{k}']:.2f} %" for k in kinds), f"{100 * int8[net]:.2f} %"] for net in ("mlp", "cnn")])


def programs(records):
    def r(name, core):
        return records[f"{name}-{core}"]["result"]

    def row(label, name, sections):
        soft, hard = ([r(name, core)["sections"][s] for s in sections] for core in ("soft", "hard"))
        ratios = [a / b for a, b in zip(soft, hard)]
        text = f"{ratios[0]:.1f}×" if ratios[0] < 20 and len(ratios) == 1 else f"{ratios[0]:.0f}×"
        return [label, "; ".join(map(n, soft)), "; ".join(map(n, hard)), text + (" each" if len(ratios) > 1 else "")]

    def whole(name):
        soft, hard = r(name, "soft"), r(name, "hard")
        return [f"Whole `{name}` program", *(f"{n(x['cycles'])} cycles, {n(x['instructions'])} instructions" for x in (soft, hard)),
                f"{soft['cycles'] / hard['cycles']:.1f}×"]
    return table(["Program", "RV32IM, software floats", "RV32IMF", "Fewer cycles"], [
        row("Divide and square root: normalize 256 vectors", "fdivsqrt", [0]),
        row("Divide and square root: distances of 48 points", "fdivsqrt", [1]), whole("fdivsqrt"),
        row("Float MLP, one image (784 → 64 → 10)", "fmlp", [0]), whole("fmlp"),
        row("Matrix multiply 4 × 32 → 16, 8 × 64 → 32, 16 × 64 → 64", "fmatmul", [0, 1, 2]), whole("fmatmul")])


VALUES = {"uniform": "uniform [0, 1)", "normal": "normal", "wide": "wide exponents"}


def numerics(records):
    found, rows, cancelling = records["numerics"]["result"]["rows"], [], []
    kinds = ("volta", "fp32_fma", "fp16")
    for r in found:
        errors = [r[f"{k}_{what}"] for k in kinds for what in ("mean", "max")]
        if r["values"] == "cancelling":
            cancelling.append(errors)
        else:
            rows.append([r["length"], VALUES[r["values"]], *map(scientific, errors)])
    lowest, highest = ([scientific(f(column)) for column in zip(*cancelling)] for f in (min, max))
    rows.append(["any", "near-cancelling pairs", *(a if a == b else f"{a}–{b}" for a, b in zip(lowest, highest))])
    head = ["Length", "Values", "Volta mean", "Volta max", "FP32 FMA mean", "FP32 FMA max", "FP16 mean", "FP16 max"]
    return table(head, rows).replace("| --- | ---: |", "| ---: | --- |", 1)


TABLES = {"cost": cost, "accuracy": accuracy, "numerics": numerics, "programs": programs}
