"""Times the two game updates in sim/ against the same simulations in plain Python (sim/check.py) and writes the
"Two game updates" part of BENCHMARKS.md. Takes about a minute.

python bench/updates.py path/to/simrun[.exe]
"""
import json
import os
import pathlib
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).parent.parent
CORES = os.cpu_count()
BOSS, SEASON = "mod_boss_recommended.toml", "game_season_recommended.toml"


def simrun(*args):
    start = time.perf_counter()
    done = subprocess.run([sys.argv[1], *args, "--timeout", "600"], capture_output=True, text=True, cwd=ROOT / "sim")
    assert done.returncode == 0, done.stdout
    return time.perf_counter() - start, json.loads(done.stdout)["results"]


def python(*args):
    return json.loads(subprocess.run([sys.executable, "check.py", *args], capture_output=True, text=True, check=True, cwd=ROOT / "sim").stdout)


def row(job, program, workers, rate, answer, base):
    print(f"{job}, {program}, {workers}: {rate:,.0f} per second, {answer}", file=sys.stderr)
    return f"| {program} | {workers} | {rate:,.0f} | {rate / base:.1f}x | {answer} |"


def compare(job, scenario, runs, methods, answer):
    """methods: (label, arguments for check.py, runs on all cores, runs on one core)"""
    measured = []
    for label, args, many, few in methods:
        for workers, count in ((1, few), (CORES, many)):
            d = python(*args[:1], str(count), f"processes={workers}", *args[1:])
            measured.append((label, workers, d["per_second"], answer(d)))
    for workers, count in ((1, runs // 20), (CORES, runs)):
        seconds, results = simrun("run", scenario, "--runs", str(count), "--threads", str(workers))
        measured.append(("simrun", workers, count / seconds, answer(results)))
    return ["| Program | Cores used | Per second | Speed | Answer |", "|---|---:|---:|---:|---|", *(row(job, *m, measured[0][2]) for m in measured), ""]


def rate(d, name):
    return d[name]["rate"] if isinstance(d[name], dict) else d[name]


def mean(d, name):
    return d[name]["mean"] if isinstance(d[name], dict) else d[name]


boss = compare("boss", BOSS, 5_000_000, [("Python", ("mod", "boss_hp=40000"), 500_000, 40_000)],
               lambda d: f"wins {d['win_rate']:.3f}, {mean(d, 'time_to_kill_s'):.1f} s to kill")
season = compare("season", SEASON, 1_000_000,
                 [("Python, a roll for every kill", ("game", "shard_chance=0.16", "gold_per_elite=100"), 80_000, 6_000),
                  ("Python, same shortcut as simrun", ("game", "shard_chance=0.16", "gold_per_elite=100", "shortcut=1"), 150_000, 15_000)],
                 lambda d: f"{rate(d, 'finished'):.3f} finish")
grid, _ = simrun("sweep", "mod_boss_update.toml", "--param", "boss.hp=36000:60000:4000", "--param", "player.armor=60:90:5")

target = ROOT / "BENCHMARKS.md"
marker, following = "## Two game updates", "## Very large jobs"
text = target.read_text(encoding="utf-8")
before, after = text.split(marker)[0].split(following)[0], text.partition(following)[2]
section = [marker, "", "Two invented but realistic questions, with the scenario files in [sim/](sim). The Python versions were written separately",
           "([sim/check.py](sim/check.py)), and their answers agree. \"Cores used\" counts processor threads. Made by `python bench/updates.py <simrun>`.", "",
           "**How much HP should a new boss have?** Every hit has a hit chance, a crit chance and random damage. One fight is about 450 hits.", "", *boss,
           f"Comparing 49 designs (7 HP values x 7 armor values) with 100,000 fights each took {grid:.1f} seconds.", "",
           "**Which drop rate lets players finish a season?** One run is one player's 90 days: about 8,600 kills and 300 upgrades.", "", *season]
target.write_text(before + "\n".join(section) + "\n" + (following + after if after else ""), encoding="utf-8", newline="\n")
