"""Run four ordinary Hot Pursuit racers and three patrols over UDP loopback."""
import ctypes as ct
import shutil
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_lan import MENU, SETUP_HOOK, CAR, TICK, CLEANUP, HUMANS, RECORD, SETUP
from check_lan_traffic import Peer, RAM, ONE, SECTIONS, PLAYERS, MOTION

PATROLS = ((24, 8), (25, 8), (27, 16))
ROAD, CLOCK = 0x1e0000, 0x11f368
BELT, VISUAL = 0x10e1a8, 0x13da88
HUD = 0x13f140
ROADBLOCK, END_HOOK, BARRIER_HOOK = 0x13d864, 10, 11
COUNTERS = ((1, 0, 0), (1, 1, 0), (0, 2, 0), (0, 3, 1))
TARGETS = ((None, None, None), (1, 2, 3), (2, None, 0), (1, 1, 1))


class Racer(Peer):
    def __init__(self, library):
        super().__init__(library)
        self.pursuit = self.lib.nfs4_lan_remote_pursuit
        self.pursuit.argtypes = ()
        self.pursuit.restype = ct.c_uint
        self.ended = self.lib.nfs4_lan_pursuit_ended
        self.ended.argtypes = ()
        self.ended.restype = ct.c_uint
        self.blockade = self.lib.nfs4_lan_prepare_blockade
        self.blockade.argtypes = (ct.c_void_p, ct.POINTER(ct.c_uint))
        self.blockade.restype = ct.c_uint

    def offer(self, index):
        self.index = index
        self.start(2 if index else 1, b'127.0.0.1' if index else None)
        assert self.state() == (2 if index else 1)
        assert not self.pursuit()
        self.select(3 if index else 6, PLAYERS[index])
        self.put(SETUP+0x3c4, 1)
        if index:
            return
        self.put(SETUP, 1)
        self.put(SETUP+4, 2)
        self.put(SETUP+0x14, 1)
        self.put(SETUP+0x3c4, 1+len(PATROLS))
        for i, (model, kind) in enumerate(PATROLS, 1):
            rec = RECORD+0xb4*i
            self.put(rec, model)
            self.put(rec+4, kind)

    def load(self):
        assert self.state() == 5
        assert self.get(SETUP) == self.get(SETUP+0x14) == 1
        assert self.get(SETUP+0x1ac) == 0 and self.get(SETUP+0x3c4) == 7
        self.put(0x13dabc, SECTIONS)
        self.put(0x13dab4, RAM+ROAD)
        self.put(0x13daf4, 4)
        self.put(0x13dae8, 7)
        self.put(0x13daec, 4)
        self.put(0x13db00, 3)
        self.put(CLOCK, 1500+300*self.index)
        for section in range(SECTIONS):
            self.ram[ROAD+32*section+0x1c] = section % 53
        # Every process has a different address space and a different first
        # racer. Index our arrays by network seat, never by the local number.
        self.cars, self.ai = [None]*7, [None]*7
        self.traffic = []  # patrols must not request civilian palette changes
        order = [self.index]+[i for i in range(7) if i != self.index]
        for i, seat in enumerate(order):
            car = self.cars[seat] = 0x190000+self.index*0x10000+i*0x1000
            ai = self.ai[seat] = 0x170000+self.index*0x2000+i*0x100
            rec = RECORD+i*0xb4
            self.put(car+0x288, RAM+rec)
            self.put(0x110ca0+4*i, RAM+car)
            self.put(0x10d994+4*i, RAM+ai)
            self.put(ai, RAM+car)
            self.put(car+0x254, i)
            if seat < 4:
                assert self.get(rec) == PLAYERS[seat]
                self.put(HUMANS+4*i, RAM+car)
                self.put(0x110cc4+4*i, RAM+car)
                self.put(car+0x258, i)
                self.put(car+0x260, 0x105)
                self.put(ai+0x14, 0x80055898)
                self.put(ai+0x68, -640)
                for off in range(0x1c, 0x4c, 4):
                    self.put(ai+off, -1)
            else:
                model, kind = PATROLS[i-4]
                assert (self.get(rec), self.get(rec+4)) == (model, kind)
                self.put(0x110d78+4*(i-4), RAM+car)
                self.put(car+0x258, -1)
                self.put(car+0x260, 0x62 if kind == 16 else 0x22)
                self.put(ai+0x14, 0x80055924)
                self.put(ai+0x18, int(kind == 16))
                self.put(ai+0x1c, i-4)
            for axis in range(3):
                self.put(car+0xf0+16*axis, ONE)
            self.call(CAR, RAM+car)
            self.call(7)  # AfterCar

    def pair(self, a, b, hit=0):
        return self.lib.nfs4_lan_pair(self.ram, RAM+self.cars[a], RAM+self.cars[b], hit)


def patrols(host, phase):
    for i, car in enumerate(host.cars[4:]):
        ai = host.ai[4+i]
        active = not (phase == 2 and i == 1)
        section = 50+27*i+phase*170 if active else 0
        target = TARGETS[phase][i]
        host.put(ai+8, 4 if target is not None else 0)
        host.put(ai+0x20, i+1 if active else 0)
        host.put(ai+0x58, RAM+host.ai[target] if target is not None else 0)
        host.put(ai+0x60, (2, 0, 1)[i] if phase == 3 else 0)
        host.ram[car+0x91] = int(active)
        flags = (2 | (8 << (i % 2))) if phase else 0
        host.put(car+0x570, flags if active else 4)
        host.put(car+0x260, (host.get(car+0x260) & ~0xc00) | (((i+phase) % 4) << 10))
        host.put(car+4, section | section << 16)
        host.put(car+8, section)
        for k, x in enumerate((section, 3+i, -70*i-phase)):
            host.put(car+0xa0+4*k, x*ONE)
        direction = -1 if i == 1 else 1
        for offset, value in zip(MOTION, (direction, 1, ONE+i, 21*ONE, 14*ONE, phase*ONE, i*ONE)):
            host.put(car+offset, value)


def check_patrols(host, p):
    chasers = [[] for _ in range(4)]
    for i in range(4, 7):
        src, dst = host.cars[i], p.cars[i]
        label = (p.index, i)
        assert p.remote(RAM+dst) == 1, label
        assert p.ram[dst+0x91] == host.ram[src+0x91], label
        assert p.get(dst+0x570) & 0x1e == host.get(src+0x570) & 0x1e, label
        assert p.get(dst+0x260) == host.get(src+0x260), label
        target = host.get(host.ai[i]+0x58)
        local = RAM+p.ai[host.ai.index(target-RAM)] if target else 0
        assert p.get(p.ai[i]+0x58) == local, (label, hex(p.get(p.ai[i]+0x58)), hex(local))
        if target:
            chasers[host.ai.index(target-RAM)].append(i)
        if not host.ram[src+0x91]:
            continue
        for off in (8, 0x20, 0x60):
            assert p.get(p.ai[i]+off) == host.get(host.ai[i]+off), (label, hex(off))
        assert p.get(dst+8) & 65535 == host.get(src+8) & 65535, label
        for off in (0xa0, 0xa4, 0xa8, 0xf0, 0x100, 0x110, *MOTION):
            assert p.get(dst+off) == host.get(src+off), (label, hex(off), p.get(dst+off), host.get(src+off))
    for seat, members in enumerate(chasers):
        ai = p.ai[seat]
        assert p.get(ai+0x70) == sum(i != 6 for i in members)
        assert p.get(ai+0x74) == int(6 in members)
        for rank, i in enumerate(sorted(members, key=lambda i: host.get(host.ai[i]+0x60))):
            assert p.get(ai+0x1c+8*rank) == i-4 and p.get(ai+0x20+8*rank) == i
            assert p.get(ai+0x4c+4*(i-4)) == rank
        for rank in range(len(members), 6):
            assert p.get(ai+0x1c+8*rank) == p.get(ai+0x20+8*rank) == 0xffffffff


def stops(host, phase):
    # Simultaneous warning, ticket and arrest. Only the last driver's
    # first arrest reaches the terminal state after the countdown.
    for seat, car in enumerate(host.cars[:4]):
        kind = seat if phase == 1 else 0
        arrested = seat == 3 and phase >= 2
        host.put(car+0x274, 183 if phase == 1 and seat == 2 else 0)
        host.put(car+0x278, int(bool(kind) or arrested))
        host.put(car+0x390, 3 if arrested else 0)
        host.put(host.ai[seat]+0x18, kind)
        host.put(host.ai[seat]+0x64, 90+seat if kind else 0)
        host.put(host.ai[seat]+0x68, 930+seat if kind else -640)
        host.put(host.ai[seat]+0x78, 4+seat if kind else 0)
        for i, value in enumerate(COUNTERS[seat]):
            host.put(car+0x3a0+4*i, value if phase else 0)


def check_stops(host, p, phase):
    for i, (src, dst) in enumerate(zip(host.cars[:4], p.cars)):
        assert not p.remote(RAM+dst)
        expected = COUNTERS[i] if phase else (0, 0, 0)
        assert tuple(host.get(src+0x3a0+4*k) for k in range(3)) == expected, ('host', i, phase)
        assert tuple(p.get(dst+0x3c0+4*k) for k in range(3)) == expected, ('stats', p.index, i, phase)
        for off in (0x274, 0x278, 0x390, 0x3a0, 0x3a4, 0x3a8):
            assert p.get(dst+off) == host.get(src+off), (phase, p.index, i, hex(off), p.get(dst+off), host.get(src+off))
        for off in (0x18, 0x64, 0x68, 0x78):
            assert p.get(p.ai[i]+off) == host.get(host.ai[i]+off), (phase, p.index, i, hex(off))
        assert (p.get(p.ai[i]+0x7c), p.get(p.ai[i]+0x80)) == expected[:2]
    assert p.get(HUD) == int(phase == 1), (p.index, phase, p.get(HUD))
    if phase == 1:
        assert p.get(HUD+8) == p.index-1, (p.index, p.get(HUD+8))
    if phase >= 2:
        assert p.get(p.cars[3]+0x390) == p.get(p.cars[3]+0x3cc) == 3


def check_spikes(host, p):
    assert p.get(BELT) == p.get(VISUAL) == host.get(BELT)
    if not host.get(BELT):
        return
    section = host.get(BELT+4)
    assert p.get(BELT+4) == p.get(VISUAL+4) == section
    assert p.get(BELT+8) == p.get(VISUAL+12) == host.get(BELT+8)
    assert p.get(BELT+12) == host.get(BELT+12)
    assert p.get(CLOCK)-p.get(BELT+16) == host.get(CLOCK)-host.get(BELT+16)
    assert p.get(VISUAL+8) == section % 53
    assert p.get(VISUAL+0x18) == 9*ONE


def check_roadblocks(drivers, tick):
    host = drivers[0]
    src = host.ai[4]+0x20
    host.put(src+8, 6)
    host.put(src+0x14, 591)
    host.put(src+0x18, -1)
    host.call(BARRIER_HOOK, RAM+src)
    for step, status in enumerate((1, 1, 2, 0, 0), 1):
        host.put(ROADBLOCK, status)
        host.call(TICK, tick+step)
        for p in drivers[1:]:
            p.call(TICK, tick+step)
            p.present()
            assert p.get(ROADBLOCK) == status
            args = (ct.c_uint*3)()
            if step == 1:  # Wait for the local object pools.
                assert not p.blockade(p.ram, args)
                for j in range(3):
                    p.put(0x13e5a4+4*j, RAM+0x140000+0x1000*j)
            changed = p.blockade(p.ram, args)
            assert changed == (step in (1, 4))
            if changed:
                assert list(args) == ([6, 591, 0xffffffff] if step == 1 else [0]*3)
            assert not p.blockade(p.ram, args)
    # A final arrest can switch to the replay without another drive tick.
    host.put(host.cars[2]+0x390, 3)
    host.put(host.cars[2]+0x3a8, 1)
    host.call(END_HOOK, 2)
    for p in drivers[1:]:
        p.call(TICK, tick+6)
        assert p.ended() and p.get(p.cars[2]+0x390) == 3
        assert p.get(p.cars[2]+0x3a8) == 1


def run(drivers):
    host = drivers[0]
    for i, p in enumerate(drivers):
        p.offer(i)
        if i:
            for _ in range(450):
                for q in drivers[:i+1]:
                    q.call(MENU)
                if p.state() == host.state() == 3:
                    break
                time.sleep(.005)
            assert p.state() == host.state() == 3
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda p: p.call(SETUP_HOOK), drivers))
        for p in drivers:
            p.load()
        patrols(host, 0)
        list(pool.map(lambda p: p.call(TICK), drivers))

    tick = 0
    for phase in range(4):
        patrols(host, phase)
        stops(host, phase)
        host.put(BELT, int(phase in (1, 2)))
        host.put(BELT+4, 109+phase*167)
        host.put(BELT+8, -4*ONE)
        host.put(BELT+12, 5*ONE)
        host.put(BELT+16, host.get(CLOCK)-45)
        for p in drivers[1:]:
            # Stale local data must neither win on the owner nor make a
            # round trip to the host, including the owner's own penalty.
            p.put(p.cars[p.index]+0x3a4, 17)
            p.put(p.cars[p.index]+0x278, 1-int(phase == 1))
            p.put(p.ai[p.index]+0x64, 123)
            if phase == 3:
                p.put(p.cars[3]+0x390, 1)  # a local result pass reset the arrest
                p.put(p.cars[3]+0x3cc, 1)
            p.put(BELT, 1-host.get(BELT))
        for frame in range(18):
            tick += 1
            for p in drivers:
                p.call(TICK, tick)
                assert p.state() == 6
                p.present()
            time.sleep(.001)
        assert not host.pursuit() and all(not host.remote(RAM+car) for car in host.cars)
        for p in drivers[1:]:
            assert p.pursuit() == 1
            check_stops(host, p, phase)
            check_spikes(host, p)
            check_patrols(host, p)
            for i, car in enumerate(p.cars[4:], 4):
                p.ram[car+0x91] ^= 1
                p.put(car+0x570, p.get(car+0x570) ^ 0x1e)
                p.put(car+0x260, p.get(car+0x260) ^ 0xc00)
                p.put(car+0xa0, 1234)
                p.put(car+8, 1050)
                p.put(p.ai[i]+0x58, RAM+p.ai[0])
            p.present()
            check_patrols(host, p)
        if phase == 0:
            guest = drivers[2]
            assert not host.pair(2, 5) and guest.pair(2, 5) and guest.pair(5, 2)
            assert not host.pair(2, 5, 1)
            host.put(host.cars[2]+0xac, 20202)
            host.put(host.cars[2]+0x190, 3000)
            host.put(host.cars[5]+0x190, 4000)
            tick += 1
            for p in drivers:
                p.call(TICK, tick)
            assert guest.get(guest.cars[2]+0xac) == 20202
            for a, b, strength in ((2, 5, 3000), (5, 2, 4000)):
                assert guest.get(guest.cars[a]+0x194) == RAM+guest.cars[b]
                assert guest.get(guest.cars[a]+0x190) == strength
    check_roadblocks(drivers, tick)
    for p in drivers:
        p.call(CLEANUP)
        assert not p.pursuit() and all(not p.remote(RAM+car) for car in p.cars)
    print('PASS Hot Pursuit, four racers, three patrols, targets, sirens, '
          'render correction, contacts, spike belts, roadblocks, penalties, HUD and final arrest')


if __name__ == '__main__':
    source = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        group = [Racer(source)]
        try:
            for i in range(1, 4):
                copy = Path(tmp)/f'{i}{source.suffix}'
                shutil.copyfile(source, copy)
                group.append(Racer(copy))
            run(group)
        finally:
            for p in group:
                p.call(CLEANUP)
                p.start(0)
                if sys.platform == 'win32' and p != group[0]:
                    import _ctypes
                    _ctypes.FreeLibrary(p.lib._handle)
