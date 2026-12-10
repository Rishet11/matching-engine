// NASDAQ TotalView-ITCH 5.0 wire format helpers.
//
// File framing (as published at emi.nasdaq.com): each message is preceded by a 2-byte
// BIG-ENDIAN length, followed by that many payload bytes; payload byte 0 is the message type.
// All integers are big-endian; timestamps are 6-byte nanoseconds since midnight; prices are
// uint32 with 4 implied decimals; order reference numbers are unique across all stocks for
// the day; stock names are 8 ASCII chars, space padded; the stock locate code in every
// message maps to a symbol through that day's Stock Directory ('R') messages.
//
// Common header (11 bytes): type(1) locate(2) tracking(2) timestamp(6).
#pragma once

#include <array>
#include <cstdint>
#include <cstring>

namespace me::itch {

// Payload length (including the type byte) of every ITCH 5.0 message type; 0 = not an ITCH 5.0 type.
constexpr std::array<std::uint16_t, 256> make_length_table() {
  std::array<std::uint16_t, 256> t{};
  auto set = [&](char c, std::uint16_t n) { t[static_cast<unsigned char>(c)] = n; };
  set('S', 12);  // System Event
  set('R', 39);  // Stock Directory
  set('H', 25);  // Stock Trading Action
  set('Y', 20);  // Reg SHO Short Sale Price Test Restricted Indicator
  set('L', 26);  // Market Participant Position
  set('V', 35);  // MWCB Decline Level
  set('W', 12);  // MWCB Status
  set('K', 28);  // IPO Quoting Period Update
  set('J', 35);  // LULD Auction Collar
  set('h', 21);  // Operational Halt
  set('A', 36);  // Add Order (no MPID)
  set('F', 40);  // Add Order with MPID attribution
  set('E', 31);  // Order Executed
  set('C', 36);  // Order Executed With Price
  set('X', 23);  // Order Cancel (partial)
  set('D', 19);  // Order Delete
  set('U', 35);  // Order Replace
  set('P', 44);  // Trade (non-cross)
  set('Q', 40);  // Cross Trade
  set('B', 19);  // Broken Trade
  set('I', 50);  // NOII
  set('N', 20);  // Retail Price Improvement Indicator
  set('O', 48);  // Direct Listing with Capital Raise Price Discovery (5.0 amendment)
  return t;
}
inline constexpr std::array<std::uint16_t, 256> kMsgLen = make_length_table();

inline std::uint16_t be16(const std::uint8_t* p) noexcept {
  return static_cast<std::uint16_t>((p[0] << 8) | p[1]);
}
inline std::uint32_t be32(const std::uint8_t* p) noexcept {
  std::uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
inline std::uint64_t be64(const std::uint8_t* p) noexcept {
  std::uint64_t v;
  std::memcpy(&v, p, 8);
  return __builtin_bswap64(v);
}
inline std::uint64_t be48(const std::uint8_t* p) noexcept {
  return (static_cast<std::uint64_t>(be16(p)) << 32) | be32(p + 2);
}

// Field offsets (from the start of the payload, i.e. the type byte).
namespace off {
inline constexpr unsigned kLocate = 1;
inline constexpr unsigned kTimestamp = 5;
inline constexpr unsigned kStockDir = 11;  // 'R': stock[8]
// 'A'/'F' Add Order
inline constexpr unsigned kAddRef = 11, kAddSide = 19, kAddShares = 20, kAddStock = 24, kAddPrice = 32;
// 'E' Order Executed / 'C' Order Executed With Price
inline constexpr unsigned kExecRef = 11, kExecShares = 19, kExecMatch = 23, kExecPrintable = 31, kExecPrice = 32;
// 'X' Order Cancel
inline constexpr unsigned kCancelRef = 11, kCancelShares = 19;
// 'D' Order Delete
inline constexpr unsigned kDeleteRef = 11;
// 'U' Order Replace
inline constexpr unsigned kReplOldRef = 11, kReplNewRef = 19, kReplShares = 27, kReplPrice = 31;
}  // namespace off

constexpr bool affects_book(char type) noexcept {
  return type == 'A' || type == 'F' || type == 'E' || type == 'C' || type == 'X' || type == 'D' || type == 'U';
}

}  // namespace me::itch
