#!/usr/bin/env python3
"""Campaign 3 (docs/records/2026-11-30-campaign-3.md): CPU, accelerator, GPU.

    python3 tools/gpu/run-campaign3.py list
    python3 tools/gpu/run-campaign3.py run [--only PREFIX...] [--build DIR]
    python3 tools/gpu/run-campaign3.py table

`run` executes every configuration that has no result yet, one at a time, and
writes one JSON file each into runs/campaign3/ (with the revision and the
binary's SHA-256). A run starts only when MemAvailable leaves 400 MB above its
memory cap, runs in a memory-capped user scope, and is stopped (to be run
again later) if MemAvailable falls below 400 MB. `table` checks every result
and prints the Markdown tables of site-docs/gpu/8.8.md (with --write, fills
them in between its `<!-- campaign3: NAME -->` and `<!-- /campaign3 -->` lines).
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "runs", "campaign3")
CAPPED = os.path.join(ROOT, "tools", "accelerator", "capped.sh")
DRAM_RETENTION = 64_000_000_000

GPU_KERNELS = ("vector_add", "sum", "transpose", "stencil", "matmul0", "matmul1", "matmul2", "mlp")
SCALING_KERNELS = ("vector_add", "stencil", "matmul1")
HIDE_KERNELS = ("saxpy", "conv3x3_relu", "collatz_steps")
HIDE_WARPS = (1, 2, 4, 8)
HIDE_LATENCIES = (1, 30, 100, 300)
CHASES = (("shared", 32), ("l1", 32), ("l2", 32), ("dram", 32))
# The certified periods (unit ticks, embedded picoseconds) are in the record.


def configurations():
    """(name, tool, arguments, memory cap MB), cheapest first."""
    runs = []

    def gpu(name, *args, cap=1500):
        runs.append((name, "gpu_experiment", [str(a) for a in args], cap))

    for how in ("wmma", "lanes"):
        for n in (16, 32):
            for latency in (1, 100):
                gpu(f"tensor-{how}-n{n}-l{latency}", "--tensor", how, "--n", n, "--latency", latency)
    for kernel in HIDE_KERNELS:
        for warps in HIDE_WARPS:
            for latency in HIDE_LATENCIES:
                gpu(f"hide-{kernel}-w{warps}-l{latency}", "--hide", kernel, "--warps", warps, "--latency", latency)
    for where, turns in CHASES:
        gpu(f"chase-{where}", "--chase", where, "--turns", turns)
    for kernel in ("vector_add", "transpose", "sum", "stencil", "matmul0"):
        gpu(f"gpu2-{kernel}", "--kernel", kernel, "--sms", 2)
    runs.append(("cpu-f-kernels", "float_experiment", ["--program", "fkernels", "--core", "hard"], 1500))
    for program, matrix in (("mlp-n16", 16), ("matmul-n16", 16), ("mlp-cpu", 0), ("matmul-cpu", 0)):
        runs.append((f"int8-{program}", "accelerator_experiment",
                     ["--program", program, "--matrix", str(matrix), "--memory", "sram"], 1600))
    for sms in (1, 4):
        for kernel in SCALING_KERNELS:
            gpu(f"gpu{sms}-{kernel}", "--kernel", kernel, "--sms", sms)
    gpu("gpu2-matmul1", "--kernel", "matmul1", "--sms", 2)
    runs.append(("cpu-f-mlp", "float_experiment", ["--program", "fmlp", "--core", "hard"], 1500))
    gpu("gpu2-mlp", "--kernel", "mlp", "--sms", 2)
    runs.append(("cpu-f-matmul", "float_experiment", ["--program", "fmatmul", "--core", "hard"], 1500))
    gpu("gpu2-matmul2", "--kernel", "matmul2", "--sms", 2)
    return runs


def available_mb():
    with open("/proc/meminfo") as f:
        for line in f:
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) // 1024
    raise RuntimeError("no MemAvailable")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def note(text):
    print(time.strftime("%F %T"), text, flush=True)


def run_one(name, tool, args, cap, build):
    binary = os.path.join(ROOT, build, tool)
    waited = False
    while available_mb() < cap + 400:
        if not waited:
            note(f"{name}: waiting for {cap + 400} MB (available {available_mb()})")
            waited = True
        time.sleep(60)
    digest = sha256(binary)
    revision = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    path = os.path.join(OUT, name)
    note(f"{name}: start")
    start = time.time()
    with open(path + ".log", "w") as log, open(path + ".out", "w") as out:
        process = subprocess.Popen([CAPPED, str(cap), binary, *args], stdout=out, stderr=log, cwd=ROOT,
                                   start_new_session=True)
        stopped = False
        while process.poll() is None:
            time.sleep(5)
            if available_mb() < 400:
                os.killpg(process.pid, 9)
                stopped = True
    seconds = time.time() - start
    if stopped:
        note(f"{name}: stopped by the watchdog after {seconds:.0f} s")
        return "stopped"
    lines = open(path + ".out").read().strip().splitlines()
    if process.returncode != 0 or not lines:
        note(f"{name}: FAILED ({process.returncode}), see {path}.log")
        return "failed"
    result = json.loads(lines[-1])
    result.update({"run": name, "arguments": args, "wall_seconds": round(seconds, 1), "revision": revision,
                   "binary_sha256": digest, "date": time.strftime("%F")})
    with open(path + ".json", "w") as f:
        json.dump(result, f, indent=1)
    os.remove(path + ".out")
    note(f"{name}: done in {seconds:.0f} s, cycles {result.get('cycles')}")
    return "done"


def run(only, build):
    os.makedirs(OUT, exist_ok=True)
    failures = []
    for name, tool, args, cap in configurations():
        if only and not any(name.startswith(p) for p in only):
            continue
        if os.path.exists(os.path.join(OUT, name + ".json")):
            continue
        for attempt in range(3):
            state = run_one(name, tool, args, cap, build)
            if state != "stopped":
                break
            time.sleep(600)
        if state != "done":
            failures.append(name)
    note(f"finished; failed or stopped: {failures}")
    return 1 if failures else 0


def load():
    results = {}
    for name, _, _, _ in configurations():
        path = os.path.join(OUT, name + ".json")
        if os.path.exists(path):
            results[name] = json.load(open(path))
    return results


def check(results):
    problems = []
    for name, r in results.items():
        if r.get("setup_violations", 0):
            problems.append(f"{name}: setup violations")
        if r.get("halted") is False or r.get("status", 0) not in (0, None) and "status" in r:
            problems.append(f"{name}: the guest did not finish cleanly")
        if r.get("results_match_host") is False:
            problems.append(f"{name}: results differ from the host")
    return problems


# Certified periods (the record, 2026-11-30): embedded picoseconds.
PERIOD_PS = {"cpu": 4254, "accelerator": 4254, "gpu": 10062}
PAGE = os.path.join(ROOT, "site-docs", "gpu", "8.8.md")


def fmt(value, digits=0):
    if value is None:
        return "–"
    return f"{value:,.{digits}f}"


def tables(results):
    """The page's tables, by marker name."""
    t = {}

    def get(name):
        return results.get(name)

    def section(name, index):
        r = get(name)
        return r["sections"][index] if r else None

    def gpu_cycles(kernel):
        r = get(f"gpu2-{kernel}")
        return r["cycles"] if r else None

    # Question 1: the same work on every machine.
    rows = [("Matrix multiply 4 × 32 × 16", 2048, section("int8-matmul-cpu", 0), section("int8-matmul-n16", 0), section("cpu-f-matmul", 0), gpu_cycles("matmul0")),
            ("Matrix multiply 8 × 64 × 32", 16384, section("int8-matmul-cpu", 1), section("int8-matmul-n16", 1), section("cpu-f-matmul", 1), gpu_cycles("matmul1")),
            ("Matrix multiply 16 × 64 × 64", 65536, section("int8-matmul-cpu", 2), section("int8-matmul-n16", 2), section("cpu-f-matmul", 2), gpu_cycles("matmul2")),
            ("MLP, one image", 50816, section("int8-mlp-cpu", 0), section("int8-mlp-n16", 0), section("cpu-f-mlp", 0), gpu_cycles("mlp")),
            ("Vector add, 1,024", None, None, None, section("cpu-f-kernels", 0), gpu_cycles("vector_add")),
            ("Sum, 1,024", None, None, None, section("cpu-f-kernels", 1), gpu_cycles("sum")),
            ("Transpose, 32 × 32", None, None, None, section("cpu-f-kernels", 2), gpu_cycles("transpose")),
            ("Stencil, 1,024", None, None, None, section("cpu-f-kernels", 3), gpu_cycles("stencil"))]
    lines = ["| Work | Multiply-adds | CPU, int8 | Accelerator, int8 | CPU, FP32 | GPU, FP32 |",
             "| --- | ---: | ---: | ---: | ---: | ---: |"]
    for name, work, cpu, acc, fcpu, gpu in rows:
        lines.append(f"| {name} | {fmt(work)} | {fmt(cpu)} | {fmt(acc)} | {fmt(fcpu)} | {fmt(gpu)} |")
    t["cycles"] = "\n".join(lines)
    lines = ["| Work | CPU, int8 | Accelerator, int8 | GPU, FP32 | GPU over the CPU | Accelerator over the GPU |",
             "| --- | ---: | ---: | ---: | ---: | ---: |"]
    for name, work, cpu, acc, fcpu, gpu in rows[:4]:
        us = lambda c, m: None if c is None else c * PERIOD_PS[m] / 1e6
        a, b, c = us(cpu, "cpu"), us(acc, "accelerator"), us(gpu, "gpu")
        ratio = lambda x, y: "–" if x is None or y is None else f"{x / y:.2f}×"
        lines.append(f"| {name} | {fmt(a, 1)} | {fmt(b, 1)} | {fmt(c, 1)} | {ratio(a, c)} | {ratio(c, b)} |")
    t["time"] = "\n".join(lines)
    lines = ["| Kernel | Launches | Warp instructions | Cycles | L2 hits / misses | DRAM row hits / misses |",
             "| --- | ---: | ---: | ---: | ---: | ---: |"]
    for k in GPU_KERNELS:
        r = get(f"gpu2-{k}")
        if not r:
            continue
        sums = {f: sum(l[f] for l in r["launches"]) for f in r["launches"][0]}
        lines.append(f"| `{k}` | {len(r['launches'])} | {fmt(sums['warp_instructions'])} | {fmt(r['cycles'])} | "
                     f"{fmt(sums['l2_hits'])} / {fmt(sums['l2_misses'])} | {fmt(sums['row_hits'])} / {fmt(sums['row_misses'])} |")
    t["gpu"] = "\n".join(lines)
    # Question 3.
    lines = ["| Kernel | 1 SM | 2 SMs | 4 SMs |", "| --- | ---: | ---: | ---: |"]
    for k in SCALING_KERNELS:
        one = get(f"gpu1-{k}")
        cells = []
        for sms in (1, 2, 4):
            r = get(f"gpu{sms}-{k}")
            if not r:
                cells.append("–")
            elif sms == 1 or not one:
                cells.append(fmt(r["cycles"]))
            else:
                cells.append(f"{fmt(r['cycles'])} ({one['cycles'] / r['cycles']:.2f}×)")
        lines.append(f"| `{k}` | " + " | ".join(cells) + " |")
    t["sms"] = "\n".join(lines)
    # Question 2.
    lines = []
    for k in HIDE_KERNELS:
        lines += [f"`{k}`", "", "| Latency | " + " | ".join(f"{w} warp{'s' if w > 1 else ''}" for w in HIDE_WARPS) + " |",
                  "| ---: |" + " ---: |" * len(HIDE_WARPS)]
        for latency in HIDE_LATENCIES:
            cells = [fmt(get(f"hide-{k}-w{w}-l{latency}")["cycles"]) if get(f"hide-{k}-w{w}-l{latency}") else "–" for w in HIDE_WARPS]
            lines.append(f"| {latency} | " + " | ".join(cells) + " |")
        lines.append("")
    t["hide"] = "\n".join(lines).rstrip()
    # Question 4.
    lines = ["| n | Memory latency | Tensor unit: cycles | Warp instructions | FP32 lanes: cycles | Warp instructions | Speedup |",
             "| ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
    for n in (16, 32):
        for latency in (1, 100):
            a, b = get(f"tensor-wmma-n{n}-l{latency}"), get(f"tensor-lanes-n{n}-l{latency}")
            if a and b:
                lines.append(f"| {n} | {latency} | {fmt(a['cycles'])} | {fmt(a['warp_instructions'])} | {fmt(b['cycles'])} | "
                             f"{fmt(b['warp_instructions'])} | {b['cycles'] / a['cycles']:.1f}× |")
    t["tensor"] = "\n".join(lines)
    return t


def table(write=False):
    results = load()
    missing = [n for n, _, _, _ in configurations() if n not in results]
    print(f"{len(results)} results, {len(missing)} missing: {missing}")
    problems = check(results)
    for problem in problems:
        print("PROBLEM:", problem)
    made = tables(results)
    for name, text in made.items():
        print(f"\n<!-- campaign3: {name} -->\n{text}")
    if write:
        page = open(PAGE).read()
        for name, text in made.items():
            start = f"<!-- campaign3: {name} -->"
            if start not in page:
                continue
            i = page.index(start) + len(start)
            end = page.find("<!-- /campaign3 -->", i)
            if end < 0 or page.find("<!-- campaign3:", i) not in (-1,) and page.find("<!-- campaign3:", i) < end:
                page = page[:i] + "\n" + text + "\n<!-- /campaign3 -->" + page[i:]
            else:
                page = page[:i] + "\n" + text + "\n" + page[end:]
        open(PAGE, "w").write(page)
        print("wrote", PAGE)
    return 1 if problems else 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=("list", "run", "table"))
    parser.add_argument("--only", nargs="*", default=[])
    parser.add_argument("--build", default=os.path.expanduser("~/build/reinventing-the-wheel/release"))
    parser.add_argument("--write", action="store_true", help="table: fill the tables of site-docs/gpu/8.8.md")
    a = parser.parse_args()
    if a.command == "list":
        for name, tool, args, cap in configurations():
            print(name, tool, " ".join(args), cap)
        return 0
    return run(a.only, a.build) if a.command == "run" else table(a.write)


if __name__ == "__main__":
    sys.exit(main())
