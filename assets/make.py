"""Draws the pictures of the README from real data: the banner plays 200 fights with simrun, the chart reads BENCHMARKS.md,
the demo shows what simrun printed.

python assets/make.py path/to/simrun[.exe]
"""
import html
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = pathlib.Path(__file__).parent
FIGHTS = 200
SURFACE, LINE, GRID, GOLD, INK, SOFT = "#0B3B47", "#5FA3B0", "#1D5361", "#FFC94D", "#F1F7F6", "#B4CDD2"
FONT = "font-family=\"system-ui,-apple-system,'Segoe UI',Roboto,'Helvetica Neue',Arial,sans-serif\""
# Each letter is one or two strokes, like the lines of the fights.
LETTERS = {
    "s": ("M47,-57C42,-68 33,-72 24,-72C11,-72 2,-65 2,-54C2,-41 13,-38 25,-36C38,-34 49,-30 49,-18C49,-6 38,0 25,0C13,0 4,-4 0,-15", 49),
    "i": ("M0,-72V0", 0),
    "m": ("M0,0V-72M0,-44C0,-62 11,-72 25,-72C40,-72 49,-62 49,-46V0M49,-46C49,-62 60,-72 74,-72C89,-72 98,-62 98,-46V0", 98),
    "r": ("M0,0V-72M0,-42C0,-60 11,-72 31,-72", 31),
    "u": ("M0,-72V-27C0,-10 10,0 25,0C40,0 51,-10 51,-28M51,-72V0", 51),
    "n": ("M0,0V-72M0,-44C0,-62 11,-72 26,-72C41,-72 51,-62 51,-46V0", 51),
}


def wordmark(x, y, scale):
    parts = []
    for letter in "simrun":
        path, width = LETTERS[letter]
        parts.append(f'<path transform="translate({x:.1f},{y}) scale({scale})" d="{path}"/>')
        if letter == "i":
            dot = f'<circle cx="{x:.1f}" cy="{y - 101 * scale:.1f}" r="{10 * scale:.1f}" fill="{GOLD}"/>'
        x += (width + 27) * scale
    return f'<g fill="none" stroke="{INK}" stroke-width="15" stroke-linecap="round" stroke-linejoin="round">{"".join(parts)}</g>{dot}'


def fight(seed, folder):
    """One real fight: the player's health at every hit of the boss, as (seconds, share of full health)."""
    trace = pathlib.Path(folder) / f"{seed}.jsonl"
    subprocess.run([sys.argv[1], "run", str(HERE.parent / "sim" / "mod_boss_recommended.toml"), "--runs", "1", "--seed", str(seed),
                    "--threads", "1", "--trace", str(trace)], check=True, stdout=subprocess.DEVNULL)
    steps = [json.loads(line) for line in trace.read_text(encoding="utf-8").splitlines()]
    won = steps[-1]["result"] == "win"
    points, health = [(0.0, 1.0)], 1.0
    for step in (s for s in steps if "t" in s):
        now = step["player_hp"] / 500
        if step["by"] == "boss" and step["hit"]:
            points += [(step["t"], health), (step["t"], now)]
        elif now == 1 and health < 1:
            points.append((step["t"], 1.0))
        health, end = now, step["t"]
    return won, points + [(end, health)]


def banner():
    with tempfile.TemporaryDirectory() as folder, ThreadPoolExecutor(os.cpu_count()) as pool:
        fights = list(pool.map(lambda seed: fight(seed, folder), range(1, FIGHTS + 1)))
    longest = max(points[-1][0] for _, points in fights)
    left, right, top, floor = -4, 1070, 56, 404

    def xy(point):
        return f"{left + (right - left) * point[0] / longest:.0f},{floor - (floor - top) * point[1]:.0f}"

    lines = {won: "".join("M" + "L".join(dict.fromkeys(map(xy, points))) for w, points in fights if w == won) for won in (True, False)}
    ends = "".join('<circle cx="{}" cy="{}" r="4.5"/>'.format(*xy(points[-1]).split(",")) for won, points in fights if won)
    wins = sum(won for won, _ in fights)
    (HERE / "banner.svg").write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1280 460" role="img" aria-labelledby="t d">
<title id="t">simrun</title>
<desc id="d">{FIGHTS} boss fights played by simrun. Every line is the player's health during one fight. {wins} lines end in a win, {FIGHTS - wins} fall to zero.</desc>
<style>
@media (prefers-reduced-motion: no-preference) {{
  .reveal {{ animation: reveal 3.2s cubic-bezier(.3,.1,.3,1) both; transform-origin: 0 0 }}
  .after {{ animation: after .5s 2.7s ease-out both }}
}}
@keyframes reveal {{ from {{ transform: scaleX(0) }} }}
@keyframes after {{ from {{ opacity: 0 }} }}
</style>
<defs>
<clipPath id="card"><rect width="1280" height="460" rx="20"/></clipPath>
<clipPath id="time"><rect class="reveal" width="1280" height="460"/></clipPath>
<filter id="soft" x="-50%" y="-50%" width="200%" height="200%"><feGaussianBlur stdDeviation="46"/></filter>
<mask id="quiet" maskUnits="userSpaceOnUse" x="0" y="0" width="1280" height="460"><rect width="1280" height="460" fill="#fff"/><rect x="-120" y="224" width="700" height="360" rx="60" fill="#000" filter="url(#soft)"/></mask>
</defs>
<g clip-path="url(#card)">
<rect width="1280" height="460" fill="{SURFACE}"/>
<g mask="url(#quiet)"><path d="M0,{floor}H1280" stroke="{GRID}" stroke-width="2"/>
<g clip-path="url(#time)" fill="none" stroke-linejoin="round">
<path d="{lines[False]}" stroke="{LINE}" stroke-width="1.2" stroke-opacity=".42"/>
<path d="{lines[True]}" stroke="{GOLD}" stroke-width="1.3" stroke-opacity=".5"/>
</g></g>
<g class="after">
<g fill="{GOLD}" stroke="{SURFACE}" stroke-width="2">{ends}</g>
<g {FONT} font-size="30" font-weight="600" fill="{INK}">
<text x="1104" y="236">{wins} wins</text>
<text x="1104" y="{floor - 12}">{FIGHTS - wins} losses</text>
</g>
</g>
{wordmark(66, 326, 1.12)}
<g {FONT} fill="{INK}" font-size="27"><text x="58" y="380">Play out a game mechanic</text><text x="58" y="416">a million times, in seconds.</text></g>
<text {FONT} x="1222" y="438" text-anchor="end" font-size="21" fill="{SOFT}">{FIGHTS} real simrun fights. Each line is the player's health over time.</text>
</g>
</svg>
''', encoding="utf-8", newline="\n")
    print(f"banner: {wins} wins, {FIGHTS - wins} losses")


def pretty(seconds):
    return f"{seconds:.1f} s" if seconds < 10 else f"{seconds:.0f} s" if seconds < 100 else f"{seconds / 60:.0f} min"


def speed():
    text = (HERE.parent / "BENCHMARKS.md").read_text(encoding="utf-8")
    section = text[text.index("## Two game updates"):text.index("## Very large jobs")]
    rows = [(name.strip(), int(cores), float(rate.replace(",", ""))) for name, cores, rate in re.findall(r"^\| ([^|]+) \| (\d+) \| ([\d,]+) \|", section, re.M)]
    cut = [i for i, r in enumerate(rows) if r[0] == "simrun"][1] + 1
    jobs = [("5 million boss fights", 5e6, rows[:cut], "Python"), ("1 million players' 90-day seasons", 1e6, rows[cut:], "Python, same shortcut as simrun")]
    zero, minute, y, out = 262, 62, 128, []
    for title, runs, measured, python in jobs:
        one, many = sorted((cores, rate) for name, cores, rate in measured if name == python)
        best = max(rate for name, _, rate in measured if name == "simrun")
        out.append(f'<text x="40" y="{y}" font-size="25" font-weight="600" fill="{INK}">{title}</text>')
        for name, rate in (("Python, one core", one[1]), ("Python, all cores", many[1]), ("simrun", best)):
            y += 38
            seconds, own = runs / rate, name == "simrun"
            width = max(seconds / 60 * minute, 3)
            out.append(f'<text x="{zero - 16}" y="{y + 7}" text-anchor="end" font-size="21" font-weight="{600 if own else 400}" fill="{INK if own else SOFT}">{name}</text>'
                       f'<path class="bar" style="animation-duration:{seconds / 90:.2f}s" d="M{zero},{y - 11}h{width - min(4, width / 2):.1f}q4,0 4,4v14q0,4 -4,4h-{width - min(4, width / 2):.1f}z" fill="{GOLD if own else LINE}"/>'
                       f'<text class="value" style="animation-delay:{seconds / 90:.2f}s" x="{zero + width + 14:.1f}" y="{y + 7}" font-size="21" font-weight="600" fill="{INK}">{pretty(seconds)}</text>')
        y += 66
    bottom = y - 44
    grid = "".join(f'<path d="M{zero + m * minute},100V{bottom}" stroke="{GRID}"/><text x="{zero + m * minute}" y="{bottom + 28}" text-anchor="middle" font-size="19" fill="{SOFT}">{m} min</text>' for m in (0, 2, 4, 6, 8, 10))
    height = bottom + 52
    (HERE / "speed.svg").write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 960 {height}" role="img" aria-labelledby="t">
<title id="t">Time needed for two heavy simulations, plain Python compared with simrun. The numbers are in the table below.</title>
<style>
@media (prefers-reduced-motion: no-preference) {{
  .bar {{ animation: race linear both; transform-origin: {zero}px 0 }}
  .value {{ animation: show .2s both }}
}}
@keyframes race {{ from {{ transform: scaleX(0) }} }}
@keyframes show {{ from {{ opacity: 0 }} }}
</style>
<rect width="960" height="{height}" rx="16" fill="{SURFACE}"/>
<g {FONT}>
<text x="40" y="58" font-size="30" font-weight="700" fill="{INK}">Time to finish the same job, shorter is better</text>
{grid}
{chr(10).join(out)}
</g>
</svg>
''', encoding="utf-8", newline="\n")


def demo():
    command = "simrun sweep boss.toml --param boss.hp=5000:7000:500"
    call = [sys.argv[1], "sweep", str(HERE.parent / "examples" / "combat.toml"), *command.split()[3:]]
    outputs = [subprocess.run(call, check=True, capture_output=True, text=True, encoding="utf-8").stdout for _ in range(5)]
    printed = sorted(outputs, key=lambda out: json.loads(out)["elapsed_ms"])[2].splitlines()  # the run with the middle time
    first = next(i for i, line in enumerate(printed) if '"runs"' in line)
    last = next(i for i, line in enumerate(printed) if line.strip() == "]")
    columns = 77  # long lines wrap, like in a real terminal
    shown = [line[at:at + columns] for line in ["{", "  ...", *printed[first:last + 1], "  ..."] for at in range(0, len(line), columns)]
    mono = "font-family=\"ui-monospace,SFMono-Regular,'Cascadia Mono',Consolas,Menlo,monospace\""
    size, step, top, typing = 18, 28, 128, 1.8
    out = []
    for i, line in enumerate(shown):
        colored = re.sub(r"(?<![\w.])(\d[\d.]*)", rf'<tspan fill="{GOLD}">\1</tspan>', html.escape(line, quote=False))
        out.append(f'<text xml:space="preserve" class="line" style="animation-delay:{typing + .25 + i * .05:.2f}s" x="40" y="{top + i * step}">{colored}</text>')
    height = top + len(shown) * step
    wide = len(command) * size * .62
    (HERE / "demo.svg").write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 960 {height}" role="img" aria-labelledby="t">
<title id="t">A terminal. The command {command} prints the player's win rate for five boss HP values.</title>
<style>
@media (prefers-reduced-motion: no-preference) {{{{
  .type {{{{ animation: type {typing}s steps({len(command)}) both; transform-origin: 66px 0 }}}}
  .line {{{{ animation: line .15s both }}}}
}}}}
@keyframes type {{{{ from {{{{ transform: scaleX(0) }}}} }}}}
@keyframes line {{{{ from {{{{ opacity: 0 }}}} }}}}
</style>
<clipPath id="typed"><rect class="type" x="66" y="40" width="{wide:.0f}" height="50"/></clipPath>
<rect width="960" height="{height}" rx="16" fill="{SURFACE}"/>
<path d="M0,98H960" stroke="{GRID}" stroke-width="2"/>
<g {mono} font-size="{size}" fill="{SOFT}">
<text x="40" y="64" fill="{GOLD}" font-weight="700">&gt;</text>
<text x="66" y="64" fill="{INK}" clip-path="url(#typed)">{command}</text>
{chr(10).join(out)}
</g>
</svg>
'''.replace("{{", "{").replace("}}", "}"), encoding="utf-8", newline="\n")


# One gold line per module: what it plays out.
ICONS = {
    "combat": '<path d="M9,12h8v7h8v6h7v9h7" /><path d="M9,38h30" class="s"/><circle cx="39" cy="34" r="2.6" class="d"/>',
    "timing": '<path d="M9,15h9M22,15h6M32,15h7M9,24h4M17,24h12M33,24h6"/><path d="M9,34v4M16.5,34v4M24,34v4M31.5,34v4M39,34v4" class="s"/>',
    "path": '<path d="M9,37h8v-8h8v-8h8v-9h6"/><path d="M17,37h22v-16" class="s"/><circle cx="9" cy="37" r="2.6" class="d"/>',
    "skilltree": '<path d="M24,38V28L14,20V11M24,28L34,20"/><path d="M34,20V11" class="s"/><circle cx="24" cy="38" r="3" class="d"/><circle cx="14" cy="11" r="3" class="d"/><circle cx="34" cy="20" r="3" class="d"/>',
    "physics2d": '<path d="M9,34C15,14 25,11 33,25"/><path d="M8,38h32M33,29h7v9" class="s"/><circle cx="33" cy="25" r="3" class="d"/>',
    "beat": '<path d="M9,24h4l3,-11l5,22l5,-17l3,9l2,-3h8"/><path d="M16,40v-1M26,40v-1M36,40v-1" class="s"/>',
    "custom": '<path d="M19,10C12,10 17,22 11,24C17,26 12,38 19,38M29,10C36,10 31,22 37,24C31,26 36,38 29,38"/><circle cx="24" cy="24" r="2.6" class="d"/>',
}


def icons():
    for name, shape in ICONS.items():
        (HERE / "icons" / f"{name}.svg").write_text(
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48" role="img"><title>{name}</title><style>path{{fill:none;stroke:{GOLD};stroke-width:2.6;'
            f'stroke-linecap:round;stroke-linejoin:round}}.s{{stroke:{LINE};stroke-width:2.2}}.d{{fill:{GOLD}}}</style><rect width="48" height="48" rx="11" fill="{SURFACE}"/>{shape}</svg>\n',
            encoding="utf-8", newline="\n")


banner()
speed()
demo()
icons()
