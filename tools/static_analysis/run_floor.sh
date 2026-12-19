#!/usr/bin/env bash
# Run WhiskerToolbox static analysis floor checks via CodeChecker.
#
# Usage (from repository root):
#   ./tools/static_analysis/run_floor.sh tidy [--diff [BASE_REF]]
#   ./tools/static_analysis/run_floor.sh clangsa [--diff [BASE_REF]]
#   ./tools/static_analysis/run_floor.sh cppcheck [--diff [BASE_REF]]
#   ./tools/static_analysis/run_floor.sh clazy [--diff [BASE_REF]]
#   ./tools/static_analysis/run_floor.sh warnings [--diff [BASE_REF]]
#   ./tools/static_analysis/run_floor.sh all [--diff [BASE_REF]]
#
# Environment overrides:
#   BUILD_DIR   Path to CMake build dir with compile_commands.json
#               (default: out/build/Clang/Release)
#   JOBS        Parallel analyzer workers (default: 4)
#   REPORT_ROOT Directory for temporary CodeChecker reports
#               (default: /tmp/whiskertoolbox_cc_floor)
#   CONDA_ENV   Conda env containing CodeChecker if not already on PATH
#               (default: codechecker)

set -euo pipefail

REPO_ROOT="$(git rev-parse --show-toplevel)"
cd "$REPO_ROOT"

BUILD_DIR="${BUILD_DIR:-out/build/Clang/Release}"
COMPILE_DB="${BUILD_DIR}/compile_commands.json"
JOBS="${JOBS:-4}"
REPORT_ROOT="${REPORT_ROOT:-/tmp/whiskertoolbox_cc_floor}"
CONDA_ENV="${CONDA_ENV:-codechecker}"

if [[ ! -f "$COMPILE_DB" ]]; then
    echo "Error: compilation database not found at $COMPILE_DB" >&2
    exit 1
fi

if command -v CodeChecker >/dev/null 2>&1; then
    CC_CMD=(CodeChecker)
elif command -v conda >/dev/null 2>&1; then
    CC_CMD=(conda run --no-capture-output -n "$CONDA_ENV" CodeChecker)
else
    echo "Error: CodeChecker not found on PATH and conda is unavailable." >&2
    exit 1
fi

collect_diff_file_args() {
    local base_ref="$1"
    mapfile -t CHANGED < <(
        {
            git diff --name-only --diff-filter=ACMRT "$base_ref"
            git ls-files --others --exclude-standard
        } | grep -E '^src/.*\.(cpp|cc|cxx|c)$' | grep -v '\.test\.' | sort -u || true
    )
    DIFF_FILE_ARGS=()
    if [[ ${#CHANGED[@]} -gt 0 ]]; then
        DIFF_FILE_ARGS=(--file)
        for f in "${CHANGED[@]}"; do
            DIFF_FILE_ARGS+=("*/${f}")
        done
    fi
}

run_config() {
    local name="$1"
    local config="$2"
    shift 2
    local out_dir="${REPORT_ROOT}/${name}"
    mkdir -p "$out_dir"

    echo "=== Running floor: ${name} (${config}) ==="
    "${CC_CMD[@]}" analyze "$COMPILE_DB" \
        --config "$config" \
        -j "$JOBS" \
        -o "$out_dir" \
        "$@"

    echo "=== Parsing results: ${name} ==="
    # CodeChecker parse returns 0 if no defects, 2 if defects found.
    "${CC_CMD[@]}" parse "$out_dir" --config "$config"
}

run_mode_for_config() {
    local name="$1"
    local config="$2"
    local diff_flag="${3:-}"
    local base_ref="${4:-HEAD}"

    if [[ "$diff_flag" == "--diff" ]]; then
        collect_diff_file_args "$base_ref"
        if [[ ${#DIFF_FILE_ARGS[@]} -eq 0 ]]; then
            echo "No changed production C++ source files under src/."
            return 0
        fi
        echo "Checking ${#CHANGED[@]} changed file(s) with ${name}..."
        rm -rf "${REPORT_ROOT}/${name}_diff"
        run_config "${name}_diff" "$config" "${DIFF_FILE_ARGS[@]}"
    else
        run_config "${name}_full" "$config"
    fi
}

MODE="${1:-help}"
DIFF_FLAG="${2:-}"
BASE_REF="${3:-HEAD}"

case "$MODE" in
    tidy)
        run_mode_for_config "tidy" "tools/static_analysis/floor_clang_tidy.json" "$DIFF_FLAG" "$BASE_REF"
        ;;
    clangsa)
        run_mode_for_config "clangsa" "tools/static_analysis/floor_clangsa.json" "$DIFF_FLAG" "$BASE_REF"
        ;;
    cppcheck)
        run_mode_for_config "cppcheck" "tools/static_analysis/floor_cppcheck.json" "$DIFF_FLAG" "$BASE_REF"
        ;;
    clazy)
        if ! command -v clazy-standalone >/dev/null 2>&1; then
            echo "Error: clazy-standalone not found on PATH." >&2
            exit 1
        fi
        if [[ "$DIFF_FLAG" == "--diff" ]]; then
            python3 tools/static_analysis/floor_clazy.py --diff "$BASE_REF"
        else
            python3 tools/static_analysis/floor_clazy.py
        fi
        ;;
    warnings)
        if [[ "$DIFF_FLAG" == "--diff" ]]; then
            python3 tools/static_analysis/warning_audit.py --build-dir "$BUILD_DIR" -j "$JOBS" --diff "$BASE_REF"
        else
            python3 tools/static_analysis/warning_audit.py --build-dir "$BUILD_DIR" -j "$JOBS"
        fi
        ;;
    all)
        run_mode_for_config "tidy" "tools/static_analysis/floor_clang_tidy.json" "$DIFF_FLAG" "$BASE_REF"
        run_mode_for_config "clangsa" "tools/static_analysis/floor_clangsa.json" "$DIFF_FLAG" "$BASE_REF"
        run_mode_for_config "cppcheck" "tools/static_analysis/floor_cppcheck.json" "$DIFF_FLAG" "$BASE_REF"
        if command -v clazy-standalone >/dev/null 2>&1; then
            if [[ "$DIFF_FLAG" == "--diff" ]]; then
                python3 tools/static_analysis/floor_clazy.py --diff "$BASE_REF"
            else
                python3 tools/static_analysis/floor_clazy.py
            fi
        else
            echo "Skipping clazy floor (clazy-standalone not installed)."
        fi
        ;;
    *)
        sed -n '2,18p' "$0"
        exit 1
        ;;
esac
