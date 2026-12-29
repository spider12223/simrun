// Runs the real programs and checks exit codes and JSON, exactly as a user would see them.
#include "helpers.hpp"

using namespace simrun;

TEST_SUITE_BEGIN("process");

struct Seen {
  int code;
  json body;
};

static Seen call(const char* exe, std::vector<std::string> args) {
  args.insert(args.begin(), exe);
  ChildResult child = run_child(args, 120, 0);
  INFO(child.output);
  REQUIRE(json::accept(child.output));
  return {child.exit_code, json::parse(child.output)};
}

static Seen faulty(const std::string& mode, std::vector<std::string> extra = {}) {
  TempDir dir;
  std::vector<std::string> args{"run", dir.write("s.toml", "module = 'faulty'\nseed = 9\ngame = 'G'\nmode = '" + mode + "'\n")};
  args.insert(args.end(), extra.begin(), extra.end());
  Seen seen = call(SIMRUN_FAULTY_EXE, args);
  // Even a broken job says what was being run.
  for (const char* key : {"status", "engine_version", "module", "scenario_hash", "seed", "runs", "elapsed_ms", "results", "warnings"})
    CHECK_MESSAGE(seen.body.contains(key), key);
  CHECK(seen.body["module"] == "faulty");
  CHECK(seen.body["seed"] == 9);
  CHECK(seen.body["game"] == "G");
  return seen;
}

TEST_CASE("a crash gives exit code 5 and valid JSON") {
  for (const char* mode : {"crash", "abort", "overflow"}) {
    CAPTURE(mode);
    Seen seen = faulty(mode);
    CHECK(seen.code == 5);
    CHECK(seen.body["status"] == "crash");
  }
}

TEST_CASE("a job that stops without an answer counts as a crash") { CHECK(faulty("exit").code == 5); }

TEST_CASE("a job that takes too long gives exit code 3 and valid JSON") {
  Seen seen = faulty("hang", {"--timeout", "0.5"});
  CHECK(seen.code == 3);
  CHECK(seen.body["status"] == "timeout");
  CHECK(seen.body["elapsed_ms"].get<double>() < 5000);
}

#if !(defined(SIMRUN_SANITIZE) && !defined(_WIN32))  // the sanitizer itself needs terabytes of address space on Linux
TEST_CASE("a job that uses too much memory gives exit code 4 and valid JSON") {
  Seen seen = faulty("eat", {"--max-mem", "300"});
  CHECK(seen.code == 4);
  CHECK(seen.body["status"] == "memory_limit");
}
#endif

TEST_CASE("an unexpected error gives exit code 2 and valid JSON") {
  Seen seen = faulty("throw");
  CHECK(seen.code == 2);
  CHECK(has(seen.body["errors"][0]["problem"], "something broke"));
}

TEST_CASE("the shipped program does not contain the faulty module") {
  TempDir dir;
  CHECK(call(SIMRUN_EXE, {"run", dir.write("s.toml", "module = 'faulty'\nmode = 'crash'")}).code == 1);
}

TEST_CASE("--json and --trace replace their own earlier output, but never another file") {
  TempDir dir;
  const std::string scenario = dir.write("s.toml", "module = 'custom'\nruns = 5\n[formulas]\nrun = 'return run'");
  const std::string json_file = (dir.path / "out.json").string(), trace = (dir.path / "trace.jsonl").string();
  for (int i = 0; i < 2; ++i) CHECK(call(SIMRUN_EXE, {"run", scenario, "--json", json_file, "--trace", trace}).code == 0);
  const std::string precious = dir.write("settings.json", "{\"mine\": 1}");
  for (const char* option : {"--json", "--trace"}) {
    CAPTURE(option);
    Seen seen = call(SIMRUN_EXE, {"run", scenario, option, precious});
    CHECK(seen.code == 1);
    CHECK(seen.body["errors"][0]["field"] == option);
    CHECK(json::parse(std::ifstream(precious)) == json{{"mine", 1}});
  }
  const std::string empty = dir.write("empty.json", "");
  CHECK(call(SIMRUN_EXE, {"run", scenario, "--json", empty}).code == 0);
}

TEST_CASE("list, schema and example answer with JSON") {
  Seen list = call(SIMRUN_EXE, {"list"});
  CHECK(list.code == 0);
  CHECK(list.body["engine_version"] == SIMRUN_VERSION);
  CHECK(call(SIMRUN_EXE, {"schema", "nope"}).code == 1);
  CHECK(call(SIMRUN_EXE, {"example", "nope"}).code == 1);
}

TEST_CASE("wrong command lines are explained, with exit code 1") {
  CHECK(call(SIMRUN_EXE, {"dance"}).code == 1);
  CHECK(call(SIMRUN_EXE, {"run"}).code == 1);
  CHECK(call(SIMRUN_EXE, {"run", "missing_file.toml"}).code == 1);
  CHECK(call(SIMRUN_EXE, {"run", "x.toml", "--sed", "1"}).body["errors"][0]["field"] == "--sed");
  CHECK(call(SIMRUN_EXE, {"run", "x.toml", "--seed", "abc"}).body["errors"][0]["field"] == "--seed");
  CHECK(call(SIMRUN_EXE, {"run", "x.toml", "--seed"}).body["errors"][0]["field"] == "--seed");
  CHECK(call(SIMRUN_EXE, {"run", "x.toml", "--runs", "0"}).body["errors"][0]["field"] == "--runs");
}

TEST_SUITE_END();
