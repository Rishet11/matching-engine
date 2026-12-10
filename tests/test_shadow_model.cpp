// The shadow model is the independent oracle of the differential tests, so it
// gets its own tests: it must ACCEPT correct event streams and REJECT
// hand-crafted incorrect ones (priority violations, wrong price, missed
// matches, crossed books, bad conservation).
#include <gtest/gtest.h>

#include "engine_harness.hpp"
#include "me/engines.hpp"
#include "shadow_model.hpp"

using namespace me;
using namespace me::test;

namespace {
struct Fixture : ::testing::Test {
  EngineConfig cfg = Harness<ReferenceEngine>::default_config();
  ShadowModel sm{cfg};
  std::string feed(const Command& c, Events ev) { return sm.check(c, ev); }
};
}  // namespace

TEST_F(Fixture, AcceptsCorrectSequence) {
  EXPECT_EQ(feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1)}), "");
  EXPECT_EQ(feed(Command::limit(2, S, 100, 10), {rested(2, S, 100, 10, 2)}), "");
  EXPECT_EQ(feed(Command::limit(3, B, 100, 15), {fill(3, 1, B, 100, 10), fill(3, 2, B, 100, 5)}), "");
  EXPECT_EQ(sm.top().ask_qty, 5u);
  EXPECT_EQ(feed(Command::cancel(2), {cancelled(2, S, 100, 5, CancelReason::User)}), "");
  EXPECT_EQ(sm.live_count(), 0u);
}

TEST_F(Fixture, RejectsTimePriorityViolation) {
  feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1)});
  feed(Command::limit(2, S, 100, 10), {rested(2, S, 100, 10, 2)});
  // Engine filled the later order first.
  EXPECT_NE(feed(Command::limit(3, B, 100, 5), {fill(3, 2, B, 100, 5)}), "");
}

TEST_F(Fixture, RejectsPricePriorityViolation) {
  feed(Command::limit(1, S, 101, 10), {rested(1, S, 101, 10, 1)});
  feed(Command::limit(2, S, 100, 10), {rested(2, S, 100, 10, 2)});
  EXPECT_NE(feed(Command::limit(3, B, 105, 5), {fill(3, 1, B, 101, 5)}), "");
}

TEST_F(Fixture, RejectsFillAtTakerPriceInsteadOfMakerPrice) {
  feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1)});
  EXPECT_NE(feed(Command::limit(2, B, 105, 5), {fill(2, 1, B, 105, 5)}), "");
}

TEST_F(Fixture, RejectsMissedMatchLeavingCrossedBook) {
  feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1)});
  // The engine should have traded but just rested the buy.
  EXPECT_NE(feed(Command::limit(2, B, 101, 5), {rested(2, B, 101, 5, 2)}), "");
}

TEST_F(Fixture, RejectsPartialMatchThenRestWhenMoreWasCrossable) {
  feed(Command::limit(1, S, 100, 4), {rested(1, S, 100, 4, 1)});
  feed(Command::limit(2, S, 100, 4), {rested(2, S, 100, 4, 2)});
  EXPECT_NE(feed(Command::limit(3, B, 100, 8), {fill(3, 1, B, 100, 4), rested(3, B, 100, 4, 3)}), "");
}

TEST_F(Fixture, RejectsIocThatLeavesCrossableLiquidity) {
  feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1)});
  EXPECT_NE(feed(Command::ioc(2, B, 100, 5), {cancelled(2, B, 100, 5, CancelReason::IocRemainder)}), "");
}

TEST_F(Fixture, RejectsWrongRemainingQtyInCancel) {
  feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1)});
  feed(Command::limit(2, B, 100, 3), {fill(2, 1, B, 100, 3)});
  EXPECT_NE(feed(Command::cancel(1), {cancelled(1, S, 100, 10, CancelReason::User)}), "");
}

TEST_F(Fixture, RejectsWrongRejectReasonAndUnexpectedAcceptance) {
  feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1)});
  EXPECT_NE(feed(Command::limit(1, S, 100, 10), {rejected(1, 100, 10, RejectReason::UnknownId)}), "");
  EXPECT_NE(feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 2)}), "");  // duplicate accepted
  EXPECT_NE(feed(Command::cancel(77), {cancelled(77, S, 100, 1, CancelReason::User)}), "");
}

TEST_F(Fixture, RejectsNonSequentialSeq) {
  EXPECT_NE(feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 5)}), "");
}

TEST_F(Fixture, RejectsExtraOrMissingEvents) {
  EXPECT_NE(feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1), rested(1, S, 100, 10, 2)}), "");
  EXPECT_NE(feed(Command::limit(2, S, 100, 10), {}), "");
}

TEST_F(Fixture, ModifyLosesPriorityInShadow) {
  feed(Command::limit(1, S, 100, 10), {rested(1, S, 100, 10, 1)});
  feed(Command::limit(2, S, 100, 10), {rested(2, S, 100, 10, 2)});
  EXPECT_EQ(feed(Command::modify(1, 100, 10), {cancelled(1, S, 100, 10, CancelReason::Replaced), rested(1, S, 100, 10, 3)}), "");
  // Now order 2 is first in line; filling order 1 first is a violation.
  EXPECT_NE(feed(Command::limit(3, B, 100, 5), {fill(3, 1, B, 100, 5)}), "");
}

TEST_F(Fixture, CompareDetectsEngineStateDrift) {
  Harness<ReferenceEngine> h;
  h.limit(1, B, 99, 10);
  EXPECT_EQ(feed(Command::limit(1, B, 99, 10), {rested(1, B, 99, 10, 1)}), "");
  EXPECT_EQ(sm.compare(h.engine(), true), "");
  h.limit(2, B, 98, 5);  // engine moves on, shadow does not
  EXPECT_NE(sm.compare(h.engine(), false), "");
}
