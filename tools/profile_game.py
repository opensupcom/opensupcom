#!/usr/bin/env python3
"""Where the time of a large match goes, by tick and by frame.

  profile_game.py run <binary> <case> --out <folder> [--ticks n] [--seed n] [--frames]
                      [--sample s] [--lua n] [--digest] [--plain]
      Plays the case (`cases` lists them). Without --frames the simulation alone, every
      tick a row. With it a hidden window that draws at minutes 5, 15, 30 and 45, close
      by, further off, the same with units selected, and from the greatest height, with the
      game's interface, and plays the time between undrawn.
        --sample s   a native profile (`sample`) of s seconds after each of those points
        --lua n      which script functions every n-th VM instruction is in. Needs --collect:
                     to look at a thread makes its stack grow, which counts as heap and so
                     moves the collector, on which a FAF game depends
        --digest     the state's hash every 50 ticks, for `same`
        --plain      without --profile, for the other side of `same`
        --unit u     instructions or cycles, not time (macOS): a million is a "ms" then. The
                     first is the same in every run, whatever else the machine does
        --collect n  a full collection of the scripts' garbage every n ticks. FAF keeps
                     units in weak tables, so its game depends on when the collector runs,
                     and another size of any script object moves that: `same` over more
                     than about 12,000 ticks of FAF needs --collect 25 on both sides
  profile_game.py report <out folder>   medians, worst 1 % and means of every part
  profile_game.py compare <before> <after>   the same ticks of the same game, in pairs
  profile_game.py same <a> <b>           is it the same game? By its hashes and its log
  profile_game.py native <file>          a `sample` file by function

What the numbers are: `ms` columns are wall time of the zones of core/profiler.hpp;
"self" leaves out the zones inside. A native profile stops the process once in a
millisecond, so ticks beside it are slower and none of them is in a window here.
Script functions are ranked by instructions and not by time; what a binding costs is
under its C++ name in the native profile.
"""
import argparse, os, pathlib, re, statistics, subprocess, sys, time

FAF, VAN = 'OSC_FAF_INIT', 'OSC_VANILLA_INIT'
# No map of the game has eight places on 10 km; Open Palms has the most, six.
CASES = {
    'faf20': (FAF, 'SCMP_009', 8),   # Seton's Clutch, 20 km, land, air and sea
    'faf10': (FAF, 'SCMP_007', 6),   # Open Palms, 10 km
    'van20': (VAN, 'SCMP_009', 8),
    'van10': (VAN, 'SCMP_007', 6),
    'fafland': (FAF, 'SCMP_001', 8), # Burial Mounds, 20 km, land
    'faftrees': (FAF, 'SCMP_005', 7), # Gentleman's Reef, 40 km, 46,971 trees and rocks
    'faf81': (FAF, 'SCMP_030', 8), # Frostmill Ruins, 81 km, land
    'faf81sea': (FAF, 'SCMP_029', 8), # Betrayal Ocean, 81 km, sea
}
POINTS = [3000, 9000, 18000, 27000]  # minutes 5, 15, 30, 45
WINDOW = 600
# The width of the view, in ogrids; + with the units in view selected.
ZOOMS = ['130', '530', '530+', '99999']
FIRST, DRAWN, SETTLE = 600, 240, 60  # frames at the start, for each view, and of those the ones that do not count


def environment():
    """.opensupcom.env of this tree, unless the shell has it already."""
    env = dict(os.environ)
    root = pathlib.Path(__file__).resolve().parent.parent
    text = (root / '.opensupcom.env').read_text(encoding="utf-8") if (root / '.opensupcom.env').exists() else ''
    for line in text.splitlines():
        m = re.match(r'(\w+)="?([^"\n]*)"?\s*$', line)
        if m and m[1] not in env:
            env[m[1]] = re.sub(r'\$(\w+)', lambda v: env.get(v[1], ''), m[2])
    return env, root


def run(a):
    init, map_name, armies = CASES[a.case]
    env, root = environment()
    out = pathlib.Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    env['OSC_MUTE_AUDIO'] = '1'
    if a.collect: env['OSC_LUA_GC_EVERY'] = str(a.collect)
    if a.unit: env['OSC_PROFILE_UNIT'] = a.unit
    cmd = [str(pathlib.Path(a.binary).resolve()), '--fa-path', env['OSC_FA_PATH'],
           '--init', env[init], '--map', '/maps/%s/%s_scenario.lua' % (map_name, map_name),
           '--ai-armies', str(armies), '--ai-personality', a.personality,
           # `same` compares what is built, line by line, and that is in the log from debug on.
           # Where time is measured the log is a player's.
           '--seed', str(a.seed), '--log-level', 'debug' if a.digest else 'info']
    points = [p for p in POINTS if p < a.ticks] or [a.ticks // 2]
    if a.frames:
        stops = [(p, z) for p in points for z in ZOOMS]
        env['OSC_PROFILE_STOPS'] = ','.join('%d@%s' % s for s in stops)
        cmd += ['--capture-frames', ','.join(str(FIRST + DRAWN * (i + 1)) for i in range(len(stops))),
                '--capture-dir', str(out / 'pictures')]
    else:
        cmd += ['--ai-skirmish', '--ticks', str(a.ticks)]
        if a.digest: cmd.append('--sync-digest')
    if not a.plain:
        cmd.append('--profile')
        env['OSC_PROFILE_ROWS'] = str(out / 'rows.txt')
        if a.lua: env['OSC_LUA_SAMPLE'] = str(a.lua)
    (out / 'command.txt').write_text(' '.join(cmd) + '\n', encoding="utf-8")
    began = time.time()
    marks = [p + (WINDOW if not a.frames else 0) for p in points]
    samplers = []
    with open(out / 'log.txt', 'w', encoding="utf-8") as log:
        p = subprocess.Popen(['nice', '-n', '5'] + cmd, cwd=root, env=env, text=True,
                             errors='replace', stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        for line in p.stdout:
            log.write(line)
            m = re.search(r'  Tick (\d+): |\[profile\] stop \d+ at tick (\d+)', line)
            if not (m and a.sample and marks and int(m[1] or m[2]) >= marks[0]): continue
            tick = marks.pop(0)
            # `nice` execs the game, so p.pid is the game itself.
            samplers.append(subprocess.Popen(
                ['/usr/bin/sample', str(p.pid), str(a.sample), '1', '-file',
                 str(out / ('native_%05d.txt' % tick))],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
        code = p.wait()
    for s in samplers: s.wait()
    print('%s: exit %d after %.0f s, %s' % (a.case, code, time.time() - began, out))
    return code


def rows_of(folder):
    """(zone names, counter names, [(tick, frame us, {zone: (us, self, calls)}, {counter: n})])"""
    path = pathlib.Path(folder)
    zones, counters, rows = {}, {}, []
    for line in open(path / 'rows.txt' if path.is_dir() else path, encoding="utf-8"):
        part = line.split()
        if part[0] == 'Z': zones[int(part[1])] = part[3]
        elif part[0] == 'N': counters[int(part[1])] = ' '.join(part[2:])
        elif part[0] == 'F' and line.endswith('\n'):
            z, n = {}, {}
            for item in part[3:]:
                if '=' in item:
                    k, _, v = item.partition('='); n[int(k)] = int(v)
                else:
                    k, us, own, calls = item.split(':'); z[int(k)] = (float(us), float(own), int(calls))
            rows.append((int(part[1]), float(part[2]), z, n))
    return zones, counters, rows


def worst(values, share=0.99):
    s = sorted(values)
    return s[min(len(s) - 1, int(share * len(s)))]


WAITS = ('Render::gpu_wait', 'Render::acquire')


def table(title, zones, rows, least=0.02):
    print('\n%s (%d rows)\n  %-28s %8s %8s %8s %8s %8s' %
          (title, len(rows), 'ms', 'median', 'worst 1%', 'mean', 'self', 'calls'))
    lines = []
    for i, name in zones.items():
        us = [r[2].get(i, (0, 0, 0)) for r in rows]
        if not any(c for _, _, c in us): continue
        lines.append((statistics.fmean(u[0] for u in us) / 1000, name,
                      statistics.median(u[0] for u in us) / 1000, worst([u[0] for u in us]) / 1000,
                      statistics.fmean(u[1] for u in us) / 1000, statistics.fmean(u[2] for u in us)))
    for mean, name, median, top, own, calls in sorted(lines, reverse=True):
        if mean >= least: print('  %-28s %8.3f %8.3f %8.3f %8.3f %8.1f' % (name, median, top, mean, own, calls))


def windows(folder):
    """[(title, rows)]: 600 ticks from each point on, or the frames of each view."""
    zones, counters, rows = rows_of(folder)
    ids = {n: i for i, n in zones.items()}
    frame, tick = ids.get('Render::frame'), ids.get('Sim::tick')
    out = []
    if frame is not None and any(frame in r[2] for r in rows):
        groups, last = [], False
        for r in rows:
            drawn = frame in r[2]
            if drawn and not last: groups.append([])
            if drawn: groups[-1].append(r)
            last = drawn
        # A view follows the one before it without a tick between: cut by number.
        views = []
        for g in groups[1:]:  # the first is the start; the last picture ends the run in the middle of its frame
            views += [g[i:i + DRAWN] for i in range(0, len(g) - DRAWN + 2, DRAWN)]
        for i, g in enumerate(views):
            out.append(('frames at tick %d, zoom %s' % (g[0][0], ZOOMS[i % len(ZOOMS)]), g[SETTLE:]))
    elif tick is not None:
        rows = [r for r in rows if tick in r[2]]
        for p in POINTS:
            w = [r for r in rows if p < r[0] <= p + WINDOW]
            if len(w) >= WINDOW // 2: out.append(('ticks %d to %d' % (w[0][0], w[-1][0]), w))
        if not out and rows: out.append(('all %d ticks' % len(rows), rows))
    return zones, counters, out


def all_ticks(folder):
    """Every tick of the match, also those between the drawn moments. In the tables a picture
    without a tick counts as one of 0 ms."""
    zones, _, rows = rows_of(folder)
    tick = {n: i for i, n in zones.items()}.get('Sim::tick')
    spent = [(r[0], r[2][tick][0] / 1000) for r in rows if r[2].get(tick, (0,))[0] > 0]
    print('\nall ticks, ms                    ticks   median worst 5% worst 1%  slowest')
    for end in POINTS:
        v = [ms for at, ms in spent if end - 3000 < at <= end]
        if v:
            print('  minutes %2d to %2d %18d %8.1f %8.1f %8.1f %8.1f' % (
                (end - 3000) // 600, end // 600, len(v), statistics.median(v), worst(v, 0.95), worst(v), max(v)))


def report(a):
    zones, counters, wins = windows(a.folder)
    for title, rows in wins:
        table(title, zones, rows)
        for i, name in counters.items():
            values = [r[3][i] for r in rows if i in r[3]]
            if values: print('  %-28s %8.0f' % (name, statistics.median(values)))
        if title.startswith('frames'):
            work = [sum(own for i, (_, own, _) in r[2].items()
                        if zones[i] not in WAITS and not zones[i].startswith('GPU::')) / 1000 for r in rows]
            print('  %-28s %8.3f %8.3f %8.3f' % ('processor, all but waiting', statistics.median(work),
                                                worst(work), statistics.fmean(work)))
    all_ticks(a.folder)
    log = pathlib.Path(a.folder) / 'log.txt'
    if log.exists():
        for line in open(log, errors='replace', encoding="utf-8"):
            if '[LUASAMPLE]' in line or 'SLOWEST TICKS' in line or '[THREADS]' in line or 'profile @' in line:
                print(line.rstrip()[:200])
    for f in sorted(pathlib.Path(a.folder).glob('native_*.txt')):
        print('\n%s' % f.name); native_file(f, 30)


def compare(a):
    """Two builds that play the same game: tick by tick, so what happens in it falls away."""
    (za, _, wa), (zb, _, wb) = windows(a.before), windows(a.after)
    for (title, ra), (_, rb) in zip(wa, wb):
        at = {r[0]: r for r in rb}
        pairs = [(x, at[x[0]]) for x in ra if x[0] in at] if title.startswith('ticks') else list(zip(ra, rb))
        print('\n%s, %d pairs\n  %-28s %8s %8s %8s %18s' %
              (title, len(pairs), 'ms', 'before', 'after', 'change', 'median of pairs'))
        ib = {n: i for i, n in zb.items()}
        lines = []
        for i, name in za.items():
            j = ib.get(name, -1)
            x = [p[0][2].get(i, (0, 0, 0))[0] / 1000 for p in pairs]
            y = [p[1][2].get(j, (0, 0, 0))[0] / 1000 for p in pairs]
            if not any(x) and not any(y): continue
            lines.append((statistics.fmean(x), name, statistics.fmean(y),
                          statistics.median(v - u for u, v in zip(x, y))))
        for x, name, y, d in sorted(lines, reverse=True):
            if max(x, y) >= 0.02:
                print('  %-28s %8.3f %8.3f %7.1f%% %+18.3f' % (name, x, y, 100 * (y - x) / x if x else 0, d))


def same(a):
    def lines(folder, want):
        return [l for l in open(pathlib.Path(folder) / 'log.txt', errors='replace', encoding="utf-8") if want(l)]
    # An older program also counts "vetted" units in these lines.
    strip = lambda l: re.sub(r'^\[[^\]]*\] (\[[^\]]*\] )*| \| \d+ vetted', '', l).strip()
    ok = True
    # The state's hash has parts; `total` is all of them together. `lua_state` is another one in
    # every run of the same program (the scripts keep times), so it says nothing.
    x, y = ([dict(p.split('=') for p in l.split()[1:]) for l in lines(f, lambda l: l.startswith('SYNC '))]
            for f in (a.a, a.b))
    if not x or len(x) != len(y): ok = False; print('hashes: %d and %d' % (len(x), len(y)))
    for part in (x[0] if x and y else ()):
        at = [u['tick'] for u, v in zip(x, y) if u[part] != v[part]]
        if part not in ('total', 'lua_state') and at: ok = False; print('%s DIFFERS in %d of %d hashes, first at tick %s' % (part, len(at), len(x), at[0]))
    if ok: print('%d hashes, every part the same (lua_state is never)' % len(x))
    x, y = (list(map(strip, lines(f, lambda l: re.search(
        r'  Tick \d+: |tech:|econ:|killed=|army score|start_build: entity', l)))) for f in (a.a, a.b))
    first = next((i for i, (u, v) in enumerate(zip(x, y)) if u != v), None)
    if first is None and len(x) == len(y) and x: print('%d log lines, all the same' % len(x))
    else:
        ok = False
        print('log lines DIFFER: %d and %d' % (len(x), len(y)))
        if first is not None: print('  first:\n   %s\n   %s' % (x[first], y[first]))
    return 0 if ok else 1


def native_file(path, top):
    """`sample`'s call tree of the thread with the most samples, by function. A function counts
    once for a stack, however often it is in it.
    """
    stack, threads = [], []
    for line in open(path, errors='replace', encoding="utf-8"):
        if line.startswith('Total number in stack'): break
        m = re.match(r'^([ +!:|]*)(\d+) (.+?)(?:  \(in ([^)]*)\).*)?$', line.rstrip())
        if not m or not m[1]: continue
        depth, count, name = len(m[1]), int(m[2]), m[3]
        if name.startswith('Thread_'):
            threads.append((count, {}, {})); stack = []; continue
        if not threads: continue
        while stack and stack[-1][0] >= depth: stack.pop()
        name = name.replace('(anonymous namespace)', '{}').replace('operator()', 'operator{}')
        name = re.sub(r'\(.*', '', name)[:80] or name
        _, within, own = threads[-1]
        if stack: own[stack[-1][1]] = own.get(stack[-1][1], 0) - count
        own[name] = own.get(name, 0) + count
        if all(name != s[1] for s in stack): within[name] = within.get(name, 0) + count
        stack.append((depth, name))
    if not threads: print('  no call tree in', path); return
    total, within, own = max(threads, key=lambda t: t[0])
    for title, d in (('in the function itself', own), ('with what it calls', within)):
        print('  %s, %% of %d samples:' % (title, total))
        for name, n in sorted(d.items(), key=lambda kv: -kv[1])[:top]:
            print('    %5.1f  %s' % (100 * n / total, name))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = p.add_subparsers(dest='what', required=True)
    r = s.add_parser('run'); r.add_argument('binary'); r.add_argument('case', choices=CASES)
    r.add_argument('--out', required=True); r.add_argument('--ticks', type=int, default=POINTS[-1] + WINDOW + 1000)
    r.add_argument('--seed', type=int, default=1); r.add_argument('--personality', default='adaptive')
    r.add_argument('--sample', type=int, default=0); r.add_argument('--lua', type=int, default=0)
    r.add_argument('--collect', type=int, default=0); r.add_argument('--unit', choices=('instructions', 'cycles'))
    for flag in ('--frames', '--digest', '--plain'): r.add_argument(flag, action='store_true')
    s.add_parser('report').add_argument('folder')
    c = s.add_parser('compare'); c.add_argument('before'); c.add_argument('after')
    d = s.add_parser('same'); d.add_argument('a'); d.add_argument('b')
    n = s.add_parser('native'); n.add_argument('file'); n.add_argument('--top', type=int, default=60)
    s.add_parser('cases')
    a = p.parse_args()
    if a.what == 'run' and a.lua and not a.collect: p.error('--lua needs --collect, for instance 25')
    if a.what == 'run': return run(a)
    if a.what == 'report': return report(a)
    if a.what == 'compare': return compare(a)
    if a.what == 'same': return same(a)
    if a.what == 'native': return native_file(a.file, a.top)
    for name, (init, map_name, armies) in CASES.items(): print(name, init, map_name, armies)


if __name__ == '__main__':
    sys.exit(main())
