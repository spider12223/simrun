#pragma once
#include "core/rng.hpp"

#include <sol/sol.hpp>

#include <cstddef>
#include <stdexcept>
#include <string>

namespace simrun {

// A script failed while running (exit code 2). The message starts with the formula's name.
struct ScriptError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Formula {
  std::string name;
  sol::protected_function run;
  explicit operator bool() const { return run.valid(); }
};

// One locked-down Lua state. Every worker thread makes its own.
class Lua {
 public:
  static constexpr int kMaxInstructions = 20'000'000;   // per call, roughly a tenth of a second
  static constexpr std::size_t kMaxMemory = 64u << 20;  // per state

  Lua();
  Lua(const Lua&) = delete;
  Lua& operator=(const Lua&) = delete;

  // Scripts draw their random numbers from this generator.
  void use(Rng& rng) { rng_ = &rng; }

  // `body` is a function body; `inputs` are its parameter names ("raw, armor").
  Formula compile(const std::string& name, const std::string& inputs, const std::string& body);

  // Calls a formula with the limits switched on.
  template <class... Args>
  sol::protected_function_result call(const Formula& f, Args&&... args) {
    ticks_ = 0;
    sol::protected_function_result result = f.run(std::forward<Args>(args)...);
    if (!result.valid()) fail(f, result);
    return result;
  }

  // Calls a formula that must return one normal number.
  template <class... Args>
  double number(const Formula& f, Args&&... args) {
    const sol::protected_function_result result = call(f, std::forward<Args>(args)...);
    return number_from(f, result.get<sol::object>());
  }
  static double number_from(const Formula& f, const sol::object& value);

  sol::state& state() { return state_; }

 private:
  static void* allocate(void* self, void* block, std::size_t old_size, std::size_t new_size);
  static void on_tick(lua_State* L, lua_Debug*);
  double pick(double low, double high);
  [[noreturn]] static void fail(const Formula& f, const sol::protected_function_result& result);

  std::size_t used_ = 0;
  std::size_t limit_ = static_cast<std::size_t>(-1);  // no limit until the safe environment is ready
  int ticks_ = 0;
  Rng fallback_rng_{0, 0};
  Rng* rng_ = &fallback_rng_;
  sol::state state_;
  sol::table safe_;
};

}  // namespace simrun
