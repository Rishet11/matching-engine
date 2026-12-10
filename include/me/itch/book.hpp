// ITCH book maintenance: rebuilds the displayed order book per stock from the
// order-affecting message types. Unlike the matching engine there is NO matching
// here - ITCH is a post-match feed, adds never cross, and executions arrive as
// explicit E/C messages that reduce a specific resting order:
//
//   A/F  add order             -> append to the FIFO at (stock, side, price)
//   E    order executed        -> reduce `shares` of order `ref` (remove at zero)
//   C    executed with price   -> same reduction (the execution price is only informational)
//   X    order cancel          -> partial reduce
//   D    order delete          -> remove
//   U    order replace         -> remove old ref, add new ref with new shares/price; side and
//                                 stock are inherited from the old order; priority is lost
//   P/Q/B and everything else do not touch the displayed book.
//
// It reuses the engine's storage building blocks (level store policy, order queue +
// node allocator, id map), so the ablation variants apply to ITCH as well. Because the
// feed has ~9,000 stocks and uint32 prices, levels use MapLevels or BandedLevels (not a
// dense array). Order refs are global across stocks, so one id map serves all books and
// each node carries its stock locate in `tag`.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "me/matcher.hpp"  // StoragePolicy
#include "me/storage/banded_levels.hpp"
#include "me/types.hpp"

namespace me::itch {

struct BookAnomalies {
  std::uint64_t duplicate_ref = 0;     // add with a ref that is already live
  std::uint64_t unknown_ref = 0;       // E/C/X/D/U naming a ref that is not live
  std::uint64_t over_reduce = 0;       // E/C/X for more shares than remained (order removed)
  std::uint64_t zero_shares_add = 0;   // add with zero shares (ignored)
  std::uint64_t crossed_adds = 0;      // add that crossed the opposite best at insertion (informational)
  std::uint64_t total() const { return duplicate_ref + unknown_ref + over_reduce + zero_shares_add; }
};

struct SymbolSummary {
  TopOfBook top;
  std::uint64_t orders = 0;
  QtyTotal bid_shares = 0, ask_shares = 0;
  std::uint64_t bid_levels = 0, ask_levels = 0;
};

template <class S>
class ItchBook {
 public:
  using Node = typename S::Node;
  using Handle = typename S::Handle;
  using Level = typename S::Level;
  using Levels = typename S::Levels;

  explicit ItchBook(std::size_t expected_orders) : ctx_(expected_orders), ids_(expected_orders), books_(65536) {}

  bool add(std::uint64_t ref, std::uint16_t locate, Side side, Price price, Qty shares) {
    if (shares == 0) {
      ++anomalies_.zero_shares_add;
      return false;
    }
    if (ref == kInvalidOrderId || ids_.find(ref)) {
      ++anomalies_.duplicate_ref;
      return false;
    }
    Levels& lv = levels(locate);
    Level& lvl = lv.get(side, price);
    const bool was_empty = lvl.q.empty();
    OrderNode d;
    d.id = ref;
    d.qty = shares;
    d.price = price;
    d.side = side;
    d.tag = locate;
    Handle h = lvl.q.push_back(ctx_, d);
    if (was_empty) lv.activate(side, lvl);
    lvl.total += shares;
    ids_.insert(ref, h);
    ++live_;
    if (live_ > peak_live_) peak_live_ = live_;
    ++adds_;
    const Level* opp = lv.best(opposite(side));
    if (opp && (side == Side::Buy ? opp->price <= price : opp->price >= price)) ++anomalies_.crossed_adds;
    return true;
  }

  // E / C / X: remove `shares` from order `ref`; the order disappears when nothing is left.
  bool reduce(std::uint64_t ref, Qty shares) {
    Handle* hp = ref == kInvalidOrderId ? nullptr : ids_.find(ref);
    if (!hp) {
      ++anomalies_.unknown_ref;
      return false;
    }
    Node& n = **hp;
    if (shares >= n.qty) {
      if (shares > n.qty) ++anomalies_.over_reduce;
      remove_node(*hp);
      return true;
    }
    n.qty -= shares;
    Level& lvl = levels(n.tag).get(n.side, n.price);
    lvl.total -= shares;
    return true;
  }

  // D
  bool remove(std::uint64_t ref) {
    Handle* hp = ref == kInvalidOrderId ? nullptr : ids_.find(ref);
    if (!hp) {
      ++anomalies_.unknown_ref;
      return false;
    }
    remove_node(*hp);
    return true;
  }

  // U
  bool replace(std::uint64_t old_ref, std::uint64_t new_ref, Qty shares, Price price) {
    Handle* hp = old_ref == kInvalidOrderId ? nullptr : ids_.find(old_ref);
    if (!hp) {
      ++anomalies_.unknown_ref;
      return false;
    }
    const Side side = (**hp).side;
    const std::uint16_t locate = (**hp).tag;
    remove_node(*hp);
    return add(new_ref, locate, side, price, shares);
  }

  bool has_book(std::uint16_t locate) const { return books_[locate] != nullptr; }
  const Levels* book(std::uint16_t locate) const { return books_[locate].get(); }

  TopOfBook top(std::uint16_t locate) const {
    TopOfBook t;
    const Levels* lv = books_[locate].get();
    if (!lv) return t;
    if (const Level* b = lv->best(Side::Buy)) {
      t.has_bid = true;
      t.bid = b->price;
      t.bid_qty = b->total;
    }
    if (const Level* a = lv->best(Side::Sell)) {
      t.has_ask = true;
      t.ask = a->price;
      t.ask_qty = a->total;
    }
    return t;
  }

  SymbolSummary summarize(std::uint16_t locate) const {
    SymbolSummary s;
    s.top = top(locate);
    const Levels* lv = books_[locate].get();
    if (!lv) return s;
    lv->for_each(Side::Buy, [&](const Level& l) {
      ++s.bid_levels;
      s.bid_shares += l.total;
      s.orders += l.q.count();
    });
    lv->for_each(Side::Sell, [&](const Level& l) {
      ++s.ask_levels;
      s.ask_shares += l.total;
      s.orders += l.q.count();
    });
    return s;
  }

  std::uint64_t live_orders() const { return live_; }
  std::uint64_t peak_live_orders() const { return peak_live_; }
  std::uint64_t adds() const { return adds_; }
  const BookAnomalies& anomalies() const { return anomalies_; }
  std::size_t growth_events() const { return ctx_.growth_count() + ids_.growth_count(); }

  // Levels held in the fallback map / band, summed over all books (only meaningful for BandedLevels).
  template <class F>
  void for_each_book(F&& f) const {
    for (std::size_t i = 0; i < books_.size(); ++i)
      if (books_[i]) f(static_cast<std::uint16_t>(i), *books_[i]);
  }

  ~ItchBook() {
    if constexpr (S::Ctx::kDrain) {
      for (auto& b : books_) {
        if (!b) continue;
        for (Side s : {Side::Buy, Side::Sell})
          while (Level* l = b->best(s)) {
            while (!l->q.empty()) l->q.pop_front(ctx_);
            b->release(s, *l);
          }
      }
    }
  }

 private:
  Levels& levels(std::uint16_t locate) {
    auto& p = books_[locate];
    if (!p) p = std::make_unique<Levels>(EngineConfig{0, ~Price{0}, 0});
    return *p;
  }

  void remove_node(Handle h) {
    Node& n = *h;
    const Side side = n.side;
    const Price price = n.price;
    const Qty qty = n.qty;
    Levels& lv = levels(n.tag);
    Level& lvl = lv.get(side, price);
    lvl.total -= qty;
    ids_.erase(n.id);
    lvl.q.erase(ctx_, h);
    if (lvl.q.empty()) lv.release(side, lvl);
    --live_;
  }

  typename S::Ctx ctx_;
  typename S::IdMap ids_;
  std::vector<std::unique_ptr<Levels>> books_;
  std::uint64_t live_ = 0, peak_live_ = 0, adds_ = 0;
  BookAnomalies anomalies_;
};

// ITCH storage variants for the ablation (levels: map vs banded array; the rest as in the engine ablation).
using ItchVariantA = ItchBook<StoragePolicy<MapLevels, StdListQueue, StdIdMap>>;
using ItchVariantB = ItchBook<StoragePolicy<ItchBandedLevels, StdListQueue, StdIdMap>>;
using ItchVariantC = ItchBook<StoragePolicy<ItchBandedLevels, IntrusiveQueue<NewDeleteAlloc>, StdIdMap>>;
using ItchVariantD = ItchBook<StoragePolicy<ItchBandedLevels, IntrusiveQueue<PoolAlloc>, StdIdMap>>;
using ItchVariantE = ItchBook<StoragePolicy<ItchBandedLevels, IntrusiveQueue<PoolAlloc>, FlatIdMap>>;

}  // namespace me::itch
