// me_bench: latency / throughput benchmarks for the matching engines.
//
//   me_bench info                                     timer calibration + overhead
//   me_bench hiccup --cpu 2 --seconds 20 --out results/hiccups.csv    jHiccup-style probe: how often does this vCPU stall?
//   me_bench latency    --variant E --scenario narrow --orders 4000000 --warmup 500000 --runs 7 --cpu 2 --out results/latency_runs.csv
//   me_bench throughput --variant all --scenario narrow ...                                          --out results/throughput_runs.csv
//
// Methodology (see README): the command stream is generated up front (identical for every
// variant and run); each run builds a FRESH engine, replays `warmup` commands untimed, then
// times the rest. Latency mode brackets every process() call with fenced TSC reads into a
// pre-faulted sample array (histogram is built afterwards); throughput mode times the whole
// batch with no per-order timers. The thread is pinned to one CPU. Timer overhead is measured
// and reported but NOT subtracted. Latency is SERVICE TIME of a flat-out replay (no
// arrival-rate model), so it understates queueing delay (coordinated omission).
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "me/bench/hdr_histogram.hpp"
#include "me/bench/timer.hpp"
#include "scenarios.hpp"

using namespace me;
using namespace me::bench;

namespace {

struct Args {
  std::string mode;
  std::string variant = "all";
  std::string scenario = "narrow";
  std::size_t orders = 4'000'000;
  std::size_t warmup = 500'000;
  int runs = 7;
  int cpu = 2;
  std::uint64_t seed = 1;
  std::string out;
  double seconds = 20.0;         // hiccup probe duration
  std::string timer = "fenced";  // fenced: lfence;rdtsc;lfence .. rdtscp;lfence   plain: bare rdtsc pair
};

[[noreturn]] void usage() {
  std::fprintf(stderr,
               "usage: me_bench info\n"
               "       me_bench hiccup [--cpu K] [--seconds S] [--out file.csv]\n"
               "       me_bench latency|throughput [--variant ref|A|B|C|D|E|all] [--scenario narrow|wide] [--orders N]\n"
               "                                   [--warmup N] [--runs R] [--cpu K] [--seed S] [--timer fenced|plain] [--out file.csv]\n");
  std::exit(2);
}

Args parse(int argc, char** argv) {
  Args a;
  if (argc < 2) usage();
  a.mode = argv[1];
  for (int i = 2; i < argc; ++i) {
    auto is = [&](const char* n) { return std::strcmp(argv[i], n) == 0 && i + 1 < argc; };
    if (is("--variant")) a.variant = argv[++i];
    else if (is("--scenario")) a.scenario = argv[++i];
    else if (is("--orders")) a.orders = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--warmup")) a.warmup = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--runs")) a.runs = std::atoi(argv[++i]);
    else if (is("--cpu")) a.cpu = std::atoi(argv[++i]);
    else if (is("--seed")) a.seed = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--out")) a.out = argv[++i];
    else if (is("--timer")) a.timer = argv[++i];
    else if (is("--seconds")) a.seconds = std::atof(argv[++i]);
    else usage();
  }
  return a;
}

// Appends rows to a CSV (writes the header when the file is new/empty). Rows are also echoed to stdout.
class Csv {
 public:
  Csv(const std::string& path, const std::string& header) {
    if (!path.empty()) {
      std::ifstream probe(path);
      const bool fresh = !probe.good() || probe.peek() == std::ifstream::traits_type::eof();
      f_.open(path, std::ios::app);
      if (fresh) f_ << header << "\n";
    }
  }
  void row(const std::string& r) {
    if (f_.is_open()) f_ << r << "\n";
    std::printf("%s\n", r.c_str());
  }
 private:
  std::ofstream f_;
};

std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, f);
  std::vsnprintf(buf, sizeof buf, f, ap);
  va_end(ap);
  return buf;
}

void set_affinity(int cpu) {
  if (!pin_to_cpu(cpu)) std::fprintf(stderr, "warning: could not pin to cpu %d\n", cpu);
}

// ------------------------------------------------------------------ latency
template <class Engine>
void latency_runs(const std::string& variant, const Stream& s, const Args& a, double ns_per_tick, const TimerOverhead& oh,
                  Csv& csv, Csv& csv_types) {
  const std::size_t n = s.cmds.size();
  const std::size_t timed = n - a.warmup;
  std::vector<std::uint32_t> samples(timed);
  std::fill(samples.begin(), samples.end(), 0u);  // pre-fault the sample array
  for (int run = 0; run < a.runs; ++run) {
    set_affinity(a.cpu);
    Engine eng(s.ecfg);
    CountingSink sink;
    for (std::size_t i = 0; i < a.warmup; ++i) eng.process(s.cmds[i], sink);
    const CpuTimes c0 = read_cpu_times(a.cpu);
    const OtherCpus o0 = read_other_cpus(a.cpu);
    const double load1 = read_loadavg1();
    const std::uint64_t cs0 = read_nivcsw();
    const double w0 = mono_raw_seconds();
    if (a.timer == "plain") {
      for (std::size_t i = 0; i < timed; ++i) {
        const Command& c = s.cmds[a.warmup + i];
        const std::uint64_t t0 = tsc_now();
        eng.process(c, sink);
        const std::uint64_t t1 = tsc_now();
        samples[i] = static_cast<std::uint32_t>(t1 - t0);
      }
    } else {
      for (std::size_t i = 0; i < timed; ++i) {
        const Command& c = s.cmds[a.warmup + i];
        const std::uint64_t t0 = tsc_begin();
        eng.process(c, sink);
        const std::uint64_t t1 = tsc_end();
        samples[i] = static_cast<std::uint32_t>(t1 - t0);
      }
    }
    const double wall = mono_raw_seconds() - w0;
    const std::uint64_t ctxsw = read_nivcsw() - cs0;
    const CpuTimes c1 = read_cpu_times(a.cpu);
    const double foreign = other_busy_pct(o0, read_other_cpus(a.cpu));
    do_not_optimize(sink);
    const int cpu_end = current_cpu();

    // Build the histograms afterwards (all samples, and per command type).
    HdrHistogram all(10'000'000'000ull);
    HdrHistogram by_type[5] = {HdrHistogram(10'000'000'000ull), HdrHistogram(10'000'000'000ull), HdrHistogram(10'000'000'000ull),
                               HdrHistogram(10'000'000'000ull), HdrHistogram(10'000'000'000ull)};
    for (std::size_t i = 0; i < timed; ++i) {
      all.record(samples[i]);
      by_type[static_cast<int>(s.cmds[a.warmup + i].type)].record(samples[i]);
    }
    // Cross-check histogram against exact quantiles of the raw samples.
    std::vector<std::uint32_t> sorted(samples);
    std::sort(sorted.begin(), sorted.end());
    auto exact = [&](double p) {
      const std::size_t rank = std::max<std::size_t>(1, static_cast<std::size_t>(p / 100.0 * double(sorted.size()) + 0.5));
      return static_cast<double>(sorted[rank - 1]);
    };
    double worst_rel = 0;
    for (double p : {50.0, 90.0, 99.0, 99.9, 99.99}) {
      const double e = exact(p), h = static_cast<double>(all.value_at_percentile(p));
      if (e > 0) worst_rel = std::max(worst_rel, std::abs(h - e) / e);
    }
    auto ns = [&](double ticks) { return ticks * ns_per_tick; };
    auto pct = [&](const HdrHistogram& h, double p) { return ns(static_cast<double>(h.value_at_percentile(p))); };

    const double oh_med = a.timer == "plain" ? oh.plain_median_ns : oh.median_ns;
    csv.row(fmt("%s,%s,%s,%d,%zu,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.4f,%.6f,%llu,%d,%d,%.6f,%.2f,%.2f,%llu", s.scenario.name.c_str(), variant.c_str(),
                a.timer.c_str(), run, timed, pct(all, 50), pct(all, 90), pct(all, 99), pct(all, 99.9), pct(all, 99.99),
                ns(static_cast<double>(all.max())), ns(all.mean()), oh_med, worst_rel * 100.0, ns_per_tick,
                static_cast<unsigned long long>(c1.steal - c0.steal), a.cpu, cpu_end, wall, load1, foreign, static_cast<unsigned long long>(ctxsw)));
    static const char* tn[5] = {"limit", "market", "ioc", "cancel", "modify"};
    for (int t = 0; t < 5; ++t) {
      if (by_type[t].count() == 0) continue;
      csv_types.row(fmt("%s,%s,%s,%d,%s,%llu,%.1f,%.1f,%.1f", s.scenario.name.c_str(), variant.c_str(), a.timer.c_str(), run, tn[t],
                        static_cast<unsigned long long>(by_type[t].count()), pct(by_type[t], 50), pct(by_type[t], 99),
                        pct(by_type[t], 99.9)));
    }
  }
}

// ---------------------------------------------------------------- throughput
template <class Engine>
void throughput_runs(const std::string& variant, const Stream& s, const Args& a, Csv& csv) {
  const std::size_t n = s.cmds.size();
  const std::size_t timed = n - a.warmup;
  for (int run = 0; run < a.runs; ++run) {
    set_affinity(a.cpu);
    Engine eng(s.ecfg);
    CountingSink sink;
    for (std::size_t i = 0; i < a.warmup; ++i) eng.process(s.cmds[i], sink);
    const CpuTimes c0 = read_cpu_times(a.cpu);
    const OtherCpus o0 = read_other_cpus(a.cpu);
    const double load1 = read_loadavg1();
    const std::uint64_t cs0 = read_nivcsw();
    const double t0 = mono_raw_seconds();
    for (std::size_t i = a.warmup; i < n; ++i) eng.process(s.cmds[i], sink);
    const double t1 = mono_raw_seconds();
    const std::uint64_t ctxsw = read_nivcsw() - cs0;
    const CpuTimes c1 = read_cpu_times(a.cpu);
    const double foreign = other_busy_pct(o0, read_other_cpus(a.cpu));
    do_not_optimize(sink);
    const double secs = t1 - t0;
    csv.row(fmt("%s,%s,%d,%zu,%.6f,%.0f,%.1f,%llu,%llu,%d,%.2f,%.2f,%llu", s.scenario.name.c_str(), variant.c_str(), run, timed, secs,
                static_cast<double>(timed) / secs, secs * 1e9 / static_cast<double>(timed), (unsigned long long)sink.events,
                (unsigned long long)(c1.steal - c0.steal), a.cpu, load1, foreign, static_cast<unsigned long long>(ctxsw)));
  }
}

// ------------------------------------------------------------------ hiccup probe
// Spins on the (unfenced) TSC on one pinned vCPU and records every gap between consecutive reads that
// is >= 20 us. Nothing else runs in the loop, so a large gap means this thread was not executing
// (preempted by another task in the guest, hypervisor preemption, interrupts) - exactly the stalls that show
// up as multi-millisecond tails in open-loop latency tests on a shared VM. After every gap the thread's
// involuntary-context-switch counter is read: if it moved, the guest scheduler ran something else on this
// vCPU (in-guest contention); if it did not, the vCPU itself (or an interrupt) took the time.
void run_hiccup(const Args& a, double ns_per_tick) {
  const double ticks_per_us = 1000.0 / ns_per_tick;
  const std::uint64_t thr = static_cast<std::uint64_t>(20.0 * ticks_per_us);
  struct Gap {
    double at_s, us;
    bool ctxsw;
  };
  std::vector<Gap> gaps;
  gaps.reserve(1 << 20);
  const OtherCpus o0 = read_other_cpus(a.cpu);
  const double load1 = read_loadavg1();
  const std::uint64_t cs_start = read_nivcsw();
  std::uint64_t cs_last = cs_start;
  const std::uint64_t start = tsc_now();
  const std::uint64_t end = start + static_cast<std::uint64_t>(a.seconds * 1e9 / ns_per_tick);
  std::uint64_t prev = start, now = start;
  while (now < end) {
    now = tsc_now();
    if (now - prev >= thr && gaps.size() < gaps.capacity()) {
      const std::uint64_t cs = read_nivcsw();  // one syscall per stall, outside the measured gap
      gaps.push_back({static_cast<double>(prev - start) * ns_per_tick * 1e-9, static_cast<double>(now - prev) / ticks_per_us, cs != cs_last});
      cs_last = cs;
      now = tsc_now();
    }
    prev = now;
  }
  const double secs = static_cast<double>(now - start) * ns_per_tick * 1e-9;
  std::size_t ge20 = gaps.size(), ge100 = 0, ge1k = 0, ge5k = 0, cs20 = 0, cs1k = 0;
  double max_us = 0, lost_us = 0, lost_cs_us = 0;
  for (const auto& g : gaps) {
    ge100 += g.us >= 100.0;
    ge1k += g.us >= 1000.0;
    ge5k += g.us >= 5000.0;
    cs20 += g.ctxsw;
    cs1k += g.ctxsw && g.us >= 1000.0;
    if (g.ctxsw) lost_cs_us += g.us;
    max_us = std::max(max_us, g.us);
    lost_us += g.us;
  }
  const double foreign = other_busy_pct(o0, read_other_cpus(a.cpu));
  const std::uint64_t cs_total = read_nivcsw() - cs_start;
  Csv csv(a.out,
          "cpu,seconds,gaps_ge_20us,gaps_ge_100us,gaps_ge_1ms,gaps_ge_5ms,max_gap_us,lost_ms,lost_fraction,loadavg1,other_cpu_busy_pct,"
          "nivcsw,gaps_ge_20us_with_ctxsw,gaps_ge_1ms_with_ctxsw,lost_ms_with_ctxsw");
  csv.row(fmt("%d,%.2f,%zu,%zu,%zu,%zu,%.1f,%.3f,%.6f,%.2f,%.2f,%llu,%zu,%zu,%.3f", a.cpu, secs, ge20, ge100, ge1k, ge5k, max_us,
              lost_us / 1000.0, lost_us * 1e-6 / secs, load1, foreign, static_cast<unsigned long long>(cs_total), cs20, cs1k,
              lost_cs_us / 1000.0));
}

}  // namespace

int main(int argc, char** argv) {
  const Args a = parse(argc, argv);
  set_affinity(a.cpu);
  const double ns_per_tick = calibrate_ns_per_tick();
  const TimerOverhead oh = measure_timer_overhead(ns_per_tick);

  if (a.mode == "info") {
    std::printf(
        "tsc_ghz,%.4f\nns_per_tick,%.6f\ntimer_overhead_fenced_median_ns,%.2f\ntimer_overhead_fenced_p99_ns,%.2f\n"
        "timer_overhead_plain_rdtsc_median_ns,%.2f\nclock_gettime_pair_ns,%.2f\n",
        1.0 / ns_per_tick, ns_per_tick, oh.median_ns, oh.p99_ns, oh.plain_median_ns, oh.steady_clock_pair_ns);
    const TscGranularity g = measure_tsc_granularity();
    std::printf(
        "tsc_backtoback_samples,%llu\ntsc_zero_delta_fraction,%.4f\ntsc_min_nonzero_delta_ticks,%llu\n"
        "tsc_sweep_samples,%llu\ntsc_sweep_distinct_delta_values,%llu\ntsc_quantum_ticks,%llu\ntsc_quantum_share,%.4f\n"
        "tsc_quantum_ns,%.3f\n",
        (unsigned long long)g.samples, g.zero_delta_fraction, (unsigned long long)g.min_nonzero_delta, (unsigned long long)g.sweep_samples,
        (unsigned long long)g.sweep_distinct, (unsigned long long)g.quantum, g.quantum_share, static_cast<double>(g.quantum) * ns_per_tick);
    for (int k = 0; k < 4; ++k)
      std::printf("tsc_common_delta_%d_ticks,%llu\ntsc_common_delta_%d_count,%llu\n", k + 1, (unsigned long long)g.top_delta[k], k + 1,
                  (unsigned long long)g.top_count[k]);
    return 0;
  }
  if (a.mode == "hiccup") {
    run_hiccup(a, ns_per_tick);
    return 0;
  }
  if (a.mode != "latency" && a.mode != "throughput") usage();
  if (a.orders <= a.warmup) {
    std::fprintf(stderr, "--orders must exceed --warmup\n");
    return 2;
  }

  Scenario sc;
  if (!make_scenario(a.scenario, a.seed, sc)) {
    std::fprintf(stderr, "unknown scenario %s\n", a.scenario.c_str());
    return 2;
  }
  std::fprintf(stderr, "generating %zu-command '%s' stream (seed %llu)...\n", a.orders, a.scenario.c_str(), (unsigned long long)a.seed);
  const Stream s = build_stream(sc, a.orders);
  std::fprintf(stderr, "stream: max_live=%zu avg_live=%.0f stale=%llu  tsc=%.3f GHz  timer overhead median %.1f ns (p99 %.1f ns)\n",
               s.stats.max_live, s.avg_live, (unsigned long long)s.stats.stale_injected, 1.0 / ns_per_tick, oh.median_ns, oh.p99_ns);

  std::vector<std::string> variants;
  if (a.variant == "all") variants = all_variants();
  else variants = {a.variant};

  if (a.mode == "latency") {
    Csv csv(a.out,
            "scenario,variant,timer,run,orders_timed,p50_ns,p90_ns,p99_ns,p99.9_ns,p99.99_ns,max_ns,mean_ns,timer_overhead_median_ns,"
            "hist_vs_exact_max_err_pct,ns_per_tick,steal_ticks,cpu_requested,cpu_end,wall_s,loadavg1,other_cpu_busy_pct,nivcsw");
    std::string types_path;
    if (!a.out.empty()) {
      types_path = a.out;
      const auto dot = types_path.rfind(".csv");
      types_path = dot == std::string::npos ? types_path + "_by_type" : types_path.substr(0, dot) + "_by_type.csv";
    }
    Csv csv_types(types_path, "scenario,variant,timer,run,op,count,p50_ns,p99_ns,p99.9_ns");
    for (const auto& v : variants)
      if (!with_engine(v, [&](auto tag) { latency_runs<typename decltype(tag)::type>(v, s, a, ns_per_tick, oh, csv, csv_types); })) usage();
  } else {
    Csv csv(a.out, "scenario,variant,run,orders_timed,seconds,orders_per_sec,ns_per_order,events,steal_ticks,cpu,loadavg1,other_cpu_busy_pct,nivcsw");
    for (const auto& v : variants)
      if (!with_engine(v, [&](auto tag) { throughput_runs<typename decltype(tag)::type>(v, s, a, csv); })) usage();
  }
  return 0;
}
