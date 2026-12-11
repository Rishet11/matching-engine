#!/usr/bin/env bash
# Cross-check the C++ ITCH book builder against the independent pure-Python implementation.
#
# Approach (see README "ITCH correctness"): an ITCH book depends on every earlier add, so the only
# always-valid slice of the day is a PREFIX. The script cuts the file at END_TS (default 10:30 ET: pre-open,
# the 09:30 open and the first hour of trading, ~70M messages) with itch_slice, run the Python
# parser over the slice, and run the C++ replay over the same prefix. Both dump, at every CKPT-th
# message and at the end, the top of book + order/share/level totals of EVERY stock with resting
# orders; the dumps and the per-message-type counts must be identical.
#
# FULL=1 skips the slice and cross-checks the WHOLE day (needs the inflated file RAW; the Python run then
# takes ~11 minutes). Outputs are then written with a "fullday_" prefix.
#
# env: BUILD (cmake build dir, default build), GZ (day file, default data/...gz), RAW, WORK (scratch dir), OUT (results dir), END_TS, CKPT, FULL, PY, LOCKFILE
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
BUILD=${BUILD:-$ROOT/build}
GZ=${GZ:-$ROOT/data/12302019.NASDAQ_ITCH50.gz}
RAW=${RAW:-${GZ%.gz}.raw}
WORK=${WORK:-${TMPDIR:-/tmp}/itchwork}
OUT=${OUT:-$ROOT/results/itch}
END_TS=${END_TS:-10:30}
CKPT=${CKPT:-$([ -n "${FULL:-}" ] && echo 20000000 || echo 5000000)}
PY=${PY:-python3}
# LOCKFILE=/tmp/vm-bench.lock makes every heavy command run as `flock $LOCKFILE <command>` (shared VM).
heavy() { if [ -n "${LOCKFILE:-}" ]; then flock "$LOCKFILE" "$@"; else "$@"; fi; }
mkdir -p "$WORK" "$OUT"

if [ -n "${FULL:-}" ]; then
  [ -f "$RAW" ] || { echo "FULL=1 needs the inflated file at $RAW (gzip -dc day.gz > day.raw)"; exit 2; }
  TAG=fullday_
  PYIN=$RAW
  echo "== 1. whole-day cross-check: no slicing"
  echo "== 2. C++ replay of the whole day (variant E)"
  heavy "$BUILD/tools/itch_replay" --input "$RAW" --checkpoint-every "$CKPT" \
      --snapshot "$WORK/cpp_snapshot.tsv" --counts "$WORK/cpp_counts.tsv" --json "$OUT/${TAG}cpp_replay.json" | tee "$OUT/${TAG}cpp_replay.txt"
else
  TAG=
  PYIN=$WORK/prefix.itch
  echo "== 1. cut prefix up to $END_TS"
  heavy "$BUILD/tools/itch_slice" --input "$GZ" --end-ts "$END_TS" --output "$WORK/prefix.itch" | tee "$OUT/slice.txt"
  SIZE=$(stat -c %s "$WORK/prefix.itch")
  if [ -f "$RAW" ]; then
    echo "== 1b. verify slice is byte-identical to the head of the independently inflated file (gzip -dc)"
    heavy cmp -n "$SIZE" "$WORK/prefix.itch" "$RAW" && echo "slice == first $SIZE bytes of raw file" | tee -a "$OUT/slice.txt"
  fi

  echo "== 2. C++ replay of the prefix (variant E)"
  heavy "$BUILD/tools/itch_replay" --input "$GZ" --end-ts "$END_TS" --checkpoint-every "$CKPT" \
      --snapshot "$WORK/cpp_snapshot.tsv" --counts "$WORK/cpp_counts.tsv" --json "$OUT/cpp_prefix_replay.json" | tee "$OUT/cpp_prefix_replay.txt"
fi

echo "== 3. independent Python parser over the same prefix (slow: minutes)"
START=$(date +%s)
heavy "$PY" -I "$HERE/itch_check.py" "$PYIN" --checkpoint-every "$CKPT" \
    --snapshot "$WORK/py_snapshot.tsv" --counts "$WORK/py_counts.tsv" 2>&1 | tee "$OUT/${TAG}python_run.txt"
echo "python_seconds=$(( $(date +%s) - START ))" | tee -a "$OUT/${TAG}python_run.txt"

echo "== 4. compare"
set +e
"$PY" -I "$HERE/itch_compare.py" "$WORK/cpp_snapshot.tsv" "$WORK/py_snapshot.tsv" "$WORK/cpp_counts.tsv" "$WORK/py_counts.tsv" \
    --json "$OUT/${TAG}itch_crosscheck.json" | tee "$OUT/${TAG}itch_crosscheck.txt"
RC=${PIPESTATUS[0]}
set -e
cp "$WORK/cpp_counts.tsv" "$OUT/${TAG}message_counts$([ -n "${FULL:-}" ] || echo _prefix).tsv"

# Small, human-readable extract: top of book of liquid symbols at every checkpoint (taken from the Python dump).
awk -F'\t' 'BEGIN{split("AAPL MSFT AMZN TSLA SPY QQQ NVDA FB AMD INTC NFLX BAC",w," "); for(i in w) want[w[i]]=1}
            ($2 in want){print}' "$WORK/py_snapshot.tsv" > "$OUT/${TAG}top_of_book_watchlist.tsv"
sed -i '1i idx\tsymbol\tbid_px\tbid_qty\task_px\task_qty\torders\tbid_shares\task_shares\tbid_levels\task_levels' "$OUT/${TAG}top_of_book_watchlist.tsv"
exit $RC
