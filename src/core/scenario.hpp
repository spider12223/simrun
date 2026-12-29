#pragma once
#include "core/json.hpp"

#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace simrun {

struct Problem {
  std::string field, problem, expected;
};

// The scenario is wrong (exit code 1).
struct ScenarioError : std::exception {
  std::vector<Problem> problems;
  explicit ScenarioError(std::vector<Problem> list) : problems(std::move(list)) {}
  ScenarioError(std::string field, std::string problem, std::string expected)
      : problems{{std::move(field), std::move(problem), std::move(expected)}} {}
  const char* what() const noexcept override { return "invalid scenario"; }
};

enum class Type { number, integer, boolean, text, file, table, list, map };

// Describes one scenario field. The same description checks scenarios, fills in defaults and
// prints `simrun schema`, so the three can never disagree.
struct Field {
  std::string name;
  Type type = Type::table;
  std::string help;
  std::vector<Field> children = {};  // table: its fields. list and map: one entry, describing each element.
  double min = -std::numeric_limits<double>::infinity();
  double max = std::numeric_limits<double>::infinity();  // for lists: number of entries
  std::vector<std::string> one_of = {};
  std::optional<json> fallback = {};
  bool required = true;

  Field range(double low, double high) const {
    Field f = *this;
    f.min = low;
    f.max = high;
    return f;
  }
  Field choices(std::vector<std::string> values) const {
    Field f = *this;
    f.one_of = std::move(values);
    return f;
  }
  Field def(json value) const {
    Field f = *this;
    f.fallback = std::move(value);
    f.required = false;
    return f;
  }
  Field optional() const {
    Field f = *this;
    f.required = false;
    return f;
  }
};

inline Field number(std::string name, std::string help) { return {std::move(name), Type::number, std::move(help)}; }
inline Field integer(std::string name, std::string help) { return {std::move(name), Type::integer, std::move(help)}; }
inline Field boolean(std::string name, std::string help) { return {std::move(name), Type::boolean, std::move(help)}; }
inline Field text(std::string name, std::string help) { return {std::move(name), Type::text, std::move(help)}; }
inline Field file(std::string name, std::string help) { return {std::move(name), Type::file, std::move(help)}; }
inline Field table(std::string name, std::string help, std::vector<Field> fields) {
  return {std::move(name), Type::table, std::move(help), std::move(fields)};
}
inline Field list(std::string name, std::string help, Field element) {
  return {std::move(name), Type::list, std::move(help), {std::move(element)}};
}
inline Field map(std::string name, std::string help, Field element) {
  return {std::move(name), Type::map, std::move(help), {std::move(element)}};
}

json parse_toml(const std::string& toml);

// Checks `raw` against the schema. Returns a copy with defaults filled in and file names made absolute,
// or throws ScenarioError listing every problem.
json validate(const json& raw, const Field& schema, const std::filesystem::path& base_dir);

// Every file the scenario mentions, for the scenario hash.
std::vector<std::string> files_in(const json& cfg, const Field& schema);

json schema_json(const Field& schema);

// Changes one value, by a path like "boss.phases[0].attack.damage".
void set_path(json& root, const std::string& path, double value);

// Maps ([vars], tiles, stats) take any name, so there a misspelled path would quietly add a new entry.
// Throws if `after` has an entry in a map that `before` does not have.
void refuse_new_names(const json& before, const json& after, const Field& schema, const std::string& field = "");

// The whole text as a normal decimal number, or nothing. (Apple's std::from_chars cannot read decimals.)
std::optional<double> read_number(const std::string& text);

std::string read_file(const std::filesystem::path& path);  // throws ScenarioError
std::string hash_text(const std::string& text);            // FNV-1a, ignores \r

}  // namespace simrun
