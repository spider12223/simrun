#include "core/module.hpp"
#include "core/parallel.hpp"
#include "core/rng.hpp"
#include "core/stats.hpp"

#include <box2d/box2d.h>

#include <format>
#include <mutex>
#include <numbers>
#include <optional>

namespace simrun {
namespace {

constexpr double kDegrees = std::numbers::pi / 180;
constexpr float kMaxSpeed = 400;  // Box2D's own limit

struct Box {
  b2Vec2 position{}, half{};
  double angle = 0;
  float bounce = 0, friction = 0;
};
struct Target {
  Box box;
  float mass, gravity_scale;
  double knockback_resist;
  bool fixed;
};
struct Setup {
  b2Vec2 gravity{};
  double tick_rate = 60;
  int substeps = 4;
  std::int64_t steps = 0;
  b2Vec2 position{};
  double speed = 0, angle = 0, angle_spread = 0, speed_spread = 0, knockback = 0;
  float radius = 0, mass = 0, bounce = 0, friction = 0, gravity_scale = 1;
  bool remove_on_hit = true;
  std::optional<Target> target;
  std::vector<Box> walls;
};

b2Vec2 vec(const json& v) { return {v[0].get<float>(), v[1].get<float>()}; }

Box read_box(const json& b) {
  const b2Vec2 size = vec(b["size"]);
  return {vec(b["position"]), {size.x / 2, size.y / 2}, b.value("angle_deg", 0.0) * kDegrees, b["bounce"], b["friction"]};
}

// Does a circle touch a (turned) box?
bool touches(b2Vec2 centre, float radius, const Box& box) {
  const double dx = centre.x - box.position.x, dy = centre.y - box.position.y;
  const double c = std::cos(box.angle), s = std::sin(box.angle);
  const double x = std::max(0.0, std::abs(c * dx + s * dy) - box.half.x), y = std::max(0.0, std::abs(c * dy - s * dx) - box.half.y);
  return x * x + y * y <= double{radius} * radius;
}

Setup read(const json& cfg) {
  Setup s;
  const json& p = cfg["projectile"];
  s.gravity = vec(cfg["gravity"]);
  s.tick_rate = cfg["tick_rate"];
  s.substeps = cfg["substeps"];
  s.steps = std::max<std::int64_t>(1, std::llround(cfg["max_time_s"].get<double>() * s.tick_rate));
  s.position = vec(p["position"]);
  s.speed = p["speed"];
  s.speed_spread = p["speed_spread"];
  s.angle = p["angle_deg"].get<double>() * kDegrees;
  s.angle_spread = p["angle_spread_deg"].get<double>() * kDegrees;
  s.knockback = p["knockback"];
  s.radius = p["radius"];
  s.mass = p["mass"];
  s.bounce = p["bounce"];
  s.friction = p["friction"];
  s.gravity_scale = p["gravity_scale"];
  s.remove_on_hit = p["remove_on_hit"];
  if (s.speed + s.speed_spread > kMaxSpeed)
    throw ScenarioError("projectile.speed_spread", std::format("makes speeds up to {}", tidy(s.speed + s.speed_spread)), std::format("speed + speed_spread of at most {}", kMaxSpeed));
  if (cfg.contains("target")) {
    const json& t = cfg["target"];
    s.target = Target{read_box(t), t["mass"], t["gravity_scale"], t["knockback_resist"], t["fixed"]};
    if (touches(s.position, s.radius, s.target->box)) throw ScenarioError("target.position", "the target touches the projectile's start", "some space between them");
  }
  for (const json& w : cfg["walls"]) {
    s.walls.push_back(read_box(w));
    if (touches(s.position, s.radius, s.walls.back()))
      throw ScenarioError(std::format("walls[{}].position", s.walls.size() - 1), "the wall touches the projectile's start", "some space between them");
  }
  return s;
}

struct Shot {
  bool hit = false;
  double hit_time = 0, impact_speed = 0, target_speed = 0, target_moved = 0, end_x = 0, end_y = 0, highest = 0;
  std::int64_t wall_hits = 0;
};

// A Box2D world of its own for every run, so runs can never influence each other.
class World {
 public:
  explicit World(b2Vec2 gravity) {
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity = gravity;
    def.maximumLinearSpeed = 2 * kMaxSpeed;
    def.workerCount = 1;
    const std::lock_guard lock(mutex());  // creating and destroying worlds is not thread safe
    id = b2CreateWorld(&def);
    if (!b2World_IsValid(id)) throw std::runtime_error("Box2D could not create a world");
  }
  ~World() {
    const std::lock_guard lock(mutex());
    b2DestroyWorld(id);
  }
  World(const World&) = delete;
  World& operator=(const World&) = delete;
  b2WorldId id;

 private:
  static std::mutex& mutex() {
    static std::mutex m;
    return m;
  }
};

b2BodyId add_box(b2WorldId world, const Box& box, b2BodyType type, float mass, float gravity_scale) {
  b2BodyDef body = b2DefaultBodyDef();
  body.type = type;
  body.position = box.position;
  body.rotation = b2MakeRot(static_cast<float>(box.angle));
  body.gravityScale = gravity_scale;
  body.motionLocks.angularZ = true;  // game characters stay upright
  const b2BodyId id = b2CreateBody(world, &body);
  b2ShapeDef shape = b2DefaultShapeDef();
  shape.density = mass / (4 * box.half.x * box.half.y);
  shape.material.restitution = box.bounce;
  shape.material.friction = box.friction;
  shape.enableContactEvents = true;
  const b2Polygon polygon = b2MakeBox(box.half.x, box.half.y);
  b2CreatePolygonShape(id, &shape, &polygon);
  return id;
}

Shot shoot(const Setup& s, std::uint64_t seed, std::int64_t run, std::ostream* log = nullptr) {
  Rng rng(seed, static_cast<std::uint64_t>(run));
  const double angle = s.angle + rng.uniform(-1, 1) * s.angle_spread;
  const double speed = std::max(0.0, s.speed + rng.uniform(-1, 1) * s.speed_spread);

  const World world(s.gravity);
  for (const Box& wall : s.walls) add_box(world.id, wall, b2_staticBody, 1, 1);
  b2BodyId target = b2_nullBodyId;
  if (s.target) target = add_box(world.id, s.target->box, s.target->fixed ? b2_staticBody : b2_dynamicBody, s.target->mass, s.target->gravity_scale);

  b2BodyDef body = b2DefaultBodyDef();
  body.type = b2_dynamicBody;
  body.position = s.position;
  body.linearVelocity = {static_cast<float>(speed * std::cos(angle)), static_cast<float>(speed * std::sin(angle))};
  body.gravityScale = s.gravity_scale;
  body.isBullet = true;  // never skip through thin things
  b2BodyId projectile = b2CreateBody(world.id, &body);
  b2ShapeDef shape = b2DefaultShapeDef();
  shape.density = static_cast<float>(s.mass / (std::numbers::pi * s.radius * s.radius));
  shape.material.restitution = s.bounce;
  shape.material.friction = s.friction;
  shape.enableContactEvents = true;
  const b2Circle circle{{0, 0}, s.radius};
  b2CreateCircleShape(projectile, &shape, &circle);

  Shot shot;
  shot.highest = s.position.y;
  const float dt = static_cast<float>(1 / s.tick_rate);
  bool flying = true;
  auto note = [&] {
    const b2Vec2 at = b2Body_GetPosition(projectile);
    shot.end_x = at.x;
    shot.end_y = at.y;
    shot.highest = std::max(shot.highest, double{at.y});
  };
  for (std::int64_t step = 1; step <= s.steps; ++step) {
    const b2Vec2 before = flying ? b2Body_GetLinearVelocity(projectile) : b2Vec2{};
    const b2Vec2 target_before = s.target ? b2Body_GetLinearVelocity(target) : b2Vec2{};
    b2World_Step(world.id, dt, s.substeps);
    const double time = static_cast<double>(step) / s.tick_rate;
    if (flying) note();
    const b2ContactEvents events = b2World_GetContactEvents(world.id);
    bool struck = false;
    for (int i = 0; i < events.beginCount && flying; ++i) {
      const b2BodyId a = b2Shape_GetBody(events.beginEvents[i].shapeIdA), b = b2Shape_GetBody(events.beginEvents[i].shapeIdB);
      if (!B2_ID_EQUALS(a, projectile) && !B2_ID_EQUALS(b, projectile)) continue;
      const b2BodyId other = B2_ID_EQUALS(a, projectile) ? b : a;
      if (s.target && B2_ID_EQUALS(other, target)) struck = true;
      else ++shot.wall_hits;
    }
    if (struck) {
      const b2Vec2 relative = b2Sub(before, target_before);
      if (!s.target->fixed) {
        const float push = static_cast<float>(s.knockback * (1 - s.target->knockback_resist));
        b2Body_SetLinearVelocity(target, b2MulAdd(b2Body_GetLinearVelocity(target), push, b2Normalize(relative)));
        b2Body_SetAwake(target, true);
      }
      if (!shot.hit) {
        shot.hit = true;
        shot.hit_time = time;
        shot.impact_speed = b2Length(relative);
        shot.target_speed = b2Length(b2Body_GetLinearVelocity(target));
      }
      if (s.remove_on_hit) {
        b2DestroyBody(projectile);
        flying = false;
      }
    }
    if (log) {
      json line{{"t", tidy(time)}, {"hit", struck}};
      if (flying) line["projectile"] = {tidy(shot.end_x), tidy(shot.end_y)};
      if (s.target) line["target"] = {tidy(b2Body_GetPosition(target).x), tidy(b2Body_GetPosition(target).y)};
      *log << line.dump() << "\n";
    }
    if (b2World_GetAwakeBodyCount(world.id) == 0) break;  // everything rests, nothing can change any more
  }
  if (s.target) shot.target_moved = b2Distance(b2Body_GetPosition(target), s.target->box.position);
  return shot;
}

json run(Job& job) {
  const Setup setup = read(job.cfg);
  Records<Shot> records(job.runs);
  // Box2D allows 128 worlds at the same time.
  parallel_runs(job.runs, std::min(job.threads, 100u), [&] { return [&](std::int64_t i) { records[i] = shoot(setup, job.seed, i); }; });
  const std::span<const Shot> shots = records.all();
  if (job.trace) {
    shoot(setup, job.seed, 0, job.trace);  // run 0 step by step, then one line per run
    for (std::size_t i = 0; i < shots.size(); ++i)
      *job.trace << json{{"run", i}, {"hit", shots[i].hit}, {"hit_time_s", tidy(shots[i].hit_time)}, {"end", {tidy(shots[i].end_x), tidy(shots[i].end_y)}},
                         {"target_moved", tidy(shots[i].target_moved)}}.dump() << "\n";
  }
  auto all = [](const Shot&) { return true; };
  auto hit = [](const Shot& s) { return s.hit; };
  json out = json::object();
  if (setup.target) {
    const std::int64_t hits = std::count_if(shots.begin(), shots.end(), hit);
    out["hit_rate"] = tidy(static_cast<double>(hits) / static_cast<double>(job.runs));
    out["hit_rate_95pct_range"] = rate_range(hits, job.runs);
    out["hit_time_s"] = summarize_where(shots, hit, [](const Shot& s) { return s.hit_time; });
    out["impact_speed"] = summarize_where(shots, hit, [](const Shot& s) { return s.impact_speed; });
    out["target_speed_after_hit"] = summarize_where(shots, hit, [](const Shot& s) { return s.target_speed; });
    out["target_moved"] = summarize_where(shots, all, [](const Shot& s) { return s.target_moved; });
    if (hits == 0) job.warnings.push_back("the projectile never hit the target");
  }
  out["wall_hits"] = summarize_where(shots, all, [](const Shot& s) { return static_cast<double>(s.wall_hits); });
  out["end_x"] = summarize_where(shots, all, [](const Shot& s) { return s.end_x; });
  out["end_y"] = summarize_where(shots, all, [](const Shot& s) { return s.end_y; });
  out["highest_y"] = summarize_where(shots, all, [](const Shot& s) { return s.highest; });
  return out;
}

}  // namespace

Module physics2d_module() {
  auto pair = [](const char* name, const char* help, double low, double high) { return list(name, help, number("", "").range(low, high)).range(2, 2); };
  const Field position = pair("position", "[x, y] of the centre. y points up.", -1e5, 1e5);
  const Field size = pair("size", "[width, height].", 0.01, 1e5);
  const Field bounce = number("bounce", "0 = none, 1 = full. The bouncier of two objects counts.").range(0, 1).def(0);
  const Field friction = number("friction", "").range(0, 10).def(0.3);
  const Field gravity_scale = number("gravity_scale", "0 = ignores gravity.").range(-100, 100).def(1);
  Module m;
  m.name = "physics2d";
  m.summary = "2D projectiles with gravity, walls, bounces and knockback on a target, using Box2D with a fixed timestep. Hit rate, hit time, distances.";
  m.rules = {
      "Units are up to you, but Box2D is most accurate for objects 0.1 to 10 units big. For pixel games divide by the tile size (Terraria: 16 pixels = 1 unit).",
      "One round projectile per run. Angle and speed are drawn evenly from their value +- their spread.",
      "On a hit the target gets the projectile's momentum, plus knockback * (1 - knockback_resist) as extra speed in the flight direction.",
      "The target never rotates. With gravity it falls unless a wall is below it, gravity_scale is 0 or fixed is true.",
      "hit_time_s is rounded up to the next step of 1 / tick_rate seconds.",
  };
  m.fields = {
      pair("gravity", "[x, y] in units per second squared.", -1e5, 1e5).def({0.0, -10.0}),
      number("tick_rate", "Physics steps per second.").range(1, 10000).def(60),
      integer("substeps", "More = more accurate collisions.").range(1, 100).def(4),
      number("max_time_s", "").range(0.001, 3600).def(5),
      table("projectile", "", {
          Field(position).def({0.0, 0.0}), number("speed", "Units per second.").range(0, kMaxSpeed), number("speed_spread", "").range(0, kMaxSpeed).def(0),
          number("angle_deg", "0 = right, 90 = up.").range(-360, 360).def(0), number("angle_spread_deg", "").range(0, 180).def(0),
          number("radius", "").range(0.01, 1000).def(0.1), number("mass", "").range(1e-6, 1e9).def(1), bounce, friction, gravity_scale,
          number("knockback", "Extra speed given to the target.").range(0, kMaxSpeed).def(0), boolean("remove_on_hit", "Disappears when it hits the target.").def(true)}),
      table("target", "Leave out to only study the flight.", {
          position, Field(size).def({1.0, 2.0}), number("mass", "").range(1e-6, 1e9).def(10), bounce, friction, gravity_scale,
          number("knockback_resist", "0 = full knockback, 1 = none.").range(0, 1).def(0), boolean("fixed", "Cannot be moved.").def(false)}).optional(),
      list("walls", "Solid boxes that never move: floors, walls, ramps.", table("", "", {
          position, size, number("angle_deg", "").range(-360, 360).def(0), bounce, friction})).range(0, 10000).def(json::array()),
  };
  m.headline = {"/hit_rate", "/hit_time_s/mean", "/target_moved/mean", "/end_x/mean"};
  m.default_runs = 1000;
  m.check = [](const json& cfg) { read(cfg); };
  m.run = run;
  return m;
}

}  // namespace simrun
