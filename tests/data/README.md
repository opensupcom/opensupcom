# Test and audit data

What the tests and audits compare with. Everything here was made for this project: by a script that counts something in our
own source or in the installed game, by a run of our own engine, or by hand. Where a file has names of units, functions or
cues in it, they are the names that the game's files use, and nothing else of them.

- `compatibility-baseline.json`: the functions our engine offers to scripts, by name.
  `tools/compatibility_baseline.py capture` makes it; a new one is a commit of its own that names the commit behind every
  name that came or went.
- `include-boundary.tsv`: which layer of the source includes which.
- `sim-writes.tsv`: what the interface and the renderer call that can change the simulation, beside the gate for a player's
  input, each with its reason.
- `unordered-iteration-audit.tsv`: loops over containers without an order, each with a judgement. A loop is known by
  the checksum of its text, not by its place.
- `water-surface-capture.json`: the water seen by a fixed camera, 16 x 16 values of brightness for each of two versions of
  FAF, with coarse tolerances. It is the exception to the rule that a test holds no value of the installed game;
  [gates.md](../../docs/testing/gates.md#tests-that-compare-with-something-recorded) has it and the other exceptions.
- `map-sweep.tsv`: how many trees, rocks and deposits each map of the game has, so that a map that is read in part is
  noticed.
- `shipped-script-faults.tsv`: faults in the game's and FAF's own scripts, by the checksum of a line. The lines themselves
  are not quoted.
- `replay-player.lua`: what the player does in the match that `tools/check_replay.py` records and plays again.
- `replay-watcher.lua`: what somebody does with replays in the menu, for `tools/check_replay_menu.py`.
- `own-folders.lua`: a player's evening from the menu to a watched replay, for `tools/check_own_folders.py`.
- `file-writes.tsv`: every place in the source that can write, delete or rename a file, with where that goes.
- `determinism-digest.tsv`: what a small made-up match calculates, as checksums.
- `faf-patch-inventory.tsv`: what FAF changes in the original program, in our own words, and whether the engine does the
  same.
- `air-*-native.json`: what functions of the original program answer to made-up input; see
  [how this was made](../../docs/how-it-was-made.md).
- `skip-census.tsv`: which test may skip, and for want of what.
- `pictures/`: small JPEG files of a picture that is a formula; how they were made is in
  `pictures/PROVENANCE.txt`.

`audio-cue-demand.tsv` is missing in a fresh copy of the source: it is a list out of the game's files.
`tools/audio_cue_demand.py` makes it from yours, and the test that reads it says so.
