---
name: simrun
description: Runs fast, repeatable simulations of game and mod mechanics with the precompiled `simrun` command and a small TOML file, instead of a new Python simulation. Use when a question is about game mechanics and needs many runs or a long simulated time - game or mod simulation, balance, boss fights, win rate, damage, DPS, time to kill, crit and armor formulas, drop rates, loot and pity timers, many-fight tests, cooldowns, buffs and ability rotations, pathfinding and jump limits on tile maps, 2D physics, projectiles and knockback, skill trees and best builds, and BPM, onset or beat detection from a WAV file. Its custom module plays any other rules - wars between many sides, enemy waves, teams, card and turn-based games, economies, queues, project risk. Also when the user says to use simrun for big tests. Not for a project's normal tests, checking that real game code works, website testing, or quick one-off math.
---

# simrun

A command-line program that plays out rules with numbers thousands or millions of times and prints a short JSON answer.
New questions need a small TOML file, no compiling.

**If you can write the rules down, simrun can play them.** Six modules are ready-made. `custom` takes your own rules as one Lua
function with variables, loops and dice: wars between many countries, waves of enemies, teams, card and turn-based games, loot,
economies, queues, project risk. A project that no ready-made module fits is a job for `custom`, not a limit of simrun.

## Asked to "use simrun" in a project, or for its big tests

1. Look for **rules with numbers** in the code and data: health, damage, income, prices, waves, chances, times, the point where an AI
   attacks. There does not have to be an old simulation or test to replace.
2. Take the question whose answer would change one of those numbers, and play it.
3. Fill in this reply:

```
What I'll find out: <the question in the project's own words, and the module>
What I'll change to find the best value: <the numbers to sweep>
What stays with the real project: <crashes, saves, online play, menus: the project's own tests, or the game-tests skill>
```

What stays with other tools: whether the real code works, websites, and one quick formula that you can just calculate.

## Before the first use

Run `simrun list`. If the command is not found, tell the user that simrun is not installed and ask whether to install it. The
steps are in https://github.com/spider12223/simrun#install (one file, no administrator rights). Do not install it unasked.
These instructions need `engine_version` 1.2.0 or newer. An older program does not know `--set` and `[[expect]]`: the same steps
update it.

What it touches: it reads the scenario and the files that the scenario names, and writes only files given with `--out`, `--json`
and `--trace`. It has no network code, and stops a job after 60 seconds or at 4096 MB unless told otherwise. By default it uses
all processor threads for that time (`--threads` lowers it). The user's own permission settings always come first.

## Pick a module

| Module | For |
|---|---|
| `custom` | your own rules: wars, waves, teams, card and turn-based games, loot, economies, queues, risk. Example: "A war between four countries" in [reference.md](reference.md) |
| `combat` | player against a boss: win rate, time to kill, DPS, HP left; phases, three armor rules, crits, random damage, lifesteal, regeneration, enrage |
| `timing` | ability rotations: cooldowns, cast times, buffs, tick by tick |
| `path` | can a character get there, and what is the cheapest way: tile maps, jump limits, flying |
| `skilltree` | strongest build within a point budget |
| `physics2d` | projectiles, bounces, walls, knockback |
| `beat` | BPM, onsets and beat times of a WAV file |

## Steps

1. Read the fields, limits and rules of the model: `simrun schema combat`
2. Copy an example into the project: `simrun example combat --out sim/boss.toml` (it never overwrites a file).
3. Edit it. Take real numbers from the project's code or data files, and say where they come from in `game`, `game_version`
   and `notes`. If a number is a guess, tell the user.
4. Check it: `simrun validate sim/boss.toml`. It also plays 20 trial runs, to find mistakes in formulas.
5. Run it with a fixed seed (in the file, or `--seed 42`): `simrun run sim/boss.toml`
6. To choose a value, sweep it: `simrun sweep sim/boss.toml --param boss.hp=30000:60000:5000`. Give `--param` twice for a grid.
   A list works too: `--param boss.hp=30000,45000`. To change other numbers for one run without editing the file:
   `--set player.armor=40`, as often as needed.
7. Report it in simple words, as described below.

## How to report the result

- Start with the answer and what to do about it, in the user's words: "The last boss is too weak. Give him about 9,000 HP." Then the
  two or three numbers behind it.
- Be as sure as the evidence is. Many runs settle what these numbers and rules lead to, so say that part plainly.
- **Turn a guess into a sweep, not into a warning.** Sweep the guessed number over every value that is realistic. Either the answer
  stays the same, and you can say so ("true for any player from 200 to 600 HP"), or you know the exact value where it changes. Then put
  that in the first sentence ("too weak for players with less than 40 armor"), and ask for that one number.
- Say once, in one sentence, that this is a model of the game and the real game may differ. Name the one missing thing that matters
  most, and any guess that could change the answer.
- If the user also needs to know whether the game's code works (online play, saves, menus, crashes), offer to build or extend the test
  that plays the real game, with the `game-tests` skill, and to put this scenario into it as its balance check (`[[expect]]`, see the
  reference). The two belong together.

## Getting reliable answers

- Runs are cheap: 100,000 boss fights take about a tenth of a second. Do not stop at 100 runs and call a small difference real.
- To compare values, one `sweep` replaces many runs by hand. To find a target, such as a 60% win rate, sweep wide first and then
  narrow.
- Look for a built-in rule in the schema before writing a formula. It is several times faster and already tested. A formula replaces
  the built-in rule.
- In Lua, replace a loop with one roll per try by `tries(chance, max)` or `successes(count, chance)`.
- An error names the field and what is expected, so it is usually one small fix. If it still fails after a few tries, tell the user
  and use whatever works.
- Pass on warnings from the output, for example "best found, not proven" or a possible half or double tempo.
- A missing formula goes in Lua under `[formulas]`. No module fits: write the rules in `custom`.

## What to say about speed

Measured on 16 processor threads: 5 million boss fights in 3.7 seconds. The same in plain Python took about 66 seconds on all cores
and about 9 minutes as a normal one-core script. Other jobs gain less, and the user's computer will differ. simrun speeds up
simulations, not the user's game or app.

Reading results, exit codes, Lua, checking a copied formula, very large jobs: [reference.md](reference.md) in this folder.
