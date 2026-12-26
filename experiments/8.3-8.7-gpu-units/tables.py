"""The kernel tables of §§ 8.3–8.7, from the lines the unit tests print."""
import re

from markdown import n, table

LINE = re.compile(r"(\w+)<([\d,]+)> (\w+) (\w+)(?: \(\d+ x \d+\))?: (\d+) warp instructions, (\d+) cycles(?:, (\d+) memory requests)?"
                  r"(?: \((\d+) line fills\))?")
KERNELS = {"saxpy": "`saxpy` (40 elements{0})", "collatz_steps": "`collatz_steps` (40 threads{0})", "if_else": "`if_else`",
           "normalize4": "`normalize4`", "dense": "`dense`", "conv3x3_relu": "`conv3x3_relu`", "stencil5": "`stencil5`"}


def kernels(records, *cases):
    """{(unit<sizes>, level, kernel): (warp instructions, cycles, requests, fills)} from the printed lines."""
    found = {}
    for case in cases:
        for line in records[case]["result"]:
            if m := LINE.match(line):
                found[f"{m[1]}<{m[2]}>", m[3], m[4]] = tuple(int(x) if x else None for x in m.groups()[4:])
    return found


def pair(run):
    return f"{n(run[0])} / {n(run[1])}" if run else ""


def core(records):
    runs = kernels(records, "GpuSimtCoreTest", "GpuSimtCoreGateLevelTest")
    columns = (("GpuSimtCore<4,2,16>", "compact"), ("GpuSimtCore<8,4,32>", "compact"), ("GpuSimtCore<4,2,16>", "gates"))
    return table(["Kernel", "W 4, L 2, R 16, compact children: warp instructions / cycles", "W 8, L 4, R 32, compact children", "W 4, L 2, R 16, gates"],
                 [[label.format("; gates: 10"), *(pair(runs.get((*c, k))) for c in columns)] for k, label in KERNELS.items()])


def sub_partition(records):
    runs, cores = kernels(records, "GpuSubPartitionTest"), kernels(records, "GpuSimtCoreTest")
    unit = {(name.split(",")[1], k): r for (name, level, k), r in runs.items() if level == "compact"}
    rows = [[label.format(""), pair(unit["4", k]), pair(unit["8", k]),
             " / ".join(n(cores[c, "compact", k][1]) for c in ("GpuSimtCore<4,2,16>", "GpuSimtCore<8,4,32>"))] for k, label in KERNELS.items()]
    rows.append(["`barrier_neighbour` (2 blocks)", pair(unit["4", "barrier_neighbour"]), pair(unit["8", "barrier_neighbour"]), ""])
    return table(["Kernel", "N 4, W 4, L 2, R 16: warp instructions / cycles", "N 8, W 8, L 4, R 32", "Stage-8 core, W 4 / W 8 (cycles)"], rows)


def memory(records):
    rows = []
    for line in records["GpuSmMemoryTest"]["result"]:
        cells = [c.strip() for c in line.split("|")]
        if len(cells) == 7 and cells[0] != "kernel":
            rows.append([f"`{cells[0]}`", cells[1], *(n(int(c)) if c else "" for c in cells[2:])])
    return table(["Kernel", "Unit", "Cycles", "Memory requests", "Line fills", "L1 hits", "L1 misses"], rows, left=2)


def full_sm(records):
    return {k: r for (_, _, k), r in kernels(records, "GpuFullSmTest").items()}


def requests(run):
    return n(run[2]) + (f" ({n(run[3])})" if run[3] is not None else "")


def whole_sm(records):
    runs = full_sm(records)
    return table(["Kernel", "Launch", "Warp instructions", "Cycles", "Memory requests (line fills)"],
                 [[f"`{k}`", launch, n(runs[k][0]), n(runs[k][1]), requests(runs[k])] for k, launch in (
                     ("histogram256", "2 blocks of 256 threads, 600 bytes in 40 bins"),
                     ("matmul_tiled", "2 × 2 blocks of 16 × 16 threads, 20 × 20 floats"))], left=2)


def large_blocks(records):
    runs = full_sm(records)
    return table(["Kernel", "Warp instructions", "Cycles", "Memory requests (line fills)"],
                 [[f"`{k}`", n(runs[k][0]), n(runs[k][1]), requests(runs[k])] for k in ("saxpy", "if_else", "collatz_steps", "normalize4",
                                                                                     "dense", "conv3x3_relu", "stencil5", "barrier_neighbour", "block_sum")])


def tensor(records):
    runs, rows = kernels(records, "GpuTensorTest"), []
    for unit, contract, kernel in (("GpuSubPartition<2,32,16,32,4>", "gpu.sub-partition.n2.w32.l16.r32.t4", "wmma_gemm"),
                                   ("GpuSm<1,2,32,16,32,4,1>", "gpu.sm.p1.n2.w32.l16.r32.t4.k1", "wmma_gemm"),
                                   ("GpuSm<1,2,32,16,32,4,1>", "gpu.sm.p1.n2.w32.l16.r32.t4.k1", "block_sum")):
        r = runs[unit, "compact", kernel]
        rows.append([f"`{kernel}`", f"`{contract}`", n(r[0]), n(r[1]), requests(r)])
    return table(["Kernel", "Unit", "Warp instructions", "Cycles", "Memory requests (line fills)"], rows, left=2)


def device(records):
    found = {}
    for line in records["GpuDeviceTest"]["result"]:
        if m := re.match(r"GpuDevice (\w+): (\d+) cycles, (\d+) warp .*L2 hits (\d+), misses (\d+), DRAM row hits (\d+), misses (\d+)", line):
            found[m[1]] = [int(x) for x in m.groups()[1:]]
    rows = []
    for kernel, label, launches in (("saxpy", "`saxpy`, 100 floats", "7 blocks of 16 threads"),
                                    ("histogram256", "`histogram256`, 256 bytes", "4 blocks of 16 threads"),
                                    ("block_sum", "`block_sum`, 64 floats", "4 blocks, then 1 block of the 4 partial sums"),
                                    ("stencil5", "`stencil5`, 40 floats", "3 blocks of 16 threads, weights in local memory")):
        cycles, instructions, hits, misses, row_hits, row_misses = found[kernel]
        rows.append([label, launches, n(instructions), n(cycles), f"{n(hits)} / {n(misses)}", f"{n(row_hits)} / {n(row_misses)}"])
    return table(["Program", "Launches", "Warp instructions", "Cycles", "L2 hits / misses", "DRAM row hits / misses"], rows, left=2)


TABLES = {"core": core, "sub-partition": sub_partition, "memory": memory, "whole-sm": whole_sm, "large-blocks": large_blocks,
          "tensor": tensor, "device": device}
