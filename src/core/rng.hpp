#pragma once
#include <algorithm>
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

  // How many tries until the first success, both included, but never more than `most`.
  // One random number does the work of the whole loop (inversion of the geometric distribution).
  double tries(double probability, double most) {
    if (probability >= 1) return 1;
    if (!(probability > 0)) return most;
    return std::min(std::floor(std::log(1.0 - uniform()) / std::log1p(-probability)) + 1, most);
  }

  // How many of `count` independent tries succeed: an exact binomial draw. count is at most 1e9.
  double successes(double count, double probability) {
    if (count <= 0 || !(probability > 0)) return 0;
    if (probability >= 1) return count;
    if (probability > 0.5) return count - successes(count, 1 - probability);
    const double n = count, p = probability, odds = p / (1 - p);
    if (n * p < 10) {  // walk up from 0 until the drawn share of all outcomes is used up
      double left = uniform(), term = std::exp(n * std::log1p(-p)), k = 0;
      while (left > term && k < n && term > 1e-300) {
        left -= term;
        ++k;
        term *= odds * (n - k + 1) / k;
      }
      return k;
    }
    // Transformed rejection, W. Hormann 1993 (BTRS).
    const double sd = std::sqrt(n * p * (1 - p)), b = 1.15 + 2.53 * sd, a = -0.0873 + 0.0248 * b + 0.01 * p;
    const double centre = n * p + 0.5, sure = 0.92 - 4.2 / b, alpha = (2.83 + 5.1 / b) * sd, mode = std::floor((n + 1) * p);
    while (true) {
      const double u = uniform() - 0.5, v = uniform(), edge = 0.5 - std::abs(u);
      const double k = std::floor((2 * a / edge + b) * u + centre);
      if (!(k >= 0 && k <= n)) continue;
      if (edge >= 0.07 && v <= sure) return k;
      if (std::log(v * alpha / (a / (edge * edge) + b)) <= log_factorial(mode) + log_factorial(n - mode) - log_factorial(k) -
                                                               log_factorial(n - k) + (k - mode) * std::log(odds))
        return k;
    }
  }

 private:
  static double log_factorial(double k) {
    if (k < 10) {
      double product = 1;
      for (double i = 2; i <= k; ++i) product *= i;
      return std::log(product);
    }
    const double x = k + 1;  // Stirling's series
    return (x - 0.5) * std::log(x) - x + 0.5 * std::log(2 * std::numbers::pi) + (1.0 / 12 - (1.0 / 360 - 1.0 / 1260 / (x * x)) / (x * x)) / x;
  }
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
