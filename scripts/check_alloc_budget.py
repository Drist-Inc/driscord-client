#!/usr/bin/env python3
"""Check per-iteration allocation medians from run_benchmarks.py against Release limits."""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path


DEFAULT_BUDGETS = Path(__file__).resolve().parents[1] / "docs/benchmarks/alloc_budgets.json"


def unique_keys(pairs: list[tuple[str, object]]) -> dict:
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key {key!r}")
        result[key] = value
    return result


def run_count(row: dict, key: str) -> int:
    runs = row.get("runs", 0)
    if type(runs) is not int or runs < 0:
        raise ValueError(f"{key} needs a non-negative integer run count")
    return runs


def measurement(row: dict, key: str, field: str) -> int | float:
    value = row.get(field)
    if type(value) not in (int, float) or value < 0 or not math.isfinite(value):
        raise ValueError(f"{key} needs a finite non-negative {field}")
    return value


def check(report: dict, budgets: dict, require_all: bool) -> bool:
    if not isinstance(budgets, dict) or not budgets:
        raise ValueError("expected a non-empty object of suite.name budgets")
    if not isinstance(report, dict) or not isinstance(report.get("metrics"), list):
        raise ValueError("expected a benchmark report with a metrics array")

    expected_runs = run_count(report, "report")
    metrics = {}
    for row in report["metrics"]:
        if not isinstance(row, dict) or not all(isinstance(row.get(k), str) and row[k] for k in ("suite", "name")):
            raise ValueError("each metric needs a suite and name")
        key = (row["suite"], row["name"])
        if key in metrics:
            raise ValueError(f"duplicate metric {key}")
        metrics[key] = row

    passed = True
    print(f"{'Metric':<50} | {'allocs / max':>20} | {'bytes / max':>22} | Result")
    for key, limits in budgets.items():
        suite, _, name = key.partition(".")
        if not suite or not name or not isinstance(limits, dict):
            raise ValueError(f"invalid budget for {key!r}")
        max_allocs = measurement(limits, key, "max_allocs")
        max_bytes = measurement(limits, key, "max_bytes")
        observed = metrics.get((suite, name))
        if observed is not None:
            allocs = measurement(observed, key, "allocs")
            nbytes = measurement(observed, key, "bytes")
            runs = run_count(observed, key)
            if runs < expected_runs:
                status = f"FAIL ({runs}/{expected_runs} runs)"
            else:
                status = "FAIL" if allocs > max_allocs or nbytes > max_bytes else "PASS"
        else:
            allocs = nbytes = "-"
            status = "MISSING" if require_all else "SKIP"
        print(f"{key:<50} | {allocs:>10} / {max_allocs:<7} | {nbytes:>11} / {max_bytes:<8} | {status}")
        if status not in ("PASS", "SKIP"):
            passed = False
    return passed


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("result", type=Path, help="JSON report from run_benchmarks.py")
    parser.add_argument("--budgets", type=Path, default=DEFAULT_BUDGETS, help="JSON limits keyed by suite.name")
    parser.add_argument("--require-all", action="store_true", help="Fail if any budgeted metric is missing")
    args = parser.parse_args()
    try:
        report = json.loads(args.result.read_text(encoding="utf-8"), object_pairs_hook=unique_keys)
        budgets = json.loads(args.budgets.read_text(encoding="utf-8"), object_pairs_hook=unique_keys)
        return 0 if check(report, budgets, args.require_all) else 1
    except (OSError, ValueError, OverflowError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    raise SystemExit(main())
