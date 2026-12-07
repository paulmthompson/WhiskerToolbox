#!/usr/bin/env python3
"""Verify asymptotic Big-O contracts from Google Benchmark JSON output.

Usage:
    benchmark_scaling --benchmark_min_time=0.05s --benchmark_out=results.json
    python3 benchmark/check_complexity.py results.json

Exits 0 if every benchmark's fitted Big-O class is within its allowed ceiling
(default: NlgN — catches accidental O(N) -> O(N^2) or O(N^3) regressions),
or 1 if any benchmark exceeds its ceiling.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys

# Ordered complexity lattice matching Google Benchmark's JSON big_o strings.
BIG_O_RANK: dict[str, int] = {
    "(1)": 0,
    "lgN": 1,
    "N": 2,
    "NlgN": 3,
    "N^2": 4,
    "N^3": 5,
}

# Explicit maximum allowed Big-O class per benchmark.
# Every benchmark should be listed here so ceilings are intentional and visible.
DEFAULT_MAX_BIG_O = "NlgN"
BENCHMARK_CEILINGS: dict[str, str] = {
    # Strict O(N) contracts (flat vector / sequential loops with no tree/binary search)
    "BM_RaggedAnalog_AppendSameTime": "N",
    "BM_AnalogTimeSeries_SpanSum": "N",
    "BM_ObserverData_NotifyFanOut": "N",
    # O(N lg N) contracts (std::map _time_ranges or lower_bound binary search per insert)
    "BM_RaggedAnalog_AppendMonotonic": "NlgN",
    "BM_RaggedStorage_AppendMonotonic": "NlgN",
    "BM_RaggedStorage_QueryByTime": "NlgN",
    "BM_DigitalEvent_AddMonotonic": "NlgN",
    "BM_DigitalInterval_AddMonotonic": "NlgN",
    "BM_PointData_AddMonotonic": "NlgN",
    # Phase 2: Binary & CSV IO save/load round-trips
    # NlgN ceiling absorbs L2/glibc-mmap page-fault knees on >128 KB buffers while
    # still catching any O(N^2) regression cleanly (Layer 1 locks strict O(N) bytes).
    "BM_IO_BinaryAnalog_Load": "NlgN",
    "BM_IO_CSVAnalog_Save": "NlgN",
    "BM_IO_CSVAnalog_Load": "NlgN",
    "BM_IO_CSVPoint_Save": "NlgN",
    "BM_IO_CSVPoint_Load": "NlgN",
    "BM_IO_CSVLine_Save": "NlgN",
    "BM_IO_CSVLine_Load": "NlgN",
    "BM_IO_CSVMaskRLE_Save": "NlgN",
    "BM_IO_CSVMaskRLE_Load": "NlgN",
    "BM_IO_CSVEvent_Load": "NlgN",
    "BM_IO_CSVInterval_Load": "NlgN",
    # Phase 3: GatherResult, CorePlotting, and SpatialIndex hot paths
    "BM_GatherResult_EventsByTrials": "NlgN",
    "BM_GatherResult_AnalogByTrials": "NlgN",
    "BM_DecimatePolyLine_MinMax": "N",
    "BM_LineBatch_BuildFromLineData": "N",
    "BM_LineBatch_CpuIntersect": "N",
    "BM_SceneBuilder_AddGlyphsAndBuild": "NlgN",
    "BM_QuadTree_Insert": "NlgN",
    "BM_QuadTree_RangeQuery": "NlgN",
}


def main() -> int:
    parser = argparse.ArgumentParser(description="Validate Google Benchmark Big-O output.")
    parser.add_argument("json_path", type=pathlib.Path, help="Path to Google Benchmark JSON output")
    parser.add_argument(
        "--default-max",
        default=DEFAULT_MAX_BIG_O,
        choices=list(BIG_O_RANK.keys()),
        help=f"Default maximum allowed Big-O class (default: {DEFAULT_MAX_BIG_O})",
    )
    args = parser.parse_args()

    data = json.loads(args.json_path.read_text(encoding="utf-8"))
    benchmarks = data.get("benchmarks", [])

    bigo_rows = [b for b in benchmarks if b.get("aggregate_name") == "BigO"]
    rms_by_name = {
        b["run_name"]: b.get("rms", 0.0)
        for b in benchmarks
        if b.get("aggregate_name") == "RMS"
    }

    if not bigo_rows:
        print("ERROR: No Big-O aggregate rows found in JSON. Did benchmarks call ->Complexity()?", file=sys.stderr)
        return 2

    failures = 0
    print(f"{'Benchmark':<40} {'Fitted':<8} {'Allowed':<8} {'RMS':>8}  Status")
    print("-" * 76)
    for row in bigo_rows:
        base_name = row["name"].removesuffix("_BigO")
        fitted = row.get("big_o", "?")
        allowed = BENCHMARK_CEILINGS.get(base_name, args.default_max)
        rms = rms_by_name.get(base_name, 0.0)

        fitted_rank = BIG_O_RANK.get(fitted, 99)
        allowed_rank = BIG_O_RANK[allowed]
        ok = fitted_rank <= allowed_rank
        status = "PASS" if ok else "FAIL"
        if not ok:
            failures += 1

        print(f"{base_name:<40} {fitted:<8} {allowed:<8} {rms * 100:7.1f}%  {status}")

    print("-" * 76)
    print(f"Checked {len(bigo_rows)} benchmarks: {len(bigo_rows) - failures} passed, {failures} failed.")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
