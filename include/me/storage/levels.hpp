// Price-level index policies (the "levels" axis of the ablation).
//
//   MapLevels<Level>    std::map keyed by price (best level = begin()); the
//                       baseline structure, O(log n) per level touch.
//   ArrayLevels<Level>  one pre-allocated Level slot per tick in
//                       [min_price, max_price]; direct indexing, a hierarchical
//                       bitmap of non-empty levels and a cached best-level index
//                       per side. O(1) level lookup, O(levels) next-best search
//                       with a handful of ctz/clz instructions.
//
// Both implement the same interface used by Matcher:
//   get(side, price)      -> Level&   (find-or-create the slot)
//   activate(side, lvl)               called when a level goes empty -> non-empty
//   release(side, lvl)                called when a level becomes empty
//   best(side)            -> Level*   (nullptr if the side is empty), best price first
//   for_each(side, f)                 f(const Level&) best -> worst
//   validate(why)                     internal consistency check
//   in_range(price)
// A Level must expose `price`, and `q` (the order queue).
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <utility>

#include "me/bitmap.hpp"
#include "me/types.hpp"

namespace me {

// ----------------------------------------------------------------------------
template <class Level>
class MapLevels {
 public:
  explicit MapLevels(const EngineConfig& cfg) : min_(cfg.min_price), max_(cfg.max_price) {}
  MapLevels() = default;

  bool in_range(Price p) const noexcept { return p >= min_ && p <= max_; }

  Level& get(Side s, Price p) {
    auto [it, inserted] = map_[idx(s)].try_emplace(key(s, p));
    if (inserted) it->second.price = p;
    return it->second;
  }
  void activate(Side, Level&) noexcept {}  // get() already registered the level
  void release(Side s, Level& l) { map_[idx(s)].erase(key(s, l.price)); }

  const Level* best(Side s) const noexcept {
    const auto& m = map_[idx(s)];
    return m.empty() ? nullptr : &m.begin()->second;
  }
  Level* best(Side s) noexcept { return const_cast<Level*>(std::as_const(*this).best(s)); }

  template <class F>
  void for_each(Side s, F&& f) const {
    for (const auto& [k, lvl] : map_[idx(s)]) f(lvl);
  }

  bool validate(std::string* why = nullptr) const {
    for (const auto& m : map_)
      for (const auto& [k, lvl] : m)
        if (lvl.q.empty()) {
          if (why) *why = "empty level left in map";
          return false;
        }
    return true;
  }

 private:
  // Bids are keyed by ~price so both sides iterate best-first in ascending key order.
  static Price key(Side s, Price p) noexcept { return s == Side::Buy ? ~p : p; }
  std::map<Price, Level> map_[2];
  Price min_ = 0;
  Price max_ = ~Price{0};
};

// ----------------------------------------------------------------------------
template <class Level>
class ArrayLevels {
 public:
  explicit ArrayLevels(const EngineConfig& cfg)
      : min_(cfg.min_price), n_(static_cast<std::size_t>(cfg.max_price) - cfg.min_price + 1) {
    for (int s = 0; s < 2; ++s) {
      arr_[s].reset(static_cast<Level*>(::operator new[](n_ * sizeof(Level), std::align_val_t(64))));
      for (std::size_t i = 0; i < n_; ++i) {
        Level* l = ::new (&arr_[s][i]) Level();
        l->price = min_ + static_cast<Price>(i);
      }
      bm_[s].resize(n_);
    }
  }
  ~ArrayLevels() {
    for (auto& a : arr_)
      if (a)
        for (std::size_t i = 0; i < n_; ++i) a[i].~Level();
  }
  ArrayLevels(const ArrayLevels&) = delete;
  ArrayLevels& operator=(const ArrayLevels&) = delete;

  bool in_range(Price p) const noexcept { return p >= min_ && p - min_ < n_; }

  Level& get(Side s, Price p) noexcept { return arr_[idx(s)][p - min_]; }

  void activate(Side s, Level& l) noexcept {
    const std::size_t i = l.price - min_;
    const std::size_t si = idx(s);
    bm_[si].set(i);
    if (s == Side::Buy) {
      if (best_[si] == HierBitmap::npos || i > best_[si]) best_[si] = i;
    } else {
      if (best_[si] == HierBitmap::npos || i < best_[si]) best_[si] = i;
    }
  }

  void release(Side s, Level& l) noexcept {
    const std::size_t i = l.price - min_;
    const std::size_t si = idx(s);
    bm_[si].clear(i);
    if (i == best_[si]) best_[si] = (s == Side::Buy) ? bm_[si].find_last() : bm_[si].find_first();
  }

  const Level* best(Side s) const noexcept {
    const std::size_t b = best_[idx(s)];
    return b == HierBitmap::npos ? nullptr : &arr_[idx(s)][b];
  }
  Level* best(Side s) noexcept { return const_cast<Level*>(std::as_const(*this).best(s)); }

  template <class F>
  void for_each(Side s, F&& f) const {
    const std::size_t si = idx(s);
    if (s == Side::Buy) {
      for (std::size_t i = bm_[si].find_last(); i != HierBitmap::npos; i = bm_[si].find_prev(i)) f(arr_[si][i]);
    } else {
      for (std::size_t i = bm_[si].find_first(); i != HierBitmap::npos; i = bm_[si].find_next(i)) f(arr_[si][i]);
    }
  }

  bool validate(std::string* why = nullptr) const {
    for (std::size_t si = 0; si < 2; ++si) {
      for (std::size_t i = 0; i < n_; ++i) {
        const bool nonempty = !arr_[si][i].q.empty();
        if (nonempty != bm_[si].test(i)) {
          if (why) *why = "bitmap disagrees with level occupancy";
          return false;
        }
        if (arr_[si][i].price != min_ + static_cast<Price>(i)) {
          if (why) *why = "level price corrupted";
          return false;
        }
      }
      const std::size_t expect = si == 0 ? bm_[si].find_last() : bm_[si].find_first();
      if (best_[si] != expect) {
        if (why) *why = "cached best index stale";
        return false;
      }
    }
    return true;
  }

 private:
  struct AlignedDelete {
    void operator()(Level* p) const noexcept { ::operator delete[](p, std::align_val_t(64)); }
  };
  Price min_;
  std::size_t n_;
  std::unique_ptr<Level[], AlignedDelete> arr_[2];
  HierBitmap bm_[2];
  std::size_t best_[2] = {HierBitmap::npos, HierBitmap::npos};
};

}  // namespace me
