#include "core/lua.hpp"
#include "core/module.hpp"
#include "core/parallel.hpp"
#include "core/stats.hpp"

#include <format>
#include <optional>

namespace simrun {
namespace {

// Time is counted in whole microseconds, so 15 x 0.4 s is exactly 6 s and ties are exact.
using Micros = std::int64_t;
constexpr double kMicros = 1e6;

struct Attack {
  double damage, hit_chance, crit_chance, crit_mult;
  Micros interval;
};
struct Phase {
  double until_hp;  // this phase lasts while the boss has more HP than this
  double armor;
  Attack attack;
};
struct Setup {
  double hp, armor, lifesteal;
  Attack attack;
  double boss_hp, boss_lifesteal;
  std::vector<Phase> phases;
  Micros max_time;
  std::string damage, heal;  // Lua, empty = built-in rule
};

const char* const kDamageInputs = "raw, armor, time, hp_pct, target_hp_pct, is_player";
const char* const kHealInputs = "dealt, lifesteal, hp, max_hp, is_player";

Attack read_attack(const json& a) {
  return {a["damage"], a["hit_chance"], a["crit_chance"], a["crit_mult"], std::llround(a["interval_s"].get<double>() * kMicros)};
}

Setup read(const json& cfg) {
  const json &player = cfg["player"], &boss = cfg["boss"];
  Setup s{player["hp"], player["armor"], player["lifesteal"], read_attack(player["attack"]), boss["hp"], boss["lifesteal"], {},
          std::llround(cfg["max_time_s"].get<double>() * kMicros), cfg["formulas"].value("damage", ""), cfg["formulas"].value("heal", "")};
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
    s.phases.push_back({s.boss_hp * until / 100, phase.value("armor", boss["armor"].get<double>()), read_attack(phase["attack"])});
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
    Outcome o{0, 0, 0, s_.hp, s_.boss_hp};
    std::size_t phase = 0;
    Micros player_next = s_.attack.interval, boss_next = s_.phases[0].attack.interval;
    while (true) {
      const bool player = player_next <= boss_next;  // the player goes first when both act together
      const Micros now = player ? player_next : boss_next;
      if (now > s_.max_time) {
        o.time = s_.max_time;
        return o;
      }
      o.time = now;
      const Phase& p = s_.phases[phase];
      const Attack& a = player ? s_.attack : p.attack;
      (player ? player_next : boss_next) = now + a.interval;

      double dealt = 0;
      bool crit = false;
      const bool hit = rng.chance(a.hit_chance);
      if (hit) {
        crit = rng.chance(a.crit_chance);
        const double raw = crit ? a.damage * a.crit_mult : a.damage;
        double& target = player ? o.boss_hp : o.hp;
        double& own = player ? o.hp : o.boss_hp;
        const double own_max = player ? s_.hp : s_.boss_hp, target_max = player ? s_.boss_hp : s_.hp;
        const double armor = player ? p.armor : s_.armor;
        const double damage = damage_ ? lua_->number(damage_, raw, armor, static_cast<double>(now) / kMicros, own / own_max * 100, target / target_max * 100, player)
                                      : std::max(1.0, raw - armor * 0.5);
        dealt = std::clamp(damage, 0.0, target);
        target -= dealt;
        const double lifesteal = player ? s_.lifesteal : s_.boss_lifesteal;
        const double healed = heal_ ? lua_->number(heal_, dealt, lifesteal, own, own_max, player) : dealt * lifesteal;
        own = std::min(own + std::max(healed, 0.0), own_max);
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
      {"boss_hp_pct_left_on_loss", [&] { return summarize_where(fights, lost, [&](const Outcome& o) { return o.boss_hp / setup.boss_hp * 100; }); }},
  }));
  return out;
}

}  // namespace

Module combat_module() {
  const auto attack = [](const std::string& help) {
    return table("attack", help, {
        number("damage", "Before armor and crit.").range(0, 1e12),
        number("interval_s", "Seconds between attacks.").range(0.001, 1e6),
        number("hit_chance", "").range(0, 1).def(1),
        number("crit_chance", "").range(0, 1).def(0),
        number("crit_mult", "Damage multiplier of a crit.").range(0, 1e6).def(2),
    });
  };
  const Field armor = number("armor", "Each point removes 0.5 damage, unless formulas.damage says otherwise.").range(-1e9, 1e9);
  const Field lifesteal = number("lifesteal", "Share of dealt damage that heals the attacker (0.02 = 2%).").range(0, 100).def(0);

  Module m;
  m.name = "combat";
  m.summary = "Player against a boss with phases, armor, crits, hit chance, attack speed and lifesteal. Win rate, time to kill, DPS, HP left.";
  m.rules = {
      "Each side attacks every interval_s, the first time after one full interval. If both attack at the same moment, the player goes first.",
      "damage = max(1, raw - armor * 0.5), where raw already includes the crit. A formulas.damage replaces this rule for both sides.",
      "A phase lasts while the boss has more than until_hp_pct of its HP. An attack uses the phase active when it lands.",
      "Damage above the target's remaining HP is not counted in DPS or lifesteal. Healing never goes above full HP.",
  };
  m.fields = {
      number("max_time_s", "A fight without a winner stops here.").range(0.001, 1e9).def(600),
      table("player", "", {number("hp", "").range(0.001, 1e15), armor.def(0), lifesteal, attack("")}),
      table("boss", "Needs either attack or phases.", {
          number("hp", "").range(0.001, 1e15), armor.def(0), lifesteal, attack("For a boss without phases.").optional(),
          list("phases", "In order, from full HP down.", table("", "", {
              number("until_hp_pct", "The phase ends when the boss falls to this % of its HP. 0 in the last phase.").range(0, 99.999),
              Field(armor).optional(), attack("")})).range(1, 100).optional(),
      }),
      table("formulas", "Lua function bodies, all optional. They must return a number and may call random().", {
          text("damage", std::string("Inputs: ") + kDamageInputs + ". raw already includes the crit; hp_pct is the attacker's.").optional(),
          text("heal", std::string("Inputs: ") + kHealInputs + ". Replaces dealt * lifesteal.").optional(),
      }).def(json::object()),
  };
  m.headline = {"/win_rate", "/time_to_kill_s/mean", "/player_dps/mean", "/hp_left_on_win/mean"};
  m.default_runs = 10000;
  m.check = [](const json& cfg) { const Setup setup = read(cfg); Fighter{setup}; };
  m.run = run;
  return m;
}

}  // namespace simrun
