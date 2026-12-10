// HdrHistogram-style log-linear histogram (own implementation of the same
// algorithm as Gil Tene's HdrHistogram_c, not a vendored copy).
//
// Values are bucketed on a logarithmic scale of power-of-two ranges; inside each
// range there are `sub_bucket_count` linear sub-buckets (2048 for 3 significant
// figures), so the relative quantisation error is bounded by 1/1024 (~0.1%) at
// every magnitude with a memory footprint of a few hundred KB. Percentile
// queries return the highest value equivalent to the bucket (the same
// convention as HdrHistogram), i.e. they never under-report.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace me::bench {

class HdrHistogram {
 public:
  // Tracks values in [0, highest_trackable]; larger values are clamped into the top bucket
  // (and counted in overflow()).
  explicit HdrHistogram(std::uint64_t highest_trackable = 100'000'000'000ull, int significant_figures = 3) {
    const std::uint64_t largest_single_unit = 2ull * static_cast<std::uint64_t>(std::pow(10.0, significant_figures));
    sub_bucket_count_magnitude_ = static_cast<int>(std::bit_width(largest_single_unit - 1));  // ceil(log2)
    sub_bucket_half_count_magnitude_ = sub_bucket_count_magnitude_ - 1;
    sub_bucket_count_ = 1u << sub_bucket_count_magnitude_;
    sub_bucket_half_count_ = sub_bucket_count_ / 2;
    sub_bucket_mask_ = static_cast<std::uint64_t>(sub_bucket_count_) - 1;
    std::uint64_t smallest_untrackable = sub_bucket_count_;
    int buckets = 1;
    while (smallest_untrackable <= highest_trackable && smallest_untrackable < (1ull << 62)) {
      smallest_untrackable <<= 1;
      ++buckets;
    }
    bucket_count_ = buckets;
    counts_.assign(static_cast<std::size_t>(bucket_count_ + 1) * sub_bucket_half_count_, 0);
    highest_trackable_ = highest_trackable;
  }

  void record(std::uint64_t v) { record_n(v, 1); }

  void record_n(std::uint64_t v, std::uint64_t n) {
    if (v > highest_trackable_) {
      v = highest_trackable_;
      overflow_ += n;
    }
    counts_[index_of(v)] += n;
    total_ += n;
    min_ = std::min(min_, v);
    max_ = std::max(max_, v);
    sum_ += static_cast<long double>(v) * static_cast<long double>(n);
  }

  std::uint64_t count() const { return total_; }
  std::uint64_t overflow() const { return overflow_; }
  std::uint64_t min() const { return total_ ? lowest_equivalent(min_) : 0; }
  std::uint64_t max() const { return total_ ? highest_equivalent(max_) : 0; }
  double mean() const { return total_ ? static_cast<double>(sum_ / static_cast<long double>(total_)) : 0.0; }
  // Worst-case relative error of any reported value.
  double max_relative_error() const { return 1.0 / static_cast<double>(sub_bucket_half_count_); }

  // Value v such that at least `percentile` percent of recorded values are <= v (within bucket resolution).
  std::uint64_t value_at_percentile(double percentile) const {
    if (total_ == 0) return 0;
    const double p = std::clamp(percentile, 0.0, 100.0);
    std::uint64_t target = static_cast<std::uint64_t>(p / 100.0 * static_cast<double>(total_) + 0.5);
    target = std::max<std::uint64_t>(target, 1);
    std::uint64_t seen = 0;
    for (std::size_t i = 0; i < counts_.size(); ++i) {
      seen += counts_[i];
      if (seen >= target) {
        const std::uint64_t v = value_from_index(i);
        return p == 0.0 ? lowest_equivalent(v) : std::min(highest_equivalent(v), highest_equivalent(max_));
      }
    }
    return highest_equivalent(max_);
  }

  void reset() {
    std::fill(counts_.begin(), counts_.end(), 0);
    total_ = overflow_ = 0;
    min_ = ~0ull;
    max_ = 0;
    sum_ = 0;
  }

 private:
  int bucket_index(std::uint64_t v) const {
    const int pow2ceiling = 64 - std::countl_zero(v | sub_bucket_mask_);
    return pow2ceiling - (sub_bucket_half_count_magnitude_ + 1);
  }
  std::uint32_t sub_bucket_index(std::uint64_t v, int bi) const { return static_cast<std::uint32_t>(v >> bi); }
  std::size_t index_of(std::uint64_t v) const {
    const int bi = bucket_index(v);
    const std::uint32_t sbi = sub_bucket_index(v, bi);
    // signed: for the first bucket sbi < half_count and the difference is negative
    return static_cast<std::size_t>((static_cast<std::ptrdiff_t>(bi + 1) << sub_bucket_half_count_magnitude_) +
                                    (static_cast<std::ptrdiff_t>(sbi) - static_cast<std::ptrdiff_t>(sub_bucket_half_count_)));
  }
  std::uint64_t value_from_index(std::size_t index) const {
    int bi = static_cast<int>(index >> sub_bucket_half_count_magnitude_) - 1;
    std::uint32_t sbi = static_cast<std::uint32_t>(index & (sub_bucket_half_count_ - 1)) + sub_bucket_half_count_;
    if (bi < 0) {
      sbi -= sub_bucket_half_count_;
      bi = 0;
    }
    return static_cast<std::uint64_t>(sbi) << bi;
  }
  std::uint64_t size_of_range(std::uint64_t v) const {
    const int bi = bucket_index(v);
    const std::uint32_t sbi = sub_bucket_index(v, bi);
    return 1ull << (sbi >= sub_bucket_count_ ? bi + 1 : bi);
  }
  std::uint64_t lowest_equivalent(std::uint64_t v) const {
    const int bi = bucket_index(v);
    return static_cast<std::uint64_t>(sub_bucket_index(v, bi)) << bi;
  }
  std::uint64_t highest_equivalent(std::uint64_t v) const { return lowest_equivalent(v) + size_of_range(v) - 1; }

  int sub_bucket_count_magnitude_ = 0, sub_bucket_half_count_magnitude_ = 0, bucket_count_ = 0;
  std::uint32_t sub_bucket_count_ = 0, sub_bucket_half_count_ = 0;
  std::uint64_t sub_bucket_mask_ = 0;
  std::uint64_t highest_trackable_ = 0;
  std::vector<std::uint64_t> counts_;
  std::uint64_t total_ = 0, overflow_ = 0, min_ = ~0ull, max_ = 0;
  long double sum_ = 0;
};

}  // namespace me::bench
