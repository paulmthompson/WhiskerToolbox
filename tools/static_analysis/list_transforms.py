#!/usr/bin/env python3
"""Fast static catalog of registered TransformsV2 transforms, range reductions, and algorithm @briefs.

Scans `src/TransformsV2/` without compiling or loading binaries (< 50 ms) so contributors and
agents can quickly check whether an existing transformation or range reduction already covers a
use case before proposing a new one.

Examples:
    python3 tools/static_analysis/list_transforms.py
    python3 tools/static_analysis/list_transforms.py -q interval
    python3 tools/static_analysis/list_transforms.py --input Line2D
    python3 tools/static_analysis/list_transforms.py --output float --kind reduction
    python3 tools/static_analysis/list_transforms.py --kind headers
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import sys
from typing import Any


REPO_ROOT = Path(__file__).resolve().parents[2]
TRANSFORMS_V2_DIR = REPO_ROOT / "src" / "TransformsV2"


def _split_top_level_csv(text: str) -> list[str]:
    parts: list[str] = []
    depth = 0
    current: list[str] = []
    for ch in text:
        if ch in "<([":
            depth += 1
            current.append(ch)
        elif ch in ">)]":
            depth = max(0, depth - 1)
            current.append(ch)
        elif ch == "," and depth == 0:
            item = "".join(current).strip()
            if item:
                parts.append(re.sub(r"\s+", " ", item))
            current = []
        else:
            current.append(ch)
    tail = "".join(current).strip()
    if tail:
        parts.append(re.sub(r"\s+", " ", tail))
    return parts


def _extract_balanced(src: str, open_pos: int, open_ch: str, close_ch: str) -> tuple[str, int]:
    depth = 0
    in_str = False
    escape = False
    for idx in range(open_pos, len(src)):
        ch = src[idx]
        if in_str:
            if escape:
                escape = False
            elif ch == "\\":
                escape = True
            elif ch == '"':
                in_str = False
            continue
        if ch == '"':
            in_str = True
        elif ch == open_ch:
            depth += 1
        elif ch == close_ch:
            depth -= 1
            if depth == 0:
                return src[open_pos + 1 : idx], idx + 1
    return src[open_pos + 1 :], len(src)


def _extract_string_field(block: str, field_name: str) -> str:
    pattern = re.compile(
        rf"\.{re.escape(field_name)}\s*=\s*((?:\"[^\"]*\"\s*)+)",
        re.DOTALL,
    )
    match = pattern.search(block)
    if not match:
        return ""
    literals = re.findall(r'"([^"]*)"', match.group(1))
    return "".join(literals).strip()


def _classify_registration(helper_name: str, targs: list[str]) -> tuple[str, str, str, str]:
    """Return (kind, input_sig, output_sig, params_type)."""
    if "BinaryContainerTransform" in helper_name:
        in_sig = f"({targs[0]}, {targs[1]})" if len(targs) >= 2 else "?"
        out_sig = targs[2] if len(targs) >= 3 else "?"
        params = targs[3] if len(targs) >= 4 else "NoParams"
        return "BinaryContainer", in_sig, out_sig, params
    if "ContainerTransform" in helper_name:
        in_sig = targs[0] if len(targs) >= 1 else "?"
        out_sig = targs[1] if len(targs) >= 2 else "?"
        params = targs[2] if len(targs) >= 3 else "NoParams"
        return "Container", in_sig, out_sig, params
    if "BinaryTransform" in helper_name:
        in_sig = f"({targs[0]}, {targs[1]})" if len(targs) >= 2 else "?"
        out_sig = targs[2] if len(targs) >= 3 else "?"
        params = targs[3] if len(targs) >= 4 else "NoParams"
        return "BinaryElement", in_sig, out_sig, params
    if "TimeGroupedTransform" in helper_name:
        in_sig = f"span<{targs[0]}>" if len(targs) >= 1 else "?"
        out_sig = f"vector<{targs[1]}>" if len(targs) >= 2 else "?"
        params = targs[2] if len(targs) >= 3 else "NoParams"
        return "TimeGrouped", in_sig, out_sig, params
    if "Reduction" in helper_name:
        in_sig = f"span<{targs[0]}>" if len(targs) >= 1 else "?"
        out_sig = targs[1] if len(targs) >= 2 else "?"
        params = targs[2] if len(targs) >= 3 else "NoReductionParams"
        return "RangeReduction", in_sig, out_sig, params

    in_sig = targs[0] if len(targs) >= 1 else "?"
    out_sig = targs[1] if len(targs) >= 2 else "?"
    params = targs[2] if len(targs) >= 3 else "NoParams"
    return "Element", in_sig, out_sig, params


REG_HEAD_RE = re.compile(
    r"\b("
    r"Register(?:Stateless|Context|TimeGrouped|StatelessTimeGrouped|ContextTimeGrouped|Binary|Container|BinaryContainer)?Transform"
    r"|register(?:Context|TimeGrouped|Binary|Container|BinaryContainer)?Transform"
    r"|register(?:Stateless)?Reduction"
    r")\s*<"
)


def scan_registrations(root: Path) -> list[dict[str, Any]]:
    entries: list[dict[str, Any]] = []
    for cpp_path in sorted(root.rglob("*.cpp")):
        if cpp_path.name.endswith(".test.cpp"):
            continue
        src = cpp_path.read_text(encoding="utf-8", errors="replace")
        pos = 0
        while True:
            match = REG_HEAD_RE.search(src, pos)
            if not match:
                break
            helper = match.group(1)
            lt_pos = match.end() - 1
            targ_str, after_gt = _extract_balanced(src, lt_pos, "<", ">")
            # Skip whitespace to opening '(' of constructor/call
            paren_pos = after_gt
            while paren_pos < len(src) and src[paren_pos].isspace():
                paren_pos += 1
            if paren_pos >= len(src) or src[paren_pos] != "(":
                pos = after_gt
                continue
            call_body, after_paren = _extract_balanced(src, paren_pos, "(", ")")
            pos = after_paren

            # First string literal in call_body is the registered transform/reduction name
            name_match = re.match(r'\s*"([^"]+)"', call_body)
            if not name_match:
                continue
            reg_name = name_match.group(1)
            targs = _split_top_level_csv(targ_str)
            kind, in_sig, out_sig, params = _classify_registration(helper, targs)
            description = _extract_string_field(call_body, "description")
            category = _extract_string_field(call_body, "category")
            line_no = src.count("\n", 0, match.start()) + 1

            entries.append(
                {
                    "kind": kind,
                    "name": reg_name,
                    "input": in_sig,
                    "output": out_sig,
                    "params": params,
                    "category": category,
                    "description": description,
                    "file": str(cpp_path.relative_to(REPO_ROOT)),
                    "line": line_no,
                }
            )
    return entries


def _extract_brief(head: str) -> str:
    lines = head.splitlines()
    collecting = False
    parts: list[str] = []
    for raw_line in lines:
        stripped = re.sub(r"^\s*(?:/\*\*|\*|///)?\s*", "", raw_line).rstrip()
        if stripped.endswith("*/"):
            stripped = stripped[:-2].rstrip()
        if not collecting:
            m = re.match(r"@brief\s+(.*)$", stripped)
            if m:
                collecting = True
                if m.group(1):
                    parts.append(m.group(1))
        else:
            if not stripped or stripped.startswith("@") or stripped.startswith("*/") or stripped.startswith("##"):
                break
            parts.append(stripped)
    return " ".join(parts).strip() or "(no @brief tag)"


def scan_algorithm_headers(root: Path) -> list[dict[str, Any]]:
    alg_dir = root / "algorithms"
    headers: list[dict[str, Any]] = []
    if not alg_dir.is_dir():
        return headers
    for hpp_path in sorted(alg_dir.rglob("*.hpp")):
        src = hpp_path.read_text(encoding="utf-8", errors="replace")
        headers.append(
            {
                "kind": "Header",
                "name": hpp_path.stem,
                "file": str(hpp_path.relative_to(REPO_ROOT)),
                "brief": _extract_brief(src[:2500]),
            }
        )
    return headers


def _matches_filter(entry: dict[str, Any], args: argparse.Namespace) -> bool:
    kind = entry["kind"]
    if args.kind == "element" and kind not in ("Element", "TimeGrouped", "BinaryElement"):
        return False
    if args.kind == "container" and kind not in ("Container", "BinaryContainer"):
        return False
    if args.kind == "reduction" and kind != "RangeReduction":
        return False
    if args.kind == "headers" and kind != "Header":
        return False

    if args.input:
        in_val = entry.get("input", "")
        if args.input.lower() not in in_val.lower():
            return False
    if args.output:
        out_val = entry.get("output", "")
        if args.output.lower() not in out_val.lower():
            return False
    if args.query:
        haystack = " ".join(
            str(entry.get(k, ""))
            for k in ("name", "kind", "input", "output", "params", "category", "description", "brief", "file")
        ).lower()
        for token in args.query.lower().split():
            if token not in haystack:
                return False
    return True


def main() -> int:
    parser = argparse.ArgumentParser(
        description="List registered TransformsV2 transforms, range reductions, and algorithm header @brief tags."
    )
    parser.add_argument("-q", "--query", default="", help="Case-insensitive keyword search across names, types, and descriptions")
    parser.add_argument("--input", default="", help="Filter by substring of input type (e.g. Line2D, DigitalEventSeries)")
    parser.add_argument("--output", default="", help="Filter by substring of output type (e.g. float, TensorData)")
    parser.add_argument(
        "--kind",
        choices=("all", "element", "container", "reduction", "headers"),
        default="all",
        help="Subset of entries to list (default: all registered transforms & reductions)",
    )
    parser.add_argument("--include-headers", action="store_true", help="Also include algorithm .hpp @brief summaries when --kind=all")
    parser.add_argument("--json", action="store_true", help="Emit JSON array")
    args = parser.parse_args()

    items: list[dict[str, Any]] = []
    if args.kind != "headers":
        items.extend(scan_registrations(TRANSFORMS_V2_DIR))
    if args.kind == "headers" or args.include_headers:
        items.extend(scan_algorithm_headers(TRANSFORMS_V2_DIR))

    filtered = [e for e in items if _matches_filter(e, args)]

    if args.json:
        print(json.dumps(filtered, indent=2))
        return 0

    if not filtered:
        print("No matching transforms found.")
        return 0

    for e in filtered:
        if e["kind"] == "Header":
            print(f"[Header] {e['name']} ({e['file']})\n    @brief: {e['brief']}")
        else:
            cat = f" [{e['category']}]" if e.get("category") else ""
            desc = e.get("description") or "(no description)"
            print(
                f"[{e['kind']}]{cat} {e['name']}: {e['input']} -> {e['output']} "
                f"(params: {e['params']})\n    {desc}  ({e['file']}:{e['line']})"
            )
    print(f"\nTotal matched: {len(filtered)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
