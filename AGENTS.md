# AGENTS.md

[CONTRIBUTING.md](CONTRIBUTING.md) is binding for assistants too. This page adds what it does not say.

## Where things are

| Subject | Place |
|---|---|
| Layers, what may include what, order of drawing | [docs/architecture](docs/architecture/README.md) |
| Functions offered to Lua: `sim_*` in a match, `ui_*` in the interface | `src/lua/bindings/`; which exist and why: [refs](refs/README.md) |
| Units, weapons, orders, movement, economy | `src/sim/` |
| Drawing; most shaders are text in `shader_utils.cpp` | `src/renderer/` |
| What FAF's engine does differently | `faf_*` in `src/core/game_profile.hpp` |
| Command line options, and the tests behind them | `src/config/command_line.cpp`, `src/main.cpp` |
| Tests without the game | `tests/test_*.cpp` (Catch2) |
| Tests in a running match | `tests/sim_scripts/*.lua`, `src/diagnostics/` |
| Running tests, known exceptions | [docs/testing/gates.md](docs/testing/gates.md) |

## Deciding what is right

- The original program is the measure. FAF's changes apply only when FAF's files are played.
- Read the shipped Lua before writing C++. What the scripts decide, the engine only makes possible. No Lua shims.
- Original behaviour not found out: say so and stop. No invented constants.
- A new test reads a value from the installed game and checks what follows from it. It never contains the value; the few older
  ones that do are listed in `gates.md`.
- Never record a baseline anew or loosen a limit to get a test green. Say what moved and why.

## Never commit

Files, pictures, code (also translated), disassembly or texts of the game or FAF, or paths of your machine.
[What may be quoted](CONTRIBUTING.md#what-must-never-be-in-a-pull-request)

## Build and test

```bash
./build.sh --no-start                        # once: fetches tools and libraries, builds all
export PATH="$PWD/.deps/bin:$PATH"           # its CMake, if there is no other
set -a; source ./.opensupcom.env; set +a     # without `set -a` the tests skip
cmake --build build-rel -j 8                 # all targets, or the test program is an old one
ctest --test-dir build-rel --output-on-failure -R <name>
./build-rel/tests/osc_tests "[lua]"          # unit tests by tag
```

- `.opensupcom.env` has the folders of the game and of MoltenVK. Copy `.opensupcom.env.example` and fill it in; without it
  only the tests that need no game run.
- `ctest` counts skipped tests as passed: read their number. One `ctest` at a time in a build folder.
- Prove a new test: undo the fix, build, see it fail, put the fix back.
- Set `OSC_NO_WINDOW=1`, so that no window opens on somebody's screen.
- `opensupcom --help` and `--help-tests` list all options. Exit codes: 0 passed, 1 failed, 2 wrong command line.
- A new source file goes into the `CMakeLists.txt` of its folder, for `src/diagnostics/` into the one at the top; nothing is
  found by itself.

## Traps

- The game's Lua is not standard: `^` is a bitwise XOR, `lua_Number` is a 32-bit float, reading a field of nil gives nil.
- Armies count from 1 in Lua and from 0 in C++. Bones count from 0 in both.
- `src/sim/` has to calculate the same on every computer: no clock, no result that depends on the order of a hash table, no
  `std::sin` and the like, but `maths::sin`. All the rules: [docs/same-on-every-system.md](docs/same-on-every-system.md).
- `tests/data/*-audit.tsv` judge single places in the code, known by the text around them. If you change such a place, its test
  fails until you have looked at it again and written a new row.
- A function for Lua that neither the original nor FAF has on that class fails `binding_ledger_check`.
- Lua of our own, beyond eight lines, stands in a `.lua` file in a `scripts` folder, not in C++ (`lua_in_cpp`).
- About half of the shipped Lua files are not valid UTF-8, and some versions of `grep` skip them silently. Search with
  `tools/search_corpus.py`; an empty `grep` proves nothing.
- The simulation stands still without a message: a Lua thread never yields. `OSC_RUNAWAY_WATCHDOG=10000000` logs its stack
  and local variables.

## Looking at a frame

Do this whenever you touch drawing: a wrong picture passes every other test. No window appears, and the program ends by itself.

```bash
./build-rel/opensupcom --init "$OSC_FAF_INIT" --fa-path "$OSC_FA_PATH" \
  --map /maps/SCMP_009/SCMP_009_scenario.lua --capture-frames 60,180 --capture-dir /tmp/capture \
  --camera-x 512 --camera-z 512 --camera-dist 60      # writes frame_60.png, frame_180.png
```
