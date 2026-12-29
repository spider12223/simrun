#include "core/lua.hpp"

#include "core/scenario.hpp"

#include <algorithm>
#include <cctype>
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
      __pairs = function(self) return function(_, k) return next(t, k) end, self, nil end,
      __metatable = false,
    })
  end
  -- A misspelled name would quietly be nil, and 'vars.chanse or 7' a wrong answer. `known`: names that may be nil.
  local function strict(t, start, known)
    return lock(setmetatable(t, { __index = function(_, k)
      if known and known[k] then return nil end
      local names = {}
      for name in next, known or t do names[#names + 1] = tostring(name) end
      table.sort(names)
      local more = #names > 20 and ", ..." or ""
      error("'" .. start .. tostring(k) .. "' does not exist, known: " .. table.concat(names, ", ", 1, math.min(#names, 20)) .. more, 2)
    end }))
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
  return strict({
    assert = assert, error = error, ipairs = ipairs, next = next, pairs = pairs, select = select,
    tonumber = tonumber, tostring = tostring, type = type,
    random = random, tries = tries, successes = successes, normal = normal,
    math = lock(safe_math), string = safe_string, table = lock(copy(table, {})), utf8 = lock(copy(utf8, {})),
  }, ""), strict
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
  lua_register(L, "random", random);
  lua_register(L, "tries", tries);
  lua_register(L, "successes", successes);
  lua_register(L, "normal", normal);
  sol::protected_function_result safe = state_.safe_script(kSafeEnvironment, sol::script_pass_on_error);
  if (!safe.valid()) throw std::runtime_error(std::string("Lua setup failed: ") + safe.get<sol::error>().what());
  safe_ = safe.get<sol::table>(0);
  strict_ = safe.get<sol::protected_function>(1);
  lua_sethook(L, on_tick, LUA_MASKCOUNT, kInstructionsPerTick);
  limit_ = kMaxMemory;
}

// A plain Lua function, because dice are rolled billions of times and sol2's wrapper costs more than the roll.
int Lua::random(lua_State* L) {
  Lua& lua = **static_cast<Lua**>(lua_getextraspace(L));
  const int count = lua_gettop(L);
  if (count > 2) return luaL_error(L, "random() takes no, one or two numbers");
  ++lua.draws_;
  if (count == 0) {
    lua_pushnumber(L, lua.rng_->uniform());
    return 1;
  }
  const double low = count == 2 ? std::ceil(luaL_checknumber(L, 1)) : 1, high = std::floor(luaL_checknumber(L, count));
  if (!(low <= high) || low < -9e15 || high > 9e15) return luaL_error(L, "random(low, high) needs low <= high");
  lua_pushnumber(L, static_cast<double>(lua.rng_->between(static_cast<std::int64_t>(low), static_cast<std::int64_t>(high))));
  return 1;
}

int Lua::tries(lua_State* L) {
  Lua& lua = **static_cast<Lua**>(lua_getextraspace(L));
  const double chance = luaL_checknumber(L, 1), most = std::floor(luaL_optnumber(L, 2, 9e15));
  if (!(chance > 0) && lua_isnoneornil(L, 2)) return luaL_error(L, "tries(chance) never succeeds with this chance, give a maximum: tries(chance, max)");
  if (!(most >= 1)) return luaL_error(L, "tries(chance, max) needs a max of at least 1");
  ++lua.draws_;
  lua_pushnumber(L, lua.rng_->tries(chance, most));
  return 1;
}

int Lua::successes(lua_State* L) {
  Lua& lua = **static_cast<Lua**>(lua_getextraspace(L));
  const double count = std::floor(luaL_checknumber(L, 1)), chance = luaL_checknumber(L, 2);
  if (!(count >= 0 && count <= 1e9)) return luaL_error(L, "successes(count, chance) needs a count from 0 to 1000000000");
  ++lua.draws_;
  lua_pushnumber(L, lua.rng_->successes(count, chance));
  return 1;
}

int Lua::normal(lua_State* L) {
  Lua& lua = **static_cast<Lua**>(lua_getextraspace(L));
  const double mean = luaL_optnumber(L, 1, 0), sd = luaL_optnumber(L, 2, 1);
  if (!(sd >= 0)) return luaL_error(L, "normal(mean, sd) needs an sd of 0 or more");
  ++lua.draws_;
  lua_pushnumber(L, mean + sd * lua.rng_->normal());
  return 1;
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
  if (++lua.ticks_ > lua.max_instructions_ / kInstructionsPerTick) luaL_error(L, "too many instructions (endless loop?)");
}

sol::table Lua::locked(const sol::table& t, const std::string& name, const sol::object& known) {
  return strict_(t, name + ".", known).get<sol::table>();
}

// Everything in the safe environment. A name missing here still works, only a little slower.
static const char* const kSafeNames[]{"assert", "error", "ipairs", "next", "pairs", "select", "tonumber", "tostring", "type",
                                      "random", "tries", "successes", "normal", "math", "string", "table", "utf8"};

// The names (and other words) that appear in a piece of code.
static std::vector<std::string> words(const std::string& code) {
  std::vector<std::string> out(1);
  for (const char c : code)
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') out.back() += c;
    else if (!out.back().empty()) out.emplace_back();
  if (out.back().empty()) out.pop_back();
  return out;
}

Formula Lua::compile(const std::string& name, const std::string& inputs, const std::string& body) {
  const auto names = words(inputs), mentioned = words(body);
  const auto uses = [&](const std::string& word) { return std::find(mentioned.begin(), mentioned.end(), word) != mentioned.end(); };

  // Everything before the body stays on line 1, so line numbers in messages match the scenario text.
  const std::string plain = "local " + inputs + " = ...; " + body;
  // The same body as an inner function that gets the safe functions it uses (random, math, ...) as constants.
  // That saves two table look-ups at every use, which counts in loops that run millions of times.
  std::string constants, values;
  for (const std::string key : kSafeNames) {
    if (!uses(key)) continue;
    constants += (constants.empty() ? "" : ", ") + key + " <const>";
    values += (values.empty() ? "" : ", ") + key;
  }
  const std::string fast = (constants.empty() ? "" : "local " + constants + " = " + values + "; ") + "return function(" + inputs + ") " + body + "\nend";

  lua_State* L = state_.lua_state();
  // The plain version is only checked: it gives clear messages and refuses a body that ends the function early.
  for (const std::string* code : {&plain, &fast}) {
    if (code == &fast) lua_pop(L, 1);
    if (luaL_loadbufferx(L, code->data(), code->size(), ("=" + name).c_str(), "t") != LUA_OK) {
      const std::string message = lua_tostring(L, -1);
      lua_pop(L, 1);
      throw ScenarioError(name, message, "a Lua function body with inputs: " + inputs);
    }
  }
  safe_.push(L);
  lua_setupvalue(L, -2, 1);  // the first upvalue of a loaded chunk is its environment
  Formula f{name, {}};
  ticks_ = 0;
  if (lua_pcall(L, 0, 1, 0) != LUA_OK) fail(f, L);
  f.run = sol::protected_function(L, -1);
  lua_pop(L, 1);

  // An input whose name never appears in the body cannot change the answer.
  for (std::size_t i = 0; i < names.size(); ++i)
    if (uses(names[i])) f.used.push_back(i);
  f.answers.resize(Formula::kSlots);
  return f;
}

void Lua::fail(const Formula& f, lua_State* L) {
  const char* text = lua_tostring(L, -1);
  const std::string message = text ? text : "error without a message";
  lua_pop(L, 1);
  if (message.find("not enough memory") != std::string::npos)
    throw ScriptError(std::format("{}: used too much memory (limit {} MB)", f.name, kMaxMemory >> 20));
  throw ScriptError(message.starts_with(f.name) ? message : f.name + ": " + message);
}

void Lua::bad_number(const Formula& f, lua_State* L) {
  const std::string type = luaL_typename(L, -1);
  const std::string got = type != "number" ? (type == "nil" ? "nil" : "a " + type) : std::isnan(lua_tonumber(L, -1)) ? "nan" : "infinity";
  lua_pop(L, 1);
  throw ScriptError(f.name + ": returned " + got + ", expected a normal number");
}

}  // namespace simrun
