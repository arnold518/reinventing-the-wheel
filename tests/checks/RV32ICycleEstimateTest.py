"""The fast cycle estimate equals the baseline core's own count."""
import json
import subprocess
import sys

ESTIMATE, CIRCUITSIM = sys.argv[1:3]
for program in ("1", "2", "17", "20", "22"):
    estimated = json.loads(subprocess.check_output([ESTIMATE, "--program", program], text=True, timeout=10))
    actual = json.loads(subprocess.check_output(
        [CIRCUITSIM, "measure", "rv32i", "--program", program, "--core", "baseline", "--period", "auto",
         "--allocation-limit-mib", "512"], text=True, timeout=60))
    assert estimated["instructions"] == actual["retired_instructions"] + actual["terminal_attempts"], program
    assert estimated["baseline_cycles_estimate"] == actual["cycles"], program
