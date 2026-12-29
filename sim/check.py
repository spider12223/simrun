"""The two update simulations written again in plain Python, to check simrun's answers and to compare the speed.

python sim/check.py mod|game RUNS [processes=N] [name=value ...]     prints one JSON line; default: all processor threads

The season rolls dice for every kill. With shortcut=1 it draws the number of kills until the next shard at once, like the
scenario files do with tries() and normal().
"""
import json
import math
import multiprocessing
import os
import random
import sys
import time

MOD = {"boss_hp": 60000, "armor": 70}
GAME = {"shard_chance": 0.06, "hours": 2, "gold_per_elite": 60, "shortcut": 0}


def fight(cfg, rnd):
    """One boss fight. Times are in tenths of a second. Returns (won, seconds, player HP left)."""
    hp, boss, full = 500.0, cfg["boss_hp"], cfg["boss_hp"]
    player_at, boss_at = 2, 12
    while True:
        share = boss / full
        raw, wait, chance, boss_armor = (110, 12, 0.12, 50) if share > 0.60 else (130, 11, 0.14, 50) if share > 0.25 else (150, 9, 0.15, 30)
        if player_at <= boss_at:
            now, player_at = player_at, player_at + 2
            if rnd() < 0.9:
                hit = max(1, 95 * (0.85 + 0.3 * rnd()) - boss_armor * 0.5)
                boss -= hit * 2 if rnd() < 0.24 else hit
                hp = min(500.0, hp + 1.1)
                if boss <= 0:
                    return True, now / 10, hp
        else:
            now, boss_at = boss_at, boss_at + wait
            if rnd() < chance:
                hit = raw * (0.85 + 0.3 * rnd())
                if now > 1800:
                    hit *= 1 + (now / 10 - 180) / 60
                hp -= max(1, hit - cfg["armor"] * 0.75)
                if hp <= 0:
                    return False, now / 10, 0.0


CHANCES = [1, 1, 1, 0.9, 0.8, 0.7, 0.6, 0.5, 0.4, 0.3]


def until_shard(chance, rnd):
    return min(math.floor(math.log(1 - rnd()) / math.log1p(-chance)) + 1, 40)


def season(cfg, rnd):
    """One player's 90 days. Returns (finished, finished by day 60, gear %, gold left, tries, kills)."""
    chance, coins = cfg["shard_chance"], cfg["gold_per_elite"]
    next_shard = until_shard(chance, rnd)
    gear, shards, gold, dry, kills, tries, fails, done_on = [0] * 8, 0, 0.0, 0, 0, 0, 0, None
    for day in range(1, 91):
        if rnd() >= 0.8:
            continue
        today = int(cfg["hours"] * 60 * (0.5 + rnd()))
        kills += today
        if cfg["shortcut"]:
            waiting = today
            while next_shard <= waiting:
                waiting, shards, next_shard = waiting - next_shard, shards + 1, until_shard(chance, rnd)
            next_shard -= waiting
            gold += coins * random.gauss(today, (today / 12) ** 0.5)
        for _ in range(0 if cfg["shortcut"] else today):
            dry += 1
            if rnd() < chance or dry == 40:
                shards, dry = shards + 1, 0
            gold += coins * (0.5 + rnd())
        while min(gear) < 10:
            now = min(gear)
            cost, price = 1 + now // 2, 300 * (now + 1)
            if shards < cost or gold < price:
                break
            shards, gold, tries = shards - cost, gold - price, tries + 1
            item = gear.index(now)
            if rnd() < CHANCES[now] or fails == 5:
                gear[item], fails = now + 1, 0
            else:
                fails += 1
                if now >= 7:
                    gear[item] = now - 1
        if min(gear) == 10 and done_on is None:
            done_on = day
    return done_on is not None, done_on is not None and done_on <= 60, sum(gear) * 100 / 80, gold, tries, kills


def part(job):
    what, cfg, seed, runs = job
    random.seed(seed)
    rnd = random.random
    rows = [what(cfg, rnd) for _ in range(runs)]
    wins = [r for r in rows if r[0]]
    return len(rows), len(wins), [sum(column) for column in zip(*rows)], [sum(column) for column in zip(*wins)] or [0] * len(rows[0])


def main():
    what, cfg = (fight, MOD) if sys.argv[1] == "mod" else (season, GAME)
    given = {name: float(value) for name, value in (a.split("=") for a in sys.argv[3:])}
    processes = int(given.pop("processes", os.cpu_count()))
    if unknown := given.keys() - cfg.keys():
        sys.exit(f"unknown: {', '.join(unknown)}; expected: processes, {', '.join(cfg)}")
    cfg = cfg | given
    parts = processes * 4
    start = time.perf_counter()
    with multiprocessing.Pool(processes) as pool:
        done = pool.map(part, [(what, cfg, seed, int(sys.argv[2]) // parts) for seed in range(parts)], chunksize=1)
    seconds = time.perf_counter() - start
    runs, wins = sum(d[0] for d in done), sum(d[1] for d in done)
    means = [sum(d[2][i] for d in done) / runs for i in range(len(done[0][2]))]
    if what is fight:
        won = [sum(d[3][i] for d in done) / max(wins, 1) for i in range(3)]
        result = {"win_rate": wins / runs, "time_to_kill_s": won[1], "hp_left_on_win": won[2]}
    else:
        result = dict(zip(["finished", "finished_by_day_60", "gear_pct", "gold_left", "upgrade_tries", "elites_killed"], means))
    print(json.dumps({"runs": runs, "seconds": round(seconds, 2), "per_second": round(runs / seconds), **result}))


if __name__ == "__main__":
    main()
