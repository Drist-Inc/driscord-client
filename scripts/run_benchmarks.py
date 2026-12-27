#!/usr/bin/env python3
"""Unified multi-run benchmark runner with CPU-idle gating and outlier filtering.

Runs the full Driscord client benchmark suite N times (default 3 full runs),
checks that host CPU utilization is below threshold before each run, parses
structured metrics from every benchmark binary, computes robust aggregates
(median, min, max, IQR/spread), and writes a per-hardware JSON report.

Usage:
  python3 scripts/run_benchmarks.py --runs 3 --out results/host.json
  python3 scripts/run_benchmarks.py --bin-dir /tmp/driscord-bench/bin --qt-dir /tmp/driscord-bench/qt --runs 3 --out /tmp/result.json
"""

from __future__ import annotations

import argparse
import datetime
import json
import math
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import time
from collections import Counter
from pathlib import Path
from typing import Any


def read_cpu_times() -> tuple[int, int]:
    with open("/proc/stat", "r", encoding="utf-8") as f:
        parts = f.readline().split()
    vals = [int(x) for x in parts[1:]]
    idle = vals[3] + (vals[4] if len(vals) > 4 else 0)
    total = sum(vals)
    return idle, total


def sample_cpu_busy_pct(interval_s: float = 0.5) -> float:
    i0, t0 = read_cpu_times()
    time.sleep(interval_s)
    i1, t1 = read_cpu_times()
    dt = max(1, t1 - t0)
    di = max(0, i1 - i0)
    return 100.0 * (1.0 - di / dt)


def wait_for_idle_cpu(max_busy_pct: float, max_wait_s: float) -> tuple[bool, float]:
    deadline = time.monotonic() + max_wait_s
    busy = sample_cpu_busy_pct(0.5)
    while busy > max_busy_pct and time.monotonic() < deadline:
        print(f"  [wait] CPU busy {busy:.1f}% > {max_busy_pct:.1f}%, waiting...", file=sys.stderr, flush=True)
        time.sleep(2.0)
        busy = sample_cpu_busy_pct(0.5)
    return busy <= max_busy_pct, busy


def detect_hardware() -> dict[str, Any]:
    cpu_model = "unknown"
    cores = os.cpu_count() or 1
    try:
        with open("/proc/cpuinfo", "r", encoding="utf-8") as f:
            for line in f:
                if line.startswith("model name"):
                    cpu_model = line.split(":", 1)[1].strip()
                    break
    except OSError:
        pass

    mem_gb = 0.0
    try:
        with open("/proc/meminfo", "r", encoding="utf-8") as f:
            for line in f:
                if line.startswith("MemTotal:"):
                    kb = int(line.split()[1])
                    mem_gb = round(kb / (1024 * 1024), 1)
                    break
    except OSError:
        pass

    gpu = "unknown"
    if shutil.which("lspci"):
        try:
            out = subprocess.check_output(["lspci"], text=True, stderr=subprocess.DEVNULL)
            gpus = [
                line.split(": ", 1)[1].strip()
                for line in out.splitlines()
                if any(k in line.lower() for k in ("vga compatible", "3d controller", "display controller"))
            ]
            if gpus:
                gpu = "; ".join(gpus)
        except Exception:
            pass

    return {
        "hostname": platform.node(),
        "os": f"{platform.system()} {platform.release()}",
        "arch": platform.machine(),
        "cpu_model": cpu_model,
        "logical_cpus": cores,
        "ram_gb": mem_gb,
        "gpu": gpu,
    }


BENCH_RE = re.compile(r"^BENCH\|([^|]+)\|([^|]+)\|(.*)$")
NUMBER = r"\d+(?:\.\d+)?"
PIPE_ROW_RE = re.compile(
    rf"^(?P<name>.+?)\s+\|\s+wall=\s*(?P<wall>{NUMBER})\s*us\s+\|\s+cpu=\s*(?P<cpu>{NUMBER})\s*us\s+\|\s+"
    rf"min=\s*(?P<min>{NUMBER})\s+max=\s*(?P<max>{NUMBER})\s+\|\s+allocs=\s*(?P<allocs>{NUMBER})\s+\|\s+"
    rf"bytes=\s*(?P<bytes>{NUMBER})$"
)
AUDIO_ROW_RE = re.compile(
    rf"^(?P<name>[a-zA-Z0-9_]+)\s+\|\s+rmed=\s*(?P<wall>{NUMBER})\s*us/f.*fp50=\s*(?P<p50>{NUMBER})\s+"
    rf"fp95=\s*(?P<p95>{NUMBER})\s*us\s+\|\s+budget=\s*(?P<budget>{NUMBER})%"
)
STARTUP_RE = re.compile(r"^STARTUP_BENCH\|(.*)$")


def parse_kv(s: str) -> dict[str, Any]:
    out: dict[str, Any] = {}
    for item in s.split("|"):
        k, _, v = item.partition("=")
        if not k or not v or k in out:
            return {}
        if k == "stage":
            out[k] = v
            continue
        try:
            value = float(v)
        except ValueError:
            return {}
        if value < 0 or not math.isfinite(value):
            return {}
        out[k] = value
    return out


def parse_output(suite_hint: str, text: str) -> list[dict[str, Any]]:
    rows: list[dict[str, Any]] = []
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        m = BENCH_RE.match(line)
        if m:
            kv = parse_kv(m.group(3))
            if "wall_us" not in kv:
                continue
            rows.append(
                {
                    "suite": m.group(1),
                    "name": m.group(2),
                    "wall_us": kv["wall_us"],
                    "p95_us": kv.get("p95_us", kv["wall_us"]),
                    "cpu_us": kv.get("cpu_us", 0.0),
                    "allocs": kv.get("allocs"),
                    "bytes": kv.get("bytes"),
                }
            )
            continue
        m = PIPE_ROW_RE.match(line) or AUDIO_ROW_RE.match(line)
        if m:
            values = {k: float(v) for k, v in m.groupdict().items() if k != "name"}
            if not all(map(math.isfinite, values.values())):
                continue
            rows.append(
                {
                    "suite": suite_hint,
                    "name": m.group("name").strip(),
                    "wall_us": values["wall"],
                    "p95_us": values.get("p95", 0.0),
                    "cpu_us": values.get("cpu", 0.0),
                    "allocs": values.get("allocs", 0.0),
                    "bytes": values.get("bytes", 0.0),
                }
            )
            continue
        m = STARTUP_RE.match(line)
        if m:
            kv = parse_kv(m.group(1))
            if kv.get("stage") != "frame_swapped" or "total_ms" not in kv:
                continue
            fields = ("prepare_graphics_ms", "app_ctor_ms", "qml_load_ms", "first_frame_ms", "total_ms")
            timings = {field: kv[field] * 1000.0 for field in fields if field in kv}
            rss = kv.get("rss_kb", 0.0) * 1024.0
            if not math.isfinite(rss) or not all(map(math.isfinite, timings.values())):
                continue
            for field, micros in timings.items():
                rows.append(
                    {
                        "suite": "startup",
                        "name": field,
                        "wall_us": micros,
                        "p95_us": micros,
                        "cpu_us": 0.0,
                        "allocs": 0.0,
                        "bytes": rss if field == "total_ms" else 0.0,
                    }
                )
            continue
    return rows


def run_cmd(cmd: list[str], env: dict[str, str], timeout_s: int = 180) -> tuple[int, str]:
    try:
        proc = subprocess.run(
            cmd,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=timeout_s,
        )
    except subprocess.TimeoutExpired as exc:
        output = exc.stdout or ""
        if isinstance(output, bytes):
            output = output.decode(errors="replace")
        return 124, f"{output}\ntimed out after {timeout_s}s"
    return proc.returncode, proc.stdout


def allocation_median(samples: list[dict[str, Any]], field: str, digits: int) -> float | None:
    values = [sample.get(field) for sample in samples]
    if None in values:
        return None
    return round(statistics.median(values), digits)


def aggregate_runs(all_runs: list[list[dict[str, Any]]]) -> list[dict[str, Any]]:
    by_key: dict[tuple[str, str], list[dict[str, Any]]] = {}
    run_counts = Counter()
    for run_rows in all_runs:
        seen = set()
        for row in run_rows:
            key = (row["suite"], row["name"])
            if key in seen:
                raise ValueError(f"duplicate metric {key[0]}.{key[1]} within a single run")
            by_key.setdefault(key, []).append(row)
            seen.add(key)
        run_counts.update(seen)

    summary: list[dict[str, Any]] = []
    for key, samples in by_key.items():
        walls = sorted(s["wall_us"] for s in samples)
        med = statistics.median(walls)
        spread_pct = ((walls[-1] - walls[0]) / med * 100.0) if med > 0 else 0.0
        aggregates = {
            "median_us": round(med, 2),
            "min_us": round(walls[0], 2),
            "max_us": round(walls[-1], 2),
            "spread_pct": round(spread_pct, 1),
            "p95_us": round(statistics.median(s["p95_us"] for s in samples), 2),
            "cpu_us": round(statistics.median(s["cpu_us"] for s in samples), 2),
            "allocs": allocation_median(samples, "allocs", 2),
            "bytes": allocation_median(samples, "bytes", 0),
        }
        for field, value in aggregates.items():
            if value is not None and not math.isfinite(value):
                raise ValueError(f"{key[0]}.{key[1]} has non-finite {field}")
        summary.append(
            {
                "suite": key[0],
                "name": key[1],
                "runs": run_counts[key],
                **aggregates,
                "raw_wall_us": [round(w, 2) for w in walls],
            }
        )
    return summary


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Driscord client benchmark suite with outlier filtering")
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--bin-dir", type=Path, default=None, help="Directory with pre-collected benchmark binaries")
    parser.add_argument("--qt-dir", type=Path, default=None, help="Directory with Qt lib/ and plugins/ for remote runs")
    parser.add_argument("--runs", type=int, default=3, help="Number of full suite repetitions (default: 3)")
    parser.add_argument("--max-cpu-busy", type=float, default=20.0, help="Wait until host CPU busy%% <= threshold")
    parser.add_argument("--max-wait-s", type=float, default=60.0, help="Max seconds to wait for idle CPU per run")
    parser.add_argument("--skip-startup", action="store_true", help="Skip driscord_client cold startup probe")
    parser.add_argument(
        "--only",
        type=str,
        default=None,
        help="Comma-separated list of suites to run (e.g. client_data,storage,video_app)",
    )
    parser.add_argument("--label", type=str, default="", help="Optional hardware label")
    parser.add_argument("--out", type=Path, required=True, help="Output JSON path")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be at least 1")

    def resolve_bin(name: str, default_rel: str) -> Path:
        if args.bin_dir is not None:
            return args.bin_dir / name
        return args.repo_root / default_rel

    targets = [
        ("client_data", resolve_bin("benchmark_client_data", ".builds/client-tests/client/tests/app/benchmark_client_data")),
        ("storage", resolve_bin("benchmark_storage", ".builds/client-tests/client/tests/app/benchmark_storage")),
        ("spaces", resolve_bin("benchmark_spaces", ".builds/client-tests/client/tests/app/benchmark_spaces")),
        ("video_core", resolve_bin("benchmark_video_core", ".builds/core-tests/client/tests/core/benchmark_video_core")),
        ("video_app", resolve_bin("benchmark_video_app", ".builds/client-tests/client/tests/app/benchmark_video_app")),
        ("audio_dsp", resolve_bin("bench_audio_dsp", ".builds/core-tests/client/tests/core/bench_audio_dsp")),
    ]
    if not args.skip_startup:
        targets.append(("startup", resolve_bin("driscord_client", ".builds/client-tests/client/driscord_client")))
    if args.only is not None:
        requested = [item.strip() for item in args.only.split(",") if item.strip()]
        if not requested:
            parser.error("--only must name at least one suite")
        valid_names = {name for name, _ in targets}
        unknown = [name for name in requested if name not in valid_names]
        if unknown:
            parser.error(f"unknown suite(s) in --only: {', '.join(unknown)}")
        selected = set(requested)
        targets = [(name, binary) for name, binary in targets if name in selected]

    base_env = os.environ.copy()
    base_env["QT_QPA_PLATFORM"] = "offscreen"
    base_env["QT_LOGGING_RULES"] = "*.debug=false;qt.qpa.*=false"
    if args.qt_dir is not None:
        lib_dir = str(args.qt_dir / "lib")
        existing = base_env.get("LD_LIBRARY_PATH", "")
        base_env["LD_LIBRARY_PATH"] = f"{lib_dir}:{existing}" if existing else lib_dir
        base_env["QT_PLUGIN_PATH"] = str(args.qt_dir / "plugins")
        base_env["QML2_IMPORT_PATH"] = str(args.qt_dir / "qml")

    hw = detect_hardware()
    if args.label:
        hw["label"] = args.label

    git_rev = "unknown"
    try:
        git_rev = subprocess.check_output(
            ["git", "-C", str(args.repo_root), "rev-parse", "--short", "HEAD"],
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
    except Exception:
        pass

    all_runs: list[list[dict[str, Any]]] = []
    cpu_samples: list[float] = []
    errors: list[str] = []

    for run_idx in range(1, args.runs + 1):
        ok_idle, busy_pct = wait_for_idle_cpu(args.max_cpu_busy, args.max_wait_s)
        cpu_samples.append(round(busy_pct, 1))
        print(
            f"[run {run_idx}/{args.runs}] host={hw['hostname']} cpu_busy={busy_pct:.1f}% (idle_ok={ok_idle})",
            file=sys.stderr,
            flush=True,
        )
        run_rows: list[dict[str, Any]] = []
        for suite_name, binary in targets:
            if not binary.exists():
                errors.append(f"missing binary: {binary}")
                continue
            if suite_name == "startup":
                env = dict(base_env, DRISCORD_BENCH_STARTUP="1", DRISCORD_TEST_NO_INVITE_REGISTRATION="1")
                cmd = [str(binary), "--disable-activities", "--profile", f"bench_startup_{run_idx}"]
                rc, out = run_cmd(cmd, env, timeout_s=30)
            else:
                rc, out = run_cmd([str(binary)], base_env)
            if rc != 0:
                label = "startup probe" if suite_name == "startup" else suite_name
                errors.append(f"{label} failed (rc={rc}): {out[-400:]}")
                continue
            parsed = parse_output(suite_name, out)
            if not parsed:
                errors.append(f"{suite_name} produced no metrics: {out[-400:]}")
                continue
            run_rows.extend(parsed)
            print(f"  {suite_name}: {len(parsed)} metrics", file=sys.stderr, flush=True)

        all_runs.append(run_rows)

    report = {
        "schema_version": 1,
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "git_rev": git_rev,
        "hardware": hw,
        "runs": args.runs,
        "pre_run_cpu_busy_pct": cpu_samples,
        "errors": errors,
    }

    try:
        report["metrics"] = aggregate_runs(all_runs)
        output = json.dumps(report, indent=2, allow_nan=False)
    except ValueError as exc:
        print(f"Invalid benchmark report: {exc}", file=sys.stderr)
        return 1
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(output + "\n", encoding="utf-8")
    print(f"Wrote {len(report['metrics'])} metrics to {args.out}", file=sys.stderr)
    return 0 if not errors else 1


if __name__ == "__main__":
    raise SystemExit(main())
