# Trying it on Windows

**The program builds, its unit tests pass, and matches of the computer, replays and missions of the campaign run. Nobody has
played it on a computer with a graphics card yet.** It was built with Visual C++ 14.51 (Visual Studio 2026) for x64, and run on
Windows for ARM, which emulates x64, on a computer whose graphics have no Vulkan driver. The few pictures so far came from Mesa's
driver that calculates on the processor.

What a match calculates with gives the same here as on a Mac, to the last bit, so that a replay from one plays on the other
([the rules](../same-on-every-system.md)). Seven matches of computer players, 6,000 to 9,000 ticks each and three of them with
FAF's files, had the same checksums as on a Mac.

Not tried yet:

- Visual Studio 2022 for the whole program (only the maths was built and checked with its compiler), and a computer with an
  Intel or AMD processor
- a graphics card, and so a match that somebody plays
- *Change...* in the menu, which starts the program again, and the button that shows a file in its folder. Both build
- the larger tests that need FAF's files
- a build for ARM64 itself. The presets build for x64

**If you try one of these, please tell us how it went,** also when it did not work.
[CONTRIBUTING.md](../../CONTRIBUTING.md#builds-on-windows-and-linux) says how.

## What to install

- Visual Studio 2022 or 2026 with *Desktop development with C++*
- CMake 3.26 or later. The one that Visual Studio brings will do; Visual Studio 2026 needs one that knows it
- Python 3 and Git. Open a new PowerShell after installing them, or CMake does not find Python. What Windows has by the name
  `python3` may only be a hint to install it
- to play, a graphics driver with Vulkan; those of AMD, Intel and NVIDIA have it. MoltenVK is for macOS only
- [vcpkg](https://github.com/microsoft/vcpkg), which fetches the libraries. Visual Studio can bring it, in the folder
  `VC\vcpkg` of its own; then set `VCPKG_ROOT` to that folder. Otherwise, in PowerShell:

```powershell
git clone --filter=blob:none https://github.com/microsoft/vcpkg.git C:\vcpkg
git -C C:\vcpkg checkout 78b7c910015e9c9d61c47d054cab5d41934e4e28
C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
$env:VCPKG_ROOT = "C:\vcpkg"
```

The long number is `builtin-baseline` in `vcpkg.json`.

## Configure and build

```powershell
git clone https://github.com/opensupcom/opensupcom
cd opensupcom
```

`CMakePresets.json` has two presets for Visual Studio: `release` builds into `build-release`, `default` builds the Debug
version into `build`. CMake takes the newest Visual Studio that is installed; `-G` chooses another. The Debug version has
not been tried.

```powershell
cmake --preset release
cmake --build --preset release --target osc_first_run_tests
cmake --build --preset release
```

The first target is small: settings, folders, the check of the game's files and Lua, without graphics or the simulation. If it
builds, most of the setup is right. The last line builds everything, which takes half an hour with one compiler at a time.
With 8 GB of memory, leave it at one: `--parallel 1`.

## Where the code differs between systems

- `src/platform` has a file for each system: `platform_paths_win.cpp` for the folders on Windows. The files that end in `.mm`
  are for macOS only.
- Elsewhere the Windows parts stand between `#ifdef _WIN32` and `#endif`: the network (`src/sim/net_transport.cpp`), saving
  the settings (`src/config/config_file.cpp`), looking for the game and FAF and checking what was found
  (`src/content/discovery.cpp`, `src/content/content_validation.cpp`), what the log says of the computer
  (`src/platform/system_facts.cpp`), a message to the player (`src/platform/notice.cpp`), the web browser
  (`src/lua/bindings/ui_globals_system.cpp`), the player's folders (`src/lua/bindings/ui_special_files.cpp`,
  `src/lua/engine_bindings.cpp`), and what is noted when the program crashes (`src/main.cpp`). They compile, but most have
  not been tried in a match.
- `if(MSVC)`, `if(WIN32)` and `if(APPLE)` in the CMake files. `cmake/osc_bundle.cmake` makes the macOS app and does
  nothing on Windows.

## What is still missing

1. **The folder chooser.** Only macOS has one. Elsewhere a click on *Browse* says so, and the folder is typed into the setup
   screen.
2. **What only macOS has so far:** a deleted profile's folder goes to the trash, and the performance display says whether the
   computer is hot. On Windows both do nothing. There is no installer.
3. **Warnings.** Visual C++ gives several hundred, nearly all about a number that becomes a `lua_Number`.

## What to keep in mind when you change something

- `lua_Number` is a 32-bit float, and the compiler must not join a multiplication and an addition into one step, because the
  simulation has to calculate the same everywhere. For Visual C++ that is `/fp:precise` in `CMakeLists.txt`; whether it is
  enough, the test `determinism_digest_pin` shows.
- **`/EHs` and not `/EHsc`.** An error of Lua leaves C++ functions by `longjmp`, and Visual C++ destroys their objects then.
  With `/EHsc` it loses count of them, and the heap is corrupted.
- **A fault of Visual C++ 14.51.** With `/O2` it leaves the test out of `n == -1 ? 0 : 1 << n` and calculates `1 << -1`. Lua
  had one such line. Write `n < 0`.
- `long` has 32 bits. A number that may be larger is an `i64`, rounded by `std::llround`.
- **A `std::string` is UTF-8,** also as the name of a file and from `getenv()` and the command line. `cmake/utf8.manifest`
  tells Windows so, from Windows 10 version 1903 on. Before that, names work only as far as the computer's code page has
  their letters. A function that takes `wchar_t` gets `path.c_str()`.
- `windows.h` makes `near` and `far` macros. Include it last, and only in a `.cpp` file.
- A text in the source has no more than 16,380 characters in one piece
  ([C2026](https://learn.microsoft.com/cpp/error-messages/compiler-errors-1/compiler-error-c2026)). Pieces that follow each
  other are joined by the compiler.
- In a test: a path in Lua text is a `generic_string()`, because Lua reads `\` as the beginning of something else, and a file
  that is still open cannot be removed.

## Check the result without the game

```powershell
build-release\tests\Release\osc_first_run_tests.exe
build-release\tests\Release\osc_tests.exe
python tools\audit_command_line.py
python tools\include_boundary.py check
```

These need no files of the game. The tests that draw skip when there is no Vulkan.
`ctest --test-dir build-release -C Release -j 4` runs the rest as well: what needs the game skips without it, and `ctest` counts
that as passed. Some of the tests are shell scripts, which run in the `bash` that Git brings.

With the original game, set `OSC_FA_PATH` to its folder and `OSC_VANILLA_INIT` to `src\bootstrap\lua\init_retail.lua` of this
repository. Without FAF, or to leave yours alone, set `OSC_FAF_PATH` to an empty folder, or the program looks for one itself.
Under emulation a few tests are too slow: `acu_path_gate_vanilla` runs into its limit, and `start_gate_vanilla` has to run
alone, on a computer that is not busy.

With the game, start `build-release\Release\opensupcom.exe`. The setup screen asks for its folder. The log is in
`%LOCALAPPDATA%\OpenSupcom\logs`. [The first match](../../README.md#the-first-match) is the same as on a Mac.
