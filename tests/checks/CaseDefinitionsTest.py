"""Every definition in cases/*.json is built, offered and listed as it says."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import cases  # noqa: E402

import circuit_backend  # noqa: E402

defined = {c["name"]: c for c in cases.load()}

# The check program builds every defined case (an undefined factory throws).
listed = subprocess.run([sys.argv[1], "--list"], check=True, capture_output=True, text=True).stdout.split()
assert set(listed) == set(defined), f"no factory for: {sorted(set(defined) - set(listed))}"

# The visualizer's module, which does not link the suite, offers the visible ones.
offered = {d["name"] for d in circuit_backend.get_registered_test_descriptors() if d["visualizable"]}
visible = {n for n, c in defined.items() if c["visible"]}
assert offered == visible, sorted(offered ^ visible)

# The menu file is the generated one.
assert cases.MENU.read_text() == cases.menu(cases.load()), "run tools/cases.py menu"
print(f"{len(defined)} cases, {len(visible)} in the visualizer")
