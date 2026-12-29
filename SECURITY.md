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

**The start file: everything that you can do.** Before the menu one script runs that says which folders and archives belong
to the game. It gets `io` and `os`, as in the original, and with them it can read, change and delete your files and start
programs. OpenSupcom does not check what it does. When it has ended, its Lua state is closed, and no other script gets into
it.

- For the original game the start file is our own, `src/bootstrap/lua/init_retail.lua`.
- For FAF it is `bin/init_faf.lua` in FAF's data folder. It loads `fa_path.lua` from the same data folder, and could load any
  other file.
- With `--init` it is the file that you name.

So use only a FAF folder that comes from the FAF client itself or from a computer you trust, and do not start with an init
file that a stranger gave you.
