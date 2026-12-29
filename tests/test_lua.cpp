#include "helpers.hpp"

#include "core/lua.hpp"
#include "core/scenario.hpp"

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
    CHECK_MESSAGE(eval(std::string("return ") + name + " == nil and 1 or 0") == 1, name);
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
}

TEST_CASE("wrong return values and script mistakes are explained with the formula's name") {
  CHECK(script_error("return 'x'") == "formulas.test: returned a string, expected a number");
  CHECK(script_error("local x = 1") == "formulas.test: returned nil, expected a number");
  CHECK(script_error("return 0/0") == "formulas.test: returned nan, expected a normal number");
  CHECK(script_error("return a + missing").find("global 'missing'") != std::string::npos);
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
