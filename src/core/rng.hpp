#pragma once
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace simrun {

// xoshiro256** (Blackman & Vigna, public domain), written out here so results never depend on
// a standard library's own random functions. Each run gets a stream from the main seed + run number.
class Rng {
 public:
  Rng(std::uint64_t seed, std::uint64_t run) {
    std::uint64_t x = seed;
    x = mix(x) ^ run;
    for (auto& word : s_) word = mix(x);
  }
  static Rng from_state(std::array<std::uint64_t, 4> state) {
    Rng rng(0, 0);
    rng.s_ = state;
    return rng;
  }

  std::uint64_t next() {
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

  double uniform() { return static_cast<double>(next() >> 11) * 0x1.0p-53; }  // 0 <= x < 1
  double uniform(double low, double high) { return low + (high - low) * uniform(); }
  // Certain and impossible things do not use up a random number.
  bool chance(double probability) { return probability >= 1 || (probability > 0 && uniform() < probability); }

  // Whole number from low to high, both included, every value equally likely.
  std::int64_t between(std::int64_t low, std::int64_t high) {
    const std::uint64_t span = static_cast<std::uint64_t>(high) - static_cast<std::uint64_t>(low) + 1;
    std::uint64_t x = next();
    if (span != 0) {
      const std::uint64_t unfair = (0 - span) % span;  // values below this would make some results likelier
      while (x < unfair) x = next();
      x %= span;
    }
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(low) + x);
  }

  // Bell curve with average 0 and standard deviation 1 (Box-Muller).
  double normal() {
    const double radius = std::sqrt(-2.0 * std::log(1.0 - uniform()));
    return radius * std::cos(2.0 * std::numbers::pi * uniform());
  }

 private:
  // splitmix64
  static std::uint64_t mix(std::uint64_t& x) {
    std::uint64_t z = (x += 0x9E3779B97F4A7C15u);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
    return z ^ (z >> 31);
  }
  std::array<std::uint64_t, 4> s_;
};

}  // namespace simrun
