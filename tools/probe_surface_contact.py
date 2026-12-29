#!/usr/bin/env python3
"""How two units push each other, by the original programs themselves, held against ours, on
boxes made here.

It needs pefile, capstone and unicorn, .opensupcom.env, and --driver, a small program built
from src/sim/surface_contact.cpp with -ffp-contract=off. No bytes of the game are written.
"""
import argparse
import math
import random
import struct
import subprocess

from pe_probe import Image
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32
from unicorn.x86_const import (
    UC_X86_REG_ESP, UC_X86_REG_ESI, UC_X86_REG_EAX, UC_X86_REG_EIP,
)


class Oracle:
    def __init__(self, image):
        self.uc = Uc(UC_ARCH_X86, UC_MODE_32)
        img = Image(image)
        self.entry = {'moho': 0x10071330, 'faf': 0x00474830}[image]
        lo = min(a for _, a, _ in img.sections) & ~4095
        hi = (max(a + len(d) for _, a, d in img.sections) + 4095) & ~4095
        self.uc.mem_map(lo, hi - lo)
        for _, address, data in img.sections:
            self.uc.mem_write(address, data)
        self.uc.mem_map(0x20000000, 0x20000)

    def boxes(self, a, b):
        self.uc.mem_write(0x20000000, struct.pack('<15f', *a))
        self.uc.mem_write(0x20000100, struct.pack('<15f', *b))
        self.uc.mem_write(0x20000200, bytes(40))
        self.uc.mem_write(0x20010000, struct.pack(
            '<III', 0x20001000, 0x20000000, 0x20000100))
        self.uc.reg_write(UC_X86_REG_ESP, 0x20010000)
        self.uc.reg_write(UC_X86_REG_ESI, 0x20000200)
        self.uc.emu_start(self.entry, 0x20001000, count=100000)
        if self.uc.reg_read(UC_X86_REG_EIP) != 0x20001000:
            raise RuntimeError('guest instruction limit reached, no result')
        hit = bool(self.uc.reg_read(UC_X86_REG_EAX) & 255)
        result = struct.unpack('<10f', self.uc.mem_read(0x20000200, 40))
        return hit, result[-1]


def box(x=0, y=0, z=0, hx=1, hy=2, hz=5, yaw=0, pitch=0, roll=0):
    c, s = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(pitch), math.sin(pitch)
    cr, sr = math.cos(roll), math.sin(roll)
    # The columns of Ry * Rx * Rz.
    axes = [c*cr+s*sp*sr, cp*sr, -s*cr+c*sp*sr,
            -c*sr+s*sp*cr, cp*cr, s*sr+c*sp*cr,
            s*cp, -sp, c*cp]
    return [x, y, z, *axes, hx, hy, hz]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--driver', required=True)
    ap.add_argument('--pairs', type=int, default=1000)
    ap.add_argument('--seed', type=int, default=720)
    ap.add_argument('--full-rotation', action='store_true',
                    help='also randomize pitch and roll, rather than yaw only')
    args = ap.parse_args()
    if args.pairs < 1:
        ap.error('--pairs must be positive')
    rng = random.Random(args.seed)
    pairs = []
    for _ in range(args.pairs):
        a = box(hx=rng.uniform(.1, 6), hy=rng.uniform(.1, 5),
                hz=rng.uniform(.1, 8), yaw=rng.uniform(-3, 3))
        b = box(x=rng.uniform(-10, 10), y=rng.uniform(-5, 5),
                z=rng.uniform(-10, 10), hx=rng.uniform(.1, 6),
                hy=rng.uniform(.1, 5), hz=rng.uniform(.1, 8),
                yaw=rng.uniform(-3, 3))
        if args.full_rotation:
            for body in (a, b):
                body[3:12] = box(yaw=rng.uniform(-3, 3),
                                 pitch=rng.uniform(-3, 3),
                                 roll=rng.uniform(-3, 3))[3:12]
        pairs.append((a, b))
    data = ''.join(' '.join(map(str, a + b)) + '\n' for a, b in pairs)
    native = subprocess.check_output([args.driver], input=data, text=True).splitlines()
    if len(native) != len(pairs):
        raise RuntimeError('native driver did not answer every pair')
    failures = 0
    for name in ('moho', 'faf'):
        oracle = Oracle(name)
        mismatches = hits = 0
        max_delta = 0
        for (a, b), line in zip(pairs, native):
            hit, depth = oracle.boxes(a, b)
            actual_hit, actual_depth = line.split()
            delta = abs(depth - float(actual_depth)) if hit else 0
            hits += hit
            max_delta = max(max_delta, delta)
            mismatches += hit != bool(int(actual_hit)) or delta > 1e-5
        failures += mismatches
        print(f'{name}: pairs={len(pairs)} intersecting={hits} '
              f'mismatches={mismatches} max_depth_delta={max_delta:.9g}')
    print(f'COVERAGE: {len(pairs)} synthetic pairs per binary; all guest calls '
          f'returned. {"Yaw/pitch/roll" if args.full_rotation else "Yaw-only"} '
          'rotations; not an image-wide absence claim or '
          'proof of cross-platform bit-identical simulation.')
    return bool(failures)


if __name__ == '__main__':
    raise SystemExit(main())
