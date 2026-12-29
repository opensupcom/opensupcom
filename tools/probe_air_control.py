#!/usr/bin/env python3
"""How an aircraft is steered, by the original programs themselves, on cases made here. What it
asks its unit is given; the sums are the program's own. No bytes of the game are written.
Load .opensupcom.env first.
"""
import argparse
import hashlib
import json
import math
import random
import struct
from pathlib import Path

from pe_probe import Image
from probe_surface_contact import Oracle
from unicorn import UC_HOOK_CODE
from unicorn.x86_const import (
    UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EDI,
    UC_X86_REG_ESI, UC_X86_REG_EIP,
    UC_X86_REG_ESP, UC_X86_REG_FPCW, UC_X86_REG_XMM0,
)


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def rotate(q, v):
    w, x, y, z = q
    u = (x, y, z)
    dot = sum(a*b for a, b in zip(u, v))
    cross = (y*v[2]-z*v[1], z*v[0]-x*v[2], x*v[1]-y*v[0])
    return [(w*w-x*x-y*y-z*z)*v[k]+2*u[k]*dot+2*w*cross[k]
            for k in range(3)]


class AirOracle:
    # Addresses within the emulated program, none of this one.
    motion, unit, bp = 0x20000000, 0x20002000, 0x20004000
    body, sim, gravity = 0x20006000, 0x20008000, 0x20009000
    vtable, code, data = 0x2000a000, 0x2000b000, 0x2000c000
    stack, stop = 0x2001e000, 0x2001f000

    def __init__(self, profile='moho'):
        if profile not in ('moho', 'faf'):
            raise ValueError('supported profiles: moho, faf')
        self.profile = profile
        self.faf = profile == 'faf'
        self.image = Image(profile)
        self.uc = Oracle(profile).uc
        self.uc.reg_write(UC_X86_REG_FPCW, 0x27f)
        self.callbacks = {}
        self.trace = []
        self.uc.hook_add(UC_HOOK_CODE, self._trace)
        self.uc.mem_map(0, 4096)  # synthetic SEH head; no host OS/exception path
        # The library's function for a root. Only that is replaced, not the sums for flying.
        for address in ((0x452fc0, 0x40eaf0) if self.faf else (0x10052660, 0x1000ced0)):
            self.uc.mem_write(address, bytes.fromhex('d9442404 d9fa c3'))
        # The library's acos: its argument is on the stack of the floating-point unit, and so is
        # the result.
        self.acos_stub = self.code+0x2000
        acos_entry = 0xa8dcd0 if self.faf else 0x10547f90
        self.uc.mem_write(acos_entry, b'\xe9'+struct.pack('<i', self.acos_stub-acos_entry-5))
        self.uc.mem_write(self.acos_stub, b'\xd9\x1d'+struct.pack('<I', self.data+0x300)
                          +b'\xd9\x05'+struct.pack('<I', self.data+0x304)+b'\xc3')
        # The program's own function that fills this constant.
        self.call(0xbd7390 if self.faf else 0x105abe70)
        # Infinity, which the program takes from a library.
        self.floats(0x10b6150 if self.faf else 0x109caa60, [float('inf')])

    def _trace(self, uc, address, size, _):
        if address == 0x67b050 and self.faf:
            # FAF asks for another category here.
            sp=uc.reg_read(UC_X86_REG_ESP)
            caller=struct.unpack('<I',uc.mem_read(sp,4))[0]
            uc.reg_write(UC_X86_REG_EAX,int(
                (caller==0x6bfa2c and self.transportation) or
                (caller==0x6bca64 and self.target_chaser)))
        if getattr(self, 'capture_detach', False) and address == (0x6b85e0 if self.faf else 0x10296f80):
            sp=uc.reg_read(UC_X86_REG_ESP)
            pointer=struct.unpack('<I',uc.mem_read(sp+4,4))[0]
            self.detach_target=self.read(pointer,3)
            # Looks at what is handed over, and changes nothing.
            uc.reg_write(UC_X86_REG_EIP,self.stop)
            return
        if address == (0x62d620 if self.faf else 0x10217370):
            # Two different heights, because it asks for two distances.
            self.floats(self.data+0x504,self.lookahead_samples[:1])
            if len(self.lookahead_samples)>1: self.lookahead_samples.pop(0)
        if address == 0x1025f200 and getattr(self, 'contact_points', None) is not None:
            sp = uc.reg_read(UC_X86_REG_ESP)
            out = struct.unpack('<I', uc.mem_read(sp+4, 4))[0]
            # A list with room for eight, made by the caller.
            begin = struct.unpack('<I', uc.mem_read(out, 4))[0]
            self.floats(begin, [v for p in self.contact_points for v in p])
            self.words(out+4, [begin+16*len(self.contact_points)])
        if address == (0x6be6b0 if self.faf else 0x1029cf60):
            sp = uc.reg_read(UC_X86_REG_ESP)
            pointers = struct.unpack('<8I', uc.mem_read(sp, 32))
            indices = ((3, 'delta'), (4, 'desired'), (5, 'forward')) if self.faf else (
                (2, 'delta'), (3, 'desired'), (4, 'forward'), (5, 'final_forward'))
            self.control_inputs = {name: self.read(pointers[k], 3) for k, name in indices}
            if self.faf:
                self.control_inputs['final_forward'] = self.read(uc.reg_read(UC_X86_REG_EAX), 3)
        if address == self.acos_stub+6:
            self.floats(self.data+0x304, [math.acos(self.read(self.data+0x300, 1)[0])])
        self.trace.append(address)
        if len(self.trace) > 64:
            del self.trace[:32]

    def floats(self, address, values):
        self.uc.mem_write(address, struct.pack('<'+'f'*len(values), *values))

    def detach_destination(self, position, parent_q):
        self.control({},prepare_only=True)
        self.floats(self.data+0x400,position)
        self.floats(self.data+0x600+0x9c,parent_q)
        self.thunk(0x14,b'\xb8'+struct.pack('<I',self.data+0x400)+b'\xc3')
        self.capture_detach=True
        self.detach_target=None
        try:
            if self.faf:
                self.call(0x6b9570,ECX=self.motion,EAX=self.data+0x600,EBX=1)
            else:
                self.call(0x10297f40,[self.data+0x600,1],ECX=self.motion)
            assert self.detach_target is not None
            return self.detach_target
        finally:
            self.capture_detach=False

    def words(self, address, values):
        self.uc.mem_write(address, struct.pack('<'+'I'*len(values), *values))

    def read(self, address, count):
        return list(struct.unpack('<'+'f'*count, self.uc.mem_read(address, count*4)))

    def thunk(self, slot, payload):
        address = self.code + slot*8
        self.uc.mem_write(address, payload)
        self.words(self.vtable+slot, [address])

    def call(self, entry, args=(), **registers):
        self.words(self.stack, [self.stop, *args])
        self.uc.reg_write(UC_X86_REG_ESP, self.stack)
        for name, value in registers.items():
            self.uc.reg_write(globals()['UC_X86_REG_'+name], value)
        self.trace.clear()
        # Code that is already translated has to be translated again after it was changed.
        self.uc.ctl_flush_tb()
        try:
            self.uc.emu_start(entry, self.stop, count=100000)
        except Exception as exc:
            raise RuntimeError(f'{self.profile} entry={entry:#x} '
                               f'trace={[hex(x) for x in self.trace]}') from exc
        if self.uc.reg_read(UC_X86_REG_EIP) != self.stop:
            raise RuntimeError('native call did not return; no oracle result')

    def control(self, state, prepare_only=False):
        self.transportation=state.get('transportation',False)
        self.target_chaser=state.get('target_chaser',False)
        if self.faf:
            self.uc.mem_write(0x67b050,b'\xc3')  # query result provided per caller
        self.uc.mem_write(self.motion, bytes(0xa000))
        self.uc.mem_write(self.data, bytes(0x1000))
        self.words(self.motion, [self.unit])
        self.words(self.unit, [self.vtable])
        self.words(self.unit+0x150, [self.sim])
        self.words(self.sim+(0xa38 if self.faf else 0xa48), [self.gravity])
        self.floats(self.gravity, [0, -4.9, 0])
        self.thunk(0x1c, b'\xb8'+struct.pack('<I', self.bp)+b'\xc3')
        self.thunk(0x24, b'\xd9\xe8\xc3')  # unladen load multiplier = 1
        self.thunk(0x3c, b'\x31\xc0\xc2\x04\x00')  # no task flags
        if state.get('moving_down',False):
            self.thunk(0x3c,bytes.fromhex('31c0 837c24040a 0f94c0 c20400'))
        self.thunk(0x40, b'\xb8'+struct.pack('<I', self.data+0x200)+b'\xc3')
        self.thunk(0x18, b'\xb8'+struct.pack('<I', self.body+0x2c)+b'\xc3')
        q = state.get('q', [1, 0, 0, 0])  # native w,x,y,z
        v = state.get('v', [0, 0, 0])
        momentum = state.get('momentum', [0, 0, 0])
        delta = state.get('delta', [0, 0, 20])
        mass = state.get('mass', 2)
        inertia = state.get('inertia', [1, 2, 3])
        self.words(self.body, [self.gravity])
        self.floats(self.body+4, [mass, *[1/(mass*i) for i in inertia]])
        self.floats(self.body+0x2c, [*q, *v, *momentum])
        self.floats(self.motion+0xb4, state.get('previous_v', v))
        self.floats(self.motion+0x50, [state.get('altitude', 20)])
        self.floats(self.unit+(0x594 if self.faf else 0x584), [state.get('max_speed', 12)])
        self.floats(self.bp+0x278+0x64, [state.get('elevation', 20)])
        self.floats(self.data+0x230, [state.get('elevation', 20)])
        air = self.bp+0x368
        self.uc.mem_write(air+1, bytes([state.get('winged', False)]))
        self.uc.mem_write(air+0x2c, bytes([state.get('bank_forward', False)]))
        self.floats(air+0x18, [state.get('start_turn', 3)])
        self.floats(air+0x10, [state.get('turn_speed', 1)])
        self.floats(air+0x24, [state.get('lift_factor', 5), state.get('bank', .5)])
        self.floats(air+0x40, state.get('gains', [1, 4, 2, 3, 3, 3, 3, 3]))
        # Without a goal an aircraft that does not circle goes the ordinary way.
        forward = state.get('forward', rotate(q, [0, 0, 1]))
        horizontal = math.hypot(delta[0], delta[2])
        desired = state.get('desired', [delta[0]/horizontal, 0, delta[2]/horizontal]
                            if horizontal else forward)
        final = state.get('final_forward', desired)
        self.floats(self.data, delta)
        self.floats(self.data+0x20, desired)
        self.floats(self.data+0x40, forward)
        self.floats(self.data+0x60, final)
        self.words(self.data+0xa0, [0, 0, 0, 0])  # invalid CTarget, not a velocity
        if prepare_only:
            return
        if self.faf:
            self.call(0x6be6b0, [self.motion, self.body, self.data, self.data+0x20,
                      self.data+0x40, self.data+0x80, self.data+0xa0], EAX=self.data+0x60)
        else:
            self.call(0x1029cf60, [self.body, self.data, self.data+0x20,
                              self.data+0x40, self.data+0x60,
                              self.data+0x80, self.data+0xa0], ECX=self.motion)
        force = self.read(self.data+0x80, 6)
        # The program's own function for the body.
        self.call(0x6978d0 if self.faf else 0x102793b0, EDI=self.body, EAX=self.data+0x8c,
                  XMM0=struct.unpack('<I', struct.pack('<f', .1))[0])
        return {'force_torque': force, 'q': self.read(self.body+0x2c, 4),
                'momentum': self.read(self.body+0x48, 3)}

    def move(self, state):
        """The whole of CalcMoveAir in a world made here: height, facing and blueprint are
        given, and there is nothing to hit, to carry or to aim at. With contact_points it
        touches the ground at these places, and the program's own code handles that.
        """
        self.transportation=state.get('transportation',False)
        self.control(state, prepare_only=True)
        pos = state.get('position', [100, 20, 100])
        q = state.get('q', [1, 0, 0, 0])
        target = state.get('target', [120, 20, 140])
        transform = self.data+0x400
        self.floats(transform, [*q, *pos])
        self.floats(self.body+0x14, state.get('centre', [0, 0, 0]))
        self.floats(self.motion+0x14, target)
        self.floats(self.motion+0x20, state.get('final_forward', [0, 0, 1]))
        self.floats(self.motion+0x54, [state.get('filtered_ground', 0)])
        self.floats(self.motion+0x64, [float('inf')])
        self.words(self.motion+0x74, [1 if state.get('landing',False) else 0x10, 2])
        self.words(self.motion+0x88, [state.get('mode',0)])
        self.uc.mem_write(self.motion+0x8c, bytes([state.get('speed_through', False)]))
        self.words(self.unit+0x120, [0x10])
        self.floats(self.bp+0x370, [state.get('max_speed', 12)])
        self.floats(self.data+0x234, [1])  # lookahead-speed scale input
        self.words(self.sim+(0x8cc if self.faf else 0x8dc), [self.data+0x600])
        self.words(self.unit+0x154, [self.data+0x700])
        self.words(self.data+0x700, [self.vtable])
        self.thunk(0xb8, b'\x31\xc0\xc3')
        self.thunk(0x28, b'\x31\xc0\xc3')  # not dead
        self.thunk(0x14, b'\xb8'+struct.pack('<I', transform+16)+b'\xc3')
        self.words(self.unit+8, [self.data+0x800])
        velocity_stub = self.code+0x800
        # GetVelocity: the body's.
        self.words(self.data+0x800+0x3c, [velocity_stub])
        self.uc.mem_write(velocity_stub, b'\x8b\x44\x24\x04'+
            b'\xf3\x0f\x7e\x05'+struct.pack('<I', self.body+0x3c)+
            b'\x66\x0f\xd6\x00'+b'\x8b\x15'+struct.pack('<I', self.body+0x44)+
            b'\x89\x50\x08\xc2\x04\x00')
        ret_body = b'\xb8'+struct.pack('<I', self.body)+b'\xc2\x04\x00'
        self.uc.mem_write(0x679290 if self.faf else 0x1025dc20,
                          ret_body[:-3]+b'\xc3' if self.faf else ret_body)
        # The heights that are given.
        self.floats(self.data+0x500, [state.get('ground', 0), state.get('lookahead_ground', 0)])
        self.uc.mem_write(0x44fb90 if self.faf else 0x1004c8b0, b'\xd9\x05'+struct.pack('<I', self.data+0x500)+b'\xc2\x08\x00')
        self.uc.mem_write(0x62d620 if self.faf else 0x10217370, b'\xd9\x05'+struct.pack('<I', self.data+0x504)+b'\xc3')
        # Settings of the console.
        self.uc.mem_write(0x747460 if self.faf else 0x10316770,
                          b'\xb8'+struct.pack('<I', self.data+0x900)+
                          (b'\xc3' if self.faf else b'\xc2\x04\x00'))
        self.words(self.data+0x900, [self.data+0x910])
        self.words(self.data+0x918, [self.code+0x900])
        self.uc.mem_write(self.code+0x900, b'\xb8'+struct.pack('<I', self.data+0x234)+b'\xc3')
        self.uc.mem_write(0x67f450 if self.faf else 0x10263560, b'\xc2\x0c\x00')
        self.uc.mem_write(0x67aff0 if self.faf else 0x1025f7a0,
                          b'\xc3' if self.faf else b'\xc2\x04\x00')
        if state.get('landing',False) and not self.faf:
            # Is it a transport? Given, too.
            self.words(0x105ce630,[self.code+0xa00])
            self.words(0x105ce614,[self.code+0xa10])
            self.uc.mem_write(self.code+0xa00,b'\xc2\x04\x00')
            self.uc.mem_write(self.code+0xa10,b'\xc3')
            self.uc.mem_write(0x1025f7f0,b'\xb8'+struct.pack('<I',state.get('transportation',False))+b'\xc2\x04\x00')
            self.uc.mem_write(0x1028add0,b'\xc3')  # clear synthetic task target
            self.uc.mem_write(0x101689e0,b'\xc2\x04\x00')  # remove task flag
        if state.get('landing',False) and self.faf:
            # In FAF this is part of the function, so the text has to look like a short one.
            self.uc.mem_write(0x405550,bytes.fromhex('c741180f000000 c20400'))
            self.uc.mem_write(0x67b050,b'\xc3')  # result supplied per caller above
            self.uc.mem_write(0x6ab760,b'\xc3')  # clear synthetic task target
        self.contact_points = state.get('contact_points')
        if not self.faf:
            if self.contact_points is None:
                self.uc.mem_write(0x1029ae30, b'\x31\xc0\xc3')
            else:
                if len(self.contact_points)>8:
                    raise ValueError('native inline contact fixture supports at most 8 points')
                self.uc.mem_write(0x1029ae30, self.image.at(0x1029ae30, 3))
                self.uc.mem_write(0x1025f200, b'\xc2\x04\x00')
                self.floats(self.bp+0xac, state.get('size', [4, 4, 4]))
                self.floats(self.bp+0x30c, [state.get('ground_collision_offset', 0)])
        # The facing for a goal that is near.
        self.uc.mem_write(0x6a8c20 if self.faf else 0x102882c0,
            (b'\x8b\xc3' if self.faf else b'\x8b\x44\x24\x04')+
            b'\xf3\x0f\x7e\x05'+struct.pack('<I', self.motion+0x20)+
            b'\x66\x0f\xd6\x00'+b'\x8b\x15'+struct.pack('<I', self.motion+0x28)+
            b'\x89\x50\x08'+(b'\xc3' if self.faf else b'\xc2\x04\x00'))
        self.control_inputs = None
        self.lookahead_samples=[state.get('lookahead_ground',0),
                                state.get('half_lookahead_ground',state.get('lookahead_ground',0))]
        if self.faf:
            self.call(0x6bee50, [self.motion, transform])
        else:
            self.call(0x1029d6d0, [transform, 0], ECX=self.motion)
        return {'q': self.read(transform, 4), 'position': self.read(transform+16, 3),
                'v': self.read(self.body+0x3c, 3),
                'momentum': self.read(self.body+0x48, 3),
                'filtered_ground': self.read(self.motion+0x54, 1)[0],
                'vertical_state': struct.unpack('<I',self.uc.mem_read(self.motion+0x80,4))[0],
                'control_inputs': self.control_inputs,
                'force_torque': self.read(self.motion+0xfc, 6)}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--winged', action='store_true')
    ap.add_argument('--move', action='store_true')
    ap.add_argument('--profile', choices=('moho','faf'), default='moho')
    ap.add_argument('--fixtures', action='store_true', help='emit seeded relation fixtures as JSON')
    ap.add_argument('--detach-fixtures', action='store_true')
    args = ap.parse_args()
    if args.detach_fixtures:
        rng=random.Random(748)
        inputs=[]
        for n in range(24):
            q=[rng.uniform(-1,1) for _ in range(4)] if n else [1,0,0,0]
            length=math.sqrt(sum(x*x for x in q))
            inputs.append(([rng.uniform(-100,100) for _ in range(3)], [x/length for x in q]))
        result={}
        for profile in ('moho','faf'):
            oracle=AirOracle(profile)
            result[profile]={'sha256':hashlib.sha256(Path(oracle.image.path).read_bytes()).hexdigest(),
                'rows':[{'position':p,'parent_q':q,'target':oracle.detach_destination(p,q)} for p,q in inputs],
                'coverage':'COVERAGE: 24 native detachment destination paths reached SetTarget; lifecycle after that call is not certified.'}
        print(json.dumps(result,indent=2))
        return
    if args.fixtures:
        print_relation_fixtures(relation_fixtures())
        return
    oracle = AirOracle(args.profile)
    print('IMAGE '+args.profile+' SHA256='+hashlib.sha256(Path(oracle.image.path).read_bytes()).hexdigest())
    result = (oracle.move if args.move else oracle.control)({'winged': args.winged})
    print(json.dumps(result))
    print('COVERAGE: '+('1 complete CalcMoveAir invocation' if args.move else
          '1 ComputeAirControl and 1 angular-body invocation')+
          ' returned; synthetic unladen free-flight state, pattern 0. World '
          'queries are fixture inputs; no touchdown, task, combat or absence claim.')


def print_relation_fixtures(fixture):
    """One line for each, so that a change can be read."""
    print('{"seed": '+str(fixture['seed'])+',')
    print(' "states_per_profile": '+str(fixture['states_per_profile'])+',')
    print(' "profiles": {')
    profiles=list(fixture['profiles'].items())
    for n,(name,population) in enumerate(profiles):
        print('  '+json.dumps(name)+': {')
        for key in ('sha256','coverage'):
            print('   '+json.dumps(key)+': '+json.dumps(population[key])+',')
        print('   "rows": [')
        for index,row in enumerate(population['rows']):
            print('    '+json.dumps(row)+(',' if index+1<len(population['rows']) else ''))
        print('   ]\n  }'+(',' if n+1<len(profiles) else ''))
    print(' }\n}')


def relation_states():
    """Cases made here: free flight, and touching the ground. They are no list of the game's
    aircraft.
    """
    rng = random.Random(748)
    states = []
    for winged in (False, True):
        for override in ({}, {'position': [100,1,100]},
                {'target':[101,20,101], 'v':[2,0,2]},
                {'target':[101,20,101], 'speed_through':True},
                {'lookahead_ground':100}, {'filtered_ground':30},
                {'target':[100,20,100]}):
            states.append(dict(override, winged=winged))
        for _ in range(100):
            yaw, pitch, roll = rng.uniform(-math.pi,math.pi), rng.uniform(-.5,.5), rng.uniform(-.5,.5)
            cy,sy = math.cos(yaw/2),math.sin(yaw/2)
            cp,sp = math.cos(pitch/2),math.sin(pitch/2)
            cr,sr = math.cos(roll/2),math.sin(roll/2)
            states.append(dict(winged=winged,
                q=[cy*cp*cr+sy*sp*sr,cy*sp*cr+sy*cp*sr,sy*cp*cr-cy*sp*sr,cy*cp*sr-sy*sp*cr],
                position=[100,rng.uniform(1,40),100],target=[rng.uniform(50,150),20,rng.uniform(50,150)],
                v=[rng.uniform(-10,10) for _ in range(3)],
                previous_v=[rng.uniform(-10,10) for _ in range(3)],
                momentum=[rng.uniform(-2,2) for _ in range(3)],
                mass=rng.uniform(1,10),inertia=[rng.uniform(.5,4) for _ in range(3)],
                centre=[.2,2,.1], bank_forward=rng.choice([True,False]),
                gains=[rng.uniform(.5,4) for _ in range(8)],
                filtered_ground=rng.uniform(0,10),lookahead_ground=rng.uniform(0,10)))
    for n in range(120):
        angle=rng.uniform(-.8,.8)
        states.append(dict(position=[100,rng.uniform(-2,3),100],
            v=[rng.uniform(-4,4) for _ in range(3)],
            momentum=[rng.uniform(-2,2) for _ in range(3)],winged=n%2==0,
            q=[math.cos(angle/2),math.sin(angle/2),0,0],centre=[.2,1,.1],
            ground_collision_offset=rng.choice([0,.1,-.2]),
            contact_points=[[-1,0,-1,0],[1,0,-1,0],[-1,0,1,0],[1,0,1,0]]
                if n%3 else [[0,1,0,1]]))
    for n in range(30):
        states.append(dict(winged=n%2==0,lookahead_ground=rng.uniform(35,80),
            half_lookahead_ground=rng.uniform(0,50),v=[3,-1,4],
            target=[140,20,100],filtered_ground=rng.uniform(0,30)))
    for winged, mode in ((False,0),(True,0),(False,2),(True,2)):
        for y in (.09,1,20):
            for x in (0,1,10):
                for moving_down in (False,True):
                    states.append(dict(winged=winged,mode=mode,landing=True,moving_down=moving_down,
                        position=[100,y,100],target=[100+x,0,100],v=[.5,-.2,.1]))
    states.extend([dict(s,transportation=True) for s in states if s.get('landing')])
    states.extend([dict(states[n],target_chaser=True) for n in (2,7,109,114)])
    return states


def relation_fixtures():
    states=relation_states()
    result={'seed':748, 'states_per_profile':len(states), 'profiles':{}}
    for profile in ('moho','faf'):
        oracle=AirOracle(profile)
        rows=[]
        for state in states:
            output=oracle.move(state)
            # The force has been changed by then, so it is no result.
            output={k:output[k] for k in ('q','position','v','momentum','filtered_ground')}
            rows.append({'input':state,'native':output})
        result['profiles'][profile]={'sha256':hashlib.sha256(Path(oracle.image.path).read_bytes()).hexdigest(),
            'coverage':f'COVERAGE: {len(rows)} complete native CalcMoveAir calls returned; '
                'synthetic unladen pattern-0 world, 214 free-flight, 120 contact, '
                '30 distinct full/half terrain, 144 landing fixtures (72 with TRANSPORTATION), '
                '4 TARGETCHASER category probes. '
                'Landing placement/task ownership is supplied, not certified. '
                'No combat or absence claim.', 'rows':rows}
    return result


if __name__ == '__main__':
    main()
