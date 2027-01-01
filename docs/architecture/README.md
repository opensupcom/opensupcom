# Architecture overview

OpenSupcom is a C++ engine that hosts the shipped Lua and data rather than
replacing game policy with a parallel C++ ruleset. The intended boundary is:
Lua owns gameplay policy; the engine supplies runtime capabilities, state,
lifetime, rendering, I/O, and the Moho-compatible binding surface that real
scripts require.

## Runtime shape

The executable is assembled from focused libraries under `src/`:

- `app/` coordinates process and session lifecycle;
- `config/` and `platform/` know the options, the settings file and where an
  operating system keeps things; `content/` finds and checks the installed game;
- `bootstrap/` is the setup screen, which has to work without the game;
- `vfs/`, `map/`, and `blueprints/` load game content;
- `lua/` owns Lua states, loading, and engine bindings;
- `sim/` owns deterministic simulation state and transitions;
- `picture/` is what a match hands over after each tick to whoever shows it: plain data that
  nobody changes afterwards. The renderer draws from it alone and has no way to the match,
  which `tools/include_boundary.py` checks. The mouse, the interface's scripts and whether a
  building may stand somewhere still look into the match itself;
- `ui/` owns the MAUI-facing control model and input bridge;
- `renderer/`, `audio/`, and `video/` provide presentation backends;
- `core/` contains what all of them share. It depends on no higher layer, but for
  `game_state`, which knows Lua, and `localization`, which reads from `vfs/`;
- `main.cpp` reads the options and starts everything, `setup_screen.cpp` asks for
  the game's folder, and `windowed_session.cpp` is the frame loop;
- `scripts/` runs our own Lua: `.lua` files in a `scripts` folder beside the code
  that uses them, which the build packs into the program; and
- `diagnostics/` holds the tests and reports that need a running engine, in files by
  topic; `gates.hpp` and `integration_tests.hpp` list them. They are still part of the
  program.

What a player does in a match is a `sim::SimInput`: an order, a call of the simulation's
scripts, or a mode of a unit. It says whose it is, and all of it goes through one function,
`SimState::take_input`, which asks whether that player may. The interface sends it with
`send_input`; in a network match an order goes to the others first. Which army is on the
screen is no input, and the engine decides nothing in the match by it. That is why a match can be
[written into a file and played again](replays.md).

The front end and a match have different lifetimes. `AppRuntime` and
`SessionRuntime` express that direction, but the separation is not yet complete:
the tests that need a running engine are still compiled into the main executable, and
some of a match's state lives as long as the program.

## The match beside the drawing

With `"match": {"ownThread": true}` in `config.json`, or `--match-thread on`, the match is calculated on a thread of
its own, as in the original. Without it a beat and the frames take turns on one thread. That is what the tests without a
window, their pictures and a network match do in any case, and it is off for players until it has been played enough.

Two things are never at the same time: a beat, and anything that asks the match. A frame goes like this:

1. It waits for the image that it will draw into, which with vertical sync is most of its time.
2. Is the beat over? Then the match rests until the interface's scripts have done their part of the frame. They hear of
   the beat, get what was clicked and typed, and may ask the match and change it as on one thread.
3. The next picture is drawn when its time has come, 0.1 s after the one before, and not when it is ready. So the
   drawing is one beat behind the match, and an order is seen in the same frame because its line is written into the
   picture that is on the screen.
4. As soon as nothing in the frame asks the match any more the next beat begins, when it is due, while the picture is
   still being drawn. In a large battle that is the longer part of a frame.

If the beat of step 2 is not over, the frame only draws. The camera goes on, clicks and keys wait for the next frame,
and if the next picture should have been there by now, the units stand still until it is.

What keeps the two apart: `MatchThread` (`core/`) has one owner of the match at a time and hands over with it whatever
it has written; `picture::Picture` never changes once somebody has it; `lua::match_of()` is the only way from the
interface's Lua state to the match, and it says so in the log and waits when somebody comes at the wrong time. Whoever
adds something to a frame outside of step 2 can only use the picture: in `Renderer::render()` that is all that comes
after `let_go()`. `BeatClock` decides when a beat begins and when it is shown. `"beginLater": 40` in the same place of
`config.json` lets it wait 40 ms for orders, which are carried out so much sooner, and leaves the beat 60 ms. After a
beat that was late the next ten do not wait.

The match is the same in both ways, to the last bit: a tick goes by what was sent before it and by nothing else.
[Verification gates](../testing/gates.md) says how that is tested.

## Compatibility boundary

The engine offers a function to the scripts because the original's program or FAF's
offers it, on the same class and in the Lua state where it belongs. The few others have
their reason in `tools/invented_triage.tsv`, and `tools/binding_ledger.py --check` fails
for one without. Where shipped Lua defines a method, the engine must not install a
fallback that shadows that policy merely to make a path appear to work.

Three lists keep the structure as it is, and a check fails when the source and a list
differ: `tests/data/include-boundary.tsv` has which layer includes which,
`tests/data/unordered-iteration-audit.tsv` has every loop over a hash table, because an
order that differs between computers would let a match drift apart, and
`tests/data/sim-writes.tsv` has what the interface and the renderer may change in a match.
[Verification gates](../testing/gates.md) says how to run them. The rules that keep a match
[the same on every system](../same-on-every-system.md) have a page of their own.

## What a picture is made of

A frame is drawn in the order of the original: the sky, the ground, the bodies on it, effects and
bodies under the water, the water, bodies that can be seen through, effects, and shields. Then come
the fog and shimmering air, which bends a copy of all that. Which of these a body belongs to is not
our choice; the game's shader files say it for each technique, and
`src/blueprints/technique_table.cpp` has it.

How far away a body is drawn is in its blueprint: as long as the view, at the depth of the
body, is no more than 16 ogrids wider than the last `LODCutoff` of its mesh. The option Level Of
Detail makes everything count as 1.2, 1.0 or 0.9 times as far away (Low, Medium, High). The
number of pixels does not matter. A unit has a strategic icon from `IconFadeInZoom` on, and is
drawn under it until its own limit. `mesh_in_reach` in `src/renderer/mesh_cache.cpp` has the rule.

How good a picture is follows the options of the game's screen, through the same console variables as in the
original; `PresentationSwitches` reads them once a frame, and what it needs is made anew when one has changed.
The original's engine names a default for each when it starts, always the modest middle; `device_options.lua`
names the best that an option offers, and Off for Anti-Aliasing. Fidelity has two steps, because Low was made for the
chips of 2004: Normal is the original's Medium. The detail of the ground is a setting of our own, in the setup screen.

## Evidence and change rules

For behavioral work:

1. make the fault happen as it does in a match;
2. keep a test that fails without the correction;
3. check both the original's files and FAF's where they differ; and
4. do not take a unit test for proof of what a script does over a whole match, or of
   what is on the screen.

[Compatibility contract](../compatibility-contract.md) says what counts as proof.
