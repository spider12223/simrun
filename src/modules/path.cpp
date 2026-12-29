#include "core/module.hpp"
#include "core/stats.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <queue>
#include <tuple>

namespace simrun {
namespace {

struct Tile {
  bool known = false, solid = false;
  double cost = 1;
};
struct Point {
  int x = 0, y = 0;
  bool operator==(const Point&) const = default;
};

struct Setup {
  std::string cells;  // all rows, one after the other
  int width = 0, height = 0;
  std::array<Tile, 256> tiles;
  Point start, goal;
  bool walk = false, diagonal = true;
  int jump_height = 0, jump_distance = 0;

  const Tile& at(int x, int y) const {
    return tiles[static_cast<unsigned char>(cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)])];
  }
  bool solid(int x, int y) const { return x < 0 || y < 0 || x >= width || y >= height || at(x, y).solid; }
};

Setup read(const json& cfg) {
  Setup s;
  s.walk = cfg["movement"] == "walk";
  s.diagonal = cfg["diagonal"];
  s.jump_height = cfg["jump_height"];
  s.jump_distance = cfg["jump_distance"];
  for (const char c : {'.', ' ', 'S', 'G'}) s.tiles[static_cast<unsigned char>(c)] = {true, false, 1};
  s.tiles['#'] = {true, true, 1};
  for (const auto& [key, tile] : cfg["tiles"].items()) {
    if (key.size() != 1) throw ScenarioError("tiles." + key, "is not a single plain character", "one character like \"~\"");
    s.tiles[static_cast<unsigned char>(key[0])] = {true, tile["solid"], tile["cost"]};
  }

  if (cfg.contains("map") == cfg.contains("map_file"))
    throw ScenarioError("map", cfg.contains("map") ? "is given together with map_file" : "is missing", "either map or map_file");
  const std::string text = cfg.contains("map") ? cfg["map"].get<std::string>() : read_file(cfg["map_file"].get<std::string>());
  s.cells.reserve(text.size());
  std::vector<Point> starts, goals;
  for (std::size_t from = 0; from < text.size();) {
    const std::size_t stop = std::min(text.find('\n', from), text.size());
    const std::size_t end = stop > from && text[stop - 1] == '\r' ? stop - 1 : stop;
    if (s.height == 0) s.width = static_cast<int>(end - from);
    if (end - from != static_cast<std::size_t>(s.width))
      throw ScenarioError("map", std::format("row {} has {} tiles, row 0 has {}", s.height, end - from, s.width), "rows of equal length");
    for (std::size_t i = from; i < end; ++i) {
      const char c = text[i];
      const Point here{static_cast<int>(i - from), s.height};
      if (!s.tiles[static_cast<unsigned char>(c)].known)
        throw ScenarioError("map", std::format("unknown tile \"{}\" at x={}, y={}", c, here.x, here.y), "# . S G, a space, or a character listed in tiles");
      if (c == 'S') starts.push_back(here);
      if (c == 'G') goals.push_back(here);
    }
    s.cells.append(text, from, end - from);
    ++s.height;
    from = stop + 1;
  }
  if (s.cells.empty()) throw ScenarioError("map", "is empty", "rows of tiles");

  auto place = [&](const char* field, char letter, const std::vector<Point>& marks) {
    Point p;
    if (cfg.contains(field)) p = {cfg[field][0].get<int>(), cfg[field][1].get<int>()};
    else if (marks.size() == 1) p = marks[0];
    else throw ScenarioError(field, std::format("the map has {} \"{}\" tiles", marks.size(), letter), std::format("exactly one {} in the map, or {} = [x, y]", letter, field));
    if (p.x >= s.width || p.y >= s.height) throw ScenarioError(field, "is outside the map", std::format("x below {}, y below {}", s.width, s.height));
    if (s.solid(p.x, p.y)) throw ScenarioError(field, "is inside a solid tile", "a free tile");
    return p;
  };
  s.start = place("start", 'S', starts);
  s.goal = place("goal", 'G', goals);
  return s;
}

struct Step {
  Point to;
  int dx, dy;
  double cost;
  bool jump;
};

// A* over (tile, layer). Flying has one layer. Walking has one for the ground and one for every
// combination of "how many tiles can I still rise" and "how many sideways moves are left" in the air.
class Search {
 public:
  explicit Search(const Setup& setup) : s_(setup), sides_(s_.jump_distance + 1) {
    layers_ = s_.walk ? 1 + (s_.jump_height + 1) * sides_ : 1;
    columns_ = (s_.width + kBlock - 1) / kBlock;
    blocks_.resize(static_cast<std::size_t>(columns_) * static_cast<std::size_t>((s_.height + kBlock - 1) / kBlock));
    std::array<bool, 256> present{};
    for (const char c : s_.cells) present[static_cast<unsigned char>(c)] = true;
    for (std::size_t c = 0; c < 256; ++c)
      if (present[c] && !s_.tiles[c].solid) cheapest_ = std::min(cheapest_, s_.tiles[c].cost);
  }

  bool solve() {
    enter(s_.start.x, s_.start.y, kFalling, s_.jump_distance, 0, 0);
    while (!open_.empty()) {
      const Entry e = open_.top();
      open_.pop();
      auto [cost, from] = node(e.x, e.y, e.layer);
      if (from & kDone) continue;
      from |= kDone;
      ++explored;
      const double left = estimate(e.x, e.y);
      if (left < closest_estimate_) {
        closest_estimate_ = left;
        closest = {e.x, e.y};
      }
      if (e.x == s_.goal.x && e.y == s_.goal.y) {
        end_ = e;
        return true;
      }
      expand(e);
    }
    return false;
  }

  double cost() const { return end_.cost; }

  std::vector<Step> path() {
    std::vector<Step> steps;
    int x = end_.x, y = end_.y, layer = end_.layer;
    while (true) {
      const auto [cost, from] = node(x, y, layer);
      const auto direction = (from >> 24) & 15u;
      if (direction == kStart) break;
      const int dx = static_cast<int>(direction % 3) - 1, dy = static_cast<int>(direction / 3) - 1;
      const int before = static_cast<int>(from & 0xFFFFFFu);
      steps.push_back({{x, y}, dx, dy, s_.at(x, y).cost * length(dx, dy), s_.walk && before == 0 && dy < 0});
      x -= dx;
      y -= dy;
      layer = before;
    }
    std::reverse(steps.begin(), steps.end());
    return steps;
  }

  std::int64_t explored = 0;
  Point closest;

 private:
  static constexpr int kBlock = 32, kFalling = -1;
  static constexpr std::uint32_t kDone = 1u << 31, kStart = 9;
  struct Entry {
    double total, cost;
    int x, y, layer;
    // Best total first; among equals the one furthest along; then a fixed order, so paths are repeatable.
    bool operator<(const Entry& o) const {
      if (total != o.total) return total > o.total;
      if (cost != o.cost) return cost < o.cost;
      return std::tie(y, x, layer) > std::tie(o.y, o.x, o.layer);
    }
  };
  // Memory is only used for the parts of the map that the search really reaches.
  struct Block {
    std::vector<double> cost;
    std::vector<std::uint32_t> from;  // layer before (24 bits), direction (4 bits), finished (1 bit)
  };
  struct Node {
    double& cost;
    std::uint32_t& from;
  };

  static double length(int dx, int dy) { return dx != 0 && dy != 0 ? std::numbers::sqrt2 : 1.0; }

  Node node(int x, int y, int layer) {
    auto& block = blocks_[static_cast<std::size_t>(y / kBlock) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(x / kBlock)];
    if (!block) {
      const std::size_t size = static_cast<std::size_t>(kBlock * kBlock) * static_cast<std::size_t>(layers_);
      block = std::make_unique<Block>(Block{std::vector<double>(size, std::numeric_limits<double>::infinity()), std::vector<std::uint32_t>(size)});
    }
    const std::size_t i = static_cast<std::size_t>((y % kBlock) * kBlock + x % kBlock) * static_cast<std::size_t>(layers_) + static_cast<std::size_t>(layer);
    return {block->cost[i], block->from[i]};
  }

  // The cheapest imaginable rest of the way: never too high, so the answer is the true best path.
  double estimate(int x, int y) const {
    const double dx = std::abs(x - s_.goal.x), dy = std::abs(y - s_.goal.y);
    const bool straight = !s_.walk && !s_.diagonal;
    return (straight ? dx + dy : std::max(dx, dy) + (std::numbers::sqrt2 - 1) * std::min(dx, dy)) * cheapest_;
  }

  void enter(int x, int y, int up, int side, double cost, std::uint32_t from_direction, int from_layer = -1) {
    const int layer = !s_.walk || s_.solid(x, y + 1) ? 0 : 1 + (up + 1) * sides_ + side;
    auto [best, from] = node(x, y, layer);
    if ((from & kDone) || cost >= best) return;
    best = cost;
    from = from_layer < 0 ? kStart << 24 : static_cast<std::uint32_t>(from_layer) | from_direction << 24;
    open_.push({cost + estimate(x, y), cost, x, y, layer});
  }

  void expand(const Entry& e) {
    auto go = [&](int dx, int dy, int up, int side) {
      const int x = e.x + dx, y = e.y + dy;
      if (s_.solid(x, y)) return;
      enter(x, y, up, side, e.cost + s_.at(x, y).cost * length(dx, dy), static_cast<std::uint32_t>((dy + 1) * 3 + dx + 1), e.layer);
    };
    const bool above = !s_.solid(e.x, e.y - 1);
    if (!s_.walk) {
      const bool below = !s_.solid(e.x, e.y + 1);
      go(0, -1, 0, 0);
      go(0, 1, 0, 0);
      for (const int dx : {-1, 1}) {
        if (s_.solid(e.x + dx, e.y)) continue;
        go(dx, 0, 0, 0);
        if (s_.diagonal && above) go(dx, -1, 0, 0);
        if (s_.diagonal && below) go(dx, 1, 0, 0);
      }
      return;
    }
    const bool ground = e.layer == 0;
    const int up = ground ? s_.jump_height : (e.layer - 1) / sides_ - 1;
    const int side = ground ? s_.jump_distance : (e.layer - 1) % sides_;
    if (up > 0 && above) {
      go(0, -1, up - 1, side);
      if (side > 0)
        for (const int dx : {-1, 1}) go(dx, -1, up - 1, side - 1);
    }
    if (ground) {
      for (const int dx : {-1, 1}) go(dx, 0, kFalling, std::max(side - 1, 0));
      return;
    }
    go(0, 1, kFalling, side);
    if (side == 0) return;
    for (const int dx : {-1, 1}) {
      if (s_.solid(e.x + dx, e.y)) continue;
      if (up >= 0) go(dx, 0, 0, side - 1);  // sideways at the top of the jump
      go(dx, 1, kFalling, side - 1);
    }
  }

  const Setup& s_;
  int sides_, layers_ = 1, columns_ = 1;
  double cheapest_ = std::numeric_limits<double>::infinity();
  double closest_estimate_ = std::numeric_limits<double>::infinity();
  std::vector<std::unique_ptr<Block>> blocks_;
  std::priority_queue<Entry> open_;
  Entry end_{};
};

json run(Job& job) {
  const Setup setup = read(job.cfg);
  Search search(setup);
  const bool found = search.solve();
  json out{{"found", found}, {"cost", nullptr}};
  if (!found) {
    out["closest_tile"] = {search.closest.x, search.closest.y};
    out["states_explored"] = search.explored;
    return out;
  }

  const std::vector<Step> steps = search.path();
  std::string moves, cells = setup.cells;
  std::int64_t jumps = 0;
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const Step& step = steps[i];
    jumps += step.jump;
    const std::string name = std::string(step.dy < 0 ? "U" : step.dy > 0 ? "D" : "") + (step.dx < 0 ? "L" : step.dx > 0 ? "R" : "");
    if (job.trace) *job.trace << json{{"x", step.to.x}, {"y", step.to.y}, {"move", name}, {"jump", step.jump}, {"cost", tidy(step.cost)}}.dump() << "\n";
    if (step.to != setup.goal) cells[static_cast<std::size_t>(step.to.y) * static_cast<std::size_t>(setup.width) + static_cast<std::size_t>(step.to.x)] = '*';
    std::size_t repeat = 1;
    if (i > 0 && steps[i - 1].dx == step.dx && steps[i - 1].dy == step.dy) continue;
    while (i + repeat < steps.size() && steps[i + repeat].dx == step.dx && steps[i + repeat].dy == step.dy) ++repeat;
    if (moves.size() < 300) moves += std::format("{}{}{}", moves.empty() ? "" : " ", name, repeat);
    else if (!moves.ends_with("...")) moves += " ...";
  }
  out["cost"] = tidy(search.cost());
  out["steps"] = steps.size();
  if (setup.walk) out["jumps"] = jumps;
  out["states_explored"] = search.explored;
  out["moves"] = moves;
  if (setup.width <= 100 && setup.height <= 20) {
    out["drawing"] = json::array();
    for (int y = 0; y < setup.height; ++y)
      out["drawing"].push_back(cells.substr(static_cast<std::size_t>(y) * static_cast<std::size_t>(setup.width), static_cast<std::size_t>(setup.width)));
  }
  return out;
}

}  // namespace

Module path_module() {
  const auto position = [](const char* name, const char* help) {
    return list(name, help, integer("", "").range(0, 1e9)).range(2, 2).optional();
  };
  Module m;
  m.name = "path";
  m.summary = "Cheapest path on a 2D tile map (A*): solid tiles, tile costs, walking with gravity and jump limits, or flying.";
  m.rules = {
      "Entering a tile costs its cost, times 1.41421 for a diagonal step. The answer is always the cheapest possible path.",
      "The character is one tile big. Outside the map counts as solid. Diagonal steps never cut a solid corner.",
      "walk: side view with gravity. A jump rises at most jump_height tiles and moves at most jump_distance tiles sideways until it lands; sideways moves without falling are only possible at the top of a jump.",
      "fly: moves freely in all directions. Use it for top-down maps too (diagonal = false for 4 directions).",
  };
  m.fields = {
      text("map", "Rows of tiles in ''' quotes. # is solid, . and space are free, S is the start, G the goal.").optional(),
      file("map_file", "A text file with the map, for big maps.").optional(),
      text("movement", "").choices({"walk", "fly"}),
      boolean("diagonal", "Only for fly.").def(true),
      integer("jump_height", "Only for walk.").range(0, 100).def(3),
      integer("jump_distance", "Only for walk.").range(0, 100).def(4),
      position("start", "[x, y] from the top left, starting at 0. Instead of S in the map."),
      position("goal", "[x, y], instead of G in the map."),
      map("tiles", "What each character means.", table("", "", {
          boolean("solid", "").def(false),
          number("cost", "Cost of entering it. 1 = normal.").range(0.001, 1e6).def(1),
      })).def(json::object()),
  };
  m.headline = {"/found", "/cost", "/steps"};
  m.repeats = false;
  m.check = [](const json& cfg) { read(cfg); };
  m.run = run;
  return m;
}

}  // namespace simrun
