#include "core/lua.hpp"
#include "core/module.hpp"
#include "core/parallel.hpp"
#include "core/stats.hpp"

#include <format>
#include <limits>
#include <optional>

namespace simrun {
namespace {

using Tick = std::int64_t;
const char* const kDamageInputs = "raw, time, crit, ability";

struct Ability {
  std::string name;
  double damage, crit_chance, crit_mult, buff_chance;
  Tick cooldown, cast;
  int buff, needs_buff;  // positions in the buff list, -1 = none
  bool skip_while_buffed;
};
struct Buff {
  std::string name;
  Tick duration;
  double damage_mult, crit_chance_bonus, speed_mult;
  std::int64_t max_stacks;
};
struct Setup {
  double rate;
  Tick end, global_cooldown;
  std::vector<Ability> abilities;
  std::vector<Buff> buffs;
  std::vector<std::size_t> rotation;  // empty = first ready ability
  std::string damage;
  std::vector<std::string> warnings;
};

Setup read(const json& cfg) {
  Setup s{};
  s.rate = cfg["tick_rate"];
  // Rounds up to whole ticks. The tiny subtraction keeps 0.1 s x 60 = 6.000000000000001 at 6.
  auto ticks = [&](const json& seconds, const std::string& field) {
    const double exact = seconds.get<double>() * s.rate;
    const double rounded = std::ceil(exact - 1e-6);
    if (exact > 0 && rounded > exact * 1.02)
      s.warnings.push_back(std::format("{}: {} s becomes {} s, because everything happens in whole ticks of 1/{} s", field,
                                       tidy(seconds.get<double>()), tidy(rounded / s.rate), s.rate));
    return static_cast<Tick>(rounded);
  };
  s.end = static_cast<Tick>(std::llround(cfg["duration_s"].get<double>() * s.rate));
  s.global_cooldown = ticks(cfg["global_cooldown_s"], "global_cooldown_s");
  s.damage = cfg["formulas"].value("damage", "");

  auto unique = [](const auto& entries, const std::string& name, const std::string& field) {
    for (const auto& e : entries)
      if (e.name == name) throw ScenarioError(field, "\"" + name + "\" is used twice", "a different name for each");
  };
  for (const json& b : cfg["buffs"]) {
    const std::string field = std::format("buffs[{}]", s.buffs.size());
    unique(s.buffs, b["name"], field + ".name");
    s.buffs.push_back({b["name"], ticks(b["duration_s"], field + ".duration_s"), b["damage_mult"], b["crit_chance_bonus"], b["speed_mult"], b["max_stacks"]});
  }
  auto find = [](const auto& entries, const std::string& name, const std::string& field, const char* what) {
    for (std::size_t i = 0; i < entries.size(); ++i)
      if (entries[i].name == name) return static_cast<int>(i);
    throw ScenarioError(field, std::format("there is no {} called \"{}\"", what, name), std::format("the name of a {} in this scenario", what));
  };
  for (const json& a : cfg["abilities"]) {
    const std::string field = std::format("abilities[{}]", s.abilities.size());
    unique(s.abilities, a["name"], field + ".name");
    s.abilities.push_back({a["name"], a["damage"], a["crit_chance"], a["crit_mult"], a["buff_chance"],
                           ticks(a["cooldown_s"], field + ".cooldown_s"), ticks(a["cast_s"], field + ".cast_s"),
                           a.contains("buff") ? find(s.buffs, a["buff"], field + ".buff", "buff") : -1,
                           a.contains("needs_buff") ? find(s.buffs, a["needs_buff"], field + ".needs_buff", "buff") : -1,
                           a["skip_while_buffed"]});
    if (s.abilities.back().skip_while_buffed && s.abilities.back().buff < 0)
      throw ScenarioError(field + ".skip_while_buffed", "is true, but the ability has no buff", "a buff, or false");
  }
  if (cfg.contains("rotation"))
    for (const json& name : cfg["rotation"])
      s.rotation.push_back(static_cast<std::size_t>(find(s.abilities, name, std::format("rotation[{}]", s.rotation.size()), "ability")));
  return s;
}

// Results of one run, stored next to each other: idle ticks, then uses and damage per ability, then uptime per buff.
struct Layout {
  std::size_t abilities, buffs;
  std::size_t size() const { return 1 + 2 * abilities + buffs; }
  std::size_t uses(std::size_t a) const { return 1 + a; }
  std::size_t damage(std::size_t a) const { return 1 + abilities + a; }
  std::size_t uptime(std::size_t b) const { return 1 + 2 * abilities + b; }
};

class Player {
 public:
  explicit Player(const Setup& setup) : s_(setup), layout_{setup.abilities.size(), setup.buffs.size()} {
    if (s_.damage.empty()) return;
    lua_.emplace();
    damage_ = lua_->compile("formulas.damage", kDamageInputs, s_.damage);
  }

  void play(std::uint64_t seed, std::int64_t run, double* out, std::ostream* log = nullptr) {
    Rng rng(seed, static_cast<std::uint64_t>(run));
    if (lua_) lua_->use(rng);
    std::fill_n(out, layout_.size(), 0.0);
    ready_.assign(s_.abilities.size(), 0);
    active_.assign(s_.buffs.size(), {});
    std::size_t step = 0;
    Tick now = 0;
    while (now < s_.end) {
      const std::size_t a = choose(now, step);
      if (a == kNone) {
        const Tick next = std::min(next_change(now), s_.end);
        out[0] += static_cast<double>(next - now);
        now = next;
        continue;
      }
      ++step;
      const Ability& ability = s_.abilities[a];
      double speed = 1;
      for (std::size_t b = 0; b < active_.size(); ++b)
        if (now < active_[b].until) speed *= stacked(s_.buffs[b].speed_mult, b);
      auto faster = [&](Tick t) { return speed == 1 ? t : static_cast<Tick>(std::ceil(static_cast<double>(t) / speed - 1e-6)); };
      const Tick lands = now + faster(ability.cast);
      ready_[a] = now + ability.cooldown;
      out[layout_.uses(a)] += 1;
      if (lands <= s_.end) hit(a, lands, rng, out, log, now);
      now = std::max({lands, now + faster(s_.global_cooldown), now + 1});  // at most one action per tick
    }
    for (std::size_t b = 0; b < active_.size(); ++b) close(b, out);
  }

 private:
  static constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
  struct Active {
    Tick from = 0, until = 0;
    std::int64_t stacks = 0;
  };

  bool usable(std::size_t a, Tick now) const {
    const Ability& ability = s_.abilities[a];
    return ready_[a] <= now && (ability.needs_buff < 0 || now < active_[static_cast<std::size_t>(ability.needs_buff)].until) &&
           !(ability.skip_while_buffed && now < active_[static_cast<std::size_t>(ability.buff)].until);
  }

  std::size_t choose(Tick now, std::size_t step) const {
    if (!s_.rotation.empty()) {
      const std::size_t a = s_.rotation[step % s_.rotation.size()];
      return usable(a, now) ? a : kNone;
    }
    for (std::size_t a = 0; a < s_.abilities.size(); ++a)
      if (usable(a, now)) return a;
    return kNone;
  }

  // The next moment a cooldown or buff ends: before that, nothing can become usable.
  Tick next_change(Tick now) const {
    Tick next = std::numeric_limits<Tick>::max();
    for (const Tick t : ready_)
      if (t > now) next = std::min(next, t);
    for (const Active& b : active_)
      if (b.until > now) next = std::min(next, b.until);
    return next;
  }

  double stacked(double mult, std::size_t b) const { return 1 + (mult - 1) * static_cast<double>(active_[b].stacks); }

  void hit(std::size_t a, Tick at, Rng& rng, double* out, std::ostream* log, Tick started) {
    const Ability& ability = s_.abilities[a];
    double mult = 1, crit_chance = ability.crit_chance;
    for (std::size_t b = 0; b < active_.size(); ++b)
      if (at < active_[b].until) {
        mult *= stacked(s_.buffs[b].damage_mult, b);
        crit_chance += s_.buffs[b].crit_chance_bonus * static_cast<double>(active_[b].stacks);
      }
    const bool crit = rng.chance(crit_chance);
    double damage = ability.damage * mult * (crit ? ability.crit_mult : 1);
    const double seconds = static_cast<double>(at) / s_.rate;
    if (damage_) damage = lua_->number(damage_, damage, seconds, crit, static_cast<double>(a + 1));
    out[layout_.damage(a)] += damage;
    if (log)
      *log << json{{"start_s", tidy(static_cast<double>(started) / s_.rate)}, {"hit_s", tidy(seconds)}, {"ability", ability.name},
                   {"damage", tidy(damage)}, {"crit", crit}}.dump()
           << "\n";
    if (ability.buff < 0 || !rng.chance(ability.buff_chance)) return;
    const auto b = static_cast<std::size_t>(ability.buff);
    Active& buff = active_[b];
    if (at >= buff.until) {
      close(b, out);
      buff = {at, at, 0};
    }
    buff.stacks = std::min(buff.stacks + 1, s_.buffs[b].max_stacks);
    buff.until = at + s_.buffs[b].duration;
  }

  // Adds the last stretch of a buff to its uptime.
  void close(std::size_t b, double* out) const {
    out[layout_.uptime(b)] += static_cast<double>(std::min(active_[b].until, s_.end) - std::min(active_[b].from, s_.end));
  }

  const Setup& s_;
  Layout layout_;
  std::optional<Lua> lua_;
  Formula damage_;
  std::vector<Tick> ready_;
  std::vector<Active> active_;
};

json run(Job& job) {
  const Setup setup = read(job.cfg);
  job.warnings = setup.warnings;
  const Layout layout{setup.abilities.size(), setup.buffs.size()};
  const auto width = static_cast<std::int64_t>(layout.size());
  Records<double> data(job.runs * width);
  parallel_runs(job.runs, job.threads, [&] {
    return [&, player = std::make_unique<Player>(setup)](std::int64_t i) { player->play(job.seed, i, &data[i * width]); };
  });
  if (job.trace) {
    std::vector<double> unused(layout.size());
    Player(setup).play(job.seed, 0, unused.data(), job.trace);  // the whole timeline of run 0
  }

  const double runs = static_cast<double>(job.runs), end = static_cast<double>(setup.end);
  auto average = [&](std::size_t column) {
    double sum = 0;
    for (std::int64_t i = 0; i < job.runs; ++i) sum += data[i * width + static_cast<std::int64_t>(column)];
    return sum / runs;
  };
  std::vector<double> totals(static_cast<std::size_t>(job.runs)), dps(totals.size());
  for (std::size_t i = 0; i < totals.size(); ++i) {
    for (std::size_t a = 0; a < layout.abilities; ++a) totals[i] += data[static_cast<std::int64_t>(i) * width + static_cast<std::int64_t>(layout.damage(a))];
    dps[i] = totals[i] / (end / setup.rate);
    if (job.trace) *job.trace << json{{"run", i}, {"total_damage", tidy(totals[i])}, {"dps", tidy(dps[i])}}.dump() << "\n";
  }
  double total = 0;
  for (std::size_t a = 0; a < layout.abilities; ++a) total += average(layout.damage(a));

  json abilities = json::object(), buffs = json::object();
  for (std::size_t a = 0; a < layout.abilities; ++a) {
    const double uses = average(layout.uses(a)), damage = average(layout.damage(a));
    abilities[setup.abilities[a].name] = {{"uses", tidy(uses)}, {"damage", tidy(damage)}, {"damage_pct", tidy(total > 0 ? damage / total * 100 : 0)}};
    if (uses == 0) job.warnings.push_back("\"" + setup.abilities[a].name + "\" was never used");
  }
  for (std::size_t b = 0; b < layout.buffs; ++b) buffs[setup.buffs[b].name] = {{"uptime_pct", tidy(average(layout.uptime(b)) / end * 100)}};
  return {{"dps", summarize(std::move(dps))}, {"total_damage", summarize(std::move(totals))}, {"idle_pct", tidy(average(0) / end * 100)},
          {"abilities", abilities}, {"buffs", buffs}};
}

}  // namespace

Module timing_module() {
  Module m;
  m.name = "timing";
  m.summary = "Cooldowns, buffs and attack rotations at a fixed tick rate. DPS, uses per ability, buff uptime, idle time.";
  m.rules = {
      "Everything happens in whole ticks: cooldowns, casts and buffs are rounded up to the next tick. At most one ability per tick.",
      "Without a rotation, the first usable ability in the list is used. A rotation repeats in its fixed order and waits when the next one is not ready.",
      "A cooldown starts when the cast starts. Damage lands at the end of the cast, using the buffs active at that moment, then applies its own buff.",
      "Using a buff again restarts its duration and adds a stack. Stacks add up: 3 stacks of 1.1 give 1.3. Different buffs multiply.",
      "raw damage = damage * buffs * crit. A hit that lands exactly at the end still counts.",
  };
  m.fields = {
      integer("tick_rate", "Game updates per second.").range(1, 100000).def(60),
      number("duration_s", "Length of the fight.").range(0.001, 1e7).def(60),
      number("global_cooldown_s", "Shortest time between any two abilities.").range(0, 1e5).def(0),
      list("rotation", "Ability names in a fixed order. Leave out to use the first ready ability.", text("", "")).range(1, 1000).optional(),
      list("abilities", "", table("", "", {
          text("name", ""),
          number("damage", "").range(0, 1e12).def(0),
          number("cooldown_s", "").range(0, 1e6).def(0),
          number("cast_s", "0 = instant.").range(0, 1e5).def(0),
          number("crit_chance", "").range(0, 1).def(0),
          number("crit_mult", "").range(0, 1e6).def(2),
          text("buff", "Name of the buff that a hit applies to the player.").optional(),
          number("buff_chance", "Chance that a hit applies the buff.").range(0, 1).def(1),
          text("needs_buff", "Only usable while this buff is active.").optional(),
          boolean("skip_while_buffed", "Do not use while its own buff is active.").def(false),
      })).range(1, 200),
      list("buffs", "", table("", "", {
          text("name", ""),
          number("duration_s", "").range(0.0001, 1e6),
          number("damage_mult", "").range(0, 1e6).def(1),
          number("crit_chance_bonus", "0.1 = 10% more crits.").range(-1, 1).def(0),
          number("speed_mult", "2 = casts and the global cooldown take half as long.").range(0.01, 1000).def(1),
          integer("max_stacks", "").range(1, 1e6).def(1),
      })).range(0, 200).def(json::array()),
      table("formulas", "Lua function bodies, optional.", {
          text("damage", std::string("Inputs: ") + kDamageInputs + ". raw already includes buffs and crit; ability is its position in the list, from 1.").optional(),
      }).def(json::object()),
  };
  m.headline = {"/dps/mean", "/total_damage/mean", "/idle_pct"};
  m.default_runs = 1000;
  m.check = [](const json& cfg) { const Setup setup = read(cfg); Player{setup}; };
  m.run = run;
  return m;
}

}  // namespace simrun
