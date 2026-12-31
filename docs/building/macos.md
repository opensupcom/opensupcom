# Building and running on macOS

`./build.sh` in the main folder does everything on this page by itself ([README](../../README.md#build-and-run)).
Here is what it does, for those who want it their own way, and what to do when something fails. macOS is where the engine is
developed. It draws with Vulkan, through MoltenVK; CMake makes the build and vcpkg fetches the libraries.

`build.sh` uses the CMake, pkg-config, `VCPKG_ROOT` and `VK_ICD_FILENAMES` that it finds, without checking them. What is missing
it fetches into `.deps` in fixed versions: CMake and pkgconf (both, if one of them is missing) and MoltenVK, each checked against
its hash, and vcpkg at the commit that `vcpkg.json` names. Delete `.deps` and `build-rel` to begin from nothing.

## When build.sh stops

It says `OpenSupcom build error:` and why. The usual ones:

- **`the Xcode Command Line Tools are not installed`**, or from Apple `xcode-select: error: No developer tools were found` or
  `invalid active developer path`. They are Apple's compiler. Run `xcode-select --install`, click *Install* in the window that
  opens, wait until it has finished, and start `./build.sh` again. After a new version of macOS they sometimes have to be
  installed once more in the same way.
- **`Xcode's license is not accepted yet`**: `sudo xcodebuild -license accept`.
- **`could not be fetched`**: the network was away, or a company's network blocks the address. Start it again; it goes on where
  it stopped.
- **`this step did not work`**: the first errors stand below it, and `.deps/build.log` has all that this step said. If you
  cannot make sense of it, open an issue with the first errors. Look through them before: the paths in them can have your
  name or the names of other projects.

## The same by hand

The tools come from [Homebrew](https://brew.sh) here. You can put the folders `vcpkg` and `moltenvk` elsewhere if you change
the paths.

1. **The tools:** Apple's command line tools, CMake 3.26 or later, pkg-config and Python 3.

   ```bash
   xcode-select --install
   brew install cmake pkg-config python
   ```

2. **vcpkg**, which fetches and builds the libraries. The long number is the state of vcpkg that belongs to this project
   (`builtin-baseline` in `vcpkg.json`).

   ```bash
   git clone --filter=blob:none https://github.com/microsoft/vcpkg.git ~/vcpkg
   git -C ~/vcpkg checkout 78b7c910015e9c9d61c47d054cab5d41934e4e28
   ~/vcpkg/bootstrap-vcpkg.sh -disableMetrics
   ```

3. **MoltenVK**, which draws with Apple's Metal what is written for Vulkan.

   ```bash
   mkdir -p ~/moltenvk && cd ~/moltenvk &&
   curl -fLO https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.1/MoltenVK-macos.tar &&
   echo "5ea0c259df7ded9a275444820f09cced54d6e5a7c7a31d262de62a5cdb7e15cf  MoltenVK-macos.tar" | shasum -a 256 -c &&
   tar -xf MoltenVK-macos.tar
   ```

   It has to say `OK`. If the checksum is another one, nothing is unpacked.

4. **OpenSupcom,** in the folder where you want to have it:

   ```bash
   git clone https://github.com/opensupcom/opensupcom opensupcom
   cd opensupcom
   export VCPKG_ROOT="$HOME/vcpkg"
   export VK_ICD_FILENAMES="$HOME/moltenvk/MoltenVK/MoltenVK/dynamic/dylib/macOS/MoltenVK_icd.json"
   cmake --preset macos
   cmake --build --preset macos -j 8
   ```

   If the first `cmake` warns `no MoltenVK_icd.json found`, the last path is wrong. The app is built all the same, but it
   does not start from Finder. Correct the path and run both `cmake` lines again.

5. **Start it:** `open build-rel/OpenSupcom.app`

## What it needs

- the Xcode command line tools, with a compiler for C++20 (`xcode-select --install`);
- CMake 3.26 or later, pkg-config and Python 3. Python packs our Lua and small test files during the build and runs most of the
  tests.
  With [Homebrew](https://brew.sh): `brew install cmake pkg-config python`;
- [vcpkg](https://github.com/microsoft/vcpkg), with `VCPKG_ROOT` set to its folder;
- MoltenVK 1.4.1 or later: `MoltenVK-macos.tar` of its [releases](https://github.com/KhronosGroup/MoltenVK/releases),
  unpacked. The copies in Homebrew (`molten-vk`) and in a Vulkan SDK work as well;
- to play, your own copy of *Supreme Commander: Forged Alliance*. The build does not need it.

vcpkg is told by `builtin-baseline` in `vcpkg.json` which versions of the libraries to take. The steps above
check out vcpkg itself at the same commit, as `build.sh` and `.github/workflows/build.yml` do. A newer vcpkg works too, as
long as its clone has that commit in it: a newer one with `--depth 1` does not.

## Your own paths

Keep the paths of your machine out of files that git tracks. Git ignores `.opensupcom.env`: copy `.opensupcom.env.example` to
that name, fill it in, and load it in every new Terminal before you build or test:

```bash
set -a
source ./.opensupcom.env
set +a
```

Without `set -a` the values are not handed on to the programs that you start.

## Configure and build

```bash
cmake --preset macos
cmake --build --preset macos -j 8
```

This builds into `build-rel`: the program `opensupcom`, the tests, and `OpenSupcom.app`. The preset is optimised and has
debug symbols (`CMakePresets.json`). Without a preset and without a `CMAKE_BUILD_TYPE` the build is RelWithDebInfo as well.

The app carries the Vulkan loader and MoltenVK and starts from Finder. It is not
signed with a developer certificate, so on another Mac the system refuses it at first.
[Making a release](releasing.md) says how one that others can open is made.

It is made for macOS 26 and later, also on a newer system, and so are vcpkg's libraries. The number stands in
`CMakeLists.txt` and in `cmake/triplets`. When it changes, the next build makes everything again once, which takes some
minutes. On an older macOS `build.sh` makes the app for that one, which nobody has tried.

Build every target before you run the tests. Building only `opensupcom` leaves an old
test program behind, which can pass although the new code is wrong.

## MoltenVK, and what happens without it

The Vulkan loader and the build find MoltenVK by its manifest, `MoltenVK_icd.json`. Where that is depends on where MoltenVK
came from:

| From | The manifest |
|---|---|
| the release, unpacked in a folder of your choice | `<folder>/MoltenVK/MoltenVK/dynamic/dylib/macOS/MoltenVK_icd.json`; `VULKAN_SDK_ROOT=<folder>` is enough for the build |
| Homebrew or a Vulkan SDK | look for it: `find "$(brew --prefix)/" "$HOME/VulkanSDK" -name MoltenVK_icd.json` |

```bash
export VK_ICD_FILENAMES=/path/to/MoltenVK_icd.json
```

The first `cmake` line reads it. The build takes the library that the manifest names (`library_path`) into the app, so the
two need not be in one folder. In the app the library is in `Contents/Frameworks`, where only programs may be, and the manifest
in `Contents/Resources/vulkan/icd.d`, where the loader looks for it.

**`cmake` warns "no MoltenVK_icd.json found".** Then `VK_ICD_FILENAMES` is not set or names no file. The build goes on, and
it makes an app without MoltenVK, which does not start from Finder. Set the variable, check it with `ls "$VK_ICD_FILENAMES"`,
and run both `cmake` lines again; nothing has to be deleted. Afterwards `libMoltenVK.dylib` is in
`build-rel/OpenSupcom.app/Contents/Frameworks`.

**The program ends with `windowing_extensions_not_present`.** That sounds as if there were no screen, and means that the
Vulkan loader found no driver. The app brings its own. `build-rel/opensupcom`, started in the Terminal, needs
`VK_ICD_FILENAMES` each time.

## The folders of the game

`open build-rel/OpenSupcom.app` starts the game as a player does: the setup screen asks for the folders the first time and
keeps them in `~/Library/Application Support/OpenSupcom/config.json`. To choose again, for instance to go from FAF's files to
the original's and back, press *Change...* in the OpenSupcom box at the lower left of the main menu. Holding the Option key
while it starts and `--setup` lead there as well.

The folder of the game is only read. If FAF is chosen, `fa_path.lua` in FAF's data folder is written: its line `fa_path` is
set to the folder of the game, because FAF's start file looks there, and its other lines stay as they are. If there is no
such file, it is made. So the FAF folder has to be writable. Take it only from a place that you trust: its `bin/init_faf.lua`
runs with full access to your files ([SECURITY.md](../../SECURITY.md)).

## Start from the Terminal

These lines need the paths of `.opensupcom.env`. Each starts a match against one computer player on Seton's Clutch, the first
with the original files and the second with FAF's:

```bash
./build-rel/opensupcom --init "$OSC_VANILLA_INIT" --fa-path "$OSC_FA_PATH" --auto-skirmish
./build-rel/opensupcom --init "$OSC_FAF_INIT" --fa-path "$OSC_FA_PATH" --auto-skirmish
```

`$OSC_VANILLA_INIT` is our own `src/bootstrap/lua/init_retail.lua`, because the original has no start file of its own.
`$OSC_FAF_INIT` is `bin/init_faf.lua` in FAF's data folder. Without `--auto-skirmish` the menu comes up.

`--map /maps/SCMP_009/SCMP_009_scenario.lua` in its place shows a map without the game's interface. That is for tests and
pictures: with `--ticks` or a test there is no window, and `--capture-frames` draws in one that is not shown. `--help` lists
the options. [Repeatable playtesting](../testing/playtesting.md) says more about captures, and
[Verification gates](../testing/gates.md) about the tests.
