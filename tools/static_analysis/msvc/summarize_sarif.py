#!/usr/bin/env python3
"""Aggregate, deduplicate, and summarize MSVC /analyze SARIF logs.

Usage examples:
    python tools/static_analysis/msvc/summarize_sarif.py
    python tools/static_analysis/msvc/summarize_sarif.py --module DataManager --list
    python tools/static_analysis/msvc/summarize_sarif.py --rule C26830 --list
    python tools/static_analysis/msvc/summarize_sarif.py --merge-out out/build/MSVC/Analyze/merged.sarif
"""

from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import sys
from urllib.parse import unquote, urlparse


DEFAULT_EXCLUDE_FRAGMENTS = (
    "_autogen/",
    "/_deps/",
    "/vcpkg_installed/",
    "cmake_pch",
)


def uri_to_path(uri: str) -> Path:
    """Convert a SARIF file:// URI (or raw filesystem path) to a Path."""
    if uri.startswith("file://"):
        parsed = urlparse(uri)
        raw = unquote(parsed.path)
        # Windows file:///c:/foo -> c:/foo
        if len(raw) >= 3 and raw[0] == "/" and raw[2] == ":":
            raw = raw[1:]
        return Path(raw)
    return Path(uri)


def resolve_artifact_uri(run: dict, artifact_loc: dict) -> str:
    """Resolve artifactLocation.uri either directly or via run.artifacts[index]."""
    uri = artifact_loc.get("uri")
    if uri:
        return uri
    idx = artifact_loc.get("index")
    if isinstance(idx, int):
        artifacts = run.get("artifacts", [])
        if 0 <= idx < len(artifacts):
            return artifacts[idx].get("location", {}).get("uri", "")
    return ""


def normalize_rel_path(path: Path, source_root: Path) -> str | None:
    """Return a forward-slash path relative to source_root, or None if outside."""
    try:
        rel = path.resolve(strict=False).relative_to(source_root.resolve(strict=False))
        return rel.as_posix()
    except ValueError:
        return None


def module_name(rel_path: str) -> str:
    """Group src/<Module>/... (or src/WhiskerToolbox/<Submodule>/...) for summary tables."""
    parts = rel_path.split("/")
    if len(parts) >= 3 and parts[0] == "src" and parts[1] == "WhiskerToolbox":
        return f"src/WhiskerToolbox/{parts[2]}"
    if len(parts) >= 2 and parts[0] == "src":
        return f"src/{parts[1]}"
    return parts[0] if parts else "<unknown>"


def parse_args() -> argparse.Namespace:
    repo_root = Path(__file__).resolve().parents[3]
    parser = argparse.ArgumentParser(
        description="Aggregate and summarize MSVC /analyze SARIF logs."
    )
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=repo_root / "out" / "build" / "MSVC" / "Analyze",
        help="Build directory containing *.sarif files (default: out/build/MSVC/Analyze)",
    )
    parser.add_argument(
        "--source-root",
        type=Path,
        default=repo_root,
        help="Repository root directory (default: auto-detected)",
    )
    parser.add_argument(
        "--scope",
        default="src/",
        help="Only include findings under this repo-relative prefix (default: src/)",
    )
    parser.add_argument(
        "--all-files",
        action="store_true",
        help="Include findings outside --scope and in generated/external paths",
    )
    parser.add_argument(
        "--rule",
        action="append",
        default=[],
        help="Filter to specific rule ID(s) (repeatable, e.g. --rule C26830)",
    )
    parser.add_argument(
        "--module",
        default="",
        help="Filter to findings whose relative path contains this substring (case-insensitive)",
    )
    parser.add_argument(
        "--list",
        action="store_true",
        dest="list_findings",
        help="Print each unique finding (file:line [RuleId] message)",
    )
    parser.add_argument(
        "--limit",
        type=int,
        default=200,
        help="Maximum findings to print with --list (default: 200; 0 = unlimited)",
    )
    parser.add_argument(
        "--merge-out",
        type=Path,
        default=None,
        help="Optional path to write a single deduplicated SARIF 2.1.0 file",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    build_dir: Path = args.build_dir
    source_root: Path = args.source_root.resolve()

    if not build_dir.exists():
        print(f"Build directory not found: {build_dir}", file=sys.stderr)
        return 1

    sarif_files = sorted(
        p for p in build_dir.rglob("*.sarif")
        if args.merge_out is None or p.resolve() != args.merge_out.resolve()
    )
    if not sarif_files:
        print(f"No .sarif files found under {build_dir}")
        return 0

    rule_filter = {r.upper() for r in args.rule}
    module_filter = args.module.lower()
    scope_prefix = args.scope.replace("\\", "/")

    raw_total = 0
    seen_keys: set[tuple[str, str, int, int, str]] = set()
    unique_findings: list[tuple[str, int, int, str, str]] = []
    merged_results: list[dict] = []
    driver_info: dict | None = None
    parse_errors = 0

    for sarif_path in sarif_files:
        try:
            data = json.loads(sarif_path.read_text(encoding="utf-8-sig"))
        except (OSError, json.JSONDecodeError) as exc:
            parse_errors += 1
            print(f"Warning: failed to read {sarif_path}: {exc}", file=sys.stderr)
            continue

        for run in data.get("runs", []):
            if driver_info is None:
                driver_info = run.get("tool", {}).get("driver")

            for result in run.get("results", []):
                raw_total += 1
                rule_id = str(result.get("ruleId", "UNKNOWN")).upper()
                if rule_filter and rule_id not in rule_filter:
                    continue

                message = result.get("message", {}).get("text", "").strip()
                locations = result.get("locations", [])
                if not locations:
                    continue

                phys = locations[0].get("physicalLocation", {})
                uri = resolve_artifact_uri(run, phys.get("artifactLocation", {}))
                if not uri:
                    continue

                file_path = uri_to_path(uri)
                rel = normalize_rel_path(file_path, source_root)
                display_path = rel if rel is not None else file_path.as_posix()

                if not args.all_files:
                    if rel is None or (scope_prefix and not rel.startswith(scope_prefix)):
                        continue
                    lower_rel = rel.lower()
                    if any(frag in lower_rel for frag in DEFAULT_EXCLUDE_FRAGMENTS):
                        continue

                if module_filter and module_filter not in display_path.lower():
                    continue

                region = phys.get("region", {})
                line = int(region.get("startLine", 0))
                col = int(region.get("startColumn", 0))

                dedup_key = (rule_id, display_path.lower(), line, col, message)
                if dedup_key in seen_keys:
                    continue
                seen_keys.add(dedup_key)
                unique_findings.append((display_path, line, col, rule_id, message))

                if args.merge_out is not None:
                    # Rewrite artifactLocation to use inline URI so merged results are self-contained.
                    merged_result = json.loads(json.dumps(result))
                    for loc in merged_result.get("locations", []):
                        pl = loc.get("physicalLocation", {})
                        al = pl.get("artifactLocation")
                        if isinstance(al, dict):
                            resolved = resolve_artifact_uri(run, al)
                            if resolved:
                                rel_u = normalize_rel_path(uri_to_path(resolved), source_root)
                                pl["artifactLocation"] = {"uri": rel_u or resolved}
                    merged_result.pop("analysisTarget", None)
                    for flow in merged_result.get("codeFlows", []):
                        for tf in flow.get("threadFlows", []):
                            for tloc in tf.get("locations", []):
                                pl = tloc.get("location", {}).get("physicalLocation", {})
                                al = pl.get("artifactLocation")
                                if isinstance(al, dict):
                                    resolved = resolve_artifact_uri(run, al)
                                    if resolved:
                                        rel_u = normalize_rel_path(uri_to_path(resolved), source_root)
                                        pl["artifactLocation"] = {"uri": rel_u or resolved}
                    merged_results.append(merged_result)

    unique_findings.sort(key=lambda item: (item[0], item[1], item[2], item[3]))

    print(f"SARIF files scanned : {len(sarif_files)} (parse errors: {parse_errors})")
    print(f"Raw findings (all)  : {raw_total}")
    print(f"Unique in-scope     : {len(unique_findings)}")

    if unique_findings:
        rule_counts = Counter(item[3] for item in unique_findings)
        rule_samples: dict[str, str] = {}
        for _, _, _, rule_id, message in unique_findings:
            rule_samples.setdefault(rule_id, message)

        print("\nBy Rule ID:")
        for rule_id, count in rule_counts.most_common():
            sample = rule_samples[rule_id]
            if len(sample) > 80:
                sample = sample[:77] + "..."
            print(f"  {count:5d}  {rule_id:<8s}  {sample}")

        mod_counts = Counter(module_name(item[0]) for item in unique_findings)
        print("\nBy Module:")
        for mod, count in mod_counts.most_common():
            print(f"  {count:5d}  {mod}")

        if args.list_findings:
            print("\nFindings:")
            shown = unique_findings if args.limit == 0 else unique_findings[: args.limit]
            for path_str, line, col, rule_id, message in shown:
                print(f"  {path_str}:{line}:{col} [{rule_id}] {message}")
            if args.limit and len(unique_findings) > args.limit:
                print(
                    f"  ... ({len(unique_findings) - args.limit} more omitted; pass --limit 0 to show all)"
                )

    if args.merge_out is not None:
        args.merge_out.parent.mkdir(parents=True, exist_ok=True)
        merged_doc = {
            "version": "2.1.0",
            "$schema": "https://schemastore.azurewebsites.net/schemas/json/sarif-2.1.0-rtm.5.json",
            "runs": [
                {
                    "tool": {
                        "driver": driver_info
                        or {
                            "name": "PREfast",
                            "fullName": "PREfast Code Analysis",
                            "informationUri": "https://aka.ms/cpp/ca",
                        }
                    },
                    "results": merged_results,
                }
            ],
        }
        args.merge_out.write_text(json.dumps(merged_doc, indent=2), encoding="utf-8")
        print(f"\nWrote merged SARIF ({len(merged_results)} findings) to: {args.merge_out}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
