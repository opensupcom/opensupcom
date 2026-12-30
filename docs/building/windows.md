# Trying it on Windows

**We have not built or tested the present version on Windows.** The engine that this one grew out of was made there. A good
deal has been changed since then, on a Mac alone. So this page is no guide that works, but what we know from reading the
code, for a person or an AI assistant who wants to try.

**If you get further than this page, please send it to us, even if it is only part of the way:** a library that compiles, a
corrected line, a list of errors. [CONTRIBUTING.md](../../CONTRIBUTING.md#builds-on-windows-and-linux) says how.

## What to install

- Visual Studio 2022 or 2026 with *Desktop development with C++*
- CMake 3.26 or later, Python 3 and Git
- a graphics driver with Vulkan; those of AMD, Intel and NVIDIA have it. MoltenVK is for macOS only
- [vcpkg](https://github.com/microsoft/vcpkg), which fetches the libraries. In PowerShell:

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

`CMakePresets.json` has two presets for Visual Studio. CMake takes the newest one that is installed; `-G` chooses another.
`release` builds into `build-release`, `default` builds the Debug
version into `build`.

```powershell
cmake --preset release
cmake --build --preset release --target osc_first_run_tests
cmake --build --preset release
```

The first target is small: settings, folders, the check of the game's files and Lua, without graphics or the simulation. If it
builds, most of the setup is right. The last line builds everything.

## Where the code differs between systems

- `src/platform` has a file for each system: `platform_paths_win.cpp` for the folders on Windows. The files that end in `.mm`
  are for macOS only.
- Elsewhere the Windows parts stand between `#ifdef _WIN32` and `#endif`: the network (`src/sim/net_transport.cpp`), saving
  the settings (`src/config/config_file.cpp`), looking for the game and FAF and checking what was found
  (`src/content/discovery.cpp`, `src/content/content_validation.cpp`), what the log says of the computer
  (`src/platform/system_facts.cpp`), a message to the player (`src/platform/notice.cpp`), the web browser
  (`src/lua/bindings/ui_globals_system.cpp`), the player's folders (`src/lua/bindings/ui_special_files.cpp`,
  `src/lua/engine_bindings.cpp`), and what is noted when the program crashes (`src/main.cpp`). They were written or changed
  without a compiler for Windows at hand.
- `if(MSVC)`, `if(WIN32)` and `if(APPLE)` in the CMake files. `cmake/osc_bundle.cmake` makes the macOS app and does
  nothing on Windows.

## What will probably need work

These we found by reading. There will be more.

1. **The folder chooser.** Only macOS has one. Elsewhere a click on *Browse* says so, and the folder is typed into the setup
   screen.
2. **`strings.h` and `strcasecmp`** in `src/lua/enum_word.hpp` and `src/lua/bindings/sim_ai.cpp`. Visual C++ has `_stricmp`
   in `string.h` instead.
3. **Long texts in the source.** Visual C++ takes no more than 16,380 characters in one piece
   ([C2026](https://learn.microsoft.com/cpp/error-messages/compiler-errors-1/compiler-error-c2026)). The shader of the units in
   `src/renderer/shader_utils.cpp` is longer. Pieces that follow each other are joined by the compiler.
4. **`tests/parser_sweep.cpp`** includes `unistd.h`.
5. **UTF-8.** The sources are in UTF-8, and our CMake files do not say so to Visual C++ (`/utf-8`).
6. **What only macOS has so far:** a deleted profile's folder goes to the trash, and the performance display says whether the
   computer is hot. On Windows both do nothing. There is no installer.

Two things to keep: `lua_Number` is a 32-bit float, and the compiler must not join a multiplication and an addition into one
step, because the simulation has to calculate the same everywhere. For Visual C++ that is `/fp:precise` in `CMakeLists.txt`;
whether it is enough, the test `determinism_digest_pin` shows.

## Check the result without the game

```powershell
build-release\tests\Release\osc_first_run_tests.exe
build-release\tests\Release\osc_tests.exe
python tools\audit_command_line.py
python tools\include_boundary.py check
```

These need no files of the game. The tests that draw skip when there is no Vulkan.
`ctest --test-dir build-release -C Release` runs the rest as well: what needs the game skips without it, and some of the
scripts need `bash`, which Git brings.

With the game, start `build-release\Release\opensupcom.exe`. The setup screen asks for its folder. The log is in
`%LOCALAPPDATA%\OpenSupcom\logs`. [The first match](../../README.md#the-first-match) is the same as on a Mac.
