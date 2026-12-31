# Contributing

Bug reports, fixes and builds on other systems are welcome. This is a hobby project: an answer can take a while.

## Reporting a bug

[Reporting a bug](docs/reporting-bugs.md) says where the log is and what to add. A file or a network message that crashes the
game is reported in private, see [SECURITY.md](SECURITY.md).

## Builds on Windows and Linux

The engine builds on both and passes the tests that need no files of the game. Nobody has played it there yet, so what you
find out is welcome even if it is only a part: a match that runs, a picture that is wrong, or a list of what stopped you.
Open an issue or a draft pull request and say how far you came, on which system and with which graphics card. How to build
it: [Linux](docs/building/linux.md), [Windows](docs/building/windows.md).

## Changing the code

1. Build **all** targets before you run the tests. Building only `opensupcom` leaves an old test program behind.
2. Run what [docs/testing/gates.md](docs/testing/gates.md) lists. Without the game a part of the tests skips; say so in the
   pull request.
3. A fix comes with a test that fails without it.
4. One subject per pull request, and match the style of the code around it. If a player notices the change, it has one line in
   [CHANGELOG.md](CHANGELOG.md), in a player's words.
5. Let the code speak for itself. A comment says in one to three sentences what a reader cannot see: why an odd way is
   right, a unit, an order that matters, a danger, one address in the original program as proof. How something came to be
   belongs into the commit message, and no comment names a task, a date or a person.
6. Our own Lua stands in `.lua` files, not as text in C++. Put the file into the `scripts` folder beside the code that uses
   it; the build packs it into the program, and `src/scripts/embedded_script.hpp` runs it. Values are arguments of the
   script and are never pasted into its text. Up to eight lines without values may stay in C++.
   `tools/audit_lua_in_cpp.py --check` looks after this. The unit tests in `tests/` keep their Lua beside what they check.

7. A match comes out the same on every system, to the last bit. What a change in the simulation must not use for that, and
   what to write instead, is in [docs/same-on-every-system.md](docs/same-on-every-system.md).

Four rules decide most discussions about behaviour:

- **The original program is the measure.** If OpenSupcom and the game differ, the game is right, unless FAF changed it on
  purpose. Say how you know what the original does.
- **The game's scripts decide, the engine provides.** Do not write in C++ what the shipped Lua already does, and do not
  patch the shipped Lua.
- **A player never needs the Terminal or a settings file.** What people commonly want to change is done in the setup screen,
  if it is not among the game's own options already. An option of the command line is for whoever works on the program.
- **Test the relation, not the number.** A test may read a value from the installed game and check what follows from it. It
  must not contain the value: another version of FAF has another one. A few older tests still compare with something that was
  recorded, the water picture above all;
  [docs/testing/gates.md](docs/testing/gates.md#tests-that-compare-with-something-recorded) lists them. They are exceptions
  and no model for a new one.

## What must never be in a pull request

- Files of the game or of FAF, or parts of them: scripts, textures, models, sounds, maps, or pictures made from them.
- Code taken from the game's scripts or shaders. A shader of the game that is only translated into GLSL is a copy too: work
  out what it calculates and write that yourself.
- Listings of the original program's machine code, its help texts and its messages.
- Code from another project whose licence you have not checked. Name the source.

**What may be quoted** from the game or FAF, because the engine has to fit it:

- names: of functions, fields, options, units and files;
- numbers that were read or measured, and an address in the original program beside a claim, so that others can check it;
- a line of a script, a few at the most, where a test or a comment cannot show otherwise what the script asks of the engine.
  Say which file it is from.

Everything else is said in your own words.

## Working with AI assistants

It is allowed, and most of this code was written that way. You are the author of what you hand in: read all of it, be able to
explain it, and test it yourself. Say in the pull request that you used one, and for what.

## Licence of your contribution

You keep the copyright of what you write, and publish it under the licence of the project, `GPL-3.0-or-later`.
Sign off each commit (`git commit -s`). With that you state the
[Developer Certificate of Origin 1.1](https://developercertificate.org/): that you have the right to hand it in.

## The name

The project is written `OpenSupcom`, one word. The program is `opensupcom`, in lower case.
