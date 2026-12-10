#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <vector>

#include "me/spsc_ring.hpp"
#include "me/types.hpp"

using me::SpscRing;

TEST(SpscRing, CapacityRoundsUpToPowerOfTwo) {
  EXPECT_EQ(SpscRing<int>(1).capacity(), 2u);
  EXPECT_EQ(SpscRing<int>(2).capacity(), 2u);
  EXPECT_EQ(SpscRing<int>(3).capacity(), 4u);
  EXPECT_EQ(SpscRing<int>(1000).capacity(), 1024u);
  EXPECT_EQ(SpscRing<int>(4096).capacity(), 4096u);
}

TEST(SpscRing, FifoOrderAndEmptyFull) {
  SpscRing<int> r(4);
  int v = -1;
  EXPECT_FALSE(r.try_pop(v));
  for (int i = 0; i < 4; ++i) EXPECT_TRUE(r.try_push(i));
  EXPECT_FALSE(r.try_push(99));  // full
  EXPECT_EQ(r.size_approx(), 4u);
  for (int i = 0; i < 4; ++i) {
    ASSERT_TRUE(r.try_pop(v));
    EXPECT_EQ(v, i);
  }
  EXPECT_FALSE(r.try_pop(v));
  EXPECT_EQ(r.size_approx(), 0u);
}

TEST(SpscRing, WrapsAroundManyTimes) {
  SpscRing<std::uint64_t> r(8);
  std::uint64_t next_in = 0, next_out = 0, v = 0;
  for (int round = 0; round < 10000; ++round) {
    const int burst = 1 + round % 8;
    for (int i = 0; i < burst; ++i) ASSERT_TRUE(r.try_push(next_in++));
    for (int i = 0; i < burst; ++i) {
      ASSERT_TRUE(r.try_pop(v));
      ASSERT_EQ(v, next_out++);
    }
  }
}

TEST(SpscRing, PeekPopZeroCopy) {
  SpscRing<int> r(4);
  EXPECT_EQ(r.peek(), nullptr);
  r.try_push(7);
  r.try_push(8);
  ASSERT_NE(r.peek(), nullptr);
  EXPECT_EQ(*r.peek(), 7);
  r.pop();
  EXPECT_EQ(*r.peek(), 8);
  r.pop();
  EXPECT_EQ(r.peek(), nullptr);
}

TEST(SpscRing, CarriesCommands) {
  SpscRing<me::Command> r(16);
  EXPECT_TRUE(r.try_push(me::Command::limit(5, me::Side::Sell, 123, 77)));
  me::Command c;
  ASSERT_TRUE(r.try_pop(c));
  EXPECT_EQ(c, me::Command::limit(5, me::Side::Sell, 123, 77));
}

namespace {
// Payload whose words are all derived from `seq`: a torn or stale read (broken
// acquire/release pairing) shows up as an inconsistent payload.
struct Payload {
  std::uint64_t seq, inv, mul, mix;
  static Payload make(std::uint64_t s) { return {s, ~s, s * 0x9E3779B97F4A7C15ull, s ^ 0xABCDEF}; }
  bool ok(std::uint64_t expect) const { return seq == expect && inv == ~expect && mul == expect * 0x9E3779B97F4A7C15ull && mix == (expect ^ 0xABCDEF); }
};

void stress(std::size_t capacity, std::uint64_t n) {
  SpscRing<Payload> ring(capacity);
  std::atomic<bool> bad{false};
  std::uint64_t consumed = 0;
  std::thread consumer([&] {
    Payload p;
    std::uint64_t expect = 0;
    while (expect < n) {
      if (ring.try_pop(p)) {
        if (!p.ok(expect)) {
          bad = true;
          return;
        }
        ++expect;
      }
    }
    consumed = expect;
  });
  std::thread producer([&] {
    for (std::uint64_t i = 0; i < n; ++i)
      while (!ring.try_push(Payload::make(i))) {
      }
  });
  producer.join();
  consumer.join();
  EXPECT_FALSE(bad.load());
  EXPECT_EQ(consumed, n);
}
}  // namespace

TEST(SpscRingStress, TwoThreadsTinyRing) { stress(2, 500000); }
TEST(SpscRingStress, TwoThreadsSmallRing) { stress(64, 2000000); }
TEST(SpscRingStress, TwoThreadsLargeRing) { stress(1 << 16, 4000000); }

TEST(SpscRingStress, PeekPopConsumerSeesEverythingInOrder) {
  SpscRing<Payload> ring(256);
  const std::uint64_t n = 1000000;
  std::atomic<bool> bad{false};
  std::thread consumer([&] {
    std::uint64_t expect = 0;
    while (expect < n) {
      if (const Payload* p = ring.peek()) {
        if (!p->ok(expect)) {
          bad = true;
          return;
        }
        ring.pop();
        ++expect;
      }
    }
  });
  for (std::uint64_t i = 0; i < n; ++i)
    while (!ring.try_push(Payload::make(i))) {
    }
  consumer.join();
  EXPECT_FALSE(bad.load());
}
