// Timing, pinning and measurement-hygiene helpers for the benchmarks.
//
// Timer: on x86 the TSC is read with `lfence; rdtsc; lfence` (start) and
// `rdtscp; lfence` (stop). The TSC is invariant on this CPU (constant_tsc +
// nonstop_tsc) so ticks are converted to ns with a calibrated factor (measured
// against CLOCK_MONOTONIC_RAW). The per-measurement overhead (back-to-back
// start/stop) is measured and REPORTED, never subtracted from percentiles.
#pragma once

#include <sched.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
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

}  // namespace me::bench
