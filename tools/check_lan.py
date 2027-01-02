"""Exercise two copies of the released native LAN core on loopback. Needs UDP 7614 free."""
import ctypes as ct
import shutil
import struct
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SETUP = 0x1144A4
RECORD = SETUP + 0x3D4
RIVAL = RECORD + 0xB4
HUMANS = 0x110D0C
MENU, SETUP_HOOK, CAR, TICK, CONTROLS, CLEANUP, INPUT = range(7)


class Driver:
    def __init__(self, library):
        self.loopback_guest = False
        self.lib = ct.CDLL(str(library))
        self.lib.nfs4_lan_start.argtypes = (ct.c_uint, ct.c_char_p)
        self.lib.nfs4_lan_start.restype = None
        self.lib.nfs4_lan_step.argtypes = (ct.c_uint, ct.c_void_p, ct.c_uint)
        self.lib.nfs4_lan_step.restype = None
        self.lib.nfs4_lan_status.restype = ct.c_uint
        self.lib.nfs4_lan_menu.argtypes = (ct.c_void_p, ct.c_uint, ct.c_uint, ct.c_uint, ct.c_uint)
        self.lib.nfs4_lan_menu.restype = ct.c_uint
        self.lib.nfs4_lan_admit_input.argtypes = ()
        self.lib.nfs4_lan_admit_input.restype = ct.c_uint
        self.lib.nfs4_lan_pair.argtypes = (ct.c_void_p, ct.c_uint, ct.c_uint, ct.c_uint)
        self.lib.nfs4_lan_pair.restype = ct.c_uint
        self.lib.nfs4_lan_cancel.argtypes = ()
        self.lib.nfs4_lan_cancel.restype = None
        self.ram = (ct.c_ubyte * 0x200000)()

    def start(self, role, address=None):
        self.loopback_guest = role == 2 and address == b"127.0.0.1"
        self.lib.nfs4_lan_start(role, address)

    def get(self, offset):
        return struct.unpack_from("<I", self.ram, offset)[0]

    def put(self, offset, value):
        struct.pack_into("<I", self.ram, offset, value & 0xffffffff)

    def call(self, hook, arg=0):
        # Simulated drivers run back-to-back. On macOS a nonblocking UDP
        # poll can otherwise overtake delivery of the host's loopback burst.
        # Yield before polling without advancing the simulated clock.
        if sys.platform == "darwin" and self.loopback_guest and hook == TICK:
            time.sleep(.001)
        self.lib.nfs4_lan_step(hook, self.ram, arg)

    def state(self):
        return self.lib.nfs4_lan_status()

    def select(self, track, model):
        self.put(SETUP + 0x3C, track)
        self.put(SETUP + 0x3C8, 1)
        self.put(RECORD, model)
        self.put(RECORD + 4, 1)
        self.put(RECORD + 0xc, model % 7)
        self.put(RECORD + 0x94, model * 31)

    def grid(self, own, other):
        self.own, self.other = own, other
        self.put(own + 0x288, 0x80000000 + RECORD)
        self.put(other + 0x288, 0x80000000 + RIVAL)
        self.put(HUMANS, 0x80000000 + own)
        self.put(HUMANS + 4, 0x80000000 + other)
        for car in (own, other):
            self.call(CAR, 0x80000000 + car)
            for axis in range(3):
                self.put(car + 0xF0 + 16 * axis, 65536)


def check_front(p):
    root, key, sp = 0x180000, 0x182000, 0x183000
    def draw():
        return p.lib.nfs4_lan_menu(p.ram, root, 0, 0, 0)

    def button(code):
        p.put(key, code)
        return p.lib.nfs4_lan_menu(p.ram, root, key, 0, 0)

    def label(row):
        p.put(sp + 0x38, 0xaabbccdd)
        word = p.lib.nfs4_lan_menu(p.ram, root, 0, sp, row)
        assert word == 0x4c414e and p.get(sp + 0x38) == 0xaabbccdd
        return bytes(p.ram[sp+0x28:sp+0x38]).split(b'\0', 1)[0]

    def offset(row, text, selected):
        assert label(row) == text
        assert p.get(sp + 0x10) == (128 if selected else 0)
        return p.get(sp + 0x1c)

    for i in range(4):
        item = root + 0x100 + i * 0x30
        p.put(root + 0x10 + 4*i, item)
        p.put(item + 4, 92+i)
    p.put(root+4, 182)
    assert draw() == 0 and button(0x200) == 0 and p.get(key) == 0x200
    p.put(root+4, 181)
    # Even when two local pads are present, do not borrow TWO PLAYER.
    original = bytes(p.ram[root:root+0x200])
    assert draw() == 0x504 and offset(4, b'LAN GAME', False) == 14
    assert button(0x400) == 0 and button(0x200) == 3 and p.get(key) == 1
    assert draw() == 0x10500
    # Use the stock button's 2 px step, including its second copy at X-165.
    for frame in range(1, 180):
        assert draw() == 0x10500
        assert offset(4, b'LAN GAME', True) == (14 - 2*frame) % 165
    assert button(2) and draw() == 0x10200
    assert offset(0, b'HOST LAN', True) == 12
    assert offset(1, b'JOIN LAN', False) == 14
    assert button(0x400)
    assert offset(0, b'HOST LAN', False) == 14
    assert offset(1, b'JOIN LAN', True) == 12
    assert button(0x200) and offset(0, b'HOST LAN', True) == 12
    assert button(2) and p.state() == 1 and offset(0, b'CANCEL', True) == 12
    assert button(0x10) and p.state() == 0
    assert offset(0, b'HOST LAN', True) == 12
    assert button(0x400) and button(2) and p.state() == 2
    assert button(2) and p.state() == 0
    assert button(0x200) and offset(1, b'JOIN LAN', True) == 12
    assert button(0x400) and offset(0, b'HOST LAN', True) == 12
    assert button(0x10) and draw() == 0x10500
    for _ in range(8):
        x = offset(4, b'LAN GAME', True)
    assert x == 163
    assert button(0x400) and draw() == 0x504
    assert offset(4, b'LAN GAME', False) == 159
    # Reverse direction before either label can coast back to rest.
    # Preserve the scroll offset at both ends of the stock menu.
    assert button(0x200) == 3 and draw() == 0x10500
    assert offset(4, b'LAN GAME', True) == 157
    assert button(0x200) == 3 and draw() == 0x504 and p.get(root+8) == 3
    assert offset(4, b'LAN GAME', False) == 153
    assert button(0x400) == 4 and draw() == 0x10500
    assert offset(4, b'LAN GAME', True) == 151
    assert button(0x400) == 4 and draw() == 0x504 and p.get(root+8) == 0
    assert offset(4, b'LAN GAME', False) == 147
    for _ in range(40):
        x = offset(4, b'LAN GAME', False)
    assert x == 14
    assert bytes(p.ram[root:root+0x200]) == original
    print("PASS LAN menu ticker, wrap, focus, role selection, cancellation and local menu preservation.")


def check_lobby(host, guest):
    # A player can cancel while waiting for the second participant,
    # then re-use the same port without leaving the game.
    host.start(1)
    host.select(6, 5)
    original = bytes(host.ram)
    with ThreadPoolExecutor(1) as pool:
        pending = pool.submit(host.call, SETUP_HOOK)
        for _ in range(100):
            if host.state() == 4:
                break
            time.sleep(.01)
        waiting = host.state()
        host.lib.nfs4_lan_cancel()
        pending.result(timeout=2)
        assert waiting == 4 and host.state() == 7
    assert bytes(host.ram) == original
    host.start(1)
    assert host.state() == 1
    # An unsupported vehicle must leave the offline race untouched.
    host.select(6, 0xffff)
    original = bytes(host.ram)
    host.call(SETUP_HOOK)
    assert host.state() == 9 and bytes(host.ram) == original
    host.start(0)
    guest.start(2, b"127.0.0.1")
    guest.lib.nfs4_lan_cancel()
    guest.call(MENU)
    assert guest.state() == 0


def check_rate(host, guest):
    # Exercise two unequal IRQ clocks in both directions. The queue
    # admission decision must not block or discard consecutive samples.
    counts = {host: 0, guest: 0}
    for fast, slow in [(host, guest), (guest, host)]:
        previous = True
        for step in range(640):
            take = fast.lib.nfs4_lan_admit_input()
            assert take or previous
            previous = take
            if take:
                counts[fast] += 1
                fast.call(TICK, step)
            if step % 16 and slow.lib.nfs4_lan_admit_input():
                counts[slow] += 1
                slow.call(TICK, step)
            time.sleep(.0005)
        assert abs(counts[fast] - counts[slow]) <= 6, counts
    assert min(counts.values()) >= 1190


def check_impact(host, guest):
    def event(p, hit=False, reverse=False, scenery=False):
        first = 0x80000000 + p.own
        second = 0x80000000 + (0x140000 if scenery else p.other)
        if reverse:
            first, second = second, first
        return p.lib.nfs4_lan_pair(p.ram, first, second, hit)

    assert not event(host) and event(guest) and event(guest, reverse=True)
    assert not event(guest, scenery=True)
    # Two iterations in one solver tick must produce one correction.
    event(host, True)
    event(host, True, reverse=True)
    for at, value in [(0xA0, 40201), (0xAC, -71113), (0x114, 991), (0x420, 2 << 16),
                      (0x218, 65536), (0x190, 71), (0x1A0, 2233)]:
        host.put(host.other + at, value)
    host.put(host.own + 0x1A0, 2233)
    host.put(host.own + 0x190, 117)
    guest.put(guest.own + 0xAC, 999999)
    # An in-flight pre-impact state may arrive before the guest has heard
    # of the contact. It must not undo the impulse.
    guest.call(TICK, 79)
    host.call(TICK, 80)
    assert host.get(host.other + 0xAC) == (-71113 & 0xffffffff)
    guest.call(TICK, 80)
    for at in (0xA0, 0xAC, 0x114, 0x420, 0x218, 0x190, 0x1A0):
        assert guest.get(guest.own + at) == host.get(host.other + at), hex(at)
    assert guest.get(guest.own + 0x194) == 0x80000000 + guest.other
    assert guest.get(guest.other + 0x194) == 0x80000000 + guest.own
    assert guest.get(guest.other + 0x190) == 117
    guest.put(guest.own + 0xAC, 114514)
    for i in range(81, 85):
        host.call(TICK, i)
        guest.call(TICK, i)
        time.sleep(.002)
        assert guest.get(guest.own + 0xAC) == 114514
    assert host.get(host.other + 0xAC) == 114514
    event(host, True)
    host.put(host.other + 0xAC, 42424)
    # Coalesce a burst while the guest is not polling.
    for i in range(85, 88):
        host.call(TICK, i)
    guest.call(TICK, 88)
    assert guest.get(guest.own + 0xAC) == 42424


def run(host, guest):
    both = (host, guest)
    guest.start(2, b"203.0.113.1")
    assert guest.state() == 8, "must reject non-LAN destinations"
    guest.start(0)
    host.start(1)
    assert host.state() == 1, "host socket unavailable"
    guest.start(2, b"127.0.0.1")
    for _ in range(100):
        for p in both:
            p.call(MENU)
        if all(p.state() == 3 for p in both):
            break
        time.sleep(.01)
    assert all(p.state() == 3 for p in both)
    host.select(6, 5)
    guest.select(3, 8)
    host.put(SETUP + 0x48, 1)
    host.put(SETUP + 0x58, 147)
    with ThreadPoolExecutor(2) as pool:
        list(pool.map(lambda p: p.call(SETUP_HOOK), both))
        for p, local, remote, grid in ((host, 5, 8, 2), (guest, 8, 5, 1)):
            assert p.state() == 5
            assert p.get(SETUP + 0x3C) == 6 and p.get(SETUP + 0x48) == 1
            assert p.get(SETUP + 0x58) == 147
            assert p.get(RECORD) == local and p.get(RIVAL) == remote
            assert p.get(RIVAL + 0xc) == remote % 7 and p.get(RIVAL + 0x94) == remote * 31
            assert p.get(RECORD + 0xc) == local % 7 and p.get(RECORD + 0x94) == local * 31
            assert p.get(RECORD + 0x54) == grid and p.get(RIVAL + 0x54) == 3-grid
        host.grid(0x1A0000, 0x1B0000)
        guest.grid(0x1C0000, 0x1D0000)
        list(pool.map(lambda p: p.call(TICK), both))
    assert all(p.state() == 6 for p in both)
    for i in range(1, 80):
        for j, p in enumerate(both):
            p.put(p.own + 0xA0, 10000 + 1000*j + i)
            p.put(p.own + 0x43C, 80 + j)
            p.put(p.own + 0x44C, -81 + j)
            p.call(TICK, i)
            p.call(CONTROLS, 0x80000000 + p.other)
            assert p.get(p.own + 0xA0) == 10000 + 1000*j + i
        time.sleep(.002)
    for j, p in enumerate(both):
        assert 1070 <= p.get(p.other + 0xA0) - 10000 + 1000*j <= 1079
        assert p.ram[p.other + 0x43C] == 81-j
        assert p.get(p.other + 0x44C) == (-80-j) & 0xffffffff
        assert p.get(p.other + 0x288) == 0x80000000 + RIVAL
    check_rate(host, guest)
    check_impact(host, guest)
    for p in both:
        for car in (p.own, p.other):
            p.put(car + 0x390, 2)
            p.put(car + 0x264, 2)
            p.put(car + 0x368, 95000)
            p.put(car + 0x364, 200001)
    guest.put(guest.own + 0x364, 200008)
    host.put(host.own + 0x368, 94990)
    for n in range(4):
        for p in both:
            p.call(TICK, n + 80)
        time.sleep(.01)
    assert host.get(host.other + 0x364) == 200008
    assert guest.get(guest.other + 0x368) == 94990
    assert guest.get(guest.other + 0x36C) == 200001 - 94990
    assert host.get(host.other + 0x36C) == 200008 - 95000
    # Reject a physically invalid transform even from the paired process.
    guest.put(guest.own + 0xF0, 0x7FFFFFFF)
    guest.put(guest.own + 0xA0, 77777)
    for i in range(80, 85):
        guest.call(TICK, i)
        host.call(TICK, i)
    assert host.get(host.other + 0xA0) != 77777
    time.sleep(.4)
    host.call(CONTROLS, 0x80000000 + host.other)
    assert host.ram[host.other + 0x43C] == 0 and host.ram[host.other + 0x43D] > 0
    host.put(host.other + 0x390, 0)
    guest.call(CLEANUP)
    for i in range(85, 105):
        host.call(TICK, i)
        if host.state() == 7:
            break
        time.sleep(.005)
    assert host.state() == 7
    host.call(TICK, 106)
    assert host.get(host.other + 0x390) == 3
    host.call(CLEANUP)
    for p in both:
        assert p.state() == 0
        old = bytes(p.ram)
        for k in range(7):
            p.call(k)
        assert bytes(p.ram) == old
    print("PASS LAN. Two endpoints, setup, independent car slots, results, motion, collision authority, clock drift, loss and cleanup.")


if __name__ == "__main__":
    library = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        copy = Path(tmp) / library.name
        shutil.copyfile(library, copy)
        a, b = Driver(library), Driver(copy)
        try:
            check_front(a)
            check_lobby(a, b)
            run(a, b)
            check_lobby(a, b)
        finally:
            for driver in (a, b):
                driver.call(CLEANUP)
                driver.start(0)
            if sys.platform == "win32":
                import _ctypes
                _ctypes.FreeLibrary(b.lib._handle)
