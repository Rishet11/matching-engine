// Naive reference matching engine.
//
// Deliberately simple and *independent* of the optimized engines (it shares no
// storage or matching code with them): std::map price levels, std::list FIFO
// queues, std::unordered_map order-id index. It exists to define correct
// behaviour for the differential tests and to be the "naive" baseline in the
// benchmarks. Semantics are documented in types.hpp.
#pragma once

#include <functional>
#include <list>
#include <map>
#include <string>
#include <unordered_map>

#include "me/events.hpp"
#include "me/types.hpp"

namespace me {

class ReferenceEngine {
 public:
  explicit ReferenceEngine(EngineConfig cfg = {}) : cfg_(cfg) {}

  template <class Sink>
  void process(const Command& c, Sink& sink) {
    switch (c.type) {
      case CmdType::Limit:
      case CmdType::Ioc:
      case CmdType::Market: new_order(c, sink); break;
      case CmdType::Cancel: cancel(c, sink); break;
      case CmdType::Modify: modify(c, sink); break;
    }
  }

  // ---- introspection (same API on every engine) ----
  TopOfBook top() const {
    TopOfBook t;
    if (!bids_.empty()) {
      t.has_bid = true;
      t.bid = bids_.begin()->first;
      t.bid_qty = level_qty(bids_.begin()->second);
    }
    if (!asks_.empty()) {
      t.has_ask = true;
      t.ask = asks_.begin()->first;
      t.ask_qty = level_qty(asks_.begin()->second);
    }
    return t;
  }
  QtyTotal resting_qty(Side s) const {
    QtyTotal total = 0;
    if (s == Side::Buy) {
      for (const auto& [p, q] : bids_) total += level_qty(q);
    } else {
      for (const auto& [p, q] : asks_) total += level_qty(q);
    }
    return total;
  }
  std::size_t order_count() const { return index_.size(); }
  bool contains(OrderId id) const { return index_.count(id) != 0; }
  // f(Price, QtyTotal, order_count), best price first.
  template <class F>
  void for_each_level(Side s, F&& f) const {
    if (s == Side::Buy) {
      for (const auto& [p, q] : bids_) f(p, level_qty(q), q.size());
    } else {
      for (const auto& [p, q] : asks_) f(p, level_qty(q), q.size());
    }
  }
  bool validate(std::string* why = nullptr) const {
    std::size_t n = 0;
    auto fail = [&](const char* m) { if (why) *why = m; return false; };
    for (const auto& [p, q] : bids_) {
      if (q.empty()) return fail("empty bid level");
      n += q.size();
      for (const auto& o : q) if (o.qty == 0) return fail("zero qty order");
    }
    for (const auto& [p, q] : asks_) {
      if (q.empty()) return fail("empty ask level");
      n += q.size();
      for (const auto& o : q) if (o.qty == 0) return fail("zero qty order");
    }
    if (n != index_.size()) return fail("index size mismatch");
    if (!bids_.empty() && !asks_.empty() && bids_.begin()->first >= asks_.begin()->first) return fail("crossed");
    return true;
  }

 private:
  struct Order {
    OrderId id;
    Qty qty;
  };
  using Queue = std::list<Order>;
  struct Loc {
    Side side;
    Price price;
    Queue::iterator it;
  };

  static QtyTotal level_qty(const Queue& q) {
    QtyTotal t = 0;
    for (const auto& o : q) t += o.qty;
    return t;
  }

  bool price_ok(Price p) const { return p >= cfg_.min_price && p <= cfg_.max_price; }

  // Matches `qty` of a taker against one side's book; returns the unfilled remainder.
  // `Book` is the *opposite* side's map; `crosses(level_price)` says whether the taker may trade there.
  template <class Book, class Crosses, class Sink>
  Qty sweep(Book& book, Crosses crosses, OrderId taker, Side taker_side, Qty qty, Sink& sink) {
    while (qty > 0 && !book.empty()) {
      auto lvl = book.begin();
      if (!crosses(lvl->first)) break;
      Queue& q = lvl->second;
      while (qty > 0 && !q.empty()) {
        Order& m = q.front();
        const Qty f = qty < m.qty ? qty : m.qty;
        sink.on_event(Event::fill(taker, m.id, taker_side, lvl->first, f));
        qty -= f;
        m.qty -= f;
        if (m.qty == 0) {
          index_.erase(m.id);
          q.pop_front();
        }
      }
      if (q.empty()) book.erase(lvl);
    }
    return qty;
  }

  template <class Sink>
  Qty match(Side side, Price limit, bool has_limit, OrderId id, Qty qty, Sink& sink) {
    if (side == Side::Buy) {
      return sweep(asks_, [&](Price p) { return !has_limit || p <= limit; }, id, side, qty, sink);
    }
    return sweep(bids_, [&](Price p) { return !has_limit || p >= limit; }, id, side, qty, sink);
  }

  template <class Sink>
  void rest(Side side, Price price, OrderId id, Qty qty, Sink& sink) {
    Queue* q = side == Side::Buy ? &bids_[price] : &asks_[price];
    q->push_back(Order{id, qty});
    index_[id] = Loc{side, price, std::prev(q->end())};
    sink.on_event(Event::rested(id, side, price, qty, ++seq_));
  }

  template <class Sink>
  void new_order(const Command& c, Sink& sink) {
    const bool is_market = c.type == CmdType::Market;
    if (c.id == kInvalidOrderId) return sink.on_event(Event::rejected(c.id, c.price, c.qty, RejectReason::InvalidId));
    if (c.qty == 0) return sink.on_event(Event::rejected(c.id, c.price, c.qty, RejectReason::ZeroQty));
    if (!is_market && !price_ok(c.price))
      return sink.on_event(Event::rejected(c.id, c.price, c.qty, RejectReason::BadPrice));
    if (index_.count(c.id)) return sink.on_event(Event::rejected(c.id, c.price, c.qty, RejectReason::DuplicateId));

    const Qty left = match(c.side, c.price, !is_market, c.id, c.qty, sink);
    if (left == 0) return;
    switch (c.type) {
      case CmdType::Limit: rest(c.side, c.price, c.id, left, sink); break;
      case CmdType::Ioc:
        sink.on_event(Event::cancelled(c.id, c.side, c.price, left, CancelReason::IocRemainder));
        break;
      default:
        sink.on_event(Event::cancelled(c.id, c.side, 0, left, CancelReason::MarketRemainder));
        break;
    }
  }

  // Removes a resting order from the book and the index; returns its data.
  Loc unlink(OrderId id, Qty* qty_out) {
    auto it = index_.find(id);
    Loc loc = it->second;
    *qty_out = loc.it->qty;
    if (loc.side == Side::Buy) {
      auto lvl = bids_.find(loc.price);
      lvl->second.erase(loc.it);
      if (lvl->second.empty()) bids_.erase(lvl);
    } else {
      auto lvl = asks_.find(loc.price);
      lvl->second.erase(loc.it);
      if (lvl->second.empty()) asks_.erase(lvl);
    }
    index_.erase(it);
    return loc;
  }

  template <class Sink>
  void cancel(const Command& c, Sink& sink) {
    if (!index_.count(c.id)) return sink.on_event(Event::rejected(c.id, 0, 0, RejectReason::UnknownId));
    Qty q = 0;
    Loc loc = unlink(c.id, &q);
    sink.on_event(Event::cancelled(c.id, loc.side, loc.price, q, CancelReason::User));
  }

  template <class Sink>
  void modify(const Command& c, Sink& sink) {
    auto it = index_.find(c.id);
    if (it == index_.end()) return sink.on_event(Event::rejected(c.id, c.price, c.qty, RejectReason::UnknownId));
    if (c.qty == 0) return sink.on_event(Event::rejected(c.id, c.price, c.qty, RejectReason::ZeroQty));
    if (!price_ok(c.price)) return sink.on_event(Event::rejected(c.id, c.price, c.qty, RejectReason::BadPrice));
    Qty old_qty = 0;
    Loc loc = unlink(c.id, &old_qty);
    sink.on_event(Event::cancelled(c.id, loc.side, loc.price, old_qty, CancelReason::Replaced));
    const Qty left = match(loc.side, c.price, true, c.id, c.qty, sink);
    if (left > 0) rest(loc.side, c.price, c.id, left, sink);
  }

  EngineConfig cfg_;
  std::map<Price, Queue, std::greater<Price>> bids_;
  std::map<Price, Queue> asks_;
  std::unordered_map<OrderId, Loc> index_;
  Seq seq_ = 0;
};

}  // namespace me
