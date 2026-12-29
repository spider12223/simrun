#include "helpers.hpp"

TEST_SUITE_BEGIN("timing");

static json timing(const std::string& body, simrun::Options options = {}) {
  return results("module = 'timing'\nruns = 1\n" + body, options);
}

TEST_CASE("an instant ability is used every time its cooldown ends") {
  // Uses at 0, 1, ... 9 s = 10 uses in 10 s. Each keeps the player busy for 1 of 60 ticks.
  json r = timing("duration_s = 10\nabilities = [{name = 'hit', damage = 10, cooldown_s = 1}]");
  CHECK(r["total_damage"]["mean"] == 100);
  CHECK(r["dps"]["mean"] == 10);
  CHECK(r["abilities"]["hit"]["uses"] == 10);
  CHECK(r["idle_pct"].get<double>() == doctest::Approx(98.3333).epsilon(1e-4));
}

TEST_CASE("cast time delays the hit and blocks the next cast") {
  json r = timing("duration_s = 10\nabilities = [{name = 'bolt', damage = 10, cast_s = 1}]");  // lands at 1..10 s
  CHECK(r["total_damage"]["mean"] == 100);
  CHECK(r["idle_pct"] == 0);
  // 9.5 s: the tenth cast does not finish.
  CHECK(timing("duration_s = 9.5\nabilities = [{name = 'bolt', damage = 10, cast_s = 1}]")["total_damage"]["mean"] == 90);
}

TEST_CASE("times are rounded up to whole ticks, and a big change gives a warning") {
  const std::string body = "module = 'timing'\nruns = 1\nduration_s = 1\nabilities = [{name = 'fast', damage = 1, cast_s = 0.02}]\n";
  auto at60 = run(body);  // 1.2 ticks -> 2 ticks: 30 hits a second, not 50
  CHECK(at60.body["results"]["total_damage"]["mean"] == 30);
  CHECK(has(at60.body["warnings"].dump(), "0.0333"));
}

TEST_CASE("the tick rate decides how fast an ability can really be") {
  json r = timing("tick_rate = 50\nduration_s = 1\nabilities = [{name = 'fast', damage = 1, cast_s = 0.02}]");
  CHECK(r["total_damage"]["mean"] == 50);
}

TEST_CASE("0.1 s is exactly 6 ticks at 60 per second, not 7") {
  CHECK(timing("duration_s = 1\nabilities = [{name = 'a', damage = 1, cast_s = 0.1}]")["total_damage"]["mean"] == 10);
}

TEST_CASE("without a rotation the first ready ability in the list is used") {
  // nuke at 0 and 4 s, filler at 1,2,3,5,6,7 s.
  json r = timing("duration_s = 8\nabilities = [{name = 'nuke', damage = 100, cast_s = 1, cooldown_s = 4}, {name = 'filler', damage = 10, cast_s = 1}]");
  CHECK(r["total_damage"]["mean"] == 260);
  CHECK(r["abilities"]["nuke"]["uses"] == 2);
  CHECK(r["abilities"]["nuke"]["damage_pct"].get<double>() == doctest::Approx(76.9231).epsilon(1e-4));
}

TEST_CASE("a fixed rotation waits for its next ability") {
  // a (1 s cast) at 0, b at 1 (cooldown 5), a at 2, b must wait until 6, a at 7, 8 s = end.
  json r = timing("duration_s = 8\nrotation = ['a', 'b']\nabilities = [{name = 'a', damage = 1, cast_s = 1}, {name = 'b', damage = 100, cast_s = 1, cooldown_s = 5}]");
  CHECK(r["total_damage"]["mean"] == 203);
  CHECK(r["idle_pct"] == 37.5);
}

TEST_CASE("the global cooldown spaces out instant abilities") {
  CHECK(timing("duration_s = 6\nglobal_cooldown_s = 1.5\nabilities = [{name = 'a', damage = 1}]")["total_damage"]["mean"] == 4);
}

static const char* const kRage =
    "duration_s = 10\nabilities = [{name = 'shout', cooldown_s = 10, buff = 'rage'}, {name = 'hit', damage = 10, cast_s = 1}]\n";

TEST_CASE("a buff multiplies damage while it lasts") {
  // shout takes tick 0. Hits land at ticks 61, 121, ... 541. Rage covers ticks 0-299: 4 doubled hits, 5 normal.
  json r = timing(std::string(kRage) + "buffs = [{name = 'rage', duration_s = 5, damage_mult = 2}]");
  CHECK(r["total_damage"]["mean"] == 130);
  CHECK(r["buffs"]["rage"]["uptime_pct"] == 50);
}

TEST_CASE("a speed buff shortens casts") {
  // Twice as fast for 5 s: hits land every 30 ticks: 31, 61, ... 301 (10 hits, the last cast started at 271),
  // then every 60: 361, 421, 481, 541, 601 (too late) = 14 hits.
  json r = timing(std::string(kRage) + "buffs = [{name = 'rage', duration_s = 5, speed_mult = 2}]");
  CHECK(r["abilities"]["hit"]["uses"] == 15);  // the last one started but did not land
  CHECK(r["total_damage"]["mean"] == 140);
}

TEST_CASE("stacks add up and stop at max_stacks") {
  // Each hit adds a stack (+10% each, at most 3) after its own damage: 10, 11, 12, 13, 13.
  json r = timing("duration_s = 5\nabilities = [{name = 'hit', damage = 10, cast_s = 1, buff = 'fury'}]\n"
                  "buffs = [{name = 'fury', duration_s = 30, damage_mult = 1.1, max_stacks = 3}]");
  CHECK(r["total_damage"]["mean"] == 59);
}

TEST_CASE("buff conditions: needs_buff and skip_while_buffed") {
  // shout has no cooldown but is skipped while rage lasts, so it is cast at 0 s and 3 s. finisher only during rage.
  json r = timing("duration_s = 6\nabilities = [{name = 'shout', cast_s = 1, buff = 'rage', skip_while_buffed = true},"
                  "{name = 'finisher', damage = 5, cast_s = 1, needs_buff = 'rage'}]\nbuffs = [{name = 'rage', duration_s = 2}]");
  CHECK(r["abilities"]["shout"]["uses"] == 2);
  CHECK(r["abilities"]["finisher"]["uses"] == 4);
  // Never usable: idle all the time instead of hanging.
  json idle = timing("duration_s = 6\nabilities = [{name = 'x', damage = 5, needs_buff = 'rage'}]\nbuffs = [{name = 'rage', duration_s = 2}]");
  CHECK(idle["idle_pct"] == 100);
}

static const char* const kRandom =
    "module = 'timing'\nruns = 5000\nseed = 3\nduration_s = 60\n"
    "abilities = [{name = 'a', damage = 10, cast_s = 0.5, crit_chance = 0.2, crit_mult = 3, buff = 'proc', buff_chance = 0.1}]\n"
    "buffs = [{name = 'proc', duration_s = 4, crit_chance_bonus = 0.3}]\n";

TEST_CASE("crits and procs: right average, same results with any thread count") {
  simrun::Options one, many;
  one.threads = 1;
  many.threads = 11;
  json r = results(kRandom, one);
  CHECK(r == results(kRandom, many));
  json plain = results("module = 'timing'\nruns = 5000\nabilities = [{name = 'a', damage = 10, cast_s = 0.5, crit_chance = 0.2, crit_mult = 3}]");
  CHECK(plain["dps"]["mean"].get<double>() == doctest::Approx(28).epsilon(0.01));  // 2 hits/s x 10 x (0.8 + 0.2 x 3)
}

TEST_CASE("a Lua formula can change the damage") {
  json r = timing("duration_s = 4\nabilities = [{name = 'a', damage = 10, cast_s = 1}, {name = 'b'}]\n[formulas]\ndamage = 'return ability == 1 and raw + time or 0'");
  CHECK(r["total_damage"]["mean"] == 50);  // 11 + 12 + 13 + 14
}

TEST_CASE("wrong timing scenarios get clear errors") {
  CHECK(first_error("module = 'timing'\nabilities = [{name = 'a', buff = 'x'}]")["field"] == "abilities[0].buff");
  CHECK(first_error("module = 'timing'\nabilities = [{name = 'a', needs_buff = 'x'}]")["field"] == "abilities[0].needs_buff");
  CHECK(first_error("module = 'timing'\nabilities = [{name = 'a'}, {name = 'a'}]")["field"] == "abilities[1].name");
  CHECK(first_error("module = 'timing'\nrotation = ['a', 'c']\nabilities = [{name = 'a'}]")["field"] == "rotation[1]");
  CHECK(first_error("module = 'timing'\nabilities = [{name = 'a', skip_while_buffed = true}]")["field"] == "abilities[0].skip_while_buffed");
}

TEST_SUITE_END();
