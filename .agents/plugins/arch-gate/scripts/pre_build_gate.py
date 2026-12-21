#!/usr/bin/env python3
"""Antigravity PreToolUse hook gating `cmake --build` on 4-tier layering & arch-reviewer stamp."""

from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import re
import sys


# Match actual `cmake --build` invocations while ignoring grep/echo strings
CMAKE_BUILD_CMD_RE = re.compile(r"(?:^|[;&|\n]\s*)cmake\b[^;&|\n]*\s--build\b")
WAIVER_RE = re.compile(
    r"\b(?:waive|skip|bypass|override)\s+arch(?:itecture)?\s+(?:review|gate|check)\b",
    re.IGNORECASE,
)


def emit(decision: str, reason: str = "") -> None:
    out: dict[str, str] = {"decision": decision}
    if reason:
        out["reason"] = reason
    sys.stdout.write(json.dumps(out))
    sys.stdout.flush()


def load_layer_checker(repo_root: Path):
    checker_path = repo_root / "tools" / "static_analysis" / "check_architecture_layers.py"
    spec = importlib.util.spec_from_file_location("check_architecture_layers", checker_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {checker_path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def resolve_repo_root(payload: dict) -> Path:
    for ws in payload.get("workspacePaths") or []:
        p = Path(ws)
        if (p / "src").is_dir() and (p / ".git").exists():
            return p.resolve()
    cwd = payload.get("cwd")
    if cwd:
        p = Path(cwd)
        for candidate in (p, *p.parents):
            if (candidate / "src").is_dir() and (candidate / ".git").exists():
                return candidate.resolve()
    # Fallback relative to .agents/plugins/arch-gate/scripts/pre_build_gate.py
    return Path(__file__).resolve().parents[4]


def resolve_stamp_path(payload: dict, repo_root: Path) -> Path:
    art_dir = payload.get("artifactDirectoryPath") or ""
    if art_dir:
        return Path(art_dir) / "scratch" / "arch_review_stamp.json"
    return repo_root / "out" / "arch_review_stamp.json"


def main() -> int:
    raw_stdin = sys.stdin.read().strip()
    if not raw_stdin:
        emit("allow")
        return 0

    try:
        payload = json.loads(raw_stdin)
    except json.JSONDecodeError:
        emit("allow")
        return 0

    tool_call = payload.get("toolCall") or {}
    if tool_call.get("name") != "run_command":
        emit("allow")
        return 0

    cmd_line = (tool_call.get("args") or {}).get("CommandLine") or ""
    if not CMAKE_BUILD_CMD_RE.search(cmd_line):
        emit("allow")
        return 0

    last_user_input = payload.get("lastUserInput") or ""
    if WAIVER_RE.search(last_user_input):
        emit("allow")
        return 0

    repo_root = resolve_repo_root(payload)
    checker = load_layer_checker(repo_root)

    # Stage 1: Fast deterministic 4-tier #include, CMake link, & Tier-0 vocabulary check
    violations = checker.run_layer_checks(repo_root, changed_only=True)
    if violations:
        bullet_list = "\n".join(f"  - {v}" for v in violations[:12])
        emit(
            "deny",
            "Blocked before cmake --build by Stage 1 Architecture Layering Check:\n"
            f"{bullet_list}\n"
            "Fix the upward dependency, test-in-src leak, or missing @file Doxygen header before building.",
        )
        return 0

    # Stage 2: Check whether production src/ headers or CMakeLists.txt changed
    surface_hash, surface_files, _ = checker.compute_architectural_surface_diff(repo_root)
    if not surface_files:
        # Only .cpp implementation files, tests/, or docs/ changed -> 0-friction build!
        emit("allow")
        return 0

    stamp_path = resolve_stamp_path(payload, repo_root)
    if stamp_path.is_file():
        try:
            stamp = json.loads(stamp_path.read_text(encoding="utf-8"))
            if stamp.get("verdict") == "PASS" and stamp.get("diff_hash") == surface_hash:
                emit("allow")
                return 0
        except (OSError, json.JSONDecodeError):
            pass

    files_preview = ", ".join(surface_files[:8])
    if len(surface_files) > 8:
        files_preview += f", ... (+{len(surface_files) - 8} more)"

    emit(
        "deny",
        "Pre-build architecture & Doxygen review required before compiling modified src/ headers or CMakeLists.\n"
        f"  diff_hash: {surface_hash}\n"
        f"  changed_surface_files: [{files_preview}]\n"
        f"  stamp_path: {stamp_path}\n"
        "Action required: Call invoke_subagent(TypeName='arch-reviewer', Role='Pre-Build Architecture Reviewer', "
        f"Prompt='Audit current src/ header and CMakeLists changes for diff_hash={surface_hash} and write PASS stamp to {stamp_path} if clean.'). "
        "Once arch-reviewer returns PASS, re-run cmake --build.",
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
