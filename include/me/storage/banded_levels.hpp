// Banded price-level store: dense array window with a sparse fallback.
//
// A dense array over the whole price domain is impossible for ITCH (uint32 prices
// in 1/10000 dollar, ~9,000 symbols). Instead each side of each symbol gets:
//   * a lazily allocated BAND of `BandTicks` slots covering prices
//     base, base+Tick, ..., base+(BandTicks-1)*Tick, indexed directly and tracked with a
//     hierarchical bitmap + cached best index (same machinery as ArrayLevels), and
//   * a FALLBACK std::map for every other price (out of band, or not a multiple of Tick,
//     e.g. sub-penny quotes).
// Best level = better of (band best, fallback best). The band is anchored around the first
// price seen and RE-ANCHORED (all levels moved) when the fallback keeps receiving new levels
// while it holds more levels than the band - i.e. when the market has drifted away from the
// original window. Correctness never depends on where the band sits; only speed does.
//
// Same interface as MapLevels/ArrayLevels (see levels.hpp), so it can be plugged into
// Matcher (differential-tested with a tiny band) and into the ITCH book.
// NOTE: references returned by get() are invalidated by a later get() (re-anchoring may move levels).
#pragma once

#include <algorithm>
#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "me/bitmap.hpp"
#include "me/types.hpp"

namespace me {

template <class Level, Price Tick, std::uint32_t BandTicks>
class BandedLevels {
  static_assert(Tick >= 1 && BandTicks >= 2);

 public:
  explicit BandedLevels(const EngineConfig& cfg = {}) : min_(cfg.min_price), max_(cfg.max_price) {}
  BandedLevels(const BandedLevels&) = delete;
  BandedLevels& operator=(const BandedLevels&) = delete;

  bool in_range(Price p) const noexcept { return p >= min_ && p <= max_; }

  Level& get(Side s, Price p) {
    SideState& st = side_[idx(s)];
    if (Level* l = band_slot(st, p)) return *l;
    auto it = st.far.find(key(s, p));
    if (it != st.far.end()) return it->second;
    // A level that does not exist yet: maybe (re)anchor the band, then create it.
    if (p % Tick == 0) {
      if (!st.band) {
        allocate_band(st, p);
      } else if (st.band_active == 0) {
        reanchor(st, s, p);  // band is empty: just move the window
      } else if (++st.far_creates >= BandTicks && st.far.size() > st.band_active) {
        reanchor(st, s, p);
      }
      if (Level* l = band_slot(st, p)) return *l;
    }
    auto [ins, inserted] = st.far.try_emplace(key(s, p));
    ins->second.price = p;
    ++st.far_inserts;
    return ins->second;
  }

  void activate(Side s, Level& l) noexcept {
    SideState& st = side_[idx(s)];
    if (!in_band(st, l)) return;  // fallback levels are registered by get()
    const std::size_t i = static_cast<std::size_t>(&l - st.band.get());
    st.bm.set(i);
    ++st.band_active;
    if (st.best == HierBitmap::npos || (s == Side::Buy ? i > st.best : i < st.best)) st.best = i;
  }

  void release(Side s, Level& l) {
    SideState& st = side_[idx(s)];
    if (in_band(st, l)) {
      const std::size_t i = static_cast<std::size_t>(&l - st.band.get());
      st.bm.clear(i);
      --st.band_active;
      if (i == st.best) st.best = s == Side::Buy ? st.bm.find_last() : st.bm.find_first();
    } else {
      st.far.erase(key(s, l.price));
    }
  }

  const Level* best(Side s) const noexcept {
    const SideState& st = side_[idx(s)];
    const Level* b = st.best == HierBitmap::npos ? nullptr : &st.band[st.best];
    const Level* f = st.far.empty() ? nullptr : &st.far.begin()->second;
    if (!b) return f;
    if (!f) return b;
    return (s == Side::Buy ? f->price > b->price : f->price < b->price) ? f : b;
  }
  Level* best(Side s) noexcept { return const_cast<Level*>(std::as_const(*this).best(s)); }

  // Visits levels best -> worst (merges band and fallback; O(levels log levels), diagnostics only).
  template <class F>
  void for_each(Side s, F&& f) const {
    const SideState& st = side_[idx(s)];
    std::vector<const Level*> v;
    for (std::size_t i = st.band ? st.bm.find_first() : HierBitmap::npos; i != HierBitmap::npos; i = st.bm.find_next(i))
      v.push_back(&st.band[i]);
    for (const auto& [k, l] : st.far) v.push_back(&l);
    std::sort(v.begin(), v.end(), [&](const Level* a, const Level* b) { return s == Side::Buy ? a->price > b->price : a->price < b->price; });
    for (const Level* l : v) f(*l);
  }

  // Statistics for reporting.
  std::size_t band_levels(Side s) const noexcept { return side_[idx(s)].band_active; }
  std::size_t far_levels(Side s) const noexcept { return side_[idx(s)].far.size(); }
  std::uint64_t far_inserts(Side s) const noexcept { return side_[idx(s)].far_inserts; }
  std::uint64_t reanchors(Side s) const noexcept { return side_[idx(s)].reanchors; }
  bool has_band(Side s) const noexcept { return side_[idx(s)].band != nullptr; }

  bool validate(std::string* why = nullptr) const {
    auto fail = [&](const char* m) {
      if (why) *why = m;
      return false;
    };
    for (Side s : {Side::Buy, Side::Sell}) {
      const SideState& st = side_[idx(s)];
      std::size_t active = 0;
      if (st.band) {
        for (std::size_t i = 0; i < BandTicks; ++i) {
          const bool nonempty = !st.band[i].q.empty();
          if (nonempty != st.bm.test(i)) return fail("band bitmap disagrees with occupancy");
          if (st.band[i].price != st.base + static_cast<Price>(i) * Tick) return fail("band slot price wrong");
          active += nonempty;
        }
        const std::size_t expect = s == Side::Buy ? st.bm.find_last() : st.bm.find_first();
        if (st.best != expect) return fail("cached band best stale");
      }
      if (active != st.band_active) return fail("band_active counter wrong");
      for (const auto& [k, l] : st.far) {
        if (l.q.empty()) return fail("empty level in fallback");
        if (key(s, l.price) != k) return fail("fallback key/price mismatch");
        if (st.band && l.price % Tick == 0 && l.price >= st.base && (l.price - st.base) / Tick < BandTicks)
          return fail("level in fallback that belongs in the band");
      }
    }
    return true;
  }

 private:
  struct SideState {
    std::unique_ptr<Level[]> band;
    HierBitmap bm{BandTicks};
    Price base = 0;
    std::size_t best = HierBitmap::npos;
    std::size_t band_active = 0;
    std::map<Price, Level> far;  // key(s, price): ascending iteration = best first
    std::uint32_t far_creates = 0;
    std::uint64_t far_inserts = 0, reanchors = 0;
  };

  static Price key(Side s, Price p) noexcept { return s == Side::Buy ? ~p : p; }

  static Level* band_slot(SideState& st, Price p) noexcept {
    if (!st.band || p < st.base || p % Tick != 0) return nullptr;
    const Price off = (p - st.base) / Tick;
    return off < BandTicks ? &st.band[off] : nullptr;
  }
  static bool in_band(const SideState& st, const Level& l) noexcept {
    return st.band && &l >= st.band.get() && &l < st.band.get() + BandTicks;
  }

  static Price center_base(Price p) noexcept {
    const Price half = (BandTicks / 2) * Tick;
    const Price lo = p >= half ? p - half : 0;
    return lo - lo % Tick;
  }

  void set_base(SideState& st, Price base) {
    st.base = base;
    for (std::uint32_t i = 0; i < BandTicks; ++i) {
      st.band[i] = Level();
      st.band[i].price = base + i * Tick;
    }
    st.bm.clear_all();
    st.best = HierBitmap::npos;
    st.band_active = 0;
  }

  void allocate_band(SideState& st, Price around) {
    st.band.reset(new Level[BandTicks]);
    set_base(st, center_base(around));
  }

  // Move the window so it is centred on `around`; every level keeps its contents.
  void reanchor(SideState& st, Side s, Price around) {
    ++st.reanchors;
    st.far_creates = 0;
    // 1. active band levels -> fallback
    for (std::size_t i = st.bm.find_first(); i != HierBitmap::npos; i = st.bm.find_next(i)) {
      Level moved = std::move(st.band[i]);
      const Price p = moved.price;
      st.far.emplace(key(s, p), std::move(moved));
    }
    // 2. new window
    set_base(st, center_base(around));
    // 3. fallback levels that now fit -> band
    for (auto it = st.far.begin(); it != st.far.end();) {
      const Price p = it->second.price;
      if (Level* slot = band_slot(st, p)) {
        const std::size_t i = static_cast<std::size_t>(slot - st.band.get());
        *slot = std::move(it->second);
        slot->price = p;
        st.bm.set(i);
        ++st.band_active;
        if (st.best == HierBitmap::npos || (s == Side::Buy ? i > st.best : i < st.best)) st.best = i;
        it = st.far.erase(it);
      } else {
        ++it;
      }
    }
  }

  Price min_, max_;
  SideState side_[2];
};

// Ready-made policies.
template <class L>
using TinyBandedLevels = BandedLevels<L, 1, 64>;     // exercises fallback + re-anchoring constantly (tests)
template <class L>
using ItchBandedLevels = BandedLevels<L, 100, 512>;  // 1-cent ticks (price units of 1/10000 $), +-$2.56 window

}  // namespace me
