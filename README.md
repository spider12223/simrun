# simrun

simrun answers questions about game mechanics by playing them out thousands or millions of times.
You write a small text file (a *scenario*), run it, and get a short answer. No programming in C++ and no compiling.

> With these stats, how often does the player beat the boss, and how long does it take?

It works for games, mods, and other projects with chance or many steps in them.

## Try it

```
simrun example combat --out sim/combat.toml     get a working example file
simrun validate sim/combat.toml                 check it for mistakes
simrun run sim/combat.toml                      run it
```

The answer (shortened):

```json
{
  "status": "ok",
  "seed": 42,
  "runs": 10000,
  "results": {
    "win_rate": 0.6753,
    "time_to_kill_s": {"mean":37.5106,"p5":35.6,"p50":37.6,"p95":39.6}
  }
}
```

- `win_rate` 0.6753: the player wins about 68 of 100 fights.
- `mean` is the average. `p5` and `p95`: 5% of the fights are faster than the first number, 5% slower than the second.
- `..._95pct_range`: the true rate is very likely between these two numbers. More `--runs` makes the range smaller.

## What it can simulate

| Module | Question it answers |
|---|---|
| `combat` | Who wins, how fast, with how much HP left? Boss phases, armor, crits, hit chance, lifesteal |
| `timing` | How much damage does an ability rotation do? Cooldowns, cast times, buffs, tick by tick |
| `path` | Can a character get there, and what is the cheapest way? Tile maps, jumping or flying |
| `skilltree` | What is the strongest build for this many points? |
| `physics2d` | Does the projectile hit, and how far is the target knocked back? |
| `beat` | What is the BPM of this WAV file, and when are the beats? |
| `custom` | Anything else: your own short Lua function, called once per run. Drop rates, economies, project risk |

`simrun schema <module>` lists every field with its limits, its default and the exact rules of the model.

## Commands

```
simrun list
simrun schema <module>
simrun example <module> [--out FILE]
simrun validate <scenario.toml>
simrun run <scenario.toml> [--seed N] [--runs N] [--threads N] [--timeout SEC] [--max-mem MB] [--json FILE] [--trace FILE]
simrun sweep <scenario.toml> --param player.attack.crit_chance=0.05:0.50:0.05
```

- `sweep` tries a range of values: from 0.05 to 0.50 in steps of 0.05. Give `--param` twice to combine two ranges.
- `--trace FILE` writes every detail (each run, each step or each sweep point), one JSON value per line.
- `--json FILE` saves a copy of the answer.
- simrun only replaces files that it wrote itself, never your other files.
- Without options: 60 seconds and 4096 MB at most, all processor threads.

Every scenario can also have `game`, `game_version` and `notes`. They are repeated in the answer.

## Your own formulas

Formulas are short pieces of Lua, a simple scripting language:

```toml
[formulas]
damage = "return math.max(1, raw - armor * 0.5)"
```

Scripts are locked in: no files, no internet, no endless loops (20 million instructions per call), at most 64 MB per
thread, and nothing is kept between calls. `random()` uses the scenario's seed.

## Good to know

- **Same file, same seed, same program: same answer**, on one thread or many. Another build (a different compiler or
  system) can differ in the last digits.
- **Results come from a model.** They are as good as the numbers and rules you put in, and the real game may differ.
- The simulation runs in a separate process. If it hangs, eats memory or crashes, you still get a clean answer.

| Exit code | Meaning |
|---:|---|
| 0 | ok |
| 1 | something in the scenario or the command is wrong; the answer names the field |
| 2 | a formula failed while running |
| 3 | took longer than `--timeout` |
| 4 | needed more than `--max-mem` |
| 5 | simrun itself crashed (a bug) |

## Install, update, remove

Windows (needs Visual Studio with C++ and CMake; downloads the libraries the first time):

```
./install.ps1
```

Linux: `./install.sh` (needs a C++20 compiler, CMake 3.25+ and Ninja).

Both build simrun, run all tests, and copy one file to `~/.local/bin`. Run it again to update. To remove simrun, delete
that file. macOS should build too, but has not been tested, and `--max-mem` may not work there.

`./build.ps1` or `./build.sh` only build and test. `./build.ps1 -Preset windows-asan` or `./build.sh unix-asan` build
with sanitizers, which find memory mistakes.

## Known limits

- `path`: the character is one tile big.
- `skilltree`: a node opens when any linked node is owned. For big trees the answer is the best found, not proven best;
  the result says which one it is.
- `beat`: one steady tempo and WAV files only. Songs with quiet notes between the beats can come out at half or double
  tempo; the answer warns when that is likely.
- `physics2d`: one round projectile and one box-shaped target per run.
- The sanitizer build on Windows does not check local variables on the stack; the Linux one does.

Speed measurements are in [BENCHMARKS.md](BENCHMARKS.md). Want a new module? See [docs/ADDING_A_MODULE.md](docs/ADDING_A_MODULE.md).

## Libraries inside

toml++, nlohmann/json, Lua, sol2, doctest and Box2D, all under the MIT license. The license texts are in the build
folder under `_deps` (Lua's is at the end of `src/lua.h`).
