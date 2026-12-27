#!/usr/bin/env python3
"""Compare two Driscord client benchmark JSON reports (baseline vs candidate).

Usage:
  python3 scripts/compare_benchmarks.py docs/benchmarks/baselines/ryzen9-7900x-zen4-linux.json /tmp/after.json
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


def fmt_time(us: float) -> str:
    if us >= 1000.0:
        return f"{us / 1000.0:.2f} ms"
    return f"{us:.1f} us"


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare baseline and candidate benchmark JSONs")
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--threshold", type=float, default=3.0, help="Highlight delta >= threshold%% (default: 3.0)")
    parser.add_argument("--only-changed", action="store_true", help="Show only metrics exceeding threshold")
    args = parser.parse_args()

    base = json.loads(args.baseline.read_text(encoding="utf-8"))
    cand = json.loads(args.candidate.read_text(encoding="utf-8"))

    b_map = {(m["suite"], m["name"]): m for m in base["metrics"]}
    c_map = {(m["suite"], m["name"]): m for m in cand["metrics"]}

    print(f"Baseline : {args.baseline} ({base['hardware'].get('cpu_model', 'unknown')}, rev {base.get('git_rev')})")
    print(f"Candidate: {args.candidate} ({cand['hardware'].get('cpu_model', 'unknown')}, rev {cand.get('git_rev')})")
    print()
    print(f"{'Metric':<58} | {'Before':>11} | {'After':>11} | {'Delta':>9} | {'Allocs B->A':>15}")
    print("-" * 116)

    regressions = 0
    improvements = 0
    for key in b_map:
        if key not in c_map:
            continue
        bm = b_map[key]
        cm = c_map[key]
        bu = bm["median_us"]
        cu = cm["median_us"]
        pct = ((cu - bu) / bu * 100.0) if bu > 0 else 0.0
        if args.only_changed and abs(pct) < args.threshold:
            continue
        tag = ""
        if pct <= -args.threshold:
            tag = " FASTER"
            improvements += 1
        elif pct >= args.threshold:
            tag = " SLOWER"
            regressions += 1
        def fmt_alloc(value: float | None) -> str:
            return "N/A" if value is None else f"{value:.0f}"

        alloc_str = f"{fmt_alloc(bm.get('allocs'))}->{fmt_alloc(cm.get('allocs'))}"
        label = f"{key[0]}.{key[1]}"
        print(f"{label:<58} | {fmt_time(bu):>11} | {fmt_time(cu):>11} | {pct:+8.1f}% | {alloc_str:>15}{tag}")

    print()
    print(f"Summary: {improvements} improved (>= {args.threshold:.1f}%), {regressions} regressed (>= {args.threshold:.1f}%)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
