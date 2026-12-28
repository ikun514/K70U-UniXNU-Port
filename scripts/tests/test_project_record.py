"""Offline regression tests; fixtures contain no device data."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
from rothko_project.record import load_record, summarize

FIXTURE = """schema_version = 1

[device]
name = "fixture"
soc = "test"
os_profile = "example"
summary = "Example only"

[[area]]
id = "display"
status = "planned"
paths = ["drivers/display/**"]
limits = ["No hardware test."]
next_action = ["Review documentation."]

[[area]]
id = "cpu"
status = "host-verified"
paths = ["drivers/cpu/**"]
limits = ["No multi-core evidence."]
next_action = ["Record a new test."]
evidence = [{kind="host"}, {kind="host"}, {kind="source"}]
"""


class ProjectRecordTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "porting.toml"

    def read(self, data=FIXTURE):
        self.path.write_text(data, encoding="utf-8")
        return load_record(self.path)

    def test_retains_declared_status_and_counts(self):
        r = summarize(self.read())
        self.assertEqual([a["id"] for a in r["areas"]], ["display", "cpu"])
        self.assertEqual(r["areas"][0]["status"], "planned")
        self.assertEqual(r["areas"][1]["evidence_count"], {"source": 1, "host": 2, "device": 0})

    def test_select_area(self):
        r = summarize(self.read(), ["cpu"])
        self.assertEqual([a["id"] for a in r["areas"]], ["cpu"])
        self.assertEqual(r["areas"][0]["next_action"], ["Record a new test."])

    def test_unknown_area(self):
        with self.assertRaisesRegex(ValueError, "Unknown area"):
            summarize(self.read(), ["missing"])

    def test_duplicate_id(self):
        with self.assertRaisesRegex(ValueError, "duplicate"):
            self.read(FIXTURE.replace('id = "cpu"', 'id = "display"'))

    def test_wrong_schema(self):
        with self.assertRaisesRegex(ValueError, "schema"):
            self.read(FIXTURE.replace("schema_version = 1", "schema_version = 2"))

    def test_wrong_status(self):
        with self.assertRaisesRegex(ValueError, "Unknown status"):
            self.read(FIXTURE.replace('status = "planned"', 'status = "done"'))

    def test_wrong_evidence_kind(self):
        with self.assertRaisesRegex(ValueError, "evidence kind"):
            self.read(FIXTURE.replace('kind="host"', 'kind="magic"'))

    def test_cli_json_and_missing_area(self):
        self.read()
        argv = [sys.executable, str(SCRIPTS / "project-status.py"), "--record", str(self.path)]
        ok = subprocess.run(argv + ["--area", "cpu", "--json"], capture_output=True, text=True)
        self.assertEqual(ok.returncode, 0, ok.stderr)
        self.assertEqual(json.loads(ok.stdout)["areas"][0]["id"], "cpu")
        bad = subprocess.run(argv + ["--area", "missing"], capture_output=True, text=True)
        self.assertEqual(bad.returncode, 1)
        self.assertIn("Unknown area", bad.stderr)


if __name__ == "__main__":
    unittest.main()
