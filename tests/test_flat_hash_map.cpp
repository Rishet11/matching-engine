#include <gtest/gtest.h>

#include <random>
#include <unordered_map>

#include "me/flat_hash_map.hpp"

using me::FlatHashMap;

TEST(FlatHashMap, InsertFindErase) {
  FlatHashMap<int> m(8);
  EXPECT_TRUE(m.insert(1, 10));
  EXPECT_TRUE(m.insert(2, 20));
  EXPECT_FALSE(m.insert(1, 99));  // duplicate keeps the old value
  ASSERT_NE(m.find(1), nullptr);
  EXPECT_EQ(*m.find(1), 10);
  EXPECT_EQ(m.find(3), nullptr);
  EXPECT_TRUE(m.erase(1));
  EXPECT_FALSE(m.erase(1));
  EXPECT_EQ(m.find(1), nullptr);
  EXPECT_EQ(m.size(), 1u);
}

TEST(FlatHashMap, ZeroKeyIsAValidKey) {
  FlatHashMap<int> m;
  EXPECT_TRUE(m.insert(0, 5));
  EXPECT_EQ(*m.find(0), 5);
  EXPECT_TRUE(m.erase(0));
  EXPECT_EQ(m.find(0), nullptr);
}

TEST(FlatHashMap, PresizedMapNeverGrows) {
  FlatHashMap<std::uint64_t> m(1000);
  for (std::uint64_t i = 0; i < 1000; ++i) ASSERT_TRUE(m.insert(i * 7919, i));
  EXPECT_EQ(m.growth_count(), 0u);
  EXPECT_EQ(m.size(), 1000u);
}

TEST(FlatHashMap, GrowsWhenOverfilledAndKeepsContents) {
  FlatHashMap<std::uint64_t> m(4);
  for (std::uint64_t i = 0; i < 5000; ++i) ASSERT_TRUE(m.insert(i, i * 3));
  EXPECT_GT(m.growth_count(), 0u);
  for (std::uint64_t i = 0; i < 5000; ++i) {
    auto* v = m.find(i);
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(*v, i * 3);
  }
}

// Keys engineered to share a home slot exercise the backward-shift deletion.
TEST(FlatHashMap, CollidingClusterSurvivesDeletes) {
  FlatHashMap<int> m(64);
  std::vector<std::uint64_t> keys;
  // Find keys whose home slot equals that of key 0 by brute force.
  const std::size_t cap = m.capacity();
  auto home = [&](std::uint64_t k) { return (k * 0x9E3779B97F4A7C15ull) >> (64 - __builtin_ctzll(cap)); };
  const auto h0 = home(1);
  for (std::uint64_t k = 1; keys.size() < 12; ++k)
    if (home(k) == h0) keys.push_back(k);
  for (std::size_t i = 0; i < keys.size(); ++i) ASSERT_TRUE(m.insert(keys[i], static_cast<int>(i)));
  EXPECT_GE(m.max_probe_distance(), 11u);
  // Erase from the middle, front and back in turn; remaining keys must stay reachable.
  for (std::size_t del : {5u, 0u, 11u, 6u, 3u}) {
    ASSERT_TRUE(m.erase(keys[del]));
    EXPECT_EQ(m.find(keys[del]), nullptr);
  }
  for (std::size_t i : {1u, 2u, 4u, 7u, 8u, 9u, 10u}) {
    auto* v = m.find(keys[i]);
    ASSERT_NE(v, nullptr) << i;
    EXPECT_EQ(*v, static_cast<int>(i));
  }
}

TEST(FlatHashMap, RandomizedAgainstStdUnorderedMap) {
  std::mt19937_64 rng(12345);
  FlatHashMap<std::uint64_t> m(2000);
  std::unordered_map<std::uint64_t, std::uint64_t> ref;
  for (int step = 0; step < 400000; ++step) {
    const std::uint64_t k = rng() % 3000;  // small key space: heavy reuse, collisions, deletes
    switch (rng() % 3) {
      case 0: {
        const bool a = m.insert(k, step);
        const bool b = ref.emplace(k, step).second;
        ASSERT_EQ(a, b);
        break;
      }
      case 1: ASSERT_EQ(m.erase(k), ref.erase(k) == 1); break;
      default: {
        auto* v = m.find(k);
        auto it = ref.find(k);
        ASSERT_EQ(v != nullptr, it != ref.end());
        if (v) {
          ASSERT_EQ(*v, it->second);
        }
      }
    }
    ASSERT_EQ(m.size(), ref.size());
  }
  std::size_t visited = 0;
  m.for_each([&](std::uint64_t k, std::uint64_t v) {
    ++visited;
    EXPECT_EQ(ref.at(k), v);
  });
  EXPECT_EQ(visited, ref.size());
}

TEST(FlatHashMap, SequentialIdsStayShortProbe) {
  FlatHashMap<int> m(100000);
  for (std::uint64_t i = 1; i <= 100000; ++i) m.insert(i, 0);
  EXPECT_LE(m.max_probe_distance(), 40u);  // Fibonacci hashing spreads sequential ids well
}
