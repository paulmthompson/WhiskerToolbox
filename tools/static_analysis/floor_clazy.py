#!/usr/bin/env python3
"""Run the WhiskerToolbox Clazy passing-floor check on src/WhiskerToolbox/ production code.

Enforces Clazy level1 minus non-pod-global-static (51 Qt6 checks).
Exits 0 if 0 defects, 1 on invocation/analyzer failure, 2 if defects are found.
"""

from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
import re
import subprocess
import sys
import time

FLOOR_CHECKS = "level1,no-non-pod-global-static"
WARN_RE = re.compile(r"^(/[^:\n]+):(\d+):(\d+): warning: (.+?) \[-Wclazy-([^\]]+)\]$")


def git_changed_wt_cpps(repo_root: str, base_ref: str) -> set[str]:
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
        if (
            rel.startswith("src/WhiskerToolbox/")
            and rel.endswith((".cpp", ".cc", ".cxx"))
            and ".test." not in rel
        ):
            changed.add(os.path.normpath(os.path.join(repo_root, rel)))
    return changed


def run_one(build_dir: str, repo_root: str, filepath: str) -> tuple[str, int, str]:
    cmd = [
        "clazy-standalone",
        "-p", build_dir,
        f"--checks={FLOOR_CHECKS}",
        "--only-qt",
        f"--header-filter={repo_root}/src/WhiskerToolbox/",
        "--ignore-dirs=(_autogen|vcpkg_installed|/Qt/|/usr/)",
        filepath,
    ]
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return filepath, proc.returncode, proc.stdout


def main() -> int:
    repo_root = subprocess.check_output(
        ["git", "rev-parse", "--show-toplevel"], text=True
    ).strip()
    build_dir = os.environ.get("BUILD_DIR", os.path.join(repo_root, "out/build/Clang/Release"))
    if not os.path.isabs(build_dir):
        build_dir = os.path.join(repo_root, build_dir)
    cc_path = os.path.join(build_dir, "compile_commands.json")
    jobs = int(os.environ.get("JOBS", "4"))

    diff_mode = len(sys.argv) >= 2 and sys.argv[1] == "--diff"
    base_ref = sys.argv[2] if diff_mode and len(sys.argv) >= 3 else "HEAD"

    with open(cc_path) as f:
        cc = json.load(f)

    all_wt = sorted({
        os.path.normpath(e["file"])
        for e in cc
        if "/src/WhiskerToolbox/" in e["file"]
        and "_autogen" not in e["file"]
        and ".test." not in e["file"]
        and "cmake_pch" not in e["file"]
    })

    if diff_mode:
        changed = git_changed_wt_cpps(repo_root, base_ref)
        files = [f for f in all_wt if f in changed]
        if not files:
            print("No changed production C++ source files under src/WhiskerToolbox/.")
            return 0
        print(f"=== Running floor: clazy_diff ({len(files)} file(s), {FLOOR_CHECKS}) ===", flush=True)
    else:
        files = all_wt
        print(f"=== Running floor: clazy_full ({len(files)} file(s), {FLOOR_CHECKS}) ===", flush=True)

    t0 = time.time()
    failed_files: list[str] = []
    seen: set[tuple[str, int, int, str]] = set()
    defects: list[tuple[str, int, int, str, str]] = []

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        futs = {pool.submit(run_one, build_dir, repo_root, fp): fp for fp in files}
        done = 0
        for fut in as_completed(futs):
            fp, rc, out = fut.result()
            done += 1
            if rc != 0:
                failed_files.append(fp)
                print(f"[{done:3d}/{len(files)}] FAILED (rc={rc}): {os.path.relpath(fp, repo_root)}", flush=True)
            elif not diff_mode and (done % 50 == 0 or done == len(files)):
                print(f"[{done:3d}/{len(files)}] elapsed {time.time() - t0:.0f}s", flush=True)

            for line in out.splitlines():
                m = WARN_RE.match(line)
                if not m:
                    continue
                fpath, ln, col, msg, chk = (
                    os.path.normpath(m.group(1)),
                    int(m.group(2)),
                    int(m.group(3)),
                    m.group(4),
                    m.group(5),
                )
                if not fpath.startswith(os.path.join(repo_root, "src") + os.sep):
                    continue
                rel = os.path.relpath(fpath, repo_root)
                if "_autogen" in rel or ".test." in rel:
                    continue
                key = (rel, ln, col, chk)
                if key not in seen:
                    seen.add(key)
                    defects.append((rel, ln, col, chk, msg))

    defects.sort()
    elapsed = time.time() - t0

    if failed_files:
        print(f"Clazy analyzer failed on {len(failed_files)} file(s) in {elapsed:.1f}s.", file=sys.stderr)
        return 1

    if defects:
        for rel, ln, col, chk, msg in defects:
            print(f"[clazy-{chk}] {rel}:{ln}:{col}: {msg}")
        print(f"Found {len(defects)} defect(s) in {len(files)} file(s) ({elapsed:.1f}s).")
        return 2

    print(f"Found no defects in {len(files)} file(s) ({elapsed:.1f}s).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
