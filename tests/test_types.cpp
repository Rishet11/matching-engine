#include <gtest/gtest.h>

#include <type_traits>

#include "me/events.hpp"
#include "me/types.hpp"

using namespace me;

TEST(Types, PodLayout) {
  static_assert(std::is_trivially_copyable_v<Command>);
  static_assert(std::is_trivially_copyable_v<Event>);
  EXPECT_EQ(sizeof(Command), 24u);
  EXPECT_EQ(sizeof(Event), 40u);
}

TEST(Types, OppositeSide) {
  EXPECT_EQ(opposite(Side::Buy), Side::Sell);
  EXPECT_EQ(opposite(Side::Sell), Side::Buy);
}

TEST(Types, CommandFactories) {
  auto l = Command::limit(7, Side::Sell, 101, 50);
  EXPECT_EQ(l.type, CmdType::Limit);
  EXPECT_EQ(l.id, 7u);
  EXPECT_EQ(l.side, Side::Sell);
  EXPECT_EQ(l.price, 101u);
  EXPECT_EQ(l.qty, 50u);
  EXPECT_EQ(Command::market(1, Side::Buy, 5).price, 0u);
  EXPECT_EQ(Command::cancel(9).type, CmdType::Cancel);
  EXPECT_EQ(Command::modify(9, 3, 4).type, CmdType::Modify);
}

TEST(Types, EventEqualityIgnoresPadding) {
  Event a = Event::fill(1, 2, Side::Buy, 100, 5);
  Event b = Event::fill(1, 2, Side::Buy, 100, 5);
  b.pad_ = 9;
  EXPECT_EQ(a, b);
  EXPECT_FALSE(a == Event::fill(1, 3, Side::Buy, 100, 5));
  EXPECT_FALSE(Event::rested(1, Side::Buy, 100, 5, 1) == Event::rested(1, Side::Buy, 100, 5, 2));
}

TEST(Types, ToStringIsReadable) {
  EXPECT_EQ(to_string(Event::fill(1, 2, Side::Sell, 100, 5)), "Fill{taker=1 maker=2 S px=100 qty=5}");
  EXPECT_NE(to_string(Event::rejected(3, 0, 0, RejectReason::ZeroQty)).find("ZeroQty"), std::string::npos);
}

TEST(Sinks, CountingAndRecording) {
  CountingSink c;
  c.on_event(Event::fill(1, 2, Side::Buy, 100, 5));
  c.on_event(Event::rested(1, Side::Buy, 100, 5, 1));
  EXPECT_EQ(c.events, 2u);
  EXPECT_EQ(c.fills(), 1u);
  EXPECT_EQ(c.filled_qty, 5u);
  RecordingSink r;
  r.on_event(Event::cancelled(1, Side::Buy, 100, 5, CancelReason::User));
  ASSERT_EQ(r.events.size(), 1u);
  r.clear();
  EXPECT_TRUE(r.events.empty());
}
