#!/usr/bin/env python3
"""From how far away a unit is drawn: up to the last LODCutoff of its mesh and a little beyond,
also while it has its icon. A battleship, a tank and a factory at a shore, seen from straight
above at the widths that their own blueprints give. Then all of it once more without them, so
that what is counted, and what is seen beside the icon, is theirs.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

UNITS = {'ues0302': (472, 600), 'uel0201': (452, 580), 'ueb0101': (460, 580)}
FACTORY = 'ueb0101'  # the camera looks at it
# Frames, of which a tick has six. At the start of a match a picture lies over the ground.
START, STEP, STEPS, PAUSE = 400, 12, 12, 60
BEYOND = 16  # ogrids that a mesh is drawn beyond its last LODCutoff (exe 0x007e56c0)
# How much farther away everything counts as being, by the option Level Of Detail, Low, Medium
# and High (exe 0x00fb8d54, 0x00fb8d50, 0x00fb8d4c).
FARTHER = (1.2, 1.0, 0.9)

STAGE = """
local units={}
for id,at in {%s} do
    local u=CreateUnit(id,1,at[1],GetSurfaceHeight(at[1],at[2]),at[2],0,0,0)
    u:SetImmobile(true)
    table.insert(units,u)
end
ForkThread(function()
    WaitTicks(%d)
    for _,u in units do u:Destroy() end
    LOG('[afar] gone')
end)
""" % (','.join("%s={%d,%d}" % (i, *at) for i, at in UNITS.items()),
       (START + STEP * STEPS + PAUSE // 2) // 6)

# The widths are worked out here, because this knows the blueprints as the scripts have left them.
VIEWS = """
local widths,first={},10000
for _,id in {%s} do
    local mesh=__blueprints['/units/'..id..'/'..id..'_mesh']
    local last=mesh.LODs[table.getn(mesh.LODs)].LODCutoff
    LOG('[afar] blueprint '..id..' '..mesh.IconFadeInZoom..' '..last)
    first=math.min(first,mesh.IconFadeInZoom)
    widths[id]=last
end
local steps={{1,0.85*first}}
for _,id in {%s} do
    for _,more in {-10,%d,%d} do table.insert(steps,{1,widths[id]+more}) end
end
-- The option Level Of Detail: Low, nearer than the battleship's reach, and High, beyond it.
local ship=widths.ues0302+%d
table.insert(steps,{0,0.9*ship})
table.insert(steps,{2,1.05*ship})
ForkThread(function()
    local camera=GetCamera('WorldCamera')
    for pass=1,2 do
        for i,step in steps do
            ConExecute('SC_CameraScaleLOD '..step[1])
            camera:SetZoom(step[2],0)
            LOG('[afar] step '..i..' detail '..step[1])
            WaitFrames(%d)
        end
        WaitFrames(%d)
    end
end)
""" % (','.join(f"'{i}'" for i in UNITS), ','.join(f"'{i}'" for i in UNITS),
       BEYOND - 8, BEYOND + 8, BEYOND, STEP + 1, PAUSE + 1)  # WaitFrames counts this one


def run(engine: Path, root: Path, game: str) -> tuple[Path, str]:
    out = capture_dirs.new_dir(f'{game}-', root)
    env = dict(os.environ, OSC_MUTE_AUDIO='1', OSC_ICON_RECT_PROBE='1', OSC_STAGE_LUA=STAGE,
               OSC_STAGE_UI_FRAME=str(START), OSC_STAGE_UI_LUA=VIEWS,
               OSC_PROFILE_STOPS='1')  # with the match's interface, whose view has the option
    second = START + STEP * STEPS + PAUSE
    frames = [begin + STEP * i - 2 for begin in (START, second) for i in range(1, STEPS + 1)]
    x, z = UNITS[FACTORY]
    argv = [str(engine), '--init', env['OSC_FAF_INIT' if game == 'faf' else 'OSC_VANILLA_INIT'],
            '--fa-path', env['OSC_FA_PATH'], '--map', '/maps/SCMP_009/SCMP_009_scenario.lua',
            '--no-fow', '--camera-x', str(x), '--camera-z', str(z), '--camera-dist', '120',
            '--camera-yaw', '0', '--camera-pitch', '1.55', '--width', '1600', '--height', '900',
            '--capture-frames', ','.join(map(str, frames)), '--capture-dir', str(out)]
    done = subprocess.run(argv, env=env, capture_output=True, text=True, errors='replace',
                          timeout=240)
    log = done.stdout + done.stderr
    (out / 'run.log').write_text(log, encoding='utf-8')
    if done.returncode or 'raised' in log:
        raise RuntimeError(f'the run failed: {out}/run.log')
    return out, log


def pictures(log: str) -> list[dict]:
    """What was drawn in each picture, in order."""
    rows, detail, rects = [], None, ''
    for line in log.splitlines():
        if m := re.search(r'\[afar\] step \d+ detail (\d)', line): detail = int(m[1])
        elif m := re.search(r'icon-rects n=\d+ scale=[\d.]+ (.*)', line): rects = m[1]
        elif m := re.search(r'zoom-curve frame=(\d+) zoom=([\d.]+) max_zoom=([\d.]+)', line):
            rows.append(dict(frame=int(m[1]), width=float(m[2]), most=float(m[3]), detail=detail,
                             rects=[[float(n) for n in r.split(',')]
                                    for r in rects.split(';') if r]))
        elif m := re.search(r'\[capture\] drawn units=(\d+) .* icons=(\d+) ', line):
            rows[-1].update(units=int(m[1]), icons=int(m[2]))
    return rows


def beside_the_icon(out: Path, with_it: dict, without: dict) -> float:
    """The share of the factory's square, in the middle of the picture, that is another colour
    with the factory there, leaving out where its icon is."""
    w, h, a = read_rgba8_png(out / f"frame_{with_it['frame']}.png")
    _, _, b = read_rgba8_png(out / f"frame_{without['frame']}.png")
    half = int(3 * w / with_it['width'])
    icon = min(with_it['rects'], default=[0, 0, 0, 0],
               key=lambda r: abs(r[0] + r[2] / 2 - w / 2) + abs(r[1] + r[3] / 2 - h / 2))
    seen = other = 0
    for y in range(h // 2 - half, h // 2 + half):
        for x in range(w // 2 - half, w // 2 + half):
            if icon[0] - 2 <= x <= icon[0] + icon[2] + 2 and \
                    icon[1] - 2 <= y <= icon[1] + icon[3] + 2:
                continue
            k = 4 * (y * w + x)
            seen += 1
            other += max(abs(a[k + c] - b[k + c]) for c in range(3)) > 12
    return other / max(seen, 1)


def check(engine: Path, root: Path, game: str) -> str:
    out, log = run(engine, root, game)
    blueprints = {m[1]: (float(m[2]), float(m[3])) for m in
                  re.finditer(r'\[afar\] blueprint (\w+) ([\d.]+) ([\d.]+)', log)}
    rows = pictures(log)
    if set(blueprints) != set(UNITS) or len(rows) != 2 * STEPS or '[afar] gone' not in log:
        raise RuntimeError(f'{game}: {len(blueprints)} blueprints, {len(rows)} pictures: {out}')
    if any(last < 1.2 * icon for icon, last in blueprints.values()):
        raise RuntimeError(f'{game}: no width at which there are both: {blueprints}')

    seen = {}
    for at, empty in zip(rows, rows[STEPS:]):
        width = at['width']
        if abs(width - empty['width']) > 0.01 or at['detail'] != empty['detail']:
            raise RuntimeError(f'{game}: the second round has other views: {at} {empty}')
        meshes, icons = at['units'] - empty['units'], at['icons'] - empty['icons']
        counts_as = width * FARTHER[at['detail']]
        want = (sum(counts_as < last + BEYOND for _, last in blueprints.values()),
                sum(counts_as >= min(icon, 0.89 * at['most']) for icon, _ in blueprints.values()))
        if (meshes, icons) != want:
            raise RuntimeError(f"{game}: {width:.0f} wide with detail {at['detail']} {meshes} "
                               f'meshes and {icons} icons, not {want[0]} and {want[1]}, by '
                               f'{blueprints}: {out}')
        seen[at['detail'], round(width)] = (meshes, icons, at, empty)

    last = blueprints[FACTORY][1]
    near, far = (beside_the_icon(out, *seen[1, round(last + more)][2:]) for more in (BEYOND - 8, BEYOND + 8))
    # What it has built the ground up with is there at any distance.
    if near < 0.15 or near < 5 * far:
        raise RuntimeError(f'{game}: beside its icon the factory covers {near:.0%} before its '
                           f'mesh ends and {far:.0%} after: {out}')
    both = sum(1 for m, i, *_ in seen.values() if m and i)
    return (f'{game}: {len(seen)} widths, at {both} of them meshes and icons together; beside its '
            f'icon the factory covers {near:.0%}, and {far:.0%} beyond its reach')


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--engine', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--game', required=True, choices=('faf', 'vanilla'))
    args = parser.parse_args()
    init = 'OSC_FAF_INIT' if args.game == 'faf' else 'OSC_VANILLA_INIT'
    for key in (init, 'OSC_FA_PATH', 'VK_ICD_FILENAMES'):
        if not os.environ.get(key) or not Path(os.environ[key]).exists():
            print(f'units-from-afar: {key} unavailable — SKIPPED, not passed')
            return 77
    args.output.mkdir(parents=True, exist_ok=True)
    print('units-from-afar: PASS —', check(args.engine, args.output, args.game))
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        raise SystemExit(f'units-from-afar: FAIL: {error}')
