# OpenSupcom documentation

These documents are for people who build, test or change the engine. The
[README](../README.md) says what it is and what works.

- [The files of the game](game-files.md): how to get them onto a Mac, and FAF's folder.
- [Known issues](known-issues.md): keys and options without effect, and known faults.
- [Reporting a bug](reporting-bugs.md): what to add, and what to remove from a log first.
- [Architecture overview](architecture/README.md): runtime and subsystem
  boundaries.
- [A match in a file](architecture/replays.md): what a replay holds, and why it is enough.
- [The same match on every system](same-on-every-system.md): what a change of the simulation must not do, so that
  a replay from a Mac plays on Windows and Linux.
- [Compatibility contract](compatibility-contract.md): what compatible means here,
  and what counts as proof.
- [Building on macOS](building/macos.md): CMake, vcpkg, MoltenVK, and local game
  data configuration.
- [Making a release for macOS](building/releasing.md): from a tag to the signed `.dmg`, for maintainers.
- [Building on Linux](building/linux.md): packages, commands, and what nobody has tried there yet.
- [Trying it on Windows](building/windows.md): it builds and passes its
  unit tests there; nobody has drawn a picture with it yet.
- [Verification gates](testing/gates.md): how to run the tests and the audits, with
  and without the game.
- [The tables in `refs/`](../refs/README.md) and [in `tests/data/`](../tests/data/README.md): what the
  tests and audits compare with, and how a function for scripts is followed through
  them.
- [Playtesting](testing/playtesting.md): what to note down when something can only be
  seen by playing.
- [How this was made](how-it-was-made.md): with AI assistants and by reading the
  original program, and what some of our words mean.

