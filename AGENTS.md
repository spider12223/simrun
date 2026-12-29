# Working on simrun

This file is for AI assistants that change simrun itself. To *use* simrun, read [skills/simrun/SKILL.md](skills/simrun/SKILL.md).

- Build and run every test: `./build.ps1` (Windows) or `./build.sh` (Linux, macOS). One suite: `./build.ps1 -Suite combat`.
- Sanitizer build: `./build.ps1 -Preset windows-asan` or `./build.sh unix-asan`. Run it after changing C++.
- Write the failing test first. Tests are in `tests/`, one file per module, with answers worked out by hand where possible.
- `src/core/` is shared, `src/modules/` has one file per module, `examples/` has one scenario per module (built into the program).
  A new module: [docs/ADDING_A_MODULE.md](docs/ADDING_A_MODULE.md).

Rules that must stay true:

- Same scenario, seed and build give the same answer on any number of threads. Random numbers come only from `core/rng.hpp`.
- stdout is one JSON object, logs go to stderr. Errors name the exact field, the problem and what was expected.
- Scripts cannot reach files, the system or other runs, and stop at their limits.
- No network code. Libraries are pinned with a checksum in `cmake/dependencies.cmake`, and none may be GPL or AGPL.
- Speed claims in the README come from the scripts in `bench/`. Change the numbers only by running them,
  then draw the README pictures again: `python assets/make.py <simrun>`.
