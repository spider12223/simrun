#pragma once
#include "core/json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

namespace simrun {

// Six significant digits: enough to compare, short enough to read.
inline double tidy(double x) {
  char text[32];
  std::snprintf(text, sizeof text, "%.6g", x);
  return std::strtod(text, nullptr);
}

// Average, spread and percentiles. Empty input gives null. Values must be in run order, so the
// sum (and its rounding) is the same with any thread count.
inline json summarize(std::vector<double> v) {
  if (v.empty()) return nullptr;
  double sum = 0;
  for (double x : v) sum += x;
  const double mean = sum / static_cast<double>(v.size());
  double squares = 0;
  for (double x : v) squares += (x - mean) * (x - mean);
  const double sd = v.size() > 1 ? std::sqrt(squares / static_cast<double>(v.size() - 1)) : 0.0;

  auto percentile = [&](double p) {
    const double position = p * static_cast<double>(v.size() - 1);
    const auto index = static_cast<std::ptrdiff_t>(position);
    const auto nth = v.begin() + index;
    std::nth_element(v.begin(), nth, v.end());
    const double low = *nth;
    if (nth + 1 == v.end()) return low;
    const double high = *std::min_element(nth + 1, v.end());
    return low + (high - low) * (position - static_cast<double>(index));
  };
  const auto [low, high] = std::minmax_element(v.begin(), v.end());
  const double min = *low, max = *high;
  return {{"mean", tidy(mean)}, {"sd", tidy(sd)},    {"min", tidy(min)}, {"p5", tidy(percentile(0.05))},
          {"p50", tidy(percentile(0.5))}, {"p95", tidy(percentile(0.95))}, {"max", tidy(max)}};
}

// Summarizes one number of every record that passes the filter.
template <class Record, class Keep, class Get>
json summarize_where(const std::vector<Record>& records, Keep keep, Get get) {
  std::vector<double> values;
  for (const Record& r : records)
    if (keep(r)) values.push_back(get(r));
  return summarize(std::move(values));
}

// 95% confidence range for "it happened `hits` times out of `total`" (Wilson).
inline json rate_range(std::int64_t hits, std::int64_t total) {
  if (total == 0) return nullptr;
  const double z = 1.959964, n = static_cast<double>(total), p = static_cast<double>(hits) / n;
  const double centre = (p + z * z / (2 * n)) / (1 + z * z / n);
  const double half = z / (1 + z * z / n) * std::sqrt(p * (1 - p) / n + z * z / (4 * n * n));
  return json::array({tidy(std::max(0.0, centre - half)), tidy(std::min(1.0, centre + half))});
}

}  // namespace simrun
