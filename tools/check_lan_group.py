"""Exercise the native FE, host relay and 2-4 car races using independent DLL copies."""
import ctypes as ct
import shutil
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_lan import Driver, MENU, SETUP_HOOK, CAR, TICK, CONTROLS, CLEANUP, HUMANS, RECORD, SETUP

ROOT, KEY, SP, COMMAND = 0x180000, 0x182000, 0x183000, 0x184000
RAM = 0x80000000
MODELS = [5, 4, 8, 19]


def menu(p, key=0, row=0, stack=0):
    return p.lib.nfs4_lan_menu(p.ram, ROOT, key, stack, row)


def press(p, code):
    p.put(KEY, code)
    return menu(p, KEY)


def label(p, row):
    assert menu(p, 0, row, SP) == 0x4c414e
    return bytes(p.ram[SP+0x28:SP+0x38]).split(b'\0', 1)[0]


def pump(drivers, predicate):
    for _ in range(450):
        for p in drivers:
            p.call(MENU)
            menu(p)
        if predicate():
            return
        time.sleep(.005)
    raise AssertionError([p.state() for p in drivers])


def run(drivers, mode, mission=False):
    n = len(drivers)
    host = drivers[0]
    for j, p in enumerate(drivers):
        ct.memset(p.ram, 0, len(p.ram))
        p.lib.nfs4_lan_input.argtypes = (ct.c_void_p, ct.c_uint)
        p.put(ROOT+4, 181)
        for i in range(4):
            item = ROOT + 0x100 + i*0x30
            p.put(ROOT+16+i*4, item)
            p.put(item+4, 92+i)
        menu(p)
        assert press(p, 0x200) and press(p, 2)
        if j:
            press(p, 0x400)
        assert press(p, 2)
        if j:
            # Keep the test on loopback even on networks filtering broadcasts.
            p.start(2, b'127.0.0.1')
        assert p.state() == (2 if j else 1)
        if j:
            pump(drivers[:j+1], lambda: p.state() == 3 and label(host,3) == f'PLAYERS {j+1}/4'.encode())
    pump(drivers, lambda: all(label(p,2) == f'PLAYERS {n}/4'.encode() for p in drivers[1:]))
    for j, p in enumerate(drivers):
        assert label(p,0) == (b'SELECT CAR' if j else b'RACE TYPE')
        if not j and mode == 6:
            press(p, 0x400)
        assert press(p, 2) == (0x4c414e if j else 0x4c414f if mode == 6 else 0)
        p.select(6 if j == 0 else 3, MODELS[j])
        p.put(SETUP, 0 if j or mode == 6 else mode)
        p.put(SETUP+4, 4 if mode == 2 else 2)
        if mission and not j:
            p.put(SETUP+0x1ac, 10)
            p.put(SETUP+0x1b0, 20)
        p.put(SETUP+0x50, 1)
        p.put(SETUP+0x108, 2)
        p.put(SETUP+0x10c, j)
        p.put(SETUP+0x110, j+4)
        p.put(COMMAND, 5)
        menu(p, 0, 0x111, COMMAND)
        assert p.get(COMMAND) == 0
        if j == 0:
            assert menu(p) == 0x10300
            assert menu(p, 0x10, 0x110, COMMAND) == 1
            assert menu(p) != 0x10300
            p.put(COMMAND, 5)
            menu(p, 0, 0x111, COMMAND)
    def started():
        for p in drivers:
            if not p.get(COMMAND):
                menu(p, 0, 0x111, COMMAND)
        return all(p.get(COMMAND) == 5 for p in drivers)
    pump(drivers, started)
    with ThreadPoolExecutor(n) as pool:
        list(pool.map(lambda p: p.call(SETUP_HOOK), drivers))
        for j,p in enumerate(drivers):
            assert p.state() == 5
            assert p.get(SETUP) == mode and p.get(SETUP+0x3c) == 6
            assert p.get(SETUP+0x3c4) == n and p.get(SETUP+0x3c8) == 1
            assert [p.get(SETUP+0x10c+k*4) for k in range(2)] == [host.get(SETUP+0x10c+k*4) for k in range(2)]
            p.cars = {}
            for k in range(n):
                car = 0x1a0000 + k*0x1000
                rec = RECORD+0xb4*k
                model = p.get(rec)
                assert (k != 0 or model == MODELS[j]) and model not in p.cars
                p.cars[model] = car
                p.put(car+0x288, RAM+rec)
                p.put(HUMANS+4*k, RAM+car)
                p.call(CAR, RAM+car)
                p.call(7)
                if mission:
                    p.put(car+0x258, k)
                    p.put(car+0x260, 0x305)
                    officer = 0x190000 + k*0x100
                    p.put(0x10d994+4*k, RAM+officer)
                    p.put(officer, RAM+car)
                    p.put(officer+0x1c, k)
                    p.put(officer+0x58, RAM+0x191000)
                    p.put(officer+0x64, 1)
                    p.put(officer+0x70, 6000+100*j+10*k)
                    p.put(SETUP+0x1b4, 2*n)
                for axis in range(3):
                    p.put(car+0xf0+16*axis, 65536)
            assert set(p.cars) == set(MODELS[:n])
            p.own = p.cars[MODELS[j]]
            for model,car in p.cars.items():
                assert p.get(p.get(car+0x288)-RAM+0x54) == host.get(host.get(host.cars[model]+0x288)-RAM+0x54)
        list(pool.map(lambda p: p.call(TICK), drivers))
    if n == 4 and mode == 0:
        # The fourth renderer faults in its scene late. The other clients
        # must be able to poll the network even without a simulation tick.
        for k in range(12):
            for p in drivers[:-1]:
                p.call(TICK, k)
        assert not host.lib.nfs4_lan_admit_input()
        for k in range(12):
            drivers[-1].call(TICK, k)
        for _ in range(100):
            if host.lib.nfs4_lan_admit_input():
                break
            time.sleep(.002)
        else:
            raise AssertionError("start held after last guest loaded")
    for k in range(40):
        for j,p in enumerate(drivers):
            # Cross once at the start, then get pushed from slice 2
            # straight back to 1084, skipping the game's reverse trigger.
            route = (2, 1084, 2, 320, 680, 1084)
            if k < len(route):
                p.put(0x13dabc, 1086)
                p.put(p.own+4, route[k])
                p.put(p.own+0x268, 0)
            p.put(p.own+0xa0, 1000*(j+1)+k)
            p.put(p.own+0x43c, 90+j)
            p.put(p.own+0x218, 301+j)
            p.put(p.own+0x23c, 706+j)
            if mission:
                p.put(0x13ec74, (p.get(0x13ec74) & 0xffff0000) | 1)
                p.put(0x121eb0+8, 40+j)
                p.put(0x121eb0+12, 1)
            elif mode == 1:
                p.put(p.own+0x3a4, 1+j)
                p.put(p.own+0x3a0, 4-j)
            p.ram[p.own+0x446] = j % 2
            p.ram[p.own+0x8b4] = 1+j
            p.ram[p.own+0x8b8] = 128+j
            p.ram[p.own+0x8ba] = 135-j
            p.put(0x13f0d0, 123+j)
            p.call(TICK,k)
            if k < len(route):
                assert p.get(p.own+0x268) == int(k == 1 and not mission)
    for j,p in enumerate(drivers):
        assert p.state() == 6
        if mission:
            assert p.get(SETUP+0x1b4) == 2
            assert all(p.get(0x190070+k*0x100) == 6000 for k in range(n))
        for k,model in enumerate(MODELS[:n]):
            car = p.cars[model]
            assert p.lib.nfs4_lan_input(p.ram,RAM+car) == int(j != k)
            if j == k:
                continue
            assert p.get(0x13e504) == 123+k
            p.call(CONTROLS,RAM+car)
            assert 1030+k*1000 <= p.get(car+0xa0) <= 1039+k*1000
            assert p.ram[car+0x43c] == 90+k and p.get(car+0x218) == 301+k and p.get(car+0x23c) == 706+k
            if mission:
                view = k+1 if k < j else k
                original = bytes(p.ram)
                p.lib.nfs4_lan_menu(p.ram, 0, 0, 0, 0x113)
                assert p.get(0x121eb0+8) == 40+j
                p.lib.nfs4_lan_menu(p.ram, view*180, 0, 0, 0x113)
                assert p.get(0x121eb0+8) == 40+k
                assert p.ram[RECORD+0x60] == ord('1')+k
                menu(p, 0, 0x114)
                assert bytes(p.ram) == original
            elif mode == 1:
                assert p.get(car+0x3a4) == 1+k and p.get(car+0x3a0) == 4-k
            assert p.ram[car+0x446] == k%2 and p.ram[car+0x8b4] == 1+k
            assert p.ram[car+0x8b8] == 128+k and p.ram[car+0x8ba] == 135-k
    if n >= 3 and mode != 6:
        a,b = MODELS[1:3]
        host.lib.nfs4_lan_pair(host.ram,RAM+host.cars[a],RAM+host.cars[b],1)
        host.put(host.cars[a]+0xac,10101)
        host.put(host.cars[b]+0xac,20202)
        for p in drivers:
            p.call(TICK,41)
        for j in (1,2):
            p = drivers[j]
            assert p.get(p.own+0xac) == j*10101
            assert p.get(p.own+0x194) == RAM+p.cars[MODELS[3-j]]
        drivers[-1].call(CLEANUP)
        for k in range(7):
            for p in drivers[:-1]:
                p.call(TICK,42+k)
        for p in drivers[:-1]:
            assert p.state() == 6 and p.get(p.cars[MODELS[n-1]]+0x390) == 3
    if mode == 6:
        # After a real finish, keep the peers for another event. The
        # following roster must not inherit a finish or an old ACK.
        for p in drivers:
            p.put(p.own+0x390, 2)
            p.put(p.own+0x264, 2)
            p.put(p.own+0x364, 200000)
            p.put(p.own+0x368, 91000)
            p.call(TICK, 60)
        for p in drivers:
            # Native replays restart simulation with cleared poses/results.
            p.put(SETUP+0x24, 2)
            p.put(0x118300, 1)
            for car in p.cars.values():
                p.put(car+0x390, 0)
                p.put(car+0xa0, 75757)
            p.call(TICK, 61)
            assert p.state() == 6
            assert all(p.get(car+0xa0) == 75757 and not p.get(car+0x390) for car in p.cars.values())
            p.put(0x118300, 0)
            p.call(CLEANUP)
            p.put(SETUP+0x24, 0)
            assert p.state() == 3
            p.put(SETUP, 0)
            p.put(SETUP+0x3c4, 1)
            p.put(SETUP+0x3c, 4)
        with ThreadPoolExecutor(n) as pool:
            list(pool.map(lambda p: p.call(SETUP_HOOK), drivers))
        assert all(p.state() == 5 and p.get(SETUP+0x3c)==4 and p.get(SETUP)==0 for p in drivers)
    for p in drivers:
        p.call(CLEANUP)
        assert p.state() == 0
    title = "Be The Cop" if mission else f"mode {mode}"
    print(f"PASS {n} drivers, {title}, native menu, roster, state, controls and departure")


if __name__ == '__main__':
    source = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        group = [Driver(source)]
        for i in range(1,4):
            copy = Path(tmp)/f'{i}{source.suffix}'
            shutil.copyfile(source,copy)
            group.append(Driver(copy))
        try:
            for n, mode in [(4,0),(3,1),(4,2),(2,6),(4,6)]:
                run(group[:n],mode)
            run(group,1,True)
        finally:
            for p in group:
                p.call(CLEANUP)
                p.start(0)
                if sys.platform == 'win32' and p != group[0]:
                    import _ctypes
                    _ctypes.FreeLibrary(p.lib._handle)

