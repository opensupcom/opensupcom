#!/usr/bin/env python3
"""How far does a FAF match depend on when Lua collects its garbage?

  compare_collections.py <binary> [--seed 11] [--ticks 8000] [--every 50] [--unit id]

Plays the same match twice, once collecting as often as the engine does it and once every
`--every` ticks, and says where the two part: the last tick whose hashes agree and the first
line of the log that is another one. With --unit, what both logs say of that entity around it.

It is a tool and no test. FAF counts dead units and props in its tables with weak values
until the collector takes them out, so two such matches part sooner or later by design,
in retail too. That is why the engine collects at fixed ticks and at no other. That nothing
which is alive is ever taken out is what tests/check_weak_tables_gate.cmake asks.
"""
import argparse, os, re, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from profile_game import environment

NOISE = re.compile(r'\[(memory|THREADS|LUA-SIZE|weak)\]|\d ?[mu]s\b|prefs|Preferences|collect|0x[0-9a-f]{6}|live effects')


def lines(path):
    """(tick, line) without what differs between any two runs"""
    tick = 0
    for line in open(path, errors='replace', encoding="utf-8"):
        m = re.search(r'  Tick (\d+): |^SYNC tick=(\d+)', line)
        if m: tick = int(m[1] or m[2])
        if line.startswith('SYNC'):
            yield tick, re.sub(r'(total|lua_state)=[0-9a-f]+ ?', '', line).strip()
        elif tick and not NOISE.search(line):
            yield tick, re.sub(r'^\[[^\]]*\] ', '', line).rstrip()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('binary')
    p.add_argument('--seed', type=int, default=11)
    p.add_argument('--ticks', type=int, default=8000)
    p.add_argument('--every', type=int, default=50)
    p.add_argument('--unit', type=int)
    a = p.parse_args()
    env, root = environment()
    env['OSC_MUTE_AUDIO'] = '1'
    with tempfile.TemporaryDirectory() as out:
        logs, runs = [], []
        for every in (0, a.every): # 0: the engine's own distance
            logs.append(os.path.join(out, '%d.log' % every))
            runs.append(subprocess.Popen(
                ['nice', a.binary, '--fa-path', env['OSC_FA_PATH'], '--init', env['OSC_FAF_INIT'],
                 '--ai-skirmish', '--map', '/maps/SCMP_009/SCMP_009_scenario.lua', '--ai-personality', 'turtle',
                 '--seed', str(a.seed), '--ticks', str(a.ticks), '--sync-digest', '--log-level', 'debug'],
                cwd=root, env=dict(env, OSC_LUA_GC_EVERY=str(every)), stdin=subprocess.DEVNULL,
                stdout=open(logs[-1], 'w', encoding="utf-8"), stderr=subprocess.STDOUT))
        for run in runs: run.wait()
        usual, forced = (list(lines(f)) for f in logs)
        hashes = [[x for x in l if x[1].startswith('SYNC')] for l in (usual, forced)]
        if not hashes[0] or len(hashes[0]) != len(hashes[1]):
            sys.exit('%d and %d hashes: a match did not run through' % tuple(map(len, hashes)))
        apart = next((x[0] for x, y in zip(*hashes) if x != y), None)
        if apart is None:
            print('the same match: %d hashes agree' % len(hashes[0]))
            return 0
        print('parted: the hashes differ from tick %d on' % apart)
        for x, y in zip(usual, forced):
            if x[1] != y[1]:
                print('  first other line, after tick %d\n    as ever:  %s\n    --every:  %s' % (x[0], x[1][:200], y[1][:200]))
                break
        if a.unit is not None:
            for name, log in (('as ever', usual), ('every %d' % a.every, forced)):
                print('  #%d, %s' % (a.unit, name))
                for t, l in log:
                    if re.search(r'#%d\b' % a.unit, l) and abs(t - apart) <= 300 and 'Emitter' not in l and 'Trail' not in l:
                        print('    %d %s' % (t, l[:200]))
        return 1


if __name__ == '__main__':
    sys.exit(main())
