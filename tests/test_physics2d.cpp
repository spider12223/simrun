#include "helpers.hpp"

#include <cmath>

TEST_SUITE_BEGIN("physics2d");

static std::string shot(const std::string& body) { return "module = 'physics2d'\nruns = 1\n" + body; }

TEST_CASE("without gravity a projectile arrives after distance / speed") {
  // From x = 0 with radius 0.1 to the target's left side at 10 - 0.5: 9.4 units at 20 per second = 0.47 s = 28.2 steps.
  json r = results(shot("gravity = [0, 0]\n[projectile]\nspeed = 20\nradius = 0.1\n[target]\nposition = [10, 0]\nsize = [1, 2]"));
  CHECK(r["hit_rate"] == 1);
  CHECK(r["hit_time_s"]["mean"].get<double>() == doctest::Approx(0.47).epsilon(0.05));
  CHECK(r["impact_speed"]["mean"].get<double>() == doctest::Approx(20).epsilon(0.001));
}

TEST_CASE("free flight follows the throwing formula") {
  // 45 degrees, speed 10, gravity 10: back at the start height after 1.41421 s at x = 10, highest point 2.5.
  json r = results(shot("gravity = [0, -10]\ntick_rate = 1000\nmax_time_s = 1.41421\n[projectile]\nspeed = 10\nangle_deg = 45"));
  CHECK(r["end_x"]["mean"].get<double>() == doctest::Approx(10).epsilon(0.005));
  CHECK(std::abs(r["end_y"]["mean"].get<double>()) < 0.05);
  CHECK(r["highest_y"]["mean"].get<double>() == doctest::Approx(2.5).epsilon(0.01));
}

TEST_CASE("knockback sets the target moving, resistance reduces it") {
  const std::string base = "gravity = [0, 0]\nmax_time_s = 2\n[projectile]\nspeed = 20\nmass = 0.000001\nknockback = 5\n[target]\nposition = [3, 0]\nmass = 10\n";
  json full = results(shot(base)), half = results(shot(base + "knockback_resist = 0.5\n")), none = results(shot(base + "knockback_resist = 1\n"));
  CHECK(full["target_speed_after_hit"]["mean"].get<double>() == doctest::Approx(5).epsilon(0.01));
  CHECK(half["target_speed_after_hit"]["mean"].get<double>() == doctest::Approx(2.5).epsilon(0.01));
  CHECK(none["target_moved"]["mean"].get<double>() < 0.01);
  // Hit after about 0.12 s, then 5 per second for the rest of 2 s.
  CHECK(full["target_moved"]["mean"].get<double>() == doctest::Approx(9.4).epsilon(0.02));
}

TEST_CASE("without knockback the hit only passes on momentum") {
  // 1 kg at 10 into 4 kg at rest, no bounce: both move at 2 (momentum 10 = 5 x 2).
  json r = results(shot("gravity = [0, 0]\n[projectile]\nspeed = 10\nmass = 1\nbounce = 0\nremove_on_hit = false\n[target]\nposition = [3, 0]\nmass = 4\nbounce = 0"));
  CHECK(r["target_speed_after_hit"]["mean"].get<double>() == doctest::Approx(2).epsilon(0.05));
}

TEST_CASE("walls block shots, and a bouncy wall reflects them") {
  const std::string wall = "gravity = [0, 0]\nwalls = [{position = [5, 0], size = [1, 10]}]\n[projectile]\nspeed = 20\nbounce = 1\n";
  json blocked = results(shot(wall + "[target]\nposition = [10, 0]"));
  CHECK(blocked["hit_rate"] == 0);
  CHECK(blocked["wall_hits"]["mean"].get<double>() >= 1);
  json behind = results(shot(wall + "[target]\nposition = [-5, 0]"));
  CHECK(behind["hit_rate"] == 1);
}

TEST_CASE("fast small projectiles do not pass through thin walls") {
  json r = results(shot("gravity = [0, 0]\nwalls = [{position = [5, 0], size = [0.05, 10]}]\n[projectile]\nspeed = 390\nradius = 0.05\n[target]\nposition = [50, 0]"));
  CHECK(r["hit_rate"] == 0);
}

TEST_CASE("angle spread: the hit rate matches the angle the target covers") {
  // Target half height 1 (plus radius 0.05) at distance 9.5: +-6.31 degrees of a +-20 degree spread = 31.5%.
  json r = results("module = 'physics2d'\nruns = 4000\ngravity = [0, 0]\n[projectile]\nspeed = 50\nradius = 0.05\nangle_spread_deg = 20\n[target]\nposition = [10, 0]\nsize = [1, 2]");
  CHECK(r["hit_rate"].get<double>() == doctest::Approx(0.315).epsilon(0.1));
}

TEST_CASE("the same results with 1 thread and many threads") {
  const char* text = "module = 'physics2d'\nruns = 600\nseed = 5\nwalls = [{position = [6, -1], size = [20, 0.5]}]\n"
                     "[projectile]\nspeed = 15\nangle_deg = 20\nangle_spread_deg = 15\nspeed_spread = 3\nbounce = 0.6\nknockback = 2\n[target]\nposition = [9, 0.3]";
  simrun::Options one, many;
  one.threads = 1;
  many.threads = 13;
  CHECK(results(text, one) == results(text, many));
}

TEST_CASE("more threads than Box2D has worlds still work") {
  simrun::Options many;
  many.threads = 300;
  CHECK(results("module = 'physics2d'\nruns = 2000\n[projectile]\nspeed = 5", many).contains("end_x"));
}

TEST_CASE("wrong physics scenarios get clear errors") {
  CHECK(first_error(shot("[projectile]\nspeed = 5000"))["field"] == "projectile.speed");
  CHECK(first_error(shot("[projectile]\nspeed = 5\n[target]\nposition = [0, 0]"))["field"] == "target.position");
  CHECK(first_error(shot("walls = [{position = [0, 0], size = [1, 1]}]\n[projectile]\nspeed = 5"))["field"] == "walls[0].position");
}

TEST_SUITE_END();
