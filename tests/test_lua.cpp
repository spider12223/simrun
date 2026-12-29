#include "helpers.hpp"

#include "core/lua.hpp"
#include "core/scenario.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

using namespace simrun;

TEST_SUITE_BEGIN("lua");

static double eval(const std::string& body, double a = 0, double b = 0) {
  Lua lua;
  Rng rng(1, 0);
  lua.use(rng);
  auto f = lua.compile("formulas.test", "a, b", body);
  return lua.number(f, a, b);
}

static std::string script_error(const std::string& body) {
  try {
    eval(body);
  } catch (const ScriptError& e) {
    return e.what();
  }
  return "no error";
}

TEST_CASE("a formula gets its inputs and returns a number") {
  CHECK(eval("return math.max(1, a - b * 0.5)", 120, 10) == 115);
  CHECK(eval("return a // 2", 7) == 3);
}

TEST_CASE("an endless loop is stopped") {
  CHECK(script_error("while true do end").find("too many instructions") != std::string::npos);
  CHECK(script_error("local function f() return f() end return f()").find("too many instructions") !=
        std::string::npos);
}

TEST_CASE("a script that uses too much memory is stopped, and the state still works afterwards") {
  Lua lua;
  Rng rng(1, 0);
  lua.use(rng);
  auto hog = lua.compile("formulas.hog", "a", "local t = {} for i = 1, 1e9 do t[i] = ('x'):rep(1000) .. i end return 1");
  auto fine = lua.compile("formulas.fine", "a", "return a + 1");
  CHECK_THROWS_WITH_AS(lua.number(hog, 1), doctest::Contains("too much memory"), ScriptError);
  CHECK(lua.number(fine, 1) == 2);
  CHECK(script_error("return #('x'):rep(1e9)").find("too much memory") != std::string::npos);
}

TEST_CASE("dangerous and unpredictable functions do not exist") {
  for (const char* name : {"os", "io", "package", "debug", "coroutine", "require", "load", "loadfile", "dofile",
                           "pcall", "xpcall", "getmetatable", "setmetatable", "rawset", "rawget", "collectgarbage",
                           "print", "_G"})
    CHECK_MESSAGE(script_error(std::string("return ") + name + " == nil and 1 or 0").find("'" + std::string(name) + "' does not exist") != std::string::npos, name);
  CHECK(eval("return math.randomseed == nil and 1 or 0") == 1);
  CHECK(eval("return string.dump == nil and 1 or 0") == 1);
}

TEST_CASE("scripts cannot keep values between calls, which would break equal results on any thread count") {
  CHECK(script_error("counter = 1 return 1").find("cannot change 'counter'") != std::string::npos);
  CHECK(script_error("math.x = 1 return 1").find("cannot change 'x'") != std::string::npos);
  CHECK(script_error("string.x = 1 return 1").find("cannot change 'x'") != std::string::npos);
}

TEST_CASE("random numbers come from the engine's generator") {
  Lua lua;
  auto f = lua.compile("formulas.test", "a", "return random()");
  auto g = lua.compile("formulas.test", "a", "return math.random()");
  Rng rng(5, 9), same(5, 9);
  lua.use(rng);
  CHECK(lua.number(f, 0) == same.uniform());
  CHECK(lua.number(g, 0) == same.uniform());
  for (int i = 0; i < 200; ++i) {
    double die = eval("return random(6)");
    CHECK((die >= 1 && die <= 6));
  }
  CHECK(eval("return random(5, 5)") == 5);
  CHECK(script_error("return random(3, 1)").find("random") != std::string::npos);
  CHECK(script_error("return random(nil)") == "formulas.test:1: bad argument #1 to 'random' (number expected, got nil)");
  CHECK(script_error("return random(1, 2, 3)").find("random() takes no, one or two numbers") != std::string::npos);
}

TEST_CASE("tries() counts the tries until the first success") {
  Lua lua;
  Rng rng(3, 1);
  lua.use(rng);
  auto f = lua.compile("formulas.test", "chance, most", "return tries(chance, most)");
  double sum = 0, capped = 0;
  std::array<int, 4> count{};
  for (int i = 0; i < 100000; ++i) {
    const double x = lua.number(f, 0.05, 1e9);
    REQUIRE((x >= 1 && x == std::floor(x)));
    if (x <= 3) ++count[static_cast<std::size_t>(x)];
    sum += x;
    capped += lua.number(f, 0.05, 30);
  }
  CHECK(sum / 1e5 == doctest::Approx(20).epsilon(0.02));
  CHECK(capped / 1e5 == doctest::Approx(15.71).epsilon(0.01));  // (1 - 0.95^30) / 0.05
  CHECK(count[1] / 1e5 == doctest::Approx(0.05).epsilon(0.05));
  CHECK(count[3] / 1e5 == doctest::Approx(0.05 * 0.95 * 0.95).epsilon(0.05));
  CHECK(eval("return tries(1)") == 1);
  CHECK(eval("return tries(0, 40)") == 40);
  CHECK(script_error("return tries(0)").find("never succeeds") != std::string::npos);
  CHECK(script_error("return tries(0.5, 0)").find("at least 1") != std::string::npos);
}

// Compares many draws with the exact binomial probabilities (chi-square test).
static void check_successes(int n, double p) {
  CAPTURE(n);
  CAPTURE(p);
  Lua lua;
  Rng rng(11, static_cast<std::uint64_t>(n));
  lua.use(rng);
  auto f = lua.compile("formulas.test", "n, chance", "return successes(n, chance)");
  constexpr int kDraws = 200000;
  std::vector<int> seen(static_cast<std::size_t>(n) + 1);
  for (int i = 0; i < kDraws; ++i) {
    const double x = lua.number(f, n, p);
    REQUIRE((x >= 0 && x <= n && x == std::floor(x)));
    ++seen[static_cast<std::size_t>(x)];
  }
  double chi2 = 0, expected = 0, got = 0;
  int bins = 0;
  for (int k = 0; k <= n; ++k) {
    expected += kDraws * std::exp(std::lgamma(n + 1.0) - std::lgamma(k + 1.0) - std::lgamma(n - k + 1.0) + k * std::log(p) + (n - k) * std::log1p(-p));
    got += seen[static_cast<std::size_t>(k)];
    if (expected < 10 && k < n) continue;  // too few to compare: join with the next one
    chi2 += (got - expected) * (got - expected) / std::max(expected, 1.0);
    ++bins;
    expected = got = 0;
  }
  CHECK(chi2 < bins + 5 * std::sqrt(2.0 * bins));
}

TEST_CASE("successes() follows the exact binomial distribution, for small and large counts") {
  for (const auto& [n, p] : std::vector<std::pair<int, double>>{
           {1, 0.3}, {20, 0.3}, {20, 0.8}, {30, 0.5}, {100, 0.5}, {1000, 0.004}, {1000, 0.02}, {1000, 0.97}, {5000, 0.4}})
    check_successes(n, p);
  CHECK(eval("return successes(10, 0)") == 0);
  CHECK(eval("return successes(10, 1)") == 10);
  CHECK(eval("return successes(0, 0.5)") == 0);
  CHECK(eval("return successes(1e9, 0.25)") == doctest::Approx(2.5e8).epsilon(0.001));
  CHECK(script_error("return successes(-1, 0.5)").find("successes(count, chance)") != std::string::npos);
  CHECK(script_error("return successes(2e9, 0.5)").find("successes(count, chance)") != std::string::npos);
}

TEST_CASE("normal() gives a bell curve") {
  Lua lua;
  Rng rng(3, 1);
  lua.use(rng);
  auto f = lua.compile("formulas.test", "mean, sd", "return normal(mean, sd)");
  double sum = 0, squares = 0;
  for (int i = 0; i < 100000; ++i) {
    const double x = lua.number(f, 50, 4);
    sum += x;
    squares += (x - 50) * (x - 50);
  }
  CHECK(sum / 1e5 == doctest::Approx(50).epsilon(0.001));
  CHECK(std::sqrt(squares / 1e5) == doctest::Approx(4).epsilon(0.01));
  CHECK(eval("return normal(7, 0)") == 7);
  CHECK(script_error("return normal(1, -1)").find("normal(mean, sd)") != std::string::npos);
}

TEST_CASE("the safe functions cannot be replaced, not even for one call") {
  for (const char* body : {"math = {} return 1", "random = 5 return 1", "function random() return 1 end return 1", "_ENV.random = 5 return 1"}) {
    CAPTURE(body);
    CHECK_THROWS(eval(body));
  }
  CHECK(eval("local random = 5 return random") == 5);
  CHECK(eval("local t = { math = 3 } return t.math + math.floor(1.5)") == 4);
  CHECK(eval("return a -- a comment at the end", 6) == 6);
  CHECK_THROWS(eval("return 1 end do return 2"));
  CHECK(script_error("local x = 1\nreturn random(3, 1)").find("formulas.test:2:") == 0);
}

TEST_CASE("answers are reused only when that cannot change them") {
  Lua lua;
  Rng rng(5, 9);
  lua.use(rng);
  auto both = lua.compile("formulas.test", "a, b", "return a * 100 + b");
  auto first = lua.compile("formulas.test", "a, b", "return a");
  auto dice = lua.compile("formulas.test", "a, b", "if a > 0.5 then return random() end return 7");
  auto hidden = lua.compile("formulas.test", "a, b", "return math['ran' .. 'dom']()");
  auto flag = lua.compile("formulas.test", "a, b", "return b and a or -a");
  auto zero = lua.compile("formulas.test", "a, b", "return 1 / a > 0 and 1 or 2");
  for (int round = 0; round < 3; ++round) {
    for (int a = 0; a < 40; ++a)
      for (int b = 0; b < 40; ++b) {
        REQUIRE(lua.number(both, a, b) == a * 100 + b);
        REQUIRE(lua.number(first, a, b) == a);
      }
    CHECK(lua.number(dice, 1, 0) != lua.number(dice, 1, 0));
    CHECK(lua.number(dice, 0, 0) == 7);
    CHECK(lua.number(hidden, 1, 0) != lua.number(hidden, 1, 0));
    CHECK(lua.number(flag, 5, true) == 5);
    CHECK(lua.number(flag, 5, false) == -5);
    CHECK(lua.number(zero, 0.0, 0) == 1);
    CHECK(lua.number(zero, -0.0, 0) == 2);
  }
  // Inputs that never repeat still work (and stop the search for repeats).
  for (int i = 0; i < 20000; ++i) REQUIRE(lua.number(both, i * 0.5, 1) == i * 50 + 1);
}

TEST_CASE("wrong return values and script mistakes are explained with the formula's name") {
  CHECK(script_error("return 'x'") == "formulas.test: returned a string, expected a normal number");
  CHECK(script_error("local x = 1") == "formulas.test: returned nil, expected a normal number");
  CHECK(script_error("return 0/0") == "formulas.test: returned nan, expected a normal number");
  CHECK(script_error("return a + missing").find("'missing' does not exist") != std::string::npos);
}

TEST_CASE("a syntax error is a scenario error, so validate finds it") {
  Lua lua;
  CHECK_THROWS_AS(lua.compile("formulas.test", "a", "return return"), ScenarioError);
}

TEST_CASE("pairs visits text keys in the same order every time") {
  const char* body = "local t, s = {a=1,b=2,c=3,d=4,e=5,f=6,g=7}, 0 for _, v in pairs(t) do s = s * 10 + v end return s";
  CHECK(eval(body) == eval(body));
}

TEST_SUITE_END();
