// Behavioural unit tests for every order type, run against every engine
// implementation (typed tests). The reference engine defines the behaviour;
// optimized variants are added to EngineTypes as they are introduced.
#include <gtest/gtest.h>

#include "engine_harness.hpp"
#include "engine_types.hpp"

using namespace me;
using namespace me::test;

template <class E>
class EngineSemantics : public ::testing::Test {
 protected:
  Harness<E> h;
};
TYPED_TEST_SUITE(EngineSemantics, EngineTypes);

// ---------------------------------------------------------------- limit orders

TYPED_TEST(EngineSemantics, LimitRestsOnEmptyBook) {
  EXPECT_EQ(this->h.limit(1, B, 100, 10), (Events{rested(1, B, 100, 10, 1)}));
  auto t = this->h.top();
  EXPECT_TRUE(t.has_bid);
  EXPECT_FALSE(t.has_ask);
  EXPECT_EQ(t.bid, 100u);
  EXPECT_EQ(t.bid_qty, 10u);
}

TYPED_TEST(EngineSemantics, NonCrossingLimitsRestOnBothSides) {
  this->h.limit(1, B, 99, 10);
  this->h.limit(2, S, 101, 20);
  auto t = this->h.top();
  EXPECT_EQ(t.bid, 99u);
  EXPECT_EQ(t.ask, 101u);
  EXPECT_EQ(t.bid_qty, 10u);
  EXPECT_EQ(t.ask_qty, 20u);
  EXPECT_EQ(this->h.engine().order_count(), 2u);
}

TYPED_TEST(EngineSemantics, ExactFullFillRemovesMaker) {
  this->h.limit(1, S, 100, 10);
  EXPECT_EQ(this->h.limit(2, B, 100, 10), (Events{fill(2, 1, B, 100, 10)}));
  EXPECT_EQ(this->h.engine().order_count(), 0u);
  EXPECT_FALSE(this->h.top().has_ask);
  EXPECT_FALSE(this->h.top().has_bid);
}

TYPED_TEST(EngineSemantics, FillExecutesAtMakerPriceNotTakerPrice) {
  this->h.limit(1, S, 100, 10);
  // Aggressive buy limit at 105 trades at the resting price 100.
  EXPECT_EQ(this->h.limit(2, B, 105, 10), (Events{fill(2, 1, B, 100, 10)}));
  this->h.limit(3, B, 95, 10);
  EXPECT_EQ(this->h.limit(4, S, 90, 10), (Events{fill(4, 3, S, 95, 10)}));
}

TYPED_TEST(EngineSemantics, PartialFillLeavesMakerResting) {
  this->h.limit(1, S, 100, 10);
  EXPECT_EQ(this->h.limit(2, B, 100, 4), (Events{fill(2, 1, B, 100, 4)}));
  EXPECT_EQ(this->h.top().ask_qty, 6u);
  EXPECT_EQ(this->h.engine().order_count(), 1u);
  // The remaining 6 can still be taken.
  EXPECT_EQ(this->h.limit(3, B, 100, 6), (Events{fill(3, 1, B, 100, 6)}));
  EXPECT_EQ(this->h.engine().order_count(), 0u);
}

TYPED_TEST(EngineSemantics, PartialFillRestsTakerRemainder) {
  this->h.limit(1, S, 100, 4);
  EXPECT_EQ(this->h.limit(2, B, 100, 10), (Events{fill(2, 1, B, 100, 4), rested(2, B, 100, 6, 2)}));
  auto t = this->h.top();
  EXPECT_TRUE(t.has_bid);
  EXPECT_FALSE(t.has_ask);
  EXPECT_EQ(t.bid, 100u);
  EXPECT_EQ(t.bid_qty, 6u);
}

TYPED_TEST(EngineSemantics, FifoWithinPriceLevel) {
  this->h.limit(1, S, 100, 5);
  this->h.limit(2, S, 100, 5);
  this->h.limit(3, S, 100, 5);
  EXPECT_EQ(this->h.limit(4, B, 100, 12),
            (Events{fill(4, 1, B, 100, 5), fill(4, 2, B, 100, 5), fill(4, 3, B, 100, 2)}));
  EXPECT_EQ(this->h.top().ask_qty, 3u);
  // Order 3 (3 left) is still first in line, ahead of a newer order.
  this->h.limit(5, S, 100, 5);
  EXPECT_EQ(this->h.limit(6, B, 100, 4), (Events{fill(6, 3, B, 100, 3), fill(6, 5, B, 100, 1)}));
}

TYPED_TEST(EngineSemantics, BetterPriceHasPriorityOverEarlierWorsePrice) {
  this->h.limit(1, S, 101, 5);  // earlier but worse price
  this->h.limit(2, S, 100, 5);  // later but better price
  EXPECT_EQ(this->h.limit(3, B, 101, 5), (Events{fill(3, 2, B, 100, 5)}));
  this->h.limit(4, B, 98, 5);
  this->h.limit(5, B, 99, 5);
  EXPECT_EQ(this->h.limit(6, S, 98, 5), (Events{fill(6, 5, S, 99, 5)}));
}

TYPED_TEST(EngineSemantics, MultiLevelSweepBuy) {
  this->h.limit(1, S, 100, 5);
  this->h.limit(2, S, 101, 5);
  this->h.limit(3, S, 102, 5);
  this->h.limit(4, S, 103, 5);
  // Buy 12 @ 102: takes 100, 101 and part of 102, stops before 103.
  EXPECT_EQ(this->h.limit(10, B, 102, 12),
            (Events{fill(10, 1, B, 100, 5), fill(10, 2, B, 101, 5), fill(10, 3, B, 102, 2)}));
  auto t = this->h.top();
  EXPECT_EQ(t.ask, 102u);
  EXPECT_EQ(t.ask_qty, 3u);
  EXPECT_EQ(this->h.engine().order_count(), 2u);
}

TYPED_TEST(EngineSemantics, MultiLevelSweepSellWithRestingRemainder) {
  this->h.limit(1, B, 100, 5);
  this->h.limit(2, B, 99, 5);
  this->h.limit(3, B, 98, 5);
  // Sell 18 @ 99: takes 100 and 99 (10), 8 remain and rest at 99.
  EXPECT_EQ(this->h.limit(10, S, 99, 18),
            (Events{fill(10, 1, S, 100, 5), fill(10, 2, S, 99, 5), rested(10, S, 99, 8, 4)}));
  auto t = this->h.top();
  EXPECT_EQ(t.bid, 98u);
  EXPECT_EQ(t.ask, 99u);
  EXPECT_EQ(t.ask_qty, 8u);
}

TYPED_TEST(EngineSemantics, SequenceNumbersIncreaseOnEveryRest) {
  EXPECT_EQ(this->h.limit(1, B, 90, 1), (Events{rested(1, B, 90, 1, 1)}));
  EXPECT_EQ(this->h.limit(2, S, 110, 1), (Events{rested(2, S, 110, 1, 2)}));
  this->h.cancel(1);
  EXPECT_EQ(this->h.limit(3, B, 91, 1), (Events{rested(3, B, 91, 1, 3)}));  // cancels do not consume seq
}

TYPED_TEST(EngineSemantics, IdCanBeReusedAfterOrderIsGone) {
  this->h.limit(1, S, 100, 5);
  this->h.limit(2, B, 100, 5);  // fills order 1
  EXPECT_EQ(this->h.limit(1, B, 90, 5), (Events{rested(1, B, 90, 5, 2)}));
}

// ---------------------------------------------------------------- market orders

TYPED_TEST(EngineSemantics, MarketOrderFullyFilled) {
  this->h.limit(1, S, 100, 5);
  this->h.limit(2, S, 105, 5);
  EXPECT_EQ(this->h.market(3, B, 7), (Events{fill(3, 1, B, 100, 5), fill(3, 2, B, 105, 2)}));
  EXPECT_EQ(this->h.top().ask_qty, 3u);
}

TYPED_TEST(EngineSemantics, MarketOrderRemainderIsCancelledNeverRests) {
  this->h.limit(1, S, 100, 5);
  EXPECT_EQ(this->h.market(2, B, 8),
            (Events{fill(2, 1, B, 100, 5), cancelled(2, B, 0, 3, CancelReason::MarketRemainder)}));
  EXPECT_EQ(this->h.engine().order_count(), 0u);
  EXPECT_FALSE(this->h.top().has_bid);
}

TYPED_TEST(EngineSemantics, MarketOrderOnEmptyBookIsCancelled) {
  EXPECT_EQ(this->h.market(1, B, 10), (Events{cancelled(1, B, 0, 10, CancelReason::MarketRemainder)}));
  EXPECT_EQ(this->h.market(2, S, 10), (Events{cancelled(2, S, 0, 10, CancelReason::MarketRemainder)}));
  EXPECT_EQ(this->h.engine().order_count(), 0u);
}

TYPED_TEST(EngineSemantics, MarketOrderOnlyHitsOppositeSide) {
  this->h.limit(1, B, 100, 5);
  // A market buy must not match the resting bid.
  EXPECT_EQ(this->h.market(2, B, 5), (Events{cancelled(2, B, 0, 5, CancelReason::MarketRemainder)}));
  EXPECT_EQ(this->h.top().bid_qty, 5u);
}

TYPED_TEST(EngineSemantics, MarketSellSweepsBidsBestFirst) {
  this->h.limit(1, B, 98, 5);
  this->h.limit(2, B, 100, 5);
  this->h.limit(3, B, 99, 5);
  EXPECT_EQ(this->h.market(4, S, 12),
            (Events{fill(4, 2, S, 100, 5), fill(4, 3, S, 99, 5), fill(4, 1, S, 98, 2)}));
}

// ---------------------------------------------------------------- IOC

TYPED_TEST(EngineSemantics, IocFullFillEmitsNoCancel) {
  this->h.limit(1, S, 100, 10);
  EXPECT_EQ(this->h.ioc(2, B, 100, 10), (Events{fill(2, 1, B, 100, 10)}));
}

TYPED_TEST(EngineSemantics, IocRemainderIsCancelledNotRested) {
  this->h.limit(1, S, 100, 4);
  EXPECT_EQ(this->h.ioc(2, B, 100, 10),
            (Events{fill(2, 1, B, 100, 4), cancelled(2, B, 100, 6, CancelReason::IocRemainder)}));
  EXPECT_EQ(this->h.engine().order_count(), 0u);
  EXPECT_FALSE(this->h.top().has_bid);
}

TYPED_TEST(EngineSemantics, IocWithNoCrossIsFullyCancelled) {
  this->h.limit(1, S, 101, 4);
  EXPECT_EQ(this->h.ioc(2, B, 100, 10), (Events{cancelled(2, B, 100, 10, CancelReason::IocRemainder)}));
  EXPECT_EQ(this->h.top().ask_qty, 4u);
}

TYPED_TEST(EngineSemantics, IocRespectsLimitPriceAcrossLevels) {
  this->h.limit(1, S, 100, 5);
  this->h.limit(2, S, 102, 5);
  EXPECT_EQ(this->h.ioc(3, B, 101, 8),
            (Events{fill(3, 1, B, 100, 5), cancelled(3, B, 101, 3, CancelReason::IocRemainder)}));
  EXPECT_EQ(this->h.top().ask, 102u);
}

TYPED_TEST(EngineSemantics, IocSellPartialFill) {
  this->h.limit(1, B, 100, 3);
  EXPECT_EQ(this->h.ioc(2, S, 99, 5),
            (Events{fill(2, 1, S, 100, 3), cancelled(2, S, 99, 2, CancelReason::IocRemainder)}));
}

// ---------------------------------------------------------------- cancel

TYPED_TEST(EngineSemantics, CancelRemovesRestingOrder) {
  this->h.limit(1, B, 100, 10);
  this->h.limit(2, B, 100, 5);
  EXPECT_EQ(this->h.cancel(1), (Events{cancelled(1, B, 100, 10, CancelReason::User)}));
  EXPECT_EQ(this->h.top().bid_qty, 5u);
  EXPECT_EQ(this->h.engine().order_count(), 1u);
}

TYPED_TEST(EngineSemantics, CancelReportsRemainingQtyAfterPartialFill) {
  this->h.limit(1, S, 100, 10);
  this->h.limit(2, B, 100, 3);
  EXPECT_EQ(this->h.cancel(1), (Events{cancelled(1, S, 100, 7, CancelReason::User)}));
  EXPECT_EQ(this->h.engine().order_count(), 0u);
}

TYPED_TEST(EngineSemantics, CancelOfLastOrderRemovesLevelAndExposesNextBest) {
  this->h.limit(1, B, 100, 10);
  this->h.limit(2, B, 99, 5);
  this->h.cancel(1);
  auto t = this->h.top();
  EXPECT_EQ(t.bid, 99u);
  EXPECT_EQ(t.bid_qty, 5u);
  this->h.cancel(2);
  EXPECT_FALSE(this->h.top().has_bid);
}

TYPED_TEST(EngineSemantics, CancelUnknownIsRejected) {
  EXPECT_EQ(this->h.cancel(42), (Events{rejected(42, 0, 0, RejectReason::UnknownId)}));
  EXPECT_EQ(this->h.cancel(kInvalidOrderId), (Events{rejected(kInvalidOrderId, 0, 0, RejectReason::UnknownId)}));
}

TYPED_TEST(EngineSemantics, DoubleCancelIsRejected) {
  this->h.limit(1, B, 100, 10);
  this->h.cancel(1);
  EXPECT_EQ(this->h.cancel(1), (Events{rejected(1, 0, 0, RejectReason::UnknownId)}));
}

TYPED_TEST(EngineSemantics, CancelOfFullyFilledOrderIsRejected) {
  this->h.limit(1, S, 100, 5);
  this->h.limit(2, B, 100, 5);
  EXPECT_EQ(this->h.cancel(1), (Events{rejected(1, 0, 0, RejectReason::UnknownId)}));
}

// ---------------------------------------------------------------- modify

TYPED_TEST(EngineSemantics, ModifyPriceMovesOrderToNewLevel) {
  this->h.limit(1, B, 100, 10);
  EXPECT_EQ(this->h.modify(1, 99, 10),
            (Events{cancelled(1, B, 100, 10, CancelReason::Replaced), rested(1, B, 99, 10, 2)}));
  EXPECT_EQ(this->h.top().bid, 99u);
  EXPECT_EQ(this->h.engine().order_count(), 1u);
}

TYPED_TEST(EngineSemantics, ModifyQtyDownLosesTimePriority) {
  this->h.limit(1, S, 100, 10);
  this->h.limit(2, S, 100, 10);
  // Reducing order 1's quantity still sends it to the back of the queue.
  EXPECT_EQ(this->h.modify(1, 100, 5),
            (Events{cancelled(1, S, 100, 10, CancelReason::Replaced), rested(1, S, 100, 5, 3)}));
  EXPECT_EQ(this->h.limit(3, B, 100, 12),
            (Events{fill(3, 2, B, 100, 10), fill(3, 1, B, 100, 2)}));
}

TYPED_TEST(EngineSemantics, ModifyQtyUpLosesTimePriority) {
  this->h.limit(1, S, 100, 10);
  this->h.limit(2, S, 100, 10);
  this->h.modify(1, 100, 20);
  EXPECT_EQ(this->h.limit(3, B, 100, 10), (Events{fill(3, 2, B, 100, 10)}));
}

TYPED_TEST(EngineSemantics, ModifyWithIdenticalParametersStillLosesPriority) {
  this->h.limit(1, B, 100, 10);
  this->h.limit(2, B, 100, 10);
  this->h.modify(1, 100, 10);
  EXPECT_EQ(this->h.market(3, S, 10), (Events{fill(3, 2, S, 100, 10)}));
}

TYPED_TEST(EngineSemantics, ModifyCanCrossAndTradeLikeNewLimit) {
  this->h.limit(1, B, 99, 10);
  this->h.limit(2, S, 101, 4);
  // Re-pricing the bid up to 101 crosses the offer: trades 4 at 101, the other 6 rest at 101.
  EXPECT_EQ(this->h.modify(1, 101, 10),
            (Events{cancelled(1, B, 99, 10, CancelReason::Replaced), fill(1, 2, B, 101, 4),
                    rested(1, B, 101, 6, 3)}));
  auto t = this->h.top();
  EXPECT_EQ(t.bid, 101u);
  EXPECT_EQ(t.bid_qty, 6u);
  EXPECT_FALSE(t.has_ask);
}

TYPED_TEST(EngineSemantics, ModifyDoesNotMatchItself) {
  this->h.limit(1, S, 100, 10);
  // Re-price the only offer lower; there is no bid, so nothing can trade.
  EXPECT_EQ(this->h.modify(1, 90, 10),
            (Events{cancelled(1, S, 100, 10, CancelReason::Replaced), rested(1, S, 90, 10, 2)}));
}

TYPED_TEST(EngineSemantics, ModifyUsesRemainingQtyAsCancelledQty) {
  this->h.limit(1, S, 100, 10);
  this->h.limit(2, B, 100, 4);
  EXPECT_EQ(this->h.modify(1, 100, 8),
            (Events{cancelled(1, S, 100, 6, CancelReason::Replaced), rested(1, S, 100, 8, 2)}));
}

TYPED_TEST(EngineSemantics, ModifyUnknownIsRejected) {
  EXPECT_EQ(this->h.modify(7, 100, 5), (Events{rejected(7, 100, 5, RejectReason::UnknownId)}));
  this->h.limit(1, S, 100, 5);
  this->h.limit(2, B, 100, 5);
  EXPECT_EQ(this->h.modify(1, 100, 5), (Events{rejected(1, 100, 5, RejectReason::UnknownId)}));
}

TYPED_TEST(EngineSemantics, RejectedModifyKeepsOrderAndPriority) {
  this->h.limit(1, S, 100, 10);
  this->h.limit(2, S, 100, 10);
  EXPECT_EQ(this->h.modify(1, 100, 0), (Events{rejected(1, 100, 0, RejectReason::ZeroQty)}));
  EXPECT_EQ(this->h.modify(1, 5000, 10), (Events{rejected(1, 5000, 10, RejectReason::BadPrice)}));
  EXPECT_EQ(this->h.modify(1, 0, 10), (Events{rejected(1, 0, 10, RejectReason::BadPrice)}));
  // Order 1 still first in line.
  EXPECT_EQ(this->h.limit(3, B, 100, 5), (Events{fill(3, 1, B, 100, 5)}));
}

TYPED_TEST(EngineSemantics, ModifyKeepsOriginalSide) {
  this->h.limit(1, S, 100, 10);
  auto ev = this->h.modify(1, 105, 10);
  ASSERT_EQ(ev.size(), 2u);
  EXPECT_EQ(ev[1], rested(1, S, 105, 10, 2));
  EXPECT_TRUE(this->h.top().has_ask);
  EXPECT_FALSE(this->h.top().has_bid);
}

// ---------------------------------------------------------------- rejects

TYPED_TEST(EngineSemantics, DuplicateIdIsRejectedForAllNewOrderTypes) {
  this->h.limit(1, B, 100, 10);
  EXPECT_EQ(this->h.limit(1, S, 120, 5), (Events{rejected(1, 120, 5, RejectReason::DuplicateId)}));
  EXPECT_EQ(this->h.ioc(1, S, 100, 5), (Events{rejected(1, 100, 5, RejectReason::DuplicateId)}));
  EXPECT_EQ(this->h.market(1, S, 5), (Events{rejected(1, 0, 5, RejectReason::DuplicateId)}));
  EXPECT_EQ(this->h.top().bid_qty, 10u);  // book untouched
}

TYPED_TEST(EngineSemantics, ZeroQuantityIsRejected) {
  EXPECT_EQ(this->h.limit(1, B, 100, 0), (Events{rejected(1, 100, 0, RejectReason::ZeroQty)}));
  EXPECT_EQ(this->h.ioc(2, B, 100, 0), (Events{rejected(2, 100, 0, RejectReason::ZeroQty)}));
  EXPECT_EQ(this->h.market(3, B, 0), (Events{rejected(3, 0, 0, RejectReason::ZeroQty)}));
  EXPECT_EQ(this->h.engine().order_count(), 0u);
}

TYPED_TEST(EngineSemantics, OutOfBandPriceIsRejected) {
  EXPECT_EQ(this->h.limit(1, B, 0, 5), (Events{rejected(1, 0, 5, RejectReason::BadPrice)}));
  EXPECT_EQ(this->h.limit(2, S, 1001, 5), (Events{rejected(2, 1001, 5, RejectReason::BadPrice)}));
  EXPECT_EQ(this->h.ioc(3, S, 5000, 5), (Events{rejected(3, 5000, 5, RejectReason::BadPrice)}));
  // Band edges are valid.
  EXPECT_EQ(this->h.limit(4, B, 1, 5), (Events{rested(4, B, 1, 5, 1)}));
  EXPECT_EQ(this->h.limit(5, S, 1000, 5), (Events{rested(5, S, 1000, 5, 2)}));
}

TYPED_TEST(EngineSemantics, InvalidIdIsRejected) {
  EXPECT_EQ(this->h.limit(kInvalidOrderId, B, 100, 5),
            (Events{rejected(kInvalidOrderId, 100, 5, RejectReason::InvalidId)}));
}

TYPED_TEST(EngineSemantics, ZeroQtyTakesPrecedenceOverBadPriceAndDuplicate) {
  this->h.limit(1, B, 100, 5);
  EXPECT_EQ(this->h.limit(1, B, 5000, 0), (Events{rejected(1, 5000, 0, RejectReason::ZeroQty)}));
  EXPECT_EQ(this->h.limit(1, B, 5000, 3), (Events{rejected(1, 5000, 3, RejectReason::BadPrice)}));
}

TYPED_TEST(EngineSemantics, ExtremeSizesDoNotOverflow) {
  this->h.limit(1, S, 100, 0xFFFFFFFFu);
  this->h.limit(2, S, 100, 0xFFFFFFFFu);
  EXPECT_EQ(this->h.top().ask_qty, 2ull * 0xFFFFFFFFull);
  EXPECT_EQ(this->h.market(3, B, 0xFFFFFFFFu), (Events{fill(3, 1, B, 100, 0xFFFFFFFFu)}));
  EXPECT_EQ(this->h.engine().resting_qty(S), 0xFFFFFFFFull);
}

// ---------------------------------------------------------------- bookkeeping

TYPED_TEST(EngineSemantics, RestingQtyAndDepthIntrospection) {
  this->h.limit(1, B, 100, 10);
  this->h.limit(2, B, 100, 5);
  this->h.limit(3, B, 98, 7);
  this->h.limit(4, S, 105, 3);
  auto& e = this->h.engine();
  EXPECT_EQ(e.resting_qty(B), 22u);
  EXPECT_EQ(e.resting_qty(S), 3u);
  EXPECT_TRUE(e.contains(3));
  EXPECT_FALSE(e.contains(9));
  std::vector<std::array<std::uint64_t, 3>> depth;
  e.for_each_level(B, [&](Price p, QtyTotal q, std::size_t n) { depth.push_back({p, q, n}); });
  ASSERT_EQ(depth.size(), 2u);
  EXPECT_EQ(depth[0], (std::array<std::uint64_t, 3>{100, 15, 2}));
  EXPECT_EQ(depth[1], (std::array<std::uint64_t, 3>{98, 7, 1}));
}

TYPED_TEST(EngineSemantics, BookNeverCrossesAfterAggressiveSequence) {
  this->h.limit(1, S, 101, 5);
  this->h.limit(2, B, 100, 5);
  this->h.limit(3, B, 103, 8);  // trades 5 at 101, rests 3 at 103
  auto t = this->h.top();
  EXPECT_TRUE(t.has_bid);
  EXPECT_FALSE(t.has_ask);
  EXPECT_EQ(t.bid, 103u);
  this->h.limit(4, S, 102, 10);  // trades 3 at 103, rests 7 at 102 (over the 100 bid)
  t = this->h.top();
  EXPECT_EQ(t.bid, 100u);
  EXPECT_EQ(t.ask, 102u);
}
