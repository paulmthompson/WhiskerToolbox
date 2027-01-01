#!/usr/bin/env python3
"""Unified runner for ShadowOracle stateful campaigns and Google FuzzTest coverage campaigns.

Usable identically on a local Linux workstation and in GitHub Actions:
  - Stage 1 (shadow-oracle): runs the six randomized ShadowOracle v2 suites in
    `test_entity_state_machine` with `WT_FUZZ_*` campaign scaling and Swarm Testing.
  - Stage 2 (fuzztest): dynamically discovers every CTest entry labeled `fuzz`
    (`add_fuzz_test(...)`). In continuous plateau-stop mode (default for `burn`
    and `nightly`), enumerates individual `FUZZ_TEST`s via `--list_fuzz_tests`,
    schedules them round-robin across binaries onto parallel workers under a
    shared stage time pool, streams live `Edges covered` output, and gracefully
    terminates (`SIGTERM`) saturated tests once coverage plateaus past warmup—
    reallocating saved wall time to deeper targets.
  - Emits a structured JSON report (`--report-json`) and Markdown summary
    (`--summary-md`) containing exact one-command local reproducers for every failure.
"""

from __future__ import annotations

import argparse
import collections
import concurrent.futures
import dataclasses
import datetime
import json
import os
import pathlib
import queue
import re
import select
import shlex
import shutil
import subprocess
import sys
import threading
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
    (
        "TransformFuzzCoverage",
        "ShadowOracle TransformsV2 - Bounded 1-to-4 step randomized pipeline contract & metamorphic fuzzer",
    ),
    (
        "TensorDesignFuzzCoverage",
        "ShadowOracle TensorDesign - Multi-clock & multi-hop randomized BuildTensorDesign contract & metamorphic fuzzer",
    ),
    (
        "MetamorphicUncertaintyVerifier",
        "ShadowOracle - Randomized multi-seed BuildTensorDesign",
    ),
]

# Matches kSuiteSalt constants in tests/Entity/oracle_v2/*.test.cpp so resolving
# WT_FUZZ_BASE_SEED=date once at Stage 1 start matches C++ FuzzCampaignEnv bit-for-bit
# while avoiding UTC-midnight drift across suites.
SHADOW_ORACLE_SUITE_SALTS: dict[str, int] = {
    "RegistryCommandFuzzer": 0x524346555A5A0001,
    "DataObjectMethodTable": 0x4D5446555A5A0002,
    "CowViewIsolationVerifier": 0x434F57465A5A0003,
    "TransformFuzzCoverage": 0x5446555A5A4D0004,
    "TensorDesignFuzzCoverage": 0x544446555A5A0005,
    "MetamorphicUncertaintyVerifier": 0x4D5556465A5A0006,
}

# Preserve allow_user_poisoning=0 (vcpkg non-ASan Abseil ABI safety) alongside
# protect_shadow_gap=0, detect_leaks=0, and hard_rss_limit_mb so runaway memory
# allocations abort cleanly with an ASan stack trace instead of exhausting OS/WSL RAM.
DEFAULT_FUZZTEST_ASAN_OPTIONS = (
    "protect_shadow_gap=0:detect_leaks=0:allow_user_poisoning=0:hard_rss_limit_mb=4096"
)
DEFAULT_SHADOW_ORACLE_ASAN_OPTIONS = (
    "protect_shadow_gap=0:detect_leaks=0:hard_rss_limit_mb=6144"
)

# Narrowed case-sensitive crash detector so benign fuzzed logs containing
# "non-fatal" or lowercase "fatal" never false-fail clean exit-0 runs.
CRASH_OUTPUT_RE = re.compile(
    r"(?:\[\s+FAILED\s+\]|ERROR:\s+AddressSanitizer|ERROR:\s+libFuzzer|"
    r"SUMMARY:\s+(?:AddressSanitizer|UndefinedBehaviorSanitizer)|"
    r"FuzzTest\s+found\s+a\s+bug|===+\s*Found\s+a\s+bug|"
    r"(?:^|\s)FATAL(?:\s+ERROR|:)|Check failed:|Segmentation fault)"
)

TOTAL_RUNS_RE = re.compile(
    r"Total runs:\s*([0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)"
)


def _splitmix64(value: int) -> int:
    mask = 0xFFFFFFFFFFFFFFFF
    value = (value + 0x9E3779B97F4A7C15) & mask
    value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & mask
    value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & mask
    return (value ^ (value >> 31)) & mask


def _resolve_date_base_seed_for_suite(yyyymmdd: int, suite_name: str) -> str:
    salt = SHADOW_ORACLE_SUITE_SALTS.get(suite_name, 0)
    seed = _splitmix64(yyyymmdd ^ _splitmix64(salt))
    return f"0x{seed:016x}"


def _merge_asan_options(*layers: str | None) -> str:
    """Merge colon-separated ASAN_OPTIONS layers left-to-right (later layers override)."""
    merged: dict[str, str] = {}
    bare_tokens: list[str] = []
    for layer in layers:
        if not layer:
            continue
        for token in layer.split(":"):
            tok = token.strip()
            if not tok:
                continue
            if "=" in tok:
                k, v = tok.split("=", 1)
                k = k.strip()
                if k:
                    merged[k] = v.strip()
            elif tok not in bare_tokens:
                bare_tokens.append(tok)
    parts = [f"{k}={v}" for k, v in merged.items()]
    parts.extend(bare_tokens)
    return ":".join(parts)


def _join_wrapped_catch2_lines(raw_text: str) -> str:
    """Rejoin Catch2 80-col wrapped message lines without gluing words together."""
    no_join_space_after = frozenset("/-_\"'([{:")

    def _repl(match: re.Match[str]) -> str:
        prev_char = match.group(1)
        return prev_char if prev_char in no_join_space_after else f"{prev_char} "

    joined = re.sub(r"([^\n])\n[ \t]*", _repl, raw_text)
    return " ".join(joined.split())


@dataclasses.dataclass(frozen=True)
class ProfileDefaults:
    seeds: int | None
    steps: int | None
    base_seed: str | None
    swarm_fraction: float | None
    max_failures: int | None
    shadow_timeout_sec: int
    fuzz_for_sec: int
    plateau_stop: bool
    min_warmup_sec: float
    plateau_window_sec: float
    max_target_sec: int
    total_stage_budget_sec: int


PROFILES: dict[str, ProfileDefaults] = {
    "smoke": ProfileDefaults(
        seeds=None,
        steps=None,
        base_seed=None,
        swarm_fraction=None,
        max_failures=None,
        shadow_timeout_sec=300,
        fuzz_for_sec=0,
        plateau_stop=False,
        min_warmup_sec=5.0,
        plateau_window_sec=15.0,
        max_target_sec=0,
        total_stage_budget_sec=0,
    ),
    "burn": ProfileDefaults(
        seeds=50_000,
        steps=64,
        base_seed="date",
        swarm_fraction=0.70,
        max_failures=10,
        shadow_timeout_sec=1800,
        fuzz_for_sec=90,
        plateau_stop=True,
        min_warmup_sec=15.0,
        plateau_window_sec=45.0,
        max_target_sec=180,
        total_stage_budget_sec=900,
    ),
    "nightly": ProfileDefaults(
        seeds=300_000,
        steps=80,
        base_seed="date",
        swarm_fraction=0.75,
        max_failures=10,
        shadow_timeout_sec=10800,
        fuzz_for_sec=480,
        plateau_stop=True,
        min_warmup_sec=15.0,
        plateau_window_sec=60.0,
        max_target_sec=600,
        total_stage_budget_sec=3600,
    ),
}


@dataclasses.dataclass(frozen=True)
class PlateauStopConfig:
    """Configuration for coverage-plateau early stopping and shared budget pooling."""

    enabled: bool = False
    min_warmup_sec: float = 15.0
    plateau_window_sec: float = 60.0
    min_edge_gain: int = 1
    max_target_sec: int = 600
    total_stage_budget_sec: int = 3600


@dataclasses.dataclass(frozen=True)
class CorpusMaintenanceConfig:
    """Configuration for universal corpus replay, minimization, and daily queue rotation."""

    replay_before_mutate: bool = False
    replay_only: bool = False
    minimize_corpus: bool = False
    minimize_threshold_files: int = 500
    rotate_queue_by_day: bool = True


@dataclasses.dataclass
class FuzzBinarySpec:
    ctest_name: str
    binary_name: str
    executable: pathlib.Path
    working_dir: pathlib.Path
    extra_env: dict[str, str]


@dataclasses.dataclass
class FuzzWorkItem:
    spec: FuzzBinarySpec
    fuzz_test_name: str | None  # None = binary-level invocation

    @property
    def display_name(self) -> str:
        if self.fuzz_test_name:
            return f"{self.spec.binary_name}::{self.fuzz_test_name}"
        return self.spec.binary_name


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


def _make_shadow_oracle_reproducer(
    failing_seed: str,
    details: dict[str, Any],
    preset: str,
    test_pattern: str,
) -> str:
    env_parts = [f"WT_FUZZ_SINGLE_SEED={failing_seed}"]
    if "steps" in details:
        env_parts.append(f"WT_FUZZ_STEPS={details['steps']}")
    if "swarm_fraction" in details:
        env_parts.append(f"WT_FUZZ_SWARM_FRACTION={details['swarm_fraction']:.4f}")
    env_prefix = " ".join(env_parts)
    return (
        f'{env_prefix} ctest --preset {preset} '
        f'-R "{test_pattern}" --output-on-failure'
    )


def _parse_shadow_oracle_output(
    output: str,
    preset: str,
    test_pattern: str,
) -> tuple[dict[str, Any], str | None]:
    details: dict[str, Any] = {}
    banner_match = re.search(
        r"\[WT_FUZZ\]\s+suite=(\S+)\s+seeds=(\d+)\s+steps=(\d+)\s+base_seed=(0x[0-9a-fA-F]+)\s+\((\d+)\)\s+swarm_fraction=([0-9.]+)\s+threads=(\d+)(?:\s+max_failures=(\d+))?",
        output,
    )
    if banner_match:
        details["seeds"] = int(banner_match.group(2))
        details["steps"] = int(banner_match.group(3))
        details["base_seed_hex"] = banner_match.group(4)
        details["base_seed"] = int(banner_match.group(5))
        details["swarm_fraction"] = float(banner_match.group(6))
        details["threads"] = int(banner_match.group(7))
        if banner_match.group(8):
            details["max_failures"] = int(banner_match.group(8))

    # Normalize CTest verbose per-line prefixes ("110: ") before matching wrapped lines
    normalized = re.sub(r"(?m)^\d+:\s?", "", output)

    # Parse all deduplicated unique failure blocks when emitted by ShadowOracle
    block_header_re = re.compile(
        r"===\s+Unique Failure\s+(\d+)/(\d+)\s+\(hits=(\d+)\)\s+==="
    )
    header_matches = list(block_header_re.finditer(normalized))
    unique_failures: list[dict[str, Any]] = []
    seen_blocks: set[tuple[int, str]] = set()
    for idx, hm in enumerate(header_matches):
        start = hm.end()
        end = (
            header_matches[idx + 1].start()
            if idx + 1 < len(header_matches)
            else len(normalized)
        )
        chunk = normalized[start:end]
        key_match = re.search(
            r"DedupKey:\s*(.+?)(?=\n\s*Failing seed=|\Z)", chunk, re.DOTALL
        )
        seed_match = re.search(
            r"Failing seed=(0x[0-9a-fA-F]+|\d+)\s+step=(\d+)", chunk
        )
        swarm_match = re.search(r"(Active swarm \([^)]+\):\s*\[[^\]]*\])", chunk)
        block_index = int(hm.group(1))
        seed_str = seed_match.group(1) if seed_match else ""
        if (block_index, seed_str) in seen_blocks:
            continue
        seen_blocks.add((block_index, seed_str))
        entry: dict[str, Any] = {
            "index": block_index,
            "hits": int(hm.group(3)),
        }
        if key_match:
            entry["dedup_key"] = _join_wrapped_catch2_lines(key_match.group(1).strip())
        if seed_match:
            entry["failing_seed"] = seed_str
            entry["failing_step"] = int(seed_match.group(2))
            entry["reproducer"] = _make_shadow_oracle_reproducer(
                seed_str, details, preset, test_pattern
            )
        if swarm_match:
            entry["active_swarm"] = " ".join(swarm_match.group(1).split())
        unique_failures.append(entry)

    reproducer: str | None = None
    if unique_failures:
        details["unique_failures"] = unique_failures
        details["unique_failure_count"] = len(unique_failures)
        details["total_failure_hits"] = sum(
            int(u.get("hits", 1)) for u in unique_failures
        )
        first = unique_failures[0]
        if "failing_seed" in first:
            details["failing_seed"] = first["failing_seed"]
        if "active_swarm" in first:
            details["active_swarm"] = first["active_swarm"]
        reproducer = first.get("reproducer")
        return details, reproducer

    swarm_match = re.search(r"(Active swarm \([^)]+\):\s*\[[^\]]*\])", normalized)
    if swarm_match:
        details["active_swarm"] = " ".join(swarm_match.group(1).split())

    seed_match = re.search(
        r"(?:Failing seed=|FAILED at seed=)(0x[0-9a-fA-F]+|\d+)", normalized
    )
    if seed_match:
        failing_seed = seed_match.group(1)
        details["failing_seed"] = failing_seed
        reproducer = _make_shadow_oracle_reproducer(
            failing_seed, details, preset, test_pattern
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
    max_failures: int | None,
    fail_fast: bool,
    shadow_timeout_sec: int = 0,
) -> list[SuiteResult]:
    results: list[SuiteResult] = []

    base_env = os.environ.copy()
    base_env["ASAN_OPTIONS"] = _merge_asan_options(
        DEFAULT_SHADOW_ORACLE_ASAN_OPTIONS,
        os.environ.get("ASAN_OPTIONS"),
    )
    if seeds is not None:
        base_env["WT_FUZZ_SEEDS"] = str(seeds)
    if steps is not None:
        base_env["WT_FUZZ_STEPS"] = str(steps)
    if swarm_fraction is not None:
        base_env["WT_FUZZ_SWARM_FRACTION"] = f"{swarm_fraction:.4f}"
    if threads is not None:
        base_env["WT_FUZZ_THREADS"] = str(threads)
    if max_failures is not None:
        base_env["WT_FUZZ_MAX_FAILURES"] = str(max_failures)

    # Resolve UTC YYYYMMDD once before iterating suites so UTC midnight mid-run
    # cannot split a campaign across two different dates.
    use_date_seed = bool(base_seed is not None and str(base_seed).strip().lower() == "date")
    resolved_utc_yyyymmdd = (
        int(datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d"))
        if use_date_seed
        else 0
    )
    if base_seed is not None and not use_date_seed:
        base_env["WT_FUZZ_BASE_SEED"] = str(base_seed)

    effective_timeout = shadow_timeout_sec if shadow_timeout_sec > 0 else None

    for suite_name, pattern in SHADOW_ORACLE_SUITES:
        env = base_env.copy()
        if use_date_seed:
            env["WT_FUZZ_BASE_SEED"] = _resolve_date_base_seed_for_suite(
                resolved_utc_yyyymmdd, suite_name
            )
        cmd = [
            ctest_bin,
            "--preset",
            preset,
            "--output-on-failure",
            "-V",
            "-R",
            pattern,
        ]
        cmd_str = shlex.join(cmd)
        print(f"[shadow-oracle] Running {suite_name} ...", flush=True)
        t0 = time.monotonic()
        timed_out = False
        try:
            proc = subprocess.run(
                cmd,
                cwd=REPO_ROOT,
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                encoding="utf-8",
                errors="replace",
                timeout=effective_timeout,
                check=False,
            )
            returncode = proc.returncode
            output = proc.stdout or ""
        except subprocess.TimeoutExpired as exc:
            timed_out = True
            returncode = 124
            raw_out = exc.stdout
            if isinstance(raw_out, bytes):
                output = raw_out.decode("utf-8", errors="replace")
            else:
                output = raw_out or ""
            output += (
                f"\n[run_nightly_fuzz] ShadowOracle suite '{suite_name}' exceeded "
                f"timeout ({effective_timeout}s)."
            )
        elapsed = time.monotonic() - t0

        no_tests = (not timed_out) and ("No tests were found!!!" in output)
        ok = (not timed_out) and (returncode == 0) and (not no_tests)
        details, reproducer = _parse_shadow_oracle_output(output, preset, pattern)
        if timed_out:
            details["timeout_sec"] = effective_timeout
            details["error"] = f"Suite exceeded timeout ({effective_timeout}s)."
        if no_tests:
            details["error"] = "CTest matched zero tests; ensure test_entity_state_machine is built."
        if "seeds" in details and elapsed > 0:
            details["seeds_per_sec"] = round(details["seeds"] / elapsed, 1)

        if not ok and reproducer is None:
            reproducer = f'ctest --preset {preset} -R "{pattern}" --output-on-failure'

        status_label = "TIMEOUT" if timed_out else ("PASS" if ok else "FAIL")
        uf_count = details.get("unique_failure_count", 0)
        uf_hits = details.get("total_failure_hits", 0)
        uf_suffix = (
            f" ({uf_count} unique failure(s), {uf_hits} total hit(s))"
            if (not ok and uf_count > 0)
            else ""
        )
        print(
            f"[shadow-oracle] {suite_name}: {status_label}{uf_suffix} ({elapsed:.1f}s)",
            flush=True,
        )
        results.append(
            SuiteResult(
                stage="shadow-oracle",
                name=suite_name,
                ok=ok,
                returncode=returncode if not no_tests else 1,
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

    specs: list[FuzzBinarySpec] = []
    for tid in sorted(blocks):
        info = blocks[tid]
        ctest_name = info.get("ctest_name")
        raw_cmd = info.get("command")
        if not ctest_name or not raw_cmd:
            continue
        try:
            cmd_tokens = shlex.split(raw_cmd)
        except ValueError:
            cmd_tokens = [raw_cmd.strip().strip('"')]
        if not cmd_tokens:
            continue
        exe_str = cmd_tokens[0]
        exe_path = pathlib.Path(exe_str)
        if not exe_path.is_absolute():
            exe_path = (build_dir / exe_path).resolve()
        wd_str = info.get("working_dir")
        wd_path = pathlib.Path(wd_str) if wd_str else exe_path.parent
        binary_name = exe_path.name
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


def discover_fuzz_tests_in_binary(
    spec: FuzzBinarySpec,
    *,
    cache: dict[pathlib.Path, list[str]] | None = None,
) -> list[str]:
    """Enumerate individual FUZZ_TEST names via `--list_fuzz_tests` (optionally cached)."""
    if cache is not None and spec.executable in cache:
        return list(cache[spec.executable])
    if not spec.executable.is_file():
        if cache is not None:
            cache[spec.executable] = []
        return []
    env = os.environ.copy()
    env.update(spec.extra_env)
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["ASAN_OPTIONS"] = _merge_asan_options(
        DEFAULT_FUZZTEST_ASAN_OPTIONS,
        spec.extra_env.get("ASAN_OPTIONS"),
        os.environ.get("ASAN_OPTIONS"),
    )
    try:
        proc = subprocess.run(
            [str(spec.executable), "--list_fuzz_tests"],
            cwd=spec.working_dir,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            encoding="utf-8",
            errors="replace",
            timeout=15,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired):
        return []
    if proc.returncode != 0:
        return []

    found: list[str] = []
    for line in (proc.stdout or "").splitlines():
        m = re.match(r"^\[\*\]\s+Fuzz test:\s+(\S+)\s*$", line.strip())
        if m:
            found.append(m.group(1))
    if cache is not None:
        cache[spec.executable] = list(found)
    return found


def build_fuzz_work_queue(
    specs: list[FuzzBinarySpec],
    *,
    per_fuzz_test: bool,
    name_filter: str | None,
    rotate_queue_by_day: bool = True,
    discovered_tests_cache: dict[pathlib.Path, list[str]] | None = None,
) -> list[FuzzWorkItem]:
    """Build deterministic work items, round-robin interleaved across binaries."""
    filter_re = re.compile(name_filter) if name_filter else None

    if not per_fuzz_test:
        items: list[FuzzWorkItem] = []
        for spec in specs:
            if filter_re and not (
                filter_re.search(spec.binary_name) or filter_re.search(spec.ctest_name)
            ):
                continue
            items.append(FuzzWorkItem(spec=spec, fuzz_test_name=None))
        if rotate_queue_by_day and len(items) > 1:
            offset = (
                datetime.datetime.now(datetime.timezone.utc).timetuple().tm_yday
                % len(items)
            )
            items = items[offset:] + items[:offset]
        return items

    per_binary_buckets: list[collections.deque[FuzzWorkItem]] = []
    for spec in specs:
        binary_matches = bool(
            filter_re
            and (
                filter_re.search(spec.binary_name) or filter_re.search(spec.ctest_name)
            )
        )
        # Filter might match a Suite.Test name, so enumerate unless binary doesn't exist.
        test_names = discover_fuzz_tests_in_binary(spec, cache=discovered_tests_cache)
        bucket: collections.deque[FuzzWorkItem] = collections.deque()
        if test_names:
            for tname in test_names:
                item = FuzzWorkItem(spec=spec, fuzz_test_name=tname)
                if filter_re is None or binary_matches or filter_re.search(item.display_name):
                    bucket.append(item)
        else:
            # Fallback to binary-level execution if --list_fuzz_tests returned nothing
            if filter_re is None or binary_matches:
                bucket.append(FuzzWorkItem(spec=spec, fuzz_test_name=None))
        if bucket:
            per_binary_buckets.append(bucket)

    # Zero-state daily rotation: shift starting binary by day_of_year % N so shorter
    # shared-pool campaigns rotate fairly across binaries over the week.
    if rotate_queue_by_day and len(per_binary_buckets) > 1:
        offset = (
            datetime.datetime.now(datetime.timezone.utc).timetuple().tm_yday
            % len(per_binary_buckets)
        )
        per_binary_buckets = per_binary_buckets[offset:] + per_binary_buckets[:offset]

    # Round-robin interleave across binaries so shared stage budgets never starve
    # binaries at the end of the alphabet.
    interleaved: list[FuzzWorkItem] = []
    while per_binary_buckets:
        next_round: list[collections.deque[FuzzWorkItem]] = []
        for bucket in per_binary_buckets:
            interleaved.append(bucket.popleft())
            if bucket:
                next_round.append(bucket)
        per_binary_buckets = next_round
    return interleaved


def _parse_segment_total_runs(segment: str) -> int:
    """Parse cumulative Total runs from a single FuzzTest test segment.

    FuzzTest prints periodic progress updates (often in scientific notation like
    `1.23e+04`) followed by an exact integer in `PrintFinalStats`. Taking the
    max (and preferring the final exact integer when printed) avoids both
    scientific-notation truncation and summing cumulative progress lines.
    """
    max_runs = 0
    last_exact_int: int | None = None
    last_was_exact_int = False
    for m in TOTAL_RUNS_RE.finditer(segment):
        token = m.group(1)
        is_exact_int = token.isdigit()
        if is_exact_int:
            val = int(token)
            last_exact_int = val
            last_was_exact_int = True
        else:
            val = int(round(float(token)))
            last_was_exact_int = False
        if val > max_runs:
            max_runs = val
    if last_was_exact_int and last_exact_int is not None:
        return last_exact_int
    return max_runs


def _parse_fuzztest_stats(output: str) -> dict[str, Any]:
    segments = re.split(r"(?m)^(?=\[\s*RUN\s*\])", output)
    total_runs = sum(_parse_segment_total_runs(seg) for seg in segments if seg)
    max_edges = 0
    total_edges = 0
    tests_passed = 0
    failed_tests: list[str] = []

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


def _stream_pipe_to_queue(
    pipe: Any,
    line_queue: queue.Queue[str | None],
    stop_event: threading.Event | None = None,
) -> None:
    buf = b""
    try:
        fd = pipe.fileno()
        while True:
            if stop_event is not None and stop_event.is_set():
                break
            try:
                ready, _, _ = select.select([fd], [], [], 0.2)
            except (OSError, ValueError):
                break
            if not ready:
                continue
            try:
                chunk = os.read(fd, 65536)
            except OSError:
                break
            if not chunk:
                break
            buf += chunk
            while True:
                nl = buf.find(b"\n")
                if nl == -1:
                    break
                line = buf[: nl + 1]
                buf = buf[nl + 1 :]
                line_queue.put(line.decode("utf-8", errors="replace"))
        if buf:
            line_queue.put(buf.decode("utf-8", errors="replace"))
    finally:
        try:
            pipe.close()
        except OSError:
            pass
        line_queue.put(None)


def _snapshot_crashing_files(
    corpus_dir: pathlib.Path,
    binary_name: str,
    fuzz_test_name: str | None,
) -> set[pathlib.Path]:
    found: set[pathlib.Path] = set()
    if fuzz_test_name:
        crashing_dir = corpus_dir / binary_name / fuzz_test_name / "crashing"
        if crashing_dir.is_dir():
            found.update(p for p in crashing_dir.iterdir() if p.is_file())
        return found
    bin_root = corpus_dir / binary_name
    if bin_root.is_dir():
        for test_dir in bin_root.iterdir():
            crashing_dir = test_dir / "crashing"
            if test_dir.is_dir() and crashing_dir.is_dir():
                found.update(p for p in crashing_dir.iterdir() if p.is_file())
    return found


def _count_item_coverage_files(
    corpus_dir: pathlib.Path,
    binary_name: str,
    fuzz_test_name: str | None,
) -> int:
    if fuzz_test_name:
        cov_dir = corpus_dir / binary_name / fuzz_test_name / "coverage"
        if cov_dir.is_dir():
            return sum(1 for p in cov_dir.iterdir() if p.is_file())
        return 0
    bin_root = corpus_dir / binary_name
    if not bin_root.is_dir():
        return 0
    total = 0
    for test_dir in bin_root.iterdir():
        cov_dir = test_dir / "coverage"
        if test_dir.is_dir() and cov_dir.is_dir():
            total += sum(1 for p in cov_dir.iterdir() if p.is_file())
    return total


def _run_one_fuzztest_item(
    item: FuzzWorkItem,
    *,
    fuzz_for_sec: int,
    corpus_dir: pathlib.Path,
    plateau: PlateauStopConfig,
    stage_deadline: float | None,
) -> SuiteResult:
    spec = item.spec
    if not spec.executable.is_file():
        return SuiteResult(
            stage="fuzztest",
            name=item.display_name,
            ok=False,
            returncode=127,
            elapsed_sec=0.0,
            command=str(spec.executable),
            reproducer=f"cmake --build --target {spec.binary_name}",
            details={
                "error": f"Executable not found: {spec.executable}",
                "stop_reason": "failed",
            },
        )

    if plateau.enabled and item.fuzz_test_name:
        effective_cap = (
            plateau.max_target_sec if plateau.max_target_sec > 0 else fuzz_for_sec
        )
    else:
        effective_cap = fuzz_for_sec
    if stage_deadline is not None and effective_cap > 0:
        remaining = int(max(1.0, stage_deadline - time.monotonic()))
        effective_cap = min(effective_cap, remaining)

    env = os.environ.copy()
    env.update(spec.extra_env)
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["ASAN_OPTIONS"] = _merge_asan_options(
        DEFAULT_FUZZTEST_ASAN_OPTIONS,
        spec.extra_env.get("ASAN_OPTIONS"),
        os.environ.get("ASAN_OPTIONS"),
    )
    # --corpus_database already loads <corpus>/<binary>/<Suite.Test>/{regression,coverage}
    # once at startup; setting FUZZTEST_TESTSUITE_IN_DIR to the same coverage/ directory
    # causes FuzzTest to load and re-save the entire seed corpus a second time.
    env.pop("FUZZTEST_TESTSUITE_IN_DIR", None)
    env.pop("FUZZTEST_TESTSUITE_OUT_DIR", None)
    env.pop("FUZZTEST_REPRODUCERS_OUT_DIR", None)
    env.pop("FUZZTEST_MINIMIZE_TESTSUITE_DIR", None)

    if effective_cap > 0 and item.fuzz_test_name:
        # Native FuzzTest --corpus_database layout: <corpus>/<binary>/<Suite.Test>/{coverage,crashing}
        item_corpus_root = corpus_dir / spec.binary_name / item.fuzz_test_name
        coverage_dir = item_corpus_root / "coverage"
        crashing_dir = item_corpus_root / "crashing"
        coverage_dir.mkdir(parents=True, exist_ok=True)
        crashing_dir.mkdir(parents=True, exist_ok=True)
        env["FUZZTEST_TESTSUITE_OUT_DIR"] = str(coverage_dir)
        env["FUZZTEST_REPRODUCERS_OUT_DIR"] = str(crashing_dir)
    elif effective_cap > 0:
        # Binary-level (--no-plateau-stop): let --corpus_database manage per-FUZZ_TEST
        # subdirectories natively instead of creating an orphaned <binary>/coverage dir.
        corpus_dir.mkdir(parents=True, exist_ok=True)

    pre_crashing = _snapshot_crashing_files(
        corpus_dir, spec.binary_name, item.fuzz_test_name
    )

    cmd = [str(spec.executable)]
    if item.fuzz_test_name and effective_cap > 0:
        cmd.extend(
            [
                f"--fuzz={item.fuzz_test_name}",
                f"--fuzz_for={effective_cap}s",
                f"--corpus_database={corpus_dir}",
            ]
        )
    elif effective_cap > 0:
        cmd.extend(
            [
                f"--fuzz_for={effective_cap}s",
                "--time_budget_type=total",
                f"--corpus_database={corpus_dir}",
            ]
        )

    t0 = time.monotonic()
    hard_timeout = max(120, effective_cap * 2 + 120)

    use_plateau_monitor = (
        plateau.enabled and item.fuzz_test_name is not None and effective_cap > 0
    )

    edges_re = re.compile(r"Edges covered:\s*(\d+)")
    fuzzing_started_re = re.compile(r"Fuzzing timeout set to:")
    stop_reason = "completed"
    edges_at_start: int | None = None
    best_edges = 0
    last_edge_gain_time = t0
    mutation_started_at: float | None = None
    graceful_stop_requested = False
    sigkill_escalated = False

    output_lines: list[str] = []
    proc = subprocess.Popen(
        cmd,
        cwd=spec.working_dir,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    line_q: queue.Queue[str | None] = queue.Queue()
    stop_reader = threading.Event()
    reader = threading.Thread(
        target=_stream_pipe_to_queue,
        args=(proc.stdout, line_q, stop_reader),
        daemon=True,
    )
    reader.start()

    eof_seen = False
    terminate_sent_at: float | None = None
    exited_at: float | None = None

    while True:
        # Drain available output lines in bounded batches so noisy targets spamming
        # stdout/stderr can never starve the plateau/timeout monitor checks below.
        if not eof_seen:
            drained = 0
            while drained < 256:
                try:
                    if drained == 0:
                        line = line_q.get(
                            timeout=0.2 if proc.poll() is None else 0.05
                        )
                    else:
                        line = line_q.get_nowait()
                except queue.Empty:
                    break
                if line is None:
                    eof_seen = True
                    break
                drained += 1
                output_lines.append(line)
                if mutation_started_at is None and fuzzing_started_re.search(line):
                    now_line = time.monotonic()
                    mutation_started_at = now_line
                    if last_edge_gain_time < now_line:
                        last_edge_gain_time = now_line
                m_edges = edges_re.search(line)
                if m_edges:
                    cur_edges = int(m_edges.group(1))
                    if edges_at_start is None:
                        edges_at_start = cur_edges
                        best_edges = cur_edges
                        last_edge_gain_time = time.monotonic()
                    elif cur_edges >= best_edges + plateau.min_edge_gain:
                        best_edges = cur_edges
                        last_edge_gain_time = time.monotonic()

        proc_done = proc.poll() is not None
        if proc_done and eof_seen:
            break

        now = time.monotonic()
        if proc_done:
            if exited_at is None:
                exited_at = now
            elif (now - exited_at) >= 5.0:
                # Child exited, but a lingering grandchild kept stdout open.
                # Signal the reader thread to stop polling and close the pipe cleanly.
                stop_reader.set()
                break

        elapsed_now = now - t0

        if not graceful_stop_requested and not proc_done:
            if elapsed_now >= hard_timeout:
                stop_reason = "timeout"
                proc.kill()
                terminate_sent_at = now
                graceful_stop_requested = True
            elif stage_deadline is not None and now >= stage_deadline:
                stop_reason = "stage_budget_exhausted"
                proc.terminate()
                terminate_sent_at = now
                graceful_stop_requested = True
            elif (
                use_plateau_monitor
                and mutation_started_at is not None
                and (now - mutation_started_at) >= plateau.min_warmup_sec
                and (now - last_edge_gain_time) >= plateau.plateau_window_sec
            ):
                stop_reason = "plateau_stop"
                # FuzzTest handles SIGTERM cleanly via Runtime::SetTerminationRequested(),
                # printing final stats and exiting with code 0.
                proc.terminate()
                terminate_sent_at = now
                graceful_stop_requested = True
        elif (
            terminate_sent_at is not None
            and not proc_done
            and (now - terminate_sent_at) >= 30.0
        ):
            sigkill_escalated = True
            proc.kill()

    reader.join(timeout=2.0)
    returncode = proc.wait()
    elapsed = time.monotonic() - t0
    output = "".join(output_lines)

    stats = _parse_fuzztest_stats(output)
    post_crashing = sorted(
        _snapshot_crashing_files(corpus_dir, spec.binary_name, item.fuzz_test_name)
        - pre_crashing
    )
    coverage_files = _count_item_coverage_files(
        corpus_dir, spec.binary_name, item.fuzz_test_name
    )
    stats["coverage_corpus_files"] = coverage_files
    if mutation_started_at is not None:
        stats["seed_load_sec"] = round(max(0.0, mutation_started_at - t0), 2)
    if post_crashing:
        stats["new_crashing_files"] = [str(p) for p in post_crashing]

    has_crash_marker = bool(post_crashing) or bool(stats.get("failed_tests")) or bool(
        CRASH_OUTPUT_RE.search(output)
    )

    if stop_reason == "timeout":
        ok = False
    elif has_crash_marker:
        ok = False
        stop_reason = "failed"
    elif returncode == 0:
        ok = True
    elif (
        graceful_stop_requested
        and stop_reason in ("plateau_stop", "stage_budget_exhausted")
        and (
            returncode in (-15, 143)
            or (sigkill_escalated and returncode in (-9, 137))
        )
    ):
        # Process received our graceful stop signal (or 30s escalation after slow teardown);
        # no crash markers or failing tests were observed.
        ok = True
    else:
        ok = False
        stop_reason = "failed"

    time_to_last_edge = round(max(0.0, last_edge_gain_time - t0), 2)
    saved_budget_sec = (
        round(max(0.0, float(effective_cap) - elapsed), 2)
        if ok and stop_reason == "plateau_stop" and effective_cap > 0
        else 0.0
    )

    stats["stop_reason"] = stop_reason
    stats["edges_at_start"] = edges_at_start if edges_at_start is not None else 0
    stats["time_to_last_edge_sec"] = time_to_last_edge
    stats["saved_budget_sec"] = saved_budget_sec
    stats["effective_cap_sec"] = effective_cap

    reproducer: str | None = None
    if not ok:
        failed_tests = stats.get("failed_tests", [])
        if failed_tests:
            target_flag = f" --fuzz={failed_tests[0]}"
        elif item.fuzz_test_name:
            target_flag = f" --fuzz={item.fuzz_test_name}"
        else:
            target_flag = ""
        if post_crashing:
            rel_crash = post_crashing[0]
            reproducer = (
                f"FUZZTEST_REPLAY={rel_crash} QT_QPA_PLATFORM=offscreen "
                f"{spec.executable}{target_flag}"
            )
        else:
            reproducer = f"QT_QPA_PLATFORM=offscreen {spec.executable}{target_flag}"

    return SuiteResult(
        stage="fuzztest",
        name=item.display_name,
        ok=ok,
        returncode=returncode,
        elapsed_sec=round(elapsed, 2),
        command=shlex.join(cmd),
        reproducer=reproducer,
        details=stats,
        log_tail="" if ok else _tail_lines(output, 60),
    )


def _count_test_corpus_files(
    corpus_dir: pathlib.Path,
    binary_name: str,
    fuzz_test_name: str,
) -> int:
    test_root = corpus_dir / binary_name / fuzz_test_name
    total = 0
    for subdir_name in ("coverage", "regression"):
        sub = test_root / subdir_name
        if sub.is_dir():
            total += sum(1 for p in sub.iterdir() if p.is_file())
    return total


def _build_replay_shards_for_binary(
    spec: FuzzBinarySpec,
    *,
    corpus_dir: pathlib.Path,
    max_shards: int,
    shard_threshold_files: int = 300,
    selected_tests: list[str] | None = None,
    discovered_tests_cache: dict[pathlib.Path, list[str]] | None = None,
) -> list[str | None]:
    """Partition a binary's FUZZ_TESTs into load-balanced `--gtest_filter` shards.

    Fast or small-corpus binaries run as a single unsharded `[None]` invocation
    (or single filtered shard when `selected_tests` is a proper subset), whereas
    multi-suite binaries with `>= shard_threshold_files` persisted inputs split across up to
    `max_shards` greedy file-count-balanced `--gtest_filter=A:B:...` shards so slow Qt/pipeline
    replays keep all worker cores busy instead of serializing onto 1 core.
    """
    explicit_subset = selected_tests is not None
    if explicit_subset:
        fuzz_tests = list(selected_tests)
        if not fuzz_tests:
            return []
        if max_shards <= 1 or len(fuzz_tests) <= 1:
            return [":".join(fuzz_tests)]
    else:
        if max_shards <= 1:
            return [None]
        bin_root = corpus_dir / spec.binary_name
        if not bin_root.is_dir():
            return [None]
        fuzz_tests = discover_fuzz_tests_in_binary(spec, cache=discovered_tests_cache)
        if len(fuzz_tests) <= 1:
            return [None]

    weighted_tests = [
        (t, _count_test_corpus_files(corpus_dir, spec.binary_name, t))
        for t in fuzz_tests
    ]
    total_files = sum(w for _, w in weighted_tests)
    if total_files < shard_threshold_files:
        return [":".join(fuzz_tests)] if explicit_subset else [None]

    num_buckets = min(max_shards, len(weighted_tests))
    buckets: list[list[str]] = [[] for _ in range(num_buckets)]
    bucket_loads = [0] * num_buckets

    # Greedy LPT (Longest Processing Time) assignment by corpus file count.
    for test_name, weight in sorted(
        weighted_tests, key=lambda pair: (-pair[1], pair[0])
    ):
        lightest_idx = min(range(num_buckets), key=lambda idx: bucket_loads[idx])
        buckets[lightest_idx].append(test_name)
        bucket_loads[lightest_idx] += max(1, weight)

    return [":".join(b) for b in buckets if b]


def _run_one_replay_shard(
    spec: FuzzBinarySpec,
    *,
    corpus_dir: pathlib.Path,
    gtest_filter: str | None = None,
) -> tuple[SuiteResult, float, float]:
    t_start = time.monotonic()
    if not spec.executable.is_file():
        t_end = time.monotonic()
        return (
            SuiteResult(
                stage="fuzztest-replay",
                name=spec.binary_name,
                ok=False,
                returncode=127,
                elapsed_sec=0.0,
                command=str(spec.executable),
                reproducer=f"cmake --build --target {spec.binary_name}",
                details={"error": f"Executable not found: {spec.executable}"},
            ),
            t_start,
            t_end,
        )

    env = os.environ.copy()
    env.update(spec.extra_env)
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["ASAN_OPTIONS"] = _merge_asan_options(
        DEFAULT_FUZZTEST_ASAN_OPTIONS,
        spec.extra_env.get("ASAN_OPTIONS"),
        os.environ.get("ASAN_OPTIONS"),
    )
    # Ensure replay does not inherit write/minimize variables from parent environment.
    for key in (
        "FUZZTEST_TESTSUITE_IN_DIR",
        "FUZZTEST_TESTSUITE_OUT_DIR",
        "FUZZTEST_MINIMIZE_TESTSUITE_DIR",
        "FUZZTEST_REPRODUCERS_OUT_DIR",
    ):
        env.pop(key, None)

    cmd = [
        str(spec.executable),
        "--replay_corpus_for=inf",
        f"--corpus_database={corpus_dir}",
    ]
    if gtest_filter:
        cmd.append(f"--gtest_filter={gtest_filter}")

    hard_timeout = 300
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
        output += f"\n[run_nightly_fuzz] Replay hard timeout exceeded ({hard_timeout}s)."

    t_end = time.monotonic()
    elapsed = t_end - t_start
    ok = returncode == 0
    stats = _parse_fuzztest_stats(output)
    replayed_count = len(re.findall(r"\[\.\]\s+Replaying\s+", output))
    stats["replayed_inputs"] = replayed_count

    reproducer: str | None = None
    if not ok:
        failed_tests = stats.get("failed_tests", [])
        if failed_tests:
            filter_arg = f" --gtest_filter={failed_tests[0]}"
        elif gtest_filter:
            filter_arg = f" --gtest_filter={gtest_filter}"
        else:
            filter_arg = ""
        reproducer = (
            f"QT_QPA_PLATFORM=offscreen {spec.executable} "
            f"--replay_corpus_for=inf --corpus_database={corpus_dir}{filter_arg}"
        )

    return (
        SuiteResult(
            stage="fuzztest-replay",
            name=spec.binary_name,
            ok=ok,
            returncode=returncode,
            elapsed_sec=round(elapsed, 2),
            command=shlex.join(cmd),
            reproducer=reproducer,
            details=stats,
            log_tail="" if ok else _tail_lines(output, 60),
        ),
        t_start,
        t_end,
    )


def _run_one_replay_binary(
    spec: FuzzBinarySpec,
    *,
    corpus_dir: pathlib.Path,
    gtest_filter: str | None = None,
) -> SuiteResult:
    res, _, _ = _run_one_replay_shard(
        spec, corpus_dir=corpus_dir, gtest_filter=gtest_filter
    )
    return res


def _merge_binary_replay_shards(
    spec: FuzzBinarySpec,
    *,
    corpus_dir: pathlib.Path,
    shard_outcomes: list[tuple[SuiteResult, float, float]],
) -> SuiteResult:
    if len(shard_outcomes) == 1:
        return shard_outcomes[0][0]

    ok = all(r.ok for r, _, _ in shard_outcomes)
    returncode = 0
    for r, _, _ in shard_outcomes:
        if not r.ok:
            returncode = r.returncode if r.returncode != 0 else 1
            break

    min_start = min(ts for _, ts, _ in shard_outcomes)
    max_end = max(te for _, _, te in shard_outcomes)
    wall_elapsed = round(max(0.0, max_end - min_start), 2)
    cpu_elapsed = round(sum(r.elapsed_sec for r, _, _ in shard_outcomes), 2)

    replayed_inputs = sum(
        int(r.details.get("replayed_inputs", 0)) for r, _, _ in shard_outcomes
    )
    tests_passed = sum(
        int(r.details.get("tests_passed", 0)) for r, _, _ in shard_outcomes
    )
    total_runs = sum(int(r.details.get("total_runs", 0)) for r, _, _ in shard_outcomes)
    max_edges = max(
        (int(r.details.get("max_edges_covered", 0)) for r, _, _ in shard_outcomes),
        default=0,
    )
    total_edges = max(
        (int(r.details.get("total_edges", 0)) for r, _, _ in shard_outcomes),
        default=0,
    )
    failed_tests: list[str] = []
    for r, _, _ in shard_outcomes:
        for ft in r.details.get("failed_tests", []):
            if ft not in failed_tests:
                failed_tests.append(ft)

    details: dict[str, Any] = {
        "tests_passed": tests_passed,
        "total_runs": total_runs,
        "max_edges_covered": max_edges,
        "total_edges": total_edges,
        "replayed_inputs": replayed_inputs,
        "shards": len(shard_outcomes),
        "cpu_sec": cpu_elapsed,
    }
    if failed_tests:
        details["failed_tests"] = failed_tests

    reproducer: str | None = None
    log_tails: list[str] = []
    for r, _, _ in shard_outcomes:
        if not r.ok:
            if reproducer is None and r.reproducer:
                reproducer = r.reproducer
            if r.log_tail:
                log_tails.append(r.log_tail)

    base_cmd = f"{spec.executable} --replay_corpus_for=inf --corpus_database={corpus_dir}"
    return SuiteResult(
        stage="fuzztest-replay",
        name=spec.binary_name,
        ok=ok,
        returncode=returncode,
        elapsed_sec=wall_elapsed,
        command=f"{base_cmd} [sharded x{len(shard_outcomes)}]",
        reproducer=reproducer,
        details=details,
        log_tail="\n---\n".join(log_tails),
    )


def run_corpus_replay_pass(
    specs: list[FuzzBinarySpec],
    *,
    corpus_dir: pathlib.Path,
    jobs: int,
    name_filter: str | None,
    fail_fast: bool,
    discovered_tests_cache: dict[pathlib.Path, list[str]] | None = None,
) -> list[SuiteResult]:
    """Replay persisted coverage + regression corpora across all discovered binaries."""
    filter_re = re.compile(name_filter) if name_filter else None
    selected_entries: list[tuple[FuzzBinarySpec, list[str] | None]] = []
    for spec in specs:
        if (
            filter_re is None
            or filter_re.search(spec.binary_name)
            or filter_re.search(spec.ctest_name)
        ):
            selected_entries.append((spec, None))
            continue
        # Support --fuzz-filter matching Suite.Test or binary::Suite.Test names.
        test_names = discover_fuzz_tests_in_binary(spec, cache=discovered_tests_cache)
        matched = [
            t
            for t in test_names
            if filter_re.search(f"{spec.binary_name}::{t}") or filter_re.search(t)
        ]
        if matched:
            selected_entries.append((spec, matched))

    if not selected_entries:
        return []

    shard_plan: list[tuple[FuzzBinarySpec, list[str | None]]] = [
        (
            spec,
            _build_replay_shards_for_binary(
                spec,
                corpus_dir=corpus_dir,
                max_shards=jobs if not fail_fast else 1,
                selected_tests=subset_tests,
                discovered_tests_cache=discovered_tests_cache,
            ),
        )
        for spec, subset_tests in selected_entries
    ]
    total_tasks = sum(len(shards) for _, shards in shard_plan)
    shard_note = (
        f" ({total_tasks} shard(s))" if total_tasks > len(selected_entries) else ""
    )
    print(
        f"[fuzztest-replay] Replaying persisted corpora across {len(selected_entries)} "
        f"binary/binaries{shard_note} with {jobs} worker(s)...",
        flush=True,
    )
    results: list[SuiteResult] = []
    if jobs <= 1 or fail_fast:
        for spec, shards in shard_plan:
            gf = shards[0] if shards else None
            res = _run_one_replay_binary(spec, corpus_dir=corpus_dir, gtest_filter=gf)
            status = "PASS" if res.ok else f"FAIL (rc={res.returncode})"
            print(
                f"[fuzztest-replay] {res.name}: {status} "
                f"({res.elapsed_sec:.1f}s, replayed={res.details.get('replayed_inputs', 0)})",
                flush=True,
            )
            results.append(res)
            if not res.ok and fail_fast:
                break
    else:
        pending_counts = {spec.binary_name: len(shards) for spec, shards in shard_plan}
        collected: dict[str, list[tuple[SuiteResult, float, float]]] = {
            spec.binary_name: [] for spec, _ in shard_plan
        }
        spec_by_name = {spec.binary_name: spec for spec, _ in shard_plan}

        with concurrent.futures.ThreadPoolExecutor(
            max_workers=max(1, min(jobs, total_tasks))
        ) as pool:
            fut_to_bin: dict[
                concurrent.futures.Future[tuple[SuiteResult, float, float]], str
            ] = {}
            # Submit multi-shard heavy binaries first so they span the full stage window.
            for spec, shards in sorted(
                shard_plan, key=lambda pair: (-len(pair[1]), pair[0].binary_name)
            ):
                for gf in shards:
                    fut = pool.submit(
                        _run_one_replay_shard,
                        spec,
                        corpus_dir=corpus_dir,
                        gtest_filter=gf,
                    )
                    fut_to_bin[fut] = spec.binary_name

            for fut in concurrent.futures.as_completed(fut_to_bin):
                bname = fut_to_bin[fut]
                outcome = fut.result()
                collected[bname].append(outcome)
                pending_counts[bname] -= 1
                if pending_counts[bname] == 0:
                    res = _merge_binary_replay_shards(
                        spec_by_name[bname],
                        corpus_dir=corpus_dir,
                        shard_outcomes=collected[bname],
                    )
                    status = "PASS" if res.ok else f"FAIL (rc={res.returncode})"
                    shards_used = res.details.get("shards", 1)
                    shard_tag = f", shards={shards_used}" if shards_used > 1 else ""
                    print(
                        f"[fuzztest-replay] {res.name}: {status} "
                        f"({res.elapsed_sec:.1f}s, replayed={res.details.get('replayed_inputs', 0)}{shard_tag})",
                        flush=True,
                    )
                    results.append(res)
        results.sort(key=lambda r: r.name)
    return results


def minimize_test_coverage_corpus(
    item: FuzzWorkItem,
    *,
    corpus_dir: pathlib.Path,
) -> dict[str, Any]:
    """Collapse `<corpus>/<binary>/<Suite.Test>/coverage` via FUZZTEST_MINIMIZE_TESTSUITE_DIR.

    Writes minimized inputs to a temporary staging directory and atomically swaps it over
    `coverage/` only when minimization exits 0 with at least one retained file. Never touches
    `crashing/` or `regression/`.
    """
    spec = item.spec
    if not item.fuzz_test_name or not spec.executable.is_file():
        return {"minimized": False, "files_before": 0, "files_after": 0}

    cov_dir = corpus_dir / spec.binary_name / item.fuzz_test_name / "coverage"
    if not cov_dir.is_dir():
        return {"minimized": False, "files_before": 0, "files_after": 0}

    orig_files = [p for p in cov_dir.iterdir() if p.is_file()]
    files_before = len(orig_files)
    if files_before <= 1:
        return {
            "minimized": False,
            "files_before": files_before,
            "files_after": files_before,
        }

    suffix = f"{os.getpid()}_{threading.get_ident()}"
    staging_dir = cov_dir.parent / f".coverage_min_staging_{suffix}"
    backup_dir = cov_dir.parent / f".coverage_min_backup_{suffix}"
    shutil.rmtree(staging_dir, ignore_errors=True)
    shutil.rmtree(backup_dir, ignore_errors=True)
    staging_dir.mkdir(parents=True, exist_ok=True)

    env = os.environ.copy()
    env.update(spec.extra_env)
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["ASAN_OPTIONS"] = _merge_asan_options(
        DEFAULT_FUZZTEST_ASAN_OPTIONS,
        spec.extra_env.get("ASAN_OPTIONS"),
        os.environ.get("ASAN_OPTIONS"),
    )
    env["FUZZTEST_MINIMIZE_TESTSUITE_DIR"] = str(cov_dir)
    env["FUZZTEST_TESTSUITE_OUT_DIR"] = str(staging_dir)
    env.pop("FUZZTEST_TESTSUITE_IN_DIR", None)
    env.pop("FUZZTEST_REPRODUCERS_OUT_DIR", None)

    cmd = [str(spec.executable), f"--fuzz={item.fuzz_test_name}"]
    try:
        proc = subprocess.run(
            cmd,
            cwd=spec.working_dir,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            encoding="utf-8",
            errors="replace",
            timeout=300,
            check=False,
        )
        staged_files = [p for p in staging_dir.iterdir() if p.is_file()]
        files_after = len(staged_files)
        if proc.returncode != 0 or files_after == 0 or files_after > files_before:
            return {
                "minimized": False,
                "returncode": proc.returncode,
                "files_before": files_before,
                "files_after": files_before,
            }

        # Atomic swap: move original aside -> move staging into place -> delete backup.
        cov_dir.rename(backup_dir)
        try:
            staging_dir.rename(cov_dir)
        except OSError:
            backup_dir.rename(cov_dir)
            raise
        shutil.rmtree(backup_dir, ignore_errors=True)
        return {
            "minimized": True,
            "returncode": 0,
            "files_before": files_before,
            "files_after": files_after,
        }
    except (OSError, subprocess.TimeoutExpired):
        return {
            "minimized": False,
            "files_before": files_before,
            "files_after": files_before,
        }
    finally:
        shutil.rmtree(staging_dir, ignore_errors=True)
        if cov_dir.is_dir():
            shutil.rmtree(backup_dir, ignore_errors=True)


def run_corpus_minimization_pass(
    specs: list[FuzzBinarySpec],
    *,
    corpus_dir: pathlib.Path,
    jobs: int,
    force_all: bool,
    threshold_files: int,
    name_filter: str | None,
) -> dict[str, Any]:
    """Minimize per-FUZZ_TEST coverage directories matching force_all or > threshold_files."""
    if not corpus_dir.is_dir():
        return {
            "targets_minimized": 0,
            "files_before": 0,
            "files_after": 0,
            "reduction_pct": 0.0,
        }

    filter_re = re.compile(name_filter) if name_filter else None
    spec_by_name = {s.binary_name: s for s in specs}
    candidates: list[FuzzWorkItem] = []

    for bin_dir in sorted(corpus_dir.iterdir()):
        if not bin_dir.is_dir() or bin_dir.name not in spec_by_name:
            continue
        spec = spec_by_name[bin_dir.name]
        bin_entries: list[tuple[FuzzWorkItem, int]] = []
        for test_dir in sorted(bin_dir.iterdir()):
            if not test_dir.is_dir() or "." not in test_dir.name:
                continue
            cov_dir = test_dir / "coverage"
            if not cov_dir.is_dir():
                continue
            item = FuzzWorkItem(spec=spec, fuzz_test_name=test_dir.name)
            if filter_re and not (
                filter_re.search(spec.binary_name)
                or filter_re.search(item.display_name)
            ):
                continue
            count = sum(1 for p in cov_dir.iterdir() if p.is_file())
            if count <= 1:
                continue
            bin_entries.append((item, count))

        bin_total = sum(c for _, c in bin_entries)
        per_bin_suite_floor = max(32, threshold_files // 5) if threshold_files > 0 else 0
        bin_over_combined_cap = threshold_files > 0 and bin_total > (threshold_files * 2)

        for item, count in bin_entries:
            if (
                force_all
                or (threshold_files > 0 and count > threshold_files)
                or (bin_over_combined_cap and count >= per_bin_suite_floor)
            ):
                candidates.append(item)

    if not candidates:
        return {
            "targets_minimized": 0,
            "files_before": 0,
            "files_after": 0,
            "reduction_pct": 0.0,
        }

    print(
        f"[fuzztest-minimize] Minimizing {len(candidates)} coverage corpus dir(s) "
        f"with {jobs} worker(s)...",
        flush=True,
    )
    total_before = 0
    total_after = 0
    minimized_count = 0

    with concurrent.futures.ThreadPoolExecutor(
        max_workers=max(1, min(jobs, len(candidates)))
    ) as pool:
        fut_map = {
            pool.submit(
                minimize_test_coverage_corpus, item, corpus_dir=corpus_dir
            ): item
            for item in candidates
        }
        for fut in concurrent.futures.as_completed(fut_map):
            item = fut_map[fut]
            info = fut.result()
            if info.get("minimized"):
                minimized_count += 1
                total_before += int(info["files_before"])
                total_after += int(info["files_after"])
                print(
                    f"[fuzztest-minimize] {item.display_name}: "
                    f"{info['files_before']} -> {info['files_after']} files",
                    flush=True,
                )

    reduction_pct = (
        round((1.0 - (total_after / total_before)) * 100.0, 1)
        if total_before > 0
        else 0.0
    )
    return {
        "targets_minimized": minimized_count,
        "files_before": total_before,
        "files_after": total_after,
        "reduction_pct": reduction_pct,
    }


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
    plateau: PlateauStopConfig,
    maintenance: CorpusMaintenanceConfig,
) -> tuple[list[SuiteResult], dict[str, Any] | None, dict[str, Any], dict[str, Any] | None]:
    specs = discover_fuzztest_binaries(ctest_bin, preset, build_dir)
    if not specs:
        raise RuntimeError(
            f"No CTest entries labeled 'fuzz' found for preset '{preset}'. "
            "Ensure ENABLE_FUZZ_TESTING=ON."
        )

    discovered_tests_cache: dict[pathlib.Path, list[str]] = {}
    results: list[SuiteResult] = []
    replay_results: list[SuiteResult] = []
    if maintenance.replay_only or maintenance.replay_before_mutate:
        replay_results = run_corpus_replay_pass(
            specs,
            corpus_dir=corpus_dir,
            jobs=jobs,
            name_filter=name_filter,
            fail_fast=fail_fast,
            discovered_tests_cache=discovered_tests_cache,
        )
        results.extend(replay_results)

    skipped_items = 0
    mutation_results: list[SuiteResult] = []
    mode_desc = "replay-only"
    work_items: list[FuzzWorkItem] = []

    skip_mutation = maintenance.replay_only or (
        fail_fast and any(not r.ok for r in replay_results)
    )
    will_mutate_corpus = (not skip_mutation) and (
        fuzz_for_sec > 0 or (plateau.enabled and plateau.max_target_sec > 0)
    )
    if will_mutate_corpus:
        corpus_dir.mkdir(parents=True, exist_ok=True)

    if not skip_mutation:
        per_fuzz_test = plateau.enabled and (
            plateau.max_target_sec > 0 or fuzz_for_sec > 0
        )
        work_items = build_fuzz_work_queue(
            specs,
            per_fuzz_test=per_fuzz_test,
            name_filter=name_filter,
            rotate_queue_by_day=maintenance.rotate_queue_by_day,
            discovered_tests_cache=discovered_tests_cache,
        )
        if not work_items:
            raise RuntimeError(
                f"No FuzzTest targets matched filter '{name_filter}' across {len(specs)} binaries."
            )

        stage_deadline: float | None = None
        if per_fuzz_test and plateau.total_stage_budget_sec > 0:
            stage_deadline = time.monotonic() + float(plateau.total_stage_budget_sec)

        if per_fuzz_test:
            effective_max_desc = (
                plateau.max_target_sec if plateau.max_target_sec > 0 else fuzz_for_sec
            )
            budget_desc = (
                f"shared pool={plateau.total_stage_budget_sec}s"
                if plateau.total_stage_budget_sec > 0
                else "no shared pool cap"
            )
            mode_desc = (
                f"plateau-stopped per-FUZZ_TEST (warmup={plateau.min_warmup_sec:.0f}s, "
                f"idle={plateau.plateau_window_sec:.0f}s, max={effective_max_desc}s, {budget_desc})"
            )
        elif fuzz_for_sec > 0:
            mode_desc = f"continuous ({fuzz_for_sec}s total/binary)"
        else:
            mode_desc = "unit/property smoke"

        print(
            f"[fuzztest] Discovered {len(specs)} binaries ({len(work_items)} work item(s)); "
            f"running {mode_desc} with {jobs} worker(s)...",
            flush=True,
        )

        stop_flag = threading.Event()
        item_queue: queue.Queue[FuzzWorkItem] = queue.Queue()
        for wi in work_items:
            item_queue.put(wi)
        results_lock = threading.Lock()

        def worker_loop() -> None:
            nonlocal skipped_items
            while not stop_flag.is_set():
                try:
                    wi = item_queue.get_nowait()
                except queue.Empty:
                    return
                if stage_deadline is not None and (stage_deadline - time.monotonic()) < 5.0:
                    with results_lock:
                        skipped_items += 1
                    item_queue.task_done()
                    continue

                res = _run_one_fuzztest_item(
                    wi,
                    fuzz_for_sec=fuzz_for_sec,
                    corpus_dir=corpus_dir,
                    plateau=plateau,
                    stage_deadline=stage_deadline,
                )
                reason = res.details.get("stop_reason", "completed")
                saved = res.details.get("saved_budget_sec", 0.0)
                status = "PASS" if res.ok else f"FAIL (rc={res.returncode})"
                saved_str = f", saved={saved:.1f}s" if saved > 0 else ""
                print(
                    f"[fuzztest] {res.name}: {status} [{reason}] "
                    f"({res.elapsed_sec:.1f}s, runs={res.details.get('total_runs', 0)}, "
                    f"edges={res.details.get('max_edges_covered', 0)}{saved_str})",
                    flush=True,
                )
                with results_lock:
                    mutation_results.append(res)
                if not res.ok and fail_fast:
                    stop_flag.set()
                item_queue.task_done()

        worker_count = 1 if fail_fast else max(1, min(jobs, len(work_items)))
        if worker_count == 1:
            worker_loop()
        else:
            with concurrent.futures.ThreadPoolExecutor(max_workers=worker_count) as pool:
                futures = [pool.submit(worker_loop) for _ in range(worker_count)]
                for fut in futures:
                    fut.result()

        mutation_results.sort(key=lambda r: r.name)
        results.extend(mutation_results)

    # Guard corpus mutation passes so read-only modes (--replay-only without explicit
    # --minimize-corpus, and --profile smoke / unit-property runs) never modify or delete
    # persisted corpus files on disk.
    minimization_summary: dict[str, Any] | None = None
    allow_threshold_minimize = (
        will_mutate_corpus and maintenance.minimize_threshold_files > 0
    )
    if maintenance.minimize_corpus or allow_threshold_minimize:
        min_res = run_corpus_minimization_pass(
            specs,
            corpus_dir=corpus_dir,
            jobs=jobs,
            force_all=maintenance.minimize_corpus,
            threshold_files=(
                maintenance.minimize_threshold_files if will_mutate_corpus else 0
            ),
            name_filter=name_filter,
        )
        if maintenance.minimize_corpus or min_res["targets_minimized"] > 0:
            minimization_summary = min_res

    prune_info: dict[str, Any] | None = None
    if will_mutate_corpus:
        prune_info = prune_coverage_corpus(corpus_dir, max_corpus_mb)

    plateau_stopped_count = sum(
        1 for r in mutation_results if r.details.get("stop_reason") == "plateau_stop"
    )
    total_saved_sec = round(
        sum(float(r.details.get("saved_budget_sec", 0.0)) for r in mutation_results), 1
    )
    stage_meta: dict[str, Any] = {
        "mode": mode_desc,
        "binaries_discovered": len(specs),
        "replay_binaries_run": len(replay_results),
        "replay_inputs_total": sum(
            int(r.details.get("replayed_inputs", 0)) for r in replay_results
        ),
        "work_items_queued": len(work_items),
        "work_items_executed": len(mutation_results),
        "work_items_skipped_budget": skipped_items,
        "plateau_stopped_count": plateau_stopped_count,
        "total_saved_budget_sec": total_saved_sec,
        "rotate_queue_by_day": maintenance.rotate_queue_by_day,
    }
    return results, prune_info, stage_meta, minimization_summary


def render_markdown_summary(report: dict[str, Any]) -> str:
    lines: list[str] = []
    status_emoji = "PASS" if report["overall_ok"] else "FAIL"
    lines.append(f"## Nightly Fuzzing Campaign Report — {status_emoji}")
    lines.append("")
    lines.append(f"- **Timestamp (UTC):** `{report['timestamp_utc']}`")
    lines.append(
        f"- **Preset / Profile / Stage:** `{report['preset']}` / `{report['profile']}` / `{report['stage']}`"
    )
    lines.append(
        f"- **Total Wall Time:** `{report['total_elapsed_sec']:.1f}s` "
        f"(`{report['passed_count']}/{report['total_count']}` passed)"
    )
    ft_meta = report.get("fuzztest_meta")
    if ft_meta:
        lines.append(f"- **FuzzTest Scheduling Mode:** `{ft_meta['mode']}`")
        if ft_meta.get("plateau_stopped_count", 0) > 0:
            lines.append(
                f"- **Plateau Early Stops:** `{ft_meta['plateau_stopped_count']}/{ft_meta['work_items_executed']}` "
                f"(reallocated `{ft_meta['total_saved_budget_sec']:.1f}s` to shared pool)"
            )
        if ft_meta.get("work_items_skipped_budget", 0) > 0:
            lines.append(
                f"- **Deferred by Shared Stage Cap:** `{ft_meta['work_items_skipped_budget']}` item(s)"
            )
    if report.get("minimization_summary"):
        ms = report["minimization_summary"]
        lines.append(
            f"- **Corpus Minimization:** `{ms['targets_minimized']}` target(s), "
            f"`{ms['files_before']} -> {ms['files_after']}` files (`-{ms['reduction_pct']:.1f}%`)"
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

    ft_replay = [r for r in report["results"] if r["stage"] == "fuzztest-replay"]
    if ft_replay:
        passed_r = sum(1 for r in ft_replay if r["ok"])
        total_inputs = sum(int(r["details"].get("replayed_inputs", 0)) for r in ft_replay)
        lines.append("### Stage 2a — Universal Corpus Regression Replay")
        lines.append("")
        lines.append(
            f"- **Binaries Passed:** `{passed_r}/{len(ft_replay)}` "
            f"(`{total_inputs}` persisted corpus input(s) replayed)"
        )
        lines.append("")
        lines.append("| Binary | Status | Wall Time | Replayed Inputs | Tests Passed |")
        lines.append("| :--- | :---: | :---: | :---: | :---: |")
        for r in ft_replay:
            d = r["details"]
            status = "PASS" if r["ok"] else "FAIL"
            lines.append(
                f"| `{r['name']}` | {status} | {r['elapsed_sec']:.1f}s | "
                f"{d.get('replayed_inputs', 0)} | {d.get('tests_passed', 0)} |"
            )
        lines.append("")

    ft = [r for r in report["results"] if r["stage"] == "fuzztest"]
    if ft:
        lines.append("### Stage 2 — Google `FuzzTest` Coverage Campaign")
        lines.append("")
        lines.append(
            "| Target | Status | Stop Reason | Wall Time | Last Edge | Saved | Runs | Edges | Corpus |"
        )
        lines.append("| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |")
        for r in ft:
            d = r["details"]
            status = "PASS" if r["ok"] else "FAIL"
            edges_str = (
                f"{d.get('max_edges_covered', 0)}/{d.get('total_edges', 0)}"
                if d.get("total_edges")
                else str(d.get("max_edges_covered", 0))
            )
            last_edge = f"{d.get('time_to_last_edge_sec', 0.0):.1f}s"
            saved_val = float(d.get("saved_budget_sec", 0.0))
            saved_str = f"{saved_val:.1f}s" if saved_val > 0 else "-"
            lines.append(
                f"| `{r['name']}` | {status} | `{d.get('stop_reason', 'completed')}` | "
                f"{r['elapsed_sec']:.1f}s | {last_edge} | {saved_str} | "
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
            unique_list = r["details"].get("unique_failures")
            if unique_list:
                lines.append(
                    f"- **Unique Failure Buckets:** `{len(unique_list)}` "
                    f"(`{r['details'].get('total_failure_hits', len(unique_list))}` total seed hit(s))"
                )
                lines.append("")
                for u in unique_list:
                    lines.append(
                        f"##### Unique Failure #{u.get('index', '?')} (`{u.get('hits', 1)}` hit(s))"
                    )
                    if u.get("dedup_key"):
                        lines.append(f"- **Dedup Key:** `{u['dedup_key']}`")
                    if u.get("active_swarm"):
                        lines.append(f"- {u['active_swarm']}")
                    if u.get("reproducer"):
                        lines.append("```bash")
                        lines.append(u["reproducer"])
                        lines.append("```")
                    lines.append("")
            else:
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
        "--max-failures",
        type=int,
        default=None,
        help="Override WT_FUZZ_MAX_FAILURES for deduplicated ShadowOracle multi-failure collection.",
    )
    parser.add_argument(
        "--shadow-timeout-sec",
        type=int,
        default=None,
        help="Per-suite wall-clock timeout in seconds for Stage 1 ShadowOracle suites (0 = unlimited; default depends on profile).",
    )
    parser.add_argument(
        "--fuzz-for-sec",
        type=int,
        default=None,
        help="Override FuzzTest duration in seconds (per-binary when --no-plateau-stop, or max-target-sec when --plateau-stop).",
    )
    parser.add_argument(
        "--fuzz-jobs",
        type=int,
        default=None,
        help="Number of FuzzTest targets to execute in parallel (default: min(cpus, 4)).",
    )
    plateau_group = parser.add_mutually_exclusive_group()
    plateau_group.add_argument(
        "--plateau-stop",
        dest="plateau_stop",
        action="store_true",
        default=None,
        help="Enable per-FUZZ_TEST coverage-plateau early stopping and shared budget pooling.",
    )
    plateau_group.add_argument(
        "--no-plateau-stop",
        dest="plateau_stop",
        action="store_false",
        default=None,
        help="Disable plateau early stopping (use fixed per-binary --time_budget_type=total).",
    )
    parser.add_argument(
        "--min-warmup-sec",
        type=float,
        default=None,
        help="Minimum seconds before coverage-plateau early stopping can trigger.",
    )
    parser.add_argument(
        "--plateau-window-sec",
        type=float,
        default=None,
        help="Idle seconds without new Edges covered before graceful SIGTERM early stop.",
    )
    parser.add_argument(
        "--min-edge-gain",
        type=int,
        default=1,
        help="Minimum new edges required to reset the plateau idle timer (default: 1).",
    )
    parser.add_argument(
        "--max-target-sec",
        type=int,
        default=None,
        help="Maximum seconds for a single FUZZ_TEST in plateau-stop mode.",
    )
    parser.add_argument(
        "--total-fuzz-budget-sec",
        type=int,
        default=None,
        help="Shared wall-clock budget in seconds across the entire FuzzTest stage (0 = unlimited).",
    )
    parser.add_argument(
        "--replay-all",
        action="store_true",
        help="Replay persisted coverage + regression corpora across all fuzz binaries before mutating.",
    )
    parser.add_argument(
        "--replay-only",
        action="store_true",
        help="Run only the universal corpus regression replay pass (skip FuzzTest mutation).",
    )
    parser.add_argument(
        "--minimize-corpus",
        action="store_true",
        help="Run FUZZTEST_MINIMIZE_TESTSUITE_DIR across all per-test coverage corpora.",
    )
    parser.add_argument(
        "--minimize-threshold-files",
        type=int,
        default=500,
        help="Auto-minimize any per-test coverage dir exceeding this file count (0 = disable; default: 500).",
    )
    parser.add_argument(
        "--no-rotate-queue",
        action="store_true",
        help="Disable UTC day-of-year starting offset on the round-robin binary queue.",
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
        help="Optional regex filter on FuzzTest binary or binary::Suite.Test names.",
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
    max_failures = (
        args.max_failures if args.max_failures is not None else profile.max_failures
    )
    shadow_timeout_sec = max(
        0,
        args.shadow_timeout_sec
        if args.shadow_timeout_sec is not None
        else profile.shadow_timeout_sec,
    )
    fuzz_for_sec = (
        args.fuzz_for_sec if args.fuzz_for_sec is not None else profile.fuzz_for_sec
    )

    plateau_enabled = (
        args.plateau_stop
        if args.plateau_stop is not None
        else (
            True
            if args.plateau_window_sec is not None
            else profile.plateau_stop
        )
    )
    min_warmup_sec = (
        args.min_warmup_sec
        if args.min_warmup_sec is not None
        else profile.min_warmup_sec
    )
    plateau_window_sec = (
        args.plateau_window_sec
        if args.plateau_window_sec is not None
        else profile.plateau_window_sec
    )
    max_target_sec = (
        args.max_target_sec
        if args.max_target_sec is not None
        else (
            args.fuzz_for_sec
            if args.fuzz_for_sec is not None
            else profile.max_target_sec
        )
    )
    total_stage_budget_sec = (
        args.total_fuzz_budget_sec
        if args.total_fuzz_budget_sec is not None
        else profile.total_stage_budget_sec
    )
    plateau_cfg = PlateauStopConfig(
        enabled=plateau_enabled,
        min_warmup_sec=min_warmup_sec,
        plateau_window_sec=plateau_window_sec,
        min_edge_gain=max(1, args.min_edge_gain),
        max_target_sec=max(0, max_target_sec),
        total_stage_budget_sec=max(0, total_stage_budget_sec),
    )

    maintenance_cfg = CorpusMaintenanceConfig(
        replay_before_mutate=args.replay_all,
        replay_only=args.replay_only,
        minimize_corpus=args.minimize_corpus,
        minimize_threshold_files=max(0, args.minimize_threshold_files),
        rotate_queue_by_day=not args.no_rotate_queue,
    )

    default_jobs = max(1, min(os.cpu_count() or 2, 4))
    fuzz_jobs = max(1, args.fuzz_jobs if args.fuzz_jobs is not None else default_jobs)

    t_campaign_start = time.monotonic()
    all_results: list[SuiteResult] = []
    corpus_summary: dict[str, Any] | None = None
    fuzztest_meta: dict[str, Any] | None = None
    minimization_summary: dict[str, Any] | None = None

    if args.stage in ("all", "shadow-oracle"):
        shadow_results = run_shadow_oracle_stage(
            ctest_bin=ctest_bin,
            preset=args.preset,
            seeds=seeds,
            steps=steps,
            base_seed=base_seed,
            swarm_fraction=swarm_fraction,
            threads=args.threads,
            max_failures=max_failures,
            fail_fast=args.fail_fast,
            shadow_timeout_sec=shadow_timeout_sec,
        )
        all_results.extend(shadow_results)

    if args.stage in ("all", "fuzztest") and not (
        args.fail_fast and any(not r.ok for r in all_results)
    ):
        (
            ft_results,
            corpus_summary,
            fuzztest_meta,
            minimization_summary,
        ) = run_fuzztest_stage(
            ctest_bin=ctest_bin,
            preset=args.preset,
            build_dir=build_dir,
            fuzz_for_sec=fuzz_for_sec,
            corpus_dir=corpus_dir,
            jobs=fuzz_jobs,
            name_filter=args.fuzz_filter,
            fail_fast=args.fail_fast,
            max_corpus_mb=args.max_corpus_mb,
            plateau=plateau_cfg,
            maintenance=maintenance_cfg,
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
        "fuzztest_meta": fuzztest_meta,
        "minimization_summary": minimization_summary,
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
