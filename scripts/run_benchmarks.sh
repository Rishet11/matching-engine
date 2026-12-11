#!/usr/bin/env bash
# Runs every benchmark and writes CSV/JSON/PNG into results/.
#   scripts/run_benchmarks.sh            full run (~25 min on the reference VM; needs the ITCH day file for the ITCH stages)
#   QUICK=1 scripts/run_benchmarks.sh    small smoke run (synthetic stages only, few runs)
#   ONLY=hiccup,itch_ablation scripts/run_benchmarks.sh    run just some stages
#                                         (names: sys hiccup latency throughput alloc ring itch_full itch_ablation)
# env: BUILD=build  PY=python3  CPU=2 (matching vCPU)  PCPU=4 (feeder vCPU)  RUNS=7  ITCH_RUNS=7  HICCUP_S=30
#      GZ=data/12302019.NASDAQ_ITCH50.gz  RAW=<inflated file, default ${GZ%.gz}.raw>
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
BUILD=${BUILD:-$ROOT/build}
CPU=${CPU:-2}          # pinned core for the matching thread
PCPU=${PCPU:-4}        # pinned core for the feeder thread (ring benchmark)
PY=${PY:-python3}
GZ=${GZ:-$ROOT/data/12302019.NASDAQ_ITCH50.gz}
RAW=${RAW:-${GZ%.gz}.raw}
R="$ROOT/results"
mkdir -p "$R/itch"
ONLY=${ONLY:-}
want() { [ -z "$ONLY" ] || [[ ",$ONLY," == *",$1,"* ]]; }

if [ -n "${QUICK:-}" ]; then RUNS=${RUNS:-3}; N=1500000; W=300000; HICCUP_S=${HICCUP_S:-3}; ITCH_RUNS=${ITCH_RUNS:-1}
else RUNS=${RUNS:-7}; N=${N:-4000000}; W=${W:-500000}; HICCUP_S=${HICCUP_S:-30}; ITCH_RUNS=${ITCH_RUNS:-7}; fi

# Cross-vCPU interference check: this is a shared VM, so record the steal counter before/after.
STEAL0=$(awk '/^cpu /{print $9}' /proc/stat)

if want sys; then
  echo "== system / timer"
  "$PY" "$HERE/sysinfo.py" "$R/system.json" "$BUILD" > /dev/null
  taskset -c "$CPU" "$BUILD/bench/me_bench" info | tee "$R/timer.csv"
fi

if want hiccup; then
  echo "== vCPU hiccup probe: $HICCUP_S s on each pinned vCPU (how often is an idle vCPU simply not running?)"
  rm -f "$R/hiccups.csv"
  for c in "$CPU" "$PCPU"; do "$BUILD/bench/me_bench" hiccup --cpu "$c" --seconds "$HICCUP_S" --out "$R/hiccups.csv"; done
fi

if want latency; then
  echo "== latency (fenced timer): narrow + wide, all variants, $RUNS runs"
  rm -f "$R"/latency_runs*.csv "$R"/latency_plain_runs*.csv
  for sc in narrow wide; do
    "$BUILD/bench/me_bench" latency --scenario $sc --orders $N --warmup $W --runs "$RUNS" --cpu "$CPU" --out "$R/latency_runs.csv" > /dev/null
  done
  echo "== latency (plain rdtsc timer, narrow) for timer sensitivity"
  "$BUILD/bench/me_bench" latency --scenario narrow --orders $N --warmup $W --runs "$RUNS" --cpu "$CPU" --timer plain --out "$R/latency_plain_runs.csv" > /dev/null
fi

if want throughput; then
  echo "== throughput (untimed batches): narrow + wide"
  rm -f "$R/throughput_runs.csv"
  for sc in narrow wide; do
    "$BUILD/bench/me_bench" throughput --scenario $sc --orders $N --warmup $W --runs "$((RUNS + 2))" --cpu "$CPU" --out "$R/throughput_runs.csv" > /dev/null
  done
fi

if want alloc; then
  echo "== zero-allocation proof"
  rm -f "$R/alloc_proof.csv"
  : > "$R/alloc_proof.txt"
  for sc in narrow wide; do
    "$BUILD/bench/me_alloc_proof" --scenario $sc --orders $((N / 2 + W)) --warmup "$W" --out "$R/alloc_proof_$sc.csv" | tee -a "$R/alloc_proof.txt"
  done
  { head -1 "$R/alloc_proof_narrow.csv"; tail -n +2 -q "$R"/alloc_proof_narrow.csv "$R"/alloc_proof_wide.csv; } > "$R/alloc_proof.csv"
  rm -f "$R"/alloc_proof_narrow.csv "$R"/alloc_proof_wide.csv
fi

if want ring; then
  echo "== SPSC ring: direct vs ring (producer cpu $PCPU, consumer cpu $CPU)"
  rm -f "$R/ring_runs.csv"
  "$BUILD/bench/me_ring_bench" --scenario narrow --orders $((N * 3 / 4)) --warmup $W --runs "$RUNS" --producer-cpu "$PCPU" --consumer-cpu "$CPU" \
      --out "$R/ring_runs.csv" > /dev/null
fi

if [ -z "${QUICK:-}" ] && [ -f "$GZ" ]; then
  if want itch_full; then
    echo "== ITCH full-day replay (final engine E)"
    if [ -f "$RAW" ]; then
      "$BUILD/tools/itch_replay" --input "$RAW" --variant E --cpu "$CPU" --json "$R/itch/fullday_raw_E.json" | tee "$R/itch/fullday_raw_E.txt"
    fi
    "$BUILD/tools/itch_replay" --input "$GZ" --variant E --cpu "$CPU" --json "$R/itch/fullday_gz_E.json" | tee "$R/itch/fullday_gz_E.txt"
  fi
  if want itch_ablation; then
    echo "== ITCH ablation on the first 70M messages (to 10:30), variants A-E, $ITCH_RUNS runs each (round-robin order)"
    rm -f "$R"/itch/ablation_*
    SRC=$RAW; [ -f "$RAW" ] || SRC=$GZ
    for run in $(seq 1 "$ITCH_RUNS"); do
      for v in A B C D E; do
        "$BUILD/tools/itch_replay" --input "$SRC" --end-ts 10:30 --variant $v --cpu "$CPU" --json "$R/itch/ablation_${v}_run${run}.json" > /dev/null
      done
    done
  fi
fi

STEAL1=$(awk '/^cpu /{print $9}' /proc/stat)
if [ -z "$ONLY" ]; then STEALF="$R/steal.txt"; else STEALF="$R/steal_partial.txt"; fi
if [ -z "$ONLY" ]; then rm -f "$STEALF"; fi
echo "stages=${ONLY:-all} steal_ticks_all_cpus_during_run=$((STEAL1 - STEAL0))" | tee -a "$STEALF"
echo "== report"
"$PY" "$HERE/make_report.py"
