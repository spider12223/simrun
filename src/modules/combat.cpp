#include "core/lua.hpp"
#include "core/module.hpp"
#include "core/parallel.hpp"
#include "core/stats.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <optional>

namespace simrun {
namespace {

// Time is counted in whole microseconds, so 15 x 0.4 s is exactly 6 s and ties are exact.
using Micros = std::int64_t;
constexpr double kMicros = 1e6;

struct Attack {
  double damage, spread, hit_chance, crit_chance, crit_mult;
  Micros interval;
};
struct Phase {
  double until_hp;  // this phase lasts while the boss has more HP than this
  double armor;
  Attack attack;
};
struct Side {
  double hp, armor, armor_factor, lifesteal, heal_on_hit, regen;
};
enum class ArmorRule { subtract, percent, curve };
struct Setup {
  Side player, boss;
  Attack attack;
  std::vector<Phase> phases;
  Micros enrage_after;
  double enrage_mult, enrage_growth;
  ArmorRule rule;
  double armor_half, min_damage;
  bool crit_after_armor;
  Micros max_time;
  std::string damage, heal;  // Lua, empty = built-in rule

  double after_armor(double raw, double armor, double factor) const {
    double damage_left = 0;
    switch (rule) {
      case ArmorRule::subtract: damage_left = raw - armor * factor; break;
      case ArmorRule::percent: damage_left = raw * (1 - armor / 100); break;
      case ArmorRule::curve: damage_left = raw * (armor >= 0 ? armor_half / (armor_half + armor) : 2 - armor_half / (armor_half - armor)); break;
    }
    return std::max(min_damage, damage_left);
  }
};

const char* const kDamageInputs = "raw, armor, time, hp_pct, target_hp_pct, is_player";
const char* const kHealInputs = "dealt, lifesteal, hp, max_hp, is_player";

Attack read_attack(const json& a) {
  return {a["damage"], a["spread"], a["hit_chance"], a["crit_chance"], a["crit_mult"], std::llround(a["interval_s"].get<double>() * kMicros)};
}

Side read_side(const json& s) { return {s["hp"], s["armor"], s["armor_factor"], s["lifesteal"], s["heal_on_hit"], s["regen_per_s"]}; }

Setup read(const json& cfg) {
  const json &player = cfg["player"], &boss = cfg["boss"], &rules = cfg["rules"];
  const std::string rule = rules["armor"];
  Setup s{.player = read_side(player),
          .boss = read_side(boss),
          .attack = read_attack(player["attack"]),
          .phases = {},
          .enrage_after = std::numeric_limits<Micros>::max(),
          .enrage_mult = 1,
          .enrage_growth = 0,
          .rule = rule == "percent" ? ArmorRule::percent : rule == "curve" ? ArmorRule::curve : ArmorRule::subtract,
          .armor_half = rules["armor_half"],
          .min_damage = rules["min_damage"],
          .crit_after_armor = rules["crit_after_armor"],
          .max_time = std::llround(cfg["max_time_s"].get<double>() * kMicros),
          .damage = cfg["formulas"].value("damage", ""),
          .heal = cfg["formulas"].value("heal", "")};
  // A formula replaces these. Without this check they would silently do nothing, and the answer would be wrong.
  const auto unused = [](const std::string& field, bool changed, const char* formula) {
    if (changed) throw ScenarioError(field, std::format("has no effect, because {} replaces it", formula), std::format("remove either {} or {}", field, formula));
  };
  for (const char* side : {"player", "boss"}) {
    unused(std::string(side) + ".armor_factor", !s.damage.empty() && cfg[side]["armor_factor"] != 0.5, "formulas.damage");
    unused(std::string(side) + ".heal_on_hit", !s.heal.empty() && cfg[side]["heal_on_hit"] != 0.0, "formulas.heal");
  }
  unused("rules.armor", !s.damage.empty() && s.rule != ArmorRule::subtract, "formulas.damage");
  unused("rules.armor_half", !s.damage.empty() && s.armor_half != 100, "formulas.damage");
  unused("rules.min_damage", !s.damage.empty() && s.min_damage != 1, "formulas.damage");
  if (boss.contains("enrage")) {
    const json& enrage = boss["enrage"];
    s.enrage_after = std::llround(enrage["after_s"].get<double>() * kMicros);
    s.enrage_mult = enrage["damage_mult"];
    s.enrage_growth = enrage["growth_per_min"];
  }
  if (boss.contains("attack") == boss.contains("phases"))
    throw ScenarioError("boss", boss.contains("attack") ? "has both attack and phases" : "has no attack", "either attack or phases");
  if (boss.contains("attack")) {
    s.phases.push_back({0, boss["armor"], read_attack(boss["attack"])});
    return s;
  }
  double last = 100;
  for (const json& phase : boss["phases"]) {
    const std::string field = std::format("boss.phases[{}].until_hp_pct", s.phases.size());
    const double until = phase["until_hp_pct"];
    if (until >= last) throw ScenarioError(field, std::format("{} is not lower than the phase before", tidy(until)), std::format("less than {}", tidy(last)));
    if (s.phases.size() + 1 == boss["phases"].size() && until != 0)
      throw ScenarioError(field, std::format("{} leaves the boss without a last phase", tidy(until)), "0 in the last phase");
    last = until;
    s.phases.push_back({s.boss.hp * until / 100, phase.value("armor", boss["armor"].get<double>()), read_attack(phase["attack"])});
  }
  return s;
}

struct Outcome {
  Micros time;
  double dealt, taken, hp, boss_hp;
  bool won() const { return boss_hp <= 0; }
  bool lost() const { return hp <= 0; }
};

// One per thread.
class Fighter {
 public:
  explicit Fighter(const Setup& setup) : s_(setup) {
    if (s_.damage.empty() && s_.heal.empty()) return;
    lua_.emplace();
    if (!s_.damage.empty()) damage_ = lua_->compile("formulas.damage", kDamageInputs, s_.damage);
    if (!s_.heal.empty()) heal_ = lua_->compile("formulas.heal", kHealInputs, s_.heal);
  }

  Outcome fight(std::uint64_t seed, std::int64_t run, std::ostream* log = nullptr) {
    Rng rng(seed, static_cast<std::uint64_t>(run));
    if (lua_) lua_->use(rng);
    Outcome o{0, 0, 0, s_.player.hp, s_.boss.hp};
    const bool regen = s_.player.regen > 0 || s_.boss.regen > 0;
    std::size_t phase = 0;
    Micros player_next = s_.attack.interval, boss_next = s_.phases[0].attack.interval;
    while (true) {
      const bool player = player_next <= boss_next;  // the player goes first when both act together
      const Micros now = player ? player_next : boss_next;
      if (now > s_.max_time) {
        o.time = s_.max_time;
        return o;
      }
      if (regen) {
        const double passed = static_cast<double>(now - o.time) / kMicros;
        o.hp = std::min(o.hp + s_.player.regen * passed, s_.player.hp);
        o.boss_hp = std::min(o.boss_hp + s_.boss.regen * passed, s_.boss.hp);
      }
      o.time = now;
      const Phase& p = s_.phases[phase];
      const Attack& a = player ? s_.attack : p.attack;
      (player ? player_next : boss_next) = now + a.interval;

      double dealt = 0;
      bool crit = false;
      const bool hit = rng.chance(a.hit_chance);
      if (hit) {
        const Side &mine = player ? s_.player : s_.boss, &theirs = player ? s_.boss : s_.player;
        double raw = a.damage;
        if (a.spread > 0) raw *= 1 - a.spread + 2 * a.spread * rng.uniform();
        crit = rng.chance(a.crit_chance);
        if (crit && !s_.crit_after_armor) raw *= a.crit_mult;
        if (!player && now > s_.enrage_after)
          raw *= s_.enrage_mult + s_.enrage_growth * (static_cast<double>(now - s_.enrage_after) / kMicros) / 60;
        double& target = player ? o.boss_hp : o.hp;
        double& own = player ? o.hp : o.boss_hp;
        const double armor = player ? p.armor : s_.player.armor;
        double damage = damage_ ? lua_->number(damage_, raw, armor, static_cast<double>(now) / kMicros, own / mine.hp * 100, target / theirs.hp * 100, player)
                                : s_.after_armor(raw, armor, theirs.armor_factor);
        if (crit && s_.crit_after_armor) damage *= a.crit_mult;
        dealt = std::clamp(damage, 0.0, target);
        target -= dealt;
        const double healed = heal_ ? lua_->number(heal_, dealt, mine.lifesteal, own, mine.hp, player) : dealt * mine.lifesteal + mine.heal_on_hit;
        own = std::min(own + std::max(healed, 0.0), mine.hp);
        (player ? o.dealt : o.taken) += dealt;
        if (player)
          while (phase + 1 < s_.phases.size() && o.boss_hp <= s_.phases[phase].until_hp) ++phase;
      }
      if (log)
        *log << json{{"t", static_cast<double>(now) / kMicros}, {"by", player ? "player" : "boss"}, {"hit", hit}, {"crit", crit},
                     {"damage", tidy(dealt)}, {"player_hp", tidy(o.hp)}, {"boss_hp", tidy(o.boss_hp)}, {"phase", phase + 1}}.dump()
             << "\n";
      if (o.won() || o.lost()) return o;
    }
  }

 private:
  const Setup& s_;
  std::optional<Lua> lua_;
  Formula damage_, heal_;
};

json run(Job& job) {
  const Setup setup = read(job.cfg);
  Records<Outcome> records(job.runs);
  parallel_runs(job.runs, job.threads, [&] {
    return [&, fighter = std::make_unique<Fighter>(setup)](std::int64_t i) {
      records[i] = fighter->fight(job.seed, i);
    };
  });
  const std::span<const Outcome> fights = records.all();

  if (job.trace) {
    Fighter(setup).fight(job.seed, 0, job.trace);  // run 0 blow by blow, then every run in one line
    for (std::size_t i = 0; i < fights.size(); ++i) {
      const Outcome& o = fights[i];
      *job.trace << json{{"run", i}, {"result", o.won() ? "win" : o.lost() ? "loss" : "timeout"}, {"time_s", static_cast<double>(o.time) / kMicros},
                         {"dealt", tidy(o.dealt)}, {"taken", tidy(o.taken)}, {"player_hp", tidy(o.hp)}, {"boss_hp", tidy(o.boss_hp)}}.dump()
                 << "\n";
    }
  }

  auto won = [](const Outcome& o) { return o.won(); };
  auto lost = [](const Outcome& o) { return o.lost(); };
  auto all = [](const Outcome&) { return true; };
  auto seconds = [](const Outcome& o) { return static_cast<double>(o.time) / kMicros; };
  const std::int64_t wins = std::count_if(fights.begin(), fights.end(), won);
  const std::int64_t losses = std::count_if(fights.begin(), fights.end(), lost);
  const std::int64_t timeouts = job.runs - wins - losses;
  if (timeouts > 0) job.warnings.push_back(std::format("{} of {} fights had no winner after max_time_s", timeouts, job.runs));
  if (job.runs < 1000 && wins > 0 && losses > 0) job.warnings.push_back("fewer than 1000 runs: the win rate is only a rough estimate");
  json out{
      {"win_rate", tidy(static_cast<double>(wins) / static_cast<double>(job.runs))},
      {"win_rate_95pct_range", rate_range(wins, job.runs)},
      {"wins", wins},
      {"losses", losses},
      {"timeouts", timeouts},
  };
  out.update(parallel_fields(job.threads, {
      {"time_to_kill_s", [&] { return summarize_where(fights, won, seconds); }},
      {"time_to_death_s", [&] { return summarize_where(fights, lost, seconds); }},
      {"player_dps", [&] { return summarize_where(fights, all, [&](const Outcome& o) { return o.dealt / seconds(o); }); }},
      {"boss_dps", [&] { return summarize_where(fights, all, [&](const Outcome& o) { return o.taken / seconds(o); }); }},
      {"hp_left_on_win", [&] { return summarize_where(fights, won, [](const Outcome& o) { return o.hp; }); }},
      {"boss_hp_pct_left_on_loss", [&] { return summarize_where(fights, lost, [&](const Outcome& o) { return o.boss_hp / setup.boss.hp * 100; }); }},
  }));
  return out;
}

}  // namespace

Module combat_module() {
  const auto attack = [](const std::string& help) {
    return table("attack", help, {
        number("damage", "Before armor and crit.").range(0, 1e12),
        number("spread", "Random damage up and down: 0.15 means 85% to 115%, evenly. For 60 to 90 damage: damage = 75, spread = 0.2.").range(0, 1).def(0),
        number("interval_s", "Seconds between attacks.").range(0.001, 1e6),
        number("hit_chance", "").range(0, 1).def(1),
        number("crit_chance", "").range(0, 1).def(0),
        number("crit_mult", "Damage multiplier of a crit.").range(0, 1e6).def(2),
    });
  };
  const Field armor = number("armor", "What a point does: see rules.armor. Negative armor means more damage.").range(-1e9, 1e9);
  const Field armor_factor = number("armor_factor", "Damage that each point of this side's armor removes, with rules.armor = \"subtract\".").range(0, 1e6).def(0.5);
  const Field heal_on_hit = number("heal_on_hit", "HP gained with every hit that lands.").range(0, 1e12).def(0);
  const Field regen = number("regen_per_s", "HP gained per second.").range(0, 1e12).def(0);
  const Field lifesteal = number("lifesteal", "Share of dealt damage that heals the attacker (0.02 = 2%).").range(0, 100).def(0);

  Module m;
  m.name = "combat";
  m.summary = "Player against a boss with phases, armor, crits, hit chance, attack speed and lifesteal, regeneration and enrage. Win rate, time to kill, DPS, HP left.";
  m.rules = {
      "Each side attacks every interval_s, the first time after one full interval. If both attack at the same moment, the player goes first.",
      "Order of a hit: damage, spread, crit, enrage, armor, min_damage. With rules.crit_after_armor the crit multiplies last.",
      "rules.armor = \"subtract\": raw - armor * armor_factor (0.5 unless changed), as in Terraria. \"percent\": raw * (1 - armor / 100). \"curve\": raw * armor_half / (armor_half + armor), so armor_half points halve the damage, as in League of Legends with 100.",
      "formulas.damage replaces the armor rule and min_damage for both sides. Use the built-in rules where they fit: they are several times faster than a formula.",
      "A phase lasts while the boss has more than until_hp_pct of its HP. An attack uses the phase active when it lands.",
      "Damage above the target's remaining HP is not counted in DPS or lifesteal. Healing never goes above full HP, and healing never brings an earlier phase back.",
  };
  m.fields = {
      number("max_time_s", "A fight without a winner stops here.").range(0.001, 1e9).def(600),
      table("player", "", {number("hp", "").range(0.001, 1e15), armor.def(0), armor_factor, lifesteal, heal_on_hit, regen, attack("")}),
      table("boss", "Needs either attack or phases.", {
          number("hp", "").range(0.001, 1e15), armor.def(0), armor_factor, lifesteal, heal_on_hit, regen, attack("For a boss without phases.").optional(),
          table("enrage", "The boss's damage goes up late in the fight.", {
              number("after_s", "").range(0, 1e9), number("damage_mult", "From then on.").range(0, 1e6).def(1),
              number("growth_per_min", "Added to damage_mult every minute, little by little.").range(0, 1e6).def(0)}).optional(),
          list("phases", "In order, from full HP down.", table("", "", {
              number("until_hp_pct", "The phase ends when the boss falls to this % of its HP. 0 in the last phase.").range(0, 99.999),
              Field(armor).optional(), attack("")})).range(1, 100).optional(),
      }),
      table("rules", "How armor and crits work in this game.", {
          text("armor", "").choices({"subtract", "percent", "curve"}).def("subtract"),
          number("armor_half", "For \"curve\": the armor that halves damage.").range(1e-6, 1e12).def(100),
          number("min_damage", "A hit that lands never does less.").range(0, 1e12).def(1),
          boolean("crit_after_armor", "true: armor first, then the crit.").def(false),
      }).def(json::object()),
      table("formulas", "Lua function bodies, all optional. They must return a number and may call random(), tries(), successes() and normal() (see simrun schema custom).", {
          text("damage", std::string("Inputs: ") + kDamageInputs + ". raw is the damage before armor, with spread, crit and enrage; hp_pct is the attacker's.").optional(),
          text("heal", std::string("Inputs: ") + kHealInputs + ". Replaces lifesteal and heal_on_hit.").optional(),
      }).def(json::object()),
  };
  m.headline = {"/win_rate", "/time_to_kill_s/mean", "/player_dps/mean", "/hp_left_on_win/mean"};
  m.default_runs = 10000;
  m.check = [](const json& cfg) { const Setup setup = read(cfg); Fighter{setup}; };
  m.run = run;
  return m;
}

}  // namespace simrun
