# Building on Linux

OpenSupcom builds on Linux and passes the tests that need no files of the game. **Nobody has played it there yet**, so expect
faults, and please tell us how far you get ([how](../../CONTRIBUTING.md#builds-on-windows-and-linux)).

| Tried on an Intel processor, without a graphics card | |
|---|---|
| Ubuntu 24.04 with GCC 13 and with Clang 18 | builds, passes the tests, draws the setup screen |
| Debian 13 with GCC 14 | the same |
| Ubuntu 24.04 with GCC 13 and the files of the original game | whole matches of computer players, a replay, pictures of the game |

## What to install

Both have everything in the versions that it takes: a compiler for C++20, CMake 3.26 or later, Python 3, and what
[vcpkg](https://github.com/microsoft/vcpkg) needs to build GLFW and the Vulkan loader.

```bash
sudo apt-get install g++ cmake ninja-build git curl zip unzip tar pkg-config python3 \
     xorg-dev libxinerama-dev libxcursor-dev libglu1-mesa-dev mesa-vulkan-drivers
```

`mesa-vulkan-drivers` has the Vulkan drivers for AMD and Intel, and one that calculates on the processor, which is enough for the
tests. NVIDIA's comes with NVIDIA's own driver.

vcpkg fetches the other libraries. The long number is `builtin-baseline` in `vcpkg.json`:

```bash
git clone --filter=blob:none https://github.com/microsoft/vcpkg.git ~/vcpkg
git -C ~/vcpkg checkout 78b7c910015e9c9d61c47d054cab5d41934e4e28
~/vcpkg/bootstrap-vcpkg.sh -disableMetrics
export VCPKG_ROOT="$HOME/vcpkg"
```

## Configure and build

```bash
git clone https://github.com/opensupcom/opensupcom
cd opensupcom
cmake --preset linux -G Ninja
cmake --build --preset linux
```

The first `cmake` line builds the libraries, once. With three cores of a processor from 2014 that took 11 minutes, and the
second line 14. `build-rel` then has the program and the tests, up to 6 GB; vcpkg takes another 4. Each compiler needs up to
600 MB of memory, and Ninja runs two more of them than there are cores. `-j 2` at the end of the second line is less.

For Clang, begin with an empty `build-rel` and add `-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++` to the first line.

## Check the result without the game

```bash
OSC_MUTE_AUDIO=1 ./build-rel/tests/osc_tests --order lex
ctest --test-dir build-rel --output-on-failure
```

The first takes a minute or two, the second six. Nothing appears on the screen. What needs the game skips, and so does what
draws where there is no Vulkan driver; `ctest` counts that as passed. Some tests draw in a hidden window: on a computer
without a screen put `xvfb-run -a` before `ctest` (package `xvfb`).

**With the original game** more of them run. Set the variables in the shell that starts `ctest`:

```bash
export OSC_FA_PATH="/path/to/Supreme Commander Forged Alliance"
export OSC_VANILLA_INIT="$PWD/src/bootstrap/lua/init_retail.lua"
export OSC_FAF_PATH="$(mktemp -d)"      # empty: without FAF, or to leave yours alone
export VK_ICD_FILENAMES="$(ls /usr/share/vulkan/icd.d/lvp*.json | head -1)"
```

The last one names the driver, here the one that calculates on the processor. The program finds drivers by itself, but some
tests skip without the variable. On a processor from 2014 that driver draws the game about once a second, and some ten of the tests
that draw run into their limits of time. `strategic_icon_capture` wants a display with two pixels a point: put
`OSC_NO_SCREEN=2` before `ctest` for it. `map_sweep` and `contract_boots` ask for `OSC_INIT`, the same file as
`OSC_VANILLA_INIT`; do not set it for the others.

## Start it

You need [the files of the game](../game-files.md). Leave their names as they are, with capitals or without.

```bash
./build-rel/opensupcom
```

The setup screen asks for the folder of the game, and for that of the FAF client if you have one. Later, *Change...* at the
lower left of the main menu leads back there, or the option `--setup`. What the screen says of the Option key is for a Mac.
[The first match](../../README.md#the-first-match) is the same as on a Mac.

| What | Where |
|---|---|
| settings, the player's profile, replays | `~/.config/opensupcom` |
| log | `~/.local/state/opensupcom/opensupcom.log` |

`XDG_CONFIG_HOME` and `XDG_STATE_HOME` move them.

## What nobody has tried, and what is missing

- **A person at the keyboard, sound, and any graphics card.** All pictures so far came from Mesa's driver that calculates on
  the processor.
- **Wayland.** The window is one of X11, so on a Wayland desktop it goes through XWayland.
- **A folder chooser.** Only macOS has one. *Browse* says so, and the folder is typed in.
- **A match with a player on another system, or a replay from one.** The simulation has to calculate the same everywhere.
  The small match of the test `determinism_digest_pin` comes out as on a Mac, but a whole match of computer players does not
  yet ([plan](../../PLAN.md)). GCC and Clang agree with each other.
- A deleted profile's folder stays where it is, and the program says nothing in a window of its own when it cannot start:
  look into the log.
- There is no package and no `make install`. The program needs the libraries in `build-rel/vcpkg_installed` and the folder
  `build-rel/bootstrap`.

## What to keep in mind when you change something

- A disk of Linux tells `SCMP_009` from `scmp_009`, and the game's scripts do not. The virtual file system looks for a name
  whatever its capitals; code that opens a file by itself has to do so too.
- The library of the system may calculate the last bit of a sine or an `atan2` for floats in its own way.
  `src/core/float_functions_linux.cpp` has our own. If a match needs one that is not there, add it.
- GNU's linker reads each library once, in the order of the command line. If it does not find a function that is there, a
  library in some `CMakeLists.txt` does not name another one that it uses.
