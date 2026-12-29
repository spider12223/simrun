"""Runs very large jobs and writes the "Very large jobs" part of BENCHMARKS.md.

python bench/large.py path/to/simrun[.exe]
"""
import json
import math
import os
import pathlib
import random
import struct
import subprocess
import sys
import tempfile
import wave

HERE = pathlib.Path(__file__).parent
out = tempfile.mkdtemp(prefix="simrun_large_")
rng = random.Random(1)


def save(name, text): open(os.path.join(out, name), 'w', encoding='utf-8', newline='\n').write(text)


# Skill tree: 1500 nodes in a grid-like web, 100 points.
W, H = 50, 30
nodes = []
for y in range(H):
    for x in range(W):
        links = []
        if x + 1 < W and rng.random() < .75: links.append(f"n{x+1}_{y}")
        if y + 1 < H and rng.random() < .75: links.append(f"n{x}_{y+1}")
        big = rng.random() < .08
        stat = rng.choice(["damage", "crit", "speed", "life"])
        nodes.append({"id": f"n{x}_{y}", "stats": {stat: round(rng.uniform(4, 12) if big else rng.uniform(.5, 2), 2)}, "links": links})
json.dump(nodes, open(os.path.join(out, 'tree.json'), 'w'))
save('tree.toml', '''module = "skilltree"
seed = 1
budget = 100
start = ["n25_15"]
nodes_file = "tree.json"
[formulas]
score = "return (100 + (stats.damage or 0)) * (1 + (stats.crit or 0) / 100) * (1 + (stats.speed or 0) / 100) + (stats.life or 0) * 0.5"
''')

# Ten minutes of stereo sound at 140 BPM.
rate = 44100
beat = 60 / 140
one = []
n = int(round(beat * 8 * rate))
for i in range(n):
    t = i / rate; k = t % beat; h = t % (beat / 2)
    v = .6 * math.sin(2 * math.pi * 55 * k) * math.exp(-k * 14) + .1 * rng.uniform(-1, 1) * math.exp(-h * 70)
    s = struct.pack('<h', int(v * 32000)); one.append(s + s)
block = b''.join(one)
with wave.open(os.path.join(out, 'song.wav'), 'wb') as w:
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(rate)
    for _ in range(int(600 / (beat * 8))): w.writeframesraw(block)
save('song.toml', 'module = "beat"\nfile = "song.wav"\n')

# A large Terraria world: 8400 x 2400 tiles.
W, H = 8400, 2400
def row(solid_share):
    bits = rng.getrandbits(8 * W).to_bytes(W, 'little')
    limit = int(solid_share * 256)
    return bits.translate(bytes(35 if i < limit else 46 for i in range(256)))
rows = [bytearray(row(.30)) for _ in range(H)]           # noise with many dead ends, for flying
rows[0][0] = rows[1][0] = rows[0][1] = 46; rows[H-1][W-1] = rows[H-2][W-1] = rows[H-1][W-2] = 46
open(os.path.join(out, 'fly.txt'), 'wb').write(b'\n'.join(bytes(r) for r in rows))
save('fly.toml', f'module = "path"\nmovement = "fly"\nmap_file = "fly.txt"\nstart = [0, 0]\ngoal = [{W-1}, {H-1}]\n')
rows = [bytearray(b'.' * W) if y % 4 != 3 else bytearray(row(.85)) for y in range(H)]   # floors with holes, for walking
rows[H-1] = bytearray(b'#' * W); rows[3][W-3:] = b'###'
open(os.path.join(out, 'walk.txt'), 'wb').write(b'\n'.join(bytes(r) for r in rows))
save('walk.toml', f'module = "path"\nmovement = "walk"\njump_height = 5\njump_distance = 5\nmap_file = "walk.txt"\nstart = [0, {H-2}]\ngoal = [{W-1}, 2]\n')


def run(title, scenario, *options, note):
    reply = json.loads(subprocess.run([sys.argv[1], "run", str(scenario), "--timeout", "300", *options], capture_output=True, text=True).stdout)
    assert reply["status"] == "ok", reply
    seconds = reply["elapsed_ms"] / 1000
    print(f"{title}: {seconds:.1f} s", file=sys.stderr)
    return f"| {title} | {seconds:.1f} | {note(reply['results'])} |"


examples, big = HERE.parent / "examples", pathlib.Path(out)
rows = [
    run("combat: 10 million fights", examples / "combat.toml", "--runs", "10000000", note=lambda r: f"win rate {r['win_rate']:.4f}"),
    run("timing: 5 million fights of 2 minutes at 60 ticks per second", examples / "timing.toml", "--runs", "5000000", note=lambda r: f"DPS {r['dps']['mean']}"),
    run("custom: 5 million drop-rate runs in Lua", examples / "custom.toml", "--runs", "5000000", note=lambda r: f"{r['kills']['mean']} kills on average"),
    run("physics2d: 100,000 throws with walls and knockback", examples / "physics2d.toml", "--runs", "100000", note=lambda r: f"hit rate {r['hit_rate']:.4f}"),
    run("path: flying across 8400 x 2400 tiles (a large Terraria world)", big / "fly.toml", note=lambda r: f"{r['states_explored']:,} states explored"),
    run("path: walking and jumping across 8400 x 2400 tiles", big / "walk.toml", note=lambda r: f"{r['states_explored']:,} states explored"),
    run("skilltree: 1,500 nodes, 100 points", big / "tree.toml", note=lambda r: f"best found, not proven; {r['builds_checked']:,} builds tried"),
    run("beat: 10 minutes of CD-quality stereo sound", big / "song.toml", note=lambda r: f"{r['bpm']} BPM (real: 140)"),
]
for name in os.listdir(out):
    os.remove(os.path.join(out, name))
os.rmdir(out)
target = HERE.parent / "BENCHMARKS.md"
marker = "## Very large jobs"
text = target.read_text(encoding="utf-8").split(marker)[0]
text += "\n".join([marker, "", f"All {os.cpu_count()} processor threads, default memory limit (4 GB). Made by `python bench/large.py <simrun>`.", "",
                   "| Job | Seconds | Result |", "|---|---:|---|", *rows, ""])
target.write_text(text, encoding="utf-8", newline="\n")
