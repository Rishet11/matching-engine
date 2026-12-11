// A "book" that does no book work: it only folds every decoded field into a checksum, so the optimizer
// cannot discard the decoding. Replayer<ParseOnlyBook> therefore costs exactly
//   reader framing + length validation + per-type counting + big-endian field decoding + dispatch
// and nothing else. Subtracting its time from a real book's time splits "parse" from "book" cost.
// (The checksum is printed by itch_replay, variant P, so the work is observable.)
#pragma once

#include <cstdint>

#include "me/itch/book.hpp"

namespace me::itch {

class ParseOnlyBook {
 public:
  explicit ParseOnlyBook(std::size_t /*expected_orders*/ = 0) {}

  bool add(std::uint64_t ref, std::uint16_t locate, Side side, Price price, Qty shares) {
    ++adds_;
    mix(ref);
    mix((static_cast<std::uint64_t>(locate) << 40) ^ (static_cast<std::uint64_t>(side) << 32) ^ price);
    mix(shares);
    return true;
  }
  bool reduce(std::uint64_t ref, Qty shares) {
    mix(ref);
    mix(shares);
    return true;
  }
  bool remove(std::uint64_t ref) {
    mix(ref);
    return true;
  }
  bool replace(std::uint64_t old_ref, std::uint64_t new_ref, Qty shares, Price price) {
    mix(old_ref);
    mix(new_ref);
    mix((static_cast<std::uint64_t>(shares) << 32) ^ price);
    return true;
  }
  SymbolSummary summarize(std::uint16_t) const { return {}; }

  std::uint64_t live_orders() const { return 0; }
  std::uint64_t peak_live_orders() const { return 0; }
  std::uint64_t adds() const { return adds_; }
  const BookAnomalies& anomalies() const { return anomalies_; }
  std::size_t growth_events() const { return 0; }
  std::uint64_t checksum() const { return sum_; }

 private:
  void mix(std::uint64_t v) { sum_ = (sum_ ^ v) * 0x9E3779B97F4A7C15ull; }
  std::uint64_t sum_ = 0, adds_ = 0;
  BookAnomalies anomalies_;
};

}  // namespace me::itch
