// Differential + property tests. Size is controlled by the environment so the
// default ctest run stays fast while a 10M-command run is one flag away:
//   ME_DIFF_ORDERS=10000000 ./me_tests --gtest_filter='Differential.*'   (or: ctest -L long)
#include <gtest/gtest.h>

#include <cstdlib>

#include "diff_harness.hpp"

using namespace me;
using namespace me::test;

namespace {
std::uint64_t env_u64(const char* name, std::uint64_t dflt) {
  const char* v = std::getenv(name);
  return v ? std::strtoull(v, nullptr, 10) : dflt;
}
std::uint64_t default_orders() { return env_u64("ME_DIFF_ORDERS", 1'000'000); }

void expect_ok(const DiffResult& r) {
  EXPECT_TRUE(r.ok) << r.message;
  std::printf("    [diff] commands=%llu events=%llu fills=%llu rests=%llu cancels=%llu rejects=%llu max_live=%zu digest=%016llx (%.1fs)\n",
              (unsigned long long)r.commands, (unsigned long long)r.events, (unsigned long long)r.fills,
              (unsigned long long)r.rests, (unsigned long long)r.cancels, (unsigned long long)r.rejects,
              r.gen.max_live, (unsigned long long)r.digest, r.seconds);
}
}  // namespace

// Default profile: 50/25/10/10/5 mix around a random-walking mid, a few % stale ids and invalid commands.
TEST(Differential, DefaultProfileAllVariantsMatchReference) {
  DiffOptions o;
  o.gen.seed = env_u64("ME_DIFF_SEED", 20240601);
  o.gen.p_invalid = 0.01;
  o.commands = default_orders();
  o.progress_every = o.commands >= 5'000'000 ? 1'000'000 : 0;
  expect_ok(run_all_variants(o));
}

// Tiny price band: constant crossing, levels at the band edges activate/release all the time.
TEST(Differential, TinyBandHeavyCrossing) {
  DiffOptions o;
  o.gen.seed = 7;
  o.gen.min_price = 1;
  o.gen.max_price = 80;
  o.gen.mid_start = 40;
  o.gen.walk_margin = 5;
  o.gen.target_live = 300;
  o.gen.p_aggressive = 0.4;
  o.gen.p_invalid = 0.02;
  o.commands = default_orders() / 2;
  expect_ok(run_all_variants(o));
}

// Many invalid / stale commands: every reject path gets exercised constantly.
TEST(Differential, InvalidAndStaleHeavy) {
  DiffOptions o;
  o.gen.seed = 99;
  o.gen.p_invalid = 0.25;
  o.gen.p_stale = 0.30;
  o.commands = default_orders() / 4;
  expect_ok(run_all_variants(o));
}

// Deep, wide book with a modify-heavy mix (priority loss, cross-by-modify).
TEST(Differential, ModifyHeavyDeepBook) {
  DiffOptions o;
  o.gen.seed = 4242;
  o.gen.w_limit = 0.35;
  o.gen.w_cancel = 0.20;
  o.gen.w_modify = 0.35;
  o.gen.w_market = 0.07;
  o.gen.w_ioc = 0.03;
  o.gen.target_live = 60000;
  o.commands = default_orders() / 2;
  expect_ok(run_all_variants(o));
}

// Several seeds, short streams: broad coverage of start-up transients (empty book, one-sided book).
TEST(Differential, ManySeedsShortStreams) {
  for (std::uint64_t seed = 1; seed <= 40; ++seed) {
    DiffOptions o;
    o.gen.seed = seed;
    o.gen.p_invalid = 0.05;
    o.gen.target_live = 200;
    o.gen.walk_margin = 50;
    o.gen.max_price = 400;
    o.gen.mid_start = 200;
    o.commands = 20'000;
    o.depth_every = 500;
    o.validate_every = 2'000;
    DiffResult r = run_all_variants(o);
    ASSERT_TRUE(r.ok) << "seed " << seed << ": " << r.message;
  }
}

// The generator must be deterministic: same config -> same stream (checked via the event digest).
TEST(Differential, StreamIsDeterministic) {
  DiffOptions o;
  o.gen.seed = 5;
  o.commands = 50'000;
  const DiffResult a = run_all_variants(o);
  const DiffResult b = run_all_variants(o);
  ASSERT_TRUE(a.ok && b.ok);
  EXPECT_EQ(a.digest, b.digest);
  o.gen.seed = 6;
  EXPECT_NE(run_all_variants(o).digest, a.digest);
}

// The stream must actually exercise what the spec asks for.
TEST(Differential, StreamCoversAllEventAndCommandKinds) {
  DiffOptions o;
  o.gen.seed = 1;
  o.gen.p_invalid = 0.02;
  o.commands = 200'000;
  const DiffResult r = run_all_variants(o);
  ASSERT_TRUE(r.ok) << r.message;
  EXPECT_GT(r.fills, 10'000u);
  EXPECT_GT(r.rests, 10'000u);
  EXPECT_GT(r.cancels, 10'000u);
  EXPECT_GT(r.rejects, 500u);
  for (int i = 0; i < 5; ++i) EXPECT_GT(r.gen.by_op[i], 1000u) << "op " << i;
  EXPECT_GT(r.gen.max_live, 1000u);
}
