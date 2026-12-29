# Speed comparison

The same fight (examples/combat.toml) written three times: plain Python (`bench/combat.py`), plain C#
(`bench/csharp`), and simrun. Made by `python bench/run.py <simrun>`.

Computer: Windows 11, 16 processor threads, Python 3.13.0, .NET 10.0.301.
Times cover the whole program from start to finish, best of 3, nothing else running at the same time.
Each program gets enough fights to run for a while, so compare the fights per second.

| Program | Fights | Seconds | Fights per second | Compared with Python on one core |
|---|---:|---:|---:|---:|
| Python 3 (one core) | 20,000 | 0.69 | 28,812 | 1.0x |
| Python 3 (16 processes) | 200,000 | 1.31 | 152,247 | 5.3x |
| C# .NET (one thread) | 500,000 | 0.56 | 887,946 | 30.8x |
| C# .NET (16 threads) | 5,000,000 | 0.65 | 7,730,923 | 268.3x |
| simrun, Lua formula (one thread) | 100,000 | 0.39 | 256,701 | 8.9x |
| simrun, Lua formula (16 threads) | 1,000,000 | 0.27 | 3,656,469 | 126.9x |
| simrun, built-in formula (one thread) | 500,000 | 0.53 | 936,568 | 32.5x |
| simrun, built-in formula (16 threads) | 5,000,000 | 0.68 | 7,364,238 | 255.6x |
| simrun, Lua formula with ever-changing inputs (16 threads) | 500,000 | 0.65 | 773,116 | 26.8x |

A normal 10,000-fight test, including program start:

- Python 3 (one core): 397 ms
- C# .NET (16 threads): 92 ms
- simrun, Lua formula (16 threads): 15 ms

## Do they agree?

- Without randomness (no crits, all hits land) all three give the same win rate, time, DPS and HP: **yes**
- With randomness the win rates differ by no more than chance allows: **yes**

| Program | Win rate | Time to kill (s) | Player DPS | HP left on win |
|---|---:|---:|---:|---:|
| Python 3 (one core) | 0.6750 | 37.478 | 159.53 | 81.53 |
| Python 3 (16 processes) | 0.6776 | 37.486 | 159.49 | 81.76 |
| C# .NET (one thread) | 0.6772 | 37.487 | 159.49 | 81.45 |
| C# .NET (16 threads) | 0.6777 | 37.485 | 159.50 | 81.58 |
| simrun, Lua formula (one thread) | 0.6782 | 37.489 | 159.47 | 81.58 |
| simrun, Lua formula (16 threads) | 0.6777 | 37.487 | 159.49 | 81.52 |
| simrun, built-in formula (one thread) | 0.6781 | 37.488 | 159.48 | 81.48 |
| simrun, built-in formula (16 threads) | 0.6778 | 37.486 | 159.49 | 81.52 |
| simrun, Lua formula with ever-changing inputs (16 threads) | 0.6781 | 37.488 | 159.48 | 81.48 |

## Read this fairly

- simrun with every core against Python with every core is 24x (Lua formula) or 48x (built-in formula).
- A script cannot remember anything, so simrun reuses its answer when the same inputs come back. Most damage
  formulas see only a few different inputs. The last row shows the worst case, where inputs never repeat.
- simrun also works out ranges and percentiles; the Python and C# versions only work out averages.
- C# compiled for one exact job can match or beat a general engine. simrun's advantage over C# is that nothing
  needs writing or compiling, results are repeatable, and time and memory limits are built in.
