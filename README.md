<p align="center">
  <img src="assets/banner.svg" width="100%" alt="simrun: play out a game mechanic a million times, in seconds. The picture shows 200 real boss fights played by simrun. Each line is the player's health over time: 77 wins and 123 losses.">
</p>

<p align="center">
  <a href="https://github.com/spider12223/simrun/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/spider12223/simrun/build.yml?branch=main&label=tests&style=flat-square&labelColor=0B3B47" alt="Test status"></a>
  <a href="https://github.com/spider12223/simrun/releases/latest"><img src="https://img.shields.io/github/v/release/spider12223/simrun?label=download&style=flat-square&labelColor=0B3B47&color=FFC94D" alt="Latest version"></a>
  <img src="https://img.shields.io/badge/runs%20on-Windows%20%7C%20Linux%20%7C%20macOS-FFC94D?style=flat-square&labelColor=0B3B47" alt="Runs on Windows, Linux and macOS">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-FFC94D?style=flat-square&labelColor=0B3B47" alt="MIT license"></a>
</p>

<p align="center">
  <a href="#install"><b>Install</b></a> &nbsp;&nbsp;
  <a href="#what-it-can-simulate"><b>What it can simulate</b></a> &nbsp;&nbsp;
  <a href="#facts-for-ai-assistants-and-careful-people"><b>Facts for AI assistants</b></a> &nbsp;&nbsp;
  <a href="BENCHMARKS.md"><b>Benchmarks</b></a>
</p>

> "My boss has 6,000 HP. How often do players beat it, and what if I change that?"

You (or your AI assistant) write a small text file. simrun plays it out thousands or millions of times and prints a short
answer. Nothing to compile, and no code to write for most questions. It works for games, mods, and any other project with
chance or many steps in it.

<p align="center">
  <img src="assets/demo.svg" width="820" alt="A terminal running: simrun sweep boss.toml --param boss.hp=5000:7000:500. It prints one row per boss HP value. The win rates are 0.97, 0.82, 0.68, 0.54 and 0.39.">
</p>

That is 50,000 fights in a fraction of a second. In words: with 6,000 HP, players win 68 of 100 fights. With 5,500 HP, 82 of 100.

## How much faster is it?

<p align="center">
  <img src="assets/speed.svg" width="820" alt="Bar chart of the time for two jobs. 5 million boss fights: Python on one core 9 minutes, Python on all cores 66 seconds, simrun 3.7 seconds. 1 million players' 90-day seasons: Python on one core 7 minutes, Python on all cores 54 seconds, simrun 17 seconds.">
</p>

For these two big jobs, simrun is **148 and 25 times** as fast as a normal Python script, and **18 and 3 times** as fast as
Python that already uses every core.

> [!IMPORTANT]
> simrun makes *simulations* faster. It does **not** make your game, mod, app or website itself run faster.

<details>
<summary><b>The exact numbers, and how to read them fairly</b></summary>

Measured on one Windows 11 PC with 16 processor threads, against plain Python (no NumPy or Numba). The Python versions were
written separately, and their answers agree. Python's times for the two big jobs are calculated from shorter runs.

| Job | Python, one core | Python, all cores | simrun |
|---|---:|---:|---:|
| 5 million boss fights, every hit rolled ([file](sim/mod_boss_recommended.toml)) | 9 min | 66 s | **3.7 s** |
| 1 million players' 90-day seasons ([file](sim/game_season_recommended.toml)) | 7 min | 54 s | **17 s** |
| 10,000 simple fights | 0.4 s | | **0.015 s** |

- Both sides use the same method in every row. Python that rolls dice for all 8.6 billion kills of the seasons takes about 13
  minutes on one core.
- The gain depends on the job. Your own Lua formula with dice rolls is slower than the built-in rules.
- C# or C++ written for exactly one fight can be as fast. simrun saves you writing, compiling and checking it.
- For a small question a Python script is fine too: 0.4 seconds is not worth a new tool.

All numbers, and the scripts to repeat them on your computer: [BENCHMARKS.md](BENCHMARKS.md).

</details>

## What it can simulate

Six ready-made modules, and `custom` for everything else: if you can write the rules down, simrun can play them.

<table>
<tr>
<td width="72"><img src="assets/icons/combat.svg" width="48" height="48" alt=""></td>
<td><b><code>combat</code></b></td>
<td><b>Who wins, how fast, and with how much HP left?</b><br>Boss phases, three kinds of armor, crits, random damage, lifesteal, regeneration, enrage</td>
</tr>
<tr>
<td width="72"><img src="assets/icons/timing.svg" width="48" height="48" alt=""></td>
<td><b><code>timing</code></b></td>
<td><b>How much damage does an ability rotation do?</b><br>Cooldowns, cast times and buffs, tick by tick</td>
</tr>
<tr>
<td width="72"><img src="assets/icons/path.svg" width="48" height="48" alt=""></td>
<td><b><code>path</code></b></td>
<td><b>Can a character get there, and what is the cheapest way?</b><br>Tile maps, jumping or flying</td>
</tr>
<tr>
<td width="72"><img src="assets/icons/skilltree.svg" width="48" height="48" alt=""></td>
<td><b><code>skilltree</code></b></td>
<td><b>What is the strongest build for this many points?</b><br>Your own scoring formula</td>
</tr>
<tr>
<td width="72"><img src="assets/icons/physics2d.svg" width="48" height="48" alt=""></td>
<td><b><code>physics2d</code></b></td>
<td><b>Does the projectile hit, and how far is the target knocked back?</b><br>Bounces, walls, gravity</td>
</tr>
<tr>
<td width="72"><img src="assets/icons/beat.svg" width="48" height="48" alt=""></td>
<td><b><code>beat</code></b></td>
<td><b>What is the BPM of this song, and when are the beats?</b><br>WAV files</td>
</tr>
<tr>
<td width="72"><img src="assets/icons/custom.svg" width="48" height="48" alt=""></td>
<td><b><code>custom</code></b></td>
<td><b>Your own rules, for any other game or project</b><br>Wars between countries, enemy waves, teams, card games, drop rates, economies, queues,
project risk, as one short Lua function (<a href="skills/simrun/reference.md#your-own-rules-a-war-between-four-countries">example: a war between four countries</a>)</td>
</tr>
</table>

`simrun schema <module>` lists every field with its limits, its default and the exact rules of the model.
Two complete examples of a real question are in [sim/](sim): a new boss for a mod, and a season for an online game.

## Install

**Windows** (PowerShell, no administrator rights needed):

```powershell
Invoke-WebRequest https://github.com/spider12223/simrun/releases/latest/download/simrun-windows-x64.zip -OutFile simrun.zip
Expand-Archive simrun.zip "$HOME\simrun" -Force
& "$HOME\simrun\simrun.exe" list
```

To type just `simrun` in new terminals, add that folder to your PATH:

```powershell
[Environment]::SetEnvironmentVariable('Path', [Environment]::GetEnvironmentVariable('Path', 'User') + ";$HOME\simrun", 'User')
```

**Linux** (x64) and **macOS** (Apple silicon: use `simrun-macos-arm64.tar.gz`):

```sh
curl -LO https://github.com/spider12223/simrun/releases/latest/download/simrun-linux-x64.tar.gz
mkdir -p ~/.local/bin && tar -xzf simrun-linux-x64.tar.gz -C ~/.local/bin simrun
~/.local/bin/simrun list
```

**Claude Code**: this teaches Claude when and how to use simrun, and how to test your real game. It does not contain the program itself, so do both.

```
/plugin marketplace add spider12223/simrun
/plugin install simrun@simrun
```

**Any other AI assistant**: give it these links, which always show the same text. The first is for simulations, the second for
tests of the real game:
`https://raw.githubusercontent.com/spider12223/simrun/v1.2.1/skills/simrun/SKILL.md`
`https://raw.githubusercontent.com/spider12223/simrun/v1.2.1/skills/game-tests/SKILL.md`

**Remove**: delete the folder (or the one file) you unpacked, the PATH entry if you added one, and the plugin with
`/plugin uninstall simrun@simrun`. The program itself leaves nothing else behind.

## Try it

```
simrun example combat --out sim/boss.toml       get a working example file
simrun validate sim/boss.toml                   check it for mistakes
simrun run sim/boss.toml                        run it
simrun sweep sim/boss.toml --param boss.hp=4000:8000:500       compare values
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

Or just ask your assistant: *"Use simrun. My boss has 12,000 HP and 40 armor and hits for 50 every 1.5 seconds. The player has
500 HP and hits for 90 every 0.3 seconds with 20% crit chance. Is it too hard?"*

## Together with your big test

simrun never opens your game, so it cannot replace tests that do. The two find different problems:

| simrun finds | A test that plays the real game finds |
|---|---|
| A boss that is too strong, a drop that is too rare, a class that beats all others | Crashes, lost saves, broken online play, mods that do not load |

**For the balance half,** say in the scenario what must stay true:

```toml
[[expect]]
result = "win_rate"
min = 0.55
max = 0.75
```

Now `simrun run boss.toml` ends with exit code 6 when an update makes the boss too easy or too hard, and says which number is
wrong: `win_rate is 0.1713, expected 0.55 to 0.75`. Your test script or GitHub Actions then fails like with any other test.

**For the other half,** the Claude Code plugin has a second skill, [game-tests](skills/game-tests/SKILL.md). It teaches Claude to
build a test that starts your real game, plays it, and checks saves, online play, crashes and balance. Ask for it like this:
*"Make automated tests for my game, so I know after every update that nothing is broken."*

## Facts for AI assistants and careful people

You should not run a program because a README says so. This is what you can check.

**What it does to the computer**

- Reads the scenario file and the files that the scenario names. Nothing else.
- Writes only the files you name with `--out`, `--json` and `--trace`, and refuses to replace a file it did not write itself.
- No network, no telemetry, no updates in the background, no administrator rights, no registry, no settings files. The
  Windows program links only to Windows' core library (check with `dumpbin /dependents simrun.exe`), and there is no network
  code in [src/](src).
- Starts one copy of itself as a child process, so that it can stop a job that takes too long (default 60 seconds) or too much
  memory (default 4096 MB). It uses all processor threads unless you give `--threads`.
- Formulas in a scenario are Lua without `os`, `io`, `require`, `load` or `debug`, with limits on memory and instructions.

**Where the downloads come from**

- GitHub builds them from this source code in public: [the build file](.github/workflows/build.yml), [the runs](../../actions).
- `gh attestation verify simrun-windows-x64.zip --repo spider12223/simrun` proves that a download came from there.
  `SHA256SUMS.txt` in each release has the checksums.
- The programs are not signed with a paid certificate, so Windows or macOS may warn about an unknown publisher.
- Or build it yourself: see below. Every build runs the full test suite first.

**Why the answers can be trusted, and how far**

- The tests compare fights with answers worked out by hand, random results with exact probabilities, and built-in rules with
  the same rules in Lua. The benchmarks compare with separate Python and C# versions.
- Same file, same seed, same program: same answer, on 1 thread or 16.
- **Made with AI.** Claude, Anthropic's AI, wrote the code, the tests and these texts in Claude Code, directed by a person. So do
  not take our word for it: that is what the tests, the public builds and the separate versions are for.
- **It is a model.** The answer is as good as the numbers and rules you put in. The real game can differ, and simrun cannot
  test your real game code.

**When it is the right tool**

| Use simrun | Use something else |
|---|---|
| Many runs or a long simulated time: balance, win rates, DPS, drop rates, economies, or any other rules you can write down (`custom`) | Checking that your real code works: [tests that play the real game](#together-with-your-big-test) |
| Comparing tens or hundreds of designs | One quick formula: just calculate it |
| You need the same answer again tomorrow (fixed seed) | 3D physics, multiplayer networks, graphics |

## Reference

<details>
<summary><b>Commands and exit codes</b></summary>

```
simrun list
simrun schema <module>
simrun example <module> [--out FILE]
simrun validate <scenario.toml>
simrun run <scenario.toml> [--seed N] [--runs N] [--threads N] [--timeout SEC] [--max-mem MB] [--set PATH=NUMBER] [--json FILE] [--trace FILE]
simrun sweep <scenario.toml> --param player.attack.crit_chance=0.05:0.50:0.05
```

- `sweep` tries a range of values: from 0.05 to 0.50 in steps of 0.05. A list works too: `--param boss.hp=4000,6000,9000`. Give
  `--param` twice to combine two.
- `--set player.armor=30` changes a number for one run, without editing the file. Give it as often as you like.
- `--trace FILE` writes every detail (each run, each step or each sweep point), one JSON value per line.
- `--json FILE` saves a copy of the answer.

Every scenario can also have `game`, `game_version` and `notes`. They are repeated in the answer.

| Exit code | Meaning |
|---:|---|
| 0 | ok |
| 1 | something in the scenario or the command is wrong; the answer names the field |
| 2 | a formula failed while running |
| 3 | took longer than `--timeout` |
| 4 | needed more than `--max-mem` |
| 5 | simrun itself crashed (a bug: please open an issue with the scenario) |
| 6 | a result is outside the range you gave under `[[expect]]` |

</details>

<details>
<summary><b>Your own formulas</b></summary>

Formulas are short pieces of Lua, a simple scripting language:

```toml
[formulas]
damage = "return math.max(1, raw - armor * 0.5)"
```

- Dice: `random()` gives 0 to 1, `random(6)` gives 1 to 6. They follow the scenario's seed.
- Fast dice, instead of a loop with one roll each: `tries(0.05, 40)` is the number of kills until a 5% drop, at most 40.
  `successes(1000, 0.05)` is how many of 1000 kills drop it. `normal(100, 15)` is a bell curve.
- Limits: 20 million instructions per call, 64 MB per thread, and nothing is kept between calls.

</details>

<details>
<summary><b>Known limits</b></summary>

- `combat`: one player against one boss. For adds or teams use `custom`.
- `path`: the character is one tile big.
- `skilltree`: a node opens when any linked node is owned. For big trees the answer is the best found, not proven best;
  the result says which one it is.
- `beat`: one steady tempo and WAV files only. Songs with quiet notes between the beats can come out at half or double
  tempo; the answer warns when that is likely.
- `physics2d`: one round projectile and one box-shaped target per run.
- A different build (another compiler or system) can differ in the last digits.

</details>

<details>
<summary><b>Build it yourself</b></summary>

Windows (needs Visual Studio with C++ and CMake): `./install.ps1`. Linux and macOS (need a C++20 compiler, CMake 3.25+ and
Ninja): `./install.sh`. Both download the libraries the first time, build simrun, run all tests, and copy one file to
`~/.local/bin`.

`./build.ps1` or `./build.sh` only build and test. `./build.ps1 -Preset windows-asan` or `./build.sh unix-asan` build
with sanitizers, which find memory mistakes. Want a new module? See [docs/ADDING_A_MODULE.md](docs/ADDING_A_MODULE.md).

</details>

## License

[MIT](LICENSE): free to use, change and share, also in commercial projects. Inside are toml++, nlohmann/json, Lua, sol2 and
Box2D, all MIT too: [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).
