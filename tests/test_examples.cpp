// Every module's built-in example, run by the real program.
#include "helpers.hpp"

#include "core/module.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

using namespace simrun;

TEST_SUITE_BEGIN("examples");

struct Answer {
  int code;
  std::string text;
  json body;
};

static Answer ask(std::vector<std::string> args) {
  args.insert(args.begin(), SIMRUN_EXE);
  const ChildResult child = run_child(args, 300, 0);
  INFO(child.output);
  REQUIRE(json::accept(child.output));
  return {child.exit_code, child.output, json::parse(child.output)};
}

static std::string slurp(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

TEST_CASE("every example is written, validates, runs, and fits on one screen") {
  const json list = ask({"list"}).body["modules"];
  REQUIRE(list.size() >= 7);
  for (const auto& [name, summary] : list.items()) {
    CAPTURE(name);
    CHECK(ask({"schema", name}).code == 0);
    TempDir dir;
    const std::string file = (dir.path / "sim" / "example.toml").string();
    REQUIRE(ask({"example", name, "--out", file}).code == 0);
    CHECK(slurp(file) == ask({"example", name}).body["scenario"].get<std::string>());
    CHECK(ask({"example", name, "--out", file}).code == 1);  // never overwrites
    CHECK(ask({"validate", file}).body["results"]["valid"] == true);

    const std::string copy = (dir.path / "out.json").string(), trace = (dir.path / "trace.jsonl").string();
    const Answer run = ask({"run", file, "--json", copy, "--trace", trace});
    INFO(run.text);
    CHECK(run.code == 0);
    CHECK(run.body["status"] == "ok");
    CHECK(run.body["warnings"].empty());
    CHECK(slurp(copy) == run.text);
    CHECK(std::filesystem::file_size(trace) > 100);
    CHECK(std::count(run.text.begin(), run.text.end(), '\n') <= 45);

    // What a sweep would show must exist.
    for (const std::string& pointer : find_module(name)->headline) {
      CAPTURE(pointer);
      CHECK(run.body["results"].contains(json::json_pointer(pointer)));
    }
    // One thread and many threads agree on everything except the time.
    json one = ask({"run", file, "--threads", "1"}).body, many = ask({"run", file, "--threads", "13"}).body;
    one.erase("elapsed_ms");
    many.erase("elapsed_ms");
    CHECK(one == many);
  }
}

TEST_CASE("sweep works from the command line and fits on one screen") {
  TempDir dir;
  const std::string file = dir.write("s.toml", examples().at("combat"));
  const Answer sweep = ask({"sweep", file, "--param", "player.attack.crit_chance=0.05:0.50:0.05", "--runs", "200"});
  CHECK(sweep.code == 0);
  CHECK(sweep.body["results"]["rows"].size() == 10);
  CHECK(std::count(sweep.text.begin(), sweep.text.end(), '\n') <= 45);
  CHECK(ask({"sweep", file}).code == 1);
  CHECK(ask({"sweep", file, "--param", "player.nope=1:2:1"}).code == 1);
}

TEST_CASE("file names with spaces and letters of any language work") {
  TempDir dir;
  const auto folder = dir.path / std::filesystem::path(u8"mein spiel \u6e38\u620f \u00e9");
  std::filesystem::create_directories(folder);
  const auto path = folder / "s.toml";
  std::ofstream(path, std::ios::binary) << examples().at("combat");
  const auto name = path.u8string();
  CHECK(ask({"run", std::string(name.begin(), name.end()), "--runs", "10"}).code == 0);
}

TEST_SUITE_END();
