#include <gtest/gtest.h>
#include <zlib.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <random>

#include "itch_builder.hpp"
#include "me/itch/reader.hpp"
#include "me/itch/parse_only.hpp"
#include "me/itch/replay.hpp"

using namespace me;
using namespace me::itch;
using me::test::ItchBuilder;

namespace {
std::string tmp_path(const char* name) { return std::string("/tmp/me_test_") + std::to_string(::getpid()) + "_" + name; }

template <class Book>
struct Run {
  Book book{1024};
  Replayer<Book> rep{book};
  void feed(const std::vector<std::uint8_t>& bytes) {
    std::size_t p = 0;
    while (p + 2 <= bytes.size()) {
      const std::uint16_t len = be16(bytes.data() + p);
      rep.process(bytes.data() + p + 2, len);
      p += 2u + len;
    }
    ASSERT_EQ(p, bytes.size());
  }
};
}  // namespace

TEST(ItchMessages, LengthTableMatchesSpec) {
  EXPECT_EQ(kMsgLen['S'], 12);
  EXPECT_EQ(kMsgLen['R'], 39);
  EXPECT_EQ(kMsgLen['H'], 25);
  EXPECT_EQ(kMsgLen['Y'], 20);
  EXPECT_EQ(kMsgLen['L'], 26);
  EXPECT_EQ(kMsgLen['V'], 35);
  EXPECT_EQ(kMsgLen['W'], 12);
  EXPECT_EQ(kMsgLen['K'], 28);
  EXPECT_EQ(kMsgLen['J'], 35);
  EXPECT_EQ(kMsgLen['h'], 21);
  EXPECT_EQ(kMsgLen['A'], 36);
  EXPECT_EQ(kMsgLen['F'], 40);
  EXPECT_EQ(kMsgLen['E'], 31);
  EXPECT_EQ(kMsgLen['C'], 36);
  EXPECT_EQ(kMsgLen['X'], 23);
  EXPECT_EQ(kMsgLen['D'], 19);
  EXPECT_EQ(kMsgLen['U'], 35);
  EXPECT_EQ(kMsgLen['P'], 44);
  EXPECT_EQ(kMsgLen['Q'], 40);
  EXPECT_EQ(kMsgLen['B'], 19);
  EXPECT_EQ(kMsgLen['I'], 50);
  EXPECT_EQ(kMsgLen['N'], 20);
  EXPECT_EQ(kMsgLen['Z'], 0);
}

TEST(ItchMessages, BuilderProducesSpecSizedMessages) {
  // The test encoder is independent of the decoder: its output must match the size table.
  ItchBuilder b;
  b.add(1, 1, 'B', 1, "X", 1);
  b.add(1, 1, 'B', 1, "X", 1, true);
  b.executed(1, 1, 1);
  b.executed_price(1, 1, 1, 1);
  b.cancel(1, 1, 1);
  b.del(1, 1);
  b.replace(1, 2, 1, 1, 1);
  b.directory(1, "X");
  b.trade(1);
  b.system_event('O');
  const char types[] = {'A', 'F', 'E', 'C', 'X', 'D', 'U', 'R', 'P', 'S'};
  std::size_t p = 0;
  for (char t : types) {
    const std::uint16_t len = be16(b.bytes().data() + p);
    EXPECT_EQ(b.bytes()[p + 2], static_cast<std::uint8_t>(t));
    EXPECT_EQ(len, kMsgLen[static_cast<unsigned char>(t)]) << t;
    p += 2u + len;
  }
}

TEST(ItchMessages, BigEndianHelpers) {
  const std::uint8_t b[8] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
  EXPECT_EQ(be16(b), 0x0102);
  EXPECT_EQ(be32(b), 0x01020304u);
  EXPECT_EQ(be48(b), 0x010203040506ull);
  EXPECT_EQ(be64(b), 0x0102030405060708ull);
}

TEST(ItchReader, ReadsRawAndGzipAndSplitsAcrossBufferBoundaries) {
  ItchBuilder b;
  for (int i = 0; i < 5000; ++i) b.add(100 + i, 7, i % 2 ? 'B' : 'S', 10 + i, "TEST", 10000 + i);
  b.trade(7);
  const std::string raw = tmp_path("r.itch"), gz = tmp_path("r.itch.gz");
  {
    std::ofstream f(raw, std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.bytes().data()), static_cast<std::streamsize>(b.bytes().size()));
    gzFile g = gzopen(gz.c_str(), "wb");
    gzwrite(g, b.bytes().data(), static_cast<unsigned>(b.bytes().size()));
    gzclose(g);
  }
  for (const std::string& path : {raw, gz}) {
    for (std::size_t buf : {std::size_t{64}, std::size_t{1000}, std::size_t{1} << 20}) {  // tiny buffers force straddling messages
      ItchReader rd(path, buf);
      const std::uint8_t* m;
      std::uint16_t len;
      std::size_t n = 0;
      while (rd.next(m, len)) {
        if (n < 5000) {
          ASSERT_EQ(m[0], 'A');
          ASSERT_EQ(len, 36);
          ASSERT_EQ(be64(m + off::kAddRef), 100u + n);
          ASSERT_EQ(be32(m + off::kAddShares), 10u + n);
        } else {
          ASSERT_EQ(m[0], 'P');
        }
        ++n;
      }
      EXPECT_EQ(n, 5001u) << path << " buf=" << buf;
      EXPECT_FALSE(rd.truncated());
    }
  }
  std::remove(raw.c_str());
  std::remove(gz.c_str());
}

TEST(ItchReader, DetectsTruncatedTail) {
  ItchBuilder b;
  b.add(1, 1, 'B', 10, "X", 100);
  std::vector<std::uint8_t> bytes = b.bytes();
  bytes.resize(bytes.size() - 5);  // chop the end of the last message
  const std::string raw = tmp_path("t.itch");
  {
    std::ofstream f(raw, std::ios::binary);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  ItchReader rd(raw);
  const std::uint8_t* m;
  std::uint16_t len;
  EXPECT_FALSE(rd.next(m, len));
  EXPECT_TRUE(rd.truncated());
  std::remove(raw.c_str());
}

template <class Book>
class ItchBookTest : public ::testing::Test {};
using ItchBooks = ::testing::Types<ItchVariantA, ItchVariantB, ItchVariantC, ItchVariantD, ItchVariantE>;
TYPED_TEST_SUITE(ItchBookTest, ItchBooks);

TYPED_TEST(ItchBookTest, AddsBuildTopOfBookPerStock) {
  Run<TypeParam> r;
  ItchBuilder b;
  b.directory(1, "AAA");
  b.directory(2, "BBB");
  b.add(10, 1, 'B', 100, "AAA", 1000000);
  b.add(11, 1, 'B', 200, "AAA", 1000100);  // better bid
  b.add(12, 1, 'S', 300, "AAA", 1000500);
  b.add(13, 2, 'B', 50, "BBB", 2000000);   // same price space, different stock
  b.add(14, 1, 'B', 25, "AAA", 1000100, true);  // 'F' adds to the same level
  r.feed(b.bytes());
  const TopOfBook t1 = r.book.top(1), t2 = r.book.top(2);
  EXPECT_TRUE(t1.has_bid && t1.has_ask);
  EXPECT_EQ(t1.bid, 1000100u);
  EXPECT_EQ(t1.bid_qty, 225u);
  EXPECT_EQ(t1.ask, 1000500u);
  EXPECT_EQ(t1.ask_qty, 300u);
  EXPECT_EQ(t2.bid, 2000000u);
  EXPECT_FALSE(t2.has_ask);
  EXPECT_EQ(r.book.live_orders(), 5u);
  EXPECT_EQ(r.rep.counts().by_type['A'], 4u);
  EXPECT_EQ(r.rep.counts().by_type['F'], 1u);
  EXPECT_EQ(r.rep.directory().name(1), "AAA");
}

TYPED_TEST(ItchBookTest, ExecuteCancelDeleteReduceAndRemove) {
  Run<TypeParam> r;
  ItchBuilder b;
  b.directory(1, "AAA");
  b.add(10, 1, 'S', 500, "AAA", 1000000);
  b.add(11, 1, 'S', 100, "AAA", 1000000);
  b.executed(10, 1, 200);                    // E: partial execution
  EXPECT_NO_FATAL_FAILURE(r.feed(b.bytes()));
  EXPECT_EQ(r.book.top(1).ask_qty, 400u);
  ItchBuilder c;
  c.executed_price(10, 1, 100, 999000, 'N');  // C (non-printable): still reduces the order
  c.cancel(10, 1, 50);                       // X: partial cancel
  r.feed(c.bytes());
  EXPECT_EQ(r.book.top(1).ask_qty, 250u);  // 150 left of ref 10 + 100 of ref 11
  ItchBuilder d;
  d.executed(10, 1, 150);  // exactly the remainder: order disappears
  r.feed(d.bytes());
  EXPECT_EQ(r.book.live_orders(), 1u);
  EXPECT_EQ(r.book.top(1).ask_qty, 100u);
  ItchBuilder e;
  e.del(11, 1);
  r.feed(e.bytes());
  EXPECT_FALSE(r.book.top(1).has_ask);
  EXPECT_EQ(r.book.live_orders(), 0u);
  EXPECT_EQ(r.book.anomalies().total(), 0u);
}

TYPED_TEST(ItchBookTest, ReplaceInheritsSideAndStockAndLosesPriority) {
  Run<TypeParam> r;
  ItchBuilder b;
  b.directory(1, "AAA");
  b.add(10, 1, 'B', 100, "AAA", 1000000);
  b.add(11, 1, 'B', 100, "AAA", 1000000);
  b.replace(10, 12, 1, 100, 1000000);  // same price, new ref: must go behind ref 11
  r.feed(b.bytes());
  EXPECT_EQ(r.book.live_orders(), 2u);
  EXPECT_EQ(r.book.top(1).bid_qty, 200u);
  // FIFO check through the level queue: front must be ref 11, then ref 12.
  std::vector<std::uint64_t> order;
  r.book.book(1)->for_each(Side::Buy, [&](const auto& lvl) { lvl.q.for_each([&](const auto& n) { order.push_back(n.id); }); });
  EXPECT_EQ(order, (std::vector<std::uint64_t>{11, 12}));
  ItchBuilder c;
  c.replace(12, 13, 1, 40, 1000200);  // new price: moves level, inherits side Buy and stock 1
  r.feed(c.bytes());
  EXPECT_EQ(r.book.top(1).bid, 1000200u);
  EXPECT_EQ(r.book.top(1).bid_qty, 40u);
  ItchBuilder d;
  d.executed(12, 1, 1);  // old ref is dead
  r.feed(d.bytes());
  EXPECT_EQ(r.book.anomalies().unknown_ref, 1u);
}

TYPED_TEST(ItchBookTest, NonBookMessagesAreCountedButIgnored) {
  Run<TypeParam> r;
  ItchBuilder b;
  b.directory(1, "AAA");
  b.add(10, 1, 'B', 100, "AAA", 1000000);
  b.trade(1);
  b.system_event('O');
  r.feed(b.bytes());
  EXPECT_EQ(r.book.live_orders(), 1u);
  EXPECT_EQ(r.rep.counts().by_type['P'], 1u);
  EXPECT_EQ(r.rep.counts().by_type['S'], 1u);
  EXPECT_EQ(r.rep.counts().total, 4u);
  EXPECT_EQ(r.rep.counts().size_mismatch, 0u);
}

TYPED_TEST(ItchBookTest, WrongSizedMessagesAreSkippedAndCounted) {
  Run<TypeParam> r;
  ItchBuilder b;
  b.directory(1, "AAA");
  b.raw('A', 30);   // wrong length for an Add Order
  b.raw('Z', 12);   // unknown type
  b.add(10, 1, 'B', 100, "AAA", 1000000);
  r.feed(b.bytes());
  EXPECT_EQ(r.rep.counts().size_mismatch, 2u);
  EXPECT_EQ(r.book.live_orders(), 1u);
}

TYPED_TEST(ItchBookTest, AnomaliesAreCountedNotFatal) {
  Run<TypeParam> r;
  ItchBuilder b;
  b.directory(1, "AAA");
  b.add(10, 1, 'B', 100, "AAA", 1000000);
  b.add(10, 1, 'B', 50, "AAA", 1000000);  // duplicate ref
  b.executed(99, 1, 5);                   // unknown ref
  b.del(98, 1);                           // unknown ref
  b.executed(10, 1, 500);                 // more shares than remain
  b.add(11, 1, 'B', 0, "AAA", 1000000);   // zero shares
  b.add(12, 1, 'X', 10, "AAA", 1000000);  // bad side byte
  r.feed(b.bytes());
  const auto& a = r.book.anomalies();
  EXPECT_EQ(a.duplicate_ref, 1u);
  EXPECT_EQ(a.unknown_ref, 2u);
  EXPECT_EQ(a.over_reduce, 1u);
  EXPECT_EQ(a.zero_shares_add, 1u);
  EXPECT_EQ(r.rep.counts().bad_side, 1u);
  EXPECT_EQ(r.book.live_orders(), 0u);
}

TYPED_TEST(ItchBookTest, SubPennyAndFarPricesStayCorrect) {
  Run<TypeParam> r;
  ItchBuilder b;
  b.directory(1, "PENNY");
  b.add(1, 1, 'B', 100, "PENNY", 1234567);     // anchor
  b.add(2, 1, 'B', 100, "PENNY", 1234567 + 50);  // sub-tick (not a multiple of 100 units)
  b.add(3, 1, 'S', 100, "PENNY", 4000000000u);   // absurdly far ask (uint32 range)
  b.add(4, 1, 'B', 100, "PENNY", 1);             // far below
  r.feed(b.bytes());
  EXPECT_EQ(r.book.top(1).bid, 1234617u);
  EXPECT_EQ(r.book.top(1).ask, 4000000000u);
  ItchBuilder c;
  c.del(2, 1);
  c.del(1, 1);
  r.feed(c.bytes());
  EXPECT_EQ(r.book.top(1).bid, 1u);
}

// The parse-only "book" (itch_replay --variant P) must see exactly the same stream as a real book:
// identical per-type counts, and a checksum that depends on the decoded fields.
// (`::Run`: inside a TEST body the unqualified name finds testing::Test::Run() first.)
TEST(ItchParseOnly, SeesTheSameMessagesAsARealBook) {
  ItchBuilder b;
  b.directory(1, "AAA");
  b.add(10, 1, 'B', 100, "AAA", 1000000);
  b.add(11, 1, 'S', 50, "AAA", 1000100, true);
  b.executed(10, 1, 30);
  b.cancel(11, 1, 10);
  b.replace(10, 12, 1, 70, 999900);
  b.del(12, 1);
  b.trade(1);
  ::Run<ItchVariantE> real;
  ::Run<ParseOnlyBook> parse;
  real.feed(b.bytes());
  parse.feed(b.bytes());
  EXPECT_EQ(parse.rep.counts().total, real.rep.counts().total);
  for (int t = 0; t < 256; ++t) EXPECT_EQ(parse.rep.counts().by_type[t], real.rep.counts().by_type[t]) << "type " << t;
  // A real book also counts the add half of a replace ('U'); the parse-only book counts add messages only.
  EXPECT_EQ(parse.book.adds(), parse.rep.counts().by_type['A'] + parse.rep.counts().by_type['F']);
  EXPECT_EQ(real.book.adds(), parse.book.adds() + real.rep.counts().by_type['U']);
  EXPECT_EQ(parse.book.live_orders(), 0u);  // it keeps no book
  ItchBuilder b2;  // same shape, different payload -> different checksum
  b2.directory(1, "AAA");
  b2.add(10, 1, 'B', 100, "AAA", 1000001);
  ::Run<ParseOnlyBook> other;
  other.feed(b2.bytes());
  ItchBuilder b3;
  b3.directory(1, "AAA");
  b3.add(10, 1, 'B', 100, "AAA", 1000002);
  ::Run<ParseOnlyBook> other2;
  other2.feed(b3.bytes());
  EXPECT_NE(other.book.checksum(), other2.book.checksum());
}

// Randomized differential: every ITCH storage variant must agree with a trivially simple model.
TEST(ItchBookRandom, AllVariantsMatchSimpleModel) {
  struct Model {
    struct O { std::uint16_t loc; Side side; Price px; Qty qty; };
    std::map<std::uint64_t, O> orders;
    SymbolSummary summary(std::uint16_t loc) const {
      SymbolSummary s;
      std::map<Price, QtyTotal> bids, asks;
      for (const auto& [id, o] : orders) {
        if (o.loc != loc) continue;
        ++s.orders;
        (o.side == Side::Buy ? bids : asks)[o.px] += o.qty;
      }
      if (!bids.empty()) { s.top.has_bid = true; s.top.bid = bids.rbegin()->first; s.top.bid_qty = bids.rbegin()->second; }
      if (!asks.empty()) { s.top.has_ask = true; s.top.ask = asks.begin()->first; s.top.ask_qty = asks.begin()->second; }
      for (auto& [p, q] : bids) { s.bid_shares += q; ++s.bid_levels; }
      for (auto& [p, q] : asks) { s.ask_shares += q; ++s.ask_levels; }
      return s;
    }
  };
  ItchVariantA a(1000);
  ItchVariantB bb(1000);
  ItchVariantC c(1000);
  ItchVariantD d(1000);
  ItchVariantE e(1000);
  Model model;
  std::mt19937_64 rng(77);
  std::vector<std::uint64_t> live;
  std::uint64_t next_ref = 1;
  Price center[4] = {500000, 1500000, 90000, 12345678};
  auto all = [&](auto&& f) { f(a); f(bb); f(c); f(d); f(e); };
  for (int step = 0; step < 60000; ++step) {
    if (step % 4000 == 0)
      for (auto& cc : center) cc = static_cast<Price>(10000 + rng() % 20000000);
    const unsigned op = static_cast<unsigned>(rng() % 100);
    if (live.empty() || op < 50) {
      const std::uint16_t loc = static_cast<std::uint16_t>(1 + rng() % 4);
      const Side s = (rng() & 1) ? Side::Buy : Side::Sell;
      Price px = center[loc - 1] + static_cast<Price>(rng() % 20000);
      if (rng() % 3) px -= px % 100;
      const Qty q = static_cast<Qty>(1 + rng() % 1000);
      const std::uint64_t ref = next_ref++;
      all([&](auto& bk) { bk.add(ref, loc, s, px, q); });
      model.orders[ref] = {loc, s, px, q};
      live.push_back(ref);
    } else {
      const std::size_t i = rng() % live.size();
      const std::uint64_t ref = live[i];
      auto& mo = model.orders[ref];
      if (op < 70) {  // partial or full reduce
        const Qty q = static_cast<Qty>(1 + rng() % mo.qty);
        all([&](auto& bk) { bk.reduce(ref, q); });
        if (q >= mo.qty) {
          model.orders.erase(ref);
          live[i] = live.back();
          live.pop_back();
        } else {
          mo.qty -= q;
        }
      } else if (op < 85) {  // delete
        all([&](auto& bk) { bk.remove(ref); });
        model.orders.erase(ref);
        live[i] = live.back();
        live.pop_back();
      } else {  // replace
        const std::uint64_t nref = next_ref++;
        Price px = mo.px + static_cast<Price>(rng() % 500) - 250;
        if (rng() % 3) px -= px % 100;
        const Qty q = static_cast<Qty>(1 + rng() % 1000);
        const auto old = mo;
        all([&](auto& bk) { bk.replace(ref, nref, q, px); });
        model.orders.erase(ref);
        model.orders[nref] = {old.loc, old.side, px, q};
        live[i] = nref;
      }
    }
    if (step % 211 == 0 || step == 59999) {
      for (std::uint16_t loc = 1; loc <= 4; ++loc) {
        const SymbolSummary want = model.summary(loc);
        auto check = [&](auto& bk, const char* name) {
          const SymbolSummary got = bk.summarize(loc);
          ASSERT_EQ(got.top, want.top) << name << " step " << step << " loc " << loc;
          ASSERT_EQ(got.orders, want.orders) << name;
          ASSERT_EQ(got.bid_shares, want.bid_shares) << name;
          ASSERT_EQ(got.ask_shares, want.ask_shares) << name;
          ASSERT_EQ(got.bid_levels, want.bid_levels) << name;
          ASSERT_EQ(got.ask_levels, want.ask_levels) << name;
        };
        check(a, "A");
        check(bb, "B");
        check(c, "C");
        check(d, "D");
        check(e, "E");
      }
    }
  }
  EXPECT_EQ(e.live_orders(), model.orders.size());
  EXPECT_EQ(e.anomalies().total(), 0u);
}
