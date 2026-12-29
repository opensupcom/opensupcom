# Repeatable playtesting

Playtests complement automated gates; they do not replace them. Record enough
context to reproduce the exact population and transition being evaluated.

## Before the run

1. Record `git rev-parse HEAD`, and check that the program is built from it:
   `bash tools/verify_stamp.sh`.
2. Record profile, map, factions/armies, lobby options, AI personality, and any
   non-default flags.
3. State the observation being tested and what evidence would refute it.
4. Run the normal build/test gates appropriate to the changed subsystem.

## During and after the run

- retain the command line, relevant log interval, tick/time, unit blueprint ids,
  army ids, and state before/after the transition;
- count eligible, exercised, and successful objects separately so zero events
  cannot be mistaken for a defect in an empty population;
- capture screenshots or deterministic frames for visual claims; and
- turn a confirmed defect into a focused counterfactual test before fixing it.

For a hidden deterministic capture:

```bash
./build-rel/opensupcom \
  --init "$OSC_FAF_INIT" \
  --fa-path "$OSC_FA_PATH" \
  --map /maps/SCMP_009/SCMP_009_scenario.lua \
  --capture-frames 60,180 \
  --capture-dir /tmp/opensupcom-capture
```

Use `--show-window` only when observation requires an interactive window. A
default strategic camera can hide mesh/material defects behind icons; record any
camera override used for a close inspection.

Look through logs and pictures before you publish them, for paths of your machine, names of
people and computers, network addresses and other windows. A picture of the game may go
into a bug report; it must not be added to the repository.
