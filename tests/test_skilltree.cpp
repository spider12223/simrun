#include "helpers.hpp"

#include "core/rng.hpp"
#include "core/scenario.hpp"

#include <set>

TEST_SUITE_BEGIN("skilltree");

static std::string tree(int budget, const std::string& nodes, const std::string& score, const std::string& more = "") {
  return "module = 'skilltree'\nbudget = " + std::to_string(budget) + "\nstart = ['s']\n" + more + "\nnodes = [{id = 's'}, " + nodes +
         "]\n[formulas]\nscore = '" + score + "'\n";
}

// s - a - b, and s - c
static const char* const kSmall = "{id = 'a', links = ['s'], stats = {dmg = 1}}, {id = 'b', links = ['a'], stats = {dmg = 10}}, {id = 'c', links = ['s'], stats = {dmg = 5}}";

TEST_CASE("a small tree is solved completely, also through a weak node to a strong one") {
  json two = results(tree(2, kSmall, "return stats.dmg"));
  CHECK(two["best_score"] == 11);
  CHECK(two["build"] == json({"a", "b"}));
  CHECK(two["proof"] == "proven_best");
  CHECK(two["points_used"] == 2);
  CHECK(two["stats"]["dmg"] == 11);
  json one = results(tree(1, kSmall, "return stats.dmg"));
  CHECK(one["build"] == json({"c"}));
}

TEST_CASE("every connected build is checked exactly once") {
  // Builds with at most 3 points: {}, a, c, ab, ac, abc = 6.
  CHECK(results(tree(3, kSmall, "return stats.dmg"))["builds_checked"] == 6);
  CHECK(results(tree(2, kSmall, "return stats.dmg"))["builds_checked"] == 5);
  // Triangle s-a, s-b, a-b: {}, a, b, ab = 4, although there are two ways to reach each.
  CHECK(results(tree(5, "{id = 'a', links = ['s', 'b']}, {id = 'b', links = ['s']}", "return points"))["builds_checked"] == 4);
  // Star with 6 leaves and 3 points: 1 + 6 + 15 + 20 = 42.
  std::string star;
  for (int i = 0; i < 6; ++i) star += "{id = 'n" + std::to_string(i) + "', links = ['s']},";
  CHECK(results(tree(3, star, "return points"))["builds_checked"] == 42);
}

TEST_CASE("node costs count against the budget, and unused points are fine") {
  const std::string nodes = "{id = 'big', cost = 3, links = ['s'], stats = {dmg = 7}}, {id = 'x', cost = 2, links = ['s'], stats = {dmg = 6}}";
  CHECK(results(tree(4, nodes, "return stats.dmg"))["build"] == json({"big"}));
  CHECK(results(tree(5, nodes, "return stats.dmg"))["best_score"] == 13);
  json lazy = results(tree(5, nodes, "return stats.dmg - points * 5"));
  CHECK(lazy["points_used"] == 0);
  CHECK(lazy["build"].empty());
}

TEST_CASE("the score can combine stats and ask for single nodes") {
  const std::string nodes = "{id = 'dmg', links = ['s'], stats = {dmg = 10}}, {id = 'crit', links = ['s'], stats = {crit = 0.5}},"
                            "{id = 'key', links = ['s']}";
  CHECK(results(tree(2, nodes, "return stats.dmg * (1 + stats.crit)"))["best_score"] == 15);
  CHECK(results(tree(1, nodes, "return has.key and 99 or stats.dmg"))["build"] == json({"key"}));
}

TEST_CASE("runner-ups are listed as changes to the best build") {
  json r = results(tree(2, kSmall, "return stats.dmg"));
  CHECK(r["runner_ups"][0]["score"] == 6);  // a and c
  CHECK(r["runner_ups"][0]["without"] == json({"b"}));
  CHECK(r["runner_ups"][0]["with"] == json({"c"}));
}

// A connected random tree-like graph with a few extra links.
static std::string random_nodes(simrun::Rng& rng, int count) {
  std::string nodes;
  for (int i = 0; i < count; ++i) {
    auto link = [&] { const auto j = rng.between(0, i); return j == i ? std::string("'s'") : "'n" + std::to_string(j) + "'"; };
    nodes += "{id = 'n" + std::to_string(i) + "', cost = " + std::to_string(rng.between(1, 2)) + ", links = [" + link() + ", " + link() + "], stats = {dmg = " +
             std::to_string(rng.between(0, 9)) + ", mult = 0." + std::to_string(rng.between(0, 9)) + "}},";
  }
  return nodes;
}

TEST_CASE("the random search finds the proven best build on 40 random trees") {
  simrun::Rng rng(21, 0);
  for (int i = 0; i < 40; ++i) {
    CAPTURE(i);
    const std::string nodes = random_nodes(rng, 16);
    const char* score = "return (10 + stats.dmg) * (1 + stats.mult)";
    json exact = results(tree(9, nodes, score));
    json search = results(tree(9, nodes, score, "max_builds = 0\niterations = 3000"));
    CHECK(exact["proof"] == "proven_best");
    CHECK(search["proof"] == "best_found");
    CHECK(search["best_score"] == exact["best_score"]);
  }
}

TEST_CASE("a large tree: the build is connected, within budget, scored right, and equal with any thread count") {
  simrun::Rng rng(5, 0);
  const std::string text = tree(60, random_nodes(rng, 800), "return (10 + stats.dmg) * (1 + stats.mult)", "iterations = 2000\nruns = 8");
  simrun::Options one, many;
  one.threads = 1;
  many.threads = 7;
  json r = results(text, one);
  CHECK(r == results(text, many));
  CHECK(r["proof"] == "best_found");

  const json scenario = simrun::parse_toml(text);
  std::set<std::string> build, reached{"s"};
  for (const auto& id : r["build"]) build.insert(id);
  double dmg = 0, mult = 0;
  std::int64_t points = 0;
  for (const auto& node : scenario["nodes"])
    if (build.contains(node["id"])) {
      points += node["cost"].get<std::int64_t>();
      dmg += node["stats"]["dmg"].get<double>();
      mult += node["stats"]["mult"].get<double>();
    }
  CHECK(points <= 60);
  CHECK(points == r["points_used"]);
  CHECK(r["best_score"].get<double>() == doctest::Approx((10 + dmg) * (1 + mult)).epsilon(1e-5));
  for (bool grew = true; grew;) {
    grew = false;
    for (const auto& node : scenario["nodes"]) {
      if (!node.contains("links")) continue;
      for (const auto& link : node["links"]) {
        const std::string a = node["id"], b = link;
        if (reached.contains(a) != reached.contains(b)) {
          const std::string& fresh = reached.contains(a) ? b : a;
          if (build.contains(fresh)) grew = reached.insert(fresh).second || grew;
        }
      }
    }
  }
  CHECK(reached.size() == build.size() + 1);
}

TEST_CASE("the proven answer is also equal with any thread count") {
  simrun::Rng rng(6, 0);
  const std::string text = tree(8, random_nodes(rng, 14), "return stats.dmg // 3");  // many ties
  simrun::Options one, many;
  one.threads = 1;
  many.threads = 7;
  CHECK(results(text, one) == results(text, many));
}

TEST_CASE("the graph can come from a JSON file") {
  TempDir dir;
  dir.write("tree.json", R"([{"id":"s"},{"id":"a","links":["s"],"stats":{"dmg":3}}])");
  simrun::Options options;
  options.command = "run";
  const std::string text = "module = 'skilltree'\nbudget = 1\nstart = ['s']\nnodes_file = 'tree.json'\n[formulas]\nscore = 'return stats.dmg'";
  auto reply = simrun::execute(options, text, dir.path);
  INFO(reply.body.dump());
  CHECK(reply.body["results"]["best_score"] == 3);
  dir.write("tree.json", R"([{"id":"s"},{"id":"a","lnks":["s"]}])");
  CHECK(simrun::execute(options, text, dir.path).body["errors"][0]["field"] == "nodes[1].lnks");
  dir.write("tree.json", "{oops");
  CHECK(simrun::execute(options, text, dir.path).body["errors"][0]["field"] == "nodes_file");
}

TEST_CASE("wrong trees and scores get clear errors") {
  CHECK(first_error(tree(1, "{id = 'a', links = ['zz']}", "return 1"))["field"] == "nodes[1].links[0]");
  CHECK(first_error(tree(1, "{id = 's'}", "return 1"))["field"] == "nodes[1].id");
  CHECK(first_error("module = 'skilltree'\nbudget = 1\nstart = ['q']\nnodes = [{id = 'a'}]\n[formulas]\nscore = 'return 1'")["field"] == "start[0]");
  CHECK(has(first_error(tree(2, kSmall, "return random()"))["problem"], "must not use random()"));
  CHECK(has(first_error(tree(2, kSmall, "stats.dmg = 5 return 1"))["problem"], "cannot change 'dmg'"));
  CHECK(has(first_error(tree(2, kSmall, "return stats.typo or 7"))["problem"], "'stats.typo' does not exist"));
  CHECK(has(first_error(tree(2, kSmall, "return has.typo and 1 or 0"))["problem"], "'has.typo' does not exist"));
  auto lonely = run(tree(2, "{id = 'a', links = ['s']}, {id = 'island'}", "return points"));
  CHECK(has(lonely.body["warnings"].dump(), "island"));
}

TEST_SUITE_END();
