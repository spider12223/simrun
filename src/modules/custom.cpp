#include "core/lua.hpp"
#include "core/module.hpp"
#include "core/parallel.hpp"
#include "core/stats.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <memory>
#include <set>

namespace simrun {
namespace {

constexpr std::size_t kMaxNames = 30;

struct Answer {
  std::string name;
  bool yes_no;  // true/false answers are reported as a rate
};

ScriptError problem(std::int64_t run, const std::string& what) { return ScriptError(std::format("formulas.run: run {} {}", run, what)); }

// One worker's script with its constants.
class Script {
 public:
  explicit Script(const json& cfg) : formula_(lua_.compile("formulas.run", "run, vars", cfg["formulas"]["run"])) {
    lua_.limit_instructions(cfg["max_instructions"]);
    sol::table vars = lua_.state().create_table();
    for (const auto& [name, value] : cfg["vars"].items()) vars[name] = value.get<double>();
    vars_ = lua_.locked(vars, "vars");
  }

  // Calls the script for one run, then take(name, value, is it true/false) for everything it returned.
  template <class Take>
  void run(std::uint64_t seed, std::int64_t run, Take take) {
    Rng rng(seed, static_cast<std::uint64_t>(run));
    lua_.use(rng);
    lua_.call(formula_, [&](lua_State* L) {
      if (lua_type(L, -1) != LUA_TTABLE) {
        if (lua_type(L, -1) != LUA_TNUMBER && lua_type(L, -1) != LUA_TBOOLEAN)
          throw problem(run, std::format("returned {}, expected a number or named numbers like {{ kills = 5 }}", kind(L)));
        take("value", value(L, "value", run), lua_isboolean(L, -1));
        return;
      }
      bool any = false;
      lua_pushnil(L);
      while (lua_next(L, -2) != 0) {
        if (lua_type(L, -2) != LUA_TSTRING) throw problem(run, "returned a list, expected names, like { kills = 5 }");
        const char* name = lua_tostring(L, -2);
        take(name, value(L, name, run), lua_isboolean(L, -1));
        any = true;
        lua_pop(L, 1);
      }
      if (!any) throw problem(run, "returned an empty table, expected named numbers like { kills = 5 }");
    }, static_cast<double>(run), vars_);
    lua_.use(idle_);
  }

 private:
  static std::string kind(lua_State* L) { return lua_isnil(L, -1) ? "nothing" : std::string("a ") + luaL_typename(L, -1); }
  static double value(lua_State* L, const char* name, std::int64_t run) {
    if (lua_isboolean(L, -1)) return lua_toboolean(L, -1);
    if (lua_type(L, -1) != LUA_TNUMBER) throw problem(run, std::format("returned a table where \"{}\" is {}, expected a number or true/false", name, kind(L)));
    const double x = lua_tonumber(L, -1);
    if (!std::isfinite(x)) throw problem(run, std::format("returned a value where \"{}\" is not a normal number", name));
    return x;
  }

  Lua lua_;
  Formula formula_;
  sol::table vars_;
  Rng idle_{0, 0};
};

json run(Job& job) {
  // Run 0 decides which names there are, listed in the order in which the script mentions them.
  std::vector<Answer> answers;
  std::vector<std::pair<std::string, double>> first;
  Script(job.cfg).run(job.seed, 0, [&](const char* name, double value, bool yes_no) {
    answers.push_back({name, yes_no});
    first.emplace_back(name, value);
  });
  if (answers.size() > kMaxNames) throw problem(0, std::format("returned {} numbers, expected at most {}", answers.size(), kMaxNames));
  const std::string body = job.cfg["formulas"]["run"];
  std::sort(answers.begin(), answers.end(), [&](const Answer& a, const Answer& b) {
    const std::size_t x = body.find(a.name), y = body.find(b.name);
    return x != y ? x < y : a.name < b.name;
  });

  const auto width = static_cast<std::int64_t>(answers.size());
  Records<double> values(job.runs * width);
  auto column = [&](const char* name) { return std::find_if(answers.begin(), answers.end(), [&](const Answer& a) { return a.name == name; }) - answers.begin(); };
  for (const auto& [name, value] : first) values[column(name.c_str())] = value;
  parallel_runs(job.runs - 1, job.threads, [&] {
    return [&, script = std::make_unique<Script>(job.cfg)](std::int64_t i) {
      const std::int64_t run = i + 1;
      std::int64_t found = 0;
      script->run(job.seed, run, [&](const char* name, double value, bool yes_no) {
        const std::int64_t at = column(name);
        if (at == width) throw problem(run, std::format("returned \"{}\", which run 0 did not", name));
        if (answers[static_cast<std::size_t>(at)].yes_no != yes_no) throw problem(run, std::format("returned a table where \"{}\" is sometimes a number and sometimes true/false", name));
        values[run * width + at] = value;
        ++found;
      });
      if (found != width) throw problem(run, "returned fewer names than run 0");
    };
  });

  if (job.trace)
    for (std::int64_t i = 0; i < job.runs; ++i) {
      json line{{"run", i}};
      for (std::int64_t k = 0; k < width; ++k) line[answers[static_cast<std::size_t>(k)].name] = values[i * width + k];
      *job.trace << line.dump() << "\n";
    }

  std::vector<std::pair<std::string, std::function<json()>>> fields;
  for (std::int64_t k = 0; k < width; ++k) {
    const Answer& answer = answers[static_cast<std::size_t>(k)];
    fields.emplace_back(answer.name, [&, k, yes_no = answer.yes_no]() -> json {
      std::vector<double> all(static_cast<std::size_t>(job.runs));
      for (std::int64_t i = 0; i < job.runs; ++i) all[static_cast<std::size_t>(i)] = values[i * width + k];
      if (!yes_no) return summarize(std::move(all));
      const std::int64_t hits = std::count(all.begin(), all.end(), 1.0);
      return {{"rate", tidy(static_cast<double>(hits) / static_cast<double>(job.runs))}, {"rate_95pct_range", rate_range(hits, job.runs)}};
    });
  }
  return parallel_fields(job.threads, fields);
}

// Numbers from [vars] that the script never reads, as far as its text shows.
void unread_vars(const json& cfg, std::vector<std::string>& warnings) {
  const std::string body = cfg["formulas"]["run"];
  const auto word = [&](std::size_t i) { return i < body.size() && (std::isalnum(static_cast<unsigned char>(body[i])) || body[i] == '_'); };
  const auto skip_spaces = [&](std::size_t i) { return std::min(body.find_first_not_of(" \t\r\n", i), body.size()); };
  std::set<std::string> read;
  for (std::size_t at = body.find("vars"); at != std::string::npos; at = body.find("vars", at + 4)) {
    if ((at > 0 && word(at - 1)) || word(at + 4)) continue;  // part of a longer name
    const std::size_t dot = skip_spaces(at + 4);
    if (dot == body.size() || body[dot] != '.') return;  // vars[name] or vars as a whole: anything may be read
    const std::size_t start = skip_spaces(dot + 1);
    std::size_t end = start;
    while (word(end)) ++end;
    read.insert(body.substr(start, end - start));
  }
  for (const auto& [name, value] : cfg["vars"].items())
    if (!read.contains(name)) warnings.push_back("formulas.run never reads vars." + name + ", so changing it has no effect");
}

}  // namespace

Module custom_module() {
  Module m;
  m.name = "custom";
  m.summary = "Your own rules as one Lua function that plays one run: wars between countries, enemy waves, teams, card games, drop rates, economies, queues, project risk. If no other module fits, use this one.";
  m.rules = {
      "formulas.run gets run (0, 1, 2, ...) and vars (the constants from [vars]).",
      "Return one number, or named numbers and true/false answers: return { kills = 12, lucky = true }. Every run must return the same names.",
      "Numbers are summarized (mean, percentiles, ...), true/false answers become a rate.",
      "random() gives 0 to 1, random(6) gives 1 to 6, random(a, b) gives a to b. Nothing can be kept between runs.",
      "Use these instead of loops with one roll each, they are far faster: tries(chance, max) = tries until the first success, at most max (max is optional). successes(count, chance) = how many of count tries succeed. normal(mean, sd) = bell curve, for example the sum of many small amounts.",
      "A fast loop does about 100 million Lua instructions per second and thread. If a module fits (combat, timing, ...), it is much faster.",
  };
  m.fields = {
      map("vars", "Constants for the script. Change them with simrun sweep --param vars.NAME=...", number("", "")).def(json::object()),
      integer("max_instructions", "Stops endless loops. Lua instructions per run.").range(1e4, 1e12).def(Lua::kMaxInstructions),
      table("formulas", "", {text("run", "Lua function body. Inputs: run, vars")}),
  };
  m.default_runs = 10000;
  m.check = [](const json& cfg) { Script{cfg}; };
  m.hints = unread_vars;
  m.run = run;
  return m;
}

}  // namespace simrun
