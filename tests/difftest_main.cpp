// Standalone differential-test runner for long runs (e.g. 10M commands):
//   me_difftest --orders 10000000 --seed 1 [--profile default|tiny|invalid|modify] [--invalid 0.01]
// Streams one seeded command sequence through the reference engine and the five
// optimized variants (A-E), checks identical event streams plus the shadow-model
// invariants after every command, and prints a summary (exit code != 0 on failure).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "diff_harness.hpp"

using namespace me;
using namespace me::test;

int main(int argc, char** argv) {
  DiffOptions o;
  o.commands = 1'000'000;
  o.gen.seed = 1;
  o.gen.p_invalid = 0.01;
  std::string profile = "default";
  for (int i = 1; i < argc; ++i) {
    auto arg = [&](const char* name) { return std::strcmp(argv[i], name) == 0 && i + 1 < argc; };
    if (arg("--orders")) o.commands = std::strtoull(argv[++i], nullptr, 10);
    else if (arg("--seed")) o.gen.seed = std::strtoull(argv[++i], nullptr, 10);
    else if (arg("--profile")) profile = argv[++i];
    else if (arg("--invalid")) o.gen.p_invalid = std::atof(argv[++i]);
    else if (arg("--progress")) o.progress_every = std::strtoull(argv[++i], nullptr, 10);
    else {
      std::fprintf(stderr, "usage: %s [--orders N] [--seed S] [--profile default|tiny|invalid|modify] [--invalid P] [--progress N]\n", argv[0]);
      return 2;
    }
  }
  if (profile == "tiny") {
    o.gen.max_price = 80;
    o.gen.mid_start = 40;
    o.gen.walk_margin = 5;
    o.gen.target_live = 300;
    o.gen.p_aggressive = 0.4;
  } else if (profile == "invalid") {
    o.gen.p_invalid = 0.25;
    o.gen.p_stale = 0.30;
  } else if (profile == "modify") {
    o.gen.w_limit = 0.35;
    o.gen.w_cancel = 0.20;
    o.gen.w_modify = 0.35;
    o.gen.w_market = 0.07;
    o.gen.w_ioc = 0.03;
    o.gen.target_live = 60000;
  } else if (profile != "default") {
    std::fprintf(stderr, "unknown profile %s\n", profile.c_str());
    return 2;
  }

  std::printf("differential run: profile=%s commands=%llu seed=%llu invalid=%.3f\n", profile.c_str(),
              (unsigned long long)o.commands, (unsigned long long)o.gen.seed, o.gen.p_invalid);
  const DiffResult r = run_all_variants(o);
  const char* names[5] = {"limit", "cancel", "modify", "market", "ioc"};
  std::printf("commands=%llu events=%llu fills=%llu rests=%llu cancels=%llu rejects=%llu\n", (unsigned long long)r.commands,
              (unsigned long long)r.events, (unsigned long long)r.fills, (unsigned long long)r.rests,
              (unsigned long long)r.cancels, (unsigned long long)r.rejects);
  std::printf("mix:");
  for (int k = 0; k < 5; ++k) std::printf(" %s=%.1f%%", names[k], 100.0 * double(r.gen.by_op[k]) / double(r.gen.commands));
  std::printf("  max_live=%zu stale=%llu invalid_injected=%llu\n", r.gen.max_live, (unsigned long long)r.gen.stale_injected,
              (unsigned long long)r.gen.invalid_injected);
  std::printf("event-stream digest (FNV-1a) = %016llx   elapsed %.1fs\n", (unsigned long long)r.digest, r.seconds);
  if (!r.ok) {
    std::printf("RESULT: FAIL\n%s\n", r.message.c_str());
    return 1;
  }
  std::printf("RESULT: PASS (all variants identical to reference; shadow-model invariants held on every command)\n");
  return 0;
}
