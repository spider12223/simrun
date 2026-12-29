#include "core/scenario.hpp"

#include "core/stats.hpp"

#include <toml++/toml.hpp>

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>

namespace simrun {

namespace fs = std::filesystem;

static json from_toml(const toml::node& node, const std::string& path) {
  if (auto t = node.as_table()) {
    json out = json::object();
    for (auto&& [key, value] : *t) {
      std::string name(key.str());
      out[name] = from_toml(value, path.empty() ? name : path + "." + name);
    }
    return out;
  }
  if (auto a = node.as_array()) {
    json out = json::array();
    for (auto&& value : *a) out.push_back(from_toml(value, std::format("{}[{}]", path, out.size())));
    return out;
  }
  if (auto v = node.as_string()) return v->get();
  if (auto v = node.as_integer()) return v->get();
  if (auto v = node.as_floating_point()) return v->get();
  if (auto v = node.as_boolean()) return v->get();
  throw ScenarioError(path, "is a date or time", "a number, text, true/false, list or table");
}

json parse_toml(const std::string& toml_text) {
  try {
    toml::table root = toml::parse(toml_text);
    return from_toml(root, "");
  } catch (const toml::parse_error& e) {
    throw ScenarioError(std::format("line {}, column {}", e.source().begin.line, e.source().begin.column),
                        std::string(e.description()), "valid TOML");
  }
}

// --- validation -------------------------------------------------------------

static std::string join(const std::vector<std::string>& words) {
  std::string out;
  for (const auto& word : words) out += (out.empty() ? "" : ", ") + word;
  return out;
}

static std::string show(double x) { return std::format("{}", tidy(x)); }

static std::string limits(const Field& f) {
  const bool low = std::isfinite(f.min), high = std::isfinite(f.max);
  if (low && high) return std::format(" from {} to {}", show(f.min), show(f.max));
  if (low) return std::format(" of at least {}", show(f.min));
  if (high) return std::format(" of at most {}", show(f.max));
  return "";
}

static std::string expected(const Field& f) {
  switch (f.type) {
    case Type::number: return "number" + limits(f);
    case Type::integer: return "whole number" + limits(f);
    case Type::boolean: return "true or false";
    case Type::text: return f.one_of.empty() ? "text" : "one of: " + join(f.one_of);
    case Type::file: return "a file name, relative to the scenario file";
    case Type::list: return "a list" + (std::isfinite(f.min) || std::isfinite(f.max) ? " with a length" + limits(f) : "");
    default: return "a table";
  }
}

static const char* kind(const json& v) {
  if (v.is_boolean()) return "is true/false";
  if (v.is_number()) return "is a number";
  if (v.is_string()) return "is a string";
  if (v.is_array()) return "is a list";
  return "is a table";
}

namespace {
struct Checker {
  const fs::path& base_dir;
  std::vector<Problem> problems = {};

  json fail(const std::string& path, std::string problem, std::string wanted) {
    problems.push_back({path.empty() ? "(scenario)" : path, std::move(problem), std::move(wanted)});
    return nullptr;
  }

  json check(const json& v, const Field& f, const std::string& path) {
    auto below = [&](const std::string& name) { return path.empty() ? name : path + "." + name; };
    switch (f.type) {
      case Type::number:
      case Type::integer: {
        if (!v.is_number()) return fail(path, kind(v), expected(f));
        const double x = v.get<double>();
        if (!std::isfinite(x)) return fail(path, "is not a normal number", expected(f));
        if (x < f.min) return fail(path, show(x) + " is too small", expected(f));
        if (x > f.max) return fail(path, show(x) + " is too large", expected(f));
        if (f.type == Type::number) return x;
        if (v.is_number_integer()) return v;
        if (x != std::floor(x) || std::abs(x) > 9e15) return fail(path, show(x) + " is not a whole number", expected(f));
        return static_cast<std::int64_t>(x);
      }
      case Type::boolean:
        return v.is_boolean() ? v : fail(path, kind(v), expected(f));
      case Type::text:
        if (!v.is_string()) return fail(path, kind(v), expected(f));
        if (!f.one_of.empty() && std::find(f.one_of.begin(), f.one_of.end(), v.get<std::string>()) == f.one_of.end())
          return fail(path, "unknown value \"" + v.get<std::string>() + "\"", expected(f));
        return v;
      case Type::file: {
        if (!v.is_string()) return fail(path, kind(v), expected(f));
        const fs::path file = base_dir / fs::path(v.get<std::string>());
        std::error_code ignored;
        if (!fs::is_regular_file(file, ignored)) return fail(path, "file not found: " + file.string(), expected(f));
        return file.string();
      }
      case Type::list: {
        if (!v.is_array()) return fail(path, kind(v), expected(f));
        const auto size = static_cast<double>(v.size());
        if (size < f.min || size > f.max) return fail(path, std::format("has {} entries", v.size()), expected(f));
        json out = json::array();
        for (const auto& element : v) out.push_back(check(element, f.children[0], std::format("{}[{}]", path, out.size())));
        return out;
      }
      case Type::map: {
        if (!v.is_object()) return fail(path, kind(v), expected(f));
        json out = json::object();
        for (const auto& [key, value] : v.items()) out[key] = check(value, f.children[0], below(key));
        return out;
      }
      case Type::table: break;
    }
    if (!v.is_object()) return fail(path, kind(v), expected(f));
    json out = json::object();
    for (const Field& child : f.children) {
      if (auto it = v.find(child.name); it != v.end())
        out[child.name] = check(*it, child, below(child.name));
      else if (child.fallback)
        out[child.name] = check(*child.fallback, child, below(child.name));
      else if (child.required)
        fail(below(child.name), "is missing", expected(child));
    }
    for (const auto& [key, unused] : v.items()) {
      std::vector<std::string> known;
      for (const Field& child : f.children) known.push_back(child.name);
      if (std::find(known.begin(), known.end(), key) == known.end())
        fail(below(key), "unknown field", "one of: " + join(known));
    }
    return out;
  }
};
}  // namespace

json validate(const json& raw, const Field& schema, const fs::path& base_dir) {
  Checker checker{base_dir};
  json out = checker.check(raw, schema, "");
  if (!checker.problems.empty()) throw ScenarioError(std::move(checker.problems));
  return out;
}

std::vector<std::string> files_in(const json& cfg, const Field& schema) {
  std::vector<std::string> out;
  if (schema.type == Type::file) out.push_back(cfg.get<std::string>());
  if (schema.type == Type::table)
    for (const Field& child : schema.children)
      if (cfg.contains(child.name))
        for (auto& file : files_in(cfg[child.name], child)) out.push_back(std::move(file));
  return out;
}

json schema_json(const Field& f) {
  const std::string note = f.required ? "required" : f.fallback && !f.fallback->is_structured() ? "default " + f.fallback->dump() : "optional";
  if (f.type == Type::table && !f.children.empty()) {
    json out = json::object();
    if (!f.help.empty()) out["_about"] = f.help + (f.name.empty() ? "" : " (" + note + ")");
    for (const Field& child : f.children) out[child.name] = schema_json(child);
    return out;
  }
  const std::string line = std::format("{}, {}{}", expected(f), note, f.help.empty() ? "" : ". " + f.help);
  if (f.type == Type::list && f.children[0].type == Type::table)
    return {{"_about", line}, {"each entry", schema_json(f.children[0])}};
  if (f.type == Type::map) return {{"_about", line}, {"<any name>", schema_json(f.children[0])}};
  return line;
}

// --- sweep support ----------------------------------------------------------

void set_path(json& root, const std::string& path, double value) {
  auto bad = [&](const std::string& why) {
    return ScenarioError(path, why, "a path like player.attack.damage or boss.phases[0].attack.damage");
  };
  json* here = &root;
  std::size_t at = 0;
  while (at <= path.size()) {
    const std::size_t stop = std::min(path.find_first_of(".[", at), path.size());
    const std::string key = path.substr(at, stop - at);
    if (key.empty()) throw bad("has an empty part");
    if (!here->is_object() && !here->is_null()) throw bad("\"" + key + "\" is not inside a table");
    here = &(*here)[key];
    at = stop;
    while (at < path.size() && path[at] == '[') {
      const std::size_t close = path.find(']', at);
      const std::string digits = close == std::string::npos ? "" : path.substr(at + 1, close - at - 1);
      if (digits.empty() || digits.size() > 9 || digits.find_first_not_of("0123456789") != std::string::npos)
        throw bad("has a wrong list position");
      const auto index = static_cast<std::size_t>(std::stoul(digits));
      if (!here->is_array() || index >= here->size()) throw bad(std::format("list position {} does not exist", index));
      here = &(*here)[index];
      at = close + 1;
    }
    if (at >= path.size()) break;
    if (path[at] != '.') throw bad("has unexpected text after ]");
    ++at;
  }
  if (here->is_structured()) throw bad("is a table or list, not a single number");
  if (here->is_string() || here->is_boolean()) throw bad("is not a number in the scenario");
  *here = value;
}

void refuse_new_names(const json& before, const json& after, const Field& schema, const std::string& field) {
  static const json kNone;
  const auto old = [&](const auto& key) -> const json& { return before.contains(key) ? before.at(key) : kNone; };
  if (schema.type == Type::table && after.is_object()) {
    for (const Field& child : schema.children)
      if (after.contains(child.name)) refuse_new_names(old(child.name), after.at(child.name), child, field.empty() ? child.name : field + "." + child.name);
  } else if (schema.type == Type::list && after.is_array()) {
    for (std::size_t i = 0; i < after.size(); ++i)
      refuse_new_names(before.is_array() && i < before.size() ? before[i] : kNone, after[i], schema.children[0], std::format("{}[{}]", field, i));
  } else if (schema.type == Type::map && after.is_object()) {
    for (const auto& [key, value] : after.items()) {
      if (!before.contains(key)) {
        std::string names;
        for (const auto& [name, unused] : before.items()) names += (names.empty() ? "" : ", ") + name;
        throw ScenarioError(field + "." + key, "is not in the scenario", names.empty() ? "a name that is in the scenario" : "one of: " + names);
      }
      refuse_new_names(before.at(key), value, schema.children[0], field + "." + key);
    }
  }
}

// --- files ------------------------------------------------------------------

std::optional<double> read_number(const std::string& text) {
  // strtod also accepts spaces, "+1", hexadecimal, "inf" and "nan", so those are ruled out first.
  if (text.empty() || text[0] == '+' || text.find_first_not_of("0123456789+-.eE") != std::string::npos) return {};
  char* end = nullptr;
  const double x = std::strtod(text.c_str(), &end);
  if (end != text.c_str() + text.size() || !std::isfinite(x)) return {};
  return x;
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::string out{std::istreambuf_iterator<char>(in), {}};
  if (!in.is_open() || in.bad()) throw ScenarioError(path.string(), "cannot be read", "a readable file");
  return out;
}

std::string hash_text(const std::string& data) {
  std::uint64_t hash = 0xcbf29ce484222325u;
  for (const char c : data)
    if (c != '\r') hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3u;
  return std::format("{:016x}", hash);
}

// --- output -----------------------------------------------------------------

static void write(const json& v, int depth, std::string& out) {
  auto structured = [](const json& child) { return child.is_structured() && !child.empty(); };
  const bool nested = std::any_of(v.begin(), v.end(), structured);
  const std::string line = depth < 2 && nested ? "" : v.dump(-1, ' ', false, json::error_handler_t::replace);
  // Map rows (texts of the same length) read best below each other.
  const bool drawing = v.is_array() && !v.empty() && line.size() > 100 && std::all_of(v.begin(), v.end(), [&](const json& row) {
    return row.is_string() && v[0].is_string() && row.get_ref<const std::string&>().size() == v[0].get_ref<const std::string&>().size();
  });
  const bool one_line = depth >= 2 && (!nested ? !drawing : depth == 2 ? v.is_object() && line.size() <= 100 : line.size() <= 160);
  if (!v.is_structured() || v.empty() || one_line) {
    out += line;
    return;
  }
  const std::string indent(static_cast<std::size_t>(depth) * 2 + 2, ' ');
  out += v.is_object() ? "{" : "[";
  bool first = true;
  for (const auto& [key, child] : v.items()) {
    out += (first ? "\n" : ",\n") + indent;
    if (v.is_object()) out += json(key).dump(-1, ' ', false, json::error_handler_t::replace) + ": ";
    write(child, depth + 1, out);
    first = false;
  }
  out += "\n" + indent.substr(2) + (v.is_object() ? "}" : "]");
}

std::string pretty(const json& value) {
  std::string out;
  write(value, 0, out);
  return out;
}

}  // namespace simrun
