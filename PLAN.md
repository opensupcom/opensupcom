# Plan

What we want to do, and in which order. There are no dates and no promises: this is a hobby project.

What is done leaves this page. What players notice of it is in the [changelog](CHANGELOG.md), and what does not work
yet in the [known issues](docs/known-issues.md).

**Do you want to take something?** Open an issue first, so that nobody does it twice.
[CONTRIBUTING.md](CONTRIBUTING.md) says the rest.

## 0.3: the rhythm of a match, speed and graphics

1. **Measure:** where the time goes in large, late matches with both games, and what makes a frame come late. The same
   matches again at the end.
2. **The same sine on every system.** Each has a maths library of its own, and they differ in the last digit, so a
   match does not come out the same on a Mac, on Windows and on Linux. In a trial with functions of our own it did, on
   a Mac and on Linux. That is needed for replays between them, and to play together.
3. **Weapons, scripts and movement take turns as in the original.** Now the scripts have theirs a moment too late, and
   so a Loyalist under fire can lose its missile defence.
4. **The match is calculated beside the drawing,** so that a frame no longer waits for it.
5. **No more short stops late in a match,** when Lua clears its memory in one go.
6. **Graphics options that do something:** shadow quality and resolution, anti-aliasing, Fidelity, Texture Detail,
   then FAF's own look of units and ground, and how fine the ground is drawn.

## After that

1. **Saving and loading,** also within a mission. The hard part is to save scripts that are running.
2. **Mods**, and with them perhaps FAF's own co-op campaign.
3. **Playing together,** first on a local network, then online. Today two computers in one match drift apart.
4. **Windows and Linux to download,** when somebody with a real graphics card has seen it run.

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
- Shimmering air behind strategic missiles. Marks of shots above the icons. The edges of map pictures where a building
  has levelled the ground. How dark a wreck is, held against the original on Windows. Smaller differences.
- Each shot with its own pitch, and the rumble of very large units.

**Interface**
- Clicks at the corners of round buttons, marks while they are dragged, a beaten player with allies, changing keys,
  range rings and the income shown.

**The code**
- Split the longest functions. One copy of each function that scripts call, and those that are missing. Lua that holds
  memory too long. Correct Vulkan where only one driver has been tried.
- Tests that hold a number instead of a relation. A page of what we do differently on purpose. Settings that nothing
  reads.
