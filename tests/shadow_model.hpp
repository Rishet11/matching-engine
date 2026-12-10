// Independent oracle for engine output: a "shadow book" built purely from the
// events an engine emits (never from the engine's internal state), which
// checks, for every command and every event:
//
//   * validation: rejects are exactly the ones the contract predicts, with the right reason
//   * price-time priority: each Fill's maker is live, on the opposite side, at the BEST
//     opposite price, and is the earliest-arrived (lowest rest order) order at that level;
//     the fill price is the maker's price; the taker's limit is respected
//   * the taker is fully worked: leftover quantity rests (limit/modify) or is cancelled with the
//     right reason (IOC/market), and nothing crossable is left behind
//   * the resting book is never crossed (checked at every Rested event)
//   * quantity conservation per order lifecycle: original = filled + resting + cancelled
//   * sequence numbers on Rested events are exactly 1, 2, 3, ...
//
// compare() additionally cross-checks an engine's introspection API (top of book,
// per-side resting quantity, order count, optionally the full depth) against the shadow.
#pragma once

#include <array>
#include <cstdio>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "me/events.hpp"
#include "me/types.hpp"

namespace me::test {

class ShadowModel {
 public:
  explicit ShadowModel(const EngineConfig& cfg) : cfg_(cfg) {}

  // Returns "" if the events are a valid outcome of `c` given the shadow state, else a description.
  std::string check(const Command& c, std::span<const Event> evs) {
    err_.clear();
    size_t i = 0;  // next unconsumed event
    auto want = [&](const Event& e) {  // expect exactly this event next
      if (i >= evs.size()) return fail("missing event " + to_string(e));
      if (!(evs[i] == e)) return fail("expected " + to_string(e) + " but got " + to_string(evs[i]));
      ++i;
      return true;
    };

    // --- validation (mirrors the contract in types.hpp) ---
    const bool is_new = c.type == CmdType::Limit || c.type == CmdType::Market || c.type == CmdType::Ioc;
    const bool market = c.type == CmdType::Market;
    auto find = [&](OrderId id) -> Ord* {
      auto it = live_.find(id);
      return it == live_.end() ? nullptr : &it->second;
    };
    if (is_new) {
      RejectReason why{};
      bool bad = true;
      if (c.id == kInvalidOrderId) why = RejectReason::InvalidId;
      else if (c.qty == 0) why = RejectReason::ZeroQty;
      else if (!market && (c.price < cfg_.min_price || c.price > cfg_.max_price)) why = RejectReason::BadPrice;
      else if (find(c.id)) why = RejectReason::DuplicateId;
      else bad = false;
      if (bad) {
        if (!want(Event::rejected(c.id, c.price, c.qty, why))) return err_;
        return finish(evs, i);
      }
    } else if (c.type == CmdType::Cancel) {
      Ord* o = c.id == kInvalidOrderId ? nullptr : find(c.id);
      if (!o) {
        if (!want(Event::rejected(c.id, 0, 0, RejectReason::UnknownId))) return err_;
        return finish(evs, i);
      }
      if (!want(Event::cancelled(c.id, o->side, o->price, o->remaining, CancelReason::User))) return err_;
      cancel_live(c.id);
      return finish(evs, i);
    } else {  // Modify
      Ord* o = c.id == kInvalidOrderId ? nullptr : find(c.id);
      RejectReason why{};
      bool bad = true;
      if (!o) why = RejectReason::UnknownId;
      else if (c.qty == 0) why = RejectReason::ZeroQty;
      else if (c.price < cfg_.min_price || c.price > cfg_.max_price) why = RejectReason::BadPrice;
      else bad = false;
      if (bad) {
        if (!want(Event::rejected(c.id, c.price, c.qty, why))) return err_;
        return finish(evs, i);
      }
    }

    // --- taker setup ---
    Side side = c.side;
    if (c.type == CmdType::Modify) {
      Ord* o = find(c.id);
      side = o->side;
      if (!want(Event::cancelled(c.id, o->side, o->price, o->remaining, CancelReason::Replaced))) return err_;
      cancel_live(c.id);
    }
    const bool limit_bound = c.type != CmdType::Market;
    Qty left = c.qty;  // taker's remaining quantity
    Qty taker_filled = 0;

    // --- fills: each must hit the best opposite level, earliest order first ---
    while (i < evs.size() && evs[i].type == EventType::Fill) {
      const Event& f = evs[i];
      if (f.id != c.id || f.side != side) return bad("fill has wrong taker id/side: " + to_string(f));
      if (f.qty == 0) return bad("zero-qty fill");
      if (side == Side::Buy ? asks_.empty() : bids_.empty())
        return bad("fill against an empty opposite side: " + to_string(f));
      Level& lvl = (side == Side::Buy) ? asks_.begin()->second : bids_.begin()->second;
      const Price best = (side == Side::Buy) ? asks_.begin()->first : bids_.begin()->first;
      if (f.price != best) return bad("fill not at best opposite price (best=" + std::to_string(best) + "): " + to_string(f));
      if (limit_bound && (side == Side::Buy ? best > c.price : best < c.price))
        return bad("fill violates taker limit price: " + to_string(f));
      const OrderId first = lvl.q.begin()->second;
      if (f.maker_id != first)
        return bad("price-time priority violated: earliest at level is " + std::to_string(first) + ": " + to_string(f));
      Ord& m = live_.at(first);
      if (f.qty > m.remaining || f.qty > left) return bad("fill larger than maker/taker remaining: " + to_string(f));
      m.remaining -= f.qty;
      m.filled += f.qty;
      lvl.qty -= f.qty;
      left -= f.qty;
      taker_filled += f.qty;
      if (!conserved(m)) return bad("conservation broken for maker " + std::to_string(first));
      if (m.remaining == 0) {
        lvl.q.erase(m.rank);
        const Price px = m.price;
        const Side ms = m.side;
        live_.erase(first);
        if (lvl.q.empty()) book_erase(ms, px);
      }
      ++i;
    }

    // --- taker terminal event ---
    auto terminal_ok = true;
    if (left == 0) {
      // fully filled: nothing else may follow
    } else if (c.type == CmdType::Limit || c.type == CmdType::Modify) {
      if (!want(Event::rested(c.id, side, c.price, left, last_seq_ + 1))) return err_;
      ++last_seq_;
      Ord o;
      o.side = side;
      o.price = c.price;
      o.remaining = left;
      o.original = c.qty;
      o.filled = taker_filled;
      o.rank = ++rank_;
      if (!conserved(o)) return bad("conservation broken for new resting order");
      live_.emplace(c.id, o);
      Level& lv = side == Side::Buy ? bids_[c.price] : asks_[c.price];
      lv.q.emplace(o.rank, c.id);
      lv.qty += left;
      if (!bids_.empty() && !asks_.empty() && bids_.begin()->first >= asks_.begin()->first)
        return bad("book crossed after " + to_string(Event::rested(c.id, side, c.price, left, last_seq_)));
    } else if (c.type == CmdType::Ioc) {
      if (!want(Event::cancelled(c.id, side, c.price, left, CancelReason::IocRemainder))) return err_;
      terminal_ok = remainder_uncrossable(side, true, c.price);
    } else {
      if (!want(Event::cancelled(c.id, side, 0, left, CancelReason::MarketRemainder))) return err_;
      terminal_ok = remainder_uncrossable(side, false, 0);
    }
    if (!terminal_ok) return bad("engine stopped matching while liquidity remained crossable");
    return finish(evs, i);
  }

  // Cross-check an engine's introspection API against the shadow state.
  // light: top of book + order count only (cheap on every engine, run after every command).
  // full:  also per-side resting qty, complete depth, and membership of every live id.
  template <class Engine>
  std::string compare(const Engine& e, bool full) const {
    TopOfBook st = top();
    TopOfBook et = e.top();
    if (!(st == et)) return "top of book mismatch: " + fmt(et) + " (engine) vs " + fmt(st) + " (shadow)";
    if (et.has_bid && et.has_ask && et.bid >= et.ask) return "engine book crossed: " + fmt(et);
    if (e.order_count() != live_.size())
      return "order count mismatch: engine " + std::to_string(e.order_count()) + " vs shadow " + std::to_string(live_.size());
    if (full) {
      for (Side s : {Side::Buy, Side::Sell}) {
        QtyTotal sq = 0;
        if (s == Side::Buy) for (const auto& [p, lv] : bids_) sq += lv.qty;
        else for (const auto& [p, lv] : asks_) sq += lv.qty;
        if (e.resting_qty(s) != sq)
          return "resting qty mismatch on " + std::string(s == Side::Buy ? "bid" : "ask") + ": engine " +
                 std::to_string(e.resting_qty(s)) + " vs shadow " + std::to_string(sq);
      }
      for (Side s : {Side::Buy, Side::Sell}) {
        std::vector<std::array<std::uint64_t, 3>> got, exp;
        e.for_each_level(s, [&](Price p, QtyTotal q, std::size_t n) { got.push_back({p, q, n}); });
        if (s == Side::Buy)
          for (const auto& [p, lv] : bids_) exp.push_back({p, lv.qty, lv.q.size()});
        else
          for (const auto& [p, lv] : asks_) exp.push_back({p, lv.qty, lv.q.size()});
        if (got != exp) return std::string("depth mismatch on ") + (s == Side::Buy ? "bids" : "asks");
      }
      for (const auto& [id, o] : live_)
        if (!e.contains(id)) return "engine lost live order " + std::to_string(id);
    }
    return {};
  }

  TopOfBook top() const {
    TopOfBook t;
    if (!bids_.empty()) {
      t.has_bid = true;
      t.bid = bids_.begin()->first;
      t.bid_qty = bids_.begin()->second.qty;
    }
    if (!asks_.empty()) {
      t.has_ask = true;
      t.ask = asks_.begin()->first;
      t.ask_qty = asks_.begin()->second.qty;
    }
    return t;
  }
  std::size_t live_count() const { return live_.size(); }
  Seq last_seq() const { return last_seq_; }
  // Lifetime totals used for the global conservation identity in tests.
  std::uint64_t total_cancelled_qty() const { return total_cancelled_; }

 private:
  struct Ord {
    Side side = Side::Buy;
    Price price = 0;
    Qty remaining = 0;
    Qty original = 0;
    Qty filled = 0;
    Qty cancelled = 0;
    std::uint64_t rank = 0;  // arrival order among resting orders (assigned by the shadow itself)
  };
  struct Level {
    QtyTotal qty = 0;
    std::map<std::uint64_t, OrderId> q;  // rank -> id; begin() = time priority head
  };
  using BidBook = std::map<Price, Level, std::greater<Price>>;
  using AskBook = std::map<Price, Level>;

  static bool conserved(const Ord& o) { return o.original == o.filled + o.remaining + o.cancelled; }

  static std::string fmt(const TopOfBook& t) {
    char b[160];
    std::snprintf(b, sizeof b, "{bid %s%u x%llu ask %s%u x%llu}", t.has_bid ? "" : "-", t.bid,
                  (unsigned long long)t.bid_qty, t.has_ask ? "" : "-", t.ask, (unsigned long long)t.ask_qty);
    return b;
  }

  std::string bad(std::string m) {
    fail(std::move(m));
    return err_;
  }
  bool fail(std::string m) {
    if (err_.empty()) err_ = std::move(m);
    return false;
  }
  std::string finish(std::span<const Event> evs, size_t consumed) {
    if (!err_.empty()) return err_;
    if (consumed != evs.size()) return "unexpected extra event: " + to_string(evs[consumed]);
    return {};
  }

  // After an IOC/market remainder is cancelled, nothing on the opposite side may still be crossable.
  bool remainder_uncrossable(Side side, bool bounded, Price limit) const {
    if (side == Side::Buy) return asks_.empty() || (bounded && asks_.begin()->first > limit);
    return bids_.empty() || (bounded && bids_.begin()->first < limit);
  }

  // Removes a live order as cancelled (all its remaining quantity), keeping the shadow book consistent.
  void cancel_live(OrderId id) {
    Ord& o = live_.at(id);
    const Side s = o.side;
    const Price p = o.price;
    Level& lv = s == Side::Buy ? bids_.at(p) : asks_.at(p);
    const Qty rem = o.remaining;
    o.cancelled += rem;
    o.remaining = 0;
    total_cancelled_ += rem;
    if (!conserved(o)) fail("conservation broken at cancel of order " + std::to_string(id));
    lv.q.erase(o.rank);
    lv.qty -= rem;
    live_.erase(id);
    if (lv.q.empty()) book_erase(s, p);
  }

  void book_erase(Side s, Price p) {
    if (s == Side::Buy) bids_.erase(p);
    else asks_.erase(p);
  }

  EngineConfig cfg_;
  std::unordered_map<OrderId, Ord> live_;
  BidBook bids_;
  AskBook asks_;
  std::uint64_t rank_ = 0;
  Seq last_seq_ = 0;
  std::uint64_t total_cancelled_ = 0;
  std::string err_;
};

}  // namespace me::test
