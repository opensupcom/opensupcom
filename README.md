<p align="center">
  <img src="docs/images/logo.png" alt="The logo of OpenSupcom" width="320">
</p>

<h1 align="center">OpenSupcom</h1>

<p align="center">
  <a href="#state-beta"><img src="https://img.shields.io/badge/state-beta-orange" alt="State: beta"></a>
  <a href="#what-you-need"><img src="https://img.shields.io/badge/macOS-Apple%20Silicon-black?logo=apple" alt="macOS on Apple Silicon"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue" alt="License: GPL-3.0-or-later"></a>
  <a href="https://opensupcom.org"><img src="https://img.shields.io/badge/website-opensupcom.org-1f6feb" alt="Website: opensupcom.org"></a>
</p>

OpenSupcom is a new open-source engine for *Supreme Commander: Forged Alliance*, written in C++ and Vulkan. It takes the
place of the original program and runs the game's own scripts, units and maps, also those of Forged Alliance Forever (FAF).

**You need your own copy of the game.** This repository contains no game files.

Pictures and more: **[opensupcom.org](https://opensupcom.org)**

## Why OpenSupcom?

- **Both games in one program:** the original *Forged Alliance* and FAF. You switch between them in the main menu.
- **Native on today's computers:** 64-bit C++20 and Vulkan, at home on Apple Silicon. It also builds on Windows and Linux.
- **The same match on every system:** a replay recorded on a Mac plays to its end on Windows and Linux, and the other way
  round. [How it stays so](docs/same-on-every-system.md)
- **Open, and made to be changed:** about 200,000 lines in [clearly separated parts](docs/architecture/README.md), and more
  than 1,800 tests that need no files of the game. It is under the GPL, and
  [whoever contributes](CONTRIBUTING.md#licence-of-your-contribution) keeps the copyright of what they write.
- **It leaves your files alone:** the folders of the game and of FAF are only read, so the original and the FAF client go on as
  before. [What a script can do on your computer](SECURITY.md#what-a-script-can-do-on-your-computer)
- **Written anew:** no decompiled engine code, no copied shaders and no game files. We studied how the original program behaves
  and then wrote our own. [How this was made](docs/how-it-was-made.md) tells you exactly what we read.

**What it does not try:** to play in one match with the original program from 2007. That would mean imitating an old 32-bit
program down to the last bit. Without that, the engine stays small and runs natively everywhere.

## State: beta

The beta is made for **skirmish matches against the computer**, with the original game files or with FAF's, and for the
**campaign**, with the original ones.

| Works | Not yet |
|---|---|
| Menu and skirmish lobby | Multiplayer |
| The game's maps, and maps downloaded with FAF | Tutorial |
| [Every unit you can build](tests/sim_scripts/every_unit.lua), with its weapons and upgrades | Saving and loading |
| The computer players of the game and of FAF | Mods |
| Fog of war, radar, shields, transports, strategic zoom | |
| Replays: watch your last match again, from any side and at any speed | |
| The campaign of Forged Alliance, still early: you cannot save within a mission | |

It plays like the original, but not every detail is the same. See the [known issues](docs/known-issues.md), and the
[plan](PLAN.md) for what comes next.

## What you need

- **A Mac with Apple Silicon**. Made for macOS 26 and later, tested on macOS 27
- **Supreme Commander: Forged Alliance**, tested with version 1.6.6. [How to get the files onto a Mac](docs/game-files.md)
- **Optional: the data folder of the FAF client**, tested with the game versions 3836 and 3841. Treat it like a program: use the
  one from your own FAF client, not a copy from a stranger, because it contains scripts that can
  [read your files](SECURITY.md).

**Windows and Linux are the goal too.** The engine builds on both and passes the tests that need no files of the game, but
nobody has played it there yet. What we need most is somebody who plays for half an hour on an ordinary PC with a graphics
card. Build it on [Linux](docs/building/linux.md) or on [Windows](docs/building/windows.md), and tell us how far you get.

## Download

For a Mac with Apple Silicon: **[download OpenSupcom](https://github.com/opensupcom/opensupcom/releases/latest/download/OpenSupcom.dmg)**,
open the file, drag OpenSupcom to *Applications* and start it from there. It is signed, and notarised by Apple. It does not
update itself: new versions, and a checksum for each, are on the
[page of releases](https://github.com/opensupcom/opensupcom/releases).

## Build and run

```bash
git clone https://github.com/opensupcom/opensupcom
cd opensupcom
./build.sh
```

This fetches what is missing, builds the game and offers to start it. The first build takes several minutes. If macOS wants to
install the Command Line Tools, let it, and then enter the command again. To update, run `git pull` and `./build.sh`.
Later you can start `build-rel/OpenSupcom.app` from Finder.

[Building by hand, and what to do when something fails](docs/building/macos.md)

## The first match

1. Choose the folder of the game, and FAF's if you have it. *Change...* at the lower left of the main menu leads back here.
2. Answer *No* when the menu offers the tutorial.
3. Click *Skirmish*, put a computer player into an open slot, for instance *AI: Easy*, and launch.

## Performance

On a Mac with an M5 Pro, a battle of eight armies with 9,000 units and shots runs at 96 % (FAF) and more than 99 %
(original) of full game speed, with 53 and 45 pictures a second at 3200 x 1800, and no picture took longer than 31 ms. With
12,000 the game runs at 70 to 80 %. That is a test made for it; your mileage may vary with your Mac, the map and the match.
Press `Cmd+P` in a match to see the figures for yours.

## Reporting a bug

Please [open an issue](https://github.com/opensupcom/opensupcom/issues) and say what happened, on which map and with which
version of the game, and add the log: *Change...* in the main menu, then *Show the log*. [What else helps, and what to remove
first](docs/reporting-bugs.md)

If a map, a file or a message from the network makes the game crash, please [tell us in private](SECURITY.md).

## Development

- [Documentation](docs/README.md), with the [architecture](docs/architecture/README.md) and [how to run the
  tests](docs/testing/gates.md)
- [Contributing](CONTRIBUTING.md)
- [How this was made](docs/how-it-was-made.md): with AI assistants, and by studying the original program

## Licence

OpenSupcom is a fork of [an engine by Brandon Wiemerslage](https://github.com/bwiemz/supcom-engine), published under
[the MIT licence](LICENSES/MIT-upstream.txt).

The project as a whole is under the **GNU General Public License, version 3 or any later version**
(`GPL-3.0-or-later`), see [LICENSE](LICENSE).

Libraries, fonts and pictures by others have licences of their own, see [NOTICE](NOTICE) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). None of this gives you a right to the game itself.

## Not affiliated

OpenSupcom is an independent hobby project. It is not affiliated with, endorsed by or supported by Square Enix,
Gas Powered Games, THQ Nordic or Forged Alliance Forever. *Supreme Commander* and
*Forged Alliance* are trademarks of their owners and are used here only to say which game this engine runs.
