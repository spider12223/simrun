#include "helpers.hpp"

#include "core/rng.hpp"

#include <cmath>
#include <map>
#include <tuple>

TEST_SUITE_BEGIN("path");

static std::string scenario(const std::vector<std::string>& rows, const std::string& more) {
  std::string map;
  for (const auto& row : rows) map += row + "\n";
  return "module = 'path'\n" + more + "\nmap = '''\n" + map + "'''\n";
}

static json find(const std::vector<std::string>& rows, const std::string& more) { return results(scenario(rows, more)); }

TEST_CASE("a straight flight costs one per tile") {
  json r = find({"S...G"}, "movement = 'fly'");
  CHECK(r["found"] == true);
  CHECK(r["cost"] == 4);
  CHECK(r["steps"] == 4);
  CHECK(r["moves"] == "R4");
}

TEST_CASE("diagonal steps cost 1.41421 and never cut a solid corner") {
  CHECK(find({"S..", "...", "..G"}, "movement = 'fly'")["cost"].get<double>() == doctest::Approx(2 * std::sqrt(2)).epsilon(1e-5));
  CHECK(find({"S..", "...", "..G"}, "movement = 'fly'\ndiagonal = false")["cost"] == 4);
  CHECK(find({"S#", ".G"}, "movement = 'fly'")["cost"] == 2);
}

TEST_CASE("expensive tiles are avoided when the detour is cheaper") {
  const std::string swamp = "movement = 'fly'\ndiagonal = false\ntiles = {'~' = {cost = %}}";
  auto with = [&](const char* cost) { std::string s = swamp; return find({"S~G", "..."}, s.replace(s.find('%'), 1, cost)); };
  CHECK(with("2")["cost"] == 3);   // through: 2 + 1
  CHECK(with("9")["cost"] == 4);   // around: 4 x 1
  CHECK(with("0.5")["cost"] == 1.5);  // cheaper than normal ground must not break the search
}

static const std::vector<std::string> kPit{".....", "S...G", "#...#", "#...#", "#...#"};

TEST_CASE("jump_distance limits how wide a gap can be jumped") {
  CHECK(find(kPit, "movement = 'walk'\njump_height = 1\njump_distance = 4")["found"] == true);
  CHECK(find(kPit, "movement = 'walk'\njump_height = 1\njump_distance = 4")["jumps"] == 1);
  CHECK(find(kPit, "movement = 'walk'\njump_height = 1\njump_distance = 3")["found"] == false);
  CHECK(find(kPit, "movement = 'walk'\njump_height = 0\njump_distance = 9")["found"] == false);
  CHECK(find(kPit, "movement = 'fly'")["found"] == true);
}

TEST_CASE("jump_height limits how high a wall can be climbed") {
  const std::vector<std::string> wall{"......", "......", "..#...", "S.#..G", "######"};
  CHECK(find(wall, "movement = 'walk'\njump_height = 2\njump_distance = 3")["found"] == true);
  CHECK(find(wall, "movement = 'walk'\njump_height = 1\njump_distance = 3")["found"] == false);
}

TEST_CASE("walking off a ledge falls, and nobody can float back up") {
  const std::vector<std::string> down{"S...", "#...", "#..G", "####"}, up{"G...", "#...", "#..S", "####"};
  CHECK(find(down, "movement = 'walk'\njump_height = 0\njump_distance = 1")["found"] == true);
  CHECK(find(up, "movement = 'walk'\njump_height = 1\njump_distance = 5")["found"] == false);
}

TEST_CASE("an unreachable goal says how close it got") {
  json r = find({"S.#.G"}, "movement = 'fly'");
  CHECK(r["found"] == false);
  CHECK(r["cost"].is_null());
  CHECK(r["closest_tile"] == json({1, 0}));
}

TEST_CASE("start and goal can be coordinates, and a map can come from a file") {
  TempDir dir;
  dir.write("map.txt", "...\r\n...\r\n");
  dir.write("s.toml", "x");
  simrun::Options options;
  options.command = "run";
  auto reply = simrun::execute(options, "module = 'path'\nmovement = 'fly'\nmap_file = 'map.txt'\nstart = [0, 0]\ngoal = [2, 1]\ndiagonal = false", dir.path);
  REQUIRE(reply.code == 0);
  CHECK(reply.body["results"]["cost"] == 3);
  // The hash covers the map file too.
  dir.write("map.txt", "...\n.#.\n");
  CHECK(simrun::execute(options, "module = 'path'\nmovement = 'fly'\nmap_file = 'map.txt'\nstart = [0, 0]\ngoal = [2, 1]\ndiagonal = false", dir.path)
            .body["scenario_hash"] != reply.body["scenario_hash"]);
}

TEST_CASE("wrong maps get clear errors") {
  CHECK(has(first_error(scenario({"S..", "..", "..G"}, "movement = 'fly'"))["problem"], "row 1"));
  CHECK(has(first_error(scenario({"S?G"}, "movement = 'fly'"))["problem"], "\"?\""));
  CHECK(first_error(scenario({"..G"}, "movement = 'fly'"))["field"] == "start");
  CHECK(first_error(scenario({"SGG"}, "movement = 'fly'"))["field"] == "goal");
  CHECK(first_error(scenario({"#.G"}, "movement = 'fly'\nstart = [0, 0]"))["field"] == "start");
  CHECK(first_error(scenario({"..G"}, "movement = 'fly'\nstart = [5, 0]"))["field"] == "start");
  CHECK(first_error("module = 'path'\nmovement = 'fly'")["field"] == "map");
  CHECK(first_error(scenario({"S.G"}, "movement = 'fly'\ntiles = {'ab' = {cost = 1}}"))["field"] == "tiles.ab");
}

// --- a slow, simple solver written separately from A*: repeats every rule until nothing improves ---

struct Slow {
  std::vector<std::string> rows;
  bool walk;
  int height, distance;
  int w() const { return static_cast<int>(rows[0].size()); }
  int h() const { return static_cast<int>(rows.size()); }
  bool solid(int x, int y) const { return x < 0 || y < 0 || x >= w() || y >= h() || rows[y][x] == '#'; }
  double cost(int x, int y) const { return rows[y][x] == '~' ? 3 : 1; }

  // x, y, rises left (-1 = falling), sideways moves left. On the ground both are full.
  using State = std::tuple<int, int, int, int>;
  State settle(int x, int y, int up, int side) const { return solid(x, y + 1) ? State{x, y, height, distance} : State{x, y, up, side}; }

  std::vector<std::pair<State, double>> next(const State& s) const {
    auto [x, y, up, side] = s;
    std::vector<std::pair<State, double>> out;
    auto go = [&](int dx, int dy, int new_up, int new_side) {
      const int nx = x + dx, ny = y + dy;
      if (solid(nx, ny)) return;
      out.push_back({walk ? settle(nx, ny, new_up, new_side) : State{nx, ny, 0, 0}, cost(nx, ny) * (dx && dy ? std::sqrt(2.0) : 1)});
    };
    if (!walk) {
      for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
          if ((dx || dy) && (!dx || !dy || (!solid(x + dx, y) && !solid(x, y + dy)))) go(dx, dy, 0, 0);
      return out;
    }
    const bool ground = solid(x, y + 1);
    for (int dx = -1; dx <= 1; ++dx) {
      if (up > 0 && !solid(x, y - 1) && (dx == 0 || side > 0)) go(dx, -1, up - 1, side - std::abs(dx));
      if (dx && ground) go(dx, 0, -1, std::max(side - 1, 0));
      if (dx && !ground && up >= 0 && side > 0) go(dx, 0, 0, side - 1);
      if (!ground && (dx == 0 || (side > 0 && !solid(x + dx, y)))) go(dx, 1, -1, side - std::abs(dx));
    }
    return out;
  }

  double solve(int sx, int sy, int gx, int gy) const {
    std::map<State, double> best{{walk ? settle(sx, sy, -1, distance) : State{sx, sy, 0, 0}, 0.0}};
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto& [state, value] : std::map<State, double>(best))
        for (const auto& [to, price] : next(state))
          if (auto it = best.find(to); it == best.end() || value + price < it->second - 1e-9) {
            best[to] = value + price;
            changed = true;
          }
    }
    double answer = -1;
    for (const auto& [state, value] : best)
      if (std::get<0>(state) == gx && std::get<1>(state) == gy && (answer < 0 || value < answer)) answer = value;
    return answer;
  }
};

TEST_CASE("A* finds the same cheapest cost as a separate slow solver on 400 random maps") {
  simrun::Rng rng(11, 0);
  int found = 0;
  for (int i = 0; i < 400; ++i) {
    Slow slow{{}, i % 2 == 0, static_cast<int>(rng.between(0, 3)), static_cast<int>(rng.between(0, 4))};
    for (int y = 0; y < 7; ++y) {
      slow.rows.emplace_back();
      for (int x = 0; x < 9; ++x) slow.rows.back() += rng.chance(0.3) ? '#' : rng.chance(0.2) ? '~' : '.';
    }
    slow.rows[1][0] = 'S';
    slow.rows[5][8] = 'G';
    const std::string text = scenario(slow.rows, std::string("tiles = {'~' = {cost = 3}}\nmovement = '") + (slow.walk ? "walk" : "fly") +
                                                     "'\njump_height = " + std::to_string(slow.height) + "\njump_distance = " + std::to_string(slow.distance));
    CAPTURE(text);
    const json r = results(text);
    const double expected = slow.solve(0, 1, 8, 5);
    REQUIRE(r["found"] == (expected >= 0));
    if (expected < 0) continue;
    ++found;
    REQUIRE(r["cost"].get<double>() == doctest::Approx(expected).epsilon(1e-5));
  }
  CHECK(found > 100);
}

TEST_CASE("jumping across a big open world does not explore pointless jump states") {
  // 600 x 200 tiles of floors with holes. Every tile has 145 possible jump states, of which very few matter.
  simrun::Rng rng(3, 0);
  std::string map;
  for (int y = 0; y < 200; ++y) {
    for (int x = 0; x < 600; ++x) {
      const bool ends = (y == 198 && x == 0) || (y == 2 && x == 599);
      map += ends ? (x == 0 ? 'S' : 'G') : y == 199 || (y % 4 == 3 && rng.chance(0.8)) ? '#' : '.';
    }
    map += '\n';
  }
  TempDir dir;
  dir.write("m.txt", map);
  simrun::Options options;
  options.command = "run";
  auto reply = simrun::execute(options, "module = 'path'\nmovement = 'walk'\njump_height = 11\njump_distance = 11\nmap_file = 'm.txt'", dir.path);
  INFO(reply.body.dump());
  CHECK(reply.body["results"]["found"] == true);
  CHECK(reply.body["results"]["states_explored"].get<double>() < 600 * 200 * 8);
}

TEST_CASE("the same map gives the same path every time") {
  const std::vector<std::string> open(20, std::string(20, '.'));
  auto rows = open;
  rows[0][0] = 'S';
  rows[19][19] = 'G';
  CHECK(find(rows, "movement = 'fly'\ndiagonal = false") == find(rows, "movement = 'fly'\ndiagonal = false"));
}

TEST_SUITE_END();
