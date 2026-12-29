---
name: game-tests
description: Use when a game or mod needs automated tests of the real thing - a big test, end-to-end or integration tests, a test harness, a check to run after every update, "make sure nothing is broken", or testing online play, saves, loading mods, menus, crashes and freezes without playing by hand. Also when simrun was asked for but the question is whether the game's code works.
---

# Tests that play the real game

These tests start the real game, play it, and read what happens. Calling the game's functions from a test is faster and fine as an
extra, but it misses what goes wrong between the parts: starting, saving, loading, online play.

Look for tests the project already has, and extend them.

## Start it safely

- Start the real program as its own process, from a copy with its own save folder and network port. The user's saves, settings and
  running game are never touched. Stop only processes that the test started.
- Steer it with the first of these that exists: the engine's own test tool (table below), a command line, console or dedicated
  server, or a small test mode in the game. Ask the user before adding a test mode. Clicking on screenshots is the last choice.
- Wait for a line of text or an event, never for a fixed time, and give every wait a limit.

## The parts of a big test

Put this list at the top of the test file before you write the first test, and fill it in as you go:

```
Whole game:
Saves:
Chance:
Online:
Bad input:
Crash and freeze:
Balance:
```

After each colon comes the name of a test, "not in this game", or "<tool> is not installed". The work is done when every line is
filled in, and the same list goes into the reply. Balance is on it because a boss who suddenly kills everyone is as broken as a crash.

| Part | What the test does |
|---|---|
| Whole game | Plays every level, class or map from start to end, and one step past the end |
| Saves | Changes **every** value that a player has, saves, starts the game again, loads and compares every value. Take the list from the player's data in the code, not from the save file: a value that is missing in the save file is the bug to find |
| Chance | Repeats everything random often enough to see a 1 in 100 problem: 500 times or more |
| Online | Two real copies of the game with a connection between them that loses and delays messages. Both sides must end up with the same state. Includes leaving and joining again |
| Bad input | Typing mistakes, a missing or broken save file, a broken mod |
| Crash and freeze | Every test fails on an error text, a wrong exit code or no answer within the limit, and keeps the log |
| Balance | How often a player wins the hardest fight, or the whole game, stays in a range. See below |

## The balance test

Write a [simrun](https://github.com/spider12223/simrun) scenario for the fight with the simrun skill, and give it the range that is
fine today:

```toml
[[expect]]
result = "win_rate"
min = 0.55
max = 0.75
```

The test runs it with the numbers from the game's own data, so a changed number in the game reaches it. Exit code 6 means that the
result left the range:

```python
def test_balance(self):
    boss = game.BOSSES["king"]
    run = subprocess.run(["simrun", "run", "sim/king.toml", "--set", f"boss.hp={boss['hp']}"], capture_output=True, text=True)
    self.assertEqual(run.returncode, 0, run.stdout)
```

If the tests play whole fights anyway, compare how many of those are won with simrun's answer. A big difference means that the
scenario no longer follows the game's rules. Tell the user today's number and ask if it is the difficulty they want.

## Prove that it works

A test that has never failed proves nothing. In a copy of the game, break one thing for each part (drop a value from the save, lose
one message) and see that part fail.

A test that fails only sometimes has found something. Run it 20 times and report "fails 3 of 20". Do not hide it with an automatic
retry.

## Keep it quick

- One command runs everything, and ends with a non-zero exit code if something failed.
- Tests with their own folder and port can run side by side. If starting the game is slow, start it once for many tests.
- If the whole run takes more than a few minutes, add a quick group for every change.

## Report

First what is broken, as a player would notice it ("your armor is gone after loading"), then how to run the tests, then the list of
parts and what the tests do not cover. Ask before fixing the game itself.

## Engines

From the official pages, read in December 2026. Check the page for the project's version.

| Engine | Without a person |
|---|---|
| [Godot](https://docs.godotengine.org/en/stable/tutorials/editor/command_line_tutorial.html) | `godot --headless --path <project> -s <script.gd>`; the script inherits SceneTree or MainLoop |
| [Unity](https://docs.unity3d.com/Packages/com.unity.test-framework@1.4/manual/reference-command-line.html) | `Unity -runTests -batchmode -projectPath <project> -testPlatform PlayMode -testResults results.xml` |
| [Unreal](https://dev.epicgames.com/documentation/en-us/unreal-engine/run-automation-tests-in-unreal-engine) | `-ExecCmds="Automation RunTest <names>;Quit" -ReportExportPath="<folder>"` |
| [Minecraft Fabric](https://docs.fabricmc.net/develop/automatic-testing) | `gradlew build` runs the server game tests, `gradlew runClientGameTest` the client ones |
| [Minecraft NeoForge](https://docs.neoforged.net/docs/misc/gametest) | `gradlew runGameTestServer`; the exit code is the number of failed required tests |
| [Terraria tModLoader](https://github.com/tModLoader/tModLoader/wiki/Command-Line) | a dedicated server with `-config <file>`, and `-tmlsavedirectory` and `-modpath` for its own folders |
