# A match in a file

Every skirmish that is played in the window is written into `replays/<profile>/LastGame.OSCReplay`, beside the
player's settings, over the one before. The file stays on the computer. It cannot be opened from the menu yet. On the
command line `--record <file>` writes any match, also one without a window, and `--replay <file>` plays it again without
a window and compares:

| Exit code | The match |
|---|---|
| 0 | is the same to its last tick, or to the last one in a file that breaks off |
| 1 | becomes another one, and the message names the first tick that differs |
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
   - every ten ticks, and before the first, the checksum of `SimState::compute_sync_checksum`: the armies' stores, and for
     each entity its place, health and army, how often chance was asked, and the next numbers of entities and orders;
   - the end: the last tick, and whether the game was over or the player left. A file without it broke off.

Each record is given to the system at once, so after a crash the file is good up to that moment. A reader stops where
something makes no sense and keeps what came before.

A change of the layout needs another `kReplayFormat`. A new field of `SessionConfig` does not compile until the file
has it too.

## What is not in it

- What belongs to the watcher: the army on the screen, the camera, the selection, the pause and the speed.
- The orders of computer players and scripts. They give them again.
- Anything that tells who somebody is, but for the names of the players and what they wrote to each other in FAF, whose
  chat goes through the simulation.
- What the scripts themselves hold, in the checksum: FAF keeps the time of the computer's clock there.
- Mods, which the engine does not support yet, and any file of the game or of the map.

## Which matches are not written

- A match that is itself played from a file.
- A mission in the window. In the original the table that a mission starts with says `createReplay = false`
  (`SinglePlayerLaunch.lua`). `--record` writes one all the same.
- A match on a LAN. What its players send by other ways than orders, such as a gift or a pause, does not reach the
  other computers yet, so no file would have all of it.

`SessionIsReplay()` says yes in a match that is played from a file, in FAF also to the simulation's scripts, and the
player at the computer commands nothing. FAF then counts more for the watcher; the match is the same.
`replay_gate_*` in the tests checks that, with both games.
