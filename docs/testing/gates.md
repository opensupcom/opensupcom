# Verification gates

Run gates from repository root. Build all targets first so CTest cannot execute
a stale test binary.

## With and without the game

Without the game, `ctest` runs the unit tests and the audits, and skips what
starts a match. `ctest` counts a skipped test as passed: read the number of skips, not
only the percentage.

To run everything, copy `.opensupcom.env.example` to `.opensupcom.env`, fill in the
folders of your own copies and load it first. Loading it without `set -a` does not
hand the values on, and the tests skip; `gate_env_audit` fails when that happens.

```bash
set -a; source ./.opensupcom.env; set +a
```

All of it takes more than half an hour on a fast Mac. The pictures are drawn in a hidden window, and nothing appears on the
screen. `tools/run_suite.sh` runs the suite and checks that each skip has a reason
in `tests/data/skip-census.tsv`.

Some tests need more than the game: the capstone and pefile modules for Python (those that
read the original program), the full table that `python3 tools/pe_anchor.py --write-reference`
makes from your copy of the game, and the one that `python3 tools/parse_faf_engine_api.py --from
<clone>` makes from a clone of FAForever/fa. Both tables go into `refs/local/`, which git ignores: the texts
in them are not ours, and must not be published.

## Tests that compare with something recorded

A test should read a value from the installed game and check what follows from it
([CONTRIBUTING.md](../../CONTRIBUTING.md#changing-the-code)). These are the exceptions that we know of.

**They depend on the version of FAF.** They pass with 3836 and 3841. With another they can be red without a fault of
yours; say in a pull request which version you have.

- `water_surface_capture` compares a picture of water with a coarse one that was recorded (16 x 16
  values of brightness, `tests/data/water-surface-capture.json`), one for all versions.
- `error_invariant_threads` and `error_invariant_naval_threads` know some faults in FAF's own scripts, by a
  checksum of the line (`tests/data/shipped-script-faults.tsv`). When FAF has changed such a line, they ask
  for the entry to be taken out.

**They depend on the maps of the original game,** version 1.6.6: `map_sweep` compares how many trees, rocks and
deposits each map has (`tests/data/map-sweep.tsv`), `decal_material_capture` counts the decals of three maps and
`shield_surface_capture` the materials in one picture.

**They depend on numbers in the units' blueprints:** `carrierstorage_gate` knows how many aircraft two ships and a transport hold
and how many bones they have for it.

**They compare our program with itself, and no file of the game is in it.** `compatibility_baseline` compares
the names of the functions that we offer to scripts. `determinism_digest_pin` compares what a small made-up match
calculates, recorded on Apple Silicon; on another processor or compiler it shows whether that calculates the same.

Names of units, maps, bones and functions stand in many tests as they are in the game. A test that does not find one says so.

`terrain_normal_capture` does not belong here: it compares the light on the ground with the slope of the ground, and
nothing is recorded.

## The usual run

```bash
cmake --build build-rel
ctest --test-dir build-rel --output-on-failure
python3 tools/include_boundary.py check
python3 tools/audit_sim_writes.py --check
python3 tools/audit_unordered_iteration.py --check
python3 tools/audit_system_maths.py --check
python3 tools/audit_file_writes.py --check
python3 tools/binding_ledger.py --check
```

A headless, hidden or capturing run keeps `Game.prefs`, `savegames/` and
`replays/` in an empty temporary folder that is removed when it exits. It neither
reads nor writes the player's own. FAF's init file gets the same folder as
`LOCAL_APPDATA`; it deletes the original game's cache of shaders there, and can
change nothing anywhere else (`src/lua/start_script_files.hpp`). Pass
`--config <dir>/config.json` to choose the folder, for example to start from a
prepared profile. `config.json` itself (where the game is installed) is still the
usual one. Its log is `opensupcom-unattended.log` in the usual folder, so the
player's last six stay as they are.

`own_folders_gate_*` goes from the setup screen to a watched replay in a made-up home
folder and compares everything outside our folders before and after. A new place in the
source that writes a file fails `file_writes` until `tests/data/file-writes.tsv` says
where it goes.

The engine's options are one table, `src/config/command_line.cpp`; `--help-tests`
prints it. Exit codes: 0 passed; 1 failed; 2 did not do what the command line asks
for: an unknown option, a value that is missing or no number, a test without the
`--map` it needs or on a map that gives it no ground, `--capture-frames` without a
window. A new test is a row there, which says what it needs, and one in `kGates` or
`kSuites` (`src/main.cpp`), which says what runs.

A test, `--ticks` and a capture never show a window; `CommandLine::screen()` decides
it for every run. A plain start does show one, unless `OSC_NO_WINDOW=1` is set: then
it ends with exit code 2. Every ctest row sets it, and an agent's shell should.

A mission of the campaign can be played to its end by a machine that shoots at what the objectives name; it says what
could not be fulfilled that way, and fails when a script raises an error. That takes from half a minute to several and is no part of
`ctest`:

```bash
./build-rel/opensupcom --init "$OSC_VANILLA_INIT" --fa-path "$OSC_FA_PATH" --config /tmp/mission/config.json \
  --map /maps/X1CA_004/X1CA_004_scenario.lua --difficulty 3 --faction 2 --mission-play-test
```

The machine shoots 20 seconds after it has been told what to shoot at. With `OSC_MISSION_PATIENCE=900` it waits a quarter of
an hour each time, so that the enemy builds and attacks as long as with a player.

The type-aware unordered-iteration audit also needs Python libclang and the
compile database generated during CMake configuration:

```bash
.venv-audit/bin/python tools/audit_unordered_iteration_ast.py \
  --check --db build-rel/compile_commands.json
```

If a local execution environment blocks loopback networking, rerun only the TCP
transport tests in a normal host shell. Record both the restricted-environment
failure and host result; do not relabel a sandbox restriction as an engine pass.

## Capture output

A capture gate deletes its frames and logs when it passes. When it fails or
skips it keeps them and prints `captures kept: <folder>`; the next run of that
gate clears all but the two newest kept folders. `OSC_KEEP_CAPTURES=1` keeps
everything, passes included. A new gate gets its folders from
`tools/capture_dirs.py`; `capture_dirs_selftest` fails one that does not.

## Memory errors

```bash
set -a; source ./.opensupcom.env; set +a
tests/run_asan_smoke.sh
```

This builds `build-asan` with AddressSanitizer and UBSan, then runs
`osc_tests`, the front end, a 200-tick FAF skirmish, a launch from the FAF
lobby, and a match of ten minutes with each game. It lists each distinct error and
leaves the full reports in `build-asan/asan-logs`. Name one run (`unit`,
`frontend`, `skirmish`, `lobby`, `matches`) to repeat only that. Leak checking is
not available with AppleClang.

`matches` is for what two processors do differently: a number that is too large for a
whole one, and memory that nobody has written. Fresh memory is filled with a pattern
there, and the matches have to be the same as those of the ordinary program in
`build-rel`. Run it on a Mac and on an Intel or AMD computer before a release.

## The match beside the drawing

```bash
python3 tools/check_match_thread.py --engine build-rel/opensupcom --profile faf   # or vanilla; ctest -R match_thread
OSC_MATCH_THREAD=on ctest --test-dir build-rel -R 'replay_gate|match_end_capture'   # any test with a window
tests/run_tsan_smoke.sh
```

The first plays the same match without a window, on one thread and on two, and compares its hashes. It stretches each
beat to 60 ms and counts, by the clock on the wall, the frames that wait for one and the beats that are lost, lets
matches begin, be left and be lost in the middle of a beat, and has something go wrong in one. Two threads that disagree
do so once in a thousand runs, so a number (`OSC_STAGE_ODD_MOMENTS`) draws pauses for the places where one hands over to
the other; `--odd 1 2 3` tries three.

The last builds `build-tsan` with ThreadSanitizer, which finds memory that both use without an order between them, also
when they do not meet. It is slow. `tests/data/tsan-suppressions.txt` may only name libraries that are not ours. On
macOS 27 ThreadSanitizer itself ends the matches that come and go with a signal after some minutes, with one thread as
well as with two. What counts is then that it has reported nothing until there. A build with `-DOSC_ENABLE_ASAN=ON` gets
through them: `python3 tools/check_match_thread.py --engine <that build>/opensupcom --profile faf --part goes --short`.

## What Vulkan's validation layer says

MoltenVK forgives much that a driver on Windows or Linux need not. The layer names it, without another build; it comes with
the Vulkan SDK, or on Debian and Ubuntu as `vulkan-validationlayers`. There and on Windows the program asks for it by itself
when it is installed. For a Mac, and to have it check what waits for what, make a folder with this file
`vk_layer_settings.txt`:

```
khronos_validation.debug_action = VK_DBG_LAYER_ACTION_LOG_MSG
khronos_validation.log_filename = /tmp/layer.txt
khronos_validation.report_flags = error,warn
khronos_validation.validate_sync = true
```

```bash
VK_LAYER_SETTINGS_PATH=<that folder> VK_LAYER_PATH=<folder with VkLayer_khronos_validation.json> \
  VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation ./build-rel/opensupcom <options, with --capture-frames>
```

Run it after a change to the passes, the copies or the descriptor sets. `UNASSIGNED-non-acquired-swapchain-image-used` and
`SYNC-HAZARD-WRITE-AFTER-PRESENT` come from saving a picture that is on the screen already, which only tests do.

## Hostile files and packets

Maps and mods are downloaded, and LAN messages come from other machines. The
readers for them are tested in `tests/test_hostile_{files,mounts,packets}.cpp`, and that of
replays in `tests/test_replay.cpp` and `tests/test_input_codec.cpp`, with inputs built in the test; run them under AddressSanitizer, where most of
the original errors show:

```bash
build-asan/tests/osc_tests '[hostile]'
```

Fonts are not checked but kept out: `stb_truetype` trusts the file it is given, so
only the installation's own folder is asked for one
(`VirtualFileSystem::read_game_file`).

`parser_real_files` is the other half: every `.dds`, `.sca`, `.scm`, `.scmap`,
`.sfd` and sound bank of both installed games is read, and none may be called
malformed. It uses `osc_parser_sweep`, which also takes folders and archives by
name (FAF's `user` folder holds the downloaded maps and mods) and has two more
modes. `--hash` prints a digest of what the readers returned, to compare two
builds. `--mutate N --seed S` reads N damaged copies:

```bash
build-asan/tests/osc_parser_sweep --installed --mutate 20000 --seconds 30
```

A new reader gets a line in the tool's `readers()` table. It takes counts and
offsets through `ByteReader` (`src/core/byte_reader.hpp`) and limits them by the
bytes that are left, never by a round number.

## Compatibility baseline

Load local game-data paths as described in `docs/building/macos.md`, then run:

```bash
python3 tools/compatibility_baseline.py verify
```

It asks what must hold of any program with any game data, for vanilla and for FAF: a
skirmish of the computer runs the same twice, a session goes from game to front end to
game and back, the front end and the game are drawn, and the binding surface is the
sealed one. It requires both local profiles, and a display or MoltenVK for the pictures.

Only the binding surface is sealed. A mismatch there is a review stop: find the commit
behind every name that came or went before running `capture`. Never regenerate it merely
to make a path migration or refactor green.

A refactor that must change nothing is held against the program from before, built in a
worktree of its own. This says what differs, and at which tick the skirmish parted:

```bash
python3 tools/compatibility_baseline.py compare --against <old>/build-rel/opensupcom
```

Before handing a binary to a playtester, also run:

```bash
bash tools/verify_stamp.sh
```

That prevents a playtest binary built from an older tree from being reported as
evidence for the current commit.
