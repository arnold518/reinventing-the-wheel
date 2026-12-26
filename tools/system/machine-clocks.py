#!/usr/bin/env python3
"""Certify the chapter-5 machines' clocks and write the § 5.7 clock table data.

    machine-clocks.py [--build DIR]

Runs tests/ComputerSystemTimingTest in the `unit` and `embedded` timing
profiles (one at a time, each in a 3 GB memory-capped user scope) and writes
site-docs/assets/system/results/clock.json: per machine and memory, the safe
period in each profile and the limiting path, or that the analysis cannot
certify the configuration (a state-dependent combinational cycle; see the
test). Then run tools/system/results-tables.py.
"""
import argparse, json, os, pathlib, subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / 'site-docs/assets/system/results/clock.json'


def run(build, profile):
    env = dict(os.environ, CIRCUITSIM_TIMING_PROFILE=profile, XDG_RUNTIME_DIR=f'/run/user/{os.getuid()}')
    command = ['systemd-run', '--user', '--scope', '-q', '-p', 'MemoryMax=3000M', '-p', 'MemorySwapMax=0',
               str(ROOT / build / 'tests' / 'ComputerSystemTimingTest')]
    done = subprocess.run(command, capture_output=True, text=True, env=env)
    if done.returncode != 0:
        raise SystemExit(f'ComputerSystemTimingTest failed in {profile}:\n{done.stderr[-2000:]}')
    rows, last = [], None
    for line in done.stdout.splitlines():
        if line.startswith('limiting: '):
            # "DUT.MEMORY.RAM.input.REQ_WRITE_MASK: full-cycle setup" -> "MEMORY.RAM input REQ_WRITE_MASK"
            limit = line[len('limiting: '):].split(': ')[0]
            limit = limit.removeprefix('DUT.').replace('.input.', ' input ').replace('.output.', ' output ')
            last['limit'] = limit
        elif line.startswith('not certified'):
            last['certified'] = False
        else:
            machine, memory, status, period, *_ = line.split('\t')
            last = {'machine': machine, 'memory': memory, 'status': status, 'period': int(period), 'certified': status == 'safe-under-contracts'}
            rows.append(last)
    return rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', default=pathlib.Path.home() / 'build/reinventing-the-wheel/release')
    a = parser.parse_args()
    unit, embedded = run(a.build, 'unit'), run(a.build, 'embedded')
    result = []
    for u, e in zip(unit, embedded):
        assert (u['machine'], u['memory']) == (e['machine'], e['memory'])
        row = {'machine': u['machine'], 'memory': u['memory'], 'certified': u['certified'] and e['certified']}
        if row['certified']:
            row.update({'unit': u['period'], 'embedded_ps': e['period'], 'limit_unit': u['limit'], 'limit_embedded': e['limit']})
        result.append(row)
    OUT.write_text(json.dumps(result, indent=1) + '\n')
    print(f'{len(result)} machines written to {OUT.relative_to(ROOT)}')


if __name__ == '__main__':
    main()
