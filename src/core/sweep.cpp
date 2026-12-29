#include "core/sweep.hpp"

#include "core/lua.hpp"
#include "core/parallel.hpp"
#include "core/stats.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>

namespace simrun {
namespace {

constexpr std::size_t kMaxPoints = 10000, kMaxRows = 30, kMaxColumns = 15;

struct Param {
  std::string path;
  std::vector<double> values;
};

Param parse(const std::string& text) {
  auto bad = [&](const std::string& why) { return ScenarioError("--param", "\"" + text + "\" " + why, "path=from:to:step or path=value,value,..., like player.armor=0:50:10 or player.armor=0,20,50"); };
  const auto equals = text.find('=');
  if (equals == std::string::npos || equals == 0) throw bad("has no path or no values");
  Param param{text.substr(0, equals), {}};
  const char separator = text.find(':', equals) == std::string::npos ? ',' : ':';
  std::vector<double> numbers;
  for (std::size_t at = equals + 1; at <= text.size();) {
    const std::size_t stop = std::min(text.find(separator, at), text.size());
    const std::string part = text.substr(at, stop - at);
    const std::optional<double> x = read_number(part);
    if (!x) throw bad("has a part that is not a number: \"" + part + "\"");
    numbers.push_back(*x);
    at = stop + 1;
  }
  if (separator == ',') {
    if (numbers.size() > kMaxPoints) throw bad(std::format("has more than {} values", kMaxPoints));
    param.values = std::move(numbers);
    return param;
  }
  if (numbers.size() != 3) throw bad("needs three numbers");
  const double from = numbers[0], to = numbers[1], step = numbers[2];
  if (step == 0 || (to - from) / step < 0) throw bad("never reaches its end");
  const double count = std::floor((to - from) / step + 1e-9) + 1;
  if (count > static_cast<double>(kMaxPoints)) throw bad(std::format("makes more than {} steps", kMaxPoints));
  for (double i = 0; i < count; ++i) {
    char clean[40];  // 0.15, not 0.15000000000000002
    std::snprintf(clean, sizeof clean, "%.12g", from + i * step);
    param.values.push_back(std::strtod(clean, nullptr));
  }
  return param;
}

// At most `most` positions out of `count`, evenly spread, always with the first and the last.
std::vector<std::size_t> thinned(std::size_t count, std::size_t most) {
  std::vector<std::size_t> out;
  const std::size_t shown = std::min(count, most);
  for (std::size_t i = 0; i < shown; ++i) out.push_back(shown == 1 ? 0 : (i * (count - 1) + (shown - 1) / 2) / (shown - 1));
  return out;
}

json value_at(const json& results, const std::string& pointer) {
  const json::json_pointer p(pointer);
  return results.contains(p) ? results.at(p) : json();
}

}  // namespace

json sweep(const Module& module, const json& raw, const std::function<json(const json&)>& validated,
           const std::vector<std::string>& params, Job& job) {
  std::vector<Param> axes;
  for (const std::string& text : params) axes.push_back(parse(text));
  if (axes.size() == 1) axes.push_back({"", {0}});  // one parameter: a table with one column
  const Param &down = axes[0], &across = axes[1];
  const bool two = !across.path.empty();
  if (two && down.path == across.path) throw ScenarioError("--param", down.path + " is given twice", "two different fields");
  const std::size_t width = across.values.size(), count = down.values.size() * width;
  if (count > kMaxPoints) throw ScenarioError("--param", std::format("makes {} combinations", count), std::format("at most {}", kMaxPoints));

  auto configured = [&](std::size_t point) {
    json changed = raw;
    set_path(changed, down.path, down.values[point / width]);
    if (two) set_path(changed, across.path, across.values[point % width]);
    json cfg = validated(changed);
    module.check(cfg);
    return cfg;
  };
  auto name = [&](std::size_t point) {
    std::string text = std::format("{} = {}", down.path, down.values[point / width]);
    if (two) text += std::format(", {} = {}", across.path, across.values[point % width]);
    return text;
  };
  for (std::size_t i = 0; i < count; ++i) configured(i);  // find mistakes before spending time on simulations

  std::vector<json> results(count);
  std::vector<std::vector<std::string>> warnings(count);
  auto run_point = [&](std::size_t point, unsigned threads) {
    const json cfg = configured(point);
    Job one{cfg, cfg["seed"].get<std::uint64_t>(), cfg["runs"], threads, nullptr, warnings[point]};
    try {
      results[point] = module.run(one);
    } catch (const ScriptError& e) {
      throw ScriptError(std::format("{} (with {})", e.what(), name(point)));
    }
  };
  // Many small jobs go faster side by side, a few big ones faster (and with less memory) one after another.
  if (count >= 2 * std::size_t{job.threads} && job.runs <= 100000)
    parallel_runs(static_cast<std::int64_t>(count), std::min(job.threads, 100u), [&] {  // 100: see physics2d
      return [&](std::int64_t i) { run_point(static_cast<std::size_t>(i), 1); };
    });
  else
    for (std::size_t i = 0; i < count; ++i) run_point(i, job.threads);

  std::vector<std::pair<std::string, std::size_t>> texts;  // each different warning, and at how many points
  for (const auto& list : warnings)
    for (const std::string& text : list) {
      const auto seen = std::find_if(texts.begin(), texts.end(), [&](const auto& t) { return t.first == text; });
      if (seen == texts.end()) texts.emplace_back(text, 1);
      else ++seen->second;
    }
  constexpr std::size_t kMaxWarnings = 5;
  for (std::size_t i = 0; i < std::min(texts.size(), kMaxWarnings); ++i)
    job.warnings.push_back(std::format("{} (at {} of {} points)", texts[i].first, texts[i].second, count));
  if (texts.size() > kMaxWarnings) job.warnings.push_back(std::format("and {} more different warnings", texts.size() - kMaxWarnings));

  if (job.trace)
    for (std::size_t i = 0; i < count; ++i) {
      json line{{down.path, down.values[i / width]}};
      if (two) line[across.path] = across.values[i % width];
      line["results"] = results[i];
      *job.trace << line.dump() << "\n";
    }

  std::vector<std::string> shown = module.headline;
  if (shown.empty())
    for (const auto& [key, value] : results[0].items()) shown.push_back("/" + key + (value.contains("rate") ? "/rate" : "/mean"));
  auto column_name = [](const std::string& pointer) {
    std::string text = pointer.substr(1);
    std::replace(text.begin(), text.end(), '/', '.');
    return text;
  };

  json out{{"points", count}};
  if (!two || count <= kMaxRows) {
    out["columns"] = json::array({down.path});
    if (two) out["columns"].push_back(across.path);
    for (const std::string& pointer : shown) out["columns"].push_back(column_name(pointer));
    out["rows"] = json::array();
    for (const std::size_t i : thinned(count, kMaxRows)) {
      json row = json::array({down.values[i / width]});
      if (two) row.push_back(across.values[i % width]);
      for (const std::string& pointer : shown) row.push_back(value_at(results[i], pointer));
      out["rows"].push_back(std::move(row));
    }
    if (count > kMaxRows) job.warnings.push_back(std::format("only {} of {} rows are shown, --trace FILE gets all of them", kMaxRows, count));
    return out;
  }
  const auto rows = thinned(down.values.size(), kMaxRows), columns = thinned(width, kMaxColumns);
  out["grid_of"] = column_name(shown[0]);
  out["first_column"] = down.path;
  out["across"] = across.path;
  out["across_values"] = json::array();
  for (const std::size_t c : columns) out["across_values"].push_back(across.values[c]);
  out["rows"] = json::array();
  for (const std::size_t r : rows) {
    json row = json::array({down.values[r]});
    for (const std::size_t c : columns) row.push_back(value_at(results[r * width + c], shown[0]));
    out["rows"].push_back(std::move(row));
  }
  if (rows.size() * columns.size() < count)
    job.warnings.push_back(std::format("only {} of {} points are shown, --trace FILE gets all of them with all results", rows.size() * columns.size(), count));
  return out;
}

}  // namespace simrun
