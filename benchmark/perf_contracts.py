#!/usr/bin/env python3
"""Single-source-of-truth parser and C++ header generator for Doxygen performance contracts.

Parses brace-free Doxygen tags in src/ headers:
    @perf_role  <RoleId>                 e.g. IO::Binary::AnalogTimeSeries::load
    @perf_time  <BigO>                   one of: (1), lgN, N, NlgN, N^2, N^3
    @perf_alloc <space-separated tokens> e.g. zero | linear_bytes max_bytes_per_elem=10

Supported @perf_alloc tokens:
    zero                       -> max_allocs = 0 (std::size_t)
    linear_bytes               -> max_bytes_ratio = 16.0 (double)
    linear_allocs              -> max_allocs_ratio = 16.0 (double)
    linear_transfers           -> max_transfer_ratio = 16.0 (double)
    max_allocs=<uint>          -> std::size_t
    max_bytes=<uint>           -> std::size_t
    max_bytes_per_elem=<uint>  -> std::size_t
    max_same_time_allocs=<uint>-> std::size_t
    max_allocs_per_elem=<float>-> double
    max_bytes_ratio=<float>    -> double
    max_allocs_ratio=<float>   -> double
    max_transfer_ratio=<float> -> double

Usage:
    python3 benchmark/perf_contracts.py --generate-header <out_path>
"""

from __future__ import annotations

import argparse
import collections
import dataclasses
import pathlib
import re
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent

DEFAULT_SCAN_DIRS: list[pathlib.Path] = [
    REPO_ROOT / "src/DataObjects",
    REPO_ROOT / "src/TimeFrame",
    REPO_ROOT / "src/Observer",
    REPO_ROOT / "src/IO/formats",
]

# Ordered complexity lattice matching Google Benchmark's JSON big_o strings.
BIG_O_RANK: dict[str, int] = {
    "(1)": 0,
    "lgN": 1,
    "N": 2,
    "NlgN": 3,
    "N^2": 4,
    "N^3": 5,
}

# Field name -> C++ type
UINT_ALLOC_FIELDS: set[str] = {
    "max_allocs",
    "max_bytes",
    "max_bytes_per_elem",
    "max_same_time_allocs",
}
DOUBLE_ALLOC_FIELDS: set[str] = {
    "max_allocs_per_elem",
    "max_bytes_ratio",
    "max_allocs_ratio",
    "max_transfer_ratio",
}

SHORTHAND_ALLOC_TOKENS: dict[str, tuple[str, int | float]] = {
    "zero": ("max_allocs", 0),
    "linear_bytes": ("max_bytes_ratio", 16.0),
    "linear_allocs": ("max_allocs_ratio", 16.0),
    "linear_transfers": ("max_transfer_ratio", 16.0),
}

PERF_ROLE_RE = re.compile(r"@perf_role\s+(\S+)")
PERF_TIME_RE = re.compile(r"@perf_time\s+(\S+)")
PERF_ALLOC_RE = re.compile(r"@perf_alloc\s+(.+?)\s*$")
COVERS_RE = re.compile(r"//\s*@covers\s+(\S+)")
BM_FUNC_RE = re.compile(r"\bvoid\s+(BM_[A-Za-z0-9_]+)\s*\(")
TEST_CASE_RE = re.compile(r'\bTEST_CASE\s*\(\s*"([^"]+)"')


@dataclasses.dataclass
class RoleContract:
    role_id: str
    file: pathlib.Path
    line: int
    time_complexity: str = ""
    alloc_raw: str = ""
    alloc_fields: dict[str, int | float] = dataclasses.field(default_factory=dict)

    @property
    def cpp_name(self) -> str:
        return self.role_id.replace("::", "_")

    def human_alloc_summary(self) -> str:
        if not self.alloc_raw:
            return "—"
        return self.alloc_raw


@dataclasses.dataclass
class CoverageInfo:
    contract_tests: list[str] = dataclasses.field(default_factory=list)
    scaling_bms: list[str] = dataclasses.field(default_factory=list)


def parse_alloc_tokens(raw: str, location: str) -> dict[str, int | float]:
    fields: dict[str, int | float] = {}
    for token in raw.split():
        if token in SHORTHAND_ALLOC_TOKENS:
            key, val = SHORTHAND_ALLOC_TOKENS[token]
            fields[key] = val
            continue
        if "=" not in token:
            raise ValueError(f"{location}: unknown @perf_alloc token '{token}'")
        key, val_str = token.split("=", 1)
        if key in UINT_ALLOC_FIELDS:
            val = int(val_str)
            if val < 0:
                raise ValueError(f"{location}: negative value for {key}: {val_str}")
            fields[key] = val
        elif key in DOUBLE_ALLOC_FIELDS:
            val = float(val_str)
            if val < 0.0:
                raise ValueError(f"{location}: negative value for {key}: {val_str}")
            fields[key] = val
        else:
            raise ValueError(f"{location}: unknown @perf_alloc field '{key}'")
    return fields


def scan_headers(scan_dirs: list[pathlib.Path] | None = None) -> dict[str, RoleContract]:
    if scan_dirs is None:
        scan_dirs = DEFAULT_SCAN_DIRS
    roles: dict[str, RoleContract] = {}
    for root in scan_dirs:
        if not root.exists():
            continue
        for hpp in sorted(root.rglob("*.hpp")):
            lines = hpp.read_text(encoding="utf-8", errors="ignore").splitlines()
            rel = hpp.relative_to(REPO_ROOT)
            for idx, line in enumerate(lines):
                m = PERF_ROLE_RE.search(line)
                if not m:
                    continue
                role_id = m.group(1).strip()
                time_c = ""
                alloc_raw = ""
                for lookahead in range(idx + 1, min(idx + 6, len(lines))):
                    next_line = lines[lookahead]
                    if PERF_ROLE_RE.search(next_line) or "*/" in next_line:
                        break
                    tm = PERF_TIME_RE.search(next_line)
                    if tm:
                        time_c = tm.group(1).strip()
                        if time_c not in BIG_O_RANK:
                            raise ValueError(
                                f"{rel}:{lookahead + 1}: invalid @perf_time '{time_c}' "
                                f"(expected one of {sorted(BIG_O_RANK.keys())})"
                            )
                    am = PERF_ALLOC_RE.search(next_line)
                    if am:
                        alloc_raw = am.group(1).strip()

                alloc_fields = (
                    parse_alloc_tokens(alloc_raw, f"{rel}:{idx + 1}") if alloc_raw else {}
                )
                if role_id not in roles:
                    roles[role_id] = RoleContract(
                        role_id=role_id,
                        file=rel,
                        line=idx + 1,
                        time_complexity=time_c,
                        alloc_raw=alloc_raw,
                        alloc_fields=alloc_fields,
                    )
    return roles


def scan_benchmarks() -> tuple[dict[str, CoverageInfo], dict[str, list[str]]]:
    """Return (role_id -> CoverageInfo, bm_name -> list of covered role_ids)."""
    cov: dict[str, CoverageInfo] = collections.defaultdict(CoverageInfo)
    bm_to_roles: dict[str, list[str]] = collections.defaultdict(list)

    contracts_dir = REPO_ROOT / "benchmark/contracts"
    if contracts_dir.exists():
        for test_file in sorted(contracts_dir.glob("*.test.cpp")):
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
                        cov[rid].contract_tests.append(tm.group(1))
                    pending.clear()
                elif line.strip() and not line.strip().startswith("//"):
                    pending.clear()

    scaling_dir = REPO_ROOT / "benchmark/scaling"
    if scaling_dir.exists():
        for bm_file in sorted(scaling_dir.glob("*.benchmark.cpp")):
            lines = bm_file.read_text(encoding="utf-8", errors="ignore").splitlines()
            pending = []
            for line in lines:
                cm = COVERS_RE.search(line)
                if cm:
                    pending.append(cm.group(1).strip())
                    continue
                bm = BM_FUNC_RE.search(line)
                if bm and pending:
                    bm_name = bm.group(1)
                    for rid in pending:
                        cov[rid].scaling_bms.append(bm_name)
                        bm_to_roles[bm_name].append(rid)
                    pending.clear()
                elif line.strip() and not line.strip().startswith("//"):
                    pending.clear()

    return cov, bm_to_roles


def render_cpp_header(roles: dict[str, RoleContract]) -> str:
    lines: list[str] = [
        "/**",
        " * @file PerfContracts.gen.hpp",
        " * @brief Auto-generated performance contract constants from Doxygen @perf_role/@perf_time/@perf_alloc tags.",
        " *",
        " * DO NOT EDIT BY HAND. Edit the Doxygen tags in src/ headers instead;",
        " * benchmark/perf_contracts.py regenerates this file automatically at build time.",
        " */",
        "#ifndef WT_BENCHMARK_PERF_CONTRACTS_GEN_HPP",
        "#define WT_BENCHMARK_PERF_CONTRACTS_GEN_HPP",
        "",
        "#include <cstddef>",
        "#include <string_view>",
        "",
        "namespace wt_benchmark::perf_contracts {",
        "",
    ]

    for rid in sorted(roles.keys()):
        rc = roles[rid]
        lines.append(f"// Source: {rc.file}:{rc.line}")
        lines.append(f"struct {rc.cpp_name} {{")
        lines.append(f'    static constexpr std::string_view role_id = "{rc.role_id}";')
        lines.append(f'    static constexpr std::string_view time_complexity = "{rc.time_complexity}";')
        for key in sorted(rc.alloc_fields.keys()):
            val = rc.alloc_fields[key]
            if key in UINT_ALLOC_FIELDS:
                lines.append(f"    static constexpr std::size_t {key} = {int(val)};")
            else:
                lines.append(f"    static constexpr double {key} = {float(val)!r};")
        lines.append("};")
        lines.append("")

    lines.append("}// namespace wt_benchmark::perf_contracts")
    lines.append("")
    lines.append("#endif// WT_BENCHMARK_PERF_CONTRACTS_GEN_HPP")
    lines.append("")
    return "\n".join(lines)


def write_if_changed(path: pathlib.Path, content: str) -> bool:
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() and path.read_text(encoding="utf-8") == content:
        return False
    path.write_text(content, encoding="utf-8")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description="Parse Doxygen performance contracts and emit C++ header.")
    parser.add_argument(
        "--generate-header",
        type=pathlib.Path,
        required=True,
        help="Output path for generated PerfContracts.gen.hpp",
    )
    args = parser.parse_args()

    roles = scan_headers()
    header = render_cpp_header(roles)
    changed = write_if_changed(args.generate_header, header)
    status = "updated" if changed else "up-to-date"
    print(f"[perf_contracts] {len(roles)} Doxygen contracts parsed ({status}: {args.generate_header})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
