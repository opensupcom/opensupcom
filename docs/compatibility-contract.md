# Compatibility contract

OpenSupcom targets observable compatibility with the selected *Supreme
Commander* and *Forged Alliance* profiles. “Compatible” means that unmodified
shipped data and Lua receive the engine contracts they exercise and produce the
expected state transitions. It does not mean every historical Moho symbol exists,
and it does not permit invented success values for unsupported behavior.

## What counts more

When two sources disagree, the earlier one in this list is right:

1. what the original program does, read from its machine code or measured. With FAF's
   files that is FAF's program, and the source of
   [FAF's patches](https://github.com/FAForever/FA-Binary-Patches) says what it changes;
2. what the scripts and data of the selected game define and ask for;
3. a test or a measurement that everybody with the game can repeat; and
4. comments and documents, this one too.

The files of the game are not part of this project. A test that needs them says so and
skips without them, and [gates.md](testing/gates.md#with-and-without-the-game) says how to
point it at your own copy.

## What the gates protect

- `ctest` runs the unit tests, the audits, the network tests and, with the game, whole
  matches and pictures.
- `tests/data/include-boundary.tsv` has which layer of the source includes which.
- `tests/data/unordered-iteration-audit.tsv` has every loop whose order could differ
  between computers, each with a judgement.
- `tests/data/compatibility-baseline.json` holds the binding surface. What else
  `tools/compatibility_baseline.py` asks of simulation, session and pictures is a
  relation, and it holds no value of the installed game. A few other tests do;
  [gates.md](testing/gates.md#tests-that-compare-with-something-recorded) lists them.

Baseline updates are reviewed behavior changes, never an automatic consequence
of moving a file or refactoring code.

## Claim discipline

A public behavioral claim must name a public test, gate, or documented command
that demonstrates it, or be qualified as a limitation/design intent. A green
structural gate does not prove pixels, a unit test does not prove a shipped Lua
lifecycle, and a result for one unit/profile does not establish another.

Unsupported contracts must fail explicitly or be documented as unsupported.
Silent no-ops and plausible placeholder values are not compatibility.
