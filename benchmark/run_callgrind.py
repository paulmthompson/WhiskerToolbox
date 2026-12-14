#!/usr/bin/env python3
"""Run deterministic Valgrind Callgrind instruction & call-count benchmarks.

Measures exact CPU instructions (Ir), data reads/writes (Dr/Dw), simulated
cache misses (D1/LL), and exact callee invocation counts with 0.00% variance.

Usage:
    python3 benchmark/run_callgrind.py <path/to/benchmark_callgrind>
    python3 benchmark/run_callgrind.py <bin> --save before.json
    python3 benchmark/run_callgrind.py --compare before.json after.json
"""

from __future__ import annotations

import argparse
import collections
import json
import pathlib
import re
import subprocess
import sys
import tempfile

DEFAULT_CASES = [
    "bulk_move_construct",
    "bulk_transfer",
    "bulk_remove",
    "rebuild_entity_ids",
]

INTERESTING_CALLEES = [
    "operator new",
    "malloc",
    "free",
    "memcpy",
    "memmove",
    "tryGetCache",
    "getTimeRange",
    "getMutableData",
    "getData",
    "append",
    "removeByEntityIds",
    "_rebuildAccelerationStructures",
    "addAtTime",
    "_appendPreservedEntries",
    "rebuildAllEntityIds",
    "ensureId",
    "notifyObservers",
    "reserve",
]


def _demangle(name: str) -> str:
    """Shorten verbose C++ symbols for readable tables."""
    # Strip trailing ABI tags / template allocator noise
    s = name
    s = re.sub(r"std::__cxx11::", "std::", s)
    return s


def parse_callgrind_out(path: pathlib.Path) -> dict:
    """Parse a callgrind.out file for event totals and exact callee call counts."""
    events: list[str] = []
    summary: dict[str, int] = {}
    fn_names: dict[str, str] = {}
    callee_calls: collections.Counter[str] = collections.Counter()
    callee_ir: collections.Counter[str] = collections.Counter()

    current_cfn: str | None = None
    pending_calls: int = 0

    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("events:"):
            events = line.split(":", 1)[1].strip().split()
            continue
        if line.startswith("summary:"):
            vals = [int(v) for v in line.split(":", 1)[1].strip().split()]
            summary = dict(zip(events, vals))
            continue
        if line.startswith("fn="):
            val = line[3:]
            m = re.match(r"^\((\d+)\)\s*(.*)$", val)
            if m and m.group(2):
                fn_names[m.group(1)] = m.group(2)
            current_cfn = None
            pending_calls = 0
            continue
        if line.startswith("cfn="):
            val = line[4:]
            m = re.match(r"^\((\d+)\)\s*(.*)$", val)
            if m:
                if m.group(2):
                    fn_names[m.group(1)] = m.group(2)
                current_cfn = fn_names.get(m.group(1), val)
            else:
                current_cfn = val
            pending_calls = 0
            continue
        if line.startswith("calls=") and current_cfn is not None:
            parts = line[6:].split()
            if parts:
                pending_calls = int(parts[0])
                callee_calls[current_cfn] += pending_calls
            continue
        if pending_calls and current_cfn is not None and line[0].isdigit():
            # Inclusive cost line right after calls=...: "<line> <Ir> ..."
            parts = line.split()
            if len(parts) >= 2:
                callee_ir[current_cfn] += int(parts[1])
            pending_calls = 0

    # Collapse full symbol names into readable buckets + raw top callees
    matched_calls: dict[str, int] = {}
    for pat in INTERESTING_CALLEES:
        total = 0
        for sym, cnt in callee_calls.items():
            # Match substring (exact function name token)
            if pat == "getData" and "getMutableData" in sym:
                continue
            if pat == "append" and "_appendPreservedEntries" in sym:
                continue
            if pat in sym:
                total += cnt
        if total > 0:
            matched_calls[pat] = total

    top_callees = [
        {"symbol": _demangle(sym), "calls": cnt, "inclusive_ir": callee_ir[sym]}
        for sym, cnt in callee_ir.most_common(12)
        if cnt > 0
    ]

    return {
        "summary": summary,
        "matched_calls": matched_calls,
        "top_callees": top_callees,
    }


def run_case(binary: pathlib.Path, case: str, out_dir: pathlib.Path) -> dict:
    out_file = out_dir / f"callgrind.out.{case}"
    cmd = [
        "valgrind",
        "--tool=callgrind",
        "--collect-atstart=no",
        f"--toggle-collect=bench_ragged_{case}",
        "--cache-sim=yes",
        "--quiet",
        f"--callgrind-out-file={out_file}",
        str(binary),
        case,
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(
            f"Valgrind failed for '{case}' (rc={proc.returncode}):\n{proc.stderr}"
        )
    return parse_callgrind_out(out_file)


def print_results(results: dict[str, dict]) -> None:
    print("=== Callgrind Deterministic Instruction & Cache Summary ===")
    header = f"{'Case':<24} {'Ir (insns)':>14} {'Dr (reads)':>14} {'Dw (writes)':>14} {'LL misses':>12}"
    print(header)
    print("-" * len(header))
    for case, data in results.items():
        s = data["summary"]
        ir = s.get("Ir", 0)
        dr = s.get("Dr", 0)
        dw = s.get("Dw", 0)
        ll = s.get("DLmr", 0) + s.get("DLmw", 0) + s.get("ILmr", 0)
        print(f"{case:<24} {ir:>14,} {dr:>14,} {dw:>14,} {ll:>12,}")

    for case, data in results.items():
        print(f"\n--- {case}: key callee call counts ---")
        for name, cnt in sorted(data["matched_calls"].items(), key=lambda kv: -kv[1]):
            print(f"  {name:<32} {cnt:>8,} calls")


def print_comparison(before_path: pathlib.Path, after_path: pathlib.Path) -> None:
    before = json.loads(before_path.read_text(encoding="utf-8"))
    after = json.loads(after_path.read_text(encoding="utf-8"))

    print("=== Callgrind Before vs. After Comparison ===")
    header = (
        f"{'Case':<22} {'Metric':<12} {'Before':>14} {'After':>14} {'Delta':>14} {'Change':>9}"
    )
    print(header)
    print("-" * len(header))

    for case in before:
        if case not in after:
            continue
        bs = before[case]["summary"]
        as_ = after[case]["summary"]
        metrics = [
            ("Ir", bs.get("Ir", 0), as_.get("Ir", 0)),
            ("Dr", bs.get("Dr", 0), as_.get("Dr", 0)),
            ("Dw", bs.get("Dw", 0), as_.get("Dw", 0)),
            (
                "LL_miss",
                bs.get("DLmr", 0) + bs.get("DLmw", 0) + bs.get("ILmr", 0),
                as_.get("DLmr", 0) + as_.get("DLmw", 0) + as_.get("ILmr", 0),
            ),
        ]
        for idx, (m, bv, av) in enumerate(metrics):
            delta = av - bv
            pct = (100.0 * delta / bv) if bv else 0.0
            label = case if idx == 0 else ""
            print(f"{label:<22} {m:<12} {bv:>14,} {av:>14,} {delta:>+14,} {pct:>+8.1f}%")
        print()

        b_calls = before[case]["matched_calls"]
        a_calls = after[case]["matched_calls"]
        all_keys = sorted(set(b_calls) | set(a_calls))
        if all_keys:
            print(f"  Callee call counts ({case}):")
            for k in all_keys:
                bc = b_calls.get(k, 0)
                ac = a_calls.get(k, 0)
                if bc != ac or bc >= 10:
                    print(f"    {k:<30} {bc:>8,} -> {ac:>8,} ({ac - bc:+,})")
            print()


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Valgrind Callgrind benchmarks.")
    parser.add_argument("binary", nargs="?", type=pathlib.Path, help="Path to benchmark_callgrind")
    parser.add_argument("--cases", nargs="*", default=DEFAULT_CASES)
    parser.add_argument("--save", type=pathlib.Path, help="Write JSON results to file")
    parser.add_argument(
        "--compare",
        nargs=2,
        type=pathlib.Path,
        metavar=("BEFORE_JSON", "AFTER_JSON"),
        help="Compare two saved JSON result files",
    )
    args = parser.parse_args()

    if args.compare:
        print_comparison(args.compare[0], args.compare[1])
        return 0

    if not args.binary or not args.binary.exists():
        print("Error: specify path to benchmark_callgrind executable", file=sys.stderr)
        return 1

    results: dict[str, dict] = {}
    with tempfile.TemporaryDirectory(prefix="wt_callgrind_") as tmp:
        out_dir = pathlib.Path(tmp)
        for case in args.cases:
            results[case] = run_case(args.binary, case, out_dir)

    print_results(results)

    if args.save:
        args.save.parent.mkdir(parents=True, exist_ok=True)
        args.save.write_text(json.dumps(results, indent=2), encoding="utf-8")
        print(f"\nSaved Callgrind results to {args.save}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
