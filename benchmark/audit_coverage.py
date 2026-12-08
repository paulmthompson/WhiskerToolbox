#!/usr/bin/env python3
"""Generate human-readable DataObjects & IO performance contract scorecards.

Single-source-of-truth pipeline:
  1. Reads Doxygen @perf_role / @perf_time / @perf_alloc tags from src/ headers
     (via benchmark/perf_contracts.py).
  2. Links // @covers annotations in benchmark/contracts/ and benchmark/scaling/.
  3. Reads optional Catch2 XML (contracts_results.xml) for live Layer 1 PASS/FAIL.
  4. Reads optional Google Benchmark JSON (scaling_results.json) checked against
     the Doxygen @perf_time ceilings (via check_complexity.py) for Layer 2 PASS/FAIL.

Usage:
    python3 benchmark/audit_coverage.py
    python3 benchmark/audit_coverage.py --markdown
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys
import xml.etree.ElementTree as ET

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
sys.path.insert(0, str(SCRIPT_DIR))
import check_complexity  # noqa: E402
import perf_contracts  # noqa: E402

DEFAULT_CONTRACTS_XML = REPO_ROOT / "out/build/Clang/Release/benchmark/contracts_results.xml"
DEFAULT_SCALING_JSON = REPO_ROOT / "out/build/Clang/Release/benchmark/scaling_results.json"


def load_contract_results(xml_path: pathlib.Path | None) -> dict[str, bool]:
    """Return map of Catch2 TEST_CASE name -> passed (True/False)."""
    if not xml_path or not xml_path.exists():
        return {}
    tree = ET.parse(xml_path)
    results: dict[str, bool] = {}
    for tc in tree.findall(".//TestCase"):
        name = tc.attrib.get("name", "")
        overall = tc.find("OverallResult")
        if name and overall is not None:
            results[name] = overall.attrib.get("success", "false").lower() == "true"
    return results


def load_scaling_results(
    json_path: pathlib.Path | None,
    ceilings: dict[str, tuple[str, str]],
) -> dict[str, tuple[str, bool]]:
    """Return map of BM_name -> (fitted_big_o, passed_ceiling)."""
    if not json_path or not json_path.exists():
        return {}
    data = json.loads(json_path.read_text(encoding="utf-8"))
    results: dict[str, tuple[str, bool]] = {}
    for b in data.get("benchmarks", []):
        if b.get("aggregate_name") != "BigO":
            continue
        name = b["run_name"]
        fitted = b.get("big_o", "?")
        allowed, _ = ceilings.get(name, (check_complexity.DEFAULT_MAX_BIG_O, "default"))
        ok = perf_contracts.BIG_O_RANK.get(fitted, 99) <= perf_contracts.BIG_O_RANK[allowed]
        results[name] = (fitted, ok)
    return results


def format_alloc_status(
    rc: perf_contracts.RoleContract,
    info: perf_contracts.CoverageInfo | None,
    contract_results: dict[str, bool],
) -> str:
    if not rc.alloc_fields:
        return "—"
    if not info or not info.contract_tests:
        return "UNTESTED"
    if not contract_results:
        return f"covered ({len(info.contract_tests)})"
    statuses = [contract_results[t] for t in info.contract_tests if t in contract_results]
    if not statuses:
        return f"covered ({len(info.contract_tests)})"
    if all(statuses):
        return "PASS"
    failed = sum(1 for s in statuses if not s)
    return f"FAIL ({failed}/{len(statuses)})"


def format_scaling_status(
    rc: perf_contracts.RoleContract,
    info: perf_contracts.CoverageInfo | None,
    scaling_results: dict[str, tuple[str, bool]],
) -> str:
    if rc.time_complexity == "(1)" and (not info or not info.scaling_bms):
        return "—"
    if not info or not info.scaling_bms:
        return "UNTESTED"
    if not scaling_results:
        return f"covered ({len(info.scaling_bms)})"
    matched = [scaling_results[bm] for bm in info.scaling_bms if bm in scaling_results]
    if not matched:
        return f"covered ({len(info.scaling_bms)})"
    worst_fitted = max(
        (f for f, _ in matched),
        key=lambda f: perf_contracts.BIG_O_RANK.get(f, 99),
    )
    all_ok = all(ok for _, ok in matched)
    return f"PASS ({worst_fitted})" if all_ok else f"FAIL ({worst_fitted})"


def render_table(headers: list[str], rows: list[list[str]], markdown: bool) -> str:
    widths = [len(h) for h in headers]
    for r in rows:
        for i, cell in enumerate(r):
            widths[i] = max(widths[i], len(cell))

    lines: list[str] = []
    if markdown:
        lines.append("| " + " | ".join(h.ljust(widths[i]) for i, h in enumerate(headers)) + " |")
        lines.append("| " + " | ".join("-" * widths[i] for i in range(len(headers))) + " |")
        for r in rows:
            lines.append("| " + " | ".join(r[i].ljust(widths[i]) for i in range(len(headers))) + " |")
    else:
        lines.append("  ".join(h.ljust(widths[i]) for i, h in enumerate(headers)))
        lines.append("-" * (sum(widths) + 2 * (len(headers) - 1)))
        for r in rows:
            lines.append("  ".join(r[i].ljust(widths[i]) for i in range(len(headers))))
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="Print DataObjects & IO performance contract scorecards.")
    parser.add_argument("--markdown", action="store_true", help="Emit Markdown tables")
    parser.add_argument("--contracts-xml", type=pathlib.Path, default=DEFAULT_CONTRACTS_XML)
    parser.add_argument("--scaling-json", type=pathlib.Path, default=DEFAULT_SCALING_JSON)
    args = parser.parse_args()

    roles = perf_contracts.scan_headers()
    cov, _ = perf_contracts.scan_benchmarks()
    ceilings = check_complexity.build_ceiling_table()
    contract_results = load_contract_results(args.contracts_xml)
    scaling_results = load_scaling_results(args.scaling_json, ceilings)

    do_rows: list[list[str]] = []
    io_rows: list[list[str]] = []

    for rid, rc in sorted(roles.items()):
        info = cov.get(rid)
        time_target = rc.time_complexity or "—"
        alloc_target = rc.human_alloc_summary()
        alloc_col = format_alloc_status(rc, info, contract_results)
        scale_col = format_scaling_status(rc, info, scaling_results)

        parts = rid.split("::")
        if len(parts) == 4 and parts[0] == "IO":
            _, fmt, dtype, op = parts
            io_rows.append([fmt, dtype, op, time_target, alloc_target, alloc_col, scale_col])
        elif len(parts) == 2:
            entity, role = parts
            do_rows.append([entity, role, time_target, alloc_target, alloc_col, scale_col])

    print("=== Table 1: DataObjects Performance Contracts (source: Doxygen @perf_time / @perf_alloc) ===")
    print(
        render_table(
            ["DataObject", "Role", "Time Target", "Alloc Target", "Alloc Check", "Time Scaling"],
            do_rows,
            args.markdown,
        )
    )
    print()

    print("=== Table 2: IO Performance Contracts (source: Doxygen @perf_time / @perf_alloc) ===")
    print(
        render_table(
            ["Format", "DataObject", "Op", "Time Target", "Alloc Target", "Alloc Check", "Time Scaling"],
            io_rows,
            args.markdown,
        )
    )
    print()

    total = len(roles)
    covered = sum(1 for rid in roles if cov.get(rid) and (cov[rid].contract_tests or cov[rid].scaling_bms))
    print(f"Coverage: {covered}/{total} tagged @perf_role APIs covered ({total - covered} untested).")
    if not contract_results:
        print("Tip: run target `benchmark_report` (or pass --contracts-xml) to show live Alloc PASS/FAIL.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
