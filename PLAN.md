# simrun plan

One small program, `simrun`, that reads a TOML scenario, runs a game simulation in a
limited child process, and prints a short JSON result.

## Tools found on this computer (nothing needed installing)
- Windows 11, 16 threads. MSVC 14.51 (Visual Studio 2026) for release, clang-cl 20.1.8 for sanitizers.
- CMake 4.3, Ninja 1.13, Git 2.52, Python 3.13, .NET SDK 10.0.
- WSL Ubuntu 24.04 with GCC 13: used to check the Linux build.

## Pinned libraries (all MIT or zlib licensed)
| Library | Version | Used for |
|---|---|---|
| toml++ | 3.5.2 | reading scenarios |
| nlohmann/json | 3.12.0 | output |
| Lua | 5.4.9 | formulas (5.5 exists, but sol2 3.5.0 only supports up to 5.4) |
| sol2 | 3.5.0 | C++ to Lua glue |
| doctest | 2.5.3 | tests |
| Box2D | 3.2.0 | 2D physics |

## How it fits together
- `src/cli.cpp`: commands. The parent process starts itself again as a child, enforces limits, prints JSON.
- `src/core/scenario.*`: one schema per module drives validation, defaults and `simrun schema`.
- `src/core/rng.hpp`, `stats.hpp`, `parallel.hpp`, `lua.*`, `process.*`: shared building blocks.
- `src/modules/*.cpp`: one file per module. `examples/*.toml`: one example each, built into the program.

## Part A milestones
- [x] 1. Core: setup, command line, scenarios, PRNG, statistics, thread pool, limits, JSON, tests
- [x] 2. combat
- [x] 3. Speed check against Python and C# (BENCHMARKS.md)
- [x] 4. timing
- [ ] 5. path
- [ ] 6. skilltree
- [ ] 7. physics2d
- [ ] 8. beat
- [ ] 9. sweep
- [ ] 9b. custom: one Lua function per run, for drop rates and regular (non-game) projects. Added after the
      request that simrun must also fit regular projects and very large simulations.
- [ ] 9c. Large-scale check: millions of runs, huge maps, big skill trees
- [ ] 10. README, docs/ADDING_A_MODULE.md, install script
- [ ] Clean build, all tests (release, sanitizer, Linux), install, run from another folder

## Part B
- [ ] Read current Claude Code docs, back up ~/.claude files
- [ ] Skill with one example per module
- [ ] CLAUDE.md section
- [ ] Permissions
- [ ] Hook
- [ ] Test everything
