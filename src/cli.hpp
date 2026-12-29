#pragma once
#include "core/json.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace simrun {

enum Exit { kOk = 0, kInvalid = 1, kRuntime = 2, kTimeout = 3, kMemory = 4, kCrash = 5, kNotAsExpected = 6 };

struct Options {
  std::string command;
  std::string target;  // scenario file or module name
  std::optional<std::int64_t> seed, runs;
  unsigned threads = 0;  // 0 = one per processor thread
  double timeout_s = 60;
  std::int64_t max_memory_mb = 4096;
  std::string json_file, trace_file, out_file;
  std::vector<std::string> params;  // sweep: "path=from:to:step" or "path=1,2,5"
  std::vector<std::string> sets;    // "path=number"
};

struct Reply {
  int code = kOk;
  json body;
};

// Checks and runs a scenario inside this process. `announce` gets the facts about the scenario before
// the simulation starts, so the parent can still report them if this process dies.
Reply execute(const Options& options, const std::string& toml, const std::filesystem::path& base_dir,
              const std::function<void(const json&)>& announce = {});

int run_command_line(int argc, char** argv);

}  // namespace simrun
