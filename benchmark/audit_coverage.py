#!/usr/bin/env python3
"""Audit performance contract & scaling coverage from Doxygen @perf_role tags.

Scans:
  1. src/{DataObjects,TimeFrame,Observer,IO/formats}/**/*.hpp for:
       @perf_role{<Entity>::<role>}
       @perf_role{IO::<Format>::<DataObject>::<load|save>}
       @perf_contract{<description>}
  2. benchmark/contracts/*.test.cpp and benchmark/scaling/*.benchmark.cpp for:
       // @covers <role_id>
  3. Optional Google Benchmark JSON (scaling_results.json) for live fitted Big-O.

Prints two live, non-blocking coverage matrices:
  - Table 1: DataObjects x Abstract Performance Roles
  - Table 2: IO Formats x DataObjects (load / save)

Usage:
    python3 benchmark/audit_coverage.py
    python3 benchmark/audit_coverage.py --markdown
    python3 benchmark/audit_coverage.py --results path/to/scaling_results.json
"""

from __future__ import annotations

import argparse
import collections
import dataclasses
import json
import pathlib
import re
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_SCAN_DIRS = [
    REPO_ROOT / "src/DataObjects",
    REPO_ROOT / "src/TimeFrame",
    REPO_ROOT / "src/Observer",
    REPO_ROOT / "src/IO/formats",
]
DEFAULT_RESULTS_JSON = REPO_ROOT / "out/build/Clang/Release/benchmark/scaling_results.json"

PERF_ROLE_RE = re.compile(r"@perf_role\{([^}]+)\}")
PERF_CONTRACT_RE = re.compile(r"@perf_contract\{([^}]+)\}")
COVERS_RE = re.compile(r"//\s*@covers\s+(\S+)")
BM_FUNC_RE = re.compile(r"\bvoid\s+(BM_[A-Za-z0-9_]+)\s*\(")
TEST_CASE_RE = re.compile(r'\bTEST_CASE\s*\(\s*"([^"]+)"')


@dataclasses.dataclass
class RoleDecl:
    role_id: str
    file: pathlib.Path
    line: int
    contract: str = ""


@dataclasses.dataclass
class CoverageInfo:
    contracts: list[str] = dataclasses.field(default_factory=list)
    scaling_bms: list[str] = dataclasses.field(default_factory=list)


def scan_headers(scan_dirs: list[pathlib.Path]) -> dict[str, RoleDecl]:
    roles: dict[str, RoleDecl] = {}
    for root in scan_dirs:
        if not root.exists():
            continue
        for hpp in sorted(root.rglob("*.hpp")):
            lines = hpp.read_text(encoding="utf-8", errors="ignore").splitlines()
            for idx, line in enumerate(lines):
                m = PERF_ROLE_RE.search(line)
                if not m:
                    continue
                role_id = m.group(1).strip()
                contract = ""
                for lookahead in range(idx + 1, min(idx + 5, len(lines))):
                    cm = PERF_CONTRACT_RE.search(lines[lookahead])
                    if cm:
                        contract = cm.group(1).strip()
                        break
                if role_id not in roles:
                    roles[role_id] = RoleDecl(
                        role_id=role_id,
                        file=hpp.relative_to(REPO_ROOT),
                        line=idx + 1,
                        contract=contract,
                    )
    return roles


def scan_benchmarks() -> dict[str, CoverageInfo]:
    cov: dict[str, CoverageInfo] = collections.defaultdict(CoverageInfo)

    for test_file in sorted((REPO_ROOT / "benchmark/contracts").glob("*.test.cpp")):
        lines = test_file.read_text(encoding="utf-8", errors="ignore").splitlines()
        pending: list[str] = []
        for line in lines:
            cm = COVERS_RE.search(line)
            if cm:
                pending.append(cm.group(1).strip())
                continue
            tm = TEST_CASE_RE.search(line)
            if tm and pending:
                for rid in pending:
                    cov[rid].contracts.append(tm.group(1))
                pending.clear()
            elif line.strip() and not line.strip().startswith("//"):
                pending.clear()

    for bm_file in sorted((REPO_ROOT / "benchmark/scaling").glob("*.benchmark.cpp")):
        lines = bm_file.read_text(encoding="utf-8", errors="ignore").splitlines()
        pending = []
        for line in lines:
            cm = COVERS_RE.search(line)
            if cm:
                pending.append(cm.group(1).strip())
                continue
            bm = BM_FUNC_RE.search(line)
            if bm and pending:
                for rid in pending:
                    cov[rid].scaling_bms.append(bm.group(1))
                pending.clear()
            elif line.strip() and not line.strip().startswith("//"):
                pending.clear()

    return cov


def load_bigo_map(results_path: pathlib.Path | None) -> dict[str, str]:
    if not results_path or not results_path.exists():
        return {}
    data = json.loads(results_path.read_text(encoding="utf-8"))
    return {
        b["run_name"]: b.get("big_o", "?")
        for b in data.get("benchmarks", [])
        if b.get("aggregate_name") == "BigO"
    }


def format_cell(role_id: str | None, cov: dict[str, CoverageInfo], bigo_map: dict[str, str]) -> str:
    if role_id is None:
        return "—"
    info = cov.get(role_id)
    if not info or (not info.contracts and not info.scaling_bms):
        return "UNTESTED"

    parts: list[str] = []
    if info.contracts:
        parts.append("C")
    if info.scaling_bms:
        bigos = [bigo_map[bm] for bm in info.scaling_bms if bm in bigo_map]
        if bigos:
            # Show unique fitted Big-O classes
            uniq = list(dict.fromkeys(bigos))
            parts.append(f"S({'/'.join(uniq)})")
        else:
            parts.append("S")
    return "+".join(parts)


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
    parser = argparse.ArgumentParser(description="Audit Doxygen @perf_role benchmark coverage.")
    parser.add_argument("--markdown", action="store_true", help="Output GitHub/Quarto Markdown tables")
    parser.add_argument(
        "--results",
        type=pathlib.Path,
        default=DEFAULT_RESULTS_JSON,
        help="Optional Google Benchmark JSON for live Big-O annotations",
    )
    args = parser.parse_args()

    roles = scan_headers(DEFAULT_SCAN_DIRS)
    cov = scan_benchmarks()
    bigo_map = load_bigo_map(args.results)

    # Split into DataObject roles (<Type>::<role>) vs IO roles (IO::<Format>::<Type>::<op>)
    do_roles: dict[tuple[str, str], RoleDecl] = {}
    io_roles: dict[tuple[str, str, str], RoleDecl] = {}

    for rid, decl in roles.items():
        parts = rid.split("::")
        if len(parts) == 4 and parts[0] == "IO":
            _, fmt, dtype, op = parts
            io_roles[(fmt, dtype, op)] = decl
        elif len(parts) == 2:
            entity, role = parts
            do_roles[(entity, role)] = decl

    # ── Table 1: DataObjects x Abstract Roles ────────────────────────────
    preferred_roles = [
        "bulk_move_construct",
        "monotonic_append",
        "steady_query",
        "zero_copy_view",
        "bulk_remove",
        "bulk_transfer",
        "notify_fanout",
    ]
    found_roles = sorted({r for _, r in do_roles})
    ordered_roles = [r for r in preferred_roles if r in found_roles] + [
        r for r in found_roles if r not in preferred_roles
    ]
    entities = sorted({e for e, _ in do_roles})

    do_headers = ["DataObject"] + ordered_roles
    do_rows: list[list[str]] = []
    for entity in entities:
        row = [entity]
        for role in ordered_roles:
            decl = do_roles.get((entity, role))
            row.append(format_cell(decl.role_id if decl else None, cov, bigo_map))
        do_rows.append(row)

    print("=== Table 1: DataObjects x Performance Roles (C=Contract, S=Scaling) ===")
    print(render_table(do_headers, do_rows, args.markdown))
    print()

    # ── Table 2: IO Formats x DataObjects (load / save) ──────────────────
    formats = sorted({fmt for fmt, _, _ in io_roles})
    io_dtypes = sorted({dtype for _, dtype, _ in io_roles})

    io_headers = ["IO Format"] + io_dtypes
    io_rows: list[list[str]] = []
    for fmt in formats:
        row = [fmt]
        for dtype in io_dtypes:
            load_decl = io_roles.get((fmt, dtype, "load"))
            save_decl = io_roles.get((fmt, dtype, "save"))
            if not load_decl and not save_decl:
                row.append("—")
                continue
            parts: list[str] = []
            if load_decl:
                parts.append(f"L:{format_cell(load_decl.role_id, cov, bigo_map)}")
            if save_decl:
                parts.append(f"S:{format_cell(save_decl.role_id, cov, bigo_map)}")
            row.append(" ".join(parts))
        io_rows.append(row)

    print("=== Table 2: IO Formats x DataObjects (L=load, S=save; C=Contract, S(...)=Scaling) ===")
    print(render_table(io_headers, io_rows, args.markdown))
    print()

    # ── Summary & Uncovered Action List ──────────────────────────────────
    total = len(roles)
    with_contract = sum(1 for rid in roles if cov.get(rid) and cov[rid].contracts)
    with_scaling = sum(1 for rid in roles if cov.get(rid) and cov[rid].scaling_bms)
    untested = [decl for rid, decl in sorted(roles.items()) if not cov.get(rid) or (not cov[rid].contracts and not cov[rid].scaling_bms)]

    print(
        f"Summary: {total} tagged @perf_role APIs | "
        f"{with_contract} with Layer 1 contract | "
        f"{with_scaling} with Layer 2 scaling | "
        f"{len(untested)} untested"
    )
    if untested:
        print("\nUntested @perf_role APIs:")
        for decl in untested:
            note = f"  [{decl.contract}]" if decl.contract else ""
            print(f"  - {decl.role_id:<40} ({decl.file}:{decl.line}){note}")

    # Warn if any @covers tag references a role not declared with @perf_role
    orphan_covers = sorted(rid for rid in cov if rid not in roles)
    if orphan_covers:
        print("\nNote: @covers tags without a matching @perf_role declaration:")
        for rid in orphan_covers:
            print(f"  - {rid}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
