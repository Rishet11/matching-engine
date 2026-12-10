// Events emitted by an engine while processing a command, plus simple sinks.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

#include "me/types.hpp"

namespace me {

enum class EventType : std::uint8_t { Rested = 0, Fill = 1, Cancelled = 2, Rejected = 3 };
enum class CancelReason : std::uint8_t { User = 0, IocRemainder = 1, MarketRemainder = 2, Replaced = 3 };
enum class RejectReason : std::uint8_t { InvalidId = 0, ZeroQty = 1, BadPrice = 2, DuplicateId = 3, UnknownId = 4 };

// Fixed-size POD (40 bytes). Field meaning by type:
//   Rested:    id, side, price (resting price), qty (resting qty), seq (priority seq)
//   Fill:      id = taker, maker_id, side = taker side, price = maker price, qty
//   Cancelled: id, side, price (resting / limit price, 0 for market), qty (cancelled qty), reason
//   Rejected:  id, price/qty echo the command, reason
struct Event {
  OrderId id = 0;
  OrderId maker_id = 0;
  Seq seq = 0;
  Price price = 0;
  Qty qty = 0;
  EventType type = EventType::Rejected;
  Side side = Side::Buy;
  std::uint8_t reason = 0;
  std::uint8_t pad_ = 0;

  static constexpr Event rested(OrderId id, Side s, Price p, Qty q, Seq seq) noexcept {
    return {id, 0, seq, p, q, EventType::Rested, s, 0, 0};
  }
  static constexpr Event fill(OrderId taker, OrderId maker, Side taker_side, Price p, Qty q) noexcept {
    return {taker, maker, 0, p, q, EventType::Fill, taker_side, 0, 0};
  }
  static constexpr Event cancelled(OrderId id, Side s, Price p, Qty q, CancelReason r) noexcept {
    return {id, 0, 0, p, q, EventType::Cancelled, s, static_cast<std::uint8_t>(r), 0};
  }
  static constexpr Event rejected(OrderId id, Price p, Qty q, RejectReason r) noexcept {
    return {id, 0, 0, p, q, EventType::Rejected, Side::Buy, static_cast<std::uint8_t>(r), 0};
  }
  friend constexpr bool operator==(const Event& a, const Event& b) noexcept {
    return a.id == b.id && a.maker_id == b.maker_id && a.seq == b.seq && a.price == b.price &&
           a.qty == b.qty && a.type == b.type && a.side == b.side && a.reason == b.reason;
  }
};
static_assert(sizeof(Event) == 40);

inline const char* to_cstr(EventType t) {
  switch (t) {
    case EventType::Rested: return "Rested";
    case EventType::Fill: return "Fill";
    case EventType::Cancelled: return "Cancelled";
    case EventType::Rejected: return "Rejected";
  }
  return "?";
}
inline const char* to_cstr(CancelReason r) {
  switch (r) {
    case CancelReason::User: return "User";
    case CancelReason::IocRemainder: return "IocRemainder";
    case CancelReason::MarketRemainder: return "MarketRemainder";
    case CancelReason::Replaced: return "Replaced";
  }
  return "?";
}
inline const char* to_cstr(RejectReason r) {
  switch (r) {
    case RejectReason::InvalidId: return "InvalidId";
    case RejectReason::ZeroQty: return "ZeroQty";
    case RejectReason::BadPrice: return "BadPrice";
    case RejectReason::DuplicateId: return "DuplicateId";
    case RejectReason::UnknownId: return "UnknownId";
  }
  return "?";
}
inline const char* to_cstr(CmdType t) {
  switch (t) {
    case CmdType::Limit: return "Limit";
    case CmdType::Market: return "Market";
    case CmdType::Ioc: return "Ioc";
    case CmdType::Cancel: return "Cancel";
    case CmdType::Modify: return "Modify";
  }
  return "?";
}

inline std::string to_string(const Event& e) {
  char buf[160];
  switch (e.type) {
    case EventType::Rested:
      std::snprintf(buf, sizeof buf, "Rested{id=%llu %s px=%u qty=%u seq=%llu}", (unsigned long long)e.id,
                    e.side == Side::Buy ? "B" : "S", e.price, e.qty, (unsigned long long)e.seq);
      break;
    case EventType::Fill:
      std::snprintf(buf, sizeof buf, "Fill{taker=%llu maker=%llu %s px=%u qty=%u}", (unsigned long long)e.id,
                    (unsigned long long)e.maker_id, e.side == Side::Buy ? "B" : "S", e.price, e.qty);
      break;
    case EventType::Cancelled:
      std::snprintf(buf, sizeof buf, "Cancelled{id=%llu %s px=%u qty=%u why=%s}", (unsigned long long)e.id,
                    e.side == Side::Buy ? "B" : "S", e.price, e.qty, to_cstr(static_cast<CancelReason>(e.reason)));
      break;
    case EventType::Rejected:
      std::snprintf(buf, sizeof buf, "Rejected{id=%llu px=%u qty=%u why=%s}", (unsigned long long)e.id, e.price,
                    e.qty, to_cstr(static_cast<RejectReason>(e.reason)));
      break;
  }
  return buf;
}

inline std::string to_string(const Command& c) {
  char buf[128];
  std::snprintf(buf, sizeof buf, "%s{id=%llu %s px=%u qty=%u}", to_cstr(c.type), (unsigned long long)c.id,
                c.side == Side::Buy ? "B" : "S", c.price, c.qty);
  return buf;
}

// ---- Sinks: engines are templates over any type with `void on_event(const Event&)` ----

// Discards events but keeps cheap counters so the optimizer cannot drop the work. Branch-free on
// purpose: the event type is data-dependent and unpredictable, and a switch here would charge every
// engine for mispredicts that belong to the consumer of the events, not to matching.
struct CountingSink {
  std::uint64_t events = 0;
  std::uint64_t filled_qty = 0;
  std::uint64_t by_type[4] = {0, 0, 0, 0};  // indexed by EventType
  void on_event(const Event& e) noexcept {
    ++events;
    ++by_type[static_cast<unsigned>(e.type) & 3u];
    filled_qty += static_cast<std::uint64_t>(e.qty) * (e.type == EventType::Fill);
  }
  std::uint64_t rests() const noexcept { return by_type[0]; }
  std::uint64_t fills() const noexcept { return by_type[1]; }
  std::uint64_t cancels() const noexcept { return by_type[2]; }
  std::uint64_t rejects() const noexcept { return by_type[3]; }
  void reset() noexcept { *this = CountingSink{}; }
};

// Records events of the current command; clear() between commands.
struct RecordingSink {
  std::vector<Event> events;
  void on_event(const Event& e) { events.push_back(e); }
  void clear() { events.clear(); }
};

}  // namespace me
