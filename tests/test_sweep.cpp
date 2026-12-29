#include "helpers.hpp"
#include "core/module.hpp"

TEST_SUITE_BEGIN("sweep");

static const char* const kFight = "module = 'combat'\nruns = 1\n[player]\nhp = 100\nattack = {damage = 10, interval_s = 1}\n"
                                  "[boss]\nhp = 100\nphases = [{until_hp_pct = 0, attack = {damage = 1, interval_s = 50}}]\n";

static simrun::Options sweep(std::vector<std::string> params) {
  simrun::Options o;
  o.params = std::move(params);
  return o;
}

TEST_CASE("one parameter gives one row per value") {
  json r = results(kFight, sweep({"player.attack.damage=10:50:10"}));
  CHECK(r["columns"][0] == "player.attack.damage");
  CHECK(r["columns"][2] == "time_to_kill_s.mean");
  REQUIRE(r["rows"].size() == 5);
  CHECK(r["rows"][0][0] == 10);
  CHECK(r["rows"][0][2] == 10);  // 100 HP / 10
  CHECK(r["rows"][4][2] == 2);   // 100 HP / 50
}

TEST_CASE("steps of 0.05 give clean numbers and include the end") {
  json r = results(kFight, sweep({"player.attack.crit_chance=0.05:0.50:0.05"}));
  REQUIRE(r["rows"].size() == 10);
  CHECK(r["rows"][2][0] == 0.15);
  CHECK(r["rows"][9][0] == 0.5);
}

TEST_CASE("list positions, downward ranges and values that are not in the file") {
  CHECK(results(kFight, sweep({"boss.phases[0].attack.damage=3:1:-1"}))["rows"].size() == 3);
  CHECK(results(kFight, sweep({"boss.armor=0:10:10"}))["rows"][1][2] == 20);  // 10 - 5 = 5 per hit
}

TEST_CASE("two parameters give every combination") {
  json r = results(kFight, sweep({"player.attack.damage=10:20:10", "boss.hp=100:300:100"}));
  REQUIRE(r["rows"].size() == 6);
  CHECK(r["rows"][5][0] == 20);
  CHECK(r["rows"][5][1] == 300);
  CHECK(r["rows"][5][3] == 15);
}

TEST_CASE("many combinations become a grid of the main result, with every number in the trace file") {
  TempDir dir;
  simrun::Options o = sweep({"player.attack.damage=10:100:10", "boss.hp=100:1000:100"});
  o.trace_file = (dir.path / "t.jsonl").string();
  json r = results(kFight, o);
  CHECK(r["grid_of"] == "win_rate");
  CHECK(r["rows"].size() == 10);
  CHECK(r["rows"][0].size() == 11);
  CHECK(simrun::pretty(r).size() < 3000);
  std::ifstream trace(o.trace_file);
  int lines = 0;
  for (std::string line; std::getline(trace, line);) lines += line.find("time_to_kill_s") != std::string::npos;
  CHECK(lines == 100);
}

TEST_CASE("long tables are thinned out, keeping the first and last row") {
  auto reply = run(kFight, sweep({"boss.hp=1:500:1"}));
  const json& rows = reply.body["results"]["rows"];
  CHECK(rows.size() <= 31);
  CHECK(rows.front()[0] == 1);
  CHECK(rows.back()[0] == 500);
  CHECK(has(reply.body["warnings"].dump(), "--trace"));
}

TEST_CASE("every row equals a normal run with that value, with any thread count") {
  const std::string random = "module = 'combat'\nruns = 500\nseed = 8\n[player]\nhp = 100\nattack = {damage = 10, interval_s = 1, crit_chance = 0.2}\n[boss]\nhp = 200\nattack = {damage = 9, interval_s = 1, hit_chance = 0.7}\n";
  simrun::Options one = sweep({"boss.armor=0:8:4"}), many = one;
  one.threads = 1;
  many.threads = 9;
  json r = results(random, one);
  CHECK(r == results(random, many));
  json single = results(random + "armor = 4\n");
  CHECK(r["rows"][1][1] == single["win_rate"]);
}

TEST_CASE("modules without random numbers and custom scripts can be swept too") {
  json path = results("module = 'path'\nmovement = 'fly'\nmap = 'S~~G'\ntiles = {'~' = {cost = 1}}", sweep({"tiles.~.cost=1:3:1"}));
  CHECK(path["rows"][2][2] == 7);
  json custom = results("module = 'custom'\nruns = 10\n[vars]\nx = 1\n[formulas]\nrun = 'return { double = vars.x * 2, big = vars.x > 1 }'", sweep({"vars.x=1:2:1"}));
  CHECK(custom["columns"] == json({"vars.x", "double.mean", "big.rate"}));
  CHECK(custom["rows"][1] == json({2.0, 4.0, 1.0}));
}

TEST_CASE("wrong sweeps get clear errors") {
  auto error = [](const char* param) {
    auto reply = run(kFight, sweep({param}));
    CHECK(reply.code == 1);
    return reply.body["errors"][0];
  };
  CHECK(error("player.attack.damage")["field"] == "--param");
  CHECK(error("player.attack.damage=1:2")["field"] == "--param");
  CHECK(error("player.attack.damage=1:x:1")["field"] == "--param");
  CHECK(error("player.attack.damage=1:5:0")["field"] == "--param");
  CHECK(error("player.attack.damage=5:1:1")["field"] == "--param");
  CHECK(error("player.attack.damage=0:1000000:0.01")["field"] == "--param");
  CHECK(error("player.attack.damge=1:2:1")["field"] == "player.attack.damge");
  CHECK(error("player.attack.crit_chance=0.5:1.5:0.5")["field"] == "player.attack.crit_chance");
  CHECK(error("player.attack=1:2:1")["field"] == "player.attack");
}

TEST_CASE("a list of values instead of a range") {
  json r = results(kFight, sweep({"player.attack.damage=10,50,20"}));
  REQUIRE(r["rows"].size() == 3);
  CHECK(r["rows"][1][0] == 50);
  CHECK(r["rows"][1][2] == 2);
  CHECK(results(kFight, sweep({"player.attack.damage=20"}))["rows"].size() == 1);
}

TEST_CASE("a sweep never invents a name that the scenario does not have") {
  const std::string script = "module = 'custom'\nruns = 10\n[formulas]\nrun = 'return vars.reach'\n[vars]\nreach = 1\n";
  const simrun::Reply typo = run(script, sweep({"vars.reech=1:2:1"}));
  INFO(typo.body.dump(2));
  CHECK(typo.code == 1);
  CHECK(typo.body["errors"][0]["field"] == "vars.reech");
  CHECK(has(typo.body["errors"][0]["expected"], "reach"));
  CHECK(results(script, sweep({"vars.reach=1:2:1"}))["rows"].size() == 2);
  CHECK(run(simrun::examples().at("path"), sweep({"tiles.Q.cost=1:2:1"})).code == 1);
  const std::string tree = "module = 'skilltree'\nbudget = 1\nstart = ['a']\nnodes = [{id = 'a', stats = {damage = 1}}]\n[formulas]\nscore = 'return stats.damage'\n";
  CHECK(run(tree, sweep({"nodes[0].stats.damge=1:2:1"})).code == 1);
  CHECK(run(tree, sweep({"nodes[0].stats.damage=1:2:1"})).code == 0);
}

TEST_SUITE_END();
