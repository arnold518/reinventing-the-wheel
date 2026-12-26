#!/usr/bin/env python3
"""Record what every registry entry does, and compare two recordings.

    tools/case-baseline.py record OUTPUT.json [--build DIR] [--jobs N] [--only REGEX]
    tools/case-baseline.py compare BEFORE.json AFTER.json

`record` runs tests/cpp/CaseBaseline.cpp once per entry, each in its own
process, and keeps finished entries in OUTPUT.json when it is run again with
the same program. `compare` lists every entry that is missing or different.
The committed recording is tests/fixtures/case-baseline.json.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed

DEFAULT_BUILD = Path.home() / "build/reinventing-the-wheel/release"
# Host times that some entries print; everything else they print must repeat.
HOST_TIME = re.compile(r"\d+(?:\.\d+)?(?:e[-+]?\d+)?(?=\s*(?:execution )?(?:s|ms|us|ns|seconds)\b)")


def save(path, value):
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(json.dumps(value, indent=1, sort_keys=True) + "\n")
    os.replace(temporary, path)


def available_mb():
    for line in open("/proc/meminfo"):
        if line.startswith("MemAvailable:"):
            return int(line.split()[1]) // 1024
    return 0


def record_one(program, name, timeout, reserve):
    while available_mb() < reserve:
        time.sleep(5)
    with tempfile.TemporaryDirectory() as directory:
        result = Path(directory) / "result.json"
        started = time.monotonic()
        try:
            done = subprocess.run([str(program), name, str(result)], stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, errors="replace", timeout=timeout)
        except subprocess.TimeoutExpired:
            return None, f"no result after {timeout} s"
        seconds = time.monotonic() - started
        if not result.exists():
            return None, f"exit {done.returncode}: {done.stdout[-300:]}"
        entry = json.loads(result.read_text())
    entry["printed"] = hashlib.sha256(HOST_TIME.sub("#", done.stdout).encode()).hexdigest()[:16]
    return entry, f"{seconds:.0f} s"


def record(args):
    program = args.build / "tests/CaseBaseline"
    names = subprocess.run([str(args.build / "tests/SimulationTestRunner"), "--list"], check=True,
                           capture_output=True, text=True).stdout.split()
    if args.only:
        names = [n for n in names if re.search(args.only, n)]
    digest = hashlib.sha256(program.read_bytes()).hexdigest()
    data = {"program_sha256": digest, "entries": {}}
    if args.output.exists():
        old = json.loads(args.output.read_text())
        if old["program_sha256"] != digest:
            sys.exit(f"{args.output} was recorded with another program; choose a new file")
        data = old
    todo = [n for n in names if n not in data["entries"]]
    lock, failed = threading.Lock(), []
    with ThreadPoolExecutor(args.jobs) as pool:
        runs = {pool.submit(record_one, program, n, args.timeout, args.reserve_mb): n for n in todo}
        for count, run in enumerate(as_completed(runs), 1):
            name, (entry, note) = runs[run], run.result()
            print(f"[{count}/{len(todo)}] {name}: {note}", flush=True)
            if entry is None:
                failed.append(name)
                continue
            with lock:
                data["entries"][name] = entry
                save(args.output, data)
    print(f"{len(data['entries'])} of {len(names)} entries recorded; without a result: {sorted(failed)}")
    return 1 if failed else 0


def compare(args):
    before, after = (json.loads(p.read_text())["entries"] for p in (args.before, args.after))
    problems = 0
    for name in sorted(before.keys() | after.keys()):
        if name not in before or name not in after:
            print(f"{name}: only in the {'second' if name not in before else 'first'} recording")
            problems += 1
        elif before[name] != after[name]:
            keys = before[name].keys() | after[name].keys()
            print(f"{name}: differs in " + ", ".join(
                f"{k} ({before[name].get(k)} -> {after[name].get(k)})" for k in sorted(keys)
                if before[name].get(k) != after[name].get(k)))
            problems += 1
    print(f"{len(before)} and {len(after)} entries, {problems} differences")
    return 1 if problems else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    r = commands.add_parser("record")
    r.add_argument("output", type=Path)
    r.add_argument("--build", type=Path, default=DEFAULT_BUILD)
    r.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    r.add_argument("--only", help="regular expression on entry names")
    r.add_argument("--timeout", type=int, default=7200, help="seconds per entry")
    r.add_argument("--reserve-mb", type=int, default=8000, help="start an entry only with this much memory free")
    r.set_defaults(action=record)
    c = commands.add_parser("compare")
    c.add_argument("before", type=Path)
    c.add_argument("after", type=Path)
    c.set_defaults(action=compare)
    args = parser.parse_args()
    return args.action(args)


if __name__ == "__main__":
    raise SystemExit(main())
