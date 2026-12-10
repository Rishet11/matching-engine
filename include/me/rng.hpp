// Small deterministic PRNG (xoshiro256**) so synthetic streams are identical
// on every platform and standard library (std::uniform_int_distribution is
// implementation-defined, so it is not used anywhere in the generator).
#pragma once

#include <bit>
#include <cstdint>

namespace me {

class Rng {
 public:
  explicit Rng(std::uint64_t seed = 1) {
    // splitmix64 seeding
    for (auto& w : s_) {
      seed += 0x9E3779B97F4A7C15ull;
      std::uint64_t z = seed;
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
      w = z ^ (z >> 31);
    }
  }
  std::uint64_t next() noexcept {
    const std::uint64_t result = std::rotl(s_[1] * 5, 7) * 9;
    const std::uint64_t t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = std::rotl(s_[3], 45);
    return result;
  }
  std::uint32_t next32() noexcept { return static_cast<std::uint32_t>(next() >> 32); }
  // Uniform in [0, n) (multiply-shift; negligible bias for n << 2^32).
  std::uint32_t below(std::uint32_t n) noexcept {
    return static_cast<std::uint32_t>((static_cast<std::uint64_t>(next32()) * n) >> 32);
  }
  // Uniform in [lo, hi] inclusive.
  std::int64_t range(std::int64_t lo, std::int64_t hi) noexcept {
    return lo + static_cast<std::int64_t>(below(static_cast<std::uint32_t>(hi - lo + 1)));
  }
  // True with probability threshold/2^32 (threshold from threshold_for()).
  bool chance(std::uint32_t threshold) noexcept { return next32() < threshold; }
  static std::uint32_t threshold_for(double p) noexcept {
    if (p <= 0.0) return 0;
    if (p >= 1.0) return 0xFFFFFFFFu;
    return static_cast<std::uint32_t>(p * 4294967296.0);
  }
  // Geometric(1/2): P(k) = 2^-(k+1), capped.
  unsigned geometric(unsigned cap) noexcept {
    const unsigned g = static_cast<unsigned>(std::countr_zero(next() | (std::uint64_t{1} << 63)));
    return g < cap ? g : cap;
  }

 private:
  std::uint64_t s_[4];
};

}  // namespace me
