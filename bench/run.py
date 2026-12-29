"""Compares simrun with the same simulation in Python and C#, and writes BENCHMARKS.md.

python bench/run.py path/to/simrun[.exe]
Every program is timed from start to finish (including its start-up), one at a time, best of 3.
"""
import json
import math
import os
import pathlib
import platform
import re
import subprocess
import sys
import tempfile
import time
import tomllib

HERE = pathlib.Path(__file__).parent
SIMRUN = sys.argv[1]
CORES = os.cpu_count()
text = (HERE.parent / "examples" / "combat.toml").read_text(encoding="utf-8")
builtin_text = text.split("[formulas]")[0]
# Same answers, but the formula depends on the boss's HP, which is different at every hit.
changing_text = text.replace("raw - armor * 0.5)", "raw - armor * 0.5 + target_hp_pct * 0)")
assert changing_text != text
certain_text = re.sub(r"hit_chance = [\d.]+", "hit_chance = 1.0", re.sub(r"crit_chance = [\d.]+", "crit_chance = 0.0", text))
tmp = pathlib.Path(tempfile.mkdtemp(prefix="simrun_bench_"))


def save(name, toml_text):
    (tmp / f"{name}.toml").write_text(toml_text, encoding="utf-8")
    (tmp / f"{name}.json").write_text(json.dumps(tomllib.loads(toml_text)), encoding="utf-8")


for name, toml_text in {"lua": text, "builtin": builtin_text, "changing": changing_text, "certain": certain_text}.items():
    save(name, toml_text)
subprocess.run(["dotnet", "build", str(HERE / "csharp"), "-c", "Release", "-o", str(tmp / "cs"), "-v", "q", "--nologo"],
               check=True, stdout=subprocess.DEVNULL)


def python(name, runs, workers):
    return [sys.executable, str(HERE / "combat.py"), str(tmp / f"{name}.toml"), str(runs), str(workers)]


def csharp(name, runs, workers):
    return ["dotnet", str(tmp / "cs" / "bench.dll"), str(tmp / f"{name}.json"), str(runs), str(workers)]


def simrun(name, runs, workers):
    return [SIMRUN, "run", str(tmp / f"{name}.toml"), "--runs", str(runs), "--threads", str(workers), "--max-mem", "16000"]


def answers(command):
    out = json.loads(subprocess.run(command, check=True, capture_output=True, text=True).stdout)
    if "results" in out:
        r = out["results"]
        out = {"win_rate": r["win_rate"], "time_to_kill_s": (r["time_to_kill_s"] or {}).get("mean"),
               "player_dps": r["player_dps"]["mean"], "hp_left_on_win": (r["hp_left_on_win"] or {}).get("mean")}
    return out


def timed(command):
    best = math.inf
    for _ in range(3):
        start = time.perf_counter()
        out = answers(command)
        best = min(best, time.perf_counter() - start)
    return best, out


rows = [
    ("Python 3 (one core)", python, "lua", 20_000, 1),
    (f"Python 3 ({CORES} processes)", python, "lua", 200_000, CORES),
    ("C# .NET (one thread)", csharp, "lua", 500_000, 1),
    (f"C# .NET ({CORES} threads)", csharp, "lua", 5_000_000, CORES),
    ("simrun, Lua formula (one thread)", simrun, "lua", 100_000, 1),
    (f"simrun, Lua formula ({CORES} threads)", simrun, "lua", 1_000_000, CORES),
    ("simrun, built-in formula (one thread)", simrun, "builtin", 500_000, 1),
    (f"simrun, built-in formula ({CORES} threads)", simrun, "builtin", 5_000_000, CORES),
    (f"simrun, Lua formula with ever-changing inputs ({CORES} threads)", simrun, "changing", 500_000, CORES),
]
measured = []
for label, make, name, runs, workers in rows:
    seconds, out = timed(make(name, runs, workers))
    measured.append((label, runs, seconds, runs / seconds, out))
    print(f"{label:62} {runs:>9} fights {seconds:8.3f} s {runs / seconds:>12,.0f} fights/s  win rate {out['win_rate']:.4f}", file=sys.stderr)
small = {label: timed(make("lua", 10_000, w))[0] for label, make, w in
         (("Python 3 (one core)", python, 1), (f"C# .NET ({CORES} threads)", csharp, CORES), (f"simrun, Lua formula ({CORES} threads)", simrun, CORES))}

# Agreement 1: without randomness all three must give the same numbers.
exact = {name: answers(make("certain", 10, 1)) for name, make in (("Python", python), ("C#", csharp), ("simrun", simrun))}
same = all(abs((exact[a][k] or 0) - (exact["simrun"][k] or 0)) <= 1e-5 * abs(exact["simrun"][k] or 1)
           for a in ("Python", "C#") for k in ("win_rate", "time_to_kill_s", "player_dps", "hp_left_on_win"))
# Agreement 2: with randomness the win rates may differ only by chance (4 standard errors).
reference = measured[7]
p = reference[4]["win_rate"]
fair = all(abs(out["win_rate"] - p) < 4 * math.sqrt(p * (1 - p) * (1 / runs + 1 / reference[1])) for _, runs, _, _, out in measured)

base, base_all = measured[0][3], measured[1][3]
lines = [
    "# Speed comparison", "",
    "The same fight (examples/combat.toml) written three times: plain Python (`bench/combat.py`), plain C#",
    "(`bench/csharp`), and simrun. Made by `python bench/run.py <simrun>`.", "",
    f"Computer: {platform.system()} {platform.release()}, {CORES} processor threads, Python {platform.python_version()}, "
    f".NET {subprocess.run(['dotnet', '--version'], capture_output=True, text=True).stdout.strip()}.",
    "Times cover the whole program from start to finish, best of 3, nothing else running at the same time.",
    "Each program gets enough fights to run for a while, so compare the fights per second.", "",
    "| Program | Fights | Seconds | Fights per second | Compared with Python on one core |", "|---|---:|---:|---:|---:|",
    *(f"| {label} | {runs:,} | {seconds:.2f} | {speed:,.0f} | {speed / base:,.1f}x |" for label, runs, seconds, speed, _ in measured), "",
    "A normal 10,000-fight test, including program start:", "",
    *(f"- {label}: {seconds * 1000:,.0f} ms" for label, seconds in small.items()), "",
    "## Do they agree?", "",
    f"- Without randomness (no crits, all hits land) all three give the same win rate, time, DPS and HP: **{'yes' if same else 'NO'}**",
    f"- With randomness the win rates differ by no more than chance allows: **{'yes' if fair else 'NO'}**", "",
    "| Program | Win rate | Time to kill (s) | Player DPS | HP left on win |", "|---|---:|---:|---:|---:|",
    *(f"| {label} | {o['win_rate']:.4f} | {o['time_to_kill_s']:.3f} | {o['player_dps']:.2f} | {o['hp_left_on_win']:.2f} |" for label, _, _, _, o in measured), "",
    "## Read this fairly", "",
    f"- simrun with every core against Python with every core is {measured[5][3] / base_all:,.0f}x (Lua formula) or {measured[7][3] / base_all:,.0f}x (built-in formula).",
    "- A script cannot remember anything, so simrun reuses its answer when the same inputs come back. Most damage",
    "  formulas see only a few different inputs. The last row shows the worst case, where inputs never repeat.",
    "- A formula that rolls dice can never reuse an answer. In the two big simulations in sim/, where every hit or kill",
    "  rolls dice in Lua, simrun was 12 to 18 times as fast as Python on one core, but only 1.5 to 2 times as fast as",
    "  Python on every core.",
    "- simrun also works out ranges and percentiles; the Python and C# versions only work out averages.",
    "- C# compiled for one exact job can match or beat a general engine. simrun's advantage over C# is that nothing",
    "  needs writing or compiling, results are repeatable, and time and memory limits are built in.", "",
]
target = HERE.parent / "BENCHMARKS.md"
marker = "## Very large jobs"  # that part belongs to large.py
rest = target.read_text(encoding="utf-8").partition(marker) if target.exists() else ("", "", "")
target.write_text("\n".join(lines) + "\n" + rest[1] + rest[2], encoding="utf-8", newline="\n")
print(f"exact agreement: {same}, statistical agreement: {fair}", file=sys.stderr)
sys.exit(0 if same and fair else 1)
