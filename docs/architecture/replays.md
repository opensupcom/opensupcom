# A match in a file

Every skirmish that is played in the window is written into `replays/<profile>/LastGame.OSCReplay`, beside the
player's settings, over the one before. The file stays on the computer. The name is the game's own text for it, so it is
another one in another language: by that name the scripts keep the player from saving over it.

## Watching one

The menu's list, its dialog and the interface of a replay are the game's scripts. What the engine does for them:

- `LaunchReplaySession(file)` reads the file, and the frame loop starts the match as it starts every other
  (`enter_match`). A file that cannot be played gives the player a sentence with the reason, and the list stays.
- Whoever watches begins with every army on the screen and may choose any (`SimState::may_watch`; a player may look at their
  own only). They are nobody's player, so `SimState::send_input` lets nothing of theirs through, and the match stays the
  recorded one whatever they click.
- The speed can always be changed.
- At the last recorded tick the match stands still and the scripts say "Replay over". It stops as well at the first checksum
  that is not the recorded one, and then the player reads what is different here (`ReplayPlayer`, `why_it_parted`).
- `CopyCurrentReplay` saves the match on the screen under another name. FAF's score screen has no button for that, so there is a
  box of ours on it (`src/app/score_corner.hpp`). It takes only names that the game's list can open again.

A frame plays ticks for 12 ms at the most and is then drawn (`src/core/due_ticks.hpp`). Ticks that the speed asks for on top
are dropped and not owed, so the picture stays fluent at any speed. The same holds for a match that is played. FAF allows a
speed of +50, which no machine keeps: that is as fast as it can. `GetSimRate` says what was kept, and FAF's score panel shows
it beside the speed that was asked for.

## On the command line

`--record <file>` writes any match, also one without a window, and `--replay <file>` plays it again without
a window and compares:

| Exit code | The match |
|---|---|
| 0 | is the same to its last tick, or to the last one in a file that breaks off |
| 1 | becomes another one, and the message names the first tick that differs and the parts of the match that do |
| 2 | cannot be played: the file cannot be read, its map is missing, or it belongs to the other game |

A file from another version of OpenSupcom, or one that was played with other scripts, is played as far as it agrees. The
message says what is different.

## Why it is enough

Between two ticks nothing but a `SimInput` changes the simulation ([overview](README.md#runtime-shape)), and in a tick
nothing outside of it is asked: chance comes from one stream with a seed, and the garbage of the scripts is collected at
fixed ticks. So the start, and each input with its tick, are the whole match.

## What is in it

All numbers are little-endian, and a text has its length before it. `src/app/replay_file.cpp` reads and writes it.

1. `OSCR`, the number of the format, the length of the head.
2. The head: version and commit of the program; the original or FAF, with its version; a checksum of the scripts, blueprints,
   bones and animations, and one of the map; the seed; how many players there are; how many ticks lie between two
   collections of garbage; and the whole `lua::SessionConfig`: map, armies, options, and for a mission its table.
3. Records, each with its kind, its tick and its length:
   - an input, sent after that tick and before the next: whose it is, the units, and the order, the call of a script or the
     mode of a unit;
   - every ten ticks, and before the first, six checksums (`src/sim/sync_parts.hpp`): how often chance was asked, with the
     next numbers of entities and orders; the armies' mass and energy; the place, health and army of each entity; the lists
     of orders; what the weapons are after and when they fire again; the threads of the scripts and when they wake;
   - the end: the last tick, and whether the game was over or the player left. A file without it broke off.

The first five decide whether it is still the same match. The threads do not, because both games' scripts start some for
whoever watches; they are only named when the match parts and they were the same until then. The checksums are 119 kB an hour.

Each record is given to the system at once, so after a crash the file is good up to that moment. A reader stops where
something makes no sense and keeps what came before.

A change of the layout needs another `kReplayFormat`. A new field of `SessionConfig` does not compile until the file
has it too.

## What is not in it

- What belongs to the watcher: the army on the screen, the camera, the selection, the pause and the speed.
- The orders of computer players and scripts. They give them again.
- Anything that tells who somebody is, but for the names of the players and what they wrote to each other in FAF, whose
  chat goes through the simulation.
- What the scripts still do once the player has pressed *End Game* and reads the score.
- What the scripts themselves hold, in the checksums: FAF keeps the time of the computer's clock there.
- Mods, which the engine does not support yet, and any file of the game or of the map.

## Which matches are not written

- A match that is itself played from a file.
- A mission in the window. In the original the table that a mission starts with says `createReplay = false`
  (`SinglePlayerLaunch.lua`). `--record` writes one all the same.
- A match on a LAN. What its players send by other ways than orders, such as a gift or a pause, does not reach the
  other computers yet, so no file would have all of it.

`SessionIsReplay()` says yes in a match that is played from a file, in FAF also to the simulation's scripts, and the
player at the computer commands nothing. FAF then counts more for the watcher; the match is the same.
`replay_gate_*` in the tests checks that, with both games, and `replay_menu_gate_*` watches one with the interface, from the
menu's button to the end, and tries to change it.
