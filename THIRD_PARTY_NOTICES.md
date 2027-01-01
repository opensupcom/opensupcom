# Third parties

Work by others that is in this repository, that the build fetches, or that ends up in the program. The licence of each is in
[LICENSES/third-party](LICENSES/third-party) as the library itself gives it, and goes into the macOS app as well.

## In this repository

| What | Where | Licence | Copyright |
|---|---|---|---|
| [Lua](https://www.lua.org/) 5.0.3, changed | `third_party/lua-5.0` | [MIT](LICENSES/third-party/lua-5.0.txt) | 1994-2006 Tecgraf, PUC-Rio |
| [pl_mpeg](https://github.com/phoboslab/pl_mpeg), changed | `third_party/pl_mpeg.h` | [MIT](LICENSES/third-party/pl_mpeg.txt) | Dominic Szablewski |
| [miniaudio](https://github.com/mackron/miniaudio) 0.11.24 | `third_party/miniaudio` | [MIT-0, or public domain](LICENSES/third-party/miniaudio.txt) | 2025 David Reid |
| stb_truetype 1.26 and stb_vorbis 1.22, of [stb](https://github.com/nothings/stb) | `third_party/stb` | [MIT, or public domain](LICENSES/third-party/stb.txt) | 2017 Sean Barrett |
| Ten files of [CORE-MATH](https://core-math.gitlabpages.inria.fr/), for `sin`, `atan2` and their like | `third_party/core-math` | [MIT](LICENSES/third-party/core-math.txt) | 2022-2026 Alexei Sibidanov, Paul Zimmermann |
| [Chakra Petch](https://github.com/google/fonts/tree/main/ofl/chakrapetch) Regular 1.000, a font | `src/bootstrap/assets` | [SIL Open Font License 1.1](src/bootstrap/assets/OFL-ChakraPetch.txt) | 2018 The Chakra Petch Project Authors |
| Pictures of the setup screen | `src/bootstrap/assets`, [the list](src/bootstrap/assets/PROVENANCE-visual-package.txt) | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/legalcode) | none claimed |

**Changes to Lua.** What the game's scripts expect of their dialect: `!=`, `continue`, `#` comments, bit operators (`^` is
one of them), hexadecimal numbers, hints about the size in the constructor of a table, loops over a table without `pairs`,
one table of fields for all values of a type, an order between values of different types, numbers of 32 bits. Besides: a
script that is already compiled is refused, `lua_pushthread` as Lua 5.1 has it, and a way to return from an error that does
not ask the system for its signals. And `math.*` calculates the same on every system, `math.random` included, as do numbers that
do not fit into 32 bits or are none.

**Changes to pl_mpeg.** A missing include; the decoder remembers whether it has had a complete picture; and two for damaged
films: some bytes more behind the picture, where the decoder reads past its end, and a block that lies before the picture is
refused. All but the include are marked `OSC local patch` in the file.

These changes, too, are under the licence of the library that they change. miniaudio, the two stb files
and those of CORE-MATH are unchanged.

The font names its manufacturer, Cadson Demak, and its designer, Katatrad Aksorn. Nothing in it was changed.

The logo, the music and the small bitmap font of the setup screen are the project's own and under its licence. Where they
come from is in [PROVENANCE.txt](src/bootstrap/assets/PROVENANCE.txt).

## Fetched by vcpkg when you build

The versions are fixed by `builtin-baseline` in `vcpkg.json`. All but Catch2 are part of the program.

| What | Version | Licence |
|---|---|---|
| fmt | 12.1.0 | [MIT](LICENSES/third-party/fmt.txt) |
| GLFW | 3.4 | [zlib](LICENSES/third-party/glfw3.txt) |
| glslang | 16.1.0 | [BSD, MIT, Apache 2.0 and others by part, among them GPL 3 with the Bison exception](LICENSES/third-party/glslang.txt) |
| JSON for Modern C++ | 3.12.0 | [MIT](LICENSES/third-party/nlohmann-json.txt) |
| minizip | 1.3.1 | [zlib](LICENSES/third-party/minizip.txt) |
| shaderc | 2026.1 | [Apache 2.0](LICENSES/third-party/shaderc.txt) |
| spdlog | 1.17.0 | [MIT](LICENSES/third-party/spdlog.txt) |
| SPIRV-Headers | 1.4.335.0 | [MIT; its documents CC BY 4.0](LICENSES/third-party/spirv-headers.txt) |
| SPIRV-Tools | 1.4.335.0 | [Apache 2.0](LICENSES/third-party/spirv-tools.txt) |
| vk-bootstrap | 1.4.335 | [MIT](LICENSES/third-party/vk-bootstrap.txt) |
| Vulkan-Headers | 1.4.335.0 | [Apache 2.0; some files MIT as well, by choice](LICENSES/third-party/vulkan-headers.txt) |
| Vulkan Loader | 1.4.335.0 | [Apache 2.0; a few files more permissive](LICENSES/third-party/vulkan-loader.txt) |
| Vulkan Memory Allocator | 3.3.0 | [MIT](LICENSES/third-party/vulkan-memory-allocator.txt) |
| zlib | 1.3.1 | [zlib](LICENSES/third-party/zlib.txt) |
| Catch2, for the tests only | 3.12.0 | [Boost Software License 1.0](LICENSES/third-party/catch2.txt) |

Vulkan-Headers names its licences and refers to their texts. The text of Apache 2.0 is in
[shaderc.txt](LICENSES/third-party/shaderc.txt) as well, that of MIT in
[vulkan-memory-allocator.txt](LICENSES/third-party/vulkan-memory-allocator.txt). One of its scripts, `parse_dependency.py`,
is under MIT alone; nothing of it gets into the program.

## Fetched by build.sh when they are missing

Tools for the build. Nothing of them gets into the program.

| What | Version | Licence |
|---|---|---|
| [CMake](https://cmake.org/), from the Python Package Index | 3.31.6 | BSD, 3 clauses |
| [pkgconf](https://github.com/pkgconf/pkgconf), from the Python Package Index | 2.4.3 (package 2.4.3.post2) | ISC |
| [vcpkg](https://github.com/microsoft/vcpkg) | the commit in `vcpkg.json` | MIT |

`build.sh` also fetches MoltenVK, which is in the app, see below.

## Only in the macOS app

| What | Licence |
|---|---|
| MoltenVK, from the copy you point the build at; checked for version 1.4.1 | [Apache 2.0](LICENSES/third-party/moltenvk.txt) |
| in it: SPIRV-Cross and SPIRV-Tools | [Apache 2.0](LICENSES/third-party/spirv-tools.txt) |
| in it: cereal | [BSD, 3 clauses](LICENSES/third-party/cereal.txt) |

## Read, and not copied

- The [engine patches of Forged Alliance Forever](https://github.com/FAForever/FA-Binary-Patches) (MIT, copyright FAForever)
  say what FAF changes in the original program. `tests/data/faf-patch-inventory.tsv` lists them in our own words.
- `refs/faf_engine_api.tsv` has the names, parameters and return types of FAF's engine functions, taken from the annotations
  in [FAForever/fa](https://github.com/FAForever/fa/tree/develop/engine), without their descriptions.
- `refs/retail_bindings.txt` and `refs/luadoc_1.5.3599.tsv` have the names of the original engine's functions, without its
  help texts. `src/ui/console_var_table.inc` has the names and types of its console variables, with notes of our own.

Thank you to the people of Forged Alliance Forever, who have kept this game alive and written down how it works.
