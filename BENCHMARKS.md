# Speed comparison

The same fight (examples/combat.toml) written three times: plain Python (`bench/combat.py`), plain C#
(`bench/csharp`), and simrun. Made by `python bench/run.py <simrun>`.

Computer: Windows 11, 16 processor threads, Python 3.13.0, .NET 10.0.301.
Times cover the whole program from start to finish, best of 3, nothing else running at the same time.
Each program gets enough fights to run for a while, so compare the fights per second.

| Program | Fights | Seconds | Fights per second | Compared with Python on one core |
|---|---:|---:|---:|---:|
| Python 3 (one core) | 20,000 | 0.69 | 28,825 | 1.0x |
| Python 3 (16 processes) | 200,000 | 1.29 | 154,819 | 5.4x |
| C# .NET (one thread) | 500,000 | 0.57 | 883,114 | 30.6x |
| C# .NET (16 threads) | 5,000,000 | 0.80 | 6,281,427 | 217.9x |
| simrun, Lua formula (one thread) | 100,000 | 0.33 | 302,813 | 10.5x |
| simrun, Lua formula (16 threads) | 1,000,000 | 0.29 | 3,408,735 | 118.3x |
| simrun, built-in formula (one thread) | 500,000 | 0.53 | 942,601 | 32.7x |
| simrun, built-in formula (16 threads) | 5,000,000 | 0.72 | 6,931,084 | 240.5x |
| simrun, Lua formula with ever-changing inputs (16 threads) | 500,000 | 0.54 | 933,555 | 32.4x |

A normal 10,000-fight test, including program start:

- Python 3 (one core): 415 ms
- C# .NET (16 threads): 92 ms
- simrun, Lua formula (16 threads): 15 ms

## Do they agree?

- Without randomness (no crits, all hits land) all three give the same win rate, time, DPS and HP: **yes**
- With randomness the win rates differ by no more than chance allows: **yes**

| Program | Win rate | Time to kill (s) | Player DPS | HP left on win |
|---|---:|---:|---:|---:|
| Python 3 (one core) | 0.6750 | 37.478 | 159.53 | 81.53 |
| Python 3 (16 processes) | 0.6776 | 37.486 | 159.49 | 81.76 |
| C# .NET (one thread) | 0.6779 | 37.482 | 159.51 | 81.47 |
| C# .NET (16 threads) | 0.6783 | 37.485 | 159.50 | 81.52 |
| simrun, Lua formula (one thread) | 0.6782 | 37.489 | 159.47 | 81.58 |
| simrun, Lua formula (16 threads) | 0.6777 | 37.487 | 159.49 | 81.52 |
| simrun, built-in formula (one thread) | 0.6781 | 37.488 | 159.48 | 81.48 |
| simrun, built-in formula (16 threads) | 0.6778 | 37.486 | 159.49 | 81.52 |
| simrun, Lua formula with ever-changing inputs (16 threads) | 0.6781 | 37.488 | 159.48 | 81.48 |

## Read this fairly

- simrun with every core against Python with every core is 22x (Lua formula) or 45x (built-in formula).
- A script cannot remember anything, so simrun reuses its answer when the same inputs come back. Most damage
  formulas see only a few different inputs. The last row shows the worst case, where inputs never repeat.
- A formula that rolls dice can never reuse an answer, so it is slower. Damage spread, crits and three kinds of armor
  are built in, so most fights need no formula at all.
- simrun also works out ranges and percentiles; the Python and C# versions only work out averages.
- C# compiled for one exact job can match or beat a general engine. simrun's advantage over C# is that nothing
  needs writing or compiling, results are repeatable, and time and memory limits are built in.

## Two game updates

Two invented but realistic questions, with the scenario files in [sim/](sim). The Python versions were written separately
([sim/check.py](sim/check.py)), and their answers agree. "Cores used" counts processor threads. Made by `python bench/updates.py <simrun>`.

**How much HP should a new boss have?** Every hit has a hit chance, a crit chance and random damage. One fight is about 450 hits.

| Program | Cores used | Per second | Speed | Answer |
|---|---:|---:|---:|---|
| Python | 1 | 9,157 | 1.0x | wins 0.421, 99.2 s to kill |
| Python | 16 | 76,008 | 8.3x | wins 0.419, 99.2 s to kill |
| simrun | 1 | 152,987 | 16.7x | wins 0.420, 99.2 s to kill |
| simrun | 16 | 1,355,554 | 148.0x | wins 0.420, 99.2 s to kill |

Comparing 49 designs (7 HP values x 7 armor values) with 100,000 fights each took 4.7 seconds.

**Which drop rate lets players finish a season?** One run is one player's 90 days: about 8,600 kills and 300 upgrades.

| Program | Cores used | Per second | Speed | Answer |
|---|---:|---:|---:|---|
| Python, a roll for every kill | 1 | 1,327 | 1.0x | 0.594 finish |
| Python, a roll for every kill | 16 | 10,825 | 8.2x | 0.591 finish |
| Python, same shortcut as simrun | 1 | 2,378 | 1.8x | 0.581 finish |
| Python, same shortcut as simrun | 16 | 18,630 | 14.0x | 0.589 finish |
| simrun | 1 | 7,571 | 5.7x | 0.592 finish |
| simrun | 16 | 58,935 | 44.4x | 0.591 finish |

## Very large jobs

All 16 processor threads, default memory limit (4 GB). Made by `python bench/large.py <simrun>`.

| Job | Seconds | Result |
|---|---:|---|
| combat: 10 million fights | 2.8 | win rate 0.6777 |
| timing: 5 million fights of 2 minutes at 60 ticks per second | 3.9 | DPS 258.163 |
| custom: 5 million drop-rate runs in Lua | 0.8 | 95.8463 kills on average |
| physics2d: 100,000 throws with walls and knockback | 4.1 | hit rate 0.7366 |
| path: flying across 8400 x 2400 tiles (a large Terraria world) | 2.5 | 11,200,717 states explored |
| path: walking and jumping across 8400 x 2400 tiles | 9.3 | 35,594,792 states explored |
| skilltree: 1,500 nodes, 100 points | 2.9 | best found, not proven; 4,800,000 builds tried |
| beat: 10 minutes of CD-quality stereo sound | 1.4 | 140.0 BPM (real: 140) |
