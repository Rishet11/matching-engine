// The optimized matching engine, written once and parameterised over its
// storage so each design decision can be ablated independently:
//
//   Matcher<StoragePolicy<LevelsT, QueueP, IdMapT>>
//     LevelsT  price-level index      (MapLevels | ArrayLevels)
//     QueueP   per-level order list   (StdListQueue | IntrusiveQueue<NewDelete|Pool>)
//     IdMapT   order-id index         (StdIdMap | FlatIdMap)
//
// The matching/validation logic here is independent code from ReferenceEngine
// (different data structures, handle-based removal, running totals), so
// differential testing of the two is meaningful. Semantics: see types.hpp.
#pragma once

#include <algorithm>
#include <string>
#include <utility>

#include "me/events.hpp"
#include "me/storage/id_map.hpp"
#include "me/storage/levels.hpp"
#include "me/storage/order_queue.hpp"
#include "me/types.hpp"

namespace me {

template <template <class> class LevelsT, class QueueP, template <class> class IdMapT>
struct StoragePolicy {
  using Node = typename QueueP::Node;
  using Handle = typename QueueP::Handle;
  using Queue = typename QueueP::Queue;
  using Ctx = typename QueueP::Ctx;
  struct Level {
    Price price = 0;
    QtyTotal total = 0;  // aggregate resting quantity at this price
    Queue q;
  };
  using Levels = LevelsT<Level>;
  using IdMap = IdMapT<Handle>;
};

template <class S>
class Matcher {
 public:
  using Node = typename S::Node;
  using Handle = typename S::Handle;
  using Level = typename S::Level;

  explicit Matcher(const EngineConfig& cfg = {})
      : cfg_(cfg), levels_(cfg), ctx_(cfg.expected_orders), ids_(cfg.expected_orders) {}

  ~Matcher() {
    if constexpr (S::Ctx::kDrain) drain();
  }
  Matcher(const Matcher&) = delete;
  Matcher& operator=(const Matcher&) = delete;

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

  // ---- introspection ----
  TopOfBook top() const {
    TopOfBook t;
    if (const Level* b = levels_.best(Side::Buy)) {
      t.has_bid = true;
      t.bid = b->price;
      t.bid_qty = b->total;
    }
    if (const Level* a = levels_.best(Side::Sell)) {
      t.has_ask = true;
      t.ask = a->price;
      t.ask_qty = a->total;
    }
    return t;
  }
  QtyTotal resting_qty(Side s) const { return resting_[idx(s)]; }
  std::size_t order_count() const { return count_; }
  bool contains(OrderId id) const {
    return id != kInvalidOrderId && const_cast<Matcher*>(this)->ids_.find(id) != nullptr;
  }
  template <class F>
  void for_each_level(Side s, F&& f) const {
    levels_.for_each(s, [&](const Level& l) { f(l.price, l.total, l.q.count()); });
  }
  // Number of times a pool / hash map had to allocate after construction.
  std::size_t growth_events() const { return ctx_.growth_count() + ids_.growth_count(); }

  bool validate(std::string* why = nullptr) const {
    auto fail = [&](const char* m) {
      if (why) *why = m;
      return false;
    };
    if (!levels_.validate(why)) return false;
    std::size_t n = 0;
    for (Side s : {Side::Buy, Side::Sell}) {
      QtyTotal side_total = 0;
      bool ok = true;
      levels_.for_each(s, [&](const Level& l) {
        if (l.q.empty()) ok = false;
        QtyTotal sum = 0;
        l.q.for_each([&](const Node& node) {
          sum += node.qty;
          ++n;
          if (node.qty == 0 || node.price != l.price || node.side != s) ok = false;
          Handle* h = const_cast<Matcher*>(this)->ids_.find(node.id);
          if (!h || &**h != &node) ok = false;
        });
        if (sum != l.total) ok = false;
        side_total += sum;
      });
      if (!ok) return fail("level contents inconsistent (empty level / qty sum / node fields / id map)");
      if (side_total != resting_[idx(s)]) return fail("side total mismatch");
    }
    if (n != count_ || n != ids_.size()) return fail("order count mismatch");
    const Level* b = levels_.best(Side::Buy);
    const Level* a = levels_.best(Side::Sell);
    if (b && a && b->price >= a->price) return fail("book crossed");
    return true;
  }

 private:
  // Frees every node still resting (needed only when nodes come from plain new/delete).
  void drain() {
    for (Side s : {Side::Buy, Side::Sell}) {
      while (Level* l = levels_.best(s)) {
        while (!l->q.empty()) l->q.pop_front(ctx_);
        levels_.release(s, *l);
      }
    }
  }

  bool price_ok(Price p) const noexcept { return p >= cfg_.min_price && p <= cfg_.max_price; }

  template <class Sink>
  static void reject(Sink& sink, const Command& c, RejectReason r) {
    sink.on_event(Event::rejected(c.id, c.price, c.qty, r));
  }

  // Trades a taker against the opposite side while its limit allows; returns the unfilled qty.
  // For a buy `limit` is the max price it will pay, for a sell the min price it will accept
  // (market orders pass the most permissive bound).
  template <class Sink>
  Qty match(Side side, Price limit, OrderId id, Qty qty, Sink& sink) {
    const Side opp = opposite(side);
    const bool buy = side == Side::Buy;
    while (qty > 0) {
      Level* lvl = levels_.best(opp);
      if (!lvl) break;
      const Price px = lvl->price;
      if (buy ? px > limit : px < limit) break;
      do {
        Node& maker = lvl->q.front();
        const Qty f = std::min(qty, maker.qty);
        sink.on_event(Event::fill(id, maker.id, side, px, f));
        qty -= f;
        lvl->total -= f;
        resting_[idx(opp)] -= f;
        if (f == maker.qty) {
          ids_.erase(maker.id);
          lvl->q.pop_front(ctx_);
          --count_;
        } else {
          maker.qty -= f;
        }
      } while (qty > 0 && !lvl->q.empty());
      if (lvl->q.empty()) levels_.release(opp, *lvl);
    }
    return qty;
  }

  template <class Sink>
  void rest(Side s, Price p, OrderId id, Qty q, Sink& sink) {
    Level& lvl = levels_.get(s, p);
    const bool was_empty = lvl.q.empty();
    OrderNode d;
    d.id = id;
    d.qty = q;
    d.price = p;
    d.side = s;
    Handle h = lvl.q.push_back(ctx_, d);
    if (was_empty) levels_.activate(s, lvl);
    lvl.total += q;
    resting_[idx(s)] += q;
    ++count_;
    ids_.insert(id, h);
    sink.on_event(Event::rested(id, s, p, q, ++seq_));
  }

  template <class Sink>
  void new_order(const Command& c, Sink& sink) {
    const bool market = c.type == CmdType::Market;
    if (c.id == kInvalidOrderId) return reject(sink, c, RejectReason::InvalidId);
    if (c.qty == 0) return reject(sink, c, RejectReason::ZeroQty);
    if (!market && !price_ok(c.price)) return reject(sink, c, RejectReason::BadPrice);
    if (ids_.find(c.id)) return reject(sink, c, RejectReason::DuplicateId);

    const Price limit = market ? (c.side == Side::Buy ? ~Price{0} : Price{0}) : c.price;
    const Qty left = match(c.side, limit, c.id, c.qty, sink);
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

  struct Removed {
    Side side;
    Price price;
    Qty qty;
  };

  // Unlinks a resting order (queue, level totals, id index) and frees its node.
  Removed remove(Handle h) {
    Node& n = *h;
    const Removed r{n.side, n.price, n.qty};
    Level& lvl = levels_.get(r.side, r.price);
    lvl.total -= r.qty;
    resting_[idx(r.side)] -= r.qty;
    --count_;
    ids_.erase(n.id);
    lvl.q.erase(ctx_, h);
    if (lvl.q.empty()) levels_.release(r.side, lvl);
    return r;
  }

  template <class Sink>
  void cancel(const Command& c, Sink& sink) {
    Handle* hp = c.id == kInvalidOrderId ? nullptr : ids_.find(c.id);
    if (!hp) return sink.on_event(Event::rejected(c.id, 0, 0, RejectReason::UnknownId));
    const Removed r = remove(*hp);
    sink.on_event(Event::cancelled(c.id, r.side, r.price, r.qty, CancelReason::User));
  }

  template <class Sink>
  void modify(const Command& c, Sink& sink) {
    Handle* hp = c.id == kInvalidOrderId ? nullptr : ids_.find(c.id);
    if (!hp) return reject(sink, c, RejectReason::UnknownId);
    if (c.qty == 0) return reject(sink, c, RejectReason::ZeroQty);
    if (!price_ok(c.price)) return reject(sink, c, RejectReason::BadPrice);
    const Removed r = remove(*hp);
    sink.on_event(Event::cancelled(c.id, r.side, r.price, r.qty, CancelReason::Replaced));
    const Qty left = match(r.side, c.price, c.id, c.qty, sink);
    if (left > 0) rest(r.side, c.price, c.id, left, sink);
  }

  EngineConfig cfg_;
  typename S::Levels levels_;
  typename S::Ctx ctx_;
  typename S::IdMap ids_;
  QtyTotal resting_[2] = {0, 0};
  std::size_t count_ = 0;
  Seq seq_ = 0;
};

}  // namespace me
