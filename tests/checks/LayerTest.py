#!/usr/bin/env python3
"""The code's layers include only what is before them.

core (the simulator, components, reference models) < cases (workloads, drivers,
scenarios, the visualizer session) < tests/cpp. Also: every source file is
named in the layer's list in CMakeLists.txt, so none is silently left out.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
CASES = {"harness", "workloads", "runtime", "cases", "visualizer"}
FRONT = {"bindings", "cli", "wasm", "main.cpp"}   # programs on top of the cases
SUFFIXES = {".hpp", ".cpp", ".tpp", ".inc"}


def layer(path):
    part = path.split("/")[0]
    return 2 if part == "suite" else 1 if part in CASES else 0


def main():
    problems = []
    cmake = (ROOT / "CMakeLists.txt").read_text()
    lists = {name: set(re.search(rf"set\({name}\n(.*?)\n\)", cmake, re.S)[1].split())
             for name in ("CORE_SOURCES", "CASE_SOURCES", "SUITE_SOURCES")}
    for top in ("include", "src"):
        for file in sorted((ROOT / top).rglob("*")):
            if file.suffix not in SUFFIXES or ".generated." in file.name:
                continue
            relative = file.relative_to(ROOT / top).as_posix()
            own = 2 if relative.startswith("cli/") else 1 if relative.split("/")[0] in FRONT else layer(relative)
            for name in re.findall(r'^#include "([^"]+)"', file.read_text(), re.M):
                if name.startswith("tests/") or layer(name) > own:
                    problems.append(f"{top}/{relative} includes {name}")
            if top == "src" and file.suffix == ".cpp" and relative.split("/")[0] not in FRONT:
                wanted = ("CORE_SOURCES", "CASE_SOURCES")[own]
                if f"src/{relative}" not in lists[wanted]:
                    problems.append(f"src/{relative} is not in {wanted}")
    for file in sorted((ROOT / "tests/cpp/suite").glob("*.cpp")):
        if file.relative_to(ROOT).as_posix() not in lists["SUITE_SOURCES"]:
            problems.append(f"{file.relative_to(ROOT)} is not in SUITE_SOURCES")
    if problems:
        sys.exit("\n".join(problems))
    print("Layers are clean: core < cases < tests/cpp")


if __name__ == "__main__":
    main()
