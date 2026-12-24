#!/usr/bin/env python3
"""Deterministic 4-tier architecture layering checker and header-surface diff hasher.

Enforces WhiskerToolbox's downward dependency DAG (Tier 3 -> Tier 2 -> Tier 1 -> Tier 0),
the Test/Production firewall, frozen Tier-0 vocabulary, and @file Doxygen presence on new
production headers. Also computes the SHA-256 hash of uncommitted src/ header and
CMakeLists.txt changes (including Doxygen comments) for the pre-build arch-reviewer gate.
"""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
from typing import Iterable


#Vendored third-party headers exempt from project Doxygen / Qt checks
VENDORED_SUBPATHS = (
    "src/CoreGeometry/include/CoreGeometry/bop12/",
)

# Forbidden upward or test-harness identifiers in Tier-0 headers (code + comments)
TIER0_FORBIDDEN_TOKENS = (
    "DataManager",
    "ScratchFilePath",
    "ScratchArtifact",
    "CommandContractSpec",
    "CommandFuzz",
    "ShadowOracle",
    "SobolSequence",
    "QWidget",
    "QObject",
)

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
CMAKE_LINK_BLOCK_RE = re.compile(
    r"target_link_libraries\s*\(([^)]*)\)", re.DOTALL | re.IGNORECASE
)


def find_repo_root(start: Path | None = None) -> Path:
    cur = (start or Path(__file__).resolve()).resolve()
    if cur.is_file():
        cur = cur.parent
    for candidate in (cur, *cur.parents):
        if (candidate / ".git").exists() and (candidate / "src").is_dir():
            return candidate
    raise RuntimeError(f"Could not locate WhiskerToolbox repository root from {cur}")


def classify_src_tier(rel_posix: str) -> int | None:
    """Return 0, 1, 2, or 3 for paths under src/, or None for non-src paths."""
    if not rel_posix.startswith("src/"):
        return None

    # Tier 3 — Qt6 GUI & OpenGL Rendering
    if rel_posix.startswith(("src/WhiskerToolbox/", "src/PlottingOpenGL/")):
        return 3

    # Tier 0 — Pure Foundations
    tier0_prefixes = (
        "src/DataObjects/DataTypeEnum/",
        "src/DataObjects/TypeTraits/",
        "src/CoreGeometry/",
        "src/CoreMath/",
        "src/CoreUtilities/",
        "src/Observer/",
        "src/SpatialIndex/",
        "src/ParameterSchema/",
    )
    if rel_posix.startswith(tier0_prefixes):
        return 0

    # TimeFrame & TransformTypes sit at Tier 1 (pure temporal/transform types + header-only identity)
    if rel_posix.startswith(("src/TimeFrame/", "src/TransformTypes/")):
        return 1

    # Tier 1 — Core Identity & Data Objects (Zero Qt, Zero DataManager)
    tier1_prefixes = (
        "src/Entity/",
        "src/DataObjects/RaggedTimeSeries/",
        "src/DataObjects/AnalogTimeSeries/",
        "src/DataObjects/DigitalTimeSeries/",
        "src/DataObjects/Lines/",
        "src/DataObjects/Points/",
        "src/DataObjects/Masks/",
        "src/DataObjects/Media/",
        "src/DataObjects/Tensors/",
        "src/ImageProcessing/",
    )
    if rel_posix.startswith(tier1_prefixes):
        return 1

    # All remaining libraries under src/ are Tier 2 headless services / IO / compute / analysis
    return 2


def classify_include_target_tier(inc_path: str) -> tuple[int | None, str | None]:
    """Classify an #include path into (tier, violation_category)."""
    norm = inc_path.strip().replace("\\", "/")

    # Test / Benchmark headers must never appear in production files
    if (
        norm.startswith(("tests/", "benchmark/", "catch2/", "oracle_v2/", "stochastic/"))
        or "/oracle_v2/" in norm
        or "/stochastic/" in norm
    ):
        return (99, "test/benchmark header")

    # Qt headers belong strictly to Tier 3
    first_seg = norm.split("/")[0]
    if first_seg.startswith(("Qt", "QApplication", "QWidget", "QObject", "QString", "QColor", "QImage", "QThread")):
        return (3, "Qt6 header")

    if norm.startswith(("WhiskerToolbox/", "PlottingOpenGL/")):
        return (3, "Tier-3 UI/OpenGL header")

    tier2_roots = (
        "DataManager/",
        "DataManager.hpp",
        "IO/core/",
        "IO/formats/",
        "Commands/",
        "GatherResult/",
        "TransformsV2/",
        "TensorDesign/",
        "DataSynthesizer/",
        "Diagnostics/",
        "MediaProcessingPipeline/",
        "TriageSession/",
        "CorePlotting/",
        "PlotDataExport/",
        "MLCore/",
        "DeepLearning/",
        "python_bindings/",
    )
    if norm.startswith(tier2_roots):
        return (2, "Tier-2 service/compute header")

    tier1_roots = (
        "Entity/",
        "RaggedTimeSeries/",
        "AnalogTimeSeries/",
        "DigitalTimeSeries/",
        "Lines/",
        "Points/",
        "Masks/",
        "Media/",
        "Tensors/",
        "ImageProcessing/",
    )
    if norm.startswith(tier1_roots):
        return (1, "Tier-1 data-object/entity header")

    tier0_roots = (
        "DataTypeEnum/",
        "TypeTraits/",
        "CoreGeometry/",
        "CoreMath/",
        "CoreUtilities/",
        "Observer/",
        "SpatialIndex/",
        "ParameterSchema/",
        "TimeFrame/",
    )
    if norm.startswith(tier0_roots):
        return (0, "Tier-0 foundation header")

    return (None, None)


CMAKE_TARGET_TIERS: dict[str, int] = {
    # Tier 0
    "DataTypeEnum": 0,
    "DataTypeTraits": 0,
    "NEURALYZER_GEOMETRY": 0,
    "CoreMath": 0,
    "CoreUtilities": 0,
    "ObserverData": 0,
    "WhiskerToolbox::ObserverData": 0,
    "SpatialIndex": 0,
    "ParameterSchema": 0,
    "WhiskerToolbox::ParameterSchema": 0,
    # Tier 1 (including TimeFrame clock identity boundary)
    "TimeFrame": 1,
    "WhiskerToolbox::TimeFrame": 1,
    "Entity": 1,
    "WhiskerToolbox::Entity": 1,
    "RaggedTimeSeries": 1,
    "WhiskerToolbox::RaggedTimeSeries": 1,
    "SpatialRaggedTimeSeries": 1,
    "WhiskerToolbox::SpatialRaggedTimeSeries": 1,
    "AnalogTimeSeries": 1,
    "WhiskerToolbox::AnalogTimeSeries": 1,
    "DigitalTimeSeries": 1,
    "WhiskerToolbox::DigitalTimeSeries": 1,
    "LineData": 1,
    "WhiskerToolbox::LineData": 1,
    "PointData": 1,
    "WhiskerToolbox::PointData": 1,
    "MaskData": 1,
    "WhiskerToolbox::MaskData": 1,
    "MediaData": 1,
    "WhiskerToolbox::MediaData": 1,
    "TensorData": 1,
    "WhiskerToolbox::TensorData": 1,
    "ImageProcessing": 1,
    # Tier 2
    "DataManagerIO": 2,
    "Commands": 2,
    "DataManager": 2,
    "GatherResult": 2,
    "TransformsV2": 2,
    "WhiskerToolbox::TransformsV2": 2,
    "TensorDesign": 2,
    "WhiskerToolbox::TensorDesign": 2,
    "DataSynthesizer": 2,
    "Diagnostics": 2,
    "WhiskerToolbox::Diagnostics": 2,
    "MediaProcessingPipeline": 2,
    "TriageSession": 2,
    "CorePlotting": 2,
    "PlotDataExport": 2,
    "MLCore": 2,
    "DeepLearning": 2,
    # Tier 3
    "EditorState": 3,
    "KeymapSystem": 3,
    "AutoParamWidget": 3,
    "WhiskerToolbox::AutoParamWidget": 3,
    "DataViews": 3,
    "ImportPreview_Core": 3,
    "ImportPreview_HDF5": 3,
    "ImportPreview_Registration": 3,
    "PlottingOpenGL": 3,
    "LayoutTesting": 3,
    "WhiskerToolbox": 3,
}


def is_test_source(rel_posix: str) -> bool:
    return (
        rel_posix.startswith(("tests/", "benchmark/"))
        or rel_posix.endswith((".test.cpp", "_test.cpp", ".benchmark.cpp"))
        or "/tests/" in rel_posix
    )


def is_vendored(rel_posix: str) -> bool:
    return any(rel_posix.startswith(prefix) for prefix in VENDORED_SUBPATHS)


def get_git_changed_files(repo_root: Path) -> tuple[list[str], set[str]]:
    """Return (changed_or_untracked_rel_paths, untracked_rel_paths)."""
    proc = subprocess.run(
        ["git", "status", "--porcelain=v1", "-uall"],
        cwd=repo_root,
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        return ([], set())

    changed: list[str] = []
    untracked: set[str] = set()
    for raw_line in proc.stdout.splitlines():
        if len(raw_line) < 4:
            continue
        status = raw_line[:2]
        path_part = raw_line[3:].strip()
        if " -> " in path_part:
            path_part = path_part.split(" -> ", 1)[1].strip()
        if path_part.startswith('"') and path_part.endswith('"'):
            path_part = path_part[1:-1]
        rel_posix = path_part.replace("\\", "/")
        if "D" in status and not (repo_root / rel_posix).exists():
            continue
        changed.append(rel_posix)
        if status == "??":
            untracked.add(rel_posix)
    return (sorted(set(changed)), untracked)


def check_cpp_file(repo_root: Path, rel_posix: str, require_doxygen_file_tag: bool) -> list[str]:
    violations: list[str] = []
    if is_test_source(rel_posix) or is_vendored(rel_posix):
        return violations

    src_tier = classify_src_tier(rel_posix)
    if src_tier is None:
        return violations

    abs_path = repo_root / rel_posix
    if not abs_path.is_file():
        return violations

    text = abs_path.read_text(encoding="utf-8", errors="replace")
    lines = text.splitlines()

    # Check @file Doxygen header on newly created public headers under src/
    if require_doxygen_file_tag and rel_posix.endswith((".hpp", ".h")):
        head_chunk = "\n".join(lines[:35])
        if "@file" not in head_chunk and "\\file" not in head_chunk:
            violations.append(
                f"{rel_posix}:1: new production header is missing a top-of-file '@file' Doxygen block"
            )

    in_block_comment = False
    for lineno, line in enumerate(lines, start=1):
        m = INCLUDE_RE.match(line)
        if m:
            inc_target = m.group(2)
            # ParameterSchema/ExtractParameterSchema.hpp bridges TimeFrameIndexReflector template trait
            if (
                rel_posix == "src/ParameterSchema/ExtractParameterSchema.hpp"
                and inc_target == "TimeFrame/TimeFrameIndexReflector.hpp"
            ):
                continue

            inc_tier, desc = classify_include_target_tier(inc_target)
            if inc_tier == 99:
                violations.append(
                    f"{rel_posix}:{lineno}: Test/Prod Firewall violation — src/ file includes {desc} '{inc_target}'"
                )
            elif inc_tier is not None and inc_tier > src_tier:
                violations.append(
                    f"{rel_posix}:{lineno}: Upward Layering violation — Tier-{src_tier} file includes {desc} '{inc_target}' (Tier {inc_tier})"
                )

        if src_tier == 0 and rel_posix.endswith((".hpp", ".h")):
            # Strip comments for deterministic Stage 1 code-token check (Stage 2 arch-reviewer audits Doxygen prose)
            code_part = line
            if in_block_comment:
                end_idx = code_part.find("*/")
                if end_idx == -1:
                    continue
                code_part = code_part[end_idx + 2 :]
                in_block_comment = False
            while "/*" in code_part:
                start_idx = code_part.index("/*")
                end_idx = code_part.find("*/", start_idx + 2)
                if end_idx == -1:
                    code_part = code_part[:start_idx]
                    in_block_comment = True
                    break
                code_part = code_part[:start_idx] + " " + code_part[end_idx + 2 :]
            code_part = code_part.split("//", 1)[0]

            for token in TIER0_FORBIDDEN_TOKENS:
                if re.search(rf"\b{re.escape(token)}\b", code_part):
                    violations.append(
                        f"{rel_posix}:{lineno}: Tier-0 upward/test vocabulary leakage — forbidden identifier '{token}' in Tier-0 header code"
                    )

    return violations


def check_cmake_file(repo_root: Path, rel_posix: str) -> list[str]:
    violations: list[str] = []
    if not rel_posix.startswith("src/") or not rel_posix.endswith("CMakeLists.txt"):
        return violations
    if is_test_source(rel_posix):
        return violations

    src_tier = classify_src_tier(rel_posix)
    if src_tier is None:
        return violations

    abs_path = repo_root / rel_posix
    if not abs_path.is_file():
        return violations

    raw = abs_path.read_text(encoding="utf-8", errors="replace")
    # Strip CMake line comments before scanning target_link_libraries
    cleaned = "\n".join(line.split("#", 1)[0] for line in raw.splitlines())

    for match in CMAKE_LINK_BLOCK_RE.finditer(cleaned):
        tokens = match.group(1).split()
        if not tokens:
            continue
        owner_target = tokens[0]
        if owner_target.startswith("test_") or "_test" in owner_target:
            continue
        for tok in tokens[1:]:
            if tok in ("PUBLIC", "PRIVATE", "INTERFACE"):
                continue
            if tok.startswith("Qt6::") and src_tier < 3:
                violations.append(
                    f"{rel_posix}: Tier-{src_tier} CMake target '{owner_target}' links Qt6 target '{tok}' (allowed only in Tier 3)"
                )
                continue
            dep_tier = CMAKE_TARGET_TIERS.get(tok)
            if dep_tier is not None and dep_tier > src_tier:
                violations.append(
                    f"{rel_posix}: Tier-{src_tier} CMake target '{owner_target}' links upward to Tier-{dep_tier} target '{tok}'"
                )

    return violations


def run_layer_checks(repo_root: Path, changed_only: bool) -> list[str]:
    violations: list[str] = []
    if changed_only:
        changed, untracked = get_git_changed_files(repo_root)
        candidates = [
            p
            for p in changed
            if p.startswith("src/")
            and (p.endswith((".hpp", ".h", ".cpp")) or p.endswith("CMakeLists.txt"))
        ]
    else:
        untracked = set()
        candidates = []
        for root, _, files in os.walk(repo_root / "src"):
            for fname in files:
                if fname.endswith((".hpp", ".h", ".cpp")) or fname == "CMakeLists.txt":
                    rel = (Path(root) / fname).relative_to(repo_root).as_posix()
                    candidates.append(rel)
        candidates.sort()

    for rel_posix in candidates:
        if rel_posix.endswith("CMakeLists.txt"):
            violations.extend(check_cmake_file(repo_root, rel_posix))
        else:
            violations.extend(
                check_cpp_file(
                    repo_root,
                    rel_posix,
                    require_doxygen_file_tag=(rel_posix in untracked),
                )
            )
    return violations


def is_architectural_surface_file(rel_posix: str) -> bool:
    """True for production headers under src/ and CMakeLists.txt files."""
    if rel_posix == "CMakeLists.txt":
        return True
    if not rel_posix.startswith("src/"):
        return False
    if is_test_source(rel_posix) or is_vendored(rel_posix):
        return False
    return rel_posix.endswith((".hpp", ".h")) or rel_posix.endswith("CMakeLists.txt")


def compute_architectural_surface_diff(repo_root: Path) -> tuple[str, list[str], str]:
    """Return (sha256_hex, surface_files, human_readable_diff_bundle).

    Preserves 100% of Doxygen and code comments while normalizing CRLF and
    trailing horizontal whitespace so formatting line-endings stay deterministic.
    """
    changed, untracked = get_git_changed_files(repo_root)
    surface_files = [p for p in changed if is_architectural_surface_file(p)]
    if not surface_files:
        return ("", [], "")

    chunks: list[str] = []
    hasher = hashlib.sha256()

    for rel_posix in surface_files:
        abs_path = repo_root / rel_posix
        if rel_posix in untracked and abs_path.is_file():
            content = abs_path.read_text(encoding="utf-8", errors="replace")
            norm_lines = [line.rstrip() for line in content.replace("\r\n", "\n").splitlines()]
            block = f"=== NEW FILE: {rel_posix} ===\n" + "\n".join(norm_lines) + "\n"
        else:
            proc = subprocess.run(
                ["git", "diff", "HEAD", "--unified=5", "--", rel_posix],
                cwd=repo_root,
                capture_output=True,
                text=True,
                check=False,
            )
            raw_diff = proc.stdout.replace("\r\n", "\n")
            filtered_lines = []
            for line in raw_diff.splitlines():
                if line.startswith("index "):
                    continue
                filtered_lines.append(line.rstrip())
            block = f"=== MODIFIED FILE: {rel_posix} ===\n" + "\n".join(filtered_lines) + "\n"

        chunks.append(block)
        hasher.update(block.encode("utf-8"))

    return (hasher.hexdigest(), surface_files, "\n".join(chunks))


def main(argv: Iterable[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--changed",
        action="store_true",
        help="Check only git-modified and untracked files under src/ (default)",
    )
    mode.add_argument(
        "--all",
        action="store_true",
        help="Audit every C++ and CMakeLists.txt file under src/",
    )
    mode.add_argument(
        "--print-surface-diff",
        action="store_true",
        help="Print SURFACE_SHA256, modified src/ header & CMakeLists list, and full diff",
    )
    args = parser.parse_args(list(argv) if argv is not None else None)

    repo_root = find_repo_root()

    if args.print_surface_diff:
        digest, files, diff_text = compute_architectural_surface_diff(repo_root)
        print(f"SURFACE_SHA256={digest or 'CLEAN'}")
        print(f"SURFACE_FILE_COUNT={len(files)}")
        for f in files:
            print(f"SURFACE_FILE={f}")
        print("")
        if diff_text:
            print(diff_text)
        return 0

    violations = run_layer_checks(repo_root, changed_only=not args.all)
    if violations:
        print(f"Architecture layering check FAILED ({len(violations)} violation(s)):")
        for v in violations:
            print(f"  - {v}")
        return 1

    scope = "all src/ files" if args.all else "changed src/ files"
    print(f"Architecture layering check PASSED ({scope}).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
