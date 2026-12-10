// Seeded synthetic order-flow generator.
//
// A latent mid price random-walks inside the engine's price band; limit orders
// are placed around it with a heavy-tailed offset distribution (so the book is
// dense near the touch and thin far away), a fraction cross the spread, and
// cancels/modifies target orders that are really live (tracked through the
// engine's own events via observe()), plus a few percent aimed at stale ids so
// the unknown-id paths are exercised. All randomness is integer-only, so a
// (config, seed) pair yields the identical stream on any platform.
//
// Default mix: 50% limit, 25% cancel, 10% modify, 10% market, 5% IOC. A soft
// controller keeps the number of resting orders between target_live/8 and
// target_live (it converts a few cancels<->limits), so the book neither
// empties nor grows without bound over multi-million-order streams.
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

#include "me/events.hpp"
#include "me/rng.hpp"
#include "me/types.hpp"

namespace me {

struct GenConfig {
  std::uint64_t seed = 1;
  Price min_price = 1;
  Price max_price = 20000;
  Price mid_start = 10000;
  double w_limit = 0.50, w_cancel = 0.25, w_modify = 0.10, w_market = 0.10, w_ioc = 0.05;
  std::uint32_t target_live = 10000;  // soft upper bound on resting orders (equilibrium is ~1/3 of it)
  double p_aggressive = 0.08;         // share of limit orders priced through the spread
  double p_big_market = 0.0005;        // share of market orders sized to sweep (and often exhaust) the opposite side
  double p_stale = 0.03;              // share of cancel/modify aimed at a (probably) dead id
  double p_invalid = 0.0;             // share of deliberately invalid commands (zero qty, bad price, dup id, reserved id)
  std::uint32_t walk_margin = 300;    // mid stays this far from the band edges
  std::uint32_t offset_mult = 1;      // widens the order-price distribution (book spread over more levels)
  std::uint32_t walk_permille = 5;    // probability (per mille) per command of a +1 tick mid move (same for -1)
};

// by_op is indexed [limit, cancel, modify, market, ioc].
struct GenStats {
  std::uint64_t by_op[5] = {};
  std::uint64_t invalid_injected = 0;
  std::uint64_t stale_injected = 0;
  std::size_t max_live = 0;
  std::uint64_t sum_live = 0;
  std::uint64_t commands = 0;
};

class SyntheticGenerator {
 public:
  explicit SyntheticGenerator(const GenConfig& cfg)
      : cfg_(cfg), rng_(cfg.seed), mid_(cfg.mid_start) {
    const double total = cfg.w_limit + cfg.w_cancel + cfg.w_modify + cfg.w_market + cfg.w_ioc;
    double acc = 0;
    const double w[5] = {cfg.w_limit, cfg.w_cancel, cfg.w_modify, cfg.w_market, cfg.w_ioc};
    for (int i = 0; i < 5; ++i) {
      acc += w[i] / total;
      cum_[i] = Rng::threshold_for(acc);
    }
    cum_[4] = 0xFFFFFFFFu;
    t_aggr_ = Rng::threshold_for(cfg.p_aggressive);
    t_stale_ = Rng::threshold_for(cfg.p_stale);
    t_big_ = Rng::threshold_for(cfg.p_big_market);
    t_invalid_ = Rng::threshold_for(cfg.p_invalid);
    walk_up_ = cfg.walk_permille;
    pos_.push_back(kNone);  // id 0 unused: ids start at 1
  }

  // Next command of the stream. Call observe() with the engine's events for it
  // before asking for the next one.
  Command next() {
    walk();
    ++stats_.commands;
    stats_.sum_live += live_.size();
    if (t_invalid_ && rng_.chance(t_invalid_)) {
      ++stats_.invalid_injected;
      return invalid();
    }
    unsigned op = pick_op();
    const std::size_t nlive = live_.size();
    if (op == kLimit && nlive > cfg_.target_live) op = kCancel;
    if (op == kCancel && nlive < cfg_.target_live / 8) op = kLimit;
    if ((op == kCancel || op == kModify) && nlive == 0) op = kLimit;
    ++stats_.by_op[op];
    // NB: every random draw is its own statement; function-argument evaluation order is
    // unspecified in C++ and would make the stream compiler-dependent.
    switch (op) {
      case kLimit: {
        const OrderId id = new_id();
        const Side s = side();
        const Price p = limit_price_for(s);
        const Qty q = limit_qty();
        return Command::limit(id, s, p, q);
      }
      case kCancel: return Command::cancel(pick_target());
      case kModify: return modify();
      case kMarket: {
        const OrderId id = new_id();
        const Side s = side();
        const Qty q = market_qty();
        return Command::market(id, s, q);
      }
      default: {
        const OrderId id = new_id();
        const Side s = side();
        const Price p = ioc_price(s);
        const Qty q = limit_qty();
        return Command::ioc(id, s, p, q);
      }
    }
  }

  // Feed back the events produced for the command returned by the last next().
  void observe(std::span<const Event> evs) {
    for (const Event& e : evs) observe(e);
  }
  void observe(const Event& e) {
    switch (e.type) {
      case EventType::Rested: add(e.id, e.side, e.price, e.qty); break;
      case EventType::Fill: {
        const std::uint32_t p = slot(e.maker_id);
        if (p == kNone) break;
        LiveRec& r = live_[p];
        if (e.qty >= r.qty) remove_at(p);
        else r.qty -= e.qty;
        break;
      }
      case EventType::Cancelled: {
        const std::uint32_t p = slot(e.id);
        if (p != kNone) remove_at(p);
        break;
      }
      case EventType::Rejected: break;
    }
    if (live_.size() > stats_.max_live) stats_.max_live = live_.size();
  }

  std::size_t live_count() const noexcept { return live_.size(); }
  Price mid() const noexcept { return static_cast<Price>(mid_); }
  const GenStats& stats() const noexcept { return stats_; }

 private:
  static constexpr std::uint32_t kNone = ~std::uint32_t{0};
  enum Op : unsigned { kLimit = 0, kCancel = 1, kModify = 2, kMarket = 3, kIoc = 4 };
  struct LiveRec {
    OrderId id;
    Price price;
    Qty qty;
    Side side;
  };

  unsigned pick_op() {
    const std::uint32_t r = rng_.next32();
    unsigned op = 0;
    while (r >= cum_[op]) ++op;
    return op;
  }

  void walk() {
    const std::uint32_t r = rng_.below(1000);
    if (r < walk_up_) ++mid_;
    else if (r < 2 * walk_up_) --mid_;
    const std::int64_t lo = static_cast<std::int64_t>(cfg_.min_price) + cfg_.walk_margin;
    const std::int64_t hi = static_cast<std::int64_t>(cfg_.max_price) - cfg_.walk_margin;
    if (hi <= lo) {
      mid_ = (static_cast<std::int64_t>(cfg_.min_price) + cfg_.max_price) / 2;
      return;
    }
    if (mid_ < lo) mid_ = lo;
    if (mid_ > hi) mid_ = hi;
  }

  OrderId new_id() { return next_id_++; }
  Side side() { return (rng_.next() & 1) ? Side::Buy : Side::Sell; }

  // Heavy-tailed non-negative tick offset: mostly within a few ticks of the touch, occasionally far.
  std::int64_t offset() {
    const std::uint32_t r = rng_.below(100);
    const unsigned scale = r < 70 ? 3 : (r < 95 ? 12 : 48);
    return (static_cast<std::int64_t>(rng_.geometric(8)) * scale + rng_.below(scale)) * cfg_.offset_mult;
  }

  Price clamp(std::int64_t p) const {
    if (p < cfg_.min_price) p = cfg_.min_price;
    if (p > cfg_.max_price) p = cfg_.max_price;
    return static_cast<Price>(p);
  }

  Price limit_price_for(Side s) {
    const bool aggr = rng_.chance(t_aggr_);
    const std::int64_t off = offset();
    if (s == Side::Buy) return clamp(aggr ? mid_ + off / 2 : mid_ - 1 - off);
    return clamp(aggr ? mid_ - off / 2 : mid_ + 1 + off);
  }
  Price ioc_price(Side s) {
    const std::int64_t off = static_cast<std::int64_t>(rng_.below(6));
    return clamp(s == Side::Buy ? mid_ + off : mid_ - off);
  }

  Qty limit_qty() {
    if (rng_.below(100) < 15) return 1 + rng_.below(99);  // odd lot
    return 100 * (1 + rng_.geometric(6));
  }
  // Market-order size is scaled by how full the book is relative to target_live/2 (clamped to
  // [0.2, 5]). That is a restoring force: a fat book is eaten faster, a thin one more slowly, so
  // the resting-order count settles inside the controller's band without distorting the op mix.
  Qty market_qty() {
    if (rng_.chance(t_big_)) return static_cast<Qty>((live_.size() + 10) * (60 + rng_.below(120)));
    const std::uint64_t base = 100 * (1 + rng_.geometric(5) + rng_.geometric(3));  // ~100 * 3
    std::uint64_t scaled = base * live_.size() * 2 / (cfg_.target_live ? cfg_.target_live : 1);
    scaled = std::clamp<std::uint64_t>(scaled, base / 5 + 1, base * 5);
    return static_cast<Qty>(scaled);
  }

  OrderId stale_id() {
    ++stats_.stale_injected;
    if (rng_.below(10) == 0) return next_id_ + rng_.below(1000);  // never issued
    return 1 + rng_.next() % (next_id_ > 1 ? next_id_ - 1 : 1);   // issued earlier; very likely dead by now
  }

  OrderId pick_target() {
    if (rng_.chance(t_stale_)) return stale_id();
    return live_[rng_.below(static_cast<std::uint32_t>(live_.size()))].id;
  }

  Command modify() {
    if (rng_.chance(t_stale_)) {
      const OrderId id = stale_id();
      const Price p = clamp(mid_);
      const Qty q = limit_qty();
      return Command::modify(id, p, q);
    }
    const LiveRec r = live_[rng_.below(static_cast<std::uint32_t>(live_.size()))];
    const std::uint32_t pr = rng_.below(100);
    Price np;
    if (pr < 40) np = r.price;  // same price (priority is still lost)
    else if (pr < 75) np = clamp(static_cast<std::int64_t>(r.price) + rng_.range(-5, 5));
    else np = limit_price_for(r.side);
    const std::uint32_t qr = rng_.below(100);
    Qty nq;
    if (qr < 40) nq = r.qty;
    else if (qr < 70) nq = r.qty > 1 ? 1 + rng_.below(r.qty) : 1;  // qty down
    else nq = limit_qty();
    return Command::modify(r.id, np, nq);
  }

  Command invalid() {
    const unsigned kind = rng_.below(7);
    const OrderId id = new_id();
    const Side s = side();
    const Price mid = clamp(mid_);
    switch (kind) {
      case 0: return Command::limit(id, s, mid, 0);  // zero qty
      case 1: return Command::ioc(id, s, mid, 0);
      case 2: return Command::market(id, s, 0);
      case 3: {  // price outside the band
        const bool low = (rng_.next() & 1) != 0;
        const Price bad = low ? 0 : cfg_.max_price + 1 + rng_.below(1000);
        const Qty q = limit_qty();
        return Command::limit(id, s, bad, q);
      }
      case 4: {  // duplicate of a live id (new-order commands of every kind)
        if (live_.empty()) return Command::limit(kInvalidOrderId, s, mid, 1);
        const LiveRec r = live_[rng_.below(static_cast<std::uint32_t>(live_.size()))];
        const unsigned how = rng_.below(3);
        const Qty q = limit_qty();
        if (how == 0) return Command::limit(r.id, s, mid, q);
        if (how == 1) return Command::ioc(r.id, r.side, mid, q);
        return Command::market(r.id, s, q);
      }
      case 5: {  // bad modify of a live order: zero qty or price outside the band
        if (live_.empty()) return Command::modify(kInvalidOrderId, mid, 1);
        const LiveRec r = live_[rng_.below(static_cast<std::uint32_t>(live_.size()))];
        return (rng_.next() & 1) ? Command::modify(r.id, r.price, 0) : Command::modify(r.id, 0, 10);
      }
      default: return (rng_.next() & 1) ? Command::limit(kInvalidOrderId, s, mid, 1) : Command::cancel(kInvalidOrderId);
    }
  }

  std::uint32_t slot(OrderId id) const { return id < pos_.size() ? pos_[id] : kNone; }

  void add(OrderId id, Side s, Price p, Qty q) {
    if (id >= pos_.size()) pos_.resize(id + 1, kNone);
    // A re-rest of an id that is already tracked (cannot happen: the engine cancels first) is replaced.
    if (pos_[id] != kNone) remove_at(pos_[id]);
    pos_[id] = static_cast<std::uint32_t>(live_.size());
    live_.push_back({id, p, q, s});
  }
  void remove_at(std::uint32_t p) {
    pos_[live_[p].id] = kNone;
    if (p != live_.size() - 1) {
      live_[p] = live_.back();
      pos_[live_[p].id] = p;
    }
    live_.pop_back();
  }

  GenConfig cfg_;
  Rng rng_;
  std::int64_t mid_;
  OrderId next_id_ = 1;
  std::uint32_t cum_[5] = {};
  std::uint32_t t_aggr_ = 0, t_stale_ = 0, t_invalid_ = 0, t_big_ = 0, walk_up_ = 0;
  std::vector<LiveRec> live_;
  std::vector<std::uint32_t> pos_;
  GenStats stats_;
};

// Generates `n` commands by running them through `engine` (any engine type) to keep the live
// set in sync, and returns the stream for replay elsewhere. Also reports max resting orders.
template <class Engine>
std::vector<Command> generate_stream(const GenConfig& cfg, std::size_t n, Engine& engine, GenStats* stats_out = nullptr) {
  SyntheticGenerator gen(cfg);
  std::vector<Command> out;
  out.reserve(n);
  RecordingSink sink;
  for (std::size_t i = 0; i < n; ++i) {
    const Command c = gen.next();
    sink.clear();
    engine.process(c, sink);
    gen.observe(sink.events);
    out.push_back(c);
  }
  if (stats_out) *stats_out = gen.stats();
  return out;
}

}  // namespace me
