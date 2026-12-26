#!/usr/bin/env python3
"""Run experiments and keep their results.

    tools/experiments/run.py list [EXPERIMENT...]        cases of each experiment
    tools/experiments/run.py run EXPERIMENT...           start a new run (or `all`)
    tools/experiments/run.py resume EXPERIMENT...        finish the newest run
    tools/experiments/run.py status [EXPERIMENT...]      what is done, failed, left
    tools/experiments/run.py compare EXPERIMENT...       newest run against the committed results
    tools/experiments/run.py publish EXPERIMENT...       newest run into experiments/ and its pages
    tools/experiments/run.py tables [EXPERIMENT...]      fill the pages again from experiments/

An experiment is experiments/NAME/experiment.json: a question and its cases.
docs/reference/experiments.md describes the format. A run is
runs/NAME/DATE-REVISION/ (not in Git):

    run.json                  revision, changed files, program hashes, host
    bin/                      the programs that were run
    cases/CASE/result.json    one record, written when the case has finished
    cases/CASE/log.txt        its messages, and its whole output if it failed
    cases/CASE/save.bin       where a long case that was stopped continues

Ctrl-C or SIGTERM stops a run: cases that can save do so, the others start
again from their beginning when the run is resumed.

`publish` copies the records into experiments/NAME/results.jsonl, one line per
case, and refuses a run with a missing or failed case, or with cases that
should agree and do not. It then fills the pages: experiments/NAME/tables.py
makes the text between `<!-- results: NAME/TABLE -->` and `<!-- /results -->`.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from cases import combinations, fill, fill_list  # noqa: E402
EXPERIMENTS = ROOT / "experiments"
RUNS = ROOT / "runs"
PAGES = ROOT / "site-docs"
BUILD = Path.home() / "build/reinventing-the-wheel/release"
# Differ between runs of the same program; everything else must repeat.
STOPPED = 75   # exit status of a program that saved and stopped (src/cli/SaveFile.hpp)
HOST_FIELDS = re.compile(r"(host|wall|run|setup|execution|elapsed|cpu|user|system)_?seconds|seconds|max_?rss.*|peak_?rss.*|.*per_host_second|allocation.*", re.I)


# ---- definitions ------------------------------------------------------------

def can_save(rule, fields):
    """`saves`: true, or the field values of the cases that can save."""
    return all(fields.get(k) == v for k, v in rule.items()) if isinstance(rule, dict) else rule


def cases_of(name):
    """Every case of an experiment, with its combinations written out."""
    definition = json.loads((EXPERIMENTS / name / "experiment.json").read_text())
    sets, cases = definition.get("sets", {}), []
    for group in definition["cases"]:
        for chosen in combinations(group.get("for", {}), sets):
            fields = {**group.get("fields", {}), **chosen}
            cases.append({
                "name": fill(group["name"], fields), "program": group["program"], "args": fill_list(group["args"], fields),
                "env": {k: str(fill(v, fields)) for k, v in group.get("env", {}).items()},
                "fields": {k: v for k, v in fields.items() if not isinstance(v, list)},
                "output": group.get("output", "json"),
                "expect": {**definition.get("expect", {}), **group.get("expect", {})},
                "drop": definition.get("drop", []), "saves": can_save(group.get("saves", False), fields), "seconds": group.get("seconds", 60),
                "memory_mb": group.get("memory_mb", 1000)})
    names = [c["name"] for c in cases]
    if len(set(names)) != len(names):
        raise SystemExit(f"{name}: two cases have the same name")
    return definition, cases


def experiment_names(given):
    known = sorted(p.parent.name for p in EXPERIMENTS.glob("*/experiment.json"))
    if not given or given == ["all"]:
        return known
    for name in given:
        if name not in known:
            raise SystemExit(f"no experiment {name}; known: {', '.join(known)}")
    return given


# ---- one run ------------------------------------------------------------------

def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def save(path, text):
    """Never leave a half-written result behind."""
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(text)
    os.replace(temporary, path)


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=True).stdout


def newest(name):
    runs = [p for p in (RUNS / name).glob("*") if (p / "run.json").is_file()]
    return max(runs, key=lambda p: json.loads((p / "run.json").read_text())["started"], default=None)


def start(name, build):
    definition, cases = cases_of(name)
    revision = git("rev-parse", "HEAD").strip()
    changed = [line for line in git("status", "--porcelain").splitlines()]
    base = RUNS / name / f"{time.strftime('%Y-%m-%d')}-{revision[:7]}"
    directory, n = base, 1
    while directory.exists():
        n += 1
        directory = base.with_name(f"{base.name}-{n}")
    (directory / "bin").mkdir(parents=True)
    (directory / "cases").mkdir()
    programs = {}
    for program in sorted({c["program"] for c in cases}):
        copy = directory / "bin" / Path(program).name
        shutil.copy2(build / program, copy)
        programs[program] = digest(copy)
    save(directory / "run.json", json.dumps({
        "experiment": name, "started": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "revision": revision,
        "changed_files": changed, "programs": programs,
        "host": {"system": os.uname().release, "processors": os.cpu_count()},
        "cases": cases}, indent=1) + "\n")
    return directory


def last_json(text):
    """The program's JSON: all it printed, or its last line."""
    try:
        return json.loads(text)
    except ValueError:
        return json.loads(text.strip().splitlines()[-1])


def value_at(result, path):
    for key in path.split("."):
        result = result[int(key)] if isinstance(result, list) else result.get(key) if isinstance(result, dict) else None
    return result


children, stopping = set(), threading.Event()


def stop(*_):
    """Ask every running program to save and stop, and start no more."""
    stopping.set()
    for child in list(children):
        child.terminate()


class Interrupted(Exception):
    pass


def run_case(directory, run, case):
    folder = directory / "cases" / case["name"]
    folder.mkdir(parents=True, exist_ok=True)
    program = directory / "bin" / Path(case["program"]).name
    if digest(program) != run["programs"][case["program"]]:
        raise SystemExit(f"{program} is not the program this run started with")
    saved = folder / "save.bin"
    options = ["--save", str(saved)] if case.get("saves") else []
    started = time.monotonic()
    with open(folder / "log.txt", "a" if saved.is_file() else "w") as log:
        # In its own session: a Ctrl-C reaches it once, through stop().
        done = subprocess.Popen([str(program), *case["args"], *options], cwd=ROOT, stdout=subprocess.PIPE, stderr=log,
                                text=True, errors="replace", env={**os.environ, **case["env"]}, start_new_session=True)
        children.add(done)
        if stopping.is_set():
            done.terminate()
        output = done.communicate()[0]
        children.discard(done)
    seconds = time.monotonic() - started
    if done.returncode == STOPPED or (stopping.is_set() and done.returncode < 0):
        raise Interrupted
    # A program that was killed can still continue; one that ended is done.
    if done.returncode >= 0:
        saved.unlink(missing_ok=True)
    problems, result = [], None
    if done.returncode:
        problems.append(f"exit code {done.returncode}")
    try:
        result = {"text": str.splitlines, "json": last_json,
                  "json-lines": lambda text: [json.loads(line) for line in text.splitlines()]}[case["output"]](output)
    except (ValueError, IndexError):
        problems.append("the program printed no JSON")
    if problems or case["output"] == "text":
        with open(folder / "log.txt", "a") as log:
            log.write(output)
    if isinstance(result, dict):
        for path, wanted in case["expect"].items():
            if value_at(result, path) != wanted:
                problems.append(f"{path} is {value_at(result, path)}, expected {wanted}")
        result = {k: v for k, v in result.items() if k not in case["drop"]}
    record = {"schema": 1, "experiment": run["experiment"], "case": case["name"], "fields": case["fields"],
              "program": case["program"], "args": case["args"], "env": case["env"],
              "status": "failed" if problems else "passed", "problems": problems, "result": result,
              "revision": run["revision"], "program_sha256": run["programs"][case["program"]],
              "date": time.strftime("%Y-%m-%d"), "wall_seconds": round(seconds, 1)}
    save(folder / "result.json", json.dumps(record) + "\n")
    return record


def record_of(directory, case):
    path = directory / "cases" / case["name"] / "result.json"
    return json.loads(path.read_text()) if path.is_file() else None


def available_mb():
    for line in open("/proc/meminfo"):
        if line.startswith("MemAvailable:"):
            return int(line.split()[1]) // 1024
    return 0


def execute(directories, jobs, reserve_mb, only, retry):
    """Run what is left in these runs, longest first, within `jobs` and memory."""
    waiting = []
    for directory in directories:
        run = json.loads((directory / "run.json").read_text())
        for case in run["cases"]:
            record = record_of(directory, case)
            if (record is None or (retry and record["status"] == "failed")) and (not only or re.search(only, case["name"])):
                waiting.append((directory, run, case))
    waiting.sort(key=lambda w: -w[2]["seconds"])
    total, finished, failed, interrupted = len(waiting), 0, [], []
    running, lock = {}, threading.Condition()

    def worker(directory, run, case):
        nonlocal finished
        key = (run["experiment"], case["name"])
        try:
            record = run_case(directory, run, case)
            note = "" if record["status"] == "passed" else " FAILED: " + "; ".join(record["problems"])
            seconds = record["wall_seconds"]
        except Interrupted:
            with lock:
                interrupted.append(case["name"])
                del running[key]
                lock.notify()
            return
        except (Exception, SystemExit) as error:
            note, seconds = f" FAILED: {error}", 0
        with lock:
            finished += 1
            if note:
                failed.append("/".join(key))
            print(f"{time.strftime('%F %T')} [{finished}/{total}] {'/'.join(key)}: {seconds:,.0f} s{note}", flush=True)
            del running[key]
            lock.notify()

    with lock:
        while waiting or running:
            if stopping.is_set():
                waiting.clear()
                lock.wait(timeout=1)
                continue
            # Memory that running cases may still claim is not free.
            free = available_mb() - reserve_mb
            chosen = next((w for w in waiting if len(running) < jobs
                           and (w[2]["memory_mb"] <= free - sum(running.values()) // 2 or not running)), None)
            if chosen is None:
                lock.wait(timeout=10)
                continue
            waiting.remove(chosen)
            running[(chosen[1]["experiment"], chosen[2]["name"])] = chosen[2]["memory_mb"]
            threading.Thread(target=worker, args=chosen).start()
    if stopping.is_set():
        print(f"stopped: {finished} of {total} cases finished, {len(interrupted)} stopped halfway; continue with resume")
        return STOPPED
    print(f"{total - len(failed)} of {total} cases passed; failed: {failed}")
    return 1 if failed else 0


# ---- results ------------------------------------------------------------------

def without_host_fields(value):
    if isinstance(value, dict):
        return {k: without_host_fields(v) for k, v in value.items() if not HOST_FIELDS.fullmatch(k)}
    return [without_host_fields(v) for v in value] if isinstance(value, list) else value


def committed(name):
    path = EXPERIMENTS / name / "results.jsonl"
    return {r["case"]: r for r in map(json.loads, path.read_text().splitlines())} if path.is_file() else {}


def compare(name):
    directory, old = newest(name), committed(name)
    if directory is None or not old:
        print(f"{name}: nothing to compare")
        return 1
    new = {c["name"]: record_of(directory, c) for c in json.loads((directory / "run.json").read_text())["cases"]}
    different = 0
    for case in sorted(old.keys() | new.keys()):
        a, b = old.get(case), new.get(case)
        if a is None or b is None:
            print(f"{name}/{case}: only in the {'new run' if a is None else 'committed results'}")
        elif without_host_fields(a["result"]) != without_host_fields(b["result"]):
            changes = [k for k in (a["result"] if isinstance(a["result"], dict) else {})
                       if isinstance(b["result"], dict) and not HOST_FIELDS.fullmatch(k) and a["result"][k] != b["result"].get(k)]
            print(f"{name}/{case}: differs in {changes or 'its output'}")
        else:
            continue
        different += 1
    print(f"{name}: {len(new)} cases, {different} different")
    return 1 if different else 0


def disagreements(definition, records):
    """Cases that differ only in `across` must report the same `on` values."""
    problems = []
    for rule in definition.get("agree", []):
        groups = {}
        for r in records:
            if r and r["status"] == "passed" and rule["across"] in r["fields"]:
                value = str(r["fields"][rule["across"]])
                rest = "/".join(part for part in r["case"].split("/") if part != value)
                groups.setdefault(rest, []).append(r)
        for rest, members in groups.items():
            problems += [f"{rest}: {path} differs across {rule['across']}" for path in rule["on"]
                         if any(value_at(r["result"], path) != value_at(members[0]["result"], path) for r in members)]
    return problems


def publish(name):
    directory = newest(name)
    if directory is None:
        raise SystemExit(f"{name}: no run")
    run = json.loads((directory / "run.json").read_text())
    records = [record_of(directory, c) for c in run["cases"]]
    bad = [c["name"] for c, r in zip(run["cases"], records) if r is None or r["status"] != "passed"]
    if bad:
        raise SystemExit(f"{name}: {len(bad)} cases missing or failed: {bad[:10]}")
    module = tables_of(name)
    unequal = disagreements(cases_of(name)[0], records)
    if hasattr(module, "check"):
        unequal += module.check({r["case"]: r for r in records})
    if unequal:
        raise SystemExit(f"{name}: {len(unequal)} disagreements: {unequal[:10]}")
    save(EXPERIMENTS / name / "results.jsonl", "".join(json.dumps(r) + "\n" for r in records))
    print(f"{name}: {len(records)} records from {directory}")
    return tables(name)


# ---- tables -------------------------------------------------------------------

MARKED = re.compile(r"(<!-- results: ([^/\s]+)/([\w-]+) -->\n)(.*?)(<!-- /results -->)", re.S)


def tables_of(name):
    """experiments/NAME/tables.py: TABLES = {table: function(records by case)}, and
    optionally check(records) for what a single case cannot check."""
    path = EXPERIMENTS / name / "tables.py"
    if not path.is_file():
        return None
    sys.path.insert(0, str(ROOT / "experiments"))
    try:
        spec = importlib.util.spec_from_file_location(f"tables_{re.sub(r'[^0-9a-z]', '_', name)}", path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
    finally:
        sys.path.pop(0)
    return module


def tables(name, write=True):
    """Fill this experiment's marked tables from its committed results; 1 if a page was stale."""
    module, records = tables_of(name), committed(name)
    if module is None or not records:
        print(f"{name}: no {'tables.py' if module is None else 'committed results'}")
        return 0
    left, stale = set(module.TABLES), []
    for page in sorted(PAGES.rglob("*.md")):
        text = page.read_text()

        def fill(match):
            if match[2] != name:
                return match[0]
            left.discard(match[3])
            return match[1] + module.TABLES[match[3]](records).rstrip() + "\n" + match[5]
        new = MARKED.sub(fill, text)
        if new != text:
            stale.append(str(page.relative_to(PAGES)))
            if write:
                save(page, new)
    if left:
        raise SystemExit(f"{name}: no page has a marker for {sorted(left)}")
    print(f"{name}: tables {'changed' if stale else 'up to date'} {' '.join(stale)}".rstrip())
    return 0 if write else int(bool(stale))


def status(name):
    directory = newest(name)
    if directory is None:
        print(f"{name}: no run; {len(committed(name))} committed results")
        return
    records = [(c["name"], record_of(directory, c)) for c in json.loads((directory / "run.json").read_text())["cases"]]
    failed = [n for n, r in records if r and r["status"] == "failed"]
    left = [n for n, r in records if r is None]
    unequal = disagreements(cases_of(name)[0], [r for _, r in records])
    print(f"{name} ({directory.name}): {len(records) - len(failed) - len(left)} passed, {len(failed)} failed, {len(left)} left"
          + (f"; failed: {failed[:10]}" if failed else "") + (f"; left: {left[:10]}" if left else "")
          + (f"; {len(unequal)} disagreements: {unequal[:10]}" if unequal else ""))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("list", "run", "resume", "status", "compare", "publish", "tables"))
    parser.add_argument("experiments", nargs="*")
    parser.add_argument("--build", type=Path, default=BUILD, help="run: where the programs are")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    parser.add_argument("--reserve-mb", type=int, default=6000, help="memory to leave free")
    parser.add_argument("--only", help="run, resume: regular expression on case names")
    parser.add_argument("--retry", action="store_true", help="resume: run failed cases again")
    args = parser.parse_args()
    if args.command in ("run", "resume", "publish") and not args.experiments:
        parser.error(f"{args.command} needs experiments, or `all`")
    names = experiment_names(args.experiments)
    if args.command == "list":
        for name in names:
            definition, cases = cases_of(name)
            print(f"{name}: {definition['question']} ({len(cases)} cases, {definition['page']})")
            if args.experiments:
                print("\n".join(f"  {c['name']}: {c['program']} {' '.join(c['args'])}" for c in cases))
        return 0
    if args.command in ("run", "resume"):
        directories = [start(n, args.build) if args.command == "run" else newest(n) for n in names]
        if None in directories:
            raise SystemExit(f"{names[directories.index(None)]}: no run to resume")
        signal.signal(signal.SIGTERM, stop)
        signal.signal(signal.SIGINT, stop)
        return execute(directories, args.jobs, args.reserve_mb, args.only, args.retry)
    if args.command == "status":
        for name in names:
            status(name)
        return 0
    return max([{"compare": compare, "publish": publish, "tables": tables}[args.command](n) for n in names], default=0)


if __name__ == "__main__":
    raise SystemExit(main())
