#!/usr/bin/env bash
# @file run_heaptrack_for_regression.sh
# Run a command under heaptrack and capture summary output.
# Succeeds when heaptrack stats are present even if the child exits on Qt/GL teardown.

set -uo pipefail

if [[ $# -lt 2 ]]; then
    echo "Usage: $0 <summary_output.txt> <command> [args...]" >&2
    exit 2
fi

summary_file="$1"
shift

"$@" >"${summary_file}" 2>&1
exit_code=$?

if grep -q 'heaptrack stats:' "${summary_file}"; then
    exit 0
fi

exit "${exit_code}"
