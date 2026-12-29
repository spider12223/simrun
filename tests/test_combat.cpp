#include "helpers.hpp"

TEST_SUITE_BEGIN("combat");

static std::string fight(const std::string& player, const std::string& boss, const std::string& more = "") {
  return "module = 'combat'\nruns = 1\n" + more + "\n[player]\n" + player + "\n[boss]\n" + boss + "\n";
}

TEST_CASE("a fight without randomness: damage, time and HP by hand") {
  // Player hits for 10 at 1, 2, 3 s: 30 HP boss dies at 3 s. Boss hits once, at 2 s, for 5.
  json r = results(fight("hp = 100\nattack = {damage = 10, interval_s = 1}", "hp = 30\nattack = {damage = 5, interval_s = 2}"));
  CHECK(r["win_rate"] == 1);
  CHECK(r["time_to_kill_s"]["mean"] == 3);
  CHECK(r["player_dps"]["mean"] == 10);
  CHECK(r["boss_dps"]["mean"].get<double>() == doctest::Approx(5 / 3.0).epsilon(1e-5));
  CHECK(r["hp_left_on_win"]["mean"] == 95);
}

TEST_CASE("phases change exactly at their HP limit") {
  // Hits of 10 against 100 HP. The boss is at 50% right after the player's hit at 5 s (player acts first
  // when both act together), so the boss deals 10 at 1-4 s and 20 at 5-9 s = 140. It dies at 10 s.
  json r = results(fight("hp = 1000\nattack = {damage = 10, interval_s = 1}",
                         "hp = 100\nphases = [{until_hp_pct = 50, attack = {damage = 10, interval_s = 1}},"
                         "{until_hp_pct = 0, attack = {damage = 20, interval_s = 1}}]"));
  CHECK(r["time_to_kill_s"]["mean"] == 10);
  CHECK(r["hp_left_on_win"]["mean"] == 860);
}

TEST_CASE("a phase can have its own armor") {
  // 20 damage: phase 1 armor 0 -> 20, phase 2 armor 20 -> 10. 100 HP: 3 hits to 40, then 4 hits. 7 s.
  json r = results(fight("hp = 1000\nattack = {damage = 20, interval_s = 1}",
                         "hp = 100\nphases = [{until_hp_pct = 50, attack = {damage = 1, interval_s = 9}},"
                         "{until_hp_pct = 0, armor = 20, attack = {damage = 1, interval_s = 9}}]"));
  CHECK(r["time_to_kill_s"]["mean"] == 7);
}

TEST_CASE("crits multiply before armor, and armor removes half its value") {
  // 20 x 2 = 40, minus 10 armor x 0.5 = 35 per hit. 105 HP boss: 3 hits.
  json r = results(fight("hp = 100\nattack = {damage = 20, interval_s = 1, crit_chance = 1}",
                         "hp = 105\narmor = 10\nattack = {damage = 1, interval_s = 50}"));
  CHECK(r["time_to_kill_s"]["mean"] == 3);
  CHECK(r["player_dps"]["mean"] == 35);
}

TEST_CASE("a hit always does at least 1 damage") {
  json r = results(fight("hp = 100\nattack = {damage = 5, interval_s = 1}", "hp = 4\narmor = 1000\nattack = {damage = 1, interval_s = 50}"));
  CHECK(r["time_to_kill_s"]["mean"] == 4);
}

TEST_CASE("lifesteal heals a share of the damage, never above full HP") {
  // Boss hits for 30 at 1.5 s: 100 -> 70. Player hits for 20 at 1,2,3,4 s and heals 10 each: 80, 90, 100.
  json r = results(fight("hp = 100\nlifesteal = 0.5\nattack = {damage = 20, interval_s = 1}",
                         "hp = 100\nattack = {damage = 30, interval_s = 1.5}", "max_time_s = 2"));
  CHECK(r["timeouts"] == 1);
  json won = results(fight("hp = 100\nlifesteal = 0.5\nattack = {damage = 20, interval_s = 1}",
                           "hp = 80\nattack = {damage = 30, interval_s = 3.5}"));
  CHECK(won["hp_left_on_win"]["mean"] == 80);  // 100 at 3 s, hit to 70 at 3.5 s, +10 at 4 s
}

TEST_CASE("a lost fight reports how far the boss was") {
  // Boss kills 20 HP with hits of 10 at 1 s and 2 s. Player hit once at 1.5 s: 25 of 100 HP.
  json r = results(fight("hp = 20\nattack = {damage = 25, interval_s = 1.5}", "hp = 100\nattack = {damage = 10, interval_s = 1}"));
  CHECK(r["win_rate"] == 0);
  CHECK(r["losses"] == 1);
  CHECK(r["time_to_kill_s"].is_null());
  CHECK(r["time_to_death_s"]["mean"] == 2);
  CHECK(r["boss_hp_pct_left_on_loss"]["mean"] == 75);
}

TEST_CASE("a fight that nobody wins stops at max_time_s and warns") {
  auto reply = run(fight("hp = 100\nattack = {damage = 1, interval_s = 1}", "hp = 1000\nattack = {damage = 0, interval_s = 1, hit_chance = 0}", "max_time_s = 10"));
  CHECK(reply.body["results"]["timeouts"] == 1);
  CHECK(reply.body["results"]["player_dps"]["mean"] == 1);
  CHECK(has(reply.body["warnings"].dump(), "max_time_s"));
}

static const char* const kRandomFight =
    "module = 'combat'\nruns = 20000\nseed = 42\n[player]\nhp = 400\narmor = 20\nlifesteal = 0.02\n"
    "attack = {damage = 60, interval_s = 0.4, crit_chance = 0.15, hit_chance = 0.9}\n"
    "[boss]\nhp = 6000\narmor = 10\nphases = [{until_hp_pct = 50, attack = {damage = 45, interval_s = 3, hit_chance = 0.8}},"
    "{until_hp_pct = 0, attack = {damage = 70, interval_s = 3, hit_chance = 0.8}}]\n";

TEST_CASE("hit and crit chances give the expected average damage") {
  // Per swing: 0.9 x (0.85 x 55 + 0.15 x 115) = 57.6, every 0.4 s = 144 DPS (a little less at the end, no overkill).
  json r = results(kRandomFight);
  CHECK(r["player_dps"]["mean"].get<double>() == doctest::Approx(144).epsilon(0.01));
}

TEST_CASE("the same results with 1 thread and many threads, other results with another seed") {
  simrun::Options one, many, other;
  one.threads = 1;
  many.threads = 13;
  other.seed = 43;
  const std::string expected = run(kRandomFight, one).body.dump();
  CHECK(run(kRandomFight, many).body.dump() == expected);
  CHECK(run(kRandomFight, other).body["results"].dump() != run(kRandomFight, one).body["results"].dump());
}

TEST_CASE("the built-in damage rule equals the same rule written in Lua, also with many threads") {
  simrun::Options many;
  many.threads = 8;
  const std::string lua = std::string(kRandomFight) + "[formulas]\ndamage = 'return math.max(1, raw - armor * 0.5)'\nheal = 'return dealt * lifesteal'\n";
  CHECK(results(lua, many) == results(kRandomFight));
}

TEST_CASE("Lua formulas see time, HP and who attacks") {
  // Player damage doubles once the boss is at 50% or less: 100 HP = 5 hits of 10, then 3 of 20. 8 s.
  json r = results(fight("hp = 100\nattack = {damage = 10, interval_s = 1}", "hp = 100\nattack = {damage = 10, interval_s = 1.5}") +
                   "[formulas]\ndamage = 'if not is_player then return 0 end return target_hp_pct <= 50 and raw * 2 or raw'");
  CHECK(r["time_to_kill_s"]["mean"] == 8);
  CHECK(r["hp_left_on_win"]["mean"] == 100);
}

TEST_CASE("script problems stop the run with exit code 2 and name the formula") {
  const std::string base = fight("hp = 100\nattack = {damage = 10, interval_s = 1}", "hp = 100\nattack = {damage = 10, interval_s = 1}");
  auto loop = run(base + "[formulas]\ndamage = 'while true do end'");
  CHECK(loop.code == 2);
  CHECK(loop.body["errors"][0]["field"] == "formulas.damage");
  CHECK(run(base + "[formulas]\ndamage = 'local t = {} while true do t[#t+1] = {} end'").code == 2);
  auto typo = run(base + "[formulas]\ndamage = 'return raw -'");
  CHECK(typo.code == 1);
  CHECK(typo.body["errors"][0]["field"] == "formulas.damage");
}

TEST_CASE("wrong combat scenarios get clear errors") {
  const std::string player = "hp = 100\nattack = {damage = 10, interval_s = 1}";
  CHECK(first_error(fight(player, "hp = 10"))["field"] == "boss");
  CHECK(first_error(fight(player, "hp = 10\nphases = [{until_hp_pct = 50, attack = {damage = 1, interval_s = 1}}]"))["field"] == "boss.phases[0].until_hp_pct");
  CHECK(first_error(fight(player, "hp = 10\nphases = [{until_hp_pct = 50, attack = {damage = 1, interval_s = 1}},"
                                  "{until_hp_pct = 60, attack = {damage = 1, interval_s = 1}}, {until_hp_pct = 0, attack = {damage = 1, interval_s = 1}}]"))["field"] ==
        "boss.phases[1].until_hp_pct");
  CHECK(first_error(fight("hp = 100\nattack = {damage = 10, interval_s = 1, crit_chance = 15}", "hp = 10\nattack = {damage = 1, interval_s = 1}"))["field"] ==
        "player.attack.crit_chance");
}

TEST_SUITE_END();
