#include "core/lua.hpp"
#include "core/module.hpp"
#include "core/parallel.hpp"
#include "core/stats.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <queue>
#include <unordered_map>

namespace simrun {
namespace {

const char* const kScoreInputs = "stats, points, has";

struct Node {
  std::string id;
  std::int64_t cost = 1;
  std::vector<std::pair<std::size_t, double>> stats;
  std::vector<int> links;
};
struct Setup {
  std::vector<Node> nodes;
  std::vector<std::string> stat_names;
  std::vector<int> start;
  std::vector<char> is_start;
  std::vector<int> reachable;  // everything that can be bought at all
  std::int64_t budget = 0, max_builds = 0, iterations = 0;
  std::string score;
  std::vector<std::string> warnings;
};

Field nodes_field() {
  return list("nodes", "", table("", "", {
      text("id", ""),
      integer("cost", "Points to buy it.").range(0, 1e6).def(1),
      map("stats", "What it gives, like { damage = 5, crit = 0.02 }.", number("", "")).def(json::object()),
      list("links", "Ids of neighbours. One direction is enough.", text("", "")).def(json::array()),
  })).range(1, 100000);
}

Setup read(const json& cfg) {
  Setup s;
  s.budget = cfg["budget"];
  s.max_builds = cfg["max_builds"];
  s.score = cfg["formulas"]["score"];
  if (cfg.contains("nodes") == cfg.contains("nodes_file"))
    throw ScenarioError("nodes", cfg.contains("nodes") ? "is given together with nodes_file" : "is missing", "either nodes or nodes_file");
  json nodes;
  if (cfg.contains("nodes")) {
    nodes = cfg["nodes"];
  } else {
    json raw = json::parse(read_file(cfg["nodes_file"].get<std::string>()), nullptr, false);
    if (raw.is_discarded()) throw ScenarioError("nodes_file", "is not valid JSON", "a JSON list of nodes");
    nodes = validate({{"nodes", std::move(raw)}}, table("", "", {nodes_field()}), {})["nodes"];
  }

  s.iterations = cfg.value("iterations", std::max<std::int64_t>(20000, 200 * static_cast<std::int64_t>(nodes.size())));

  std::unordered_map<std::string, int> ids;
  std::unordered_map<std::string, std::size_t> stats;
  for (const json& n : nodes) {
    Node node{n["id"], n["cost"], {}, {}};
    if (!ids.emplace(node.id, static_cast<int>(s.nodes.size())).second)
      throw ScenarioError(std::format("nodes[{}].id", s.nodes.size()), "\"" + node.id + "\" is used twice", "a different id for each node");
    for (const auto& [name, value] : n["stats"].items()) {
      const auto [it, fresh] = stats.emplace(name, s.stat_names.size());
      if (fresh) s.stat_names.push_back(name);
      node.stats.emplace_back(it->second, value.get<double>());
    }
    s.nodes.push_back(std::move(node));
  }
  auto find = [&](const std::string& id, const std::string& field) {
    const auto it = ids.find(id);
    if (it == ids.end()) throw ScenarioError(field, "there is no node \"" + id + "\"", "the id of a node");
    return it->second;
  };
  for (std::size_t i = 0; i < s.nodes.size(); ++i)
    for (std::size_t j = 0; j < nodes[i]["links"].size(); ++j) {
      const int other = find(nodes[i]["links"][j], std::format("nodes[{}].links[{}]", i, j));
      s.nodes[i].links.push_back(other);
      s.nodes[static_cast<std::size_t>(other)].links.push_back(static_cast<int>(i));
    }
  for (Node& node : s.nodes) {
    std::sort(node.links.begin(), node.links.end());
    node.links.erase(std::unique(node.links.begin(), node.links.end()), node.links.end());
  }

  s.is_start.assign(s.nodes.size(), 0);
  for (const json& id : cfg["start"]) {
    const int node = find(id, std::format("start[{}]", s.start.size()));
    s.start.push_back(node);
    s.is_start[static_cast<std::size_t>(node)] = 1;
  }
  std::vector<char> seen = s.is_start;
  std::vector<int> queue = s.start;
  for (std::size_t i = 0; i < queue.size(); ++i)
    for (const int next : s.nodes[static_cast<std::size_t>(queue[i])].links)
      if (!seen[static_cast<std::size_t>(next)]) {
        seen[static_cast<std::size_t>(next)] = 1;
        queue.push_back(next);
        s.reachable.push_back(next);
      }
  std::sort(s.reachable.begin(), s.reachable.end());
  std::string lonely;
  std::size_t count = 0;
  for (std::size_t i = 0; i < s.nodes.size(); ++i)
    if (!seen[i] && ++count <= 5) lonely += (lonely.empty() ? "" : ", ") + s.nodes[i].id;
  if (count > 0) s.warnings.push_back(std::format("{} nodes cannot be reached from the start: {}{}", count, lonely, count > 5 ? ", ..." : ""));
  return s;
}

struct Build {
  double score = 0;
  std::int64_t points = 0;
  std::vector<int> nodes;  // sorted, without the start nodes
};

// Higher score first, then fewer points, then a fixed order, so ties never depend on threads.
bool better(const Build& a, const Build& b) {
  if (a.score != b.score) return a.score > b.score;
  if (a.points != b.points) return a.points < b.points;
  return a.nodes < b.nodes;
}

// The best few different builds.
struct Top {
  std::vector<Build> list;
  void add(const Build& b) {
    if (list.size() == kSize && !better(b, list.back())) return;
    for (const Build& known : list)
      if (known.nodes == b.nodes) return;
    list.insert(std::upper_bound(list.begin(), list.end(), b, better), b);
    if (list.size() > kSize) list.pop_back();
  }
  static constexpr std::size_t kSize = 4;
};

// Calls the Lua score function. One per thread.
class Scorer {
 public:
  explicit Scorer(const Setup& setup)
      : s_(setup), formula_(lua_.compile("formulas.score", kScoreInputs, s_.score)), stats_(lua_.state().create_table()),
        has_(lua_.state().create_table()), locked_stats_(lua_.locked(stats_, "stats")), locked_has_(lua_.locked(has_, "has", node_ids())),
        sums_(s_.stat_names.size()), shown_(sums_.size()) {
    for (const auto& name : s_.stat_names) stats_.raw_set(name, 0.0);
    for (const int start : s_.start) has_.raw_set(node(start).id, true);
    uses_has_ = std::find(formula_.used.begin(), formula_.used.end(), 2u) != formula_.used.end();
  }

  void sum(const std::vector<int>& build) {
    std::fill(sums_.begin(), sums_.end(), 0.0);
    for (const auto* part : {&s_.start, &build})
      for (const int n : *part)
        for (const auto& [stat, value] : node(n).stats) sums_[stat] += value;
  }

  double score(const std::vector<int>& build, std::int64_t points) {
    sum(build);
    for (std::size_t i = 0; i < sums_.size(); ++i)
      if (sums_[i] != shown_[i]) stats_.raw_set(s_.stat_names[i], shown_[i] = sums_[i]);
    if (uses_has_) {
      for (const int n : shown_nodes_) has_.raw_set(node(n).id, sol::lua_nil);
      for (const int n : build) has_.raw_set(node(n).id, true);
      shown_nodes_ = build;
    }
    const double x = lua_.fresh_number(formula_, locked_stats_, static_cast<double>(points), locked_has_);
    if (lua_.draws() > 0) throw ScriptError("formulas.score: must not use random(), or builds cannot be compared");
    return x;
  }

  const std::vector<double>& sums() const { return sums_; }

 private:
  sol::table node_ids() {
    sol::table ids = lua_.state().create_table();
    for (const Node& n : s_.nodes) ids[n.id] = true;
    return ids;
  }
  const Node& node(int i) const { return s_.nodes[static_cast<std::size_t>(i)]; }
  const Setup& s_;
  Lua lua_;
  Formula formula_;
  sol::table stats_, has_, locked_stats_, locked_has_;
  std::vector<double> sums_, shown_;
  std::vector<int> shown_nodes_;
  bool uses_has_ = false;
};

// Visits every connected build within the budget exactly once: at each step a neighbour is either bought,
// or ruled out for the rest of that branch.
template <class Visit>
class EveryBuild {
 public:
  EveryBuild(const Setup& setup, Visit visit) : s_(setup), visit_(visit), seen_(setup.is_start) {}

  // False if the visitor stopped it.
  bool go() {
    for (const int start : s_.start) grow(start);
    return visit_(build_, points_) && from(0);
  }

 private:
  // shortcut: builds with more than 4000 nodes are left to the random search, recursion would need too much stack.
  static constexpr std::size_t kMaxDepth = 4000;

  void grow(int node) {
    for (const int next : s_.nodes[static_cast<std::size_t>(node)].links)
      if (!std::exchange(seen_[static_cast<std::size_t>(next)], char{1})) edge_.push_back(next);
  }
  bool from(std::size_t first) {
    const std::size_t end = edge_.size();
    for (std::size_t i = first; i < end; ++i) {
      const int node = edge_[i];
      const std::int64_t cost = s_.nodes[static_cast<std::size_t>(node)].cost;
      if (points_ + cost > s_.budget) continue;
      if (build_.size() >= kMaxDepth) return false;
      build_.push_back(node);
      points_ += cost;
      grow(node);
      if (!visit_(build_, points_) || !from(i + 1)) return false;
      for (; edge_.size() > end; edge_.pop_back()) seen_[static_cast<std::size_t>(edge_.back())] = 0;
      points_ -= cost;
      build_.pop_back();
    }
    return true;
  }

  const Setup& s_;
  Visit visit_;
  std::vector<char> seen_;
  std::vector<int> edge_, build_;
  std::int64_t points_ = 0;
};

// Simulated annealing: keep changing a build, always accept improvements, and sometimes accept a worse
// build (less and less often) to get out of dead ends.
class RandomSearch {
 public:
  RandomSearch(const Setup& setup, Scorer& scorer, std::uint64_t seed, std::int64_t run)
      : s_(setup), scorer_(scorer), rng_(seed, static_cast<std::uint64_t>(run)), owned_(setup.is_start), distance_(setup.nodes.size()),
        came_from_(setup.nodes.size()), stamp_(setup.nodes.size()) {}

  Top run() {
    Build now = score();
    top_.add(now);
    if (s_.reachable.empty()) return top_;
    for (std::int64_t i = 0; i < s_.iterations; ++i) {
      const double heat = 0.1 * std::pow(0.001, static_cast<double>(i) / static_cast<double>(s_.iterations));
      change();
      Build next = score();
      top_.add(next);
      const double scale = heat * std::max({std::abs(now.score), std::abs(top_.list[0].score), 1e-9});
      if (next.score >= now.score || rng_.chance(std::exp((next.score - now.score) / scale))) {
        now = std::move(next);
      } else {
        owned_ = s_.is_start;
        for (const int n : now.nodes) owned_[at(n)] = 1;
        build_ = now.nodes;
        points_ = now.points;
      }
    }
    return top_;
  }

 private:
  static std::size_t at(int n) { return static_cast<std::size_t>(n); }
  int any(const std::vector<int>& from) { return from[at(static_cast<int>(rng_.between(0, static_cast<std::int64_t>(from.size()) - 1)))]; }
  std::int64_t cost(int n) const { return s_.nodes[at(n)].cost; }

  Build score() {
    std::sort(build_.begin(), build_.end());
    return {scorer_.score(build_, points_), points_, build_};
  }

  void buy(int n) {
    owned_[at(n)] = 1;
    build_.push_back(n);
    points_ += cost(n);
  }

  // Sells a node and everything that is then cut off from the start.
  void sell(int n) {
    std::fill(owned_.begin(), owned_.end(), char{0});
    for (const int b : build_) owned_[at(b)] = 1;
    owned_[at(n)] = 0;
    std::vector<int>& queue = queue_;
    queue = s_.start;
    for (const int start : s_.start) owned_[at(start)] = 2;
    for (std::size_t i = 0; i < queue.size(); ++i)
      for (const int next : s_.nodes[at(queue[i])].links)
        if (owned_[at(next)] == 1) {
          owned_[at(next)] = 2;
          queue.push_back(next);
        }
    build_.clear();
    points_ = 0;
    for (std::size_t i = s_.start.size(); i < queue.size(); ++i) {
      build_.push_back(queue[i]);
      points_ += cost(queue[i]);
    }
    for (std::size_t i = 0; i < owned_.size(); ++i) owned_[i] = owned_[i] == 2;
  }

  // The cheapest way from the build to a target, or nothing if it costs more than the whole budget.
  bool find_way(int target) {
    ++round_;
    way_.clear();
    std::priority_queue<std::pair<std::int64_t, int>, std::vector<std::pair<std::int64_t, int>>, std::greater<>> open;
    auto reach = [&](int n, std::int64_t d, int from) {
      if (d > s_.budget || (stamp_[at(n)] == round_ && distance_[at(n)] <= d)) return;
      stamp_[at(n)] = round_;
      distance_[at(n)] = d;
      came_from_[at(n)] = from;
      open.emplace(d, n);
    };
    reach(target, cost(target), -1);
    while (!open.empty()) {
      const auto [d, n] = open.top();
      open.pop();
      if (d > distance_[at(n)]) continue;
      if (owned_[at(n)]) {
        for (int step = came_from_[at(n)]; step >= 0; step = came_from_[at(step)]) way_.push_back(step);
        return true;
      }
      for (const int next : s_.nodes[at(n)].links) reach(next, owned_[at(next)] ? d : d + cost(next), n);
    }
    return false;
  }

  int neighbour() {  // a random node next to the build, or -1
    for (int attempt = 0; attempt < 20; ++attempt) {
      const auto pick = rng_.between(0, static_cast<std::int64_t>(build_.size() + s_.start.size()) - 1);
      const int from = pick < static_cast<std::int64_t>(build_.size()) ? build_[at(static_cast<int>(pick))] : s_.start[at(static_cast<int>(pick)) - build_.size()];
      if (s_.nodes[at(from)].links.empty()) continue;
      const int next = any(s_.nodes[at(from)].links);
      if (!owned_[at(next)]) return next;
    }
    return -1;
  }

  void change() {
    const double dice = rng_.uniform();
    if (dice < 0.25 && !build_.empty()) sell(any(build_));
    if (dice > 0.15) {
      const int target = dice < 0.6 ? neighbour() : any(s_.reachable);
      if (target >= 0 && !owned_[at(target)] && find_way(target)) {
        for (const int n : way_) buy(n);
        const std::vector<int> keep = way_;
        while (points_ > s_.budget) {
          const int victim = any(build_);
          if (std::find(keep.begin(), keep.end(), victim) == keep.end() || build_.size() <= keep.size()) sell(victim);
        }
      }
    }
    // Usually spend what is left.
    if (rng_.chance(0.8))
      for (int attempt = 0; attempt < 10 && points_ < s_.budget; ++attempt)
        if (const int next = neighbour(); next >= 0 && points_ + cost(next) <= s_.budget) buy(next);
  }

  const Setup& s_;
  Scorer& scorer_;
  Rng rng_;
  Top top_;
  std::vector<char> owned_;
  std::vector<int> build_, queue_, way_;
  std::int64_t points_ = 0;
  std::vector<std::int64_t> distance_;
  std::vector<int> came_from_;
  std::vector<std::uint32_t> stamp_;
  std::uint32_t round_ = 0;
};

json run(Job& job) {
  const Setup setup = read(job.cfg);
  job.warnings = setup.warnings;

  std::int64_t builds = 0;
  auto count = [&](const std::vector<int>&, std::int64_t) { return ++builds <= setup.max_builds; };
  const bool complete = EveryBuild(setup, count).go();

  const std::int64_t parts = complete ? job.threads : job.runs;
  std::vector<Top> tops(static_cast<std::size_t>(parts));
  parallel_runs(parts, job.threads, [&] {
    return [&, scorer = std::make_unique<Scorer>(setup)](std::int64_t part) {
      Top& top = tops[static_cast<std::size_t>(part)];
      if (!complete) {
        top = RandomSearch(setup, *scorer, job.seed, part).run();
        return;
      }
      std::int64_t number = 0;
      Build b;
      auto check = [&](const std::vector<int>& nodes, std::int64_t points) {
        if (number++ % parts != part) return true;
        b.score = scorer->score(nodes, points);
        if (top.list.size() == Top::kSize && b.score < top.list.back().score) return true;
        b.points = points;
        b.nodes = nodes;
        std::sort(b.nodes.begin(), b.nodes.end());
        top.add(b);
        return true;
      };
      EveryBuild(setup, check).go();
    };
  });
  Top top;
  for (const Top& t : tops)
    for (const Build& b : t.list) top.add(b);

  auto names = [&](const std::vector<int>& nodes) {
    json out = json::array();
    for (const int n : nodes) out.push_back(setup.nodes[static_cast<std::size_t>(n)].id);
    return out;
  };
  auto missing = [](const std::vector<int>& from, const std::vector<int>& in) {
    std::vector<int> out;
    std::set_difference(from.begin(), from.end(), in.begin(), in.end(), std::back_inserter(out));
    return out;
  };
  const Build& best = top.list.at(0);
  Scorer scorer(setup);
  scorer.sum(best.nodes);
  json stats = json::object();
  for (std::size_t i = 0; i < setup.stat_names.size(); ++i) stats[setup.stat_names[i]] = tidy(scorer.sums()[i]);
  json out{{"best_score", tidy(best.score)}, {"proof", complete ? "proven_best" : "best_found"}};
  if (complete) {
    out["builds_checked"] = builds;
  } else {
    const std::int64_t agree = std::count_if(tops.begin(), tops.end(), [&](const Top& t) { return tidy(t.list[0].score) == tidy(best.score); });
    out["builds_checked"] = job.runs * setup.iterations;
    out["searches_that_found_it"] = std::format("{} of {}", agree, job.runs);
    job.warnings.push_back(std::format("more than {} builds are possible, so this is the best build found, not proven to be the best", setup.max_builds));
    if (agree * 4 < job.runs) job.warnings.push_back("few searches agree on the best score: raise iterations or runs, a better build probably exists");
  }
  out["points_used"] = best.points;
  out["budget"] = setup.budget;
  out["stats"] = stats;
  out["build"] = names(best.nodes);
  out["runner_ups"] = json::array();
  for (std::size_t i = 1; i < top.list.size(); ++i)
    out["runner_ups"].push_back({{"score", tidy(top.list[i].score)}, {"points", top.list[i].points},
                                 {"without", names(missing(best.nodes, top.list[i].nodes))}, {"with", names(missing(top.list[i].nodes, best.nodes))}});
  if (job.trace)
    for (const Top& t : tops)
      if (!t.list.empty()) *job.trace << json{{"score", tidy(t.list[0].score)}, {"points", t.list[0].points}, {"build", names(t.list[0].nodes)}}.dump() << "\n";
  return out;
}

}  // namespace

Module skilltree_module() {
  Module m;
  m.name = "skilltree";
  m.summary = "Finds the strongest build in a skill tree within a point budget, scored by your Lua function. Says whether the result is proven best.";
  m.rules = {
      "Start nodes are free and always owned; their stats count. A node can be bought if it is linked to an owned node.",
      "If at most max_builds builds are possible, every one is checked and the answer is proven_best.",
      "Otherwise `runs` independent random searches with `iterations` steps each look for a strong build: best_found, not proven.",
  };
  m.fields = {
      integer("budget", "Points to spend.").range(0, 1e6),
      list("start", "Ids of the start nodes.", text("", "")).range(1, 1000),
      Field(nodes_field()).optional(),
      file("nodes_file", "The same list as JSON, for big trees: [{\"id\": \"a\", \"cost\": 1, \"stats\": {}, \"links\": []}]").optional(),
      table("formulas", "", {
          text("score", std::string("Lua function body, returns the number to maximize. Inputs: ") + kScoreInputs +
                            ". stats.damage is the sum over all owned nodes, points the points spent, has.node_id is true if owned."),
      }),
      integer("max_builds", "Up to this many builds are checked completely.").range(0, 1e9).def(2000000),
      integer("iterations", "Steps per random search. Default: 200 per node, at least 20000.").range(1, 1e9).optional(),
  };
  m.headline = {"/best_score", "/points_used", "/proof"};
  m.default_runs = 16;
  m.check = [](const json& cfg) { const Setup setup = read(cfg); Scorer{setup}; };
  m.run = run;
  return m;
}

}  // namespace simrun
