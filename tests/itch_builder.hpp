// Builds ITCH 5.0 byte streams for tests (the test-side encoder is deliberately written
// from the spec independently of the decoder offsets in me/itch/messages.hpp).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace me::test {

class ItchBuilder {
 public:
  const std::vector<std::uint8_t>& bytes() const { return out_; }
  std::size_t messages() const { return n_; }

  void add(std::uint64_t ref, std::uint16_t loc, char side, std::uint32_t shares, const std::string& stock,
           std::uint32_t price, bool mpid = false, std::uint64_t ts = 1) {
    begin(mpid ? 'F' : 'A', loc, ts);
    u64(ref);
    out_.push_back(static_cast<std::uint8_t>(side));
    u32(shares);
    name(stock);
    u32(price);
    if (mpid) name4("NSDQ");
    end();
  }
  void executed(std::uint64_t ref, std::uint16_t loc, std::uint32_t shares, std::uint64_t match = 7, std::uint64_t ts = 1) {
    begin('E', loc, ts);
    u64(ref);
    u32(shares);
    u64(match);
    end();
  }
  void executed_price(std::uint64_t ref, std::uint16_t loc, std::uint32_t shares, std::uint32_t price, char printable = 'Y',
                      std::uint64_t match = 8, std::uint64_t ts = 1) {
    begin('C', loc, ts);
    u64(ref);
    u32(shares);
    u64(match);
    out_.push_back(static_cast<std::uint8_t>(printable));
    u32(price);
    end();
  }
  void cancel(std::uint64_t ref, std::uint16_t loc, std::uint32_t shares, std::uint64_t ts = 1) {
    begin('X', loc, ts);
    u64(ref);
    u32(shares);
    end();
  }
  void del(std::uint64_t ref, std::uint16_t loc, std::uint64_t ts = 1) {
    begin('D', loc, ts);
    u64(ref);
    end();
  }
  void replace(std::uint64_t old_ref, std::uint64_t new_ref, std::uint16_t loc, std::uint32_t shares, std::uint32_t price,
               std::uint64_t ts = 1) {
    begin('U', loc, ts);
    u64(old_ref);
    u64(new_ref);
    u32(shares);
    u32(price);
    end();
  }
  void directory(std::uint16_t loc, const std::string& stock, std::uint64_t ts = 1) {
    begin('R', loc, ts);
    name(stock);
    out_.push_back('Q');  // market category
    out_.push_back('N');  // financial status
    u32(100);             // round lot size
    out_.push_back('N');  // round lots only
    out_.push_back('C');  // issue classification
    out_.push_back('Z');
    out_.push_back(' ');  // issue sub-type (2)
    out_.push_back('P');  // authenticity
    out_.push_back('N');  // short sale threshold
    out_.push_back(' ');  // IPO flag
    out_.push_back('1');  // LULD tier
    out_.push_back('N');  // ETP flag
    u32(0);               // ETP leverage
    out_.push_back('N');  // inverse
    end();
  }
  void trade(std::uint16_t loc, std::uint64_t ts = 1) {  // 'P' (44 bytes): does not touch the book
    begin('P', loc, ts);
    u64(0);
    out_.push_back('B');
    u32(100);
    name("AAPL");
    u32(1000000);
    u64(99);
    end();
  }
  void system_event(char code, std::uint64_t ts = 1) {  // 'S'
    begin('S', 0, ts);
    out_.push_back(static_cast<std::uint8_t>(code));
    end();
  }
  // Arbitrary framed message (for malformed-size tests).
  void raw(char type, std::size_t payload_len) {
    out_.push_back(static_cast<std::uint8_t>(payload_len >> 8));
    out_.push_back(static_cast<std::uint8_t>(payload_len));
    out_.push_back(static_cast<std::uint8_t>(type));
    for (std::size_t i = 1; i < payload_len; ++i) out_.push_back(0);
    ++n_;
  }

 private:
  void begin(char type, std::uint16_t loc, std::uint64_t ts) {
    start_ = out_.size();
    out_.push_back(0);  // length placeholders
    out_.push_back(0);
    out_.push_back(static_cast<std::uint8_t>(type));
    out_.push_back(static_cast<std::uint8_t>(loc >> 8));
    out_.push_back(static_cast<std::uint8_t>(loc));
    out_.push_back(0);  // tracking number
    out_.push_back(0);
    for (int i = 5; i >= 0; --i) out_.push_back(static_cast<std::uint8_t>(ts >> (8 * i)));
  }
  void end() {
    const std::size_t len = out_.size() - start_ - 2;
    out_[start_] = static_cast<std::uint8_t>(len >> 8);
    out_[start_ + 1] = static_cast<std::uint8_t>(len);
    ++n_;
  }
  void u32(std::uint32_t v) {
    for (int i = 3; i >= 0; --i) out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  }
  void u64(std::uint64_t v) {
    for (int i = 7; i >= 0; --i) out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  }
  void name(const std::string& s) {
    for (std::size_t i = 0; i < 8; ++i) out_.push_back(i < s.size() ? static_cast<std::uint8_t>(s[i]) : ' ');
  }
  void name4(const std::string& s) {
    for (std::size_t i = 0; i < 4; ++i) out_.push_back(i < s.size() ? static_cast<std::uint8_t>(s[i]) : ' ');
  }

  std::vector<std::uint8_t> out_;
  std::size_t start_ = 0, n_ = 0;
};

}  // namespace me::test
