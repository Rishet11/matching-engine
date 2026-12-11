#!/usr/bin/env bash
# Long-running correctness evidence, recorded under results/:
#   results/differential_10M.txt   10M-command differential runs (4 profiles; all variants vs the reference)
#   results/tests_summary.txt      ctest on the Release build (unit + 10M differential label)
#   results/tests_asan.txt         unit tests under Debug + AddressSanitizer + UBSan
#   results/tests_tsan.txt         SPSC ring unit + stress tests under ThreadSanitizer
#   results/mutation_check.txt     injected-bug check: every mutant must be killed
#
# usage: scripts/run_long_checks.sh [stage ...]    stages: diff ctest asan tsan mutation (default: all)
# env:   BUILD=build (Release, built with -DME_LONG_TESTS=ON)  BUILD_ASAN=build-asan  BUILD_TSAN=build-tsan  LOCKFILE=/tmp/vm-bench.lock (optional)
#        N=10000000  ASAN_ORDERS=300000
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
R="$ROOT/results"
BUILD=${BUILD:-$ROOT/build}
BUILD_ASAN=${BUILD_ASAN:-$ROOT/build-asan}
BUILD_TSAN=${BUILD_TSAN:-$ROOT/build-tsan}
N=${N:-10000000}
ASAN_ORDERS=${ASAN_ORDERS:-300000}
PY=${PY:-python3}
heavy() { if [ -n "${LOCKFILE:-}" ]; then flock "$LOCKFILE" "$@"; else "$@"; fi; }
mkdir -p "$R"
stages=("$@")
[ ${#stages[@]} -eq 0 ] && stages=(diff ctest asan tsan mutation)
want() { local s; for s in "${stages[@]}"; do [ "$s" = "$1" ] && return 0; done; return 1; }
header() { echo "# $1"; echo "# date_utc=$(date -u +%FT%TZ) commit=$(git -C "$ROOT" rev-parse --short HEAD) compiler=$(g++ --version | head -1)"; }

if want diff; then
  {
    header "10M-command differential runs: reference vs variants A-E (+ banded-tiny); shadow-model invariants on every command"
    for profile in default tiny invalid modify; do
      heavy "$BUILD/tests/me_difftest" --orders "$N" --seed 1 --profile "$profile" --progress $((N / 5))
    done
    heavy "$BUILD/tests/me_difftest" --orders "$N" --seed 2 --profile default
  } 2>&1 | tee "$R/differential_10M.txt"
fi

if want ctest; then
  {
    header "ctest, Release build (-O3 -march=native), unit label plus the opt-in 10M differential label"
    heavy ctest --test-dir "$BUILD" --output-on-failure -L unit 2>&1 | tail -n 8
    heavy ctest --test-dir "$BUILD" --output-on-failure -L long 2>&1 | tail -n 8
  } | tee "$R/tests_summary.txt"
fi

if want asan; then
  [ -d "$BUILD_ASAN" ] || cmake -S "$ROOT" -B "$BUILD_ASAN" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DME_SANITIZE=ON
  heavy cmake --build "$BUILD_ASAN"
  {
    header "unit tests under Debug + AddressSanitizer + UndefinedBehaviorSanitizer (differential unit tests at ME_DIFF_ORDERS=$ASAN_ORDERS commands per profile)"
    heavy env ME_DIFF_ORDERS="$ASAN_ORDERS" ctest --test-dir "$BUILD_ASAN" --output-on-failure -L unit 2>&1 | tail -n 8
    echo "# standalone differential runs under ASan/UBSan (1M commands each)"
    heavy "$BUILD_ASAN/tests/me_difftest" --orders 1000000 --seed 3 --profile default
    heavy "$BUILD_ASAN/tests/me_difftest" --orders 1000000 --seed 3 --profile tiny
  } | tee "$R/tests_asan.txt"
fi

if want tsan; then
  [ -d "$BUILD_TSAN" ] || cmake -S "$ROOT" -B "$BUILD_TSAN" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DME_TSAN=ON -DME_BUILD_BENCH=OFF
  heavy cmake --build "$BUILD_TSAN" --target me_tests
  {
    header "SPSC ring tests under ThreadSanitizer"
    heavy "$BUILD_TSAN/tests/me_tests" --gtest_filter='SpscRing*' 2>&1 | grep -E "^\[ +(OK|FAILED|PASSED) +\]|WARNING: ThreadSanitizer|tests ran"
  } | tee "$R/tests_tsan.txt"
fi

if want mutation; then
  {
    header "mutation check: each injected bug must make the differential run fail"
    heavy "$PY" "$HERE/mutation_check.py" --orders 200000
  } 2>&1 | tee "$R/mutation_check.txt"
fi
