#!/usr/bin/env python3
"""Inventory and diff-check compiler warnings across WhiskerToolbox via -fsyntax-only.

Reads compile_commands.json and runs the configured compiler with -fsyntax-only in
parallel without writing object files or invalidating the CMake build cache.
Deduplicates warnings by (file, line, col, -Wflag) so header warnings are counted
once rather than per translation unit.

Usage:
    python3 tools/static_analysis/warning_audit.py
    python3 tools/static_analysis/warning_audit.py --diff main
    python3 tools/static_analysis/warning_audit.py --flag -Woverloaded-virtual
    python3 tools/static_analysis/warning_audit.py --module src/DataObjects
    python3 tools/static_analysis/warning_audit.py --json /tmp/warnings.json
"""

from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
import re
import shlex
import subprocess
import sys
import time

# Matches Clang / GCC diagnostics: /abs/path:line:col: warning: message [-Wflag]
WARN_RE = re.compile(
    r"^([^:\n]+):(\d+):(\d+): warning: (.+?) \[(-W[^\]]+)\]$"
)

# High-value bug/correctness flags to explicitly highlight when count == 0
CANDIDATE_FLOOR_FLAGS = [
    "-Wreturn-type",
    "-Wuninitialized",
    "-Wsometimes-uninitialized",
    "-Winit-self",
    "-Wnull-dereference",
    "-Wreturn-stack-address",
    "-Wdangling",
    "-Wdangling-gsl",
    "-Wnon-virtual-dtor",
    "-Wdelete-non-virtual-dtor",
    "-Woverloaded-virtual",
    "-Winconsistent-missing-override",
    "-Wreorder-ctor",
    "-Wimplicit-fallthrough",
    "-Wswitch",
    "-Wdangling-else",
    "-Wformat",
    "-Wformat-security",
    "-Wpessimizing-move",
    "-Wredundant-move",
    "-Wself-assign",
    "-Wself-move",
    "-Wunused-result",
]


def get_repo_root() -> str:
    return subprocess.check_output(
        ["git", "rev-parse", "--show-toplevel"], text=True
    ).strip()


def git_changed_cpps(repo_root: str, base_ref: str, include_tests: bool) -> set[str]:
    diff_out = subprocess.check_output(
        ["git", "diff", "--name-only", "--diff-filter=ACMRT", base_ref],
        cwd=repo_root,
        text=True,
    )
    untracked_out = subprocess.check_output(
        ["git", "ls-files", "--others", "--exclude-standard"],
        cwd=repo_root,
        text=True,
    )
    changed: set[str] = set()
    for rel in (diff_out + "\n" + untracked_out).splitlines():
        rel = rel.strip()
        if not rel.startswith("src/") or not rel.endswith((".cpp", ".cc", ".cxx", ".c")):
            continue
        if not include_tests and ".test." in rel:
            continue
        changed.add(os.path.normpath(os.path.join(repo_root, rel)))
    return changed


def to_syntax_only_cmd(command: str) -> list[str]:
    """Rewrite a compile_commands.json command into a side-effect-free -fsyntax-only invocation."""
    toks = shlex.split(command)
    out: list[str] = []
    i = 0
    while i < len(toks):
        t = toks[i]
        # Strip flags that take an argument and produce build artifacts
        if t in ("-o", "-MF", "-MT", "-MQ"):
            i += 2
            continue
        if t in ("-c", "-MD", "-MMD", "-MP", "-ftime-trace", "-fcolor-diagnostics"):
            i += 1
            continue
        if t.startswith("-o") and len(t) > 2:
            i += 1
            continue
        out.append(t)
        i += 1

    out.extend([
        "-fsyntax-only",
        "-fno-color-diagnostics",
        "-fdiagnostics-show-option",
        "-Wno-unused-command-line-argument",
    ])
    return out


def module_bucket(rel_path: str) -> str:
    """Group src/ paths into readable top-level modules."""
    parts = rel_path.split("/")
    if len(parts) >= 3 and parts[0] == "src":
        if parts[1] in ("DataObjects", "WhiskerToolbox", "IO", "TransformsV2"):
            return "/".join(parts[:3])
        return "/".join(parts[:2])
    return "/".join(parts[:2])


def is_in_scope(
    norm_path: str,
    repo_root: str,
    include_tests: bool,
    module_prefix: str | None,
) -> str | None:
    src_prefix = os.path.join(repo_root, "src") + os.sep
    if not norm_path.startswith(src_prefix):
        return None
    rel = os.path.relpath(norm_path, repo_root).replace("\\", "/")
    if "_autogen" in rel or "cmake_pch" in rel:
        return None
    if not include_tests and (".test." in rel or "/tests/" in rel):
        return None
    if module_prefix and not rel.startswith(module_prefix):
        return None
    return rel


def run_one(entry: dict) -> tuple[str, int, str]:
    filepath = os.path.normpath(entry["file"])
    cmd = to_syntax_only_cmd(entry["command"])
    cwd = entry.get("directory") or None
    proc = subprocess.run(
        cmd,
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    return filepath, proc.returncode, proc.stdout


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Inventory or diff-check Clang/GCC compiler warnings via -fsyntax-only."
    )
    parser.add_argument(
        "--build-dir",
        default=os.environ.get("BUILD_DIR", "out/build/Clang/Release"),
        help="CMake build directory containing compile_commands.json (default: out/build/Clang/Release)",
    )
    parser.add_argument(
        "-j", "--jobs",
        type=int,
        default=int(os.environ.get("JOBS", str(min(os.cpu_count() or 4, 8)))),
        help="Parallel compiler workers (default: min(nproc, 8))",
    )
    parser.add_argument(
        "--diff",
        nargs="?",
        const="HEAD",
        default=None,
        metavar="BASE_REF",
        help="Only check git-changed production .cpp files relative to BASE_REF (default: HEAD)",
    )
    parser.add_argument(
        "--include-tests",
        action="store_true",
        help="Include *.test.cpp / *.test.hpp files in scan and output",
    )
    parser.add_argument(
        "--module",
        default=None,
        help="Filter TUs and diagnostics to paths starting with this prefix (e.g. src/DataObjects)",
    )
    parser.add_argument(
        "--flag",
        default=None,
        help="Print every unique diagnostic site matching this warning flag (e.g. -Woverloaded-virtual)",
    )
    parser.add_argument(
        "--top-modules",
        type=int,
        default=25,
        help="Number of top modules to print in module breakdown (default: 25)",
    )
    parser.add_argument(
        "--json",
        dest="json_out",
        default=None,
        help="Write full deduplicated report JSON to this path",
    )
    args = parser.parse_args()

    repo_root = get_repo_root()
    build_dir = args.build_dir
    if not os.path.isabs(build_dir):
        build_dir = os.path.join(repo_root, build_dir)
    cc_path = os.path.join(build_dir, "compile_commands.json")
    if not os.path.isfile(cc_path):
        print(f"Error: compile_commands.json not found at {cc_path}", file=sys.stderr)
        return 1

    with open(cc_path, encoding="utf-8") as f:
        cc = json.load(f)

    module_prefix = args.module.rstrip("/") if args.module else None
    seen_files: set[str] = set()
    entries: list[dict] = []
    for e in cc:
        norm = os.path.normpath(e["file"])
        if norm in seen_files:
            continue
        rel = is_in_scope(norm, repo_root, args.include_tests, module_prefix)
        if rel is None:
            continue
        seen_files.add(norm)
        entries.append(e)

    if args.diff is not None:
        changed = git_changed_cpps(repo_root, args.diff, args.include_tests)
        entries = [e for e in entries if os.path.normpath(e["file"]) in changed]
        if not entries:
            print(f"No changed C++ source files matching scope relative to {args.diff}.")
            return 0

    entries.sort(key=lambda e: e["file"])
    print(
        f"Scanning {len(entries)} TU(s) from {os.path.relpath(build_dir, repo_root)} "
        f"with -fsyntax-only ({args.jobs} workers)...",
        flush=True,
    )

    t0 = time.time()
    failed_tus: list[tuple[str, int, str]] = []
    raw_count = 0
    unique_map: dict[tuple[str, int, int, str], str] = {}
    flag_raw_counts: Counter[str] = Counter()

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futs = {pool.submit(run_one, e): e for e in entries}
        done = 0
        for fut in as_completed(futs):
            fp, rc, out = fut.result()
            done += 1
            if rc != 0:
                failed_tus.append((os.path.relpath(fp, repo_root), rc, out))
            if len(entries) >= 50 and (done % 100 == 0 or done == len(entries)):
                print(
                    f"  [{done:4d}/{len(entries)}] elapsed {time.time() - t0:.1f}s "
                    f"(unique warnings so far: {len(unique_map)})",
                    flush=True,
                )

            for line in out.splitlines():
                m = WARN_RE.match(line)
                if not m:
                    continue
                wpath_raw, ln_s, col_s, msg, flag = m.groups()
                wpath = os.path.normpath(
                    wpath_raw if os.path.isabs(wpath_raw) else os.path.join(build_dir, wpath_raw)
                )
                rel = is_in_scope(wpath, repo_root, args.include_tests, module_prefix)
                if rel is None:
                    continue
                raw_count += 1
                flag_raw_counts[flag] += 1
                key = (rel, int(ln_s), int(col_s), flag)
                if key not in unique_map:
                    unique_map[key] = msg

    elapsed = time.time() - t0

    flag_unique_counts: Counter[str] = Counter()
    module_unique_counts: Counter[str] = Counter()
    by_flag: dict[str, list[tuple[str, int, int, str]]] = defaultdict(list)

    for (rel, ln, col, flag), msg in unique_map.items():
        flag_unique_counts[flag] += 1
        module_unique_counts[module_bucket(rel)] += 1
        by_flag[flag].append((rel, ln, col, msg))

    for flag in by_flag:
        by_flag[flag].sort()

    print()
    print("=" * 78)
    print(
        f"Summary: {len(entries)} TU(s) in {elapsed:.1f}s | "
        f"{len(unique_map)} unique warning(s) ({raw_count} raw) across "
        f"{len(flag_unique_counts)} distinct flag(s) | "
        f"{len(failed_tus)} TU error(s)"
    )
    print("=" * 78)

    if failed_tus:
        print("\nFailed TUs (first 10):")
        for rel, rc, out in failed_tus[:10]:
            first_err = next((l for l in out.splitlines() if "error:" in l), f"rc={rc}")
            print(f"  {rel}: {first_err}")

    if args.flag:
        sites = by_flag.get(args.flag, [])
        print(f"\nUnique sites for [{args.flag}] ({len(sites)}):")
        for rel, ln, col, msg in sites:
            print(f"  {rel}:{ln}:{col}: {msg}")
    else:
        # 1. Highlight zero-warning candidate floor flags
        if args.diff is None and not module_prefix:
            zero_flags = [f for f in CANDIDATE_FLOOR_FLAGS if flag_unique_counts.get(f, 0) == 0]
            nonzero_candidates = [
                (flag_unique_counts[f], f)
                for f in CANDIDATE_FLOOR_FLAGS
                if flag_unique_counts.get(f, 0) > 0
            ]
            nonzero_candidates.sort()
            print(f"\nCandidate floor flags ALREADY at 0 unique warnings ({len(zero_flags)}):")
            for f in zero_flags:
                print(f"  0  {f}")
            if nonzero_candidates:
                print(f"\nCandidate floor flags with >0 unique warnings ({len(nonzero_candidates)}):")
                for cnt, f in nonzero_candidates:
                    print(f"  {cnt:5d}  {f}")

        # 2. Full histogram sorted ascending by unique count
        print(f"\nAll firing warning flags ({len(flag_unique_counts)}, sorted by unique count):")
        print(f"  {'Unique':>7}  {'Raw':>7}  Flag")
        print(f"  {'-' * 7}  {'-' * 7}  {'-' * 40}")
        for flag, ucnt in sorted(flag_unique_counts.items(), key=lambda kv: (kv[1], kv[0])):
            print(f"  {ucnt:7d}  {flag_raw_counts[flag]:7d}  {flag}")

        # 3. Module breakdown
        if module_unique_counts:
            print(f"\nTop {min(args.top_modules, len(module_unique_counts))} modules by unique warnings:")
            print(f"  {'Unique':>7}  Module")
            print(f"  {'-' * 7}  {'-' * 45}")
            for mod, cnt in module_unique_counts.most_common(args.top_modules):
                print(f"  {cnt:7d}  {mod}")

        # In --diff mode, also print every unique diagnostic site
        if args.diff is not None and unique_map:
            print("\nDiagnostics in diff:")
            for (rel, ln, col, flag), msg in sorted(unique_map.items()):
                print(f"  [{flag}] {rel}:{ln}:{col}: {msg}")

    if args.json_out:
        payload = {
            "build_dir": os.path.relpath(build_dir, repo_root),
            "tus_scanned": len(entries),
            "failed_tus": [rel for rel, _, _ in failed_tus],
            "elapsed_sec": round(elapsed, 2),
            "raw_warnings": raw_count,
            "unique_warnings": len(unique_map),
            "by_flag_unique": dict(flag_unique_counts.most_common()),
            "by_flag_raw": dict(flag_raw_counts.most_common()),
            "by_module_unique": dict(module_unique_counts.most_common()),
            "diagnostics": [
                {"file": rel, "line": ln, "col": col, "flag": flag, "message": msg}
                for (rel, ln, col, flag), msg in sorted(unique_map.items())
            ],
        }
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump(payload, f, indent=2)
        print(f"\nSaved full JSON report to {args.json_out}")

    if failed_tus:
        return 1
    return 2 if (args.diff is not None and unique_map) else 0


if __name__ == "__main__":
    raise SystemExit(main())
