#!/usr/bin/env bash
# Runs every benchmark and writes CSV/JSON/PNG into results/.
#   scripts/run_benchmarks.sh            full run (~60 min on the reference VM; needs the ITCH day file for the ITCH stages)
#   QUICK=1 scripts/run_benchmarks.sh    small smoke run (synthetic stages only, few runs)
#   ONLY=hiccup,itch_ablation scripts/run_benchmarks.sh    run just some stages
#                                         (names: sys hiccup latency throughput alloc ring itch_full itch_ablation)
# env: BUILD=build  PY=python3  CPU=2 (matching vCPU)  PCPU=4 (feeder vCPU)  RUNS=7  ITCH_RUNS=7  HICCUP_S=30
#      GZ=data/12302019.NASDAQ_ITCH50.gz  RAW=<inflated file, default ${GZ%.gz}.raw>
#      LOCKFILE=/tmp/vm-bench.lock   if set, every heavy command runs as `flock $LOCKFILE <command>` so only one
#                                    heavy job at a time runs on a shared VM
# Every timed stage also appends the load average, steal and busy jiffies to results/load_log.csv before and after,
# and the benchmark binaries record the other vCPUs' busy share during each individual run.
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
heavy() { if [ -n "${LOCKFILE:-}" ]; then flock "$LOCKFILE" "$@"; else "$@"; fi; }

if [ -n "${QUICK:-}" ]; then RUNS=${RUNS:-3}; N=1500000; W=300000; HICCUP_S=${HICCUP_S:-3}; ITCH_RUNS=${ITCH_RUNS:-1}
else RUNS=${RUNS:-7}; N=${N:-4000000}; W=${W:-500000}; HICCUP_S=${HICCUP_S:-30}; ITCH_RUNS=${ITCH_RUNS:-7}; fi

# ---- background-load log: one line per stage boundary ----
LOADLOG="$R/load_log.csv"
[ -z "$ONLY" ] && rm -f "$LOADLOG"
[ -s "$LOADLOG" ] || echo "utc,stage,phase,loadavg_1m,loadavg_5m,loadavg_15m,runnable_over_total,steal_ticks_all_cpus,busy_ticks_all_cpus,total_ticks_all_cpus" > "$LOADLOG"
snap() {  # snap <stage> <before|after>
  read -r l1 l5 l15 rt _ < /proc/loadavg
  awk -v utc="$(date -u +%FT%TZ)" -v st="$1" -v ph="$2" -v a="$l1" -v b="$l5" -v c="$l15" -v rt="$rt" \
      '/^cpu /{busy=$2+$3+$4+$7+$8; tot=busy+$5+$6+$9; printf "%s,%s,%s,%s,%s,%s,%s,%d,%d,%d\n", utc, st, ph, a, b, c, rt, $9, busy, tot}' /proc/stat >> "$LOADLOG"
}

STEAL0=$(awk '/^cpu /{print $9}' /proc/stat)

if want sys; then
  echo "== system / timer"
  "$PY" "$HERE/sysinfo.py" "$R/system.json" "$BUILD" > /dev/null
  snap timer before
  heavy taskset -c "$CPU" "$BUILD/bench/me_bench" info | tee "$R/timer.csv"
  snap timer after
fi

if want hiccup; then
  echo "== vCPU hiccup probe: $HICCUP_S s on each pinned vCPU (how often is an idle vCPU simply not running?)"
  rm -f "$R/hiccups.csv"
  snap hiccup before
  for c in "$CPU" "$PCPU"; do heavy "$BUILD/bench/me_bench" hiccup --cpu "$c" --seconds "$HICCUP_S" --out "$R/hiccups.csv"; done
  snap hiccup after
fi

if want latency; then
  echo "== latency (fenced timer): narrow + wide, all variants, $RUNS runs"
  rm -f "$R"/latency_runs*.csv "$R"/latency_plain_runs*.csv
  snap latency before
  for sc in narrow wide; do
    heavy "$BUILD/bench/me_bench" latency --scenario $sc --orders $N --warmup $W --runs "$RUNS" --cpu "$CPU" --out "$R/latency_runs.csv" > /dev/null
  done
  echo "== latency (plain rdtsc timer, narrow) for timer sensitivity"
  heavy "$BUILD/bench/me_bench" latency --scenario narrow --orders $N --warmup $W --runs "$RUNS" --cpu "$CPU" --timer plain --out "$R/latency_plain_runs.csv" > /dev/null
  snap latency after
fi

if want throughput; then
  echo "== throughput (untimed batches): narrow + wide"
  rm -f "$R/throughput_runs.csv"
  snap throughput before
  for sc in narrow wide; do
    heavy "$BUILD/bench/me_bench" throughput --scenario $sc --orders $N --warmup $W --runs "$((RUNS + 2))" --cpu "$CPU" --out "$R/throughput_runs.csv" > /dev/null
  done
  snap throughput after
fi

if want alloc; then
  echo "== zero-allocation proof"
  rm -f "$R/alloc_proof.csv"
  : > "$R/alloc_proof.txt"
  for sc in narrow wide; do
    heavy "$BUILD/bench/me_alloc_proof" --scenario $sc --orders $((N / 2 + W)) --warmup "$W" --out "$R/alloc_proof_$sc.csv" | tee -a "$R/alloc_proof.txt"
  done
  { head -1 "$R/alloc_proof_narrow.csv"; tail -n +2 -q "$R"/alloc_proof_narrow.csv "$R"/alloc_proof_wide.csv; } > "$R/alloc_proof.csv"
  rm -f "$R"/alloc_proof_narrow.csv "$R"/alloc_proof_wide.csv
fi

if want ring; then
  echo "== SPSC ring: direct vs ring (producer cpu $PCPU, consumer cpu $CPU)"
  rm -f "$R/ring_runs.csv"
  snap ring before
  heavy "$BUILD/bench/me_ring_bench" --scenario narrow --orders $((N * 3 / 4)) --warmup $W --runs "$RUNS" --producer-cpu "$PCPU" --consumer-cpu "$CPU" \
      --out "$R/ring_runs.csv" > /dev/null
  snap ring after
fi

if [ -z "${QUICK:-}" ] && [ -f "$GZ" ]; then
  if want itch_full; then
    echo "== ITCH full-day replay (final engine E, plus the parse-only pass P)"
    snap itch_full before
    if [ -f "$RAW" ]; then
      heavy "$BUILD/tools/itch_replay" --input "$RAW" --variant E --cpu "$CPU" --json "$R/itch/fullday_raw_E.json" | tee "$R/itch/fullday_raw_E.txt"
      heavy "$BUILD/tools/itch_replay" --input "$RAW" --variant P --cpu "$CPU" --json "$R/itch/fullday_raw_P.json" | tee "$R/itch/fullday_raw_P.txt"
    fi
    heavy "$BUILD/tools/itch_replay" --input "$GZ" --variant E --cpu "$CPU" --json "$R/itch/fullday_gz_E.json" | tee "$R/itch/fullday_gz_E.txt"
    snap itch_full after
  fi
  if want itch_ablation; then
    echo "== ITCH ablation on the first 70M messages (to 10:30): parse-only pass P and variants A-E, $ITCH_RUNS runs each (round-robin order)"
    rm -f "$R"/itch/ablation_*
    SRC=$RAW; [ -f "$RAW" ] || SRC=$GZ
    snap itch_ablation before
    for run in $(seq 1 "$ITCH_RUNS"); do
      for v in P A B C D E; do
        heavy "$BUILD/tools/itch_replay" --input "$SRC" --end-ts 10:30 --variant $v --cpu "$CPU" --json "$R/itch/ablation_${v}_run${run}.json" > /dev/null
      done
    done
    snap itch_ablation after
  fi
fi

STEAL1=$(awk '/^cpu /{print $9}' /proc/stat)
if [ -z "$ONLY" ]; then STEALF="$R/steal.txt"; else STEALF="$R/steal_partial.txt"; fi
if [ -z "$ONLY" ]; then rm -f "$STEALF"; fi
echo "stages=${ONLY:-all} steal_ticks_all_cpus_during_run=$((STEAL1 - STEAL0))" | tee -a "$STEALF"
echo "== report"
"$PY" "$HERE/make_report.py"
