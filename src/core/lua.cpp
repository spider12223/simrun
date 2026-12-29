#include "core/lua.hpp"

#include "core/scenario.hpp"

#include <cmath>
#include <cstdlib>
#include <format>

namespace simrun {

// Builds the only things a script can see. Tables are locked: a value kept between calls would make
// results depend on which thread did which run.
static const char* const kSafeEnvironment = R"lua(
  local function lock(t)
    return setmetatable({}, {
      __index = t,
      __newindex = function(_, k)
        error("cannot change '" .. tostring(k) .. "': scripts cannot keep values between calls, use 'local'", 2)
      end,
      __metatable = false,
    })
  end
  local function copy(t, without)
    local out = {}
    for k, v in pairs(t) do if not without[k] then out[k] = v end end
    return out
  end
  local safe_math = copy(math, { randomseed = true })
  safe_math.random = random
  local safe_string = lock(copy(string, { dump = true }))
  local strings = getmetatable("")
  strings.__index = safe_string
  strings.__metatable = false
  return lock({
    assert = assert, error = error, ipairs = ipairs, next = next, pairs = pairs, select = select,
    tonumber = tonumber, tostring = tostring, type = type, random = random,
    math = lock(safe_math), string = safe_string, table = lock(copy(table, {})), utf8 = lock(copy(utf8, {})),
  })
)lua";
// shortcut: tostring({}) shows a memory address, so a script that turns that text into a number is not
// repeatable. Replace tostring if anybody ever needs it for tables.

static constexpr int kInstructionsPerTick = 10'000;

Lua::Lua() : state_(sol::default_at_panic, allocate, this) {
  lua_State* L = state_.lua_state();
  *static_cast<Lua**>(lua_getextraspace(L)) = this;
  const luaL_Reg libraries[]{{LUA_GNAME, luaopen_base},
                             {LUA_MATHLIBNAME, luaopen_math},
                             {LUA_STRLIBNAME, luaopen_string},
                             {LUA_TABLIBNAME, luaopen_table},
                             {LUA_UTF8LIBNAME, luaopen_utf8}};
  for (const auto& [name, open] : libraries) {
    luaL_requiref(L, name, open, 1);
    lua_pop(L, 1);
  }
  state_.set_function("random", sol::overload([this] { return rng_->uniform(); },
                                              [this](double high) { return pick(1, high); },
                                              [this](double low, double high) { return pick(low, high); }));
  sol::protected_function_result safe = state_.safe_script(kSafeEnvironment, sol::script_pass_on_error);
  if (!safe.valid()) throw std::runtime_error(std::string("Lua setup failed: ") + safe.get<sol::error>().what());
  safe_ = safe.get<sol::table>();
  lua_sethook(L, on_tick, LUA_MASKCOUNT, kInstructionsPerTick);
  limit_ = kMaxMemory;
}

double Lua::pick(double low, double high) {
  low = std::ceil(low);
  high = std::floor(high);
  if (!(low <= high) || low < -9e15 || high > 9e15) throw std::runtime_error("random(low, high) needs low <= high");
  return static_cast<double>(rng_->between(static_cast<std::int64_t>(low), static_cast<std::int64_t>(high)));
}

void* Lua::allocate(void* self, void* block, std::size_t old_size, std::size_t new_size) {
  Lua& lua = *static_cast<Lua*>(self);
  if (!block) old_size = 0;  // then Lua passes the kind of object here, not a size
  if (new_size == 0) {
    std::free(block);
    lua.used_ -= old_size;
    return nullptr;
  }
  if (new_size > old_size && lua.used_ - old_size + new_size > lua.limit_) return nullptr;
  void* moved = std::realloc(block, new_size);
  if (moved) lua.used_ += new_size - old_size;
  return moved;
}

void Lua::on_tick(lua_State* L, lua_Debug*) {
  Lua& lua = **static_cast<Lua**>(lua_getextraspace(L));
  if (++lua.ticks_ > kMaxInstructions / kInstructionsPerTick) luaL_error(L, "too many instructions (endless loop?)");
}

Formula Lua::compile(const std::string& name, const std::string& inputs, const std::string& body) {
  // Everything before the body stays on line 1, so line numbers in messages match the scenario text.
  const std::string code = "local " + inputs + " = ...; " + body;
  lua_State* L = state_.lua_state();
  if (luaL_loadbufferx(L, code.data(), code.size(), ("=" + name).c_str(), "t") != LUA_OK) {
    const std::string message = lua_tostring(L, -1);
    lua_pop(L, 1);
    throw ScenarioError(name, message, "a Lua function body with inputs: " + inputs);
  }
  safe_.push(L);
  lua_setupvalue(L, -2, 1);  // the first upvalue of a loaded chunk is its environment
  Formula f{name, sol::protected_function(L, -1)};
  lua_pop(L, 1);
  return f;
}

void Lua::fail(const Formula& f, const sol::protected_function_result& result) {
  const std::string message = result.get<sol::error>().what();
  if (message.find("not enough memory") != std::string::npos)
    throw ScriptError(std::format("{}: used too much memory (limit {} MB)", f.name, kMaxMemory >> 20));
  throw ScriptError(message.starts_with(f.name) ? message : f.name + ": " + message);
}

double Lua::number_from(const Formula& f, const sol::object& value) {
  if (value.get_type() != sol::type::number) {
    const std::string type = lua_typename(value.lua_state(), static_cast<int>(value.get_type()));
    throw ScriptError(f.name + ": returned " + (type == "nil" || type == "no value" ? "nil" : "a " + type) +
                      ", expected a number");
  }
  const double x = value.as<double>();
  if (!std::isfinite(x))
    throw ScriptError(f.name + ": returned " + (std::isnan(x) ? "nan" : "infinity") + ", expected a normal number");
  return x;
}

}  // namespace simrun
