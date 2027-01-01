# The files of the game

OpenSupcom needs an installed copy of Supreme Commander: Forged Alliance, which is sold for Windows only. The right folder has a
folder `gamedata` in it. The game's folder is only read.

## From Windows

Install the game on Windows, also in a virtual machine, and copy its folder to the Mac.

## With SteamCMD, without Windows

If you own the game on Steam, Valve's [SteamCMD](https://developer.valvesoftware.com/wiki/SteamCMD) can download the Windows
files. We have not tried this ourselves yet. The first line needs [Homebrew](https://brew.sh). It asks for your password and the
Steam Guard code itself: do not write a password into the command.

```bash
brew install --cask steamcmd
steamcmd +@sSteamCmdForcePlatformType windows \
  +force_install_dir ~/ForgedAlliance \
  +login YOUR_STEAM_NAME \
  +app_update 9420 validate +quit
```

It has worked if there is a folder `~/ForgedAlliance/gamedata`. Choose `~/ForgedAlliance` at the first start.

## Forged Alliance Forever

To play with FAF's units, maps and computer players, OpenSupcom also needs the data folder of the FAF client, with
`bin/init_faf.lua` and `gamedata` in it: `~/.faforever` on macOS and Linux, `C:\ProgramData\FAForever` on Windows. The files come
when you host or join a game with the client for the first time.

**Treat this folder like a program:** use the one from your own FAF client, on this Mac or on another computer of yours, not a
copy from a stranger. `bin/init_faf.lua` and what it loads can read all your files. They cannot change them or start programs,
and the scripts of a match can do neither; [SECURITY.md](../SECURITY.md) says more.

This folder is only read as well, so the FAF client can go on using it. Its `fa_path.lua`, in which the client writes where the
game is, may be missing or name a folder of another computer: OpenSupcom goes by the folder that you have chosen in its own
setup screen. Version 0.2 still wrote a line into that file; it does no harm there.

## Choosing other folders later

Press *Change...* in the OpenSupcom box at the lower left of the main menu. The game closes and opens again with the setup
screen, which also has the choice between the original game alone and FAF. If the menu cannot be reached, hold the Option key while
OpenSupcom starts.
