# Adding a module

First check whether the `custom` module (your own Lua function) is enough. It needs no C++.

A module is one C++ file that describes its fields and has one function that runs it. Checking scenarios, defaults,
`simrun schema`, threads, limits, JSON and `simrun sweep` then work by themselves.

As an example, this adds `dice`: how much do a few dice add up to?

## 1. Write the tests first: `tests/test_dice.cpp`

```cpp
#include "helpers.hpp"

TEST_SUITE_BEGIN("dice");

TEST_CASE("one-sided dice always give 1 each") {
  CHECK(results("module = 'dice'\ncount = 3\nsides = 1")["sum"]["mean"] == 3);
}

TEST_CASE("the same results with 1 thread and many threads") {
  simrun::Options one, many;
  one.threads = 1;
  many.threads = 13;
  CHECK(results("module = 'dice'\ncount = 2", one) == results("module = 'dice'\ncount = 2", many));
}

TEST_CASE("wrong scenarios get clear errors") {
  CHECK(first_error("module = 'dice'\ncount = 0")["field"] == "count");
}

TEST_SUITE_END();
```

Work at least one answer out by hand and test that.

## 2. Write the module: `src/modules/dice.cpp`

```cpp
#include "core/module.hpp"
#include "core/parallel.hpp"
#include "core/rng.hpp"
#include "core/stats.hpp"

namespace simrun {

static json run(Job& job) {
  const std::int64_t count = job.cfg["count"], sides = job.cfg["sides"];
  std::vector<double> sums(static_cast<std::size_t>(job.runs));
  parallel_runs(job.runs, job.threads, [&] {      // called once per thread
    return [&](std::int64_t i) {                  // called once per run
      Rng rng(job.seed, static_cast<std::uint64_t>(i));
      double sum = 0;
      for (std::int64_t k = 0; k < count; ++k) sum += static_cast<double>(rng.between(1, sides));
      sums[static_cast<std::size_t>(i)] = sum;
    };
  });
  if (job.trace)  // details for --trace FILE
    for (std::size_t i = 0; i < sums.size(); ++i) *job.trace << json{{"run", i}, {"sum", sums[i]}}.dump() << "\n";
  return {{"sum", summarize(std::move(sums))}};
}

Module dice_module() {
  Module m;
  m.name = "dice";
  m.summary = "Adds up some dice.";
  m.rules = {"Every side is equally likely."};
  m.fields = {
      integer("count", "How many dice.").range(1, 1000),
      integer("sides", "").range(1, 1000000).def(6),
  };
  m.headline = {"/sum/mean"};
  m.default_runs = 10000;
  m.run = run;
  return m;
}

}  // namespace simrun
```

## 3. Connect it

1. `src/core/module.hpp`: add `Module dice_module();` next to the others.
2. `src/core/module.cpp`: add `dice_module()` to the list.
3. `examples/dice.toml`: a small working scenario with comments. The file name must be the module name.
4. `CMakeLists.txt`: add `dice` to both lists of test suites near the end.

Then run `./build.ps1`. The example is tested automatically.

## Rules that keep results trustworthy

- **Same seed, same answer, any thread count.** Store results by run number, add them up afterwards in run order, and make
  a new `Rng(job.seed, run)` for every run. Never use `std::rand`, the clock, or `std::` distributions.
- **Every number has a limit** (`.range(...)`), so typing mistakes are caught. Fields without `.def(...)` or
  `.optional()` are required.
- **Rules between fields** go into `m.check`: `throw ScenarioError("field.name", "what is wrong", "what is expected")`.
- **Likely mistakes that still run** (a number that nothing reads) can go into `m.hints`, which adds warnings.
  It runs before the simulation and also for `simrun validate`.
- **Things that are not errors but matter** go to `job.warnings`.
- **Keep the answer short.** Details for each run go to `job.trace` (if it is not null), one JSON value per line.
- **Lua formulas:** see `combat.cpp`. Make one `Lua` per thread, `use(rng)` at the start of each run, and compile
  every formula once in `m.check` so mistakes show up early. A `ScriptError` becomes exit code 2 by itself.
- `m.repeats = false` if nothing in the module is random.
