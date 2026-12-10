#include <gtest/gtest.h>

#include <map>
#include <random>

#include "me/storage/banded_levels.hpp"

using namespace me;

namespace {
struct TestLevel {
  Price price = 0;
  QtyTotal total = 0;
  struct Q {
    int n = 0;
    bool empty() const { return n == 0; }
  } q;
};
using Banded = BandedLevels<TestLevel, 100, 16>;  // 16 slots of 100 units

// Mirrors Matcher's use of the level store: get() -> modify -> activate() / release().
struct Harness {
  Banded lv{EngineConfig{0, 4000000000u, 0}};
  std::map<Price, int> model[2];  // price -> orders

  void add(Side s, Price p) {
    TestLevel& l = lv.get(s, p);
    const bool was_empty = l.q.empty();
    ++l.q.n;
    if (was_empty) lv.activate(s, l);
    ++model[idx(s)][p];
  }
  void remove(Side s, Price p) {
    TestLevel& l = lv.get(s, p);
    ASSERT_GT(l.q.n, 0);
    --l.q.n;
    if (l.q.empty()) lv.release(s, l);
    if (--model[idx(s)][p] == 0) model[idx(s)].erase(p);
  }
  void check() {
    std::string why;
    ASSERT_TRUE(lv.validate(&why)) << why;
    for (Side s : {Side::Buy, Side::Sell}) {
      const auto& m = model[idx(s)];
      const TestLevel* b = lv.best(s);
      if (m.empty()) {
        ASSERT_EQ(b, nullptr);
      } else {
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(b->price, s == Side::Buy ? m.rbegin()->first : m.begin()->first);
        ASSERT_EQ(b->q.n, s == Side::Buy ? m.rbegin()->second : m.begin()->second);
      }
      std::vector<std::pair<Price, int>> got, want;
      lv.for_each(s, [&](const TestLevel& l) { got.push_back({l.price, l.q.n}); });
      if (s == Side::Buy) for (auto it = m.rbegin(); it != m.rend(); ++it) want.push_back(*it);
      else for (const auto& kv : m) want.push_back(kv);
      ASSERT_EQ(got, want);
    }
  }
};
}  // namespace

TEST(BandedLevels, FirstOrderAnchorsBandAndStaysInBand) {
  Harness h;
  h.add(Side::Buy, 100000);
  EXPECT_TRUE(h.lv.has_band(Side::Buy));
  EXPECT_FALSE(h.lv.has_band(Side::Sell));
  h.add(Side::Buy, 100100);
  h.add(Side::Buy, 99900);
  EXPECT_EQ(h.lv.band_levels(Side::Buy), 3u);
  EXPECT_EQ(h.lv.far_levels(Side::Buy), 0u);
  h.check();
}

TEST(BandedLevels, OffTickAndOutOfBandPricesUseFallback) {
  Harness h;
  h.add(Side::Sell, 100000);       // anchors the band
  h.add(Side::Sell, 100050);       // sub-tick price (not a multiple of 100)
  h.add(Side::Sell, 5000000);      // far above the 16-slot window
  h.add(Side::Sell, 1);            // far below
  EXPECT_EQ(h.lv.band_levels(Side::Sell), 1u);
  EXPECT_EQ(h.lv.far_levels(Side::Sell), 3u);
  EXPECT_EQ(h.lv.best(Side::Sell)->price, 1u);  // best ask is a fallback level
  h.remove(Side::Sell, 1);
  EXPECT_EQ(h.lv.best(Side::Sell)->price, 100000u);  // band level
  h.remove(Side::Sell, 100000);
  EXPECT_EQ(h.lv.best(Side::Sell)->price, 100050u);  // fallback again
  h.check();
}

TEST(BandedLevels, EmptyBandReanchorsToNewPrice) {
  Harness h;
  h.add(Side::Buy, 100000);
  h.remove(Side::Buy, 100000);
  const auto before = h.lv.reanchors(Side::Buy);
  h.add(Side::Buy, 9000000);  // band is empty -> window moves instead of using the fallback
  EXPECT_EQ(h.lv.reanchors(Side::Buy), before + 1);
  EXPECT_EQ(h.lv.far_levels(Side::Buy), 0u);
  EXPECT_EQ(h.lv.band_levels(Side::Buy), 1u);
  h.check();
}

TEST(BandedLevels, DriftingMarketTriggersReanchorAndKeepsAllLevels) {
  Harness h;
  // A cluster near 100000 stays alive while the market drifts far away: new levels land in the
  // fallback until enough accumulate, then the band re-anchors and pulls the new cluster in.
  for (int i = 0; i < 8; ++i) h.add(Side::Buy, 100000 + i * 100);
  const auto r0 = h.lv.reanchors(Side::Buy);
  for (int i = 0; i < 400; ++i) {
    h.add(Side::Buy, 500000 + (i % 40) * 100);
    ASSERT_NO_FATAL_FAILURE(h.check());
  }
  EXPECT_GT(h.lv.reanchors(Side::Buy), r0);
  EXPECT_GT(h.lv.far_inserts(Side::Buy), 0u);
  // all 8 original levels must still exist (now in the fallback)
  for (int i = 0; i < 8; ++i) h.remove(Side::Buy, 100000 + i * 100);
  h.check();
}

TEST(BandedLevels, RandomizedAgainstOrderedMapModel) {
  std::mt19937_64 rng(2024);
  Harness h;
  std::vector<std::pair<Side, Price>> live;
  Price center[2] = {1000000, 1000000};
  for (int step = 0; step < 200000; ++step) {
    if (step % 5000 == 0) {  // market drifts, sometimes jumps
      for (auto& c : center) c = static_cast<Price>(100000 + rng() % 5000000);
    }
    if (live.empty() || rng() % 100 < 55) {
      const Side s = (rng() & 1) ? Side::Buy : Side::Sell;
      Price p = center[idx(s)] + static_cast<Price>(rng() % 3000);
      if (rng() % 4 != 0) p -= p % 100;  // 75% on-tick, 25% sub-tick
      if (p == 0) p = 100;
      h.add(s, p);
      live.push_back({s, p});
    } else {
      const std::size_t i = rng() % live.size();
      h.remove(live[i].first, live[i].second);
      live[i] = live.back();
      live.pop_back();
    }
    if (step % 97 == 0) {
      ASSERT_NO_FATAL_FAILURE(h.check());
    }
  }
  h.check();
  EXPECT_GT(h.lv.reanchors(Side::Buy) + h.lv.reanchors(Side::Sell), 5u);
  EXPECT_GT(h.lv.far_inserts(Side::Buy) + h.lv.far_inserts(Side::Sell), 100u);
}
