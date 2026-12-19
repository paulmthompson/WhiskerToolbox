#!/usr/bin/env python3
"""Compare heaptrack summary statistics against a saved baseline."""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import Any


SUMMARY_PATTERNS = {
    "temporary_allocations": re.compile(
        r"temporary allocations:\s*([0-9]+)", re.IGNORECASE
    ),
    "allocations": re.compile(r"^\s*allocations:\s*([0-9]+)", re.IGNORECASE | re.MULTILINE),
}

PRIMARY_METRIC = "temporary_allocations"


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Compare heaptrack summary output against a baseline file."
    )
    parser.add_argument("baseline", type=Path, help="Baseline heaptrack log file.")
    parser.add_argument("current", type=Path, help="Current heaptrack log file.")
    parser.add_argument(
        "--tolerance",
        type=float,
        default=0.30,
        help="Allowed fractional increase before failing. Default: 0.30.",
    )
    parser.add_argument(
        "--metric",
        action="append",
        dest="metrics",
        help="Metric to compare (temporary_allocations, allocations).",
    )
    return parser.parse_args()


def _read_text(path: Path) -> str:
    if not path.is_file():
        raise FileNotFoundError(f"{path} does not exist")
    return path.read_text(encoding="utf-8", errors="replace")


def _parse_metrics(text: str) -> dict[str, int]:
    metrics: dict[str, int] = {}
    for name, pattern in SUMMARY_PATTERNS.items():
        match = pattern.search(text)
        if match:
            metrics[name] = int(match.group(1))
    return metrics


def _limit_for_baseline(baseline_value: int, tolerance: float) -> float:
    if baseline_value == 0:
        return tolerance
    return baseline_value * (1.0 + tolerance)


def main() -> int:
    args = _parse_args()
    metrics = tuple(args.metrics) if args.metrics else (PRIMARY_METRIC, "allocations")

    baseline_text = _read_text(args.baseline)
    current_text = _read_text(args.current)

    baseline_metrics = _parse_metrics(baseline_text)
    current_metrics = _parse_metrics(current_text)

    failures: list[str] = []
    warnings: list[str] = []

    for metric in metrics:
        baseline_value = baseline_metrics.get(metric)
        current_value = current_metrics.get(metric)

        if baseline_value is None:
            warnings.append(f"missing baseline metric: {metric}")
            continue
        if current_value is None:
            failures.append(f"missing current metric: {metric}")
            continue

        limit = _limit_for_baseline(baseline_value, args.tolerance)
        if current_value > limit:
            ratio = current_value / baseline_value if baseline_value != 0 else float("inf")
            failures.append(
                f"{metric}: current={current_value}, baseline={baseline_value}, ratio={ratio:.3f}"
            )

    if warnings:
        print("Warnings:")
        for warning in warnings:
            print(f"  {warning}")

    if failures:
        print("Heaptrack regressions:")
        for failure in failures:
            print(f"  {failure}")
        return 1

    print("Heaptrack comparison passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
