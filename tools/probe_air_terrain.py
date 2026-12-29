#!/usr/bin/env python3
"""How high the ground is ahead of an aircraft, by the program itself (Moho 0x10217370), on
heights made here. It writes no code of the program.
"""
import hashlib
import json
import random
import struct
from pathlib import Path
from probe_air_control import AirOracle


def fixtures():
    oracle=AirOracle('moho')
    oracle.uc.mem_map(0x21000000,0x100000)
    heightfield, terrain, raw, tiers = 0x21000000,0x21001000,0x21010000,0x21020000
    point,out=0x21003000,0x21003020
    # The whole map.
    oracle.words(0x105ced10,[oracle.code+0xb00])
    oracle.uc.mem_write(oracle.code+0xb00,bytes.fromhex('c20400'))
    oracle.uc.mem_write(oracle.code+0xb10,b'\xd9\x1d'+struct.pack('<I',out)+b'\xc3')
    rng=random.Random(748)
    maps=[]
    for width,height in ((8,8),(16,8),(8,16),(32,32)):
        values=[rng.randrange(0,8192) for _ in range((width+1)*(height+1))]
        oracle.uc.mem_write(raw,struct.pack('<'+'H'*len(values),*values))
        levels=(max(width,height)-1).bit_length()
        oracle.words(heightfield,[raw,width+1,height+1,0,tiers,tiers+24*levels])
        buffer=0x21030000
        for level in range(1,levels+1):
            w,h=max(1,width>>level),max(1,height>>level)
            oracle.words(tiers+(level-1)*24,[buffer,w,h,0,0,0])
            buffer+=w*h*4
        oracle.call(0x100732b0,[0,0,width,height],ECX=heightfield)
        oracle.words(terrain,[heightfield])
        rows=[]
        for radius in (.5,1,2,3,4,7,8,16,40):
            for x,z in ((0,0),(.5,1.5),(3.5,7.5),(width-.5,height-.5),(-2,-3),(width+4,height+5)):
                oracle.floats(point,[x,0,z])
                oracle.call(0x10217370,EDX=point,ESI=terrain,EBX=1,
                    XMM0=struct.unpack('<I',struct.pack('<f',radius))[0])
                oracle.call(oracle.code+0xb10)
                rows.append(dict(x=x,z=z,radius=radius,height=oracle.read(out,1)[0]))
        maps.append(dict(width=width,height=height,raw=values,rows=rows))
    return dict(seed=748,sha256=hashlib.sha256(Path(oracle.image.path).read_bytes()).hexdigest(),
        coverage='COVERAGE: 4 synthetic heightfields, 216 native lookahead queries; '
        'native maximum-tier construction executed for each map. Not a whole-image absence claim.',maps=maps)


if __name__=='__main__':
    print(json.dumps(fixtures(),indent=2))
