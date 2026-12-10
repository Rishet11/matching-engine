// ITCH message dispatch: validates every message length against the ITCH 5.0 size table,
// counts messages per type, tracks the stock directory ('R') and drives an ItchBook.
#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

#include "me/itch/book.hpp"
#include "me/itch/messages.hpp"

namespace me::itch {

struct MessageCounts {
  std::array<std::uint64_t, 256> by_type{};
  std::array<std::uint64_t, 256> size_mismatch_by_type{};
  std::uint64_t total = 0;
  std::uint64_t size_mismatch = 0;  // length prefix != ITCH 5.0 table (message skipped)
  std::uint64_t bad_side = 0;       // add order with a side byte other than B/S (skipped)
  std::uint64_t last_timestamp = 0;
};

class SymbolDirectory {
 public:
  void set(std::uint16_t locate, const std::uint8_t* name8) {
    std::memcpy(names_[locate].data(), name8, 8);
    known_[locate] = true;
  }
  bool known(std::uint16_t locate) const { return known_[locate]; }
  std::string name(std::uint16_t locate) const {
    std::string s(names_[locate].data(), 8);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
  }
  // Locates sorted by symbol name (then locate), for deterministic snapshots.
  std::vector<std::uint16_t> sorted_locates() const {
    std::vector<std::uint16_t> v;
    for (std::size_t i = 0; i < known_.size(); ++i)
      if (known_[i]) v.push_back(static_cast<std::uint16_t>(i));
    std::sort(v.begin(), v.end(), [&](std::uint16_t a, std::uint16_t b) {
      const std::string na = name(a), nb = name(b);
      return na != nb ? na < nb : a < b;
    });
    return v;
  }
  std::size_t count() const { return static_cast<std::size_t>(std::count(known_.begin(), known_.end(), true)); }
  // locate of a symbol name, or -1
  int find(const std::string& sym) const {
    for (std::size_t i = 0; i < known_.size(); ++i)
      if (known_[i] && name(static_cast<std::uint16_t>(i)) == sym) return static_cast<int>(i);
    return -1;
  }

 private:
  std::array<std::array<char, 8>, 65536> names_{};
  std::array<bool, 65536> known_{};
};

template <class Book>
class Replayer {
 public:
  explicit Replayer(Book& book) : book_(book) {}

  void process(const std::uint8_t* m, std::uint16_t len) {
    const std::uint8_t type = m[0];
    ++counts_.total;
    ++counts_.by_type[type];
    if (len != kMsgLen[type]) {  // wrong size for this type (or unknown type): count and skip
      ++counts_.size_mismatch;
      ++counts_.size_mismatch_by_type[type];
      return;
    }
    switch (type) {
      case 'A':
      case 'F': {
        const std::uint8_t sc = m[off::kAddSide];
        if (sc != 'B' && sc != 'S') {
          ++counts_.bad_side;
          break;
        }
        book_.add(be64(m + off::kAddRef), be16(m + off::kLocate), sc == 'B' ? Side::Buy : Side::Sell,
                  be32(m + off::kAddPrice), be32(m + off::kAddShares));
        break;
      }
      case 'E': book_.reduce(be64(m + off::kExecRef), be32(m + off::kExecShares)); break;
      case 'C': book_.reduce(be64(m + off::kExecRef), be32(m + off::kExecShares)); break;
      case 'X': book_.reduce(be64(m + off::kCancelRef), be32(m + off::kCancelShares)); break;
      case 'D': book_.remove(be64(m + off::kDeleteRef)); break;
      case 'U':
        book_.replace(be64(m + off::kReplOldRef), be64(m + off::kReplNewRef), be32(m + off::kReplShares),
                      be32(m + off::kReplPrice));
        break;
      case 'R': dir_.set(be16(m + off::kLocate), m + off::kStockDir); break;
      default: break;  // S, H, Y, L, V, W, K, J, h, P, Q, B, I, N, O: no effect on the displayed book
    }
  }

  const MessageCounts& counts() const { return counts_; }
  const SymbolDirectory& directory() const { return dir_; }
  Book& book() { return book_; }

  // One TSV line per stock that currently has resting orders (sorted by symbol):
  // idx symbol bid_px bid_qty ask_px ask_qty orders bid_shares ask_shares bid_levels ask_levels
  void write_snapshot(std::FILE* f, std::uint64_t msg_index) const {
    for (std::uint16_t loc : dir_.sorted_locates()) {
      const SymbolSummary s = book_.summarize(loc);
      if (s.orders == 0) continue;
      std::fprintf(f, "%llu\t%s\t%u\t%llu\t%u\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\n", (unsigned long long)msg_index,
                   dir_.name(loc).c_str(), s.top.has_bid ? s.top.bid : 0u, (unsigned long long)(s.top.has_bid ? s.top.bid_qty : 0),
                   s.top.has_ask ? s.top.ask : 0u, (unsigned long long)(s.top.has_ask ? s.top.ask_qty : 0),
                   (unsigned long long)s.orders, (unsigned long long)s.bid_shares, (unsigned long long)s.ask_shares,
                   (unsigned long long)s.bid_levels, (unsigned long long)s.ask_levels);
    }
  }

  // type<TAB>count for every type seen, ascending by type byte.
  void write_counts(std::FILE* f) const {
    for (int t = 0; t < 256; ++t)
      if (counts_.by_type[t]) std::fprintf(f, "%c\t%llu\n", t, (unsigned long long)counts_.by_type[t]);
    std::fprintf(f, "TOTAL\t%llu\n", (unsigned long long)counts_.total);
  }

 private:
  Book& book_;
  SymbolDirectory dir_;
  MessageCounts counts_;
};

}  // namespace me::itch
