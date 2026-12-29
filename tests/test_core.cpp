#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "helpers.hpp"
#include "core/module.hpp"

#include "core/parallel.hpp"
#include "core/rng.hpp"
#include "core/scenario.hpp"
#include "core/stats.hpp"

#include <atomic>
#include <cmath>
#include <set>

using namespace simrun;

TEST_SUITE_BEGIN("core");

TEST_CASE("the PRNG produces the published xoshiro256** sequence") {
  // Reference: state {1,2,3,4} gives these first outputs (Blackman & Vigna's C code).
  Rng rng = Rng::from_state({1, 2, 3, 4});
  CHECK(rng.next() == 11520u);
  CHECK(rng.next() == 0u);
  CHECK(rng.next() == 1509978240u);
  CHECK(rng.next() == 1215971899390074240u);
}

TEST_CASE("each run number and each seed gets its own random stream") {
  std::set<std::uint64_t> first;
  for (std::uint64_t seed = 0; seed < 100; ++seed)
    for (std::uint64_t run = 0; run < 100; ++run) first.insert(Rng(seed, run).next());
  CHECK(first.size() == 10000);
  CHECK(Rng(42, 7).next() == Rng(42, 7).next());
}

TEST_CASE("distributions have the right range and average") {
  Rng rng(1, 0);
  double sum = 0, normal_sum = 0, normal_squares = 0;
  int hits = 0;
  int counts[6] = {};
  const int n = 200000;
  for (int i = 0; i < n; ++i) {
    double u = rng.uniform();
    REQUIRE((u >= 0 && u < 1));
    sum += u;
    hits += rng.chance(0.3);
    ++counts[rng.between(1, 6) - 1];
    double z = rng.normal();
    normal_sum += z;
    normal_squares += z * z;
  }
  CHECK(sum / n == doctest::Approx(0.5).epsilon(0.01));
  CHECK(hits / double(n) == doctest::Approx(0.3).epsilon(0.02));
  for (int count : counts) CHECK(count / double(n) == doctest::Approx(1 / 6.0).epsilon(0.03));
  CHECK(std::abs(normal_sum / n) < 0.01);
  CHECK(normal_squares / n == doctest::Approx(1).epsilon(0.02));
}

TEST_CASE("certain and impossible chances are exact") {
  Rng rng(3, 0);
  for (int i = 0; i < 1000; ++i) {
    CHECK(rng.chance(1.0));
    CHECK_FALSE(rng.chance(0.0));
  }
}

TEST_CASE("summarize matches values worked out by hand") {
  json s = summarize({4, 1, 3, 2, 5});
  CHECK(s["mean"] == 3);
  CHECK(s["min"] == 1);
  CHECK(s["p50"] == 3);
  CHECK(s["max"] == 5);
  CHECK(s["sd"].get<double>() == doctest::Approx(std::sqrt(2.5)).epsilon(1e-5));
  CHECK(s["p5"].get<double>() == doctest::Approx(1.2));   // between 1 and 2, linear
  CHECK(s["p95"].get<double>() == doctest::Approx(4.8));
  CHECK(summarize({}).is_null());
  CHECK(summarize({7})["sd"] == 0);
}

TEST_CASE("the 95% range of a rate is the Wilson interval") {
  json range = rate_range(50, 100);
  CHECK(range[0].get<double>() == doctest::Approx(0.4038).epsilon(0.001));
  CHECK(range[1].get<double>() == doctest::Approx(0.5962).epsilon(0.001));
}

TEST_CASE("the thread pool visits every run exactly once") {
  std::vector<std::atomic<int>> seen(10007);
  parallel_runs(10007, 8, [&] { return [&](std::int64_t i) { ++seen[static_cast<std::size_t>(i)]; }; });
  for (auto& count : seen) REQUIRE(count == 1);
}

TEST_CASE("when several runs fail, the lowest run number is always the one reported") {
  for (int attempt = 0; attempt < 50; ++attempt) {
    std::string message;
    try {
      parallel_runs(5000, 8, [] {
        return [](std::int64_t i) {
          if (i % 1000 == 137) throw std::runtime_error("run " + std::to_string(i));
        };
      });
    } catch (const std::exception& e) {
      message = e.what();
    }
    REQUIRE(message == "run 137");
  }
}

// --- scenario validation, tested on a small schema of our own ---------------

static const Field kSchema = table("", "", {
    number("speed", "").range(0, 10),
    integer("count", "").range(1, 5).def(2),
    boolean("on", "").def(true),
    text("mode", "").choices({"fast", "slow"}).def("fast"),
    table("inner", "", {number("x", "").def(1.5)}).def(json::object()),
    list("items", "", table("", "", {number("hp", "")})).range(1, 3).optional(),
});

static json check(const char* toml) { return validate(parse_toml(toml), kSchema, {}); }

static Problem problem(const char* toml) {
  try {
    check(toml);
  } catch (const ScenarioError& e) {
    return e.problems.at(0);
  }
  FAIL("scenario was accepted");
  return {};
}

TEST_CASE("defaults are filled in and whole numbers become decimals where needed") {
  json cfg = check("speed = 3");
  CHECK(cfg["speed"].is_number_float());
  CHECK(cfg["count"] == 2);
  CHECK(cfg["on"] == true);
  CHECK(cfg["mode"] == "fast");
  CHECK(cfg["inner"]["x"] == 1.5);
  CHECK_FALSE(cfg.contains("items"));
}

TEST_CASE("errors name the exact field, the problem and what was expected") {
  CHECK(problem("speed = 11").field == "speed");
  CHECK(problem("speed = 11").problem == "11 is too large");
  CHECK(problem("speed = 11").expected == "number from 0 to 10");
  CHECK(problem("speed = -1").problem == "-1 is too small");
  CHECK(problem("speed = 'x'").problem == "is a string");
  CHECK(problem("").problem == "is missing");
  CHECK(problem("speed = nan").problem == "is not a normal number");
  CHECK(problem("speed = 1\ncount = 2.5").problem == "2.5 is not a whole number");
  CHECK(problem("speed = 1\nmode = 'medium'").expected == "one of: fast, slow");
  CHECK(problem("speed = 1\n[inner]\ny = 2").field == "inner.y");
  CHECK(problem("speed = 1\n[inner]\ny = 2").problem == "unknown field");
  CHECK(problem("speed = 1\n[inner]\ny = 2").expected == "one of: x");
  CHECK(problem("speed = 1\nitems = [{hp = 1}, {hp = 'a'}]").field == "items[1].hp");
  CHECK(problem("speed = 1\nitems = []").problem == "has 0 entries");
  CHECK(problem("speed = 1\nitems = 5").problem == "is a number");
}

TEST_CASE("all problems are reported at once") {
  try {
    check("count = 9\nmode = 'x'\nbogus = 1");
    FAIL("accepted");
  } catch (const ScenarioError& e) {
    CHECK(e.problems.size() == 4);  // speed missing, count, mode, bogus
  }
}

TEST_CASE("TOML syntax errors say where they are") {
  try {
    parse_toml("a = 1\nb = = 2");
    FAIL("accepted");
  } catch (const ScenarioError& e) {
    CHECK(e.problems.at(0).field == "line 2, column 5");
  }
}

TEST_CASE("only whole, normal decimal numbers are read") {
  CHECK(simrun::read_number("0.15") == 0.15);
  CHECK(simrun::read_number("-2.5e3") == -2500.0);
  for (const char* bad : {"", " 1", "1 ", "+1", "0x10", "inf", "nan", "1e999", "1.2.3", "-", "1,5"}) {
    CAPTURE(bad);
    CHECK(!simrun::read_number(bad));
  }
}

TEST_CASE("a value can be changed by its path") {
  json raw = parse_toml("[a]\nb = [{c = 1}, {c = 2}]");
  set_path(raw, "a.b[1].c", 9.5);
  CHECK(raw["a"]["b"][1]["c"] == 9.5);
  CHECK_THROWS_AS(set_path(raw, "a.b[7].c", 1), ScenarioError);
  CHECK_THROWS_AS(set_path(raw, "a..c", 1), ScenarioError);
  CHECK_THROWS_AS(set_path(raw, "a.b[x].c", 1), ScenarioError);
}

TEST_CASE("the scenario hash ignores Windows line endings but not content") {
  CHECK(hash_text("a = 1\r\nb = 2\r\n") == hash_text("a = 1\nb = 2\n"));
  CHECK(hash_text("a = 1") != hash_text("a = 2"));
  CHECK(hash_text("") == "cbf29ce484222325");  // published FNV-1a start value
}

TEST_CASE("output keeps flat values on one line") {
  json value = {{"a", 1}, {"stats", {{"mean", 1}, {"max", 2}}}, {"rows", {{1, 2}, {3, 4}}}};
  CHECK(pretty({{"results", value}}) ==
        "{\n  \"results\": {\n    \"a\": 1,\n    \"stats\": {\"mean\":1,\"max\":2},\n"
        "    \"rows\": [\n      [1,2],\n      [3,4]\n    ]\n  }\n}");
}

// 100 HP, 10 damage per second: always won after exactly 10 seconds.
static const char* const kKnownFight = "module = 'combat'\nruns = 5\n[player]\nhp = 100\nattack = {damage = 10, interval_s = 1}\n"
                                       "[boss]\nhp = 100\nphases = [{until_hp_pct = 0, attack = {damage = 1, interval_s = 50}}]\n";

static simrun::Reply expecting(const std::string& list) { return run(kKnownFight + list); }

TEST_CASE("results that are as expected") {
  const simrun::Reply reply = expecting("[[expect]]\nresult = 'win_rate'\nmin = 1\n[[expect]]\nresult = 'time_to_kill_s.mean'\nmin = 10\nmax = 10\n");
  INFO(reply.body.dump(2));
  CHECK(reply.code == 0);
  CHECK(reply.body["status"] == "ok");
  CHECK(reply.body["expect"] == "2 of 2 as expected");
  CHECK(!run(kKnownFight).body.contains("expect"));
}

TEST_CASE("a result outside its range has its own exit code, and the results are still there") {
  const simrun::Reply reply = expecting("[[expect]]\nresult = 'win_rate'\nmin = 0.5\n[[expect]]\nresult = 'time_to_kill_s.mean'\nmin = 20\nmax = 30\n");
  INFO(reply.body.dump(2));
  CHECK(reply.code == 6);
  CHECK(reply.body["status"] == "not_as_expected");
  CHECK(reply.body["expect"] == "1 of 2 as expected");
  REQUIRE(reply.body["errors"].size() == 1);
  CHECK(reply.body["errors"][0]["field"] == "expect[1]");
  CHECK(has(reply.body["errors"][0]["problem"], "time_to_kill_s.mean is 10"));
  CHECK(has(reply.body["errors"][0]["expected"], "20 to 30"));
  CHECK(reply.body["results"]["win_rate"] == 1);
}

TEST_CASE("a result without a value is not as expected") {
  std::string hopeless = kKnownFight;  // the player never wins, so there is no time to kill
  hopeless.replace(hopeless.find("damage = 1,"), 11, "damage = 1000,");
  hopeless.replace(hopeless.find("interval_s = 50"), 15, "interval_s = 1.5");
  const simrun::Reply reply = run(hopeless + "[[expect]]\nresult = 'time_to_kill_s.mean'\nmax = 30\n");
  INFO(reply.body.dump(2));
  CHECK(reply.code == 6);
  CHECK(has(reply.body["errors"][0]["problem"], "no value"));
}

TEST_CASE("mistakes in expect are scenario errors") {
  CHECK(first_error(std::string(kKnownFight) + "[[expect]]\nresult = 'win_rate'\n")["field"] == "expect[0]");
  CHECK(first_error(std::string(kKnownFight) + "[[expect]]\nresult = 'win_rate'\nmin = 2\nmax = 1\n")["field"] == "expect[0]");
  const simrun::Reply reply = expecting("[[expect]]\nresult = 'winrate'\nmin = 1\n");
  CHECK(reply.code == 1);
  CHECK(reply.body["errors"][0]["field"] == "expect[0].result");
  CHECK(has(reply.body["errors"][0]["expected"], "win_rate"));
}

TEST_CASE("a yes or no result counts as 1 or 0") {
  const std::string map = simrun::examples().at("path");
  CHECK(run(map + "\n[[expect]]\nresult = 'found'\nmin = 1\n").code == 0);
  CHECK(run(map + "\n[[expect]]\nresult = 'found'\nmax = 0\n").code == 6);
}

TEST_CASE("sweep says that it does not check expect") {
  simrun::Options o;
  o.params = {"boss.hp=100:200:100"};
  const simrun::Reply reply = run(std::string(kKnownFight) + "[[expect]]\nresult = 'win_rate'\nmax = 0\n", o);
  INFO(reply.body.dump(2));
  CHECK(reply.code == 0);
  REQUIRE(reply.body["warnings"].size() == 1);
  CHECK(has(reply.body["warnings"][0], "expect"));
}

TEST_SUITE_END();
