# How this was made

This is a hobby project, made for fun. Please don't take it too seriously.

## Appreciation for the original game

In 2007 one of the best RTS games ever made was released: Supreme Commander, by Chris Taylor and his team at Gas Powered Games.
It was a spiritual follow-up to his earlier game, Total Annihilation.

I have spent countless hours in Supreme Commander, its expansion and its sequel, and I appreciate and value the hard work of
the original developers. My thanks also go to the Forged Alliance Forever community, who have kept the game alive for so many years.

Almost 20 years later it is hard to play on a modern machine, especially one with Apple Silicon. This rewrite pays homage to the
original, and players who wish to try it have to own a legal copy of Supreme Commander: Forged Alliance, for example from Steam.

The purpose of this project was to learn, to practise working with agents, and to feel some nostalgia for an era long gone, with
one of my favourite games of all time.

## Most of the code was written by AI assistants

OpenSupcom grew out of an engine that Brandon Wiemerslage published in 2026. Since then I have directed the work, and AI
assistants (Claude, Codex, Kimi, GLM, Grok and DeepSeek) have done most of it: they wrote most of the code and the tests, and
orchestrated many playthroughs (either with AI players only, or played by me). I decided what to build and in which order,
set the rules, played the results and judged them. Not every line has been read by a person.

As I have not been able to play the original game side by side to compare the final result, a lot of the feedback has come from
memory. So while the ambition is to recreate the engine as faithfully as possible, to allow the same experience, it cannot be
guaranteed.

The project aims for accuracy, and for quality that lasts, by measuring: more than a thousand tests; checks that a test really
fails when the bug is put back; comparison of pictures; and long games of the computer against itself. Expect some odd places all
the same.

## How the agents worked together

A workflow I found useful was to separate concerns across agents. The team typically consisted of these roles:

- **Project lead:** the automated orchestrator, who kept the backlog and the plan.
- **Archaeologist:** the reverse engineering specialist, who wrote detailed specifications based on the original binaries (Grok,
  DeepSeek).
- **Developer:** took tasks and spun up waves of sub-agents to carry them out in parallel.
- **Reviewer:** gave feedback on pull requests, spotted bugs, and so on.

In the final push, taking the project over the finishing line, it was mostly Claude Opus 5.6 in all of these roles.

What was a game changer was the loop between picture and code: an agent that changes the code, looks at what the engine draws, and
corrects itself. It became available in late summer 2026 and really started to shine during the fall.

The shaders showed it best. They were particularly challenging to get right: many times an agent would confidently state that now it
looks correct, and the shader was total garbage. The better loop improved this vastly.

There was also a fun moment where the shader math matched the original exactly, but the picture was still wrong because of quirks in
DirectX 9. The agents not only had to figure out how the original shaders worked, they also had to take the oddities of old DX9 into
consideration.

## The original program was reverse engineered

To let the game's scripts run unchanged, the engine has to behave like the original. Where the scripts and data do not say
how, the answer was looked up in the original program:

- the names of the functions it offers to Lua were taken from `SupremeCommander.exe`;
- its machine code, and that of `MohoEngine.dll` and of FAF's `ForgedAlliance.exe`, was read to learn rules and numbers:
  how a turret turns, when a shield comes back, in which order things happen;
- some of its functions were run on made-up input and the results noted, to compare ours with
  (`tests/data/air-*-native.json`);
- the game's scripts, blueprints and shaders were read, and the source of
  [FAF's engine patches](https://github.com/FAForever/FA-Binary-Patches).

The C++ added here was then written anew. The shaders were written after reading the game's shaders. They calculate the same thing
with the same constants, because the picture has to match, so some lines come out alike: there are not many ways to write them.
A check (`tools/audit_shader_copies.py`) brings both to the same words and looks for equal pieces: the longest is a loop over
seven samples.
Where a comment or a test has to show what a script of the game asks of the engine, it quotes a line or a few of that script and
says where it is. The engine was not written by people who had never seen the original either.

No file of the game is in this repository, and none may be added.

## What the odd references mean

| Word | Meaning |
|---|---|
| retail, vanilla | the original game; "retail" often means its program, "vanilla" its scripts and data |
| FAF | Forged Alliance Forever |
| the corpus | the scripts and data of the installed game |
| `0x0069c090`, "the exe" | an address in `SupremeCommander.exe`; from `0x10000000` on in `MohoEngine.dll`; in `ForgedAlliance.exe` if it says FAF |
| `Unit.lua:1105` | a line in the game's own scripts, in your installation |
| gate | a test that starts the engine |
| sealed, ratchet | a recorded number that may only change in one direction, or on purpose |

The addresses are there so that a claim can be checked. `tools/pe_probe.py` looks one up in your own copy of the game.
