#include "core/module.hpp"
#include "core/stats.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <memory>
#include <new>
#include <numbers>
#include <queue>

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
  if (s.cells.size() > 4'000'000'000u) throw ScenarioError("map", "is too big", "at most 4 billion tiles");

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

// A* where a tile can have several labels. Walking needs to know how far a jump can still rise and how many
// sideways moves are left; a label is only kept if no other label of the same tile is as cheap and has at
// least as much of both, because that one can do everything this one can.
class Search {
 public:
  explicit Search(const Setup& setup) : s_(setup), first_(s_.cells.size(), kNone) {
    std::array<bool, 256> present{};
    for (const char c : s_.cells) present[static_cast<unsigned char>(c)] = true;
    for (std::size_t c = 0; c < 256; ++c)
      if (present[c] && !s_.tiles[c].solid) cheapest_ = std::min(cheapest_, s_.tiles[c].cost);
  }

  bool solve() {
    enter(s_.start.x, s_.start.y, kFalling, s_.jump_distance, 0, kNone, 0, 0);
    while (!open_.empty()) {
      const Entry e = open_.top();
      open_.pop();
      Label& label = labels_[e.label];
      if (label.done || label.cost != e.cost) continue;  // finished, or replaced by a better one since
      const int x = static_cast<int>(label.tile % width()), y = static_cast<int>(label.tile / width());
      if (beaten(label.tile, label.up, label.side, label.cost, true, e.label)) continue;
      label.done = true;
      ++explored;
      const double left = estimate(x, y);
      if (left < closest_estimate_) {
        closest_estimate_ = left;
        closest = {x, y};
      }
      if (x == s_.goal.x && y == s_.goal.y) {
        end_ = e.label;
        return true;
      }
      expand(x, y, e.label);
    }
    return false;
  }

  double cost() { return labels_[end_].cost; }

  std::vector<Step> path() {
    std::vector<Step> steps;
    for (std::uint32_t i = end_; labels_[i].before != kNone; i = labels_[i].before) {
      const Label& l = labels_[i];
      const int x = static_cast<int>(l.tile % width()), y = static_cast<int>(l.tile / width());
      const std::uint32_t from = labels_[l.before].tile;
      const bool grounded = s_.solid(static_cast<int>(from % width()), static_cast<int>(from / width()) + 1);
      steps.push_back({{x, y}, l.dx, l.dy, s_.at(x, y).cost * length(l.dx, l.dy), s_.walk && grounded && l.dy < 0});
    }
    std::reverse(steps.begin(), steps.end());
    return steps;
  }

  std::int64_t explored = 0;
  Point closest;

 private:
  static constexpr int kFalling = -1;
  static constexpr std::uint32_t kNone = 0xFFFFFFFF;
  struct Label {
    double cost;
    std::uint32_t tile, before, next;  // next: another label of the same tile
    std::int8_t up, side;              // rises left (-1 = falling), sideways moves left
    std::int8_t dx : 3, dy : 3;        // the step that led here
    bool done;
  };
  struct Entry {
    double total, cost;
    std::uint32_t label;
    // Best total first; among equals the one furthest along; then a fixed order, so paths are repeatable.
    bool operator<(const Entry& o) const {
      if (total != o.total) return total > o.total;
      if (cost != o.cost) return cost < o.cost;
      return label > o.label;
    }
  };
  // Grows in pieces, so nothing is ever copied and references stay valid.
  class Labels {
   public:
    Label& operator[](std::uint32_t i) { return pieces_[i >> kBits][i & ((1u << kBits) - 1)]; }
    std::uint32_t add(const Label& label) {
      if (count_ == kNone) throw std::bad_alloc();
      if (count_ >> kBits == pieces_.size()) pieces_.push_back(std::make_unique_for_overwrite<Label[]>(std::size_t{1} << kBits));
      (*this)[count_] = label;
      return count_++;
    }

   private:
    static constexpr int kBits = 16;
    std::vector<std::unique_ptr<Label[]>> pieces_;
    std::uint32_t count_ = 0;
  };

  static double length(int dx, int dy) { return dx != 0 && dy != 0 ? std::numbers::sqrt2 : 1.0; }
  std::uint32_t width() const { return static_cast<std::uint32_t>(s_.width); }

  // The cheapest imaginable rest of the way: never too high, so the answer is the true best path.
  double estimate(int x, int y) const {
    const double dx = std::abs(x - s_.goal.x), dy = std::abs(y - s_.goal.y);
    const bool straight = !s_.walk && !s_.diagonal;
    return (straight ? dx + dy : std::max(dx, dy) + (std::numbers::sqrt2 - 1) * std::min(dx, dy)) * cheapest_;
  }

  bool beaten(std::uint32_t tile, int up, int side, double cost, bool only_done, std::uint32_t self) {
    for (std::uint32_t i = first_[tile]; i != kNone; i = labels_[i].next) {
      const Label& l = labels_[i];
      if (i != self && (l.done || !only_done) && l.cost <= cost && l.up >= up && l.side >= side) return true;
    }
    return false;
  }

  void enter(int x, int y, int up, int side, double cost, std::uint32_t before, int dx, int dy) {
    if (!s_.walk) up = side = 0;
    else if (s_.solid(x, y + 1)) up = s_.jump_height, side = s_.jump_distance;  // on the ground
    const std::uint32_t tile = static_cast<std::uint32_t>(y) * width() + static_cast<std::uint32_t>(x);
    if (beaten(tile, up, side, cost, false, kNone)) return;
    Label label{cost, tile, before, kNone, static_cast<std::int8_t>(up), static_cast<std::int8_t>(side), static_cast<std::int8_t>(dx), static_cast<std::int8_t>(dy), false};
    // Take the place of a worse label nobody has used yet.
    std::uint32_t at = first_[tile];
    while (at != kNone && (labels_[at].done || labels_[at].cost < cost || labels_[at].up > up || labels_[at].side > side)) at = labels_[at].next;
    if (at != kNone) {
      label.next = labels_[at].next;
      labels_[at] = label;
    } else {
      label.next = first_[tile];
      at = first_[tile] = labels_.add(label);
    }
    open_.push({cost + estimate(x, y), cost, at});
  }

  void expand(int x0, int y0, std::uint32_t before) {
    const Label from = labels_[before];
    auto go = [&](int dx, int dy, int up, int side) {
      const int x = x0 + dx, y = y0 + dy;
      if (!s_.solid(x, y)) enter(x, y, up, side, from.cost + s_.at(x, y).cost * length(dx, dy), before, dx, dy);
    };
    const bool above = !s_.solid(x0, y0 - 1), ground = s_.solid(x0, y0 + 1);
    if (!s_.walk) {
      go(0, -1, 0, 0);
      go(0, 1, 0, 0);
      for (const int dx : {-1, 1}) {
        if (s_.solid(x0 + dx, y0)) continue;
        go(dx, 0, 0, 0);
        if (s_.diagonal && above) go(dx, -1, 0, 0);
        if (s_.diagonal && !ground) go(dx, 1, 0, 0);
      }
      return;
    }
    const int up = from.up, side = from.side;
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
      if (s_.solid(x0 + dx, y0)) continue;
      if (up >= 0) go(dx, 0, 0, side - 1);  // sideways at the top of the jump
      go(dx, 1, kFalling, side - 1);
    }
  }

  const Setup& s_;
  double cheapest_ = std::numeric_limits<double>::infinity();
  double closest_estimate_ = std::numeric_limits<double>::infinity();
  std::vector<std::uint32_t> first_;  // per tile: its first label
  Labels labels_;
  std::priority_queue<Entry> open_;
  std::uint32_t end_ = kNone;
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
