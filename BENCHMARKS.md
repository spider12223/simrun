# Speed comparison

The same fight (examples/combat.toml) written three times: plain Python (`bench/combat.py`), plain C#
(`bench/csharp`), and simrun. Made by `python bench/run.py <simrun>`.

Computer: Windows 11, 16 processor threads, Python 3.13.0, .NET 10.0.301.
Times cover the whole program from start to finish, best of 3, nothing else running at the same time.
Each program gets enough fights to run for a while, so compare the fights per second.

| Program | Fights | Seconds | Fights per second | Compared with Python on one core |
|---|---:|---:|---:|---:|
| Python 3 (one core) | 20,000 | 0.79 | 25,472 | 1.0x |
| Python 3 (16 processes) | 200,000 | 1.58 | 126,373 | 5.0x |
| C# .NET (one thread) | 500,000 | 0.60 | 837,322 | 32.9x |
| C# .NET (16 threads) | 5,000,000 | 0.79 | 6,305,616 | 247.6x |
| simrun, Lua formula (one thread) | 100,000 | 0.34 | 291,834 | 11.5x |
| simrun, Lua formula (16 threads) | 1,000,000 | 0.30 | 3,343,073 | 131.2x |
| simrun, built-in formula (one thread) | 500,000 | 0.52 | 956,128 | 37.5x |
| simrun, built-in formula (16 threads) | 5,000,000 | 0.68 | 7,375,101 | 289.5x |
| simrun, Lua formula with ever-changing inputs (16 threads) | 500,000 | 0.65 | 769,288 | 30.2x |

A normal 10,000-fight test, including program start:

- Python 3 (one core): 403 ms
- C# .NET (16 threads): 88 ms
- simrun, Lua formula (16 threads): 15 ms

## Do they agree?

- Without randomness (no crits, all hits land) all three give the same win rate, time, DPS and HP: **yes**
- With randomness the win rates differ by no more than chance allows: **yes**

| Program | Win rate | Time to kill (s) | Player DPS | HP left on win |
|---|---:|---:|---:|---:|
| Python 3 (one core) | 0.6750 | 37.478 | 159.53 | 81.53 |
| Python 3 (16 processes) | 0.6776 | 37.486 | 159.49 | 81.76 |
| C# .NET (one thread) | 0.6787 | 37.484 | 159.50 | 81.74 |
| C# .NET (16 threads) | 0.6776 | 37.485 | 159.50 | 81.53 |
| simrun, Lua formula (one thread) | 0.6782 | 37.489 | 159.47 | 81.58 |
| simrun, Lua formula (16 threads) | 0.6777 | 37.487 | 159.49 | 81.52 |
| simrun, built-in formula (one thread) | 0.6781 | 37.488 | 159.48 | 81.48 |
| simrun, built-in formula (16 threads) | 0.6778 | 37.486 | 159.49 | 81.52 |
| simrun, Lua formula with ever-changing inputs (16 threads) | 0.6781 | 37.488 | 159.48 | 81.48 |

## Read this fairly

- simrun with every core against Python with every core is 26x (Lua formula) or 58x (built-in formula).
- A script cannot remember anything, so simrun reuses its answer when the same inputs come back. Most damage
  formulas see only a few different inputs. The last row shows the worst case, where inputs never repeat.
- A formula that rolls dice can never reuse an answer. In the two big simulations in sim/, where every hit or kill
  rolls dice in Lua, simrun was 12 to 18 times as fast as Python on one core, but only 1.5 to 2 times as fast as
  Python on every core.
- simrun also works out ranges and percentiles; the Python and C# versions only work out averages.
- C# compiled for one exact job can match or beat a general engine. simrun's advantage over C# is that nothing
  needs writing or compiling, results are repeatable, and time and memory limits are built in.

## Very large jobs

All 16 processor threads, default memory limit (4 GB). Made by `python bench/large.py <simrun>`.

| Job | Seconds | Result |
|---|---:|---|
| combat: 10 million fights | 2.8 | win rate 0.6777 |
| timing: 5 million fights of 2 minutes at 60 ticks per second | 4.0 | DPS 258.163 |
| custom: 5 million drop-rate runs in Lua | 5.2 | 95.7978 kills on average |
| physics2d: 100,000 throws with walls and knockback | 4.1 | hit rate 0.7366 |
| path: flying across 8400 x 2400 tiles (a large Terraria world) | 2.4 | 11,200,717 states explored |
| path: walking and jumping across 8400 x 2400 tiles | 8.5 | 35,594,792 states explored |
| skilltree: 1,500 nodes, 100 points | 2.9 | best found, not proven; 4,800,000 builds tried |
| beat: 10 minutes of CD-quality stereo sound | 1.4 | 140.0 BPM (real: 140) |
