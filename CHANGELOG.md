# Changelog

What is new for players, the newest version first. The [known issues](docs/known-issues.md) say what does not work yet.

## 0.3.0, not released yet

**New**

- A match comes out the same on a Mac, on Windows and on Linux, so a replay from one plays on the others.
- The option *Anti-Aliasing* smooths the edges of units, buildings and hills.
- The option *Shadow Fidelity* has its three steps. FAF: *Shadow Resolution* works, and goes up to 4096.
- The option *Texture Detail* has its three steps. Low and Medium need less memory.
- The option *Fidelity* has two steps. Normal has the plain water of the original and simpler shadows on units.
- How finely the ground is drawn can be chosen in the box in the main menu: low, normal or high.
- A replay that becomes another match says in the log when that happened and in which part of the match.
- Mac: macOS can turn on its Game Mode when you play in full screen.
- FAF: made for today's version, 3841, as well as for the one of July: the new chat with its commands, and the shell of
  the Aeon's heavy artillery that drills through a shield.
- A new player begins with the finest picture: units keep their details further away, the ground has more of them, and in FAF
  shadows are seen from higher up. If you have played before, your options stay as you have them.
- Nothing outside of OpenSupcom's own folders is changed any more. The folders of the game and of FAF are only read.

**Fixed**

- Some units drove faster than in the original: the Salem on land, the Seraphim sniper in sniper mode, and in FAF hover tanks
  on water.
- Engineers that repair or guard a shield generator mend its shield, too, and the bar over an engineer that repairs shows how
  far the repair is.
- Engineers that repair an aircraft on the ground give it fuel, too.
- Artillery no longer shoots flat over the ground at what no shell of it can reach. It holds its fire.
- FAF: a Loyalist under heavy fire of tactical missiles goes on turning them away. It could stop for the rest of the match.
- FAF: buildings on uneven ground stand on it. Some leaned to one side and hung over the ground.
- FAF: holding `Alt` or `Ctrl` counts, in *Hold alt to force attack move*, in the hotbuild keys and when you paint on the map.
- Large battles stay smooth: the match is calculated on a processor core of its own, so that no picture waits for it. The price
  is that units begin to move a tenth of a second later after your click.
- Large battles slow the game down less, most of all with FAF.
- Buttons and hotkeys are as quick as the mouse in a large battle, and a Stop just before a click no longer takes the
  click's order away.
- FAF: large battles have all of their fire and smoke. Beyond 80,000 particles the rest was left out.
- The air shimmers over fires, explosions and behind strategic missiles, where there were whirls of red and green. Only with
  *Fidelity* at High, as in the original.
- Circles round selected units cost the graphics chip next to nothing, however many units you select. With 200 units they
  took most of each picture's time.
- With more than 127 units of the same range selected, a second circle showed inside their outline where there is none.
- With *Shadow Fidelity* Off the picture costs less.
- Nuclear explosions look as in the original: the ball of fire and the clouds grow, and the smoke runs over the ground from the
  first second. It came five seconds late. Many smaller effects begin at the right moment now, too.
- Windows: folders may have names in any letters, and FAF can be updated while OpenSupcom is open.
- The setup screen always comes at the first start, with the folders of the game and of FAF filled in if they were found. On
  a computer with FAF's client the original game could begin without a question.

## 0.2.0, 31 December 2026

**New**

- Campaign: the six missions of Forged Alliance, with films, objectives and score. Early: you cannot save within a mission.
- Replays: your last skirmish is recorded. Watch it again from any side and at any speed, or save it on the score screen.
- A box in the main menu to change the game's folders, or to switch between FAF and the original game.
- Start in full screen, if you want to.
- *Show the log* in the setup screen, for a bug report.
- `Ctrl+E` shows the icons in the colours of friend and foe.
- A unit's name is shown under its life bar. In FAF the option *Always Show Custom Names* switches it on.
- A sky over every map, with its clouds, planets and stars. The option *Render Sky* switches it off.
- Build on the wreck of a building of the same kind, and the new one starts partly built.
- FAF: *Repair* on the wreck of a building has your engineers build it again.
- FAF: game speed up to +50, as fast as your Mac can.

**Fixed**

- Units and buildings stay visible under their icons when you zoom out, as in the original.
- The unit limit that you choose in the lobby counts.
- Computer allies in FAF listen to orders in the chat.
- Computer players upgrade their shields.
- *End Game* ends the match. It went on behind the score.
- A pause says so on the screen, and the music and the sounds wait with the match.
- The picture stays fluent at high game speed.
- The buttons that mark a place for your allies work.
- The panel for the unit under the mouse works for every unit.
- The preview of a shipyard floats on the water, under the mouse. It was down on the sea floor.
- Engineers reclaim what is in the way before they build.

## 0.1.1, 29 December 2026

- An app for Mac to download, signed and checked by Apple.

## 0.1.0, 29 December 2026

- The first public version: skirmish against the computer, with the original game files or with FAF's.
