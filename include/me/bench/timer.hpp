// Timing, pinning and measurement-hygiene helpers for the benchmarks.
//
// Timer: on x86 the TSC is read with `lfence; rdtsc; lfence` (start) and
// `rdtscp; lfence` (stop). The TSC is invariant on this CPU (constant_tsc +
// nonstop_tsc) so ticks are converted to ns with a calibrated factor (measured
// against CLOCK_MONOTONIC_RAW). The per-measurement overhead (back-to-back
// start/stop) is measured and REPORTED, never subtracted from percentiles.
#pragma once

#include <sched.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#if defined(__x86_64__)
#include <x86intrin.h>
#endif

namespace me::bench {

// ---- optimizer barriers (same idea as benchmark::DoNotOptimize / ClobberMemory) ----
template <class T>
inline void do_not_optimize(const T& v) {
  asm volatile("" : : "r,m"(v) : "memory");
}
inline void clobber_memory() { asm volatile("" : : : "memory"); }

// ---- clocks ----
inline double mono_raw_seconds() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
  return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

inline std::uint64_t tsc_begin() {
#if defined(__x86_64__)
  _mm_lfence();
  const std::uint64_t t = __rdtsc();
  _mm_lfence();
  return t;
#else
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
  return static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(ts.tv_nsec);
#endif
}
inline std::uint64_t tsc_end() {
#if defined(__x86_64__)
  unsigned aux;
  const std::uint64_t t = __rdtscp(&aux);
  _mm_lfence();
  return t;
#else
  return tsc_begin();
#endif
}
// Plain rdtsc without fences: used to timestamp hand-offs between threads.
inline std::uint64_t tsc_now() {
#if defined(__x86_64__)
  return __rdtsc();
#else
  return tsc_begin();
#endif
}

// Nanoseconds per TSC tick, measured over ~`ms` milliseconds (median of 5).
inline double calibrate_ns_per_tick(int ms = 40) {
#if defined(__x86_64__)
  std::vector<double> est;
  for (int i = 0; i < 5; ++i) {
    const double t0 = mono_raw_seconds();
    const std::uint64_t c0 = tsc_begin();
    while (mono_raw_seconds() - t0 < ms * 1e-3) {
    }
    const std::uint64_t c1 = tsc_end();
    const double t1 = mono_raw_seconds();
    est.push_back((t1 - t0) * 1e9 / static_cast<double>(c1 - c0));
  }
  std::sort(est.begin(), est.end());
  return est[est.size() / 2];
#else
  return 1.0;
#endif
}

// Back-to-back tsc_begin()/tsc_end() cost in ticks: median and p99 over `n` pairs.
struct TimerOverhead {
  double median_ticks = 0, p99_ticks = 0, median_ns = 0, p99_ns = 0;
  double plain_median_ns = 0;  // back-to-back unfenced rdtsc pair (the "plain" timer mode)
  double steady_clock_pair_ns = 0;  // cost of two std::chrono::steady_clock::now() calls, for comparison
};
inline TimerOverhead measure_timer_overhead(double ns_per_tick, int n = 200000) {
  std::vector<std::uint32_t> d(static_cast<std::size_t>(n));
  for (int i = 0; i < 1000; ++i) do_not_optimize(tsc_end() - tsc_begin());  // warm up
  for (int i = 0; i < n; ++i) {
    const std::uint64_t a = tsc_begin();
    const std::uint64_t b = tsc_end();
    d[static_cast<std::size_t>(i)] = static_cast<std::uint32_t>(b - a);
  }
  std::sort(d.begin(), d.end());
  TimerOverhead o;
  o.median_ticks = d[d.size() / 2];
  o.p99_ticks = d[d.size() * 99 / 100];
  o.median_ns = o.median_ticks * ns_per_tick;
  o.p99_ns = o.p99_ticks * ns_per_tick;
  for (int i = 0; i < n; ++i) {
    const std::uint64_t a = tsc_now();
    const std::uint64_t b = tsc_now();
    d[static_cast<std::size_t>(i)] = static_cast<std::uint32_t>(b - a);
  }
  std::sort(d.begin(), d.end());
  o.plain_median_ns = d[d.size() / 2] * ns_per_tick;
  const double t0 = mono_raw_seconds();
  const int reps = 200000;
  for (int i = 0; i < reps; ++i) {
    timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    clock_gettime(CLOCK_MONOTONIC, &b);
    do_not_optimize(a.tv_nsec + b.tv_nsec);
  }
  o.steady_clock_pair_ns = (mono_raw_seconds() - t0) * 1e9 / reps;
  return o;
}

// ---- pinning ----
inline bool pin_to_cpu(int cpu) {
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cpu, &set);
  return sched_setaffinity(0, sizeof(set), &set) == 0;
}
inline int current_cpu() { return sched_getcpu(); }

// ---- CPU time accounting from /proc/stat (USER_HZ ticks) ----
struct CpuTimes {
  std::uint64_t user = 0, nice = 0, system = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
  std::uint64_t busy() const { return user + nice + system + irq + softirq; }
  std::uint64_t total() const { return busy() + idle + iowait + steal; }
};
// cpu < 0 reads the aggregate "cpu" line.
inline CpuTimes read_cpu_times(int cpu) {
  std::ifstream f("/proc/stat");
  std::string line;
  const std::string want = cpu < 0 ? "cpu " : "cpu" + std::to_string(cpu) + " ";
  CpuTimes t;
  while (std::getline(f, line)) {
    if (line.compare(0, want.size(), want) == 0) {
      std::istringstream is(line.substr(want.size() - 1));
      is >> t.user >> t.nice >> t.system >> t.idle >> t.iowait >> t.irq >> t.softirq >> t.steal;
      break;
    }
  }
  return t;
}

// ---- how finely does the TSC tick on this machine? ----
// Two questions are kept apart, because back-to-back rdtsc reads cannot answer the second one on their own
// (consecutive reads are at least one rdtsc latency apart, whatever the counter's resolution is):
//  1. back-to-back reads: how far apart are consecutive unfenced reads (zero deltas? smallest delta? typical deltas?);
//  2. sweep: two reads separated by k = 0..199 empty loop iterations (0 to ~100 ns of work). If the counter
//     advances one tick at a time the deltas spread over every integer; if it advances in steps of q ticks, nearly
//     all deltas are exact multiples of q. `quantum` is the largest m <= 100 for which >= 90 % of the sweep's
//     deltas are exact multiples of m (1 means no stepping was found).
// All numbers are in ticks; ns = ticks * ns_per_tick.
struct TscGranularity {
  std::uint64_t samples = 0;
  double zero_delta_fraction = 0;       // consecutive reads that returned the same value
  std::uint64_t min_nonzero_delta = 0;  // smallest observed back-to-back delta
  std::uint64_t top_delta[4] = {0, 0, 0, 0};  // most common back-to-back deltas and how often they occurred
  std::uint64_t top_count[4] = {0, 0, 0, 0};
  std::uint64_t sweep_samples = 0;
  std::uint64_t sweep_distinct = 0;   // distinct delta values (< 4096 ticks) that make up >= 0.1 % of the sweep
  std::uint64_t quantum = 1;          // see above
  double quantum_share = 0;           // share of sweep deltas that are exact multiples of `quantum`
};
inline TscGranularity measure_tsc_granularity(int n = 2000000) {
  TscGranularity g;
  // 1. back-to-back
  {
    std::vector<std::uint32_t> counts(256, 0u);
    std::vector<std::uint64_t> raw(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) raw[static_cast<std::size_t>(i)] = tsc_now();
    std::uint64_t zeros = 0, min_nz = ~0ull;
    for (std::size_t i = 1; i < raw.size(); ++i) {
      const std::uint64_t d = raw[i] - raw[i - 1];
      if (d == 0) {
        ++zeros;
        continue;
      }
      min_nz = std::min(min_nz, d);
      if (d < counts.size()) ++counts[d];
    }
    g.samples = raw.size() - 1;
    g.zero_delta_fraction = static_cast<double>(zeros) / static_cast<double>(g.samples);
    g.min_nonzero_delta = min_nz == ~0ull ? 0 : min_nz;
    for (int k = 0; k < 4; ++k) {
      std::size_t best = 0;
      for (std::size_t d = 1; d < counts.size(); ++d)
        if (counts[d] > counts[best]) best = d;
      g.top_delta[k] = best;
      g.top_count[k] = counts[best];
      counts[best] = 0;
    }
  }
  // 2. sweep over 0..199 empty loop iterations between the two reads
  {
    std::vector<std::uint32_t> counts(4096, 0u);
    std::uint64_t used = 0;
    for (int i = 0; i < n; ++i) {
      const int spin = i % 200;
      const std::uint64_t t0 = tsc_now();
      for (int j = 0; j < spin; ++j) asm volatile("" ::: "memory");
      const std::uint64_t d = tsc_now() - t0;
      if (d > 0 && d < counts.size()) {
        ++counts[d];
        ++used;
      }
    }
    g.sweep_samples = used;
    for (std::size_t d = 1; d < counts.size(); ++d)
      if (static_cast<double>(counts[d]) >= 0.001 * static_cast<double>(used)) ++g.sweep_distinct;
    for (std::uint64_t m = 1; m <= 100; ++m) {
      std::uint64_t mult = 0;
      for (std::size_t d = m; d < counts.size(); d += m) mult += counts[d];
      const double share = used ? static_cast<double>(mult) / static_cast<double>(used) : 0.0;
      if (share >= 0.9) {
        g.quantum = m;
        g.quantum_share = share;
      }
    }
  }
  return g;
}

// Involuntary context switches of the calling thread so far (the scheduler took the CPU away from it).
// A pinned benchmark thread that is never preempted in the guest keeps this constant, so a delta over a
// run (or over one stall of the hiccup probe) separates "another runnable task was scheduled on this vCPU"
// from "the vCPU itself stopped running" (host preemption, interrupts), which leave it unchanged.
inline std::uint64_t read_nivcsw() {
  rusage ru{};
  getrusage(RUSAGE_THREAD, &ru);
  return static_cast<std::uint64_t>(ru.ru_nivcsw);
}

// ---- background load: 1-minute load average and what the OTHER vCPUs were doing during a run ----
inline double read_loadavg1() {
  std::ifstream f("/proc/loadavg");
  double v = -1;
  f >> v;
  return v;
}
struct OtherCpus {
  std::uint64_t busy = 0, total = 0;
};
// Sum of /proc/stat counters over every CPU except the (up to two) pinned ones. busy = user+nice+system+irq+softirq.
inline OtherCpus read_other_cpus(int pinned_a, int pinned_b = -1) {
  std::ifstream f("/proc/stat");
  std::string line;
  OtherCpus o;
  while (std::getline(f, line)) {
    if (line.compare(0, 3, "cpu") != 0 || line.size() < 4 || line[3] == ' ') continue;
    const int id = std::atoi(line.c_str() + 3);
    if (id == pinned_a || id == pinned_b) continue;
    std::istringstream is(line.substr(line.find(' ')));
    CpuTimes t;
    is >> t.user >> t.nice >> t.system >> t.idle >> t.iowait >> t.irq >> t.softirq >> t.steal;
    o.busy += t.busy();
    o.total += t.total();
  }
  return o;
}
// Percent of the other vCPUs' time that was busy between two snapshots (NaN if the window was shorter than a tick).
inline double other_busy_pct(const OtherCpus& a, const OtherCpus& b) {
  const std::uint64_t dt = b.total - a.total;
  if (dt == 0) return std::numeric_limits<double>::quiet_NaN();
  return 100.0 * static_cast<double>(b.busy - a.busy) / static_cast<double>(dt);
}

}  // namespace me::bench
