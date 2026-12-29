#!/usr/bin/env python3
"""The matches of error_budget.py with several seeds. The number of errors depends on the seed,
8 with one and 448 with another, so a single match does not show whether a change has done
anything.
  1. no thread ends with an error and there is no [critical], with any seed
  2. for each error: the fewest, the most and the mean, and with how many seeds it came, beside the length of each match
About three minutes a seed for the full length. With --gate-ticks it is the short match of
the test, some seconds each.
    python3 tools/error_budget_seeds.py --profile faf [--seeds 8]
    python3 tools/error_budget_seeds.py --profile faf --gate-ticks
Exit codes as in error_budget.py: 0, 1 for a fault or a run that was too short, 77 without a
program or a game.
"""
from __future__ import annotations

import argparse
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import error_budget as eb  # noqa: E402

DEFAULT_SEED = 0x9E3779B97F4A7C15  # SimRandom's fixed default (sim_random.hpp)


def seed_list(n: int) -> list[int | None]:
    """The first is None, the usual match, and the others are always the same numbers."""
    return [None] + [(DEFAULT_SEED + i * 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
                     for i in range(1, n)]


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Run the canonical error-budget run on N seeds and report "
                    "the invariants over N draws plus the per-key spread.")
    ap.add_argument("--profile", required=True,
                    help="game profile (e.g. 'faf', 'vanilla'); names the "
                         "canonical run")
    ap.add_argument("--seeds", type=int, default=8, metavar="N",
                    help="number of seeds; seed 0 is the no-`--seed` "
                         "configuration (default 8)")
    ap.add_argument("--gate-ticks", action="store_true",
                    help="run each seed for the length of the gate (6000 ticks, "
                         "~12 s) instead of the full canonical length (~170 s)")
    ap.add_argument("--engine", default=None)
    ap.add_argument("--fa-path", default=None)
    ap.add_argument("--init", default=None)
    ap.add_argument("--faf-data", default=None)
    ap.add_argument("--keep-logs", default=None, metavar="DIR",
                    help="keep each seed's log here instead of a temp dir")
    args = ap.parse_args()

    if args.seeds < 2:
        ap.error("--seeds must be at least 2 — a 1-seed arm is the single-seed "
                 "gate, which is what this tool exists to replace")

    env = eb.resolve_run_env(args)
    if isinstance(env, int):
        return env
    engine, fa_path, init, faf_data = env

    keep = None
    tmpdir = None
    if args.keep_logs:
        keep = pathlib.Path(args.keep_logs).expanduser().resolve()
        keep.mkdir(parents=True, exist_ok=True)
    else:
        tmpdir = tempfile.TemporaryDirectory(prefix="error-budget-seeds-")
        keep = pathlib.Path(tmpdir.name)

    run_ticks = eb.GATE_TICKS if args.gate_ticks else None
    required = run_ticks if run_ticks is not None else eb.spec_ticks(args.profile)
    seeds = seed_list(args.seeds)
    per_seed: list[dict] = []
    short_seeds: list[int] = []
    try:
        for i, seed in enumerate(seeds):
            label = "sealed" if seed is None else f"{seed:#018x}"
            log = keep / f"{args.profile}-seed{i}.log"
            print(f"=== seed {i + 1} of {len(seeds)} ({label}) ===",
                  flush=True)
            _rc, reached, completed = eb.canonical_run(
                args.profile, engine, fa_path, init, faf_data, log,
                seed=seed, ticks=run_ticks)
            if reached < required and not completed:
                # A short run has fewer errors, so it does not count and the test fails.
                print(f"error_budget_seeds: seed {i} SHORT — reached tick "
                      f"{reached} of {required}; excluding it and failing "
                      f"the arm", file=sys.stderr)
                short_seeds.append(i)
                continue
            buckets, total, _skipped = eb.scan([str(log)])
            forked, _tolerated, critical = eb.invariant_counts([str(log)])
            counts = {k: b["count"] for k, b in buckets.items()}
            per_seed.append({
                "index": i, "label": label, "reached": reached,
                "lines": total, "keys": len(counts),
                "raises": sum(counts.values()),
                "forked": forked, "critical": critical,
                "counts": counts,
            })
            print(f"seed {i}: {total} lines, {len(counts)} keys, "
                  f"{per_seed[-1]['raises']} raises, "
                  f"{forked} thread deaths, {critical} criticals",
                  flush=True)
    finally:
        if tmpdir is not None and not short_seeds:
            tmpdir.cleanup()

    n = len(per_seed)
    print()
    print(f"profile:          {args.profile}")
    print(f"seeds completed:  {n} of {len(seeds)}"
          + (f"  (SHORT: {short_seeds})" if short_seeds else ""))
    if per_seed:
        ticks = [s["reached"] for s in per_seed]
        raises = [s["raises"] for s in per_seed]
        print(f"game length:     min {min(ticks)} / max {max(ticks)} ticks "
              f"per seed: {ticks}   (a count means "
              f"nothing without it)")
        print(f"total raises:    min {min(raises)} / max {max(raises)} / "
              f"mean {sum(raises) / n:.1f}  per seed: {raises}   "
              f"(what differs between seeds is chance)")
    print()

    union: dict[str, list[int]] = {}
    for s in per_seed:
        for key, count in s["counts"].items():
            union.setdefault(key, [0] * n)[s["index"]] = count
    hdr = (f"{'appeared':>8} {'min':>5} {'max':>5} {'mean':>7}  key")
    print(hdr)
    print("-" * len(hdr))
    for key in sorted(union, key=lambda k: (-max(union[k]), k)):
        counts = union[key]
        non_zero = sum(1 for c in counts if c > 0)
        mean = sum(counts) / n
        print(f"{non_zero:>5}/{n:<2} {min(counts):>5} {max(counts):>5} "
              f"{mean:>7.1f}  {key}")
    print()

    dead = [s for s in per_seed if s["forked"] > 0]
    crits = [s for s in per_seed if s["critical"] > 0]
    verdicts = []
    if short_seeds:
        verdicts.append("a seed run was short — the spread above is measured "
                        "against less game on that seed")
    if dead:
        verdicts.append(f"{len(dead)} of {n} seeds had forked-thread deaths"
                        + " (".join(f" seed {s['index']}: {s['forked']}"
                                    for s in dead) + ")")
    if crits:
        verdicts.append(f"{len(crits)} of {n} seeds raised [critical]"
                        + " (".join(f" seed {s['index']}: {s['critical']}"
                                    for s in crits) + ")")
    if verdicts:
        for v in verdicts:
            print(f"arm FAILED: {v}")
        return 1
    print(f"arm holds: zero forked-thread deaths and zero [critical] raises "
          f"across all {n} seeds. The spread above is the draw noise — a "
          f"bucket that moves with the draw is not a finding.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
