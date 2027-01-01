# Plan

What we want to do, and in which order. There are no dates and no promises: this is a hobby project.

What is done leaves this page. What players notice of it is in the [changelog](CHANGELOG.md), and what does not work
yet in the [known issues](docs/known-issues.md).

**Do you want to take something?** Open an issue first, so that nobody does it twice.
[CONTRIBUTING.md](CONTRIBUTING.md) says the rest.

## 0.3: Performance and Fidelity

A match in the rhythm of the original, even frames, and replays that play on every system. What is ready for it
already is in the [changelog](CHANGELOG.md), under 0.3.0.

1. **The match is calculated beside the drawing,** so that a frame no longer waits for it.
2. **No more short stops late in a match,** when Lua clears its memory in one go.
3. **Large battles go faster:** the search for targets, movement in a crowd, shots.
4. **Today's FAF:** the fixes of the engine that FAF has published since the summer, and all tests with its current
   files.
5. **Closer to the original:** shimmering air over fire, explosions and behind strategic missiles, and radar and sight
   at the right moment of a step.
6. **A replay that goes wrong says where,** so that a report helps to find the reason.
7. **Nothing outside our own folders is ever changed,** also not by FAF's start script, so that nobody who plays the
   original game or FAF beside it has to worry.
8. **Measure at the end** what we measured at the start: large, late matches with both games, and how many units can
   fight before the game slows down.
9. **Play the same matches and replays** on a Mac, on Windows and on Linux once more, to their last moment.

## After that

1. **FAF's own look** of units and ground, which it draws differently from the original game.
2. **Saving and loading,** also within a mission. The hard part is to save scripts that are running.
3. **Mods**, and with them perhaps FAF's own co-op campaign.
4. **Playing together,** first on a local network, then online. Replays show that two computers can calculate the same
   match; what is sent between them is not finished.
5. **Windows and Linux to download,** when somebody with a real graphics card has seen it run.
6. **Several processor cores for one match,** for even larger battles. The match has to stay the same to the last bit,
   whatever the number of cores.
7. **A benchmark, and a camera for replays that moves by itself.** The same large match on every computer, played
   faster than it was, with a camera that goes to where the battles are: three minutes, and the figures at the end.
   The same camera makes a film of a replay of your own.
8. **HDR,** a trial first: explosions, shields and lasers brighter than white, on a screen that can show it.
9. **How often the scripts' memory is cleared,** measured once more: seldom costs less in all, often makes each pause
   shorter, as in the original. With the match beside the drawing nobody sees either today.

## When it fits in between

**For players**
- The economy shown at the units with `Ctrl+R`, two views side by side with `Home`, arrival times at the marks of
  orders.
- The tutorial. A replay as the report of a fault.
- Remember the size of the window, reset the settings, say when there is a newer version.
- Models on the minimap when it is zoomed in, as in the original game. Signs over a unit that is paused or stunned.

**Units and orders that are not quite as in the original**
- Patrols to a place where no way leads never give up there. A factory sends units away that stand on its ground.
- Aircraft refuel on carriers and mobile platforms as well. Transports and their beacons.
- Guards: what they help with, and when they stop. What a pause stops, and going on with one's own building.
- Hovering units lean and bob, and ships tilt. Units back away from what is too near to shoot at.
- Shells leave along the barrel. What a tractor claw holds hangs a little too high.
- Platoons of computer players: the nearest units first, and an ended one no longer answers.
- Submerged carriers that are to load, and shots without a target. Rare cases with cargo, and at the edge of the
  ground in play.

**Drawing and sound**
- Marks of shots above the icons. The edges of map pictures where a building has levelled the ground. How dark a wreck
  is, held against the original on Windows. Smaller differences.
- Each shot with its own pitch, and the rumble of very large units.

**Interface**
- Clicks at the corners of round buttons, marks while they are dragged, a beaten player with allies, changing keys,
  range rings and the income shown.

**The code**
- Split the longest functions. One copy of each function that scripts call, and those that are missing. Lua that holds
  memory too long. Correct Vulkan where only one driver has been tried.
- Tests that hold a number instead of a relation. A page of what we do differently on purpose. Settings that nothing
  reads.
