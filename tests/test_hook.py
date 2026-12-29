"""Tests the simrun reminder exactly as Claude Code runs it: python tests/test_hook.py [settings.json]

Without an argument it reads the hook from ~/.claude/settings.json.
"""
import json
import pathlib
import subprocess
import sys
import tempfile
import time

SETTINGS = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else pathlib.Path.home() / ".claude" / "settings.json")
groups = json.loads(SETTINGS.read_text(encoding="utf-8"))["hooks"]["PreToolUse"]
[hook] = [h for g in groups for h in g["hooks"] if "remind.py" in json.dumps(h)]
COMMAND = [hook["command"], *hook["args"]]

SIMULATION = """
import random
def fight():
    hp, boss_hp, t = 400, 6000, 0.0
    while hp > 0 and boss_hp > 0:
        t += 0.4
        damage = 60 * (2 if random.random() < 0.15 else 1)
        boss_hp -= damage
    return hp > 0
wins = sum(fight() for _ in range(10000))
print('win rate', wins / 10000)
"""
DROPS = "import random\nfor trial in range(100000):\n    loot = random.random() < drop_rate\n    kills += 1\n"
NORMAL = "import csv, sys\nrows = list(csv.DictReader(open('sales.csv')))\nprint(sum(float(r['total']) for r in rows))\n"
ITEMS = "import json\nitems = json.load(open('weapons.json'))\nfor w in items: print(w['damage'], w['crit'], w['boss'])\n"
GAME = "import pygame, random\nplayer_hp = 100\nenemy_damage = 5\nboss = None\nfor i in range(10000): random.random()\n"
PORTFOLIO = "import random\nfor trial in range(100000):\n    price *= 1 + random.gauss(0, 0.01)\nprint('simulated price', price)\n"


def ask(command, cwd, tool="Bash", raw=None):
    text = raw if raw is not None else json.dumps({"hook_event_name": "PreToolUse", "cwd": str(cwd), "tool_name": tool, "tool_input": {"command": command}})
    done = subprocess.run(COMMAND, input=text.encode(), capture_output=True, timeout=30)
    assert done.returncode == 0, (command, done.returncode, done.stderr)
    assert not done.stderr, done.stderr
    if not done.stdout.strip():
        return False
    out = json.loads(done.stdout)
    assert list(out) == ["hookSpecificOutput"] and set(out["hookSpecificOutput"]) == {"hookEventName", "additionalContext"}, out
    assert "simrun" in out["hookSpecificOutput"]["additionalContext"]
    return True


with tempfile.TemporaryDirectory(prefix="simrun hook ") as folder:
    here = pathlib.Path(folder)
    for name, text in {"sim.py": SIMULATION, "drops.py": DROPS, "normal.py": NORMAL, "items.py": ITEMS, "game.py": GAME, "money.py": PORTFOLIO,
                       "test_fight.py": SIMULATION, "sub dir/sim.py": SIMULATION, "pyproj/src/sim.py": SIMULATION, "pyproj/pyproject.toml": "",
                       "allowed/sim.py": SIMULATION, "allowed/.claude/allow-python": "", "allowed/deep/er/sim.py": SIMULATION}.items():
        (here / name).parent.mkdir(parents=True, exist_ok=True)
        (here / name).write_text(text, encoding="utf-8")
    drive = "/" + here.as_posix()[0].lower() + here.as_posix()[2:]  # how Git Bash writes C:/...
    expected = [
        # A simulation gets a reminder, however it is started.
        (True, "python sim.py", "."), (True, "python3 -u sim.py --runs 5", "."), (True, "py -3 drops.py", "."), (True, 'cd "sub dir" && python sim.py', "."),
        (True, f'python "{here / "sim.py"}"', "."), (True, f'"{sys.executable}" sim.py', "."), (True, f'& "{sys.executable}" .\\sim.py', "."),
        (True, f'python "{drive}/sim.py"', "."), (True, "PYTHONPATH=. timeout 60 python sim.py | tee log.txt", "."), (True, "python - <<'EOF'" + SIMULATION + "EOF", "."),
        (True, "cat > new.py <<'EOF'\n# don't stop\n" + SIMULATION + "EOF\npython new.py", "."), (True, "@'" + SIMULATION + "'@ | python -", "."),
        (True, 'python -c "' + DROPS + '"', "."), (True, "$env:X = 1; python sim.py", "."),
        # Everything else is left alone.
        (False, "pytest", "."), (False, "pytest sim.py", "."), (False, "python -m pytest sim.py", "."), (False, "pip install pygame", "."), (False, "python -m pip install simpy", "."),
        (False, "uv run sim.py", "."), (False, "uv run python sim.py", "."), (False, "uvx ruff check sim.py", "."), (False, "python test_fight.py", "."),
        (False, "python normal.py", "."), (False, "python items.py", "."), (False, "python game.py", "."), (False, "python money.py", "."), (False, "python missing.py", "."),
        (False, "python --version", "."), (False, "python", "."), (False, 'python -c "print(1 + 1)"', "."), (False, "cat sim.py", "."), (False, "echo python sim.py", "."),
        (False, "simrun run sim/boss.toml", "."), (False, "git commit -m 'damage and crit simulation, 10000 runs of python sim.py'", "."),
        (False, "python src/sim.py", "pyproj"), (False, "python sim.py", "pyproj/src"),
        (False, "python sim.py", "allowed"), (False, "python deep/er/sim.py", "allowed"), (False, "python sim.py", "allowed/deep/er"),
    ]
    wrong = 0
    for want, command, cwd in expected:
        for tool in ("Bash", "PowerShell"):
            if ask(command, here / cwd, tool) != want:
                wrong += 1
                print(f"WRONG ({tool}): wanted {'a reminder' if want else 'silence'} for: {command[:90]!r} in {cwd}")
    for raw in ("", "not json", "[]", "{}", '{"tool_input": null}', '{"tool_input": {"command": 5}, "cwd": 7}', "\u0000\u00ff"):
        assert not ask("", here, raw=raw), raw  # strange input: silent, exit code 0
    start = time.perf_counter()
    for _ in range(10):
        ask("git status", here)
    print(f"{len(expected) * 2} cases, {wrong} wrong; the hook takes {(time.perf_counter() - start) * 100:.0f} ms")

# The hook script is gone or broken: the command must still run, so the exit code must not be 2.
for text in (None, "this is not python (", "import sys; sys.exit(2)", "raise SystemExit(2)"):
    with tempfile.TemporaryDirectory() as folder:
        fake = pathlib.Path(folder) / "remind.py"
        if text:
            fake.write_text(text)
        [script] = [a for a in hook["args"] if "remind.py" in a]
        real = script.split("r'")[1].split("'")[0]
        done = subprocess.run([a.replace(real, str(fake)) for a in COMMAND], input=b"{}", capture_output=True, timeout=30)
        assert done.returncode == 0 and not done.stdout, (text, done)
print("a missing or broken hook script does not block anything")
sys.exit(1 if wrong else 0)
