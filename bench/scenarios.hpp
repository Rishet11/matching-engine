// Benchmark workloads: a pre-generated synthetic command stream plus the engine
// configuration sized for it.
//
//  narrow  price band of 20,000 ticks, order prices within a few hundred ticks of
//          a slowly random-walking mid, ~2k resting orders. Everything stays in L1/L2;
//          this is the friendliest case for array-indexed levels.
//  wide    price band of 1,000,000 ticks (64 MB of level slots), offsets x40, ~20k
//          resting orders spread over thousands of levels per side: working set
//          far beyond L2, so cache misses show up (array levels no longer look free).
//          The generator's controller turns cancels into limit orders whenever the book holds
//          fewer than target_live/8 orders, so target_live (and the rate of book-sweeping market
//          orders, which empty one side of the book) must be chosen so that the live book stays
//          above that threshold from the end of the warm-up on; otherwise the "mix" is a ramp-up
//          of mostly limit orders. (The first version used target_live=400000: the book never got
//          past ~54k orders, the timed stream was 74 % limit / 1 % cancel.) With the values below
//          the timed stream has the same 50/25/10/10/5 mix as narrow; scripts/make_report.py prints
//          the measured per-type shares next to the latency table.
#pragma once

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "me/engines.hpp"
#include "me/synthetic.hpp"

namespace me::bench {

struct Scenario {
  std::string name;
  GenConfig gen;
};

inline bool make_scenario(const std::string& name, std::uint64_t seed, Scenario& out) {
  out.name = name;
  out.gen = GenConfig{};
  out.gen.seed = seed;
  out.gen.p_invalid = 0.0;  // benchmarks run valid-flow only (stale cancels still occur: 3% of cancel/modify)
  if (name == "narrow") return true;
  if (name == "wide") {
    out.gen.min_price = 1;
    out.gen.max_price = 1'000'000;
    out.gen.mid_start = 500'000;
    out.gen.walk_margin = 50'000;
    out.gen.offset_mult = 40;
    out.gen.target_live = 40'000;
    out.gen.p_big_market = 0.00002;  // a sweep that empties one side of a ~20k-order book is rare, not every ~10k commands
    return true;
  }
  return false;
}

struct Stream {
  Scenario scenario;
  std::vector<Command> cmds;
  GenStats stats;
  EngineConfig ecfg;     // engine sizing for this stream
  double avg_live = 0;
};

inline Stream build_stream(const Scenario& sc, std::size_t n) {
  Stream s;
  s.scenario = sc;
  EngineConfig gen_cfg;
  gen_cfg.min_price = sc.gen.min_price;
  gen_cfg.max_price = sc.gen.max_price;
  gen_cfg.expected_orders = static_cast<std::size_t>(sc.gen.target_live) * 2 + 1024;
  OptimizedEngine driver(gen_cfg);  // drives the generator's live-order feedback
  s.cmds = generate_stream(sc.gen, n, driver, &s.stats);
  s.ecfg = gen_cfg;
  // Size pools/maps from the observed peak so no growth ever happens during timing.
  s.ecfg.expected_orders = static_cast<std::size_t>(static_cast<double>(s.stats.max_live) * 1.25) + 4096;
  s.avg_live = static_cast<double>(s.stats.sum_live) / static_cast<double>(std::max<std::uint64_t>(1, s.stats.commands));
  return s;
}

// Calls f(std::type_identity<Engine>{}) for the named variant; false if the name is unknown.
template <class F>
bool with_engine(const std::string& v, F&& f) {
  if (v == "ref") f(std::type_identity<ReferenceEngine>{});
  else if (v == "A") f(std::type_identity<VariantA>{});
  else if (v == "B") f(std::type_identity<VariantB>{});
  else if (v == "C") f(std::type_identity<VariantC>{});
  else if (v == "D") f(std::type_identity<VariantD>{});
  else if (v == "E") f(std::type_identity<VariantE>{});
  else return false;
  return true;
}

inline const std::vector<std::string>& all_variants() {
  static const std::vector<std::string> v = {"ref", "A", "B", "C", "D", "E"};
  return v;
}

inline const char* variant_description(const std::string& v) {
  if (v == "ref") return "naive reference (std::map + std::list + unordered_map, independent code)";
  if (v == "A") return "A: matcher on map levels + std::list + unordered_map";
  if (v == "B") return "B: + array levels (bitmap best-search)";
  if (v == "C") return "C: + intrusive list (new/delete nodes)";
  if (v == "D") return "D: + object pool";
  if (v == "E") return "E: + flat hash id map (final)";
  return "?";
}

}  // namespace me::bench
