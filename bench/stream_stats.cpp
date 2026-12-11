// me_stream_stats: describes the synthetic benchmark streams themselves - how many orders rest in the book
// (at the end of the warm-up and over the timed window), over how many price levels, and what the operation
// mix of the *timed* part is. The benchmarks replay exactly these streams (same scenario, seed and generator),
// so this is the evidence for the workload descriptions in the README ("steady state", "50/25/10/10/5 mix").
//
//   me_stream_stats [--scenario narrow|wide|all] [--orders N] [--warmup W] [--out results/streams.csv]
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include "scenarios.hpp"

using namespace me;
using namespace me::bench;

namespace {
struct Row {
  std::string name;
  std::size_t orders, warmup;
  std::uint32_t target_live;
  double p_big;
  std::size_t live_at_warmup_end = 0, live_min = ~std::size_t{0}, live_max = 0;
  double live_avg = 0, bid_levels_avg = 0, ask_levels_avg = 0;
  double share[5] = {};  // limit, cancel, modify, market, ioc over the timed window
  std::size_t level_samples = 0;
};

Row measure(const std::string& name, std::size_t orders, std::size_t warmup) {
  Scenario sc;
  make_scenario(name, 1, sc);
  Row r{name, orders, warmup, sc.gen.target_live, sc.gen.p_big_market};
  EngineConfig cfg;
  cfg.min_price = sc.gen.min_price;
  cfg.max_price = sc.gen.max_price;
  cfg.expected_orders = static_cast<std::size_t>(sc.gen.target_live) * 2 + 1024;
  OptimizedEngine eng(cfg);
  SyntheticGenerator gen(sc.gen);
  RecordingSink sink;
  std::uint64_t by[5] = {};
  double sum_live = 0, sum_bid = 0, sum_ask = 0;
  auto sample_levels = [&] {
    std::size_t b = 0, a = 0;
    eng.for_each_level(Side::Buy, [&](Price, auto, auto) { ++b; });
    eng.for_each_level(Side::Sell, [&](Price, auto, auto) { ++a; });
    sum_bid += static_cast<double>(b);
    sum_ask += static_cast<double>(a);
    ++r.level_samples;
  };
  for (std::size_t i = 0; i < orders; ++i) {
    std::uint64_t before[5];
    std::copy(std::begin(gen.stats().by_op), std::end(gen.stats().by_op), before);
    const Command c = gen.next();
    sink.clear();
    eng.process(c, sink);
    gen.observe(sink.events);
    if (i + 1 == warmup) r.live_at_warmup_end = gen.live_count();
    if (i >= warmup) {
      for (int t = 0; t < 5; ++t) by[t] += gen.stats().by_op[t] - before[t];
      const std::size_t live = gen.live_count();
      sum_live += static_cast<double>(live);
      r.live_min = std::min(r.live_min, live);
      r.live_max = std::max(r.live_max, live);
      if ((i - warmup) % 100000 == 0) sample_levels();
    }
  }
  const double timed = static_cast<double>(orders - warmup), tot = static_cast<double>(by[0] + by[1] + by[2] + by[3] + by[4]);
  r.live_avg = sum_live / timed;
  r.bid_levels_avg = sum_bid / static_cast<double>(r.level_samples);
  r.ask_levels_avg = sum_ask / static_cast<double>(r.level_samples);
  for (int t = 0; t < 5; ++t) r.share[t] = static_cast<double>(by[t]) / tot;
  return r;
}
}  // namespace

int main(int argc, char** argv) {
  std::string scenario = "all", out;
  std::size_t orders = 4'000'000, warmup = 500'000;
  for (int i = 1; i < argc; ++i) {
    auto is = [&](const char* n) { return std::strcmp(argv[i], n) == 0 && i + 1 < argc; };
    if (is("--scenario")) scenario = argv[++i];
    else if (is("--orders")) orders = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--warmup")) warmup = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--out")) out = argv[++i];
    else {
      std::fprintf(stderr, "usage: me_stream_stats [--scenario narrow|wide|all] [--orders N] [--warmup W] [--out file.csv]\n");
      return 2;
    }
  }
  if (orders <= warmup) {
    std::fprintf(stderr, "--orders must exceed --warmup\n");
    return 2;
  }
  std::ofstream csv;
  if (!out.empty()) {
    csv.open(out);
    csv << "scenario,orders,warmup,target_live,p_big_market,live_at_warmup_end,live_avg_timed,live_min_timed,live_max_timed,"
           "bid_levels_avg,ask_levels_avg,share_limit,share_cancel,share_modify,share_market,share_ioc\n";
  }
  for (const char* name : {"narrow", "wide"}) {
    if (scenario != "all" && scenario != name) continue;
    const Row r = measure(name, orders, warmup);
    char line[512];
    std::snprintf(line, sizeof line, "%s,%zu,%zu,%u,%g,%zu,%.0f,%zu,%zu,%.0f,%.0f,%.4f,%.4f,%.4f,%.4f,%.4f", r.name.c_str(), r.orders, r.warmup,
                  r.target_live, r.p_big, r.live_at_warmup_end, r.live_avg, r.live_min, r.live_max, r.bid_levels_avg, r.ask_levels_avg, r.share[0],
                  r.share[1], r.share[2], r.share[3], r.share[4]);
    std::printf("%s\n", line);
    if (csv.is_open()) csv << line << "\n";
  }
  return 0;
}
