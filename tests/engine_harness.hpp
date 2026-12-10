// Shared helpers for engine tests: a thin wrapper that runs commands and
// returns the emitted events, plus gtest printers.
#pragma once

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <vector>

#include "me/events.hpp"
#include "me/types.hpp"

namespace me {
inline void PrintTo(const Event& e, std::ostream* os) { *os << to_string(e); }
inline void PrintTo(const Command& c, std::ostream* os) { *os << to_string(c); }
}  // namespace me

namespace me::test {

using Events = std::vector<Event>;

// Wraps any engine; every run() also asserts the engine's own invariants.
template <class Engine>
class Harness {
 public:
  explicit Harness(EngineConfig cfg = default_config()) : eng_(cfg) {}
  static EngineConfig default_config() {
    EngineConfig c;
    c.min_price = 1;
    c.max_price = 1000;
    c.expected_orders = 1024;
    return c;
  }

  Events run(const Command& c) {
    sink_.clear();
    eng_.process(c, sink_);
    std::string why;
    EXPECT_TRUE(eng_.validate(&why)) << "validate failed after " << to_string(c) << ": " << why;
    return sink_.events;
  }
  Events limit(OrderId id, Side s, Price p, Qty q) { return run(Command::limit(id, s, p, q)); }
  Events market(OrderId id, Side s, Qty q) { return run(Command::market(id, s, q)); }
  Events ioc(OrderId id, Side s, Price p, Qty q) { return run(Command::ioc(id, s, p, q)); }
  Events cancel(OrderId id) { return run(Command::cancel(id)); }
  Events modify(OrderId id, Price p, Qty q) { return run(Command::modify(id, p, q)); }

  Engine& engine() { return eng_; }
  TopOfBook top() const { return eng_.top(); }

 private:
  Engine eng_;
  RecordingSink sink_;
};

constexpr Side B = Side::Buy;
constexpr Side S = Side::Sell;

inline Event rested(OrderId id, Side s, Price p, Qty q, Seq seq) { return Event::rested(id, s, p, q, seq); }
inline Event fill(OrderId taker, OrderId maker, Side taker_side, Price p, Qty q) {
  return Event::fill(taker, maker, taker_side, p, q);
}
inline Event cancelled(OrderId id, Side s, Price p, Qty q, CancelReason r) {
  return Event::cancelled(id, s, p, q, r);
}
inline Event rejected(OrderId id, Price p, Qty q, RejectReason r) { return Event::rejected(id, p, q, r); }

}  // namespace me::test
