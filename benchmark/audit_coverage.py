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
import re
import sys
import xml.etree.ElementTree as ET

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
sys.path.insert(0, str(SCRIPT_DIR))
import check_complexity  # noqa: E402
import perf_contracts  # noqa: E402


def _default_artifact(filename: str) -> pathlib.Path:
    """Pick the most recently updated benchmark output across common build dirs."""
    candidates = [
        REPO_ROOT / "out/build/Clang/TimeTrace/benchmark" / filename,
        REPO_ROOT / "out/build/Clang/Release/benchmark" / filename,
        REPO_ROOT / "out/build/GCC/Release/benchmark" / filename,
    ]
    existing = [p for p in candidates if p.exists()]
    if existing:
        return max(existing, key=lambda p: p.stat().st_mtime)
    return candidates[0]


DEFAULT_CONTRACTS_XML = _default_artifact("contracts_results.xml")
DEFAULT_SCALING_JSON = _default_artifact("scaling_results.json")

_HEX_PAREN_RE = re.compile(r"\s*\(0x[0-9a-fA-F]+\)")


def _clean_expr(text: str) -> str:
    return _HEX_PAREN_RE.sub("", " ".join(text.split()))


def load_contract_results(
    xml_path: pathlib.Path | None,
) -> tuple[dict[str, str], dict[str, list[str]]]:
    """Return (status_map, failure_details_map) keyed by Catch2 TEST_CASE name.

    status_map values are 'PASS' | 'FAIL' | 'SKIP'.
    failure_details_map lists human-readable failed assertion summaries.
    """
    if not xml_path or not xml_path.exists():
        return {}, {}
    tree = ET.parse(xml_path)
    results: dict[str, str] = {}
    details: dict[str, list[str]] = {}
    for tc in tree.findall(".//TestCase"):
        name = tc.attrib.get("name", "")
        overall = tc.find("OverallResult")
        if name and overall is not None:
            if overall.attrib.get("success", "false").lower() != "true":
                results[name] = "FAIL"
                failures: list[str] = []
                for expr in tc.findall(".//Expression"):
                    if expr.attrib.get("success", "true").lower() == "false":
                        orig = expr.findtext("Original", default="").strip()
                        exp = expr.findtext("Expanded", default="").strip()
                        if exp and orig:
                            failures.append(f"{_clean_expr(exp)}  [{_clean_expr(orig)}]")
                        elif exp or orig:
                            failures.append(_clean_expr(exp or orig))
                details[name] = failures
            elif int(overall.attrib.get("skips", "0")) > 0:
                results[name] = "SKIP"
            else:
                results[name] = "PASS"
    return results, details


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
    contract_results: dict[str, str],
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
    failed = sum(1 for s in statuses if s == "FAIL")
    if failed:
        return f"FAIL ({failed}/{len(statuses)})"
    skipped = sum(1 for s in statuses if s == "SKIP")
    if skipped == len(statuses):
        return "SKIP (ASan)"
    if skipped:
        return f"PARTIAL ({len(statuses) - skipped}/{len(statuses)} ran)"
    return "PASS"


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
    contract_results, failure_details = load_contract_results(args.contracts_xml)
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

    # Print actionable punch-list of failing allocation & time-scaling contracts.
    failing_allocs: list[tuple[str, str, list[str]]] = []
    seen_tests: set[str] = set()
    for rid in sorted(roles):
        info = cov.get(rid)
        if not info:
            continue
        for tc_name in info.contract_tests:
            if contract_results.get(tc_name) == "FAIL" and tc_name not in seen_tests:
                seen_tests.add(tc_name)
                failing_allocs.append((rid, tc_name, failure_details.get(tc_name, [])))
    # Also surface any failing Catch2 contract test not linked to a @perf_role.
    for tc_name, status in contract_results.items():
        if status == "FAIL" and tc_name not in seen_tests:
            seen_tests.add(tc_name)
            failing_allocs.append(("(untagged)", tc_name, failure_details.get(tc_name, [])))

    if failing_allocs:
        print()
        print(f"=== Failing Allocation Contracts ({len(failing_allocs)}) ===")
        for rid, tc_name, exprs in failing_allocs:
            print(f"- {rid} | {tc_name}")
            for expr in exprs:
                print(f"    {expr}")

    failing_scaling: list[tuple[str, str, str, str]] = []
    seen_bms: set[str] = set()
    for rid in sorted(roles):
        info = cov.get(rid)
        if not info:
            continue
        for bm_name in info.scaling_bms:
            res = scaling_results.get(bm_name)
            if res and not res[1] and bm_name not in seen_bms:
                seen_bms.add(bm_name)
                allowed, _ = ceilings.get(bm_name, (check_complexity.DEFAULT_MAX_BIG_O, "default"))
                failing_scaling.append((rid, bm_name, res[0], allowed))
    for bm_name, (fitted, ok) in sorted(scaling_results.items()):
        if not ok and bm_name not in seen_bms:
            seen_bms.add(bm_name)
            allowed, _ = ceilings.get(bm_name, (check_complexity.DEFAULT_MAX_BIG_O, "default"))
            failing_scaling.append(("(untagged)", bm_name, fitted, allowed))

    if failing_scaling:
        print()
        print(f"=== Failing Time Scaling Contracts ({len(failing_scaling)}) ===")
        for rid, bm_name, fitted, allowed in failing_scaling:
            print(f"- {rid} | {bm_name}: fitted {fitted} (allowed <= {allowed})")

    return 0


if __name__ == "__main__":
    sys.exit(main())
