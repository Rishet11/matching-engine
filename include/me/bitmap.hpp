// Hierarchical bitmap: finds the lowest / highest set bit in O(levels).
//
// Level 0 holds one bit per price level; level k+1 holds one bit per 64-bit
// word of level k ("this word is non-zero"). With 64-way fan-out, 20,000
// price levels need 3 levels and 16M levels need 4, so locating the next
// non-empty price after the best level empties costs a handful of ctz/clz
// instructions on cache-resident words instead of walking a tree.
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace me {

class HierBitmap {
 public:
  static constexpr std::size_t npos = ~std::size_t{0};

  explicit HierBitmap(std::size_t nbits = 64) { resize(nbits); }

  void resize(std::size_t nbits) {
    nbits_ = nbits;
    levels_ = 0;
    std::size_t total = 0;
    std::size_t n = nbits ? nbits : 1;
    do {
      const std::size_t words = (n + 63) / 64;
      offset_[levels_] = total;
      count_[levels_] = words;
      total += words;
      ++levels_;
      n = words;
    } while (n > 1 && levels_ < kMaxLevels);
    words_.assign(total, 0);
  }

  std::size_t size() const noexcept { return nbits_; }
  bool any() const noexcept { return words_[offset_[levels_ - 1]] != 0; }

  bool test(std::size_t i) const noexcept { return (words_[i >> 6] >> (i & 63)) & 1u; }

  void set(std::size_t i) noexcept {
    for (unsigned l = 0; l < levels_; ++l) {
      std::uint64_t& w = words_[offset_[l] + (i >> 6)];
      const bool was_zero = (w == 0);
      w |= std::uint64_t{1} << (i & 63);
      if (!was_zero) return;  // upper levels already know this word is non-zero
      i >>= 6;
    }
  }

  void clear(std::size_t i) noexcept {
    for (unsigned l = 0; l < levels_; ++l) {
      std::uint64_t& w = words_[offset_[l] + (i >> 6)];
      w &= ~(std::uint64_t{1} << (i & 63));
      if (w != 0) return;  // word still has bits: upper levels unchanged
      i >>= 6;
    }
  }

  // Lowest set bit index, or npos.
  std::size_t find_first() const noexcept {
    std::uint64_t top = words_[offset_[levels_ - 1]];
    if (top == 0) return npos;
    std::size_t idx = static_cast<std::size_t>(std::countr_zero(top));
    for (unsigned l = levels_ - 1; l-- > 0;) {
      idx = (idx << 6) | static_cast<std::size_t>(std::countr_zero(words_[offset_[l] + idx]));
    }
    return idx;
  }

  // Highest set bit index, or npos.
  std::size_t find_last() const noexcept {
    std::uint64_t top = words_[offset_[levels_ - 1]];
    if (top == 0) return npos;
    std::size_t idx = 63 - static_cast<std::size_t>(std::countl_zero(top));
    for (unsigned l = levels_ - 1; l-- > 0;) {
      idx = (idx << 6) | (63 - static_cast<std::size_t>(std::countl_zero(words_[offset_[l] + idx])));
    }
    return idx;
  }

  // Lowest set bit with index > i (or npos). Used for ordered iteration.
  std::size_t find_next(std::size_t i) const noexcept {
    for (unsigned l = 0; l < levels_; ++l) {
      const std::size_t word = i >> 6;
      const unsigned bit = static_cast<unsigned>(i & 63);
      const std::uint64_t w = (bit == 63) ? 0 : (words_[offset_[l] + word] & (~std::uint64_t{0} << (bit + 1)));
      if (w != 0) {
        std::size_t idx = (word << 6) | static_cast<std::size_t>(std::countr_zero(w));
        for (unsigned d = l; d-- > 0;)
          idx = (idx << 6) | static_cast<std::size_t>(std::countr_zero(words_[offset_[d] + idx]));
        return idx;
      }
      i = word;
    }
    return npos;
  }

  // Highest set bit with index < i (or npos).
  std::size_t find_prev(std::size_t i) const noexcept {
    for (unsigned l = 0; l < levels_; ++l) {
      const std::size_t word = i >> 6;
      const unsigned bit = static_cast<unsigned>(i & 63);
      const std::uint64_t w = (bit == 0) ? 0 : (words_[offset_[l] + word] & ((std::uint64_t{1} << bit) - 1));
      if (w != 0) {
        std::size_t idx = (word << 6) | (63 - static_cast<std::size_t>(std::countl_zero(w)));
        for (unsigned d = l; d-- > 0;)
          idx = (idx << 6) | (63 - static_cast<std::size_t>(std::countl_zero(words_[offset_[d] + idx])));
        return idx;
      }
      i = word;
    }
    return npos;
  }

  void clear_all() noexcept { std::fill(words_.begin(), words_.end(), 0); }

 private:
  static constexpr unsigned kMaxLevels = 6;  // 64^6 bits
  std::vector<std::uint64_t> words_;
  std::size_t offset_[kMaxLevels] = {};
  std::size_t count_[kMaxLevels] = {};
  unsigned levels_ = 0;
  std::size_t nbits_ = 0;
};

}  // namespace me
