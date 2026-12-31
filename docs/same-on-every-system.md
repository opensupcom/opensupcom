# The same match on every system

A match has to come out the same, to the last bit, on macOS, Windows and Linux. Then a replay from one of them plays to its
end on the others, and one day people can play together. One digit that differs in the last place is enough: a shell flies
past instead of hitting, and from there on it is another match.

This is not about the original game. OpenSupcom and the original will not play one match together: for that, everything else
would have to be the same to the last bit too.

This page is for whoever changes what a match calculates: `src/sim/`, `src/map/`, `src/blueprints/`, the functions for
scripts in `src/lua/`, and our Lua in `third_party/lua-5.0`. The renderer and the interface may do as they like, as long as
nothing of it reaches the match.

## The rules

| Not this | Because | But this |
|---|---|---|
| `std::sin`, `atan2`, `pow`, `exp`, `log` ... | each system's library rounds the last digit in its own way | `maths::sin` ... (`src/core/maths.h`) |
| `std::hypot` | each C++ library works it out differently, and three numbers in more than a third of all cases | `maths::length` |
| `-ffast-math`, `/fp:fast`, a flag for one file | `a * b + c` rounds once or twice, as the compiler likes | the flags in `cmake/same_numbers.cmake`, for everything |
| `rand()`, `std::uniform_int_distribution`, `std::shuffle` | another number from the same draw in each library | `SimRandom` (`src/sim/sim_random.hpp`); for scripts, `Random()` |
| `SimRandom` for something that is only seen or heard | it moves the row of numbers for the match | a generator of its own |
| `std::sort` where two elements can be equal | each library leaves them in another order | a last key that never is, such as the id |
| a loop over a hash table, or an order by address | it differs between libraries, and from one start to the next | ids, sorted; [the audit](architecture/README.md#compatibility-boundary) has every such loop |
| a whole number from a float that may be too large, negative (for an unsigned one) or none | an ARM processor gives the nearest that fits, Intel and AMD something else | check it first; from Lua `lua_numbertoint`, `lua_numbertobits` |
| the clock of the computer | it is never the same | the tick |

`sqrt`, `floor`, `ceil`, `fmod`, `remainder`, `nearbyint` and `+ - * /` are exact by definition and may stay.

Keep out what is no number (0/0). Its sign bit is another one on Intel and AMD than on ARM, so a checksum takes
`maths::bits`; and each system has its own word for it, so Lua writes the original's `-1.#IND`, and `1.#INF` for infinity.

## Checking a change

1. **Seconds, nothing to install but a compiler and CMake:** the functions, chance and Lua's numbers against checksums that
   hold everywhere. GitHub does this on the three systems for every pull request.

   ```bash
   cmake -S tests/same_maths -B build-maths && cmake --build build-maths --config Release
   ctest --test-dir build-maths -C Release --output-on-failure
   ```
2. **Seconds:** `python3 tools/audit_system_maths.py --check` finds most of the left column in the source.
3. **After a build:** `ctest -R determinism_digest_pin` plays a very small match that was recorded on a Mac.
4. **Whole matches, with the game:** the same line on two systems, and `diff` for the two files. Take a match with shots in
   it, so 6,000 ticks or more, and more than one map.

   ```bash
   ./build-rel/opensupcom --init src/bootstrap/lua/init_retail.lua --fa-path "$OSC_FA_PATH" \
     --map /maps/SCMP_009/SCMP_009_scenario.lua --ai-skirmish --seed 4711 --sync-digest --ticks 6000 | grep ^SYNC > here.txt
   ```

   On Windows in PowerShell, because Git's `bash` makes another path of `/maps/...`. The file has Windows' line ends, so
   compare it with `diff --strip-trailing-cr`.

   ```powershell
   build-release\Release\opensupcom.exe --init src/bootstrap/lua/init_retail.lua --fa-path $env:OSC_FA_PATH `
     --map /maps/SCMP_009/SCMP_009_scenario.lua --ai-skirmish --seed 4711 --sync-digest --ticks 6000 |
     Select-String -CaseSensitive '^SYNC' | ForEach-Object Line | Set-Content here.txt
   ```

## When two systems part

A replay says it by itself: `--replay` ends with the ten ticks in which it happened, and with the parts of the match that
differ after them. For more than that, compare the lines of `--sync-digest`:

- **When:** the first line that differs is the end of the 50 ticks in which it happened. `--ticks` just before it saves time.
- **What:** each line has a checksum for each part of the match. `entities` alone means places and health, so look for maths;
  `clock_rng_ids` as well, then somebody drew once more or less, and that is often the first thing to follow from it.
  With FAF's files `lua_state`, and with it `total`, differ in every run, because its scripts keep the time of the clock.
- **Where:** `osc_determinism_probe --poses` prints the units of the small match bit by bit. For a real one, print the same
  from `SimState::tick` for a moment.

If it was a function, a type of the library or a habit of a compiler that this page does not know yet, add a line to it, and
to the audit if a text search can find it.
