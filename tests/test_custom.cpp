#include "helpers.hpp"

TEST_SUITE_BEGIN("custom");

static std::string custom(const std::string& body, const std::string& more = "runs = 1") {
  return "module = 'custom'\n" + more + "\n[formulas]\nrun = '''" + body + "'''\n";
}

TEST_CASE("a function that returns one number is summarized") {
  json r = results(custom("return run * 2", "runs = 5"));  // 0, 2, 4, 6, 8
  CHECK(r["value"]["mean"] == 4);
  CHECK(r["value"]["max"] == 8);
}

TEST_CASE("named numbers and yes/no answers") {
  json r = results(custom("return { coins = run, lucky = run < 3 }", "runs = 10"));
  CHECK(r["coins"]["mean"] == 4.5);
  CHECK(r["lucky"]["rate"] == 0.3);
  CHECK(r["lucky"]["rate_95pct_range"].size() == 2);
}

TEST_CASE("drop rates: a 5% drop takes 20 kills on average, and a pity timer helps") {
  const char* until_drop = "local kills = 0 repeat kills = kills + 1 until random() < vars.chance or kills == vars.pity return kills";
  const std::string body = custom(until_drop, "runs = 40000\nseed = 4");
  CHECK(results(body + "[vars]\nchance = 0.05\npity = 0")["value"]["mean"].get<double>() == doctest::Approx(20).epsilon(0.02));
  // With pity at 30: (1 - 0.95^30) / 0.05 = 15.71
  CHECK(results(body + "[vars]\nchance = 0.05\npity = 30")["value"]["mean"].get<double>() == doctest::Approx(15.71).epsilon(0.02));
}

TEST_CASE("a misspelled name is an error, never a silent nil") {
  const std::string vars = "[vars]\nchance = 0.1\npity = 30";
  json error = first_error(custom("return vars.chanse or 7") + vars);
  CHECK(has(error["problem"], "'vars.chanse' does not exist"));
  CHECK(has(error["problem"], "chance, pity"));
  CHECK(has(first_error(custom("return hpz or 7"))["problem"], "'hpz' does not exist"));
}

TEST_CASE("a number that the script never reads gets a warning") {
  const std::string vars = "[vars]\nchance = 0.1\nunused = 5";
  const simrun::Reply one = run(custom("return vars.chance") + vars);
  REQUIRE(one.body["warnings"].size() == 1);
  CHECK(has(one.body["warnings"][0], "vars.unused"));
  CHECK(run(custom("return vars.chance + vars['un' .. 'used']") + vars).body["warnings"].empty());  // cannot be known
  CHECK(run(custom("local v = vars return v.chance + v.unused") + vars).body["warnings"].empty());
}

TEST_CASE("the same results with 1 thread and many threads") {
  const std::string text = custom("local s = 0 for i = 1, 20 do s = s + random(6) end return { sum = s, high = s > 80 }", "runs = 20000");
  simrun::Options one, many;
  one.threads = 1;
  many.threads = 13;
  json r = results(text, one);
  CHECK(r == results(text, many));
  CHECK(r["sum"]["mean"].get<double>() == doctest::Approx(70).epsilon(0.005));
}

TEST_CASE("the lowest failing run is reported, whatever the thread count") {
  simrun::Options many;
  many.threads = 13;
  const std::string text = custom("if run >= 700 and run % 7 == 0 then error('bad ' .. run) end return 1", "runs = 20000");
  for (int i = 0; i < 20; ++i) CHECK(has(run(text, many).body["errors"][0]["problem"], "bad 700"));
}

TEST_CASE("mistakes are explained") {
  CHECK(has(first_error(custom("return 'x'"))["problem"], "returned a string"));
  CHECK(has(first_error(custom("return {}"))["problem"], "empty table"));
  CHECK(has(first_error(custom("return { a = 'x' }"))["problem"], "\"a\" is a string"));
  CHECK(has(first_error(custom("return { 5 }"))["problem"], "names"));
  CHECK(has(first_error(custom("return { a = 0/0 }"))["problem"], "\"a\" is not a normal number"));
  CHECK(has(first_error(custom("if run == 3 then return { b = 1 } end return { a = 1 }", "runs = 9"))["problem"], "run 3"));
  CHECK(has(first_error(custom("if run == 3 then return { a = 1, b = 1 } end return { a = 1 }", "runs = 9"))["problem"], "run 3"));
  CHECK(has(first_error(custom("vars.x = 1 return 1"))["problem"], "cannot change 'x'"));
}

TEST_CASE("long runs need a higher instruction limit") {
  const std::string body = "local x = 0 for i = 1, 3e7 do x = x + 1 end return x";
  CHECK(run(custom(body)).code == 2);
  CHECK(results(custom(body, "runs = 1\nmax_instructions = 200000000"))["value"]["mean"] == 3e7);
}

TEST_SUITE_END();
