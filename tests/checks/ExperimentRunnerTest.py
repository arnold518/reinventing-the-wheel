"""tools/experiments/run.py on small made-up experiments, and every real definition."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
BUILD = Path(sys.argv.pop(1)).resolve()
sys.path.insert(0, str(ROOT / "tools/experiments"))
import run as runner  # noqa: E402

DEFINITION = {
    "question": "Does the runner keep its promises?", "page": "none",
    "sets": {"words": ["a", "b"]}, "expect": {"ok.value": True}, "drop": ["large"],
    "cases": [{"name": "{word}/{n}", "program": "tool", "args": ["--word", "{word}", "{more}"],
               "for": {"word": "words", "p": [{"n": 1, "more": []}, {"n": 2, "more": ["--x", 5]}]},
               "env": {"LEVEL": "{n}"}, "memory_mb": 1, "seconds": 1}]}
TOOL = """#!/bin/sh
[ -e "$STOP" ] && [ "$2$LEVEL" = b2 ] && { echo '{"ok": {"value": false}}'; exit 0; }
echo "note" >&2
echo "{\\"ok\\": {\\"value\\": true}, \\"cycles\\": $LEVEL, \\"host_seconds\\": $$, \\"large\\": [1, 2], \\"args\\": \\"$*\\"}"
"""


class ExperimentRunnerTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="circuitsim-experiments-")
        self.addCleanup(self.directory.cleanup)
        root = Path(self.directory.name)
        self.stop = root / "stop"
        os.environ["STOP"] = str(self.stop)
        self.saved = runner.EXPERIMENTS, runner.RUNS
        runner.EXPERIMENTS, runner.RUNS = root / "experiments", ROOT / "runs/.test" / root.name
        self.addCleanup(self.restore)
        (runner.EXPERIMENTS / "sample").mkdir(parents=True)
        (runner.EXPERIMENTS / "sample/experiment.json").write_text(json.dumps(DEFINITION))
        (root / "build").mkdir()
        (root / "build/tool").write_text(TOOL)
        (root / "build/tool").chmod(0o755)
        self.build = root / "build"

    def restore(self):
        import shutil
        shutil.rmtree(runner.RUNS, ignore_errors=True)
        runner.EXPERIMENTS, runner.RUNS = self.saved

    def execute(self, directory, only=None, retry=False):
        return runner.execute([directory], 2, 0, only, retry)

    def test_combinations_lists_and_environment(self):
        _, cases = runner.cases_of("sample")
        self.assertEqual([c["name"] for c in cases], ["a/1", "a/2", "b/1", "b/2"])
        self.assertEqual(cases[0]["args"], ["--word", "a"])
        self.assertEqual(cases[3]["args"], ["--word", "b", "--x", "5"])
        self.assertEqual(cases[3]["env"], {"LEVEL": "2"})

    def test_failure_resume_publish_and_compare(self):
        self.stop.touch()
        directory = runner.start("sample", self.build)
        self.assertEqual(self.execute(directory, only="^a/"), 0)
        with self.assertRaises(SystemExit):
            runner.publish("sample")                      # b/* is missing
        self.assertEqual(self.execute(directory), 1)      # b/2 breaks its expectation
        record = runner.record_of(directory, {"name": "b/2"})
        self.assertEqual((record["status"], record["problems"]), ("failed", ["ok.value is False, expected True"]))
        with self.assertRaises(SystemExit):
            runner.publish("sample")
        first = (directory / "cases/a/1/result.json").read_text()
        self.assertEqual(self.execute(directory), 0)      # nothing left: a failed case waits for --retry
        self.stop.unlink()
        self.assertEqual(self.execute(directory, retry=True), 0)
        self.assertEqual((directory / "cases/a/1/result.json").read_text(), first)
        self.assertNotIn("large", json.loads(first)["result"])
        self.assertEqual(runner.publish("sample"), 0)
        self.assertEqual(len(runner.committed("sample")), 4)
        # A second run differs in host time only.
        self.assertEqual(self.execute(runner.start("sample", self.build)), 0)
        self.assertEqual(runner.compare("sample"), 0)

    def test_cases_that_must_agree(self):
        directory = runner.start("sample", self.build)
        self.assertEqual(self.execute(directory), 0)
        records = [runner.record_of(directory, c) for c in runner.cases_of("sample")[1]]
        rule = lambda on: {"agree": [{"across": "n", "on": on}]}
        self.assertEqual(runner.disagreements(rule(["ok.value"]), records), [])
        self.assertEqual(runner.disagreements(rule(["cycles"]), records),
                         ["a: cycles differs across n", "b: cycles differs across n"])

    def test_changed_program_is_refused(self):
        directory = runner.start("sample", self.build)
        (directory / "bin/tool").write_text(TOOL + "# changed\n")
        self.assertEqual(self.execute(directory), 1)
        self.assertIsNone(runner.record_of(directory, {"name": "a/1"}))


class DefinitionsTest(unittest.TestCase):
    def test_every_experiment_is_well_formed(self):
        for name in runner.experiment_names([]):
            with self.subTest(name=name):
                definition, cases = runner.cases_of(name)
                self.assertTrue(cases)
                self.assertTrue((ROOT / definition["page"].split("#")[0]).is_file(), definition["page"])
                for program in {c["program"] for c in cases}:
                    self.assertTrue((BUILD / program).is_file(), program)


if __name__ == "__main__":
    unittest.main()
