"""The tables of § 8.8. The integer CPU and matrix unit are measured in § 6.6, the float CPU in § 7.9."""
from markdown import committed, n, table

KERNELS = ("vector_add", "sum", "transpose", "stencil", "matmul0", "matmul1", "matmul2", "mlp")
WARPS, LATENCIES = (1, 2, 4, 8), (1, 30, 100, 300)


def machine_period(records):
    """The certified `embedded` period (ps) of the machine with SRAM in a clock case's printed lines."""
    for line in records["clock/embedded"]["result"]:
        fields = line.split("\t")
        if len(fields) >= 4 and "sram" in fields[1] and fields[2] == "safe-under-contracts":
            return int(fields[3])
    raise SystemExit("no certified SRAM machine in the clock case")


def gpu_period(records):
    """The slowest unit sets the GPU's clock."""
    return max(r["result"]["period_ticks"] for case, r in records.items()
               if case.startswith("clock/") and case.endswith("/period/embedded"))


def shared_work(records):
    """(label, multiply-adds, int8 CPU, int8 matrix unit, FP32 CPU, GPU) in cycles."""
    int8, floats = committed("6.6-matrix-unit"), committed("7.9-floats")
    gpu = {k: records[f"kernel/{k}/sm2"]["result"]["cycles"] for k in KERNELS}

    def section(source, case, i):
        return source[case]["result"]["sections"][i]
    rows = [(f"Matrix multiply {m} × {k} × {o}", m * k * o, section(int8, "matmul-cpu-sram", i), section(int8, "matmul-n16-sram", i),
             section(floats, "fmatmul-hard", i), gpu[f"matmul{i}"]) for i, (m, k, o) in enumerate(((4, 32, 16), (8, 64, 32), (16, 64, 64)))]
    rows.append(("MLP, one image", 784 * 64 + 64 * 10, section(int8, "mlp-cpu-sram", 0), section(int8, "mlp-n16-sram", 0),
                 section(floats, "fmlp-hard", 0), gpu["mlp"]))
    small = (("Vector add, 1,024", "vector_add"), ("Sum, 1,024", "sum"), ("Transpose, 32 × 32", "transpose"), ("Stencil, 1,024", "stencil"))
    return rows + [(label, None, None, None, section(records, "cpu-float-kernels", i), gpu[k]) for i, (label, k) in enumerate(small)]


def cycles(records):
    return table(["Work", "Multiply-adds", "CPU, int8", "Accelerator, int8", "CPU, FP32", "GPU, FP32"],
                 [[label, *map(n, values)] for label, *values in shared_work(records)])


def time(records):
    period = {"cpu": machine_period(committed("5.7-machines")), "unit": machine_period(committed("6.6-matrix-unit")), "gpu": gpu_period(records)}
    rows = []
    for label, _, cpu, unit, _, gpu in shared_work(records):
        if cpu is None:
            continue
        a, b, c = cpu * period["cpu"] / 1e6, unit * period["unit"] / 1e6, gpu * period["gpu"] / 1e6
        rows.append([label, n(a, 1), n(b, 1), n(c, 1), f"{a / c:.2f}×", f"{c / b:.2f}×"])
    return table(["Work", "CPU, int8", "Accelerator, int8", "GPU, FP32", "GPU over the CPU", "Accelerator over the GPU"], rows)


def gpu(records):
    rows = []
    for k in KERNELS:
        r = records[f"kernel/{k}/sm2"]["result"]
        total = {f: sum(launch[f] for launch in r["launches"]) for f in r["launches"][0]}
        rows.append([f"`{k}`", len(r["launches"]), n(total["warp_instructions"]), n(r["cycles"]),
                     f"{n(total['l2_hits'])} / {n(total['l2_misses'])}", f"{n(total['row_hits'])} / {n(total['row_misses'])}"])
    return table(["Kernel", "Launches", "Warp instructions", "Cycles", "L2 hits / misses", "DRAM row hits / misses"], rows)


def sms(records):
    rows = []
    for k in ("vector_add", "stencil", "matmul1"):
        one, *more = (records[f"kernel/{k}/sm{s}"]["result"]["cycles"] for s in (1, 2, 4))
        rows.append([f"`{k}`", n(one), *(f"{n(c)} ({one / c:.2f}×)" for c in more)])
    return table(["Kernel", "1 SM", "2 SMs", "4 SMs"], rows)


def warps(records):
    parts = []
    for k in ("saxpy", "conv3x3_relu", "collatz_steps"):
        rows = [[latency, *(n(records[f"warps/{k}/w{w}/latency{latency}"]["result"]["cycles"]) for w in WARPS)] for latency in LATENCIES]
        parts.append(f"`{k}`\n\n" + table(["Latency", *(f"{w} warp{'s' if w > 1 else ''}" for w in WARPS)], rows, left=0))
    return "\n\n".join(parts)


def tensor(records):
    rows = []
    for size in (16, 32):
        for latency in (1, 100):
            unit, lanes = (records[f"tensor/{how}/n{size}/latency{latency}"]["result"] for how in ("wmma", "lanes"))
            rows.append([size, latency, n(unit["cycles"]), n(unit["warp_instructions"]), n(lanes["cycles"]), n(lanes["warp_instructions"]),
                         f"{lanes['cycles'] / unit['cycles']:.1f}×"])
    return table(["n", "Memory latency", "Tensor unit: cycles", "Warp instructions", "FP32 lanes: cycles", "Warp instructions", "Speedup"], rows, left=0)


TABLES = {"cycles": cycles, "time": time, "gpu": gpu, "sms": sms, "warps": warps, "tensor": tensor}
