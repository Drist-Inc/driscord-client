import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import check_alloc_budget as gate


class AllocationBudget(unittest.TestCase):
    def setUp(self):
        self.row = dict(suite="video", name="decode.frame 720p", allocs=6.5, bytes=100)
        self.key = "video.decode.frame 720p"
        self.limits = dict(max_allocs=6.5, max_bytes=100)
        self.budgets = {self.key: self.limits}
        capture = patch("sys.stdout", new_callable=io.StringIO)
        self.output = capture.start()
        self.addCleanup(capture.stop)

    def test_equal_limits_pass_and_timing_is_ignored(self):
        report = {"metrics": [dict(self.row, median_us=1e9), dict(self.row, suite="other", bytes=999)]}
        self.assertTrue(gate.check(report, self.budgets, True))
        table = self.output.getvalue()
        self.assertIn(self.key, table)
        self.assertIn("PASS", table)
        self.assertNotIn("other", table)
        self.assertRegex(table, r"6\.5\s*/\s*6\.5")
        self.assertRegex(table, r"100\s*/\s*100")

    def test_all_violations_reported_without_rounding(self):
        self.budgets["other.decode.frame 720p"] = self.limits
        rows = [dict(self.row, allocs=6.51), dict(self.row, suite="other", bytes=101)]
        self.assertFalse(gate.check({"metrics": rows}, self.budgets, False))
        self.assertEqual(self.output.getvalue().count("FAIL"), 2)
        self.assertIn("6.51", self.output.getvalue())
        self.assertIn("101", self.output.getvalue())

    def test_missing_metrics_are_optional_unless_required(self):
        report = {"metrics": [dict(self.row, suite="video.decode", name="frame 720p")]}
        self.assertTrue(gate.check(report, self.budgets, False))
        self.assertIn("SKIP", self.output.getvalue())
        self.assertFalse(gate.check(report, self.budgets, True))
        self.assertIn("MISSING", self.output.getvalue())

    def test_present_metrics_must_cover_all_reported_runs(self):
        for require_all in (False, True):
            for counts in ({}, {"runs": 0}, {"runs": 2}):
                with self.subTest(counts=counts, require_all=require_all):
                    report = {"runs": 3, "metrics": [dict(self.row, **counts)]}
                    self.assertFalse(gate.check(report, self.budgets, require_all))
        self.assertIn("FAIL (2/3 runs)", self.output.getvalue())
        self.assertNotIn("PASS", self.output.getvalue())
        self.assertTrue(gate.check({"runs": 3, "metrics": [dict(self.row, runs=3)]}, self.budgets, True))

    def test_malformed_run_counts_are_rejected(self):
        for value in (None, True, -1, 2.5, "3"):
            for report in ({"runs": value, "metrics": [self.row]},
                           {"runs": 3, "metrics": [dict(self.row, runs=value)]}):
                with self.subTest(report=report), self.assertRaisesRegex(ValueError, "run count"):
                    gate.check(report, self.budgets, True)

    def test_invalid_or_missing_observations_and_limits(self):
        for row in (self.row, self.limits):
            for field in row.keys() - {"suite", "name"}:
                original = row.pop(field)
                with self.assertRaisesRegex(ValueError, field):
                    gate.check({"metrics": [self.row]}, self.budgets, False)
                for value in (None, True, "0", -1, float("nan"), float("inf")):
                    with self.subTest(field=field, value=value), self.assertRaisesRegex(ValueError, field):
                        row[field] = value
                        gate.check({"metrics": [self.row]}, self.budgets, False)
                row[field] = original

    def test_malformed_reports_and_budgets_cannot_pass_silently(self):
        for report in (None, {}, {"metrics": {}}, {"metrics": [{}]}, {"metrics": [self.row, self.row]}):
            with self.subTest(report=report), self.assertRaises(ValueError):
                gate.check(report, self.budgets, False)
        for budgets in ([], {}, {"bad": self.limits}, {self.key: None}):
            with self.subTest(budgets=budgets), self.assertRaises(ValueError):
                gate.check({"metrics": []}, budgets, False)

    def test_cli_exit_codes(self):
        with tempfile.TemporaryDirectory() as tmp:
            report = Path(tmp) / "report.json"
            budgets = Path(tmp) / "budgets.json"
            budgets.write_text(json.dumps(self.budgets), encoding="utf-8")
            cmd = [sys.executable, gate.__file__, str(report), "--budgets", str(budgets)]
            for rows, args, status in (([self.row], [], 0), ([dict(self.row, bytes=101)], [], 1),
                                       ([dict(self.row, allocs=None)], ["--require-all"], 2),
                                       ([dict(self.row, bytes=None)], [], 2), ([], ["--require-all"], 1)):
                report.write_text(json.dumps({"metrics": rows}), encoding="utf-8")
                result = subprocess.run(cmd + args, capture_output=True, text=True)
                self.assertEqual(result.returncode, status, result.stderr)
            report.write_text("{", encoding="utf-8")
            result = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)
            self.assertNotIn("Traceback", result.stderr)

    def test_cli_rejects_duplicate_keys_in_both_files_at_any_depth(self):
        with tempfile.TemporaryDirectory() as tmp:
            report = Path(tmp) / "report.json"
            budgets = Path(tmp) / "budgets.json"
            cmd = [sys.executable, gate.__file__, str(report), "--budgets", str(budgets)]
            for target, duplicate in (
                (report, '{"metrics": [], "metrics": []}'),
                (report, '{"metrics": [{"suite": "video", "name": "x", "bytes": 1000, "bytes": 0}]}'),
                (budgets, '{"video.x": {}, "video.x": {"max_allocs": 1, "max_bytes": 1}}'),
                (budgets, '{"video.x": {"max_allocs": 1, "max_allocs": 2, "max_bytes": 1}}'),
            ):
                with self.subTest(duplicate=duplicate):
                    report.write_text(json.dumps({"metrics": [self.row]}), encoding="utf-8")
                    budgets.write_text(json.dumps(self.budgets), encoding="utf-8")
                    target.write_text(duplicate, encoding="utf-8")
                    result = subprocess.run(cmd, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 2)
                    self.assertIn("duplicate JSON key", result.stderr)
                    self.assertNotIn("PASS", result.stdout)

    def test_release_baselines_cover_every_budget(self):
        budgets = json.loads(gate.DEFAULT_BUDGETS.read_text(encoding="utf-8"))
        baselines = list((gate.DEFAULT_BUDGETS.parent / "baselines").glob("*.json"))
        self.assertTrue(baselines)
        self.assertEqual(len(budgets), 7)
        for path in baselines:
            with self.subTest(path=path):
                report = json.loads(path.read_text(encoding="utf-8"))
                self.assertTrue(gate.check(report, budgets, True), self.output.getvalue())


if __name__ == "__main__":
    unittest.main()
