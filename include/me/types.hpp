// Core value types shared by every engine in this repository.
//
// Engine semantics (the contract every engine must follow exactly; the
// differential tests compare complete event streams, so any deviation fails):
//
//  * One instrument, price-time priority, no self-trade prevention.
//  * Prices are unsigned integer ticks in [min_price, max_price] (EngineConfig).
//  * Command validation order:
//      new orders (Limit/Market/Ioc): InvalidId, ZeroQty, BadPrice (not for
//                                      Market), DuplicateId (id currently live)
//      Cancel: UnknownId
//      Modify: UnknownId, ZeroQty, BadPrice
//    A rejected command changes nothing (a rejected Modify leaves the original
//    order resting and keeps its time priority).
//  * Limit:  match against the opposite side while it crosses (buy: ask <= px,
//            sell: bid >= px), best price first, FIFO within a price. Fill
//            price is the resting (maker) order's price. Any remainder rests
//            (Rested event, new sequence number).
//  * Market: like Limit with no price bound; an unfilled remainder is
//            cancelled (Cancelled/MarketRemainder), never rests. A market order
//            against an empty book therefore yields one Cancelled event for its
//            full quantity.
//  * Ioc:    limit price bound, remainder cancelled (Cancelled/IocRemainder).
//  * Cancel: removes a live order, emits Cancelled/User with the remaining qty.
//  * Modify: cancel-replace. The old order is removed first (Cancelled/Replaced
//            with its remaining qty), then the new (price, qty) is processed as
//            a brand-new Limit order with the same id and side: it may cross
//            and trade, and any remainder rests at the BACK of its level with a
//            new sequence number. Time priority is ALWAYS lost, even when only
//            the quantity is reduced or the price is unchanged.
//  * "Live" means resting in the book. Ids of filled/cancelled orders may be
//    reused. The id 0xFFFF...FFFF is reserved (sentinel in the flat hash map).
#pragma once

#include <cstddef>
#include <cstdint>

namespace me {

using OrderId = std::uint64_t;
using Price = std::uint32_t;   // integer ticks (ITCH: 1/10000 dollar)
using Qty = std::uint32_t;
using QtyTotal = std::uint64_t;  // aggregate quantity of a level / side
using Seq = std::uint64_t;       // time-priority sequence number (1, 2, 3, ...)

inline constexpr OrderId kInvalidOrderId = ~OrderId{0};

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

constexpr Side opposite(Side s) noexcept { return s == Side::Buy ? Side::Sell : Side::Buy; }
constexpr std::size_t idx(Side s) noexcept { return static_cast<std::size_t>(s); }

enum class CmdType : std::uint8_t { Limit = 0, Market = 1, Ioc = 2, Cancel = 3, Modify = 4 };

// One input to an engine. Field use by type:
//   Limit/Ioc: id, side, price, qty     Market: id, side, qty
//   Cancel:    id                       Modify: id, price (new), qty (new)
struct Command {
  OrderId id = 0;
  Price price = 0;
  Qty qty = 0;
  CmdType type = CmdType::Limit;
  Side side = Side::Buy;

  static constexpr Command limit(OrderId id, Side s, Price p, Qty q) noexcept {
    return {id, p, q, CmdType::Limit, s};
  }
  static constexpr Command market(OrderId id, Side s, Qty q) noexcept {
    return {id, 0, q, CmdType::Market, s};
  }
  static constexpr Command ioc(OrderId id, Side s, Price p, Qty q) noexcept {
    return {id, p, q, CmdType::Ioc, s};
  }
  static constexpr Command cancel(OrderId id) noexcept { return {id, 0, 0, CmdType::Cancel, Side::Buy}; }
  static constexpr Command modify(OrderId id, Price p, Qty q) noexcept {
    return {id, p, q, CmdType::Modify, Side::Buy};
  }
  friend constexpr bool operator==(const Command&, const Command&) = default;
};
static_assert(sizeof(Command) == 24);

// Best bid/offer snapshot used by the introspection API of every engine.
struct TopOfBook {
  bool has_bid = false;
  bool has_ask = false;
  Price bid = 0;
  Price ask = 0;
  QtyTotal bid_qty = 0;  // aggregate resting quantity at the best bid
  QtyTotal ask_qty = 0;
  friend constexpr bool operator==(const TopOfBook&, const TopOfBook&) = default;
};

// Engine sizing / validation parameters.
struct EngineConfig {
  Price min_price = 1;                 // inclusive
  Price max_price = 20000;             // inclusive; array engines allocate max-min+1 levels
  std::size_t expected_orders = 1 << 16;  // pre-sizing hint for pools / id maps
};

}  // namespace me
