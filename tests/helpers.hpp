#pragma once
#include <doctest/doctest.h>

#include "cli.hpp"
#include "core/process.hpp"

#include <fstream>
#include <string>

using simrun::json;

// Runs a scenario inside the test program (no child process).
inline simrun::Reply run(const std::string& toml, simrun::Options options = {}) {
  options.command = options.params.empty() ? "run" : "sweep";
  return simrun::execute(options, toml, std::filesystem::temp_directory_path());
}

inline json results(const std::string& toml, simrun::Options options = {}) {
  simrun::Reply reply = run(toml, options);
  INFO(reply.body.dump(2));
  REQUIRE(reply.code == 0);
  return reply.body["results"];
}

// The first error of a scenario that must be refused.
inline json first_error(const std::string& toml) {
  simrun::Reply reply = run(toml);
  INFO(reply.body.dump(2));
  REQUIRE(reply.code != 0);
  REQUIRE(!reply.body["errors"].empty());
  return reply.body["errors"][0];
}

inline bool has(const json& text, const std::string& part) {
  return text.get<std::string>().find(part) != std::string::npos;
}

// A folder that disappears again after the test.
struct TempDir {
  std::filesystem::path path;
  TempDir() {
    static int count = 0;
    path = std::filesystem::temp_directory_path() /
           ("simrun_test_" + std::to_string(simrun::process_id()) + "_" + std::to_string(count++));
    std::filesystem::create_directories(path);
  }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
  std::string write(const std::string& name, const std::string& text) const {
    std::ofstream(path / name, std::ios::binary) << text;
    return (path / name).string();
  }
};
