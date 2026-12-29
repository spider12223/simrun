"""The combat module's rules in plain Python, written the way a person normally would.

python combat.py scenario.toml RUNS [PROCESSES]   ->  one JSON line
"""
import json
import multiprocessing
import random
import sys
import time
import tomllib


def damage_formula(raw, armor):
    return max(1, raw - armor * 0.5)


def micros(seconds):
    return round(seconds * 1_000_000)


def fight(cfg, rand):
    player, boss = cfg["player"], cfg["boss"]
    p_attack, phases = player["attack"], boss["phases"]
    hp = p_max = player["hp"]
    boss_hp = b_max = boss["hp"]
    p_damage, p_hit, p_crit, p_mult = p_attack["damage"], p_attack["hit_chance"], p_attack["crit_chance"], p_attack["crit_mult"]
    p_step, p_armor, b_armor, lifesteal = micros(p_attack["interval_s"]), player["armor"], boss["armor"], player["lifesteal"]
    limit = micros(cfg["max_time_s"])
    phase = 0
    attack = phases[0]["attack"]
    until = b_max * phases[0]["until_hp_pct"] / 100
    p_next, b_next = p_step, micros(attack["interval_s"])
    dealt_total = 0.0
    while True:
        if p_next <= b_next:
            now = p_next
            if now > limit:
                return "timeout", limit, dealt_total, hp
            p_next += p_step
            if rand() < p_hit:
                raw = p_damage * p_mult if rand() < p_crit else p_damage
                dealt = min(damage_formula(raw, b_armor), boss_hp)
                boss_hp -= dealt
                dealt_total += dealt
                hp = min(hp + dealt * lifesteal, p_max)
                if boss_hp <= 0:
                    return "win", now, dealt_total, hp
                while phase + 1 < len(phases) and boss_hp <= until:
                    phase += 1
                    attack = phases[phase]["attack"]
                    until = b_max * phases[phase]["until_hp_pct"] / 100
        else:
            now = b_next
            if now > limit:
                return "timeout", limit, dealt_total, hp
            b_next += micros(attack["interval_s"])
            if rand() < attack["hit_chance"]:
                raw = attack["damage"]
                if rand() < attack.get("crit_chance", 0):
                    raw *= attack.get("crit_mult", 2)
                hp -= min(damage_formula(raw, p_armor), hp)
                if hp <= 0:
                    return "loss", now, dealt_total, hp


def many(args):
    cfg, seed, runs = args
    rand = random.Random(seed).random
    return [fight(cfg, rand) for _ in range(runs)]


def main():
    with open(sys.argv[1], "rb") as f:
        cfg = tomllib.load(f)
    runs, processes = int(sys.argv[2]), int(sys.argv[3]) if len(sys.argv) > 3 else 1
    start = time.perf_counter()
    if processes == 1:
        fights = many((cfg, 1, runs))
    else:
        parts = processes * 4
        with multiprocessing.Pool(processes) as pool:
            fights = [f for part in pool.map(many, [(cfg, i, runs // parts) for i in range(parts)]) for f in part]
    wins = [f for f in fights if f[0] == "win"]
    result = {
        "runs": len(fights),
        "win_rate": len(wins) / len(fights),
        "time_to_kill_s": sum(f[1] for f in wins) / len(wins) / 1e6 if wins else None,
        "player_dps": sum(f[2] / (f[1] / 1e6) for f in fights) / len(fights),
        "hp_left_on_win": sum(f[3] for f in wins) / len(wins) if wins else None,
        "seconds": time.perf_counter() - start,
    }
    print(json.dumps(result))


if __name__ == "__main__":
    main()
