#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build="$root/server-c/build-coverage"
case "${1:-}" in
    "")
        pattern='.'
        set -- "$build/evently-server" -object="$build/evently-tcp" \
            -object="$build/test-services" -object="$build/test-jsonl"
        ;;
    --unit-only)
        pattern='^(jsonl-envelope|services)$'
        set -- "$build/test-services" -object="$build/test-jsonl"
        ;;
    *) printf 'Usage: sh %s [--unit-only]\n' "$0" >&2; exit 2 ;;
esac

llvm() {
    command_name=$1
    shift
    if command -v "$command_name" >/dev/null 2>&1; then
        "$command_name" "$@"
    else
        xcrun "$command_name" "$@"
    fi
}

cmake -S "$root/server-c" -B "$build" -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Debug \
    '-DCMAKE_C_FLAGS=-fprofile-instr-generate -fcoverage-mapping'
cmake --build "$build"
run=$(mktemp -d "$build/run.XXXXXX")
LLVM_PROFILE_FILE="$run/%p-%m.profraw" ctest --test-dir "$build" --output-on-failure -R "$pattern"
llvm llvm-profdata merge -sparse "$run"/*.profraw -o "$run/coverage.profdata"

set -- "$@" -instr-profile="$run/coverage.profdata" -ignore-filename-regex='/tests/'
llvm llvm-cov report "$@"
llvm llvm-cov export -summary-only "$@" > "$run/summary.json"
printf 'Coverage artifacts: %s\n' "$run"
python3 - "$run/summary.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as report:
    totals = json.load(report)["data"][0]["totals"]
lines = totals["lines"]
print(f'Line coverage: {lines["covered"]}/{lines["count"]} ({lines["percent"]:.2f}%)')
if not lines["percent"] > 90:
    sys.exit("Line coverage must be strictly greater than 90%.")
PY
