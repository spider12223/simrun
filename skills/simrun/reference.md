# simrun reference

## Commands

```
simrun list
simrun schema <module>
simrun example <module> [--out FILE]
simrun validate <scenario.toml>
simrun run <scenario.toml> [--seed N] [--runs N] [--threads N] [--timeout SEC] [--max-mem MB] [--set PATH=NUMBER] [--json FILE] [--trace FILE]
simrun sweep <scenario.toml> --param path=from:to:step [--param path=value,value,...] [same options as run]
```

Defaults: 60 seconds, 4096 MB, all processor threads. stdout is always one JSON object.
`--json` and `--trace` only replace files that simrun wrote itself.

## Exit codes

| Code | Meaning | What to do |
|---:|---|---|
| 0 | ok | read `results` and `warnings` |
| 1 | scenario or command is wrong | `errors` names the field and what is expected; fix it, validate again |
| 2 | a formula failed while running | the message names the formula and the line |
| 3 | took too long | fewer `--runs`, or a higher `--timeout` |
| 4 | too much memory | fewer `--runs`, or a higher `--max-mem` |
| 5 | simrun crashed | a bug in simrun: keep the scenario and tell the user (https://github.com/spider12223/simrun/issues) |
| 6 | a result is outside its `[[expect]]` range | `errors` names the result, its value and the range |

## Reading results

- `mean` average, `sd` spread, `p5` / `p50` / `p95`: 5%, half, 95% of the runs are below this.
- `..._95pct_range`: the true rate is very likely in this range. If two designs have overlapping ranges, raise `--runs`
  before calling one better. Four times the runs halves the range.
- The same file, seed and program always give the same answer. Try a second seed before trusting a small difference.
- `null`: nothing to measure, for example time to kill when no fight was won.
- Details of every run, step or sweep point: `--trace sim/out.jsonl`, one JSON value per line. It can get big.

## Sweeps

- Paths look like `player.armor`, `boss.phases[0].attack.damage`, `vars.drop_chance`. Only numbers can be swept.
- One parameter gives a table, two give a grid of the module's main result. `--trace` keeps all results of all points.
- `--set path=number` changes a number for one `run` or `sweep`. The answer repeats it under `set`.
- A misspelled path, variable or name in a formula is an error that lists the known names.
- Every point uses the same seed, so differences come from the parameter and not from luck.

## Balance checks in a project's tests

`[[expect]]` turns a scenario into a test. Put it at the end of the file, as often as needed, with `min`, `max` or both:

```toml
[[expect]]
result = "win_rate"     # any number in results; parts joined with a dot, like "time_to_kill_s.mean"
min = 0.55
max = 0.75
```

- `simrun run` ends with exit code 0 if everything holds and 6 if not. `sweep` does not check it.
- The seed is fixed, so the check never fails by chance. Leave room in the range for changes that are fine.
- The scenario is a copy of the game's numbers, and a copy gets old. Let the project's tests write the scenario from the real
  data, or compare the two and fail when they differ.

## Lua formulas

- Bodies of functions, with the inputs listed in `simrun schema`: `damage = "return math.max(1, raw - armor * 0.5)"`
- Allowed: `math`, `string`, `table`, `utf8` and `random()`: 0 to 1, `random(6)`: 1 to 6, `random(a, b)`: a to b.
- Fast dice, one call instead of a loop: `tries(chance, max)`: tries until the first success, at most `max` (pity timers).
  `successes(count, chance)`: how many of `count` tries succeed. `normal(mean, sd)`: bell curve, also for the sum of many
  small random amounts: `count` drops of 50 to 150 gold add up to about `normal(count * 100, 100 * (count / 12) ^ 0.5)`.
- Not allowed: files, os, require, or keeping values between calls (use `local`).
- In a loop that runs millions of times, copy values into locals first (`local chance = vars.drop_chance`): `vars` is
  protected, which makes every look-up slower.
- Built-in rules are faster: the same boss fight ran at 154,000 fights per second with its damage rule in Lua, and at 1.1
  million with the built-in one, with exactly the same results.
- Limits per call: 20 million instructions (`max_instructions` in `custom`) and 64 MB per thread.

## Your own rules: a war between four countries

`custom` calls the function once per run, and one run can be a whole war, a whole match or a whole season: keep the state in tables,
loop over the ticks or turns, and return what you want to know.

```toml
module = "custom"
runs = 10000
seed = 42

[vars]
countries = 4
my_attack_at = 1.2   # country 1 attacks with this many times the enemy's troops
attack_at = 1.2      # the others

[formulas]
run = '''
local n, land, troops = vars.countries, {}, {}
for c = 1, n do land[c], troops[c] = 10, 50 end
local alive, tick = n, 0
while alive > 1 and tick < 2000 do
  tick = tick + 1
  for c = 1, n do
    local enemy = random(n)
    if land[c] > 0 and land[enemy] > 0 and enemy ~= c then
      troops[c] = troops[c] + land[c]
      if troops[c] > (c == 1 and vars.my_attack_at or vars.attack_at) * troops[enemy] then
        local won = random() < troops[c] / (troops[c] + troops[enemy])
        local winner, loser = won and c or enemy, won and enemy or c
        troops[winner], troops[loser] = troops[winner] * 0.8, troops[loser] * 0.4
        land[winner], land[loser] = land[winner] + 1, land[loser] - 1
        if land[loser] == 0 then alive = alive - 1 end
      end
    end
  end
end
return { i_win = alive == 1 and land[1] > 0, ticks = tick, no_winner = alive > 1 }
'''
```

`simrun sweep war.toml --param vars.my_attack_at=0.5,0.8,1,1.2,1.5,2,3` plays 70,000 wars in under a second: country 1 wins 26% when
it plays like the others (four equal sides should each win 25%, so the rules are fair), and most often, 30%, when it waits for 1.5
times the enemy's troops. For waves, the outer loop is the wave. For cards, it is the turn, and the deck is a table.

## Formula copied from the real game

simrun cannot test the real code, but it can test your copy of a formula. Take inputs that cover the edges (zero, very high
armor, odd numbers for rounding), get the expected answers from the real method in the project's own tests, and check the Lua copy
against the same table. `matches.rate` must be 1:

```toml
module = "custom"
runs = 4        # one run per case

[formulas]
run = '''
local cases = { {60, 10}, {1, 100}, {251, 37}, {0, 0} }     -- raw, armor
local expected = { 55, 1, 232.5, 1 }                        -- from the real code
local raw, armor = cases[run + 1][1], cases[run + 1][2]
local damage = math.max(1, raw - armor * 0.5)               -- the Lua copy
return { matches = math.abs(damage - expected[run + 1]) < 1e-6, damage = damage }
'''
```

Common differences in C#: `int / int` cuts off the fraction (`a // b` in Lua for positive numbers), `(int)x` cuts off
(`math.floor(x)` for positive numbers), `float` has about 7 digits while Lua uses `double`, and `Math.Round` rounds .5 to
the nearest even number.

## Per module

- `combat`: one player against one boss. Phases go by the boss's HP. `[rules] armor` picks how armor works: `subtract`
  (each point removes `armor_factor` damage, as in Terraria), `percent`, or `curve` (`armor_half` points halve the damage, as
  in League of Legends with 100). `crit_after_armor`, `spread`, `heal_on_hit`, `regen_per_s` and `boss.enrage` are built in
  too. Dodging is the other side's `hit_chance`. For adds or teams use `custom`.
- `timing`: without a `rotation`, the first usable ability in the list is used, so the list order is the priority.
  A `rotation` repeats in its fixed order and waits when the next ability is not ready.
- `path`: big maps go in a text file (`map_file`). A full 8400 x 2400 world takes seconds. The character is one tile big.
- `skilltree`: read `proof`. `proven_best`: every build was checked. `best_found`: raise `iterations` or `--runs` and see
  if the score still rises. Big trees go in a JSON file (`nodes_file`).
- `physics2d`: keep sizes between 0.1 and 10 units (for example 16 pixels = 1 unit). One projectile per run.
- `beat`: WAV only; convert with `ffmpeg -i song.mp3 song.wav`. One steady tempo. If it warns about half or double tempo,
  set `bpm_min` / `bpm_max` or ask the user which one fits.
- `custom`: return a number, or named numbers and true/false answers. About 100 million Lua instructions per second and
  thread; the other modules are much faster where they fit.

## Speed

A 10,000-fight test takes about 15 milliseconds and 10 million fights a few seconds on 16 threads, so prefer more runs
over guessing. For jobs over a minute set `--timeout`.
