// Lock-free single-producer / single-consumer ring buffer.
//
//  * Capacity is rounded up to a power of two (index masking instead of modulo).
//  * Producer state {tail, cached head} and consumer state {head, cached tail}
//    each live on their own 64-byte cache line, and the slot array on its own
//    lines, so the two threads only ever share the lines that carry the actual
//    hand-off (no false sharing).
//  * Each side keeps a private cached copy of the other side's index and only
//    re-reads the shared atomic (an acquire load, i.e. a cache miss) when the
//    cached value says the ring looks full / empty. Under steady streaming this
//    amortises the cross-core traffic over many elements.
//  * Memory ordering: the producer publishes with a release store to `tail`
//    after writing the slot; the consumer observes it with an acquire load, so
//    the slot contents are visible. Symmetrically the consumer releases `head`
//    after reading a slot and the producer acquires it before reusing the slot.
//  * T must be trivially copyable. Exactly one producer thread and one consumer
//    thread may use the ring at a time.
#pragma once

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>

namespace me {

inline constexpr std::size_t kCacheLine = 64;

template <class T>
class SpscRing {
  static_assert(std::is_trivially_copyable_v<T>, "SpscRing slots are copied with plain assignment");

 public:
  explicit SpscRing(std::size_t min_capacity)
      : cap_(std::bit_ceil(min_capacity < 2 ? std::size_t{2} : min_capacity)),
        mask_(cap_ - 1),
        buf_(static_cast<T*>(::operator new[](cap_ * sizeof(T), std::align_val_t(kCacheLine)))) {}
  ~SpscRing() { ::operator delete[](buf_, std::align_val_t(kCacheLine)); }
  SpscRing(const SpscRing&) = delete;
  SpscRing& operator=(const SpscRing&) = delete;

  std::size_t capacity() const noexcept { return cap_; }

  // ---- producer side ----
  bool try_push(const T& v) noexcept {
    const std::size_t t = tail_.load(std::memory_order_relaxed);
    if (t - cached_head_ == cap_) {
      cached_head_ = head_.load(std::memory_order_acquire);
      if (t - cached_head_ == cap_) return false;  // full
    }
    buf_[t & mask_] = v;
    tail_.store(t + 1, std::memory_order_release);
    return true;
  }

  // ---- consumer side ----
  bool try_pop(T& out) noexcept {
    const std::size_t h = head_.load(std::memory_order_relaxed);
    if (h == cached_tail_) {
      cached_tail_ = tail_.load(std::memory_order_acquire);
      if (h == cached_tail_) return false;  // empty
    }
    out = buf_[h & mask_];
    head_.store(h + 1, std::memory_order_release);
    return true;
  }

  // Zero-copy variant: peek() returns the oldest element (or nullptr), pop() releases it.
  const T* peek() noexcept {
    const std::size_t h = head_.load(std::memory_order_relaxed);
    if (h == cached_tail_) {
      cached_tail_ = tail_.load(std::memory_order_acquire);
      if (h == cached_tail_) return nullptr;
    }
    return &buf_[h & mask_];
  }
  void pop() noexcept { head_.store(head_.load(std::memory_order_relaxed) + 1, std::memory_order_release); }

  // Approximate (racy) occupancy; for diagnostics only.
  std::size_t size_approx() const noexcept {
    return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
  }

 private:
  const std::size_t cap_;
  const std::size_t mask_;
  T* const buf_;
  // Producer-owned line
  alignas(kCacheLine) std::atomic<std::size_t> tail_{0};
  std::size_t cached_head_ = 0;
  // Consumer-owned line
  alignas(kCacheLine) std::atomic<std::size_t> head_{0};
  std::size_t cached_tail_ = 0;
  // keep whatever follows the object off the consumer line
  alignas(kCacheLine) char pad_[kCacheLine - 1] = {};
};

}  // namespace me
