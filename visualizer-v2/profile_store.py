"""Persistent visualizer fidelity choices.

The file stores only exact-path overrides. Circuit topology is derived by C++
from the resulting recursive BuildProfile and is never duplicated here.
"""

from __future__ import annotations

import json
import os
from functools import lru_cache
from pathlib import Path
import re
import tempfile
import threading
from typing import Any


PROFILE_SCHEMA_VERSION = 1
_PATH_PATTERN = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.\-\[\]]*$")
_FIDELITIES = {"structural", "behavioral"}
# Every scenario opens in one of these (its catalog `fidelity`); there is no
# separate scenario-defined profile in the visualizer.
FIDELITY_PRESETS = ('gate', 'logic', 'visual', 'block', 'compact')


def normalize_fidelity(value):
    if value not in FIDELITY_PRESETS:
        raise ValueError(f"Unknown fidelity profile {value!r}")
    return value


def profile_storage_key(scenario, preset):
    return f'{scenario}::{normalize_fidelity(preset)}'
_COMPONENT_PATH_PREFIX_MIGRATIONS = {
    "RV32I_SINGLE_CYCLE_SYSTEM_ROOT": "RV32I_PROGRAM_ROOT",
    "RV32I_FIVE_STAGE_PROGRAM_ROOT": "RV32I_PROGRAM_ROOT",
}
_ROOT_FIDELITY_MIGRATIONS = {
    old_root: f"{new_root}.CORE"
    for old_root, new_root
    in _COMPONENT_PATH_PREFIX_MIGRATIONS.items()
}


def validate_overrides(value: Any) -> dict[str, str]:
    if not isinstance(value, dict):
        raise ValueError("exactOverrides must be an object")
    result: dict[str, str] = {}
    for raw_path, raw_fidelity in value.items():
        if not isinstance(raw_path, str) or not _PATH_PATTERN.fullmatch(raw_path):
            raise ValueError(f"Invalid component path {raw_path!r}")
        if raw_fidelity not in _FIDELITIES:
            raise ValueError(
                f"Fidelity for '{raw_path}' must be structural or behavioral"
            )
        result[raw_path] = str(raw_fidelity)
    return dict(sorted(result.items()))


@lru_cache(maxsize=1)
def _scenario_roots() -> dict[str, str]:
    catalog = json.loads((Path(__file__).parent / "static/scenarios.json").read_text())
    return {
        alias: entry["root"]
        for test, entry in catalog["components"].items() if "root" in entry
        for alias in [test, *catalog["aliases"].get(test, [])]
    }


def migrate_component_paths(overrides: dict[str, str], scenario: str | None = None) -> dict[str, str]:
    """Translate saved paths from superseded visual testbench roots.

    Profiles describe selectable implementation nodes, not the testbench
    container itself.  Both RV32I program families now share one fixed root,
    so old CORE subtree choices remain meaningful after a prefix rewrite.
    Canonical paths win if a file happens to contain both forms.
    """
    root_name = _scenario_roots().get(scenario.split('::')[0]) if scenario else None
    migrated: dict[str, str] = {}
    for path, fidelity in overrides.items():
        if path in _ROOT_FIDELITY_MIGRATIONS:
            migrated.setdefault(
                _ROOT_FIDELITY_MIGRATIONS[path], fidelity
            )
            continue
        for old_prefix, new_prefix in _COMPONENT_PATH_PREFIX_MIGRATIONS.items():
            if path.startswith(f"{old_prefix}."):
                migrated.setdefault(
                    f"{new_prefix}{path[len(old_prefix):]}",
                    fidelity,
                )
                break
        else:
            migrated[path] = fidelity
    for path, fidelity in overrides.items():
        if any(
            path == new_prefix or path.startswith(f"{new_prefix}.")
            for new_prefix in _COMPONENT_PATH_PREFIX_MIGRATIONS.values()
        ):
            migrated[path] = fidelity
    def ff_path(path):
        match = re.search(r"(^|\.)(REGISTER_FILE|REGISTER_FILE_W32_N32_ROOT)\.X([1-9]|[12][0-9]|3[01])(?=\.|$)", path)
        if not match:
            return path
        tail = path[match.end():]
        tail = re.sub(r"^\.BIT_(\d+)(?=\.|$)", r".CELL_\1", tail)
        tail = re.sub(r"^\.D_SPLIT(?=\.|$)", ".DATA", tail)
        tail = re.sub(r"^\.Q_JOIN(?=\.|$)", ".OUTPUT", tail)
        return path[:match.start()] + match[1] + match[2] + ".STORAGE.WORD_" + str(int(match[3])-1) + tail

    def stage_path(path):
        moves = {
            "CONTROL_FLOW.PC_IMM_ADD": "EXECUTE.BRANCH_TARGET_ADD",
            "CONTROL_FLOW.RS1_IMM_ADD": "EXECUTE.ALU.ARITHMETIC",
            "CONTROL_FLOW.JALR_MASK": "EXECUTE.JALR_MASK",
            "CONTROL_FLOW": "FETCH", "DECODE_CONTROL": "DECODE.CONTROL",
            "REGISTER_FILE": "DECODE.REGISTER_FILE", "ALU_A_MUX": "EXECUTE.OPERAND_A",
            "ALU_B_MUX": "EXECUTE.OPERAND_B", "ALU": "EXECUTE.ALU",
            "WRITEBACK_MUX": "WRITEBACK.RESULT_SELECT", "FETCH_REQUEST": "FETCH.REQUEST",
            "DATA_REQUEST": "MEMORY.REQUEST", "LOAD_STORE": "MEMORY.LANES",
        }
        match = re.match(r"^(.*\.CORE\.|RV32I_SINGLE_CYCLE_CORE_ROOT\.)(.*)$", path)
        if match:
            for old, new in moves.items():
                if match[2] == old or match[2].startswith(old + "."):
                    return match[1] + new + match[2][len(old):]
        return path

    def device_path(path):
        parts = path.split('.')
        if not re.match(r'^(CLOCKED_COUNTER|SYNCHRONOUS_FIFO|DEVICE_REGISTER_PORT|BUS_ERROR_TARGET|'
                        r'ADDRESS_ROUTER|INSTRUCTION_ACCESS_GUARD|CONSOLE_DEVICE|TIMER_DEVICE|'
                        r'BUTTON_DEVICE|FRAMEBUFFER_DISPLAY|RV32IM_DEVICE_SYSTEM).*_ROOT$', parts[0]):
            return path
        for index, name in enumerate(parts[:-1]):
            child = parts[index+1]
            move = None
            if name == 'PORT' or (index == 0 and name.startswith('DEVICE_REGISTER_PORT')):
                if child in {'OP','ADDRESS','DATA','MASK','CHECKED_STATUS'}: move = ['REQUEST',child]
                elif child in {'PENDING','EXECUTED'}: move = ['CONTROL',child]
            elif name in {'TX_FIFO','EVENTS'} or (index == 0 and name.startswith('SYNCHRONOUS_FIFO')):
                if child in {'HEAD','TAIL'}: move = ['POINTERS',child]
                elif child in {'COUNT_STATE','OVERFLOW_STATE'}: move = ['CONTROL',child]
                elif re.fullmatch(r'SLOT_\d+',child): move = ['STORAGE',child]
            elif name == 'COUNTER' or (index == 0 and name.startswith('CLOCKED_COUNTER')):
                if child == 'DIVIDER': move = ['TICK_CONTROL','PHASE']
            elif name in {'DATA_ROUTER','FETCH_GUARD'} or (index == 0 and name.startswith(('ADDRESS_ROUTER','INSTRUCTION_ACCESS_GUARD'))):
                if child in {'BUSY','SENT'}: move = ['CONTROL',child]
                elif child == 'STATUS' or child.startswith(('HELD_','OWNER_')): move = ['REQUEST',child]
            elif name == 'DISPLAY' or (index == 0 and name.startswith('FRAMEBUFFER_DISPLAY')):
                if child == 'FRAME_COUNTER': move = ['FRAME_CONTROL',child]
            if move:
                return '.'.join(parts[:index+1]+move+parts[index+2:])
        return path

    def current_path(path):
        if root_name and (path == "DUT" or path.startswith("DUT.")):
            path = root_name + path[3:]
        match = re.match(r"^((?:MULTIPLIER_W\d+_ROOT|DIVIDER_W\d+_ROOT|.*\.(?:MULTIPLY|DIVIDE)))\."
                         r"(BUSY_STATE|DONE_STATE|ITERATION|MULTIPLICAND|ORIGINAL_MULTIPLIER|NEGATIVE_A|NEGATIVE_B|"
                         r"DIVISOR|QUOTIENT_NEGATIVE|REMAINDER_NEGATIVE|LOW_OR_QUOTIENT|HIGH_OR_REMAINDER|STEP)(?=\.|$)", path)
        if match:
            child = match[2]
            group = ("CONTROL" if child in {"BUSY_STATE", "DONE_STATE", "ITERATION"} else
                     "DATAPATH" if child in {"LOW_OR_QUOTIENT", "HIGH_OR_REMAINDER", "STEP"} else "OPERANDS")
            path = match[1] + "." + group + "." + path[len(match[1]) + 1:]
        path = device_path(stage_path(ff_path(path)))
        # The former Register32/MemoryPayloadRegister wrapper is now a direct
        # Register<32>. Limit migration to known register roots; other STORAGE
        # branches (notably register files) have a different hierarchy.
        path = re.sub(r"^(REGISTER32_ROOT|RV32I[^.]*\.(?:[A-Za-z0-9_]+\.)*[A-Za-z0-9_]+_STATE)\.STORAGE$",
                      r"\1", path)
        def register_child(match):
            old = match[2]
            child = ("BIT_" + match[3] if match[3] is not None else
                     {"DATA": "INPUT_BITS", "OUTPUT": "OUTPUT_BITS", "D_SPLIT": "INPUT_BITS", "Q_JOIN": "OUTPUT_BITS"}[old])
            return match[1] + "." + child
        path = re.sub(r"^(REGISTER32_ROOT|RV32I[^.]*\.(?:[A-Za-z0-9_]+\.)*[A-Za-z0-9_]+_STATE)\."
                      r"(?:STORAGE\.)?(CELL_([0-9]|[12][0-9]|3[01])|DATA|OUTPUT|D_SPLIT|Q_JOIN)(?=\.|$)",
                      register_child, path)
        def file_word_child(match):
            child = "BIT_" + match[5] if match[5] is not None else {"DATA": "INPUT_BITS", "OUTPUT": "OUTPUT_BITS"}[match[4]]
            return match[1] + match[2] + ".STORAGE.WORD_" + match[3] + "." + child
        return re.sub(r"(^|\.)(REGISTER_FILE|REGISTER_FILE_W32_N32_ROOT)\.STORAGE\.WORD_(\d+)\."
                      r"(CELL_(\d+)|DATA|OUTPUT)(?=\.|$)", file_word_child, path)

    result = {current_path(path): fidelity for path, fidelity in migrated.items()}
    # Explicit choices already using the new hierarchy take precedence.
    result.update({path: fidelity for path, fidelity in migrated.items() if current_path(path) == path})
    return dict(sorted(result.items()))


class ProfileStore:
    def __init__(self, path: Path, default_fidelity=None):
        self.path = path
        self.lock = threading.RLock()
        self.data = self._load()
        # Profiles saved before every scenario had a named fidelity profile
        # are keyed by the scenario alone: they belong to its default profile.
        if default_fidelity:
            scenarios = self.data["scenarios"]
            for key in [k for k in scenarios if "::" not in k]:
                try:
                    target = profile_storage_key(key, default_fidelity(key))
                except (KeyError, ValueError):
                    continue
                entry = scenarios.pop(key)
                scenarios.setdefault(target, entry)

    def _empty(self) -> dict[str, Any]:
        return {
            "schema_version": PROFILE_SCHEMA_VERSION,
            "scenarios": {},
        }

    def _load(self) -> dict[str, Any]:
        if not self.path.exists():
            return self._empty()
        with self.path.open("r", encoding="utf-8") as handle:
            value = json.load(handle)
        if not isinstance(value, dict):
            raise ValueError("profiles.json must contain an object")
        version = value.get("schema_version")
        if version != PROFILE_SCHEMA_VERSION:
            raise ValueError(
                f"Unsupported profiles.json schema {version!r}; "
                f"expected {PROFILE_SCHEMA_VERSION}"
            )
        scenarios = value.get("scenarios")
        if not isinstance(scenarios, dict):
            raise ValueError("profiles.json scenarios must be an object")
        normalized = self._empty()
        for scenario, entry in scenarios.items():
            if not isinstance(scenario, str) or not isinstance(entry, dict):
                raise ValueError("profiles.json contains an invalid scenario entry")
            revision = entry.get("revision", 0)
            if not isinstance(revision, int) or revision < 0:
                raise ValueError(f"Invalid profile revision for '{scenario}'")
            normalized["scenarios"][scenario] = {
                "revision": revision,
                "exact_overrides": migrate_component_paths(
                    validate_overrides(entry.get("exact_overrides", {})), scenario
                ),
            }
        return normalized

    def get(self, scenario: str) -> tuple[int, dict[str, str]]:
        with self.lock:
            entry = self.data["scenarios"].get(scenario)
            if entry is None:
                return 0, {}
            return int(entry["revision"]), dict(entry["exact_overrides"])

    def replace(
        self,
        scenario: str,
        expected_revision: int,
        overrides: dict[str, str],
    ) -> int:
        normalized = validate_overrides(overrides)
        with self.lock:
            current_revision, _ = self.get(scenario)
            if expected_revision != current_revision:
                raise ValueError(
                    f"Profile changed since it was loaded "
                    f"(expected revision {expected_revision}, "
                    f"current revision {current_revision})"
                )
            next_revision = current_revision + 1
            self.data["scenarios"][scenario] = {
                "revision": next_revision,
                "exact_overrides": normalized,
            }
            self._save_locked()
            return next_revision

    def _save_locked(self) -> None:
        self.path.parent.mkdir(parents=True, exist_ok=True)
        handle = tempfile.NamedTemporaryFile(
            "w",
            encoding="utf-8",
            dir=self.path.parent,
            prefix=f".{self.path.name}.",
            suffix=".tmp",
            delete=False,
        )
        temporary_path = Path(handle.name)
        try:
            with handle:
                json.dump(self.data, handle, indent=2, sort_keys=True)
                handle.write("\n")
                handle.flush()
                os.fsync(handle.fileno())
            os.replace(temporary_path, self.path)
        finally:
            if temporary_path.exists():
                temporary_path.unlink()
