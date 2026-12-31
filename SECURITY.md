# Security

OpenSupcom reads maps, textures, models and sounds that people download from each other, and
messages from other computers in a network game. A file or a message that crashes it, or worse, is a
security problem. The readers for them are tested with damaged input, but that does not find everything.

## Reporting

Please do not open a public issue. Use **Report a vulnerability** on the *Security* tab of the repository; only the
maintainers see it. Add the file or the steps, and the first line of the log, which names the build.

This is a hobby project, done in spare time, so an answer can take a while. You will be named in the fix if you like.

Only the newest version is looked after. Problems in the original game or in FAF belong to their makers.

## What a script can do on your computer

**In the menu and in a match: not much.** The scripts of the game, of FAF and of maps do not get Lua's `io` and `os`, so they
cannot open your files or start programs. They read only the folders and archives that the start file has named, and only
scripts in source form are run. What they can do outside the game is what the game's own menus need: change its settings,
list and delete saved games and replays in its own folder, put the folder of a deleted profile into the trash, open a web
page (`http` or `https`) in your browser, and connect to a network game. A way to do more than that is a security problem
too. `tests/test_script_sandbox.cpp` has the tests.

**The start file: read all your files, and change none.** Before the menu one script runs that says which folders and archives
belong to the game. It gets `io` and `os`, as in the original, and with them it can read every file that you can read. It cannot
start programs, and it can write, rename and delete in one folder alone, `Gas Powered Games` beside your settings. The original
game keeps its cache in a folder of that name, and FAF's start file empties it; here that is ours, and the original's stays as it
is. What the script tries elsewhere is refused and stands in the log. A way round that is a security problem too: the rule is in
`src/lua/start_script_files.cpp`, and `tests/test_start_script_files.cpp` has the tests. When the script has ended, its Lua state is
closed, and no other script gets into it.

- For the original game the start file is our own, `src/bootstrap/lua/init_retail.lua`.
- For FAF it is `bin/init_faf.lua` in FAF's data folder. It loads `fa_path.lua` from the same data folder, and could load any
  other file.
- With `--init` it is the file that you name.

It could name a folder of yours as one of the game's. The scripts of the menu could then read what is in there and open a web page
with it. So use only a FAF folder that comes from the FAF client itself or from a computer you trust, and do not start with an init
file that a stranger gave you.

## What OpenSupcom changes on your computer

Files in its own folders: your settings, saved games and replays, its logs, and a cache for sounds. The folders of the game and of
FAF are only read. `tools/check_own_folders.py` plays both games in a made-up home folder and compares everything around our
folders before and after, and `tools/audit_file_writes.py` looks after the places in the source that write a file.
