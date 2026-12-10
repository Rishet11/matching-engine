#include <gtest/gtest.h>

#include <algorithm>
#include <numeric>
#include <random>

#include "me/bench/hdr_histogram.hpp"

using me::bench::HdrHistogram;

TEST(HdrHistogram, EmptyHistogram) {
  HdrHistogram h;
  EXPECT_EQ(h.count(), 0u);
  EXPECT_EQ(h.value_at_percentile(50), 0u);
  EXPECT_EQ(h.max(), 0u);
}

TEST(HdrHistogram, SmallValuesAreExact) {
  HdrHistogram h;
  for (std::uint64_t v = 0; v < 2000; ++v) h.record(v);
  EXPECT_EQ(h.min(), 0u);
  EXPECT_EQ(h.max(), 1999u);
  EXPECT_EQ(h.value_at_percentile(50), 999u);
  EXPECT_EQ(h.value_at_percentile(100), 1999u);
  EXPECT_EQ(h.value_at_percentile(0), 0u);
}

TEST(HdrHistogram, SingleValueEveryMagnitude) {
  for (std::uint64_t v = 1; v < 10'000'000'000ull; v = v * 3 + 1) {
    HdrHistogram h;
    h.record(v);
    const double rel = static_cast<double>(h.value_at_percentile(50) - v) / static_cast<double>(v);
    EXPECT_GE(h.value_at_percentile(50), v);  // never under-reports
    EXPECT_LE(rel, h.max_relative_error()) << v;
  }
}

TEST(HdrHistogram, PercentilesMatchExactSortedValuesWithinBucketError) {
  std::mt19937_64 rng(5);
  std::lognormal_distribution<double> ln(5.0, 1.2);  // latency-like, heavy tail
  std::vector<std::uint64_t> vals;
  HdrHistogram h;
  for (int i = 0; i < 500000; ++i) {
    auto v = static_cast<std::uint64_t>(ln(rng)) + 1;
    vals.push_back(v);
    h.record(v);
  }
  std::sort(vals.begin(), vals.end());
  EXPECT_EQ(h.count(), vals.size());
  for (double p : {1.0, 10.0, 50.0, 90.0, 99.0, 99.9, 99.99}) {
    // Exact quantile: smallest value with at least p% of samples <= it.
    const std::size_t rank = std::max<std::size_t>(1, static_cast<std::size_t>(p / 100.0 * double(vals.size()) + 0.5));
    const double exact = static_cast<double>(vals[rank - 1]);
    const double got = static_cast<double>(h.value_at_percentile(p));
    EXPECT_GE(got, exact) << p;
    EXPECT_LE((got - exact) / exact, h.max_relative_error() + 1e-12) << p;
  }
  EXPECT_NEAR(h.mean(), std::accumulate(vals.begin(), vals.end(), 0.0) / double(vals.size()), 1e-6 * h.mean());
}

TEST(HdrHistogram, OverflowIsClampedAndCounted) {
  HdrHistogram h(1000000, 3);
  h.record(5);
  h.record(10'000'000'000ull);
  EXPECT_EQ(h.overflow(), 1u);
  EXPECT_EQ(h.count(), 2u);
  EXPECT_GE(h.max(), 1000000u);
}

TEST(HdrHistogram, ResetClears) {
  HdrHistogram h;
  h.record_n(100, 50);
  h.reset();
  EXPECT_EQ(h.count(), 0u);
  h.record(7);
  EXPECT_EQ(h.value_at_percentile(100), 7u);
}
