#include <gtest/gtest.h>

#include "me/engines.hpp"
#include "me/synthetic.hpp"

using namespace me;

namespace {
std::vector<Command> make(const GenConfig& g, std::size_t n, GenStats* st = nullptr) {
  EngineConfig ec;
  ec.min_price = g.min_price;
  ec.max_price = g.max_price;
  ec.expected_orders = g.target_live * 2 + 64;
  OptimizedEngine e(ec);
  return generate_stream(g, n, e, st);
}
}  // namespace

TEST(Rng, KnownSequenceIsStable) {
  // Golden values: the stream must never change silently (benchmarks and recorded digests depend on it).
  Rng r(1);
  EXPECT_EQ(r.next(), 0xb3f2af6d0fc710c5ull);
  EXPECT_EQ(r.next(), 0x853b559647364ceaull);
  EXPECT_EQ(r.next(), 0x92f89756082a4514ull);
}

TEST(Rng, BoundedValuesStayInRange) {
  Rng r(3);
  for (int i = 0; i < 100000; ++i) {
    EXPECT_LT(r.below(7), 7u);
    const auto v = r.range(-5, 5);
    EXPECT_GE(v, -5);
    EXPECT_LE(v, 5);
    EXPECT_LE(r.geometric(8), 8u);
  }
}

TEST(Synthetic, SameSeedSameStreamDifferentSeedDifferent) {
  GenConfig g;
  g.seed = 11;
  auto a = make(g, 50000);
  auto b = make(g, 50000);
  EXPECT_EQ(a, b);
  g.seed = 12;
  EXPECT_NE(a, make(g, 50000));
}

TEST(Synthetic, OperationMixMatchesSpec) {
  GenConfig g;
  GenStats st;
  make(g, 400000, &st);
  auto frac = [&](int i) { return static_cast<double>(st.by_op[i]) / static_cast<double>(st.commands); };
  EXPECT_NEAR(frac(0), 0.50, 0.04);  // limit
  EXPECT_NEAR(frac(1), 0.25, 0.04);  // cancel
  EXPECT_NEAR(frac(2), 0.10, 0.01);  // modify
  EXPECT_NEAR(frac(3), 0.10, 0.01);  // market
  EXPECT_NEAR(frac(4), 0.05, 0.01);  // ioc
  EXPECT_GT(st.max_live, 2000u);
  EXPECT_LE(st.max_live, g.target_live + 100u);
}

TEST(Synthetic, ValidModeProducesOnlyInBandPricesAndNonZeroQty) {
  GenConfig g;
  g.p_invalid = 0;
  for (const Command& c : make(g, 100000)) {
    if (c.type == CmdType::Limit || c.type == CmdType::Ioc || c.type == CmdType::Modify) {
      EXPECT_GE(c.price, g.min_price);
      EXPECT_LE(c.price, g.max_price);
    }
    if (c.type != CmdType::Cancel) {
      EXPECT_GT(c.qty, 0u);
    }
  }
}

TEST(Synthetic, InvalidModeInjectsEveryKindOfBadCommand) {
  GenConfig g;
  g.p_invalid = 0.3;
  bool zero_qty = false, bad_px = false, reserved = false;
  for (const Command& c : make(g, 20000)) {
    if (c.type != CmdType::Cancel && c.qty == 0) zero_qty = true;
    if ((c.type == CmdType::Limit || c.type == CmdType::Ioc) && (c.price < g.min_price || c.price > g.max_price)) bad_px = true;
    if (c.id == kInvalidOrderId) reserved = true;
  }
  EXPECT_TRUE(zero_qty);
  EXPECT_TRUE(bad_px);
  EXPECT_TRUE(reserved);
}

TEST(Synthetic, CancelsMostlyTargetLiveOrders) {
  GenConfig g;
  GenStats st;
  EngineConfig ec;
  ec.expected_orders = 4 * g.target_live;
  OptimizedEngine e(ec);
  SyntheticGenerator gen(g);
  RecordingSink sink;
  std::uint64_t cancels = 0, rejected_cancels = 0;
  for (int i = 0; i < 200000; ++i) {
    const Command c = gen.next();
    sink.clear();
    e.process(c, sink);
    gen.observe(sink.events);
    if (c.type == CmdType::Cancel) {
      ++cancels;
      if (sink.events.size() == 1 && sink.events[0].type == EventType::Rejected) ++rejected_cancels;
    }
  }
  const double reject_rate = static_cast<double>(rejected_cancels) / static_cast<double>(cancels);
  EXPECT_GT(reject_rate, 0.005);  // stale ids are injected on purpose
  EXPECT_LT(reject_rate, 0.06);
}

TEST(Synthetic, BookIsPopulatedNearTheTouchAndSometimesTrades) {
  GenConfig g;
  EngineConfig ec;
  ec.expected_orders = 4 * g.target_live;
  OptimizedEngine e(ec);
  SyntheticGenerator gen(g);
  RecordingSink sink;
  std::uint64_t two_sided = 0, tight = 0, trades = 0, samples = 0;
  for (int i = 0; i < 200000; ++i) {
    const Command c = gen.next();
    sink.clear();
    e.process(c, sink);
    gen.observe(sink.events);
    for (const auto& ev : sink.events) trades += ev.type == EventType::Fill;
    if (i > 20000 && i % 50 == 0) {
      ++samples;
      const TopOfBook t = e.top();
      if (t.has_bid && t.has_ask) {
        ++two_sided;
        if (t.ask - t.bid <= 10) ++tight;
      }
    }
  }
  EXPECT_GT(two_sided, samples * 95 / 100);
  EXPECT_GT(tight, two_sided * 90 / 100);
  EXPECT_GT(trades, 50000u);
}
