// me_ring_bench: matching engine behind the lock-free SPSC ring, with and without it.
//
//   direct          one thread replays the stream straight into the engine (plain rdtsc per order)
//   ring_unthrottled feeder thread pushes as fast as it can; consumer thread pops + matches (throughput)
//   ring_rate       feeder releases orders on a fixed open-loop schedule (target msgs/s); latency is
//                   measured from the INTENDED send time to completion of matching, so any backlog
//                   (feeder stalled by a full ring, consumer behind) shows up in the tail
//                   (no coordinated omission); svc_* = pop -> done only.
//
// Producer and consumer are pinned to different vCPUs. lscpu reports 1 thread per core but the
// hypervisor's vCPU->host mapping is invisible from the guest, so whether the two vCPUs share an
// SMT sibling on the host is unknown. Cross-core latency uses rdtsc on both cores; the TSC offset
// between the vCPUs is estimated by a ping-pong test and reported (not subtracted).
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "me/bench/hdr_histogram.hpp"
#include "me/bench/timer.hpp"
#include "me/spsc_ring.hpp"
#include "scenarios.hpp"

using namespace me;
using namespace me::bench;

namespace {
struct Slot {
  Command cmd;
  std::uint64_t t_enq;  // intended send time (rdtsc ticks)
};
static_assert(sizeof(Slot) == 32);

struct Args {
  std::string scenario = "narrow", out;
  std::size_t orders = 3'000'000, warmup = 500'000, capacity = 4096;
  int runs = 5, producer_cpu = 4, consumer_cpu = 2;
  std::vector<double> rates = {1e6, 5e6, 10e6, 20e6};
  std::uint64_t seed = 1;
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

// Ping-pong estimate of the TSC offset between two vCPUs: returns {offset_ns (B - A), one_way_ns}.
struct TscSkew {
  double offset_ns = 0, one_way_ns = 0;
};
TscSkew estimate_skew(int cpu_a, int cpu_b, double ns_per_tick) {
  std::atomic<std::uint64_t> to_b{0}, to_a{0};
  std::atomic<int> stop{0};
  const int trials = 20000;
  std::int64_t min_ab = INT64_MAX, min_ba = INT64_MAX;
  std::thread tb([&] {
    pin_to_cpu(cpu_b);
    std::uint64_t last = 0;
    while (!stop.load(std::memory_order_acquire)) {
      const std::uint64_t v = to_b.load(std::memory_order_acquire);
      if (v != last) {
        last = v;
        const std::uint64_t t = tsc_now();
        to_a.store(t, std::memory_order_release);  // echo B's receive time
        // B's receive timestamp rides back to A; A measures round trip with its own clock.
      }
    }
  });
  pin_to_cpu(cpu_a);
  for (int i = 0; i < trials; ++i) {
    const std::uint64_t seq = tsc_now() | 1;
    to_a.store(0, std::memory_order_relaxed);
    const std::uint64_t t_send = tsc_now();
    to_b.store(t_send | 1, std::memory_order_release);
    std::uint64_t t_b;
    while ((t_b = to_a.load(std::memory_order_acquire)) == 0) {
    }
    const std::uint64_t t_recv = tsc_now();
    (void)seq;
    // t_b - t_send = offset + latency(A->B);  t_recv - t_b = latency(B->A) - offset
    min_ab = std::min<std::int64_t>(min_ab, static_cast<std::int64_t>(t_b - t_send));
    min_ba = std::min<std::int64_t>(min_ba, static_cast<std::int64_t>(t_recv - t_b));
  }
  stop.store(1, std::memory_order_release);
  tb.join();
  TscSkew s;
  s.offset_ns = static_cast<double>(min_ab - min_ba) / 2.0 * ns_per_tick;
  s.one_way_ns = static_cast<double>(min_ab + min_ba) / 2.0 * ns_per_tick;
  return s;
}

struct RunResult {
  double msgs_per_sec = 0;
  double lat_p50 = 0, lat_p99 = 0, lat_p999 = 0;
  double svc_p50 = 0, svc_p99 = 0, svc_p999 = 0;
  std::uint64_t steal = 0;
  std::size_t orders = 0;
};

HdrHistogram make_hist() { return HdrHistogram(100'000'000'000ull); }
double pv(const HdrHistogram& h, double p, double ns_per_tick) {
  return static_cast<double>(h.value_at_percentile(p)) * ns_per_tick;
}

// ------------------------------------------------------------ direct (no ring)
RunResult run_direct(const Stream& s, const Args& a, double ns_per_tick) {
  pin_to_cpu(a.consumer_cpu);
  OptimizedEngine eng(s.ecfg);
  CountingSink sink;
  for (std::size_t i = 0; i < a.warmup; ++i) eng.process(s.cmds[i], sink);
  const std::size_t timed = s.cmds.size() - a.warmup;
  std::vector<std::uint32_t> svc(timed, 0u);
  const CpuTimes c0 = read_cpu_times(a.consumer_cpu);
  const std::uint64_t t0 = tsc_now();
  for (std::size_t i = 0; i < timed; ++i) {
    const Command& c = s.cmds[a.warmup + i];
    const std::uint64_t a0 = tsc_now();
    eng.process(c, sink);
    const std::uint64_t a1 = tsc_now();
    svc[i] = static_cast<std::uint32_t>(a1 - a0);
  }
  const std::uint64_t t1 = tsc_now();
  const CpuTimes c1 = read_cpu_times(a.consumer_cpu);
  do_not_optimize(sink);
  HdrHistogram h = make_hist();
  for (auto v : svc) h.record(v);
  RunResult r;
  r.orders = timed;
  r.msgs_per_sec = static_cast<double>(timed) / (static_cast<double>(t1 - t0) * ns_per_tick * 1e-9);
  r.svc_p50 = r.lat_p50 = pv(h, 50, ns_per_tick);
  r.svc_p99 = r.lat_p99 = pv(h, 99, ns_per_tick);
  r.svc_p999 = r.lat_p999 = pv(h, 99.9, ns_per_tick);
  r.steal = c1.steal - c0.steal;
  return r;
}

// ------------------------------------------------------------ through the ring
// rate <= 0: unthrottled.
RunResult run_ring(const Stream& s, const Args& a, double ns_per_tick, double rate) {
  SpscRing<Slot> ring(a.capacity);
  OptimizedEngine eng(s.ecfg);
  CountingSink sink;
  const std::size_t n = s.cmds.size();
  const std::size_t timed = n - a.warmup;
  std::vector<std::uint32_t> total(timed, 0u), svc(timed, 0u);
  std::atomic<int> ready{0};
  std::atomic<std::uint64_t> t_start{0};
  std::uint64_t t_first_done = 0, t_last_done = 0;
  CpuTimes c0, c1;

  std::thread consumer([&] {
    pin_to_cpu(a.consumer_cpu);
    ready.fetch_add(1);
    Slot sl;
    for (std::size_t i = 0; i < n; ++i) {
      while (!ring.try_pop(sl)) {
        asm volatile("pause");
      }
      const std::uint64_t tp = tsc_now();
      eng.process(sl.cmd, sink);
      const std::uint64_t td = tsc_now();
      if (i >= a.warmup) {
        if (i == a.warmup) {
          t_first_done = td;
          c0 = read_cpu_times(a.consumer_cpu);
        }
        total[i - a.warmup] = static_cast<std::uint32_t>(td - sl.t_enq);
        svc[i - a.warmup] = static_cast<std::uint32_t>(td - tp);
        t_last_done = td;
      }
    }
    c1 = read_cpu_times(a.consumer_cpu);
  });
  std::thread producer([&] {
    pin_to_cpu(a.producer_cpu);
    ready.fetch_add(1);
    while (ready.load() < 2) {
    }
    const double ticks_per_sec = 1e9 / ns_per_tick;
    const double period = rate > 0 ? ticks_per_sec / rate : 0.0;
    const std::uint64_t base = tsc_now() + 200000;  // 0.2 ms head start
    for (std::size_t i = 0; i < n; ++i) {
      Slot sl;
      sl.cmd = s.cmds[i];
      if (rate > 0) {
        const std::uint64_t intended = base + static_cast<std::uint64_t>(period * static_cast<double>(i));
        while (tsc_now() < intended) asm volatile("pause");
        sl.t_enq = intended;
      } else {
        sl.t_enq = tsc_now();
      }
      while (!ring.try_push(sl)) asm volatile("pause");
    }
  });
  producer.join();
  consumer.join();
  do_not_optimize(sink);

  HdrHistogram ht = make_hist(), hs = make_hist();
  for (std::size_t i = 0; i < timed; ++i) {
    ht.record(total[i]);
    hs.record(svc[i]);
  }
  RunResult r;
  r.orders = timed;
  r.msgs_per_sec = static_cast<double>(timed - 1) / (static_cast<double>(t_last_done - t_first_done) * ns_per_tick * 1e-9);
  r.lat_p50 = pv(ht, 50, ns_per_tick);
  r.lat_p99 = pv(ht, 99, ns_per_tick);
  r.lat_p999 = pv(ht, 99.9, ns_per_tick);
  r.svc_p50 = pv(hs, 50, ns_per_tick);
  r.svc_p99 = pv(hs, 99, ns_per_tick);
  r.svc_p999 = pv(hs, 99.9, ns_per_tick);
  r.steal = c1.steal - c0.steal;
  return r;
}
}  // namespace

int main(int argc, char** argv) {
  Args a;
  for (int i = 1; i < argc; ++i) {
    auto is = [&](const char* n) { return std::strcmp(argv[i], n) == 0 && i + 1 < argc; };
    if (is("--scenario")) a.scenario = argv[++i];
    else if (is("--orders")) a.orders = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--warmup")) a.warmup = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--capacity")) a.capacity = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--runs")) a.runs = std::atoi(argv[++i]);
    else if (is("--producer-cpu")) a.producer_cpu = std::atoi(argv[++i]);
    else if (is("--consumer-cpu")) a.consumer_cpu = std::atoi(argv[++i]);
    else if (is("--out")) a.out = argv[++i];
    else if (is("--seed")) a.seed = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--rates")) {
      a.rates.clear();
      std::stringstream ss(argv[++i]);
      std::string tok;
      while (std::getline(ss, tok, ',')) a.rates.push_back(std::atof(tok.c_str()));
    } else {
      std::fprintf(stderr, "usage: me_ring_bench [--scenario S] [--orders N] [--warmup N] [--runs R] [--capacity C]\n"
                           "       [--producer-cpu P] [--consumer-cpu C] [--rates r1,r2,..] [--out file.csv]\n");
      return 2;
    }
  }
  pin_to_cpu(a.consumer_cpu);
  const double ns_per_tick = calibrate_ns_per_tick();
  const TscSkew skew = estimate_skew(a.producer_cpu, a.consumer_cpu, ns_per_tick);
  std::fprintf(stderr, "tsc %.3f GHz; cross-vCPU TSC offset estimate %.1f ns (one-way ping %.1f ns)\n", 1.0 / ns_per_tick, skew.offset_ns,
               skew.one_way_ns);

  Scenario sc;
  if (!make_scenario(a.scenario, a.seed, sc)) return 2;
  const Stream s = build_stream(sc, a.orders);

  std::ofstream csv;
  if (!a.out.empty()) {
    csv.open(a.out);
    csv << "scenario,mode,target_msgs_per_sec,run,orders,achieved_msgs_per_sec,lat_p50_ns,lat_p99_ns,lat_p99.9_ns,svc_p50_ns,svc_p99_ns,"
           "svc_p99.9_ns,ring_capacity,producer_cpu,consumer_cpu,steal_ticks,tsc_offset_ns,ping_one_way_ns\n";
  }
  auto emit = [&](const char* mode, double rate, int run, const RunResult& r) {
    const std::string row = fmt("%s,%s,%.0f,%d,%zu,%.0f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%zu,%d,%d,%llu,%.1f,%.1f", a.scenario.c_str(), mode, rate,
                                run, r.orders, r.msgs_per_sec, r.lat_p50, r.lat_p99, r.lat_p999, r.svc_p50, r.svc_p99, r.svc_p999,
                                std::strcmp(mode, "direct") == 0 ? std::size_t{0} : a.capacity, a.producer_cpu, a.consumer_cpu,
                                (unsigned long long)r.steal, skew.offset_ns, skew.one_way_ns);
    std::printf("%s\n", row.c_str());
    if (csv.is_open()) csv << row << "\n";
  };
  for (int run = 0; run < a.runs; ++run) emit("direct", 0, run, run_direct(s, a, ns_per_tick));
  for (int run = 0; run < a.runs; ++run) emit("ring_unthrottled", 0, run, run_ring(s, a, ns_per_tick, 0));
  for (double rate : a.rates)
    for (int run = 0; run < a.runs; ++run) emit("ring_rate", rate, run, run_ring(s, a, ns_per_tick, rate));
  return 0;
}
