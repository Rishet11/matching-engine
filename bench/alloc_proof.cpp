// me_alloc_proof: counts heap allocations on the matching hot path with a
// replaced global operator new/delete (alloc_counter.cpp).
//
// For each variant: build the engine and the stream (allocation allowed), replay
// a warm-up untimed, then snapshot the allocation counter, replay the rest and
// compare. The final engine (variant E) MUST show exactly zero allocations and
// zero pool/hash-map growth events: otherwise this program prints FAIL and
// exits non-zero. Other variants are reported for the ablation (allocs/order).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include "alloc_counter.hpp"
#include "me/bench/timer.hpp"
#include "scenarios.hpp"

using namespace me;
using namespace me::bench;

namespace {
struct Result {
  std::uint64_t allocs, bytes, frees;
  std::size_t growth;
  std::size_t timed;
};

template <class Engine>
Result measure(const Stream& s, std::size_t warmup) {
  Engine eng(s.ecfg);
  CountingSink sink;
  for (std::size_t i = 0; i < warmup; ++i) eng.process(s.cmds[i], sink);
  const std::uint64_t a0 = alloc_count(), b0 = alloc_bytes(), f0 = free_count();
  for (std::size_t i = warmup; i < s.cmds.size(); ++i) eng.process(s.cmds[i], sink);
  const std::uint64_t a1 = alloc_count(), b1 = alloc_bytes(), f1 = free_count();
  do_not_optimize(sink);
  std::size_t growth = 0;
  if constexpr (requires { eng.growth_events(); }) growth = eng.growth_events();
  return {a1 - a0, b1 - b0, f1 - f0, growth, s.cmds.size() - warmup};
}
}  // namespace

int main(int argc, char** argv) {
  std::string scenario = "narrow", out;
  std::size_t orders = 2'000'000, warmup = 500'000;
  for (int i = 1; i < argc; ++i) {
    auto is = [&](const char* n) { return std::strcmp(argv[i], n) == 0 && i + 1 < argc; };
    if (is("--scenario")) scenario = argv[++i];
    else if (is("--orders")) orders = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--warmup")) warmup = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--out")) out = argv[++i];
    else {
      std::fprintf(stderr, "usage: me_alloc_proof [--scenario narrow|wide] [--orders N] [--warmup N] [--out file.csv]\n");
      return 2;
    }
  }
  Scenario sc;
  if (!make_scenario(scenario, 1, sc)) return 2;
  const Stream s = build_stream(sc, orders);

  std::ofstream csv;
  if (!out.empty()) {
    csv.open(out);
    csv << "scenario,variant,orders_timed,allocations,bytes,frees,allocs_per_order,growth_events\n";
  }
  std::printf("%-9s %-8s %12s %14s %12s %10s\n", "scenario", "variant", "allocations", "bytes", "allocs/order", "growth");
  bool e_ok = true;
  for (const auto& v : all_variants()) {
    Result r{};
    with_engine(v, [&](auto tag) { r = measure<typename decltype(tag)::type>(s, warmup); });
    const double per = static_cast<double>(r.allocs) / static_cast<double>(r.timed);
    std::printf("%-9s %-8s %12llu %14llu %12.3f %10zu\n", scenario.c_str(), v.c_str(), (unsigned long long)r.allocs,
                (unsigned long long)r.bytes, per, r.growth);
    if (csv.is_open())
      csv << scenario << ',' << v << ',' << r.timed << ',' << r.allocs << ',' << r.bytes << ',' << r.frees << ',' << per << ',' << r.growth << '\n';
    if (v == "E" && (r.allocs != 0 || r.growth != 0)) e_ok = false;
  }
  if (!e_ok) {
    std::printf("FAIL: final engine (variant E) allocated on the hot path!\n");
    return 1;
  }
  std::printf("PASS: variant E performed ZERO heap allocations and zero pool/map growth over %zu timed orders\n", orders - warmup);
  return 0;
}
