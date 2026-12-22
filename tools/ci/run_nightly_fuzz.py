#!/usr/bin/env python3
"""Unified runner for ShadowOracle stateful campaigns and Google FuzzTest coverage campaigns.

Usable identically on a local Linux workstation and in GitHub Actions:
  - Stage 1 (shadow-oracle): runs the three randomized ShadowOracle v2 suites in
    `test_entity_state_machine` with `WT_FUZZ_*` campaign scaling and Swarm Testing.
  - Stage 2 (fuzztest): dynamically discovers every CTest entry labeled `fuzz`
    (`add_fuzz_test(...)`), runs each binary in parallel across CPU workers with
    a per-binary total budget (`--fuzz_for=<sec>s --time_budget_type=total`) and
    persistent coverage/crash directories under `--corpus-dir`.
  - Emits a structured JSON report (`--report-json`) and Markdown summary
    (`--summary-md`) containing exact one-command local reproducers for every failure.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import dataclasses
import datetime
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time
from typing import Any


REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]

SHADOW_ORACLE_SUITES: list[tuple[str, str]] = [
    (
        "RegistryCommandFuzzer",
        "ShadowOracle - 1000-seed randomized RegistryCommandFuzzer",
    ),
    (
        "DataObjectMethodTable",
        "ShadowOracle - 1000-seed randomized method-bucket fuzzer",
    ),
    (
        "CowViewIsolationVerifier",
        "ShadowOracle - 1000-seed fuzzer enforces Law A3 CoW view isolation",
    ),
]


@dataclasses.dataclass(frozen=True)
class ProfileDefaults:
    seeds: int | None
    steps: int | None
    base_seed: str | None
    swarm_fraction: float | None
    fuzz_for_sec: int


PROFILES: dict[str, ProfileDefaults] = {
    "smoke": ProfileDefaults(
        seeds=None,
        steps=None,
        base_seed=None,
        swarm_fraction=None,
        fuzz_for_sec=0,
    ),
    "burn": ProfileDefaults(
        seeds=50_000,
        steps=64,
        base_seed="date",
        swarm_fraction=0.70,
        fuzz_for_sec=90,
    ),
    "nightly": ProfileDefaults(
        seeds=300_000,
        steps=80,
        base_seed="date",
        swarm_fraction=0.75,
        fuzz_for_sec=480,
    ),
}


@dataclasses.dataclass
class FuzzBinarySpec:
    ctest_name: str
    binary_name: str
    executable: pathlib.Path
    working_dir: pathlib.Path
    extra_env: dict[str, str]


@dataclasses.dataclass
class SuiteResult:
    stage: str
    name: str
    ok: bool
    returncode: int
    elapsed_sec: float
    command: str
    reproducer: str | None = None
    details: dict[str, Any] = dataclasses.field(default_factory=dict)
    log_tail: str = ""


def _load_presets(repo_root: pathlib.Path) -> dict[str, dict[str, Any]]:
    configure_presets: dict[str, dict[str, Any]] = {}
    for filename in ("CMakePresets.json", "CMakeUserPresets.json"):
        path = repo_root / filename
        if not path.is_file():
            continue
        data = json.loads(path.read_text(encoding="utf-8"))
        for entry in data.get("configurePresets", []):
            name = entry.get("name")
            if name:
                configure_presets[name] = entry
    return configure_presets


def _resolve_binary_dir_from_presets(
    preset_name: str,
    configure_presets: dict[str, dict[str, Any]],
    repo_root: pathlib.Path,
) -> pathlib.Path | None:
    visited: set[str] = set()

    def lookup(name: str) -> str | None:
        if name in visited or name not in configure_presets:
            return None
        visited.add(name)
        entry = configure_presets[name]
        if "binaryDir" in entry:
            return str(entry["binaryDir"])
        inherits = entry.get("inherits", [])
        if isinstance(inherits, str):
            inherits = [inherits]
        for parent in inherits:
            found = lookup(parent)
            if found:
                return found
        return None

    raw = lookup(preset_name)
    if not raw:
        return None
    expanded = raw.replace("${sourceDir}", str(repo_root))
    return pathlib.Path(expanded)


def resolve_build_dir(preset: str, explicit_build_dir: str | None) -> pathlib.Path:
    if explicit_build_dir:
        return pathlib.Path(explicit_build_dir).resolve()
    presets = _load_presets(REPO_ROOT)
    resolved = _resolve_binary_dir_from_presets(preset, presets, REPO_ROOT)
    if resolved is not None:
        return resolved.resolve()
    raise RuntimeError(
        f"Could not resolve binaryDir for preset '{preset}'. Pass --build-dir explicitly."
    )


def resolve_ctest_executable(explicit_ctest: str | None, build_dir: pathlib.Path) -> str:
    if explicit_ctest:
        return explicit_ctest
    found = shutil.which("ctest")
    if found:
        return found
    cache_path = build_dir / "CMakeCache.txt"
    if cache_path.is_file():
        for line in cache_path.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("CMAKE_CTEST_COMMAND:"):
                candidate = line.split("=", 1)[1].strip()
                if candidate and pathlib.Path(candidate).is_file():
                    return candidate
    for fallback in ("/snap/bin/ctest", "/usr/local/bin/ctest", "/usr/bin/ctest"):
        if pathlib.Path(fallback).is_file():
            return fallback
    raise RuntimeError("Could not locate 'ctest'. Pass --ctest /path/to/ctest.")


def _tail_lines(text: str, max_lines: int = 40) -> str:
    lines = text.splitlines()
    if len(lines) <= max_lines:
        return text.strip()
    return "\n".join(lines[-max_lines:]).strip()


def _parse_shadow_oracle_output(
    output: str,
    preset: str,
    test_pattern: str,
) -> tuple[dict[str, Any], str | None]:
    details: dict[str, Any] = {}
    banner_match = re.search(
        r"\[WT_FUZZ\]\s+suite=(\S+)\s+seeds=(\d+)\s+steps=(\d+)\s+base_seed=(0x[0-9a-fA-F]+)\s+\((\d+)\)\s+swarm_fraction=([0-9.]+)\s+threads=(\d+)",
        output,
    )
    if banner_match:
        details["seeds"] = int(banner_match.group(2))
        details["steps"] = int(banner_match.group(3))
        details["base_seed_hex"] = banner_match.group(4)
        details["base_seed"] = int(banner_match.group(5))
        details["swarm_fraction"] = float(banner_match.group(6))
        details["threads"] = int(banner_match.group(7))

    # Normalize CTest verbose per-line prefixes ("110: ") before matching wrapped lines
    normalized = re.sub(r"(?m)^\d+:\s?", "", output)
    swarm_match = re.search(r"(Active swarm \([^)]+\):\s*\[[^\]]*\])", normalized)
    if swarm_match:
        details["active_swarm"] = " ".join(swarm_match.group(1).split())

    seed_match = re.search(
        r"(?:Failing seed=|FAILED at seed=)(0x[0-9a-fA-F]+|\d+)", normalized
    )
    reproducer: str | None = None
    if seed_match:
        failing_seed = seed_match.group(1)
        details["failing_seed"] = failing_seed
        env_parts = [f"WT_FUZZ_SINGLE_SEED={failing_seed}"]
        if "steps" in details:
            env_parts.append(f"WT_FUZZ_STEPS={details['steps']}")
        if "swarm_fraction" in details:
            env_parts.append(f"WT_FUZZ_SWARM_FRACTION={details['swarm_fraction']:.2f}")
        env_prefix = " ".join(env_parts)
        reproducer = (
            f'{env_prefix} ctest --preset {preset} '
            f'-R "{test_pattern}" --output-on-failure'
        )
    return details, reproducer


def run_shadow_oracle_stage(
    *,
    ctest_bin: str,
    preset: str,
    seeds: int | None,
    steps: int | None,
    base_seed: str | None,
    swarm_fraction: float | None,
    threads: int | None,
    fail_fast: bool,
) -> list[SuiteResult]:
    results: list[SuiteResult] = []

    env = os.environ.copy()
    if seeds is not None:
        env["WT_FUZZ_SEEDS"] = str(seeds)
    if steps is not None:
        env["WT_FUZZ_STEPS"] = str(steps)
    if base_seed is not None:
        env["WT_FUZZ_BASE_SEED"] = str(base_seed)
    if swarm_fraction is not None:
        env["WT_FUZZ_SWARM_FRACTION"] = f"{swarm_fraction:.4f}"
    if threads is not None:
        env["WT_FUZZ_THREADS"] = str(threads)

    for suite_name, pattern in SHADOW_ORACLE_SUITES:
        cmd = [
            ctest_bin,
            "--preset",
            preset,
            "--output-on-failure",
            "-V",
            "-R",
            pattern,
        ]
        cmd_str = " ".join(cmd)
        print(f"[shadow-oracle] Running {suite_name} ...", flush=True)
        t0 = time.monotonic()
        proc = subprocess.run(
            cmd,
            cwd=REPO_ROOT,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
        elapsed = time.monotonic() - t0
        output = proc.stdout or ""

        no_tests = "No tests were found!!!" in output
        ok = (proc.returncode == 0) and (not no_tests)
        details, reproducer = _parse_shadow_oracle_output(output, preset, pattern)
        if no_tests:
            details["error"] = "CTest matched zero tests; ensure test_entity_state_machine is built."
        if "seeds" in details and elapsed > 0:
            details["seeds_per_sec"] = round(details["seeds"] / elapsed, 1)

        if not ok and reproducer is None:
            reproducer = f'ctest --preset {preset} -R "{pattern}" --output-on-failure'

        status_label = "PASS" if ok else "FAIL"
        print(
            f"[shadow-oracle] {suite_name}: {status_label} ({elapsed:.1f}s)",
            flush=True,
        )
        results.append(
            SuiteResult(
                stage="shadow-oracle",
                name=suite_name,
                ok=ok,
                returncode=proc.returncode if not no_tests else 1,
                elapsed_sec=round(elapsed, 2),
                command=cmd_str,
                reproducer=None if ok else reproducer,
                details=details,
                log_tail="" if ok else _tail_lines(output, 50),
            )
        )
        if not ok and fail_fast:
            break

    return results


def discover_fuzztest_binaries(
    ctest_bin: str,
    preset: str,
    build_dir: pathlib.Path,
    name_filter: str | None,
) -> list[FuzzBinarySpec]:
    cmd = [ctest_bin, "--preset", preset, "-L", "fuzz", "-N", "-V"]
    proc = subprocess.run(
        cmd,
        cwd=REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"CTest fuzz discovery failed (exit {proc.returncode}):\n{proc.stdout}"
        )

    output = proc.stdout or ""
    blocks: dict[int, dict[str, Any]] = {}
    current_id: int | None = None

    cmd_re = re.compile(r"^(\d+):\s+Test command:\s+(.+)$")
    wd_re = re.compile(r"^(\d+):\s+Working Directory:\s+(.+)$")
    env_re = re.compile(r"^(\d+):\s+Environment variables:")
    env_entry_re = re.compile(r"^(\d+):\s+([A-Za-z_][A-Za-z0-9_]*)=(.*)$")
    test_re = re.compile(r"^\s*Test\s+#(\d+):\s+(\S+)")

    in_env_for: int | None = None
    for line in output.splitlines():
        m_cmd = cmd_re.match(line)
        if m_cmd:
            in_env_for = None
            tid = int(m_cmd.group(1))
            current_id = tid
            blocks.setdefault(tid, {"env": {}})["command"] = m_cmd.group(2).strip()
            continue

        m_wd = wd_re.match(line)
        if m_wd:
            in_env_for = None
            tid = int(m_wd.group(1))
            blocks.setdefault(tid, {"env": {}})["working_dir"] = m_wd.group(2).strip()
            continue

        m_env_hdr = env_re.match(line)
        if m_env_hdr:
            in_env_for = int(m_env_hdr.group(1))
            continue

        if in_env_for is not None:
            m_kv = env_entry_re.match(line)
            if m_kv and int(m_kv.group(1)) == in_env_for:
                blocks.setdefault(in_env_for, {"env": {}})["env"][
                    m_kv.group(2)
                ] = m_kv.group(3)
                continue
            in_env_for = None

        m_test = test_re.match(line)
        if m_test:
            in_env_for = None
            tid = int(m_test.group(1))
            blocks.setdefault(tid, {"env": {}})["ctest_name"] = m_test.group(2).strip()

    filter_re = re.compile(name_filter) if name_filter else None
    specs: list[FuzzBinarySpec] = []
    for tid in sorted(blocks):
        info = blocks[tid]
        ctest_name = info.get("ctest_name")
        raw_cmd = info.get("command")
        if not ctest_name or not raw_cmd:
            continue
        exe_str = raw_cmd.strip().strip('"')
        exe_path = pathlib.Path(exe_str)
        if not exe_path.is_absolute():
            exe_path = (build_dir / exe_path).resolve()
        wd_str = info.get("working_dir")
        wd_path = pathlib.Path(wd_str) if wd_str else exe_path.parent
        binary_name = exe_path.name
        if filter_re and not (
            filter_re.search(binary_name) or filter_re.search(ctest_name)
        ):
            continue
        specs.append(
            FuzzBinarySpec(
                ctest_name=ctest_name,
                binary_name=binary_name,
                executable=exe_path,
                working_dir=wd_path,
                extra_env=dict(info.get("env", {})),
            )
        )
    return specs


def _parse_fuzztest_stats(output: str) -> dict[str, Any]:
    total_runs = 0
    max_edges = 0
    total_edges = 0
    tests_passed = 0
    failed_tests: list[str] = []

    for m in re.finditer(r"Total runs:\s*(\d+)", output):
        total_runs += int(m.group(1))
    for m in re.finditer(r"Edges covered:\s*(\d+)", output):
        max_edges = max(max_edges, int(m.group(1)))
    for m in re.finditer(r"Total edges:\s*(\d+)", output):
        total_edges = max(total_edges, int(m.group(1)))
    m_passed = re.search(r"\[\s+PASSED\s+\]\s+(\d+)\s+test", output)
    if m_passed:
        tests_passed = int(m_passed.group(1))
    for m in re.finditer(r"\[\s+FAILED\s+\]\s+([A-Za-z0-9_./]+)", output):
        name = m.group(1)
        if "." in name and name not in failed_tests:
            failed_tests.append(name)

    stats: dict[str, Any] = {
        "tests_passed": tests_passed,
        "total_runs": total_runs,
        "max_edges_covered": max_edges,
        "total_edges": total_edges,
    }
    if failed_tests:
        stats["failed_tests"] = failed_tests
    return stats


def _run_one_fuzztest_binary(
    spec: FuzzBinarySpec,
    *,
    fuzz_for_sec: int,
    corpus_dir: pathlib.Path,
) -> SuiteResult:
    if not spec.executable.is_file():
        return SuiteResult(
            stage="fuzztest",
            name=spec.binary_name,
            ok=False,
            returncode=127,
            elapsed_sec=0.0,
            command=str(spec.executable),
            reproducer=f"cmake --build --target {spec.binary_name}",
            details={"error": f"Executable not found: {spec.executable}"},
        )

    bin_corpus_root = corpus_dir / spec.binary_name
    coverage_dir = bin_corpus_root / "coverage"
    crashing_dir = bin_corpus_root / "crashing"
    coverage_dir.mkdir(parents=True, exist_ok=True)
    crashing_dir.mkdir(parents=True, exist_ok=True)

    pre_crashing = {p.name for p in crashing_dir.iterdir() if p.is_file()}

    env = os.environ.copy()
    env.update(spec.extra_env)
    env["QT_QPA_PLATFORM"] = "offscreen"
    # Preserve allow_user_poisoning=0 (vcpkg non-ASan Abseil ABI safety) alongside
    # protect_shadow_gap=0 and detect_leaks=0.
    env["ASAN_OPTIONS"] = "protect_shadow_gap=0:detect_leaks=0:allow_user_poisoning=0"
    env["FUZZTEST_TESTSUITE_IN_DIR"] = str(coverage_dir)
    env["FUZZTEST_TESTSUITE_OUT_DIR"] = str(coverage_dir)
    env["FUZZTEST_REPRODUCERS_OUT_DIR"] = str(crashing_dir)

    cmd = [str(spec.executable)]
    if fuzz_for_sec > 0:
        cmd.extend(
            [
                f"--fuzz_for={fuzz_for_sec}s",
                "--time_budget_type=total",
                f"--corpus_database={corpus_dir}",
            ]
        )

    t0 = time.monotonic()
    # Hard safety timeout above budget so a hung target cannot stall the whole campaign.
    hard_timeout = max(120, fuzz_for_sec * 2 + 120)
    try:
        proc = subprocess.run(
            cmd,
            cwd=spec.working_dir,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            encoding="utf-8",
            errors="replace",
            timeout=hard_timeout,
            check=False,
        )
        returncode = proc.returncode
        output = proc.stdout or ""
    except subprocess.TimeoutExpired as exc:
        returncode = 124
        raw_out = exc.stdout
        if isinstance(raw_out, bytes):
            output = raw_out.decode("utf-8", errors="replace")
        else:
            output = raw_out or ""
        output += f"\n[run_nightly_fuzz] Hard timeout exceeded ({hard_timeout}s)."

    elapsed = time.monotonic() - t0
    ok = returncode == 0
    stats = _parse_fuzztest_stats(output)
    post_crashing = sorted(
        p for p in crashing_dir.iterdir() if p.is_file() and p.name not in pre_crashing
    )
    coverage_files = sum(1 for p in coverage_dir.iterdir() if p.is_file())
    stats["coverage_corpus_files"] = coverage_files
    if post_crashing:
        stats["new_crashing_files"] = [str(p) for p in post_crashing]

    reproducer: str | None = None
    if not ok:
        failed_tests = stats.get("failed_tests", [])
        target_flag = f"--fuzz={failed_tests[0]}" if failed_tests else "--fuzz="
        if post_crashing:
            rel_crash = post_crashing[0]
            reproducer = (
                f"FUZZTEST_REPLAY={rel_crash} QT_QPA_PLATFORM=offscreen "
                f"{spec.executable} {target_flag}"
            )
        else:
            reproducer = (
                f"QT_QPA_PLATFORM=offscreen {spec.executable} {target_flag}"
            )

    return SuiteResult(
        stage="fuzztest",
        name=spec.binary_name,
        ok=ok,
        returncode=returncode,
        elapsed_sec=round(elapsed, 2),
        command=" ".join(cmd),
        reproducer=reproducer,
        details=stats,
        log_tail="" if ok else _tail_lines(output, 60),
    )


def prune_coverage_corpus(corpus_dir: pathlib.Path, max_corpus_mb: int) -> dict[str, Any]:
    """Keep total coverage corpus below max_corpus_mb by pruning oldest coverage files.

    Never touches `crashing/` or `regression/` directories.
    """
    if max_corpus_mb <= 0 or not corpus_dir.is_dir():
        return {"pruned_files": 0, "total_bytes": 0}

    max_bytes = max_corpus_mb * 1024 * 1024
    coverage_files: list[tuple[float, int, pathlib.Path]] = []
    total_bytes = 0
    for cov_dir in corpus_dir.rglob("coverage"):
        if not cov_dir.is_dir():
            continue
        for entry in cov_dir.iterdir():
            if not entry.is_file():
                continue
            try:
                st = entry.stat()
            except OSError:
                continue
            total_bytes += st.st_size
            coverage_files.append((st.st_mtime, st.st_size, entry))

    pruned = 0
    if total_bytes > max_bytes:
        coverage_files.sort(key=lambda item: item[0])
        for _mtime, size, path in coverage_files:
            if total_bytes <= max_bytes:
                break
            try:
                path.unlink()
                total_bytes -= size
                pruned += 1
            except OSError:
                pass
    return {"pruned_files": pruned, "total_bytes": total_bytes}


def run_fuzztest_stage(
    *,
    ctest_bin: str,
    preset: str,
    build_dir: pathlib.Path,
    fuzz_for_sec: int,
    corpus_dir: pathlib.Path,
    jobs: int,
    name_filter: str | None,
    fail_fast: bool,
    max_corpus_mb: int,
) -> tuple[list[SuiteResult], dict[str, Any]]:
    specs = discover_fuzztest_binaries(ctest_bin, preset, build_dir, name_filter)
    if not specs:
        raise RuntimeError(
            f"No CTest entries labeled 'fuzz' found for preset '{preset}'. "
            "Ensure ENABLE_FUZZ_TESTING=ON."
        )

    corpus_dir.mkdir(parents=True, exist_ok=True)
    mode_desc = (
        f"continuous ({fuzz_for_sec}s total/binary)"
        if fuzz_for_sec > 0
        else "unit/property smoke"
    )
    print(
        f"[fuzztest] Discovered {len(specs)} binaries; running {mode_desc} "
        f"with {jobs} worker(s)...",
        flush=True,
    )

    results: list[SuiteResult] = []
    if jobs <= 1 or fail_fast:
        for spec in specs:
            res = _run_one_fuzztest_binary(
                spec, fuzz_for_sec=fuzz_for_sec, corpus_dir=corpus_dir
            )
            status = "PASS" if res.ok else f"FAIL (rc={res.returncode})"
            print(
                f"[fuzztest] {res.name}: {status} "
                f"({res.elapsed_sec:.1f}s, runs={res.details.get('total_runs', 0)}, "
                f"edges={res.details.get('max_edges_covered', 0)})",
                flush=True,
            )
            results.append(res)
            if not res.ok and fail_fast:
                break
    else:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            future_map = {
                pool.submit(
                    _run_one_fuzztest_binary,
                    spec,
                    fuzz_for_sec=fuzz_for_sec,
                    corpus_dir=corpus_dir,
                ): spec
                for spec in specs
            }
            for fut in concurrent.futures.as_completed(future_map):
                res = fut.result()
                status = "PASS" if res.ok else f"FAIL (rc={res.returncode})"
                print(
                    f"[fuzztest] {res.name}: {status} "
                    f"({res.elapsed_sec:.1f}s, runs={res.details.get('total_runs', 0)}, "
                    f"edges={res.details.get('max_edges_covered', 0)})",
                    flush=True,
                )
                results.append(res)
        results.sort(key=lambda r: r.name)

    prune_info = prune_coverage_corpus(corpus_dir, max_corpus_mb)
    return results, prune_info


def render_markdown_summary(report: dict[str, Any]) -> str:
    lines: list[str] = []
    status_emoji = "PASS" if report["overall_ok"] else "FAIL"
    lines.append(f"## Nightly Fuzzing Campaign Report — {status_emoji}")
    lines.append("")
    lines.append(
        f"- **Timestamp (UTC):** `{report['timestamp_utc']}`"
    )
    lines.append(
        f"- **Preset / Profile / Stage:** `{report['preset']}` / `{report['profile']}` / `{report['stage']}`"
    )
    lines.append(
        f"- **Total Wall Time:** `{report['total_elapsed_sec']:.1f}s` "
        f"(`{report['passed_count']}/{report['total_count']}` passed)"
    )
    if report.get("corpus_summary"):
        cs = report["corpus_summary"]
        mb = cs.get("total_bytes", 0) / (1024 * 1024)
        lines.append(
            f"- **Coverage Corpus Size:** `{mb:.2f} MB` (pruned `{cs.get('pruned_files', 0)}` oldest file(s))"
        )
    lines.append("")

    shadow = [r for r in report["results"] if r["stage"] == "shadow-oracle"]
    if shadow:
        lines.append("### Stage 1 — `ShadowOracle` Stateful Campaign")
        lines.append("")
        lines.append("| Suite | Status | Wall Time | Seeds | Steps | Base Seed | Seeds/s |")
        lines.append("| :--- | :---: | :---: | :---: | :---: | :---: | :---: |")
        for r in shadow:
            d = r["details"]
            status = "PASS" if r["ok"] else "FAIL"
            lines.append(
                f"| `{r['name']}` | {status} | {r['elapsed_sec']:.1f}s | "
                f"{d.get('seeds', 'default')} | {d.get('steps', 'default')} | "
                f"`{d.get('base_seed_hex', 'default')}` | {d.get('seeds_per_sec', '-')} |"
            )
        lines.append("")

    ft = [r for r in report["results"] if r["stage"] == "fuzztest"]
    if ft:
        lines.append("### Stage 2 — Google `FuzzTest` Coverage Campaign")
        lines.append("")
        lines.append("| Binary | Status | Wall Time | Runs | Max Edges | Corpus Files |")
        lines.append("| :--- | :---: | :---: | :---: | :---: | :---: |")
        for r in ft:
            d = r["details"]
            status = "PASS" if r["ok"] else "FAIL"
            edges_str = (
                f"{d.get('max_edges_covered', 0)}/{d.get('total_edges', 0)}"
                if d.get("total_edges")
                else str(d.get("max_edges_covered", 0))
            )
            lines.append(
                f"| `{r['name']}` | {status} | {r['elapsed_sec']:.1f}s | "
                f"{d.get('total_runs', 0)} | {edges_str} | "
                f"{d.get('coverage_corpus_files', 0)} |"
            )
        lines.append("")

    failures = [r for r in report["results"] if not r["ok"]]
    if failures:
        lines.append("### Failure Reproducers")
        lines.append("")
        for r in failures:
            lines.append(f"#### `{r['stage']}` / `{r['name']}` (exit `{r['returncode']}`)")
            if r["details"].get("active_swarm"):
                lines.append(f"- {r['details']['active_swarm']}")
            if r.get("reproducer"):
                lines.append("```bash")
                lines.append(r["reproducer"])
                lines.append("```")
            if r.get("log_tail"):
                lines.append("<details><summary>Log tail</summary>")
                lines.append("")
                lines.append("```text")
                lines.append(r["log_tail"])
                lines.append("```")
                lines.append("</details>")
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Unified ShadowOracle + Google FuzzTest campaign runner."
    )
    parser.add_argument(
        "--preset",
        required=True,
        help="CMake preset name (e.g. linux-clang-fuzz or my-clang-release).",
    )
    parser.add_argument(
        "--build-dir",
        default=None,
        help="Optional build directory override (auto-resolved from CMakePresets.json).",
    )
    parser.add_argument(
        "--ctest",
        default=None,
        help="Optional explicit path to ctest binary.",
    )
    parser.add_argument(
        "--stage",
        choices=("all", "shadow-oracle", "fuzztest"),
        default="all",
        help="Which campaign stage(s) to run.",
    )
    parser.add_argument(
        "--profile",
        choices=tuple(PROFILES.keys()),
        default="smoke",
        help="Depth profile preset (smoke, burn, nightly).",
    )
    parser.add_argument("--seeds", type=int, default=None, help="Override WT_FUZZ_SEEDS.")
    parser.add_argument("--steps", type=int, default=None, help="Override WT_FUZZ_STEPS.")
    parser.add_argument(
        "--base-seed",
        default=None,
        help="Override WT_FUZZ_BASE_SEED ('date' or decimal/0x-hex uint64).",
    )
    parser.add_argument(
        "--swarm-fraction",
        type=float,
        default=None,
        help="Override WT_FUZZ_SWARM_FRACTION in [0.0, 1.0].",
    )
    parser.add_argument(
        "--threads",
        type=int,
        default=None,
        help="Override WT_FUZZ_THREADS for ShadowOracle.",
    )
    parser.add_argument(
        "--fuzz-for-sec",
        type=int,
        default=None,
        help="Override per-binary total FuzzTest duration in seconds (0 = unit smoke mode).",
    )
    parser.add_argument(
        "--fuzz-jobs",
        type=int,
        default=None,
        help="Number of FuzzTest binaries to execute in parallel (default: min(cpus, 4)).",
    )
    parser.add_argument(
        "--corpus-dir",
        default="tests/fuzz/corpus",
        help="Directory for persistent FuzzTest coverage corpora and crashing inputs.",
    )
    parser.add_argument(
        "--max-corpus-mb",
        type=int,
        default=256,
        help="Cap total coverage corpus size in MB (0 = unlimited; never prunes crashing/).",
    )
    parser.add_argument(
        "--fuzz-filter",
        default=None,
        help="Optional regex filter on FuzzTest binary names.",
    )
    parser.add_argument(
        "--report-json",
        default=None,
        help="Optional path to write structured JSON campaign report.",
    )
    parser.add_argument(
        "--summary-md",
        default=None,
        help="Optional path to write Markdown campaign summary.",
    )
    parser.add_argument(
        "--fail-fast",
        action="store_true",
        help="Stop immediately on the first failing suite (default: keep-going).",
    )
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    profile = PROFILES[args.profile]

    build_dir = resolve_build_dir(args.preset, args.build_dir)
    ctest_bin = resolve_ctest_executable(args.ctest, build_dir)
    corpus_dir = pathlib.Path(args.corpus_dir)
    if not corpus_dir.is_absolute():
        corpus_dir = (REPO_ROOT / corpus_dir).resolve()

    seeds = args.seeds if args.seeds is not None else profile.seeds
    steps = args.steps if args.steps is not None else profile.steps
    base_seed = args.base_seed if args.base_seed is not None else profile.base_seed
    swarm_fraction = (
        args.swarm_fraction
        if args.swarm_fraction is not None
        else profile.swarm_fraction
    )
    fuzz_for_sec = (
        args.fuzz_for_sec if args.fuzz_for_sec is not None else profile.fuzz_for_sec
    )
    default_jobs = max(1, min(os.cpu_count() or 2, 4))
    fuzz_jobs = max(1, args.fuzz_jobs if args.fuzz_jobs is not None else default_jobs)

    t_campaign_start = time.monotonic()
    all_results: list[SuiteResult] = []
    corpus_summary: dict[str, Any] | None = None

    if args.stage in ("all", "shadow-oracle"):
        shadow_results = run_shadow_oracle_stage(
            ctest_bin=ctest_bin,
            preset=args.preset,
            seeds=seeds,
            steps=steps,
            base_seed=base_seed,
            swarm_fraction=swarm_fraction,
            threads=args.threads,
            fail_fast=args.fail_fast,
        )
        all_results.extend(shadow_results)
        if args.fail_fast and any(not r.ok for r in shadow_results):
            pass

    if args.stage in ("all", "fuzztest") and not (
        args.fail_fast and any(not r.ok for r in all_results)
    ):
        ft_results, corpus_summary = run_fuzztest_stage(
            ctest_bin=ctest_bin,
            preset=args.preset,
            build_dir=build_dir,
            fuzz_for_sec=fuzz_for_sec,
            corpus_dir=corpus_dir,
            jobs=fuzz_jobs,
            name_filter=args.fuzz_filter,
            fail_fast=args.fail_fast,
            max_corpus_mb=args.max_corpus_mb,
        )
        all_results.extend(ft_results)

    total_elapsed = round(time.monotonic() - t_campaign_start, 2)
    overall_ok = all(r.ok for r in all_results) and bool(all_results)
    report: dict[str, Any] = {
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).strftime(
            "%Y-%m-%dT%H:%M:%SZ"
        ),
        "preset": args.preset,
        "build_dir": str(build_dir),
        "profile": args.profile,
        "stage": args.stage,
        "overall_ok": overall_ok,
        "total_elapsed_sec": total_elapsed,
        "total_count": len(all_results),
        "passed_count": sum(1 for r in all_results if r.ok),
        "failed_count": sum(1 for r in all_results if not r.ok),
        "corpus_summary": corpus_summary,
        "results": [dataclasses.asdict(r) for r in all_results],
    }

    if args.report_json:
        out_json = pathlib.Path(args.report_json)
        if not out_json.is_absolute():
            out_json = REPO_ROOT / out_json
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    summary_md = render_markdown_summary(report)
    if args.summary_md:
        out_md = pathlib.Path(args.summary_md)
        if not out_md.is_absolute():
            out_md = REPO_ROOT / out_md
        out_md.parent.mkdir(parents=True, exist_ok=True)
        out_md.write_text(summary_md, encoding="utf-8")

    print(
        f"[campaign] Done: {'PASS' if overall_ok else 'FAIL'} "
        f"({report['passed_count']}/{report['total_count']} passed in {total_elapsed:.1f}s)",
        flush=True,
    )
    return 0 if overall_ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
