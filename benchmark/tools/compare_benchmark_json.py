#!/usr/bin/env python3
"""Compare local Google Benchmark JSON results against a saved baseline."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any


DEFAULT_METRICS = (
    "cpu_time",
    "real_time",
)


def _json_files(path: Path) -> list[Path]:
    if path.is_file():
        return [path]
    if path.is_dir():
        return sorted(path.glob("*.json"))
    raise FileNotFoundError(f"{path} does not exist")


def _load_benchmarks(path: Path) -> dict[str, dict[str, Any]]:
    benchmarks: dict[str, dict[str, Any]] = {}
    for json_file in _json_files(path):
        with json_file.open("r", encoding="utf-8") as handle:
            payload = json.load(handle)
        for benchmark in payload.get("benchmarks", []):
            name = benchmark.get("name")
            if not isinstance(name, str):
                continue
            if benchmark.get("run_type", "iteration") != "iteration":
                continue
            benchmarks[name] = benchmark
    return benchmarks


def _is_number(value: Any) -> bool:
    return isinstance(value, int | float) and not isinstance(value, bool)


def _format_ratio(current: float, baseline: float) -> str:
    if baseline == 0.0:
        return "inf" if current != 0.0 else "1.000"
    return f"{current / baseline:.3f}"


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Compare local Google Benchmark JSON output against a baseline."
    )
    parser.add_argument("baseline", type=Path, help="Baseline JSON file or directory.")
    parser.add_argument("current", type=Path, help="Current JSON file or directory.")
    parser.add_argument(
        "--metric",
        action="append",
        dest="metrics",
        help="Metric to compare. May be repeated. Defaults to common time/allocation counters.",
    )
    parser.add_argument(
        "--tolerance",
        type=float,
        default=0.30,
        help="Allowed fractional increase before failing. Default: 0.30.",
    )
    parser.add_argument(
        "--require-all",
        action="store_true",
        help="Fail when a benchmark or metric is missing from either result set.",
    )
    return parser.parse_args()


def main() -> int:
    args = _parse_args()
    metrics = tuple(args.metrics) if args.metrics else DEFAULT_METRICS

    baseline_results = _load_benchmarks(args.baseline)
    current_results = _load_benchmarks(args.current)

    failures: list[str] = []
    warnings: list[str] = []

    for name, baseline in sorted(baseline_results.items()):
        current = current_results.get(name)
        if current is None:
            message = f"missing current benchmark: {name}"
            if args.require_all:
                failures.append(message)
            else:
                warnings.append(message)
            continue

        for metric in metrics:
            baseline_value = baseline.get(metric)
            current_value = current.get(metric)
            if baseline_value is None or current_value is None:
                message = f"missing metric {metric!r} for benchmark {name}"
                if args.require_all:
                    failures.append(message)
                else:
                    warnings.append(message)
                continue
            if not (_is_number(baseline_value) and _is_number(current_value)):
                warnings.append(f"non-numeric metric {metric!r} for benchmark {name}")
                continue

            baseline_float = float(baseline_value)
            current_float = float(current_value)
            limit = baseline_float * (1.0 + args.tolerance)
            if baseline_float == 0.0:
                limit = args.tolerance

            if current_float > limit:
                failures.append(
                    f"{name} {metric}: current={current_float:.6g}, "
                    f"baseline={baseline_float:.6g}, ratio={_format_ratio(current_float, baseline_float)}"
                )

    if warnings:
        print("Warnings:")
        for warning in warnings:
            print(f"  {warning}")

    if failures:
        print("Benchmark regressions:")
        for failure in failures:
            print(f"  {failure}")
        return 1

    print("Benchmark comparison passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
