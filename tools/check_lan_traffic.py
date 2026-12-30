"""Check the shared LAN library's traffic replication over UDP loopback."""
import ctypes as ct
import shutil
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_lan import Driver, MENU, SETUP_HOOK, CAR, TICK, CLEANUP, HUMANS, RECORD, SETUP

RAM, ONE, SECTIONS = 0x80000000, 65536, 1086
MODELS = (29, 33, 39, 29, 42, 45)  # duplicate models must still have separate lives
PLAYERS = (5, 4, 8, 19)
MOTION = (0x550, 0x554, 0x558, 0x55c, 0x564, 0x574, 0x718)


class Peer(Driver):
    def __init__(self, library):
        super().__init__(library)
        self.remote = self.lib.nfs4_lan_remote_traffic
        self.remote.argtypes = (ct.c_uint,)
        self.remote.restype = ct.c_uint
        self.draw = self.lib.nfs4_lan_present_traffic
        self.draw.argtypes = (ct.c_void_p, ct.POINTER(ct.c_uint))
        self.draw.restype = ct.c_uint

    def present(self):
        changes = (ct.c_uint * 18)()
        n = self.draw(self.ram, changes)
        assert n <= len(self.traffic), n
        seen = set()
        for i in range(n):
            addr, colour = changes[2*i:2*i+2]
            car = addr - RAM
            assert car in self.traffic and car not in seen, (self.index, hex(addr))
            assert self.get(car+0x884) and colour <= 2, (hex(car), colour)
            seen.add(car)
            # Simulate the palette upload performed by R3DCar_ChangeTrafficColor.
            self.ram[car+0x840] = colour
        return seen

    def offer(self, index):
        self.index = index
        ct.memset(self.ram, 0, len(self.ram))
        self.start(2 if index else 1, b'127.0.0.1' if index else None)
        assert self.state() == (2 if index else 1)
        self.select(3 if index else 6, PLAYERS[index])
        self.put(SETUP+4, 1)
        self.put(SETUP+0x18, 2)
        self.put(SETUP+0x3c4, 1+len(MODELS))
        for k, model in enumerate(MODELS):
            rec = RECORD+(k+1)*0xb4
            self.put(rec, 49 if index else model)
            self.put(rec+4, 4)

    def load(self, n):
        assert self.state() == 5 and self.get(SETUP+0x3c) == 6
        total = self.get(SETUP+0x3c4)
        assert total == min(9, n+len(MODELS))
        self.put(0x13dabc, SECTIONS)
        self.put(0x13dab4, RAM+0x1e0000)
        self.put(0x13dafc, total-n)
        # Use different local addresses on each machine. Only the record
        # index and model are portable, and local drivers always come first.
        cars = [0x190000+self.index*0x10000+i*0x1000 for i in range(total)]
        self.players, self.traffic = cars[:n], cars[n:]
        for i, car in enumerate(cars):
            rec = RECORD+i*0xb4
            self.put(car+0x288, RAM+rec)
            self.put(0x110ca0+4*i, RAM+car)
            if i < n:
                self.put(HUMANS+4*i, RAM+car)
                self.put(car+0x260, 5)
                self.put(car+4, (711+i) | ((812+i)<<16))
            else:
                assert self.get(rec) == MODELS[i-n] and self.get(rec+4) == 4
                self.put(0x110d54+4*(i-n), RAM+car)
                self.put(car+0x260, 0x12)
                self.put(car+0x884, RAM+0x1d0000+i*0x100)
                self.ram[car+0x840] = (i-n+1) % 3
            for axis in range(3):
                self.put(car+0xf0+axis*16, ONE)
            self.call(CAR, RAM+car)
            self.call(7)  # AfterCar

    def offline(self):
        self.call(CLEANUP)
        self.start(0)
        for car in self.traffic:
            self.put(car+0xa0, 1234)
            assert not self.remote(RAM+car)
        original = bytes(self.ram)
        assert not self.present() and bytes(self.ram) == original


def place(host, phase, advance=0):
    for i, car in enumerate(host.traffic):
        active = phase != 1 or i % 2 == 0
        direction = 1 if (i+phase) % 2 else -1
        section = (35+11*i+phase*248+advance) % SECTIONS if active else 0
        host.put(car+4, section | (section<<16))
        host.put(car+8, section)
        host.ram[car+0x91] = int(active)
        host.put(car+0x570, (16 if (phase+i) % 2 else 0) | (0 if active else 4))
        desired = direction if i % 3 else -direction
        values = (direction, desired, ONE+i, 21*ONE, direction*(14+i)*ONE, phase*ONE, i*ONE)
        for offset, value in zip(MOTION, values):
            host.put(car+offset, value)
        host.ram[car+0x840] = (phase+i) % 3
        for k, x in enumerate((section, 3+i, 70*i-advance)):
            host.put(car+0xa0+4*k, x*ONE)
            # The native removal path can temporarily clear the whole basis.
            host.put(car+0xf0+16*k, (1 if k == 1 else direction)*ONE if active else 0)


def compare(host, guest, phase):
    for i, (src, dst) in enumerate(zip(host.traffic, guest.traffic)):
        label = (phase, guest.index, i)
        assert guest.remote(RAM+dst) == 1, label
        assert guest.ram[dst+0x91] == host.ram[src+0x91], label
        assert guest.get(dst+0x570) & 20 == host.get(src+0x570) & 20, label
        if not host.ram[src+0x91]:
            continue
        for offset in (0xa0, 0xa4, 0xa8, 0xf0, 0x100, 0x110, *MOTION):
            actual, expected = guest.get(dst+offset), host.get(src+offset)
            assert actual == expected, (label, hex(offset), actual, expected)
        assert guest.get(dst+8) & 65535 == host.get(src+8) & 65535, label
        if phase != 3:  # adjacent sections during continuous motion need no hard reset
            assert guest.get(dst+4) >> 16 == host.get(src+8) & 65535, label
        assert guest.ram[dst+0x840] == host.ram[src+0x840], label
    for i, car in enumerate(guest.players):
        assert not guest.remote(RAM+car)
        assert guest.get(car+4) == (711+i) | ((812+i)<<16)


def run(drivers):
    n, host = len(drivers), drivers[0]
    for j, p in enumerate(drivers):
        p.offer(j)
        if j:
            for _ in range(450):
                for q in drivers[:j+1]:
                    q.call(MENU)
                if p.state() == 3 and host.state() == 3:
                    break
                time.sleep(.005)
            assert p.state() == host.state() == 3
    with ThreadPoolExecutor(n) as pool:
        list(pool.map(lambda p: p.call(SETUP_HOOK), drivers))
        for p in drivers:
            p.load(n)
        place(host, 0)
        list(pool.map(lambda p: p.call(TICK), drivers))

    tick = 0
    for phase in range(4):
        # Spawn all cars, hide alternating cars, reappear on a remote
        # section, then drive through a burst of missed simulation frames.
        place(host, phase)
        if phase == 3:
            for frame in range(12):
                place(host, phase, frame)
                tick += 1
                host.call(TICK, tick)
                for p in drivers[1:-1]:
                    if frame % 4 == 3:
                        p.call(TICK, tick)
        for frame in range(18):
            tick += 1
            for p in drivers:
                p.call(TICK, tick)
                assert p.state() == 6
                if frame % 3 == 2:
                    p.present()
            time.sleep(.001)
        assert all(not host.remote(RAM+car) for car in host.traffic+host.players)
        assert not host.present()
        for p in drivers[1:]:
            compare(host, p, phase)
            # A native update between the last simulation step and the
            # renderer must not be allowed to move or hide these cars.
            for car in p.traffic:
                p.ram[car+0x91] ^= 1
                p.put(car+0x570, p.get(car+0x570) ^ 20)
                p.put(car+0xa0, 1234)
                p.put(car+8, 1050)
                for offset in MOTION:
                    p.put(car+offset, 0)
                p.ram[car+0x840] = (p.ram[car+0x840]+1) % 3
            p.present()
            compare(host, p, phase)
            if phase == 0:
                # The texture may finish loading after its first snapshot.
                car = p.traffic[0]
                texture = p.get(car+0x884)
                p.put(car+0x884, 0)
                p.ram[car+0x840] = 1
                assert car not in p.present()
                p.put(car+0x884, texture)
                assert car in p.present() and p.ram[car+0x840] == 0
    # The timeout may expire between the physics and rendering passes.
    # Keep the sampled state for this frame. Hide it at the next tick,
    # and resume from the host once snapshots arrive again.
    time.sleep(.40)
    for p in drivers[1:]:
        p.present()
        compare(host, p, phase)
        p.call(TICK, tick+1)
        p.present()
        assert all(not p.ram[car+0x91] for car in p.traffic)
    for frame in range(2, 14):
        for p in drivers:
            p.call(TICK, tick+frame)
    for p in drivers[1:]:
        p.present()
        compare(host, p, phase)
    for p in drivers:
        p.offline()
    print(f'PASS {n} drivers, {len(host.traffic)} traffic cars, spawn, visibility, '
          'respawn, direction, palette, missed frames and pre-render correction')


if __name__ == '__main__':
    source = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        group = [Peer(source)]
        try:
            for i in range(1, 4):
                copy = Path(tmp)/f'{i}{source.suffix}'
                shutil.copyfile(source, copy)
                group.append(Peer(copy))
            run(group[:2])
            run(group)
        finally:
            for p in group:
                p.call(CLEANUP)
                p.start(0)
                if sys.platform == 'win32' and p != group[0]:
                    import _ctypes
                    _ctypes.FreeLibrary(p.lib._handle)
