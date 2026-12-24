#!/usr/bin/env python3
"""Verify asymptotic Big-O contracts from Google Benchmark JSON output.

Ceilings for DataObjects and IO benchmarks are read directly from Doxygen
@perf_time tags in src/ headers via // @covers annotations (single source of
truth — no duplicate ceiling table). Unlinked benchmarks (e.g. Plotting) use
UNLINKED_BENCHMARK_CEILINGS below.

Usage:
    benchmark_scaling --benchmark_min_time=0.05s --benchmark_out=results.json
    python3 benchmark/check_complexity.py results.json

Exits 0 if every benchmark's fitted Big-O class is within its allowed ceiling,
or 1 if any benchmark exceeds its ceiling.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import perf_contracts  # noqa: E402

BIG_O_RANK = perf_contracts.BIG_O_RANK
DEFAULT_MAX_BIG_O = "NlgN"

# Ceilings for benchmarks not linked to a Doxygen @perf_role (or stricter sub-cases).
UNLINKED_BENCHMARK_CEILINGS: dict[str, str] = {
    # Stricter sub-case of RaggedAnalogTimeSeries::monotonic_append (single timestamp => flat vector O(N))
    "BM_RaggedAnalog_AppendSameTime": "N",
    # Phase 3: GatherResult, CorePlotting, and SpatialIndex hot paths (not yet @perf_role tagged)
    "BM_GatherResult_EventsByTrials": "NlgN",
    "BM_GatherResult_AnalogByTrials": "NlgN",
    "BM_DecimatePolyLine_MinMax": "N",
    "BM_LineBatch_BuildFromLineData": "N",
    "BM_LineBatch_CpuIntersect": "N",
    "BM_SceneBuilder_AddGlyphsAndBuild": "NlgN",
    "BM_QuadTree_Insert": "NlgN",
    "BM_QuadTree_RangeQuery": "NlgN",
}


def build_ceiling_table() -> dict[str, tuple[str, str]]:
    """Return map of BM_name -> (allowed_big_o, source_label)."""
    roles = perf_contracts.scan_headers()
    _, bm_to_roles = perf_contracts.scan_benchmarks()

    table: dict[str, tuple[str, str]] = {}
    for bm_name, rids in bm_to_roles.items():
        # If multiple roles are covered, pick the tightest (lowest-rank) @perf_time.
        times = [roles[r].time_complexity for r in rids if r in roles and roles[r].time_complexity]
        if times:
            tightest = min(times, key=lambda t: BIG_O_RANK[t])
            table[bm_name] = (tightest, "doxygen")

    for bm_name, ceiling in UNLINKED_BENCHMARK_CEILINGS.items():
        if bm_name in table:
            # Allow explicit tighter sub-case overrides (e.g. AppendSameTime: N < NlgN)
            existing_c, _ = table[bm_name]
            if BIG_O_RANK[ceiling] < BIG_O_RANK[existing_c]:
                table[bm_name] = (ceiling, "override")
        else:
            table[bm_name] = (ceiling, "local")

    return table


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

    ceilings = build_ceiling_table()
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
    print(f"{'Benchmark':<40} {'Fitted':<8} {'Allowed':<8} {'Source':<10} {'RMS':>8}  Status")
    print("-" * 88)
    for row in bigo_rows:
        base_name = row["name"].removesuffix("_BigO")
        fitted = row.get("big_o", "?")
        allowed, source = ceilings.get(base_name, (args.default_max, "default"))
        rms = rms_by_name.get(base_name, 0.0)

        fitted_rank = BIG_O_RANK.get(fitted, 99)
        allowed_rank = BIG_O_RANK[allowed]
        ok = fitted_rank <= allowed_rank
        status = "PASS" if ok else "FAIL"
        if not ok:
            failures += 1

        print(f"{base_name:<40} {fitted:<8} {allowed:<8} {source:<10} {rms * 100:7.1f}%  {status}")

    print("-" * 88)
    print(f"Checked {len(bigo_rows)} benchmarks: {len(bigo_rows) - failures} passed, {failures} failed.")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
