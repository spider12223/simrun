#pragma once
#include "core/json.hpp"
#include "core/scenario.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace simrun {

// What a module gets when it runs.
struct Job {
  const json& cfg;  // the checked scenario, defaults filled in
  std::uint64_t seed;
  std::int64_t runs;
  unsigned threads;
  std::ostream* trace;                  // null unless --trace was given. One JSON value per line.
  std::vector<std::string>& warnings;
};

struct Module {
  std::string name;
  std::string summary;
  std::vector<std::string> rules = {};     // how the model behaves, shown by `simrun schema`
  std::vector<Field> fields = {};          // without the common ones (module, runs, seed, ...)
  std::vector<std::string> headline = {};  // results shown by `simrun sweep`, as JSON pointers; the main one first. Empty: all
  std::int64_t default_runs = 1;
  bool repeats = true;                     // false: nothing is random, so more runs change nothing
  std::function<void(const json& cfg)> check = [](const json&) {};  // rules a schema cannot express
  std::function<void(const json& cfg, std::vector<std::string>& warnings)> hints = {};  // likely mistakes, found without running
  std::function<json(Job&)> run = {};
};

Module combat_module();
Module timing_module();
Module path_module();
Module skilltree_module();
Module physics2d_module();
Module beat_module();
Module custom_module();

std::vector<Module>& modules();
const Module* find_module(const std::string& name);
const std::map<std::string, std::string>& examples();  // module name -> TOML text

}  // namespace simrun
