// Open-addressing hash map keyed by 64-bit ids.
//
//  * Linear probing, power-of-two capacity, Fibonacci (multiplicative) hashing.
//  * Max load factor 0.5: probe sequences stay ~1-2 slots at the price of memory.
//  * Deletion by backward shift (no tombstones), so lookups never degrade over
//    a long insert/erase workload.
//  * Keys and values live in one 16-byte slot: a hit is a single cache line.
//  * Pre-sized at construction; growth (a rehash allocation) is possible but is
//    counted in growth_count() so benchmarks can prove it never happens on the
//    hot path.
//  * The key ~0 is the empty marker and cannot be stored.
#pragma once

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace me {

template <class V>
class FlatHashMap {
  static_assert(std::is_trivially_copyable_v<V>, "FlatHashMap values must be trivially copyable");

 public:
  using Key = std::uint64_t;
  static constexpr Key kEmpty = ~Key{0};

  // `expected` = number of elements that must fit without rehashing.
  explicit FlatHashMap(std::size_t expected = 16) { init(capacity_for(expected)); }

  std::size_t size() const noexcept { return size_; }
  std::size_t capacity() const noexcept { return slots_.size(); }
  std::size_t growth_count() const noexcept { return growths_; }
  bool empty() const noexcept { return size_ == 0; }

  V* find(Key k) noexcept {
    assert(k != kEmpty);
    std::size_t i = home(k);
    for (;;) {
      Slot& s = slots_[i];
      if (s.key == k) return &s.val;
      if (s.key == kEmpty) return nullptr;
      i = (i + 1) & mask_;
    }
  }
  const V* find(Key k) const noexcept { return const_cast<FlatHashMap*>(this)->find(k); }
  bool contains(Key k) const noexcept { return find(k) != nullptr; }

  // Returns false (and leaves the map unchanged) if the key already exists.
  bool insert(Key k, const V& v) {
    assert(k != kEmpty);
    if (size_ >= grow_at_) grow();
    std::size_t i = home(k);
    for (;;) {
      Slot& s = slots_[i];
      if (s.key == k) return false;
      if (s.key == kEmpty) {
        s.key = k;
        s.val = v;
        ++size_;
        return true;
      }
      i = (i + 1) & mask_;
    }
  }

  // Returns true if the key was present.
  bool erase(Key k) noexcept {
    std::size_t i = home(k);
    for (;;) {
      if (slots_[i].key == k) break;
      if (slots_[i].key == kEmpty) return false;
      i = (i + 1) & mask_;
    }
    // Backward-shift deletion: pull later members of the cluster into the hole
    // whenever their home slot is not strictly between the hole and them.
    std::size_t j = i;
    for (;;) {
      j = (j + 1) & mask_;
      if (slots_[j].key == kEmpty) break;
      const std::size_t h = home(slots_[j].key);
      const bool movable = (i <= j) ? (h <= i || h > j) : (h <= i && h > j);
      if (movable) {
        slots_[i] = slots_[j];
        i = j;
      }
    }
    slots_[i].key = kEmpty;
    --size_;
    return true;
  }

  template <class F>
  void for_each(F&& f) const {
    for (const Slot& s : slots_)
      if (s.key != kEmpty) f(s.key, s.val);
  }

  // Longest probe distance of any stored key (diagnostics / tests).
  std::size_t max_probe_distance() const {
    std::size_t worst = 0;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
      if (slots_[i].key == kEmpty) continue;
      worst = std::max(worst, (i - home(slots_[i].key)) & mask_);
    }
    return worst;
  }

 private:
  struct Slot {
    Key key;
    V val;
  };

  static std::size_t capacity_for(std::size_t expected) {
    std::size_t want = expected * 2 + 2;  // load factor <= 0.5
    return std::bit_ceil(want < 16 ? std::size_t{16} : want);
  }

  void init(std::size_t cap) {
    slots_.assign(cap, Slot{kEmpty, V{}});
    mask_ = cap - 1;
    shift_ = 64 - static_cast<unsigned>(std::countr_zero(cap));
    grow_at_ = cap / 2;
    size_ = 0;
  }

  std::size_t home(Key k) const noexcept {
    return static_cast<std::size_t>((k * 0x9E3779B97F4A7C15ull) >> shift_);
  }

  void grow() {
    std::vector<Slot> old = std::move(slots_);
    init(old.size() * 2);
    ++growths_;
    for (const Slot& s : old)
      if (s.key != kEmpty) insert(s.key, s.val);
  }

  std::vector<Slot> slots_;
  std::size_t mask_ = 0;
  unsigned shift_ = 0;
  std::size_t grow_at_ = 0;
  std::size_t size_ = 0;
  std::size_t growths_ = 0;
};

}  // namespace me
