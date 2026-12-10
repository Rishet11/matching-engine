#include <gtest/gtest.h>

#include <random>
#include <set>

#include "me/bitmap.hpp"

using me::HierBitmap;

TEST(HierBitmap, EmptyHasNoBits) {
  HierBitmap b(1000);
  EXPECT_FALSE(b.any());
  EXPECT_EQ(b.find_first(), HierBitmap::npos);
  EXPECT_EQ(b.find_last(), HierBitmap::npos);
}

TEST(HierBitmap, SingleBitAtEdges) {
  for (std::size_t n : {1u, 63u, 64u, 65u, 4096u, 4097u, 20000u, 300000u}) {
    HierBitmap b(n);
    for (std::size_t i : {std::size_t{0}, n / 2, n - 1}) {
      b.set(i);
      EXPECT_TRUE(b.test(i));
      EXPECT_EQ(b.find_first(), i) << n << " " << i;
      EXPECT_EQ(b.find_last(), i) << n << " " << i;
      b.clear(i);
      EXPECT_FALSE(b.any());
    }
  }
}

TEST(HierBitmap, FindNextAndPrev) {
  HierBitmap b(10000);
  for (std::size_t i : {3u, 64u, 65u, 4095u, 4096u, 9999u}) b.set(i);
  EXPECT_EQ(b.find_next(0), 3u);
  EXPECT_EQ(b.find_next(3), 64u);
  EXPECT_EQ(b.find_next(65), 4095u);
  EXPECT_EQ(b.find_next(4096), 9999u);
  EXPECT_EQ(b.find_next(9999), HierBitmap::npos);
  EXPECT_EQ(b.find_prev(9999), 4096u);
  EXPECT_EQ(b.find_prev(64), 3u);
  EXPECT_EQ(b.find_prev(3), HierBitmap::npos);
}

TEST(HierBitmap, RandomizedAgainstStdSet) {
  std::mt19937_64 rng(99);
  const std::size_t n = 70000;
  HierBitmap b(n);
  std::set<std::size_t> ref;
  for (int step = 0; step < 300000; ++step) {
    const std::size_t i = rng() % n;
    if (rng() % 2) {
      b.set(i);
      ref.insert(i);
    } else {
      b.clear(i);
      ref.erase(i);
    }
    if (step % 7 == 0) {
      ASSERT_EQ(b.any(), !ref.empty());
      ASSERT_EQ(b.find_first(), ref.empty() ? HierBitmap::npos : *ref.begin());
      ASSERT_EQ(b.find_last(), ref.empty() ? HierBitmap::npos : *ref.rbegin());
      const std::size_t q = rng() % n;
      auto nx = ref.upper_bound(q);
      ASSERT_EQ(b.find_next(q), nx == ref.end() ? HierBitmap::npos : *nx);
      auto pv = ref.lower_bound(q);
      ASSERT_EQ(b.find_prev(q), pv == ref.begin() ? HierBitmap::npos : *std::prev(pv));
    }
  }
}

TEST(HierBitmap, SparseHighBitsStillFound) {
  HierBitmap b(1u << 20);
  b.set(1000000);
  b.set(5);
  EXPECT_EQ(b.find_first(), 5u);
  EXPECT_EQ(b.find_last(), 1000000u);
  b.clear(5);
  EXPECT_EQ(b.find_first(), 1000000u);
  b.clear(1000000);
  EXPECT_FALSE(b.any());
}
