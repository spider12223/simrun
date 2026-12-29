// The combat module's rules in plain C#.   dotnet bench.dll scenario.json RUNS [THREADS]  ->  one JSON line
using System.Diagnostics;
using System.Text.Json;

var cfg = JsonDocument.Parse(File.ReadAllText(args[0])).RootElement;
int runs = int.Parse(args[1]), threads = args.Length > 2 ? int.Parse(args[2]) : 1;
var setup = Setup.Read(cfg);
var watch = Stopwatch.StartNew();
var fights = new Outcome[runs];
if (threads == 1)
{
    var rng = new Random();
    for (int i = 0; i < runs; i++) fights[i] = Fight.Run(setup, rng);
}
else
{
    Parallel.For(0, runs, new ParallelOptions { MaxDegreeOfParallelism = threads }, () => new Random(),
        (i, _, rng) => { fights[i] = Fight.Run(setup, rng); return rng; }, _ => { });
}
double wins = 0, time = 0, hp = 0, dps = 0;
foreach (var f in fights)
{
    dps += f.Dealt / (f.Time / 1e6);
    if (f.BossHp > 0) continue;
    wins++; time += f.Time / 1e6; hp += f.Hp;
}
Console.WriteLine(JsonSerializer.Serialize(new
{
    runs,
    win_rate = wins / runs,
    time_to_kill_s = wins > 0 ? time / wins : 0,
    player_dps = dps / runs,
    hp_left_on_win = wins > 0 ? hp / wins : 0,
    seconds = watch.Elapsed.TotalSeconds,
}));

record struct Outcome(long Time, double Dealt, double Hp, double BossHp);

record struct Attack(double Damage, long Interval, double Hit, double Crit, double Mult)
{
    public static Attack Read(JsonElement a) => new(Num(a, "damage", 0), Setup.Micros(Num(a, "interval_s", 1)), Num(a, "hit_chance", 1),
        Num(a, "crit_chance", 0), Num(a, "crit_mult", 2));
    static double Num(JsonElement e, string name, double fallback) => e.TryGetProperty(name, out var v) ? v.GetDouble() : fallback;
}

record Setup(double Hp, double Armor, double Lifesteal, Attack Attack, double BossHp, double BossArmor, (double Until, Attack Attack)[] Phases, long MaxTime)
{
    public static long Micros(double seconds) => (long)Math.Round(seconds * 1e6);
    public static Setup Read(JsonElement cfg)
    {
        JsonElement p = cfg.GetProperty("player"), b = cfg.GetProperty("boss");
        double bossHp = b.GetProperty("hp").GetDouble();
        return new(p.GetProperty("hp").GetDouble(), p.GetProperty("armor").GetDouble(), p.GetProperty("lifesteal").GetDouble(),
            Attack.Read(p.GetProperty("attack")), bossHp, b.GetProperty("armor").GetDouble(),
            b.GetProperty("phases").EnumerateArray().Select(x => (bossHp * x.GetProperty("until_hp_pct").GetDouble() / 100, Attack.Read(x.GetProperty("attack")))).ToArray(),
            Micros(cfg.GetProperty("max_time_s").GetDouble()));
    }
}

static class Fight
{
    static double Damage(double raw, double armor) => Math.Max(1, raw - armor * 0.5);

    public static Outcome Run(Setup s, Random rng)
    {
        double hp = s.Hp, bossHp = s.BossHp, dealtTotal = 0;
        int phase = 0;
        long playerNext = s.Attack.Interval, bossNext = s.Phases[0].Attack.Interval;
        while (true)
        {
            bool player = playerNext <= bossNext;
            long now = player ? playerNext : bossNext;
            if (now > s.MaxTime) return new(s.MaxTime, dealtTotal, hp, bossHp);
            Attack a = player ? s.Attack : s.Phases[phase].Attack;
            if (player) playerNext = now + a.Interval; else bossNext = now + a.Interval;
            if (rng.NextDouble() >= a.Hit) continue;
            double raw = rng.NextDouble() < a.Crit ? a.Damage * a.Mult : a.Damage;
            if (player)
            {
                double dealt = Math.Min(Damage(raw, s.BossArmor), bossHp);
                bossHp -= dealt;
                dealtTotal += dealt;
                hp = Math.Min(hp + dealt * s.Lifesteal, s.Hp);
                while (phase + 1 < s.Phases.Length && bossHp <= s.Phases[phase].Until) phase++;
            }
            else hp -= Math.Min(Damage(raw, s.Armor), hp);
            if (hp <= 0 || bossHp <= 0) return new(now, dealtTotal, hp, bossHp);
        }
    }
}
