#pragma once
#include "core/rng.hpp"

#include <sol/sol.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace simrun {

// A script failed while running (exit code 2). The message starts with the formula's name.
struct ScriptError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Formula {
  std::string name;
  sol::protected_function run;
  explicit operator bool() const { return run.valid(); }

  // Scripts cannot keep anything between calls, so equal inputs give equal answers unless random() was
  // called. Most damage formulas see only a handful of different inputs: those answers are looked up.
  static constexpr std::size_t kMaxInputs = 8, kSlots = 1024;
  struct Answer {
    std::array<std::uint64_t, kMaxInputs> inputs;
    double value;
    bool filled = false;
  };
  std::vector<std::size_t> used = {};  // positions of the inputs that the body mentions
  std::vector<Answer> answers = {};    // empty = looking up does not pay off
  std::uint32_t lookups = 0, found = 0;
};

// One locked-down Lua state. Every worker thread makes its own.
class Lua {
 public:
  static constexpr std::int64_t kMaxInstructions = 20'000'000;  // per call, roughly a tenth of a second
  static constexpr std::size_t kMaxMemory = 64u << 20;          // per state

  Lua();
  Lua(const Lua&) = delete;
  Lua& operator=(const Lua&) = delete;

  // Scripts draw their random numbers from this generator.
  void use(Rng& rng) { rng_ = &rng; }

  // Another instruction limit per call than kMaxInstructions.
  void limit_instructions(std::int64_t count) { max_instructions_ = count; }

  // `body` is a function body; `inputs` are its parameter names ("raw, armor").
  Formula compile(const std::string& name, const std::string& inputs, const std::string& body);

  // A read-only view of a table, for giving tables to scripts.
  // Reading a name that is not in it is an error that says name.key, except for the keys of `known`: those give nil.
  sol::table locked(const sol::table& t, const std::string& name, const sol::object& known = sol::lua_nil);

  // How often scripts asked for random numbers so far.
  std::uint64_t draws() const { return draws_; }

  // Calls a formula that must return one normal number. Inputs are numbers or true/false.
  template <class... Args>
    requires(std::is_arithmetic_v<Args> && ...)
  double number(Formula& f, Args... args) {
    static_assert(sizeof...(args) <= Formula::kMaxInputs);
    Formula::Answer* slot = nullptr;
    std::array<std::uint64_t, Formula::kMaxInputs> inputs{};
    if (!f.answers.empty()) {
      const std::array<std::uint64_t, sizeof...(args)> all{std::bit_cast<std::uint64_t>(static_cast<double>(args))...};
      std::uint64_t hash = 0;
      for (const std::size_t i : f.used) {
        inputs[i] = all[i];
        hash = (hash ^ all[i]) * 0x9E3779B97F4A7C15u;
        hash ^= hash >> 32;
      }
      slot = &f.answers[hash % Formula::kSlots];
      ++f.lookups;
      if (slot->filled && slot->inputs == inputs) {
        ++f.found;
        return slot->value;
      }
      if (f.lookups == 4096) {
        if (f.found < 1024) {
          f.answers = {};
          slot = nullptr;
        }
        f.lookups = f.found = 0;
      }
    }
    const std::uint64_t draws_before = draws_;
    const double x = fresh_number(f, args...);
    if (slot && draws_ == draws_before) *slot = {inputs, x, true};
    return x;
  }

  // The same without looking for earlier answers. Inputs may also be tables.
  template <class... Args>
  double fresh_number(const Formula& f, const Args&... args) {
    double x = 0;
    call(f, [&](lua_State* L) {
      x = lua_type(L, -1) == LUA_TNUMBER ? lua_tonumber(L, -1) : std::numeric_limits<double>::quiet_NaN();
      if (!std::isfinite(x)) bad_number(f, L);
    }, args...);
    return x;
  }

  // Calls a formula that may return anything; `read` gets the Lua stack with the answer on top.
  template <class Read, class... Args>
  void call(const Formula& f, Read read, const Args&... args) {
    lua_State* L = state_.lua_state();
    ticks_ = 0;
    f.run.push(L);
    (push(L, args), ...);
    if (lua_pcall(L, sizeof...(args), 1, 0) != LUA_OK) fail(f, L);
    read(L);
    lua_pop(L, 1);
  }

  sol::state& state() { return state_; }

 private:
  static void* allocate(void* self, void* block, std::size_t old_size, std::size_t new_size);
  static void on_tick(lua_State* L, lua_Debug*);
  static int random(lua_State* L);
  static int tries(lua_State* L);
  static int successes(lua_State* L);
  static int normal(lua_State* L);
  static void push(lua_State* L, bool value) { lua_pushboolean(L, value); }
  static void push(lua_State* L, double value) { lua_pushnumber(L, value); }
  static void push(lua_State* L, int value) { lua_pushnumber(L, value); }
  static void push(lua_State* L, const sol::table& value) { value.push(L); }
  [[noreturn]] static void fail(const Formula& f, lua_State* L);        // the error message is on the stack
  [[noreturn]] static void bad_number(const Formula& f, lua_State* L);  // the wrong answer is on the stack

  std::size_t used_ = 0;
  std::size_t limit_ = static_cast<std::size_t>(-1);  // no limit until the safe environment is ready
  std::int64_t ticks_ = 0, max_instructions_ = kMaxInstructions;
  std::uint64_t draws_ = 0;  // how often scripts asked for random numbers
  Rng fallback_rng_{0, 0};
  Rng* rng_ = &fallback_rng_;
  sol::state state_;
  sol::table safe_;
  sol::protected_function strict_;
};

}  // namespace simrun
