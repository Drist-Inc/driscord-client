import io
import json
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import run_benchmarks as bench


class BenchmarkMetrics(unittest.TestCase):
    def test_table_and_structured_rows(self):
        rows = bench.parse_output("video_core", """
            BENCH|storage|load|wall_us=11.2|p95_us=21|cpu_us=9|allocs=3|bytes=42
            capture 1080p  | wall=   10.25 us | cpu=    8.00 us | min= 7.00 max=12.00 | allocs= 0.50 | bytes= 128
            denoise | rmed=  3.25 us/f (3250 ns) | fp50= 3.0 fp95= 4.5 us | budget=0.03% | note
        """)
        self.assertEqual(rows, [
            dict(suite="storage", name="load", wall_us=11.2, p95_us=21, cpu_us=9, allocs=3, bytes=42),
            dict(suite="video_core", name="capture 1080p", wall_us=10.25, p95_us=0, cpu_us=8, allocs=0.5, bytes=128),
            dict(suite="video_core", name="denoise", wall_us=3.25, p95_us=4.5, cpu_us=0, allocs=0, bytes=0),
        ])

    def test_only_final_startup_stage_and_converted_units(self):
        rows = bench.parse_output("startup", """
            STARTUP_BENCH|stage=qml_loaded|total_ms=20
            STARTUP_BENCH|stage=frame_swapped|qml_load_ms=1.5|total_ms=25|rss_kb=32
        """)
        self.assertEqual(rows, [
            dict(suite="startup", name="qml_load_ms", wall_us=1500, p95_us=1500, cpu_us=0, allocs=0, bytes=0),
            dict(suite="startup", name="total_ms", wall_us=25000, p95_us=25000, cpu_us=0, allocs=0, bytes=32768),
        ])

    def test_malformed_lines_do_not_create_metrics(self):
        self.assertEqual(bench.parse_output("test", """
            unrelated diagnostics
            BENCH|broken
            BENCH|suite|row|missing
            BENCH|suite|row|wall_us=NaN
            sample | wall=.. us | cpu=5 us | min=2 max=9 | allocs=0 | bytes=0
            sample | rmed=1.2.3 us/f | fp50=1 fp95=2 us | budget=1%
            STARTUP_BENCH|stage=frame_swapped|total_ms=invalid
        """), [])

    def test_bench_defaults_apply_only_to_absent_fields(self):
        row = "BENCH|storage|load|wall_us=11.2"
        self.assertEqual(bench.parse_output("storage", row), [
            dict(suite="storage", name="load", wall_us=11.2, p95_us=11.2, cpu_us=0, allocs=0, bytes=0),
        ])
        for field in ("p95_us=NaN", "cpu_us=broken", "bytes=inf", "allocs=", "min_us=-inf", "max_us"):
            with self.subTest(field=field):
                self.assertEqual(bench.parse_output("storage", f"{row}|{field}"), [])

    def test_startup_requires_finite_total_even_with_valid_stages(self):
        row = "STARTUP_BENCH|stage=frame_swapped|app_ctor_ms=4.5"
        for suffix in ("", "|total_ms=invalid", "|total_ms=NaN", "|total_ms=inf"):
            with self.subTest(suffix=suffix):
                self.assertEqual(bench.parse_output("startup", row + suffix), [])

    def test_aggregate_runs(self):
        runs = [bench.parse_output("test", f"BENCH|a|x|wall_us={wall}\nBENCH|b|x|wall_us=0")
                for wall in (30, 10, 20)]
        first, zero = bench.aggregate_runs(runs)
        self.assertEqual(first, dict(suite="a", name="x", runs=3, median_us=20, min_us=10, max_us=30,
                                     spread_pct=100, p95_us=20, cpu_us=0, allocs=0, bytes=0, raw_wall_us=[10, 20, 30]))
        self.assertEqual(zero["spread_pct"], 0)


class BenchmarkRunner(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for binary in ("benchmark_client_data", "benchmark_storage", "benchmark_spaces", "benchmark_video_core",
                       "benchmark_video_app", "bench_audio_dsp", "driscord_client"):
            (self.root / binary).touch()

    def run_suite(self, run, *options):
        report = self.root / "report.json"
        args = ["run_benchmarks.py", "--bin-dir", str(self.root), "--runs", "1", "--out", str(report), *options]
        with patch.object(sys, "argv", args), redirect_stderr(io.StringIO()), \
                patch.object(bench, "detect_hardware", return_value={"hostname": "test"}), \
                patch.object(bench, "wait_for_idle_cpu", return_value=(True, 0)), \
                patch.object(subprocess, "check_output", return_value="revision"), \
                patch.object(subprocess, "run", side_effect=run):
            status = bench.main()
        return status, json.loads(report.read_text(encoding="utf-8"))

    def test_timeouts_preserve_partial_output_and_other_results(self):
        def run(cmd, *, timeout, **kwargs):
            binary = Path(cmd[0]).name
            if binary in ("benchmark_client_data", "driscord_client"):
                raise subprocess.TimeoutExpired(cmd, timeout, output=b"partial output")
            return subprocess.CompletedProcess(cmd, 0, f"BENCH|{binary}|capture|wall_us=12")

        status, result = self.run_suite(run)
        self.assertEqual(status, 1)
        self.assertEqual(result["errors"], [
            "client_data failed (rc=124): partial output\ntimed out after 180s",
            "startup probe failed (rc=124): partial output\ntimed out after 30s",
        ])
        self.assertEqual(len(result["metrics"]), 5)

    def test_missing_and_failed_binaries(self):
        missing = self.root / "benchmark_video_app"
        missing.unlink()

        def run(cmd, **kwargs):
            if Path(cmd[0]).name == "benchmark_storage":
                return subprocess.CompletedProcess(cmd, 3, "bad input")
            return subprocess.CompletedProcess(cmd, 0, "BENCH|video|capture|wall_us=12")

        status, result = self.run_suite(run, "--skip-startup")
        self.assertEqual(status, 1)
        self.assertEqual(result["errors"], ["storage failed (rc=3): bad input", f"missing binary: {missing}"])

    def test_success_without_metrics_fails_for_targets_and_startup(self):
        def run(cmd, **kwargs):
            return subprocess.CompletedProcess(cmd, 0, "banner only")

        status, result = self.run_suite(run)
        self.assertEqual(status, 1)
        self.assertEqual(len(result["errors"]), 7)
        self.assertIn("spaces produced no metrics: banner only", result["errors"])
        self.assertIn("startup produced no metrics: banner only", result["errors"])
        self.assertEqual(result["metrics"], [])


if __name__ == "__main__":
    unittest.main()
